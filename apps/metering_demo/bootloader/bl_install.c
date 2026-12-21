/*******************************************************************************
  Bootloader Installer (see bl_install.h)

  Order matters for power loss: the request record is erased only after the
  destination has been verified, so an interrupted install is redone on the
  next boot from the untouched staging copy.
 *******************************************************************************/

#include <string.h>
#include "bl_install.h"
#include "fwu_sha256.h"

#define BL_RAM_START    (FWU_RAM_START)
#define BL_RAM_END      (FWU_RAM_END)

static uint32_t gBlPage[FWU_PAGE_SIZE / 4U];
bl_diag_t gBlDiag;

static void lBL_Kick(void (*kick)(void))
{
    if (kick != NULL)
    {
        kick();
    }
}

static bool lBL_BlockInfo(uint32_t block, uint32_t *dest, uint32_t *maxSize)
{
    switch (block)
    {
        case FWU_BLOCK_CORE0: *dest = FWU_CORE0_ADDR; *maxSize = FWU_CORE0_SIZE; return true;
        case FWU_BLOCK_CORE1: *dest = FWU_CORE1_ADDR; *maxSize = FWU_CORE1_SIZE; return true;
        default: return false;
    }
}

static bool lBL_HashMatches(const fwu_flash_ops_t *ops, uint32_t addr, uint32_t size, const uint8_t *sha,
                            void (*kick)(void))
{
    uint8_t digest[32];
    fwu_sha256_kick(ops->map(addr), size, digest, kick);
    return (memcmp(digest, sha, sizeof(digest)) == 0);
}

/* First byte of [addr, addr + len) that differs from expect (NULL: 0xFF), or 0 */
static uint32_t lBL_FirstDiff(const fwu_flash_ops_t *ops, uint32_t addr, uint32_t len, const uint8_t *expect)
{
    const uint8_t *p = ops->map(addr);

    for (uint32_t i = 0U; i < len; i++)
    {
        if (p[i] != ((expect != NULL) ? expect[i] : 0xFFU))
        {
            return addr + i;
        }
    }
    return 0U;
}

static BL_RESULT lBL_Fail(BL_PHASE phase, uint32_t addr)
{
    gBlDiag.phase = (uint32_t)phase;
    gBlDiag.fail_addr = addr;
    return BL_FLASH_ERROR;
}

BL_RESULT bl_install_pending(const fwu_flash_ops_t *ops, void (*kick)(void))
{
    fwu_record_t rec;
    uint32_t dest, maxSize;

    (void) memcpy(&rec, ops->map(FWU_RECORD_ADDR), sizeof(rec));
    gBlDiag.magic = rec.magic;
    gBlDiag.size = rec.size;
    gBlDiag.reject = 0U;
    gBlDiag.fail_addr = 0U;
    gBlDiag.phase = (uint32_t)BL_PHASE_NONE;
    if (rec.magic != FWU_RECORD_MAGIC)
    {
        return BL_NO_REQUEST;
    }

    lBL_Kick(kick);
    if (rec.version != FWU_RECORD_VERSION)                      { gBlDiag.reject |= BL_REJ_VERSION; }
    if (!lBL_BlockInfo(rec.block_id, &dest, &maxSize))          { gBlDiag.reject |= BL_REJ_BLOCK; }
    else
    {
        if (rec.dest_addr != dest)                              { gBlDiag.reject |= BL_REJ_DEST; }
        if ((rec.size == 0U) || (rec.size > maxSize))           { gBlDiag.reject |= BL_REJ_SIZE; }
    }
    if (rec.staging_addr != FWU_STAGING_ADDR)                   { gBlDiag.reject |= BL_REJ_STAGING; }
    if ((gBlDiag.reject == 0U) && !lBL_HashMatches(ops, FWU_STAGING_ADDR, rec.size, rec.sha256, kick))
    {
        gBlDiag.reject |= BL_REJ_HASH;                          /* only with a safe size */
    }
    if (gBlDiag.reject != 0U)
    {
        (void) ops->erase(FWU_RECORD_ADDR, FWU_ERASE_UNIT);
        return BL_REJECTED;
    }

    /* Whole block is erased so no code of the old image remains behind the new one.
       Blank check: on hardware (2026-12-21) an erase reported success but left
       old content, and the write ANDed the new image over it. */
    for (uint32_t a = dest; a < (dest + maxSize); a += FWU_ERASE_UNIT)
    {
        uint32_t bad;

        lBL_Kick(kick);
        if (!ops->erase(a, FWU_ERASE_UNIT))
        {
            return lBL_Fail(BL_PHASE_ERASE, a);
        }
        bad = lBL_FirstDiff(ops, a, FWU_ERASE_UNIT, NULL);
        if (bad != 0U)
        {
            return lBL_Fail(BL_PHASE_ERASE_VERIFY, bad);
        }
    }

    for (uint32_t off = 0U; off < rec.size; off += FWU_PAGE_SIZE)
    {
        uint32_t n = ((rec.size - off) < FWU_PAGE_SIZE) ? (rec.size - off) : FWU_PAGE_SIZE;

        lBL_Kick(kick);
        (void) memset(gBlPage, 0xFF, sizeof(gBlPage));
        (void) memcpy(gBlPage, ops->map(FWU_STAGING_ADDR + off), n);
        if (!ops->write_page(dest + off, gBlPage))
        {
            return lBL_Fail(BL_PHASE_WRITE, dest + off);
        }
        uint32_t bad = lBL_FirstDiff(ops, dest + off, FWU_PAGE_SIZE, (const uint8_t *)gBlPage);
        if (bad != 0U)
        {
            return lBL_Fail(BL_PHASE_WRITE_VERIFY, bad);
        }
    }

    if (!lBL_HashMatches(ops, dest, rec.size, rec.sha256, kick))
    {
        return lBL_Fail(BL_PHASE_HASH, 0xFFFFFFFFU);
    }

    (void) ops->erase(FWU_RECORD_ADDR, FWU_ERASE_UNIT);
    return BL_INSTALLED;
}

bool bl_app_vector_valid(uint32_t sp, uint32_t resetHandler)
{
    return (sp > BL_RAM_START) && (sp <= BL_RAM_END) && ((sp & 3U) == 0U) &&
           ((resetHandler & 1U) != 0U) &&
           (resetHandler > FWU_CORE0_ADDR) && (resetHandler < (FWU_CORE0_ADDR + FWU_CORE0_SIZE));
}

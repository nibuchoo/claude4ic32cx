/* Host unit tests for the bootloader installer (bootloader/bl_install.c),
   plus receive (fwu_proto.c) -> install end-to-end on the same fake flash. */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "fw_update_if.h"
#include "fwu_proto.h"
#include "fwu_sha256.h"
#include "bl_install.h"
#include "fake_flash.h"

/* Core0 initial SP: top of IRAM0 (Core0 + DLMS share all RAM) */
#define T_SP    (FWU_RAM_END - 8U)

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static int gKicks;
static void kick(void) { gKicks++; }

static const fwu_flash_ops_t *ops = &gFakeFlashOps;

/* Places image in staging and writes a record, as Core0 does after END */
static void stage(uint32_t block, uint32_t dest, const uint8_t *img, uint32_t size, const uint8_t *sha)
{
    static uint32_t page[FWU_PAGE_SIZE / 4];
    fwu_record_t rec = { FWU_RECORD_MAGIC, FWU_RECORD_VERSION, block, dest, size, FWU_STAGING_ADDR, {0} };
    memcpy(rec.sha256, sha, 32);

    ops->erase(FWU_RECORD_ADDR, FWU_ERASE_UNIT);
    ops->erase(FWU_STAGING_ADDR, (size + FWU_ERASE_UNIT - 1) & ~(FWU_ERASE_UNIT - 1));
    for (uint32_t off = 0; off < size; off += FWU_PAGE_SIZE)
    {
        memset(page, 0xFF, sizeof(page));
        memcpy(page, img + off, (size - off) < FWU_PAGE_SIZE ? (size - off) : FWU_PAGE_SIZE);
        ops->write_page(FWU_STAGING_ADDR + off, page);
    }
    memset(page, 0xFF, sizeof(page));
    memcpy(page, &rec, sizeof(rec));
    ops->write_page(FWU_RECORD_ADDR, page);
}

static uint8_t *make_image(uint32_t size, uint8_t seed, uint8_t sha[32])
{
    uint8_t *img = malloc(size);
    for (uint32_t i = 0; i < size; i++) img[i] = (uint8_t)(i * 13 + seed);
    fwu_sha256(img, size, sha);
    return img;
}

static bool all_ff(uint32_t addr, uint32_t len)
{
    const uint8_t *p = fake_flash_map(addr);
    for (uint32_t i = 0; i < len; i++) if (p[i] != 0xFF) return false;
    return true;
}

static bool record_erased(void) { return all_ff(FWU_RECORD_ADDR, FWU_ERASE_UNIT); }

static void test_no_request(void)
{
    fake_flash_reset();
    ops->erase(FWU_RECORD_ADDR, FWU_ERASE_UNIT);
    CHECK(bl_install_pending(ops, kick) == BL_NO_REQUEST);
    CHECK(fake_flash_map(FWU_CORE0_ADDR)[0] == 0x3C);   /* untouched */
}

static void test_install_each_block(void)
{
    const struct { uint32_t id, dest, max, size; } t[] = {
        { FWU_BLOCK_CORE1, FWU_CORE1_ADDR, FWU_CORE1_SIZE, 28672 },
        { FWU_BLOCK_CORE0, FWU_CORE0_ADDR, FWU_CORE0_SIZE, 258658 },
        /* Core0 + DLMS: code in the DLMS block (0x01070000+) installed together */
        { FWU_BLOCK_CORE0, FWU_CORE0_ADDR, FWU_CORE0_SIZE, 0x00068000U + 0x00012345U },
    };
    CHECK(FWU_CORE0_SIZE == 0x000B8000U);  /* 416 KB Core0 + 320 KB DLMS */
    for (size_t i = 0; i < 3; i++)
    {
        uint8_t sha[32];
        uint8_t *img = make_image(t[i].size, (uint8_t)i, sha);
        fake_flash_reset();
        stage(t[i].id, t[i].dest, img, t[i].size, sha);
        gKicks = 0;
        CHECK(bl_install_pending(ops, kick) == BL_INSTALLED);
        CHECK(memcmp(fake_flash_map(t[i].dest), img, t[i].size) == 0);
        CHECK(all_ff(t[i].dest + t[i].size, t[i].max - t[i].size));  /* rest of block erased, no old code left */
        CHECK(record_erased());
        CHECK(gKicks > 0);
        CHECK(bl_install_pending(ops, kick) == BL_NO_REQUEST);    /* not installed twice */
        free(img);
    }
}

static void test_rejected_requests(void)
{
    uint8_t sha[32];
    uint8_t *img = make_image(1000, 7, sha);
    uint8_t bad[32];

    /* staging content does not match the record hash */
    fake_flash_reset();
    memcpy(bad, sha, 32); bad[31] ^= 1;
    stage(FWU_BLOCK_CORE1, FWU_CORE1_ADDR, img, 1000, bad);
    CHECK(bl_install_pending(ops, kick) == BL_REJECTED);
    CHECK(record_erased());
    CHECK(fake_flash_map(FWU_CORE1_ADDR)[0] == 0x3C);       /* destination untouched */

    /* destination does not match the block id */
    fake_flash_reset();
    stage(FWU_BLOCK_CORE1, FWU_CORE0_ADDR, img, 1000, sha);
    CHECK(bl_install_pending(ops, kick) == BL_REJECTED);
    CHECK(fake_flash_map(FWU_CORE0_ADDR)[0] == 0x3C);

    /* block 1 (former DLMS block) is no longer installed on its own */
    fake_flash_reset();
    stage(1, FWU_CORE0_ADDR + 0x00068000U, img, 1000, sha);
    CHECK(bl_install_pending(ops, kick) == BL_REJECTED);
    CHECK(fake_flash_map(FWU_CORE0_ADDR + 0x00068000U)[0] == 0x3C);

    /* unknown block, size 0, size larger than block */
    fake_flash_reset();
    stage(9, FWU_CORE1_ADDR, img, 1000, sha);
    CHECK(bl_install_pending(ops, kick) == BL_REJECTED);
    fake_flash_reset();
    stage(FWU_BLOCK_CORE1, FWU_CORE1_ADDR, img, 0, sha);
    CHECK(bl_install_pending(ops, kick) == BL_REJECTED);

    /* wrong record version */
    fake_flash_reset();
    stage(FWU_BLOCK_CORE1, FWU_CORE1_ADDR, img, 1000, sha);
    {
        static uint32_t page[FWU_PAGE_SIZE / 4];
        memcpy(page, fake_flash_map(FWU_RECORD_ADDR), sizeof(page));
        ((fwu_record_t *)page)->version = 99;
        ops->erase(FWU_RECORD_ADDR, FWU_ERASE_UNIT);
        ops->write_page(FWU_RECORD_ADDR, page);
    }
    CHECK(bl_install_pending(ops, kick) == BL_REJECTED);
    CHECK(fake_flash_map(FWU_CORE1_ADDR)[0] == 0x3C);
    free(img);
}

static void test_interrupted_copy_is_repeated(void)
{
    uint8_t sha[32];
    uint8_t *img = make_image(5000, 3, sha);

    fake_flash_reset();
    stage(FWU_BLOCK_CORE1, FWU_CORE1_ADDR, img, 5000, sha);
    gFakeFlashWritesLeft = 4;                       /* "power lost" after 4 pages */
    CHECK(bl_install_pending(ops, kick) == BL_FLASH_ERROR);
    CHECK(gBlDiag.fail_addr == FWU_CORE1_ADDR + 4U * FWU_PAGE_SIZE);   /* 5th page write failed */
    CHECK(gBlDiag.phase == BL_PHASE_WRITE);
    CHECK(!record_erased());                        /* request kept for next boot */

    gFakeFlashWritesLeft = -1;                      /* next boot */
    CHECK(bl_install_pending(ops, kick) == BL_INSTALLED);
    CHECK(memcmp(fake_flash_map(FWU_CORE1_ADDR), img, 5000) == 0);
    CHECK(record_erased());
    free(img);
}

/* Hardware 2026-12-21: an erase that reported success left old content at
   0x0100BA00, the write ANDed over it and only the final SHA-256 failed */
static void test_erase_not_blank_is_caught(void)
{
    uint8_t sha[32];
    const uint32_t size = 20000;
    uint8_t *img = make_image(size, 5, sha);

    fake_flash_reset();
    stage(FWU_BLOCK_CORE0, FWU_CORE0_ADDR, img, size, sha);
    gFakeFlashSkipEraseAddr = FWU_CORE0_ADDR + 0x3A00U;
    CHECK(bl_install_pending(ops, kick) == BL_FLASH_ERROR);
    CHECK(gBlDiag.phase == BL_PHASE_ERASE_VERIFY);
    CHECK(gBlDiag.fail_addr == FWU_CORE0_ADDR + 0x3A00U);   /* first byte not erased */
    CHECK(!record_erased());
    free(img);
}

static void test_write_readback_is_caught(void)
{
    uint8_t sha[32];
    const uint32_t size = 20000;
    uint8_t *img = make_image(size, 6, sha);

    fake_flash_reset();
    stage(FWU_BLOCK_CORE0, FWU_CORE0_ADDR, img, size, sha);
    gFakeFlashCorruptAddr = FWU_CORE0_ADDR + 0x3C00U;
    CHECK(bl_install_pending(ops, kick) == BL_FLASH_ERROR);
    CHECK(gBlDiag.phase == BL_PHASE_WRITE_VERIFY);
    CHECK(gBlDiag.fail_addr == FWU_CORE0_ADDR + 0x3C00U + 7U);   /* first wrong byte */
    CHECK(!record_erased());
    free(img);
}

/* Long hashes restart the watchdog; same digest as the one-shot call */
static void test_sha_kicks(void)
{
    static uint8_t buf[300000];
    uint8_t d1[32], d2[32];
    for (uint32_t i = 0; i < sizeof(buf); i++) buf[i] = (uint8_t)(i * 7);
    fwu_sha256(buf, sizeof(buf), d1);
    gKicks = 0;
    fwu_sha256_kick(buf, sizeof(buf), d2, kick);
    CHECK(memcmp(d1, d2, 32) == 0);
    CHECK(gKicks >= 4);     /* every 64 KB */
}

static void test_vector_check(void)
{
    CHECK(bl_app_vector_valid(T_SP, 0x01039509));
    CHECK(!bl_app_vector_valid(0xFFFFFFFF, 0xFFFFFFFF));            /* erased */
    CHECK(!bl_app_vector_valid(T_SP, 0x01039508));            /* not Thumb */
    CHECK(!bl_app_vector_valid(T_SP, 0x01000101));            /* reset in bootloader */
    CHECK(!bl_app_vector_valid(T_SP, FWU_CORE0_ADDR + FWU_CORE0_SIZE + 1)); /* outside Core0 */
    CHECK(!bl_app_vector_valid(0x10000000, 0x01039509));            /* SP not in RAM */
    CHECK(!bl_app_vector_valid(FWU_RAM_END + 4U, 0x01039509));            /* SP above RAM */
    CHECK(!bl_app_vector_valid(T_SP + 1U, 0x01039509));            /* SP not aligned */
}

/* Core0 receive (fwu_proto) followed by bootloader install, same flash */
static void test_receive_then_install(void)
{
    uint8_t sha[32], p[4 + FWU_PAGE_SIZE + 40], out[FWU_MAX_FRAME];
    const uint32_t size = 20000;
    uint8_t *img = make_image(size, 9, sha);
    fwu_session_t s;

    fake_flash_reset();
    fwu_session_init(&s, ops);
    p[0] = FWU_BLOCK_CORE0; p[1] = (uint8_t)size; p[2] = (uint8_t)(size >> 8); p[3] = 0; p[4] = 0;
    memcpy(p + 5, sha, 32);
    (void)fwu_session_handle(&s, FWU_T_START, p, 37, out);
    for (uint32_t off = 0; off < size; off += FWU_PAGE_SIZE)
    {
        uint32_t n = (size - off) < FWU_PAGE_SIZE ? (size - off) : FWU_PAGE_SIZE;
        p[0] = (uint8_t)off; p[1] = (uint8_t)(off >> 8); p[2] = (uint8_t)(off >> 16); p[3] = 0;
        memcpy(p + 4, img + off, n);
        (void)fwu_session_handle(&s, FWU_T_DATA, p, (uint16_t)(4 + n), out);
    }
    (void)fwu_session_handle(&s, FWU_T_END, NULL, 0, out);
    CHECK(fwu_session_finished(&s));

    CHECK(bl_install_pending(ops, kick) == BL_INSTALLED);
    CHECK(memcmp(fake_flash_map(FWU_CORE0_ADDR), img, size) == 0);
    free(img);
}

int main(void)
{
    test_no_request();
    test_install_each_block();
    test_rejected_requests();
    test_interrupted_copy_is_repeated();
    test_erase_not_blank_is_caught();
    test_write_readback_is_caught();
    test_sha_kicks();
    test_vector_check();
    test_receive_then_install();
    printf(gFail ? "BL HOST TESTS: %d FAILED\n" : "BL HOST TESTS: ALL PASSED\n", gFail);
    return gFail ? 1 : 0;
}

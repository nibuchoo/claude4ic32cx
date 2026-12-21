#include <string.h>
#include <stdlib.h>
#include "fake_flash.h"
#include "fw_update_if.h"

static uint8_t gStaging[FWU_STAGING_SIZE];
static uint8_t gRecord[FWU_ERASE_UNIT];
static uint8_t gCore0[FWU_CORE0_SIZE];      /* IFLASH0 destination blocks */
static uint8_t gCore1[FWU_CORE1_SIZE];
static uint32_t gErasedTo;          /* staging bytes erased since reset */
static int gEraseSeq, gRecordEraseSeq, gStagingEraseSeq;
bool gFakeFlashFailWrites;
int gFakeFlashWritesLeft = -1;      /* >= 0: fail once this many writes succeeded */
uint32_t gFakeFlashSkipEraseAddr;
uint32_t gFakeFlashCorruptAddr;

static uint8_t *area(uint32_t addr, uint32_t len)
{
    if (addr >= FWU_STAGING_ADDR && addr + len <= FWU_STAGING_ADDR + FWU_STAGING_SIZE) return &gStaging[addr - FWU_STAGING_ADDR];
    if (addr >= FWU_RECORD_ADDR && addr + len <= FWU_RECORD_ADDR + FWU_ERASE_UNIT) return &gRecord[addr - FWU_RECORD_ADDR];
    if (addr >= FWU_CORE0_ADDR && addr + len <= FWU_CORE0_ADDR + FWU_CORE0_SIZE) return &gCore0[addr - FWU_CORE0_ADDR];
    if (addr >= FWU_CORE1_ADDR && addr + len <= FWU_CORE1_ADDR + FWU_CORE1_SIZE) return &gCore1[addr - FWU_CORE1_ADDR];
    abort();    /* access outside IFLASH1 areas is a bug */
}

static bool fake_erase(uint32_t addr, uint32_t len)
{
    if ((addr % FWU_ERASE_UNIT) != 0U || (len % FWU_ERASE_UNIT) != 0U) abort();
    memset(area(addr, len), 0xFF, len);
    if (gFakeFlashSkipEraseAddr >= addr && gFakeFlashSkipEraseAddr < addr + len)
        memset(area(gFakeFlashSkipEraseAddr, FWU_PAGE_SIZE), 0x3C, FWU_PAGE_SIZE);   /* one page stays old */
    gEraseSeq++;
    if (addr == FWU_RECORD_ADDR) gRecordEraseSeq = gEraseSeq;
    else if (addr >= FWU_STAGING_ADDR) { gStagingEraseSeq = gEraseSeq; gErasedTo = addr - FWU_STAGING_ADDR + len; }
    return true;
}

static bool fake_write_page(uint32_t addr, const uint32_t *page)
{
    if ((addr % FWU_PAGE_SIZE) != 0U) abort();
    uint8_t *dst = area(addr, FWU_PAGE_SIZE);
    for (uint32_t i = 0; i < FWU_PAGE_SIZE; i++) if (dst[i] != 0xFF && addr != gFakeFlashSkipEraseAddr) abort();   /* write without erase */
    if (gFakeFlashFailWrites || gFakeFlashWritesLeft == 0) return false;
    if (gFakeFlashWritesLeft > 0) gFakeFlashWritesLeft--;
    if (addr == gFakeFlashSkipEraseAddr) { for (uint32_t i = 0; i < FWU_PAGE_SIZE; i++) dst[i] &= ((const uint8_t *)page)[i]; return true; }   /* NOR: AND */
    memcpy(dst, page, FWU_PAGE_SIZE);
    if (addr == gFakeFlashCorruptAddr) dst[7] ^= 0x40U;
    return true;
}

const uint8_t *fake_flash_map(uint32_t addr) { return area(addr, 1); }

const fwu_flash_ops_t gFakeFlashOps = { fake_erase, fake_write_page, fake_flash_map };

void fake_flash_reset(void)
{
    memset(gStaging, 0xA5, sizeof(gStaging));   /* not erased */
    memset(gRecord, 0xA5, sizeof(gRecord));
    memset(gCore0, 0x3C, sizeof(gCore0));   /* "old firmware" */
    memset(gCore1, 0x3C, sizeof(gCore1));
    gFakeFlashWritesLeft = -1;
    gErasedTo = 0; gEraseSeq = gRecordEraseSeq = gStagingEraseSeq = 0;
    gFakeFlashFailWrites = false;
    gFakeFlashSkipEraseAddr = 0U;
    gFakeFlashCorruptAddr = 0U;
}

uint32_t fake_flash_erased_bytes(uint32_t addr) { return gErasedTo - (addr - FWU_STAGING_ADDR); }

bool fake_flash_erase_order_ok(void) { return gRecordEraseSeq != 0 && gRecordEraseSeq < gStagingEraseSeq; }

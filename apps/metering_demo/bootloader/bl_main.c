/*******************************************************************************
  Bootloader

  File Name:
    bl_main.c

  Summary:
    Installs a staged block update (if requested) and starts Core0.
    Entered either by reset (cold boot) or by a jump from Core0 after a hot
    update of core0 (fw_update_if.h): then Core1 keeps running and must not
    be reset, so a failed copy is repeated in place (bl_run).

  Description:
    Linked at 0x01000000 (32 KB, see build.ps1) with the device default
    startup code; runs on the reset clock, no interrupts are enabled.
      1. bl_install_pending(): update request in IFLASH1 -> verify, copy into
         IFLASH0, verify, clear request (bl_install.c).
      2. Check the Core0 vector table at FWU_CORE0_ADDR and jump to it.
         Core0's Reset_Handler sets VTOR itself.
    The bootloader itself runs from IFLASH0, so every IFLASH0 program/erase
    command is issued and polled from RAM (__longramfunc__): the panel cannot
    be read while it executes a command.
    Reference for the jump: 20251201_MTSH_BL (APP_EXE_FW_1).
 *******************************************************************************/

#include <xc.h>
#include <stddef.h>
#include <sys/attribs.h>
#include "bl_install.h"
#include "fw_update_if.h"

/* The flash layout in fw_update_if.h must fit the device being built for */
_Static_assert((FWU_RECORD_ADDR + FWU_ERASE_UNIT) == (IFLASH1_ADDR + IFLASH1_SIZE),
               "FWU record is not the last erase unit of IFLASH1: wrong layout for this device");
_Static_assert(FWU_STAGING_ADDR >= IFLASH1_ADDR, "FWU staging must be in IFLASH1");
_Static_assert(FWU_RAM_END == (IRAM0_ADDR + IRAM0_SIZE), "FWU_RAM_END does not match IRAM0");

#define BL_FSR_ERRORS   (SEFC_EEFC_FSR_FCMDE_Msk | SEFC_EEFC_FSR_FLOCKE_Msk | SEFC_EEFC_FSR_FLERR_Msk | \
                         SEFC_EEFC_FSR_WPERR_Msk)
#define BL_EPA_32PAGES  (2U)    /* EPA FARG[1:0]: 0 = 8, 1 = 16, 2 = 32, 3 = 64 pages */

/* Issues a flash command and waits for it, all from RAM. If src is not NULL
   the page latch at dst is filled first (write page). Error bits clear on read,
   so they are collected while polling. */
static __longramfunc__ bool lBL_FlashCommand(sefc_registers_t *regs, uint32_t fcmd, uint32_t farg,
                                             volatile uint32_t *dst, const uint32_t *src)
{
    uint32_t fsr, errors = 0U;

    if (src != NULL)
    {
        for (uint32_t i = 0U; i < (FWU_PAGE_SIZE / 4U); i++)
        {
            dst[i] = src[i];
        }
        __DSB();
        __ISB();
    }

    regs->SEFC_EEFC_FCR = SEFC_EEFC_FCR_FKEY_PASSWD | fcmd | SEFC_EEFC_FCR_FARG(farg);
    __DSB();
    /* FRDY is tested on each fresh read: OR-ing reads (as before) let one stale
       FRDY end the wait while the command still ran (hardware 2026-12-18) */
    do
    {
        fsr = regs->SEFC_EEFC_FSR;
        errors |= (fsr & BL_FSR_ERRORS);
    } while ((fsr & SEFC_EEFC_FSR_FRDY_Msk) == 0U);

    return (errors == 0U);
}

static sefc_registers_t *lBL_Panel(uint32_t addr, uint32_t *page)
{
    if (addr >= IFLASH1_ADDR)
    {
        *page = (addr - IFLASH1_ADDR) / FWU_PAGE_SIZE;
        return SEFC1_REGS;
    }
    *page = (addr - IFLASH0_ADDR) / FWU_PAGE_SIZE;
    return SEFC0_REGS;
}

static bool lBL_Erase(uint32_t addr, uint32_t len)
{
    uint32_t page;

    for (uint32_t a = addr; a < (addr + len); a += FWU_LOCK_REGION)
    {
        sefc_registers_t *regs = lBL_Panel(a, &page);
        if (!lBL_FlashCommand(regs, SEFC_EEFC_FCR_FCMD_CLB, page, NULL, NULL))
        {
            return false;
        }
    }
    for (uint32_t a = addr; a < (addr + len); a += FWU_ERASE_UNIT)
    {
        sefc_registers_t *regs = lBL_Panel(a, &page);
        if (!lBL_FlashCommand(regs, SEFC_EEFC_FCR_FCMD_EPA, page | BL_EPA_32PAGES, NULL, NULL))
        {
            return false;
        }
    }
    return true;
}

static bool lBL_WritePage(uint32_t addr, const uint32_t *data)
{
    uint32_t page;
    sefc_registers_t *regs = lBL_Panel(addr, &page);

    return lBL_FlashCommand(regs, SEFC_EEFC_FCR_FCMD_WP, page, (volatile uint32_t *)addr, data);
}

static const uint8_t *lBL_Map(uint32_t addr)
{
    return (const uint8_t *)addr;   /* Cache (CMCC) is not enabled by the bootloader */
}

static const fwu_flash_ops_t gBlFlashOps =
{
    .erase      = lBL_Erase,
    .write_page = lBL_WritePage,
    .map        = lBL_Map,
};

/* Restart both watchdogs; harmless when they are disabled. Core0 configures
   them later (the mode register is not locked here). */
static void lBL_Kick(void)
{
    DWDT_REGS->DWDT_WDT0_CR = DWDT_WDT0_CR_KEY_PASSWD | DWDT_WDT0_CR_WDRSTT_Msk;
    DWDT_REGS->DWDT_WDT1_CR = DWDT_WDT1_CR_KEY_PASSWD | DWDT_WDT1_CR_WDRSTT_Msk;
}

static void lBL_ClearHotFlag(void)
{
    GPBR_REGS->SYS_GPBR[FWU_HOT_GPBR_FLAG] = 0U;
    GPBR_REGS->SYS_GPBR[FWU_HOT_GPBR_CHECK] = 0U;
}

/* Cache off (no-op on a cold boot: the cache is off after reset) */
static void lBL_CacheOff(void)
{
    CMCC0_REGS->CMCC_CTRL &= ~CMCC_CTRL_CEN_Msk;
    while ((CMCC0_REGS->CMCC_SR & CMCC_SR_CSTS_Msk) != 0U)
    {
    }
    CMCC1_REGS->CMCC_CTRL &= ~CMCC_CTRL_CEN_Msk;
    while ((CMCC1_REGS->CMCC_SR & CMCC_SR_CSTS_Msk) != 0U)
    {
    }
}

static void lBL_StartCore0(void)
{
    uint32_t sp = *(volatile const uint32_t *)FWU_CORE0_ADDR;
    uint32_t resetHandler = *(volatile const uint32_t *)(FWU_CORE0_ADDR + 4U);

    if (!bl_app_vector_valid(sp, resetHandler))
    {
        return;
    }

    SCB->VTOR = FWU_CORE0_ADDR;
    __DSB();
    __ISB();
    /* Nothing may use the stack after MSP is changed */
    __asm__ volatile ("msr msp, %0\n\tbx %1" : : "r" (sp), "r" (resetHandler) : "memory");
}

/* Hot update entry (fw_update_if.h): Core0 jumped here with the flag in
   GPBR5/6 and Core1 still running. Without Core1 running (any real reset
   since the jump) the flag is stale and cleared: normal cold boot. */
static bool lBL_HotEntry(void)
{
    bool core1Running = ((RSTC_REGS->RSTC_MR & RSTC_MR_CPROCEN_Msk) != 0U);
    bool hot = fwu_hot_start_valid(GPBR_REGS->SYS_GPBR[FWU_HOT_GPBR_FLAG],
                                   GPBR_REGS->SYS_GPBR[FWU_HOT_GPBR_CHECK], core1Running);
    if (!hot)
    {
        lBL_ClearHotFlag();
    }
    return hot;
}

int main(void)
{
    BL_RESULT result;
    uint32_t attempts;
    bool hot = lBL_HotEntry();

    /* After a hot jump Core0's cache settings are still active: reads of the
       flash just written must not come from the cache */
    lBL_CacheOff();

    BL_ACTION action = bl_run(&gBlFlashOps, lBL_Kick, hot, &result, &attempts);

    /* Diagnostics for Core0 (backup registers survive the jump):
       GPBR0 = 0xB1 marker | hot << 16 | result << 8 | reject bits, GPBR1 = record magic,
       GPBR2 = record size, GPBR3 = fail address, GPBR4 = flash retries */
    GPBR_REGS->SYS_GPBR[0] = 0xB1000000U | (hot ? 0x00010000U : 0U) | ((uint32_t)result << 8) | (gBlDiag.reject & 0xFFU);
    GPBR_REGS->SYS_GPBR[1] = gBlDiag.magic;
    GPBR_REGS->SYS_GPBR[2] = gBlDiag.size;
    GPBR_REGS->SYS_GPBR[3] = gBlDiag.fail_addr;
    GPBR_REGS->SYS_GPBR[4] += (result == BL_FLASH_ERROR) ? attempts : (attempts - 1U);

    if (action == BL_ACT_RESET)
    {
        /* Core0 may be half written: never start it. The request and staging
           are kept, so the install is redone after the reset. A hot update
           only gets here after BL_HOT_ATTEMPTS failed copies; the reset is a
           cold boot (Core1 restarts), so the hot flag goes. GPBR4 counts the
           failed copies (cleared by Core0 once it has printed them). */
        lBL_ClearHotFlag();
        NVIC_SystemReset();
    }

    /* hot: the flag stays in GPBR5/6, Core0 reads it and starts without
       touching Core1 */
    lBL_StartCore0();

    /* Only reached without a valid Core0 */
    lBL_ClearHotFlag();
    while (true)
    {
        lBL_Kick();
    }
}

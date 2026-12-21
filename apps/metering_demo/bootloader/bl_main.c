/*******************************************************************************
  Bootloader

  File Name:
    bl_main.c

  Summary:
    Installs a staged block update (if requested) and starts Core0.

  Description:
    Linked at 0x01000000 (32 KB, see build.ps1) with the device default
    startup code; runs on the reset clock, no interrupts are enabled.
      0. Same SEFC0/SEFC1 (FMR: FWS 7, CLOE) and DWDT setup as Core0, using
         Core0's Harmony plib files (build.ps1), so flash commands run with
         the settings the app uses.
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
#include "plib_sefc0.h"
#include "plib_sefc1.h"
#include "plib_dwdt.h"

/* The flash layout in fw_update_if.h must fit the device being built for */
_Static_assert((FWU_RECORD_ADDR + FWU_ERASE_UNIT) == (IFLASH1_ADDR + IFLASH1_SIZE),
               "FWU record is not the last erase unit of IFLASH1: wrong layout for this device");
_Static_assert(FWU_STAGING_ADDR >= IFLASH1_ADDR, "FWU staging must be in IFLASH1");
_Static_assert((FWU_ERASE_UNIT % FWU_EPA_SIZE) == 0U, "erase unit must be whole EPA commands");
_Static_assert(FWU_RAM_END == (IRAM0_ADDR + IRAM0_SIZE), "FWU_RAM_END does not match IRAM0");

#define BL_FSR_ERRORS   (SEFC_EEFC_FSR_FCMDE_Msk | SEFC_EEFC_FSR_FLOCKE_Msk | SEFC_EEFC_FSR_FLERR_Msk | \
                         SEFC_EEFC_FSR_WPERR_Msk)
#define BL_MAX_TRIES    (3U)    /* installs per request before the bootloader stops */

/* FSR error bits of the first failing flash command (diagnostics) */
static uint32_t gBlFailFsr;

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

    if ((errors != 0U) && (gBlFailFsr == 0U))
    {
        gBlFailFsr = errors;
    }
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

    if (((addr | len) & (FWU_EPA_SIZE - 1U)) != 0U)
    {
        return false;               /* EPA with FARG 2 needs 16-page aligned start */
    }
    for (uint32_t a = addr; a < (addr + len); a += FWU_LOCK_REGION)
    {
        sefc_registers_t *regs = lBL_Panel(a, &page);
        if (!lBL_FlashCommand(regs, SEFC_EEFC_FCR_FCMD_CLB, page, NULL, NULL))
        {
            return false;
        }
    }
    for (uint32_t a = addr; a < (addr + len); a += FWU_EPA_SIZE)
    {
        sefc_registers_t *regs = lBL_Panel(a, &page);
        if (!lBL_FlashCommand(regs, SEFC_EEFC_FCR_FCMD_EPA, page | FWU_EPA_FARG, NULL, NULL))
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

int main(void)
{
    BL_RESULT result;

    SEFC0_Initialize();
    SEFC1_Initialize();
    DWDT_Initialize();

    result = bl_install_pending(&gBlFlashOps, lBL_Kick);

    /* Diagnostics for Core0 / a debugger (backup registers survive reset and the jump),
       GPBRn below = SYS_GPBR[FWU_GPBR_BL + n] (fw_update_if.h):
       GPBR0 = 0xB1 marker | result << 8 | reject bits, GPBR1 = record magic, GPBR2 = record size,
       GPBR3 = fail address, GPBR4 = failed installs, GPBR5 = phase << 24 | FSR error bits,
       GPBR6 = SEFC0 FMR as set up (Harmony: FWS 7 | CLOE).
       Written only when there was a request: after BL_MAX_TRIES failures and a
       reflash (which erases the request), Core0 still prints the last failure. */
    if (result != BL_NO_REQUEST)
    {
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 0U] = 0xB1000000U | ((uint32_t)result << 8) | (gBlDiag.reject & 0xFFU);
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 1U] = gBlDiag.magic;
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 2U] = gBlDiag.size;
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 3U] = gBlDiag.fail_addr;
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 5U] = (gBlDiag.phase << 24) | (gBlFailFsr & 0xFFFFFFU);
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 6U] = SEFC0_REGS->SEFC_EEFC_FMR;
    }

    if (result == BL_FLASH_ERROR)
    {
        /* Core0 may be half written: never start it. The request and staging
           are kept, so the install is redone, at most BL_MAX_TRIES times; then
           the bootloader stops here with the GPBRs for a debugger instead of
           erasing and writing the flash forever. GPBR4 is cleared by Core0
           once it has printed it. */
        GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 4U] += 1U;
        if (GPBR_REGS->SYS_GPBR[FWU_GPBR_BL + 4U] < BL_MAX_TRIES)
        {
            NVIC_SystemReset();
        }
    }
    else
    {
        lBL_StartCore0();
    }

    /* Only reached without a valid Core0, or after BL_MAX_TRIES failed installs */
    while (true)
    {
        lBL_Kick();
    }
}

/*******************************************************************************
  Firmware Update Receiver (Core0)

  File Name:
    app_fwupdate.c

  Summary:
    Console command "FWU": receives a block image over FLEXCOM0 into the
    IFLASH1 staging area.

  Description:
    FLEXCOM0 is also the console, so the transfer runs inside the FWU command:
    while it runs the command processor does not read the port, and the
    binary frames cannot be taken as console input. The command returns after
    END/ABORT or FWU_IDLE_TIMEOUT_MS without data. Other Core0 tasks pause
    during the transfer; interrupts (and Core1 metrology) keep running.
    Protocol and checks are in fwu_proto.c; this file only provides the port
    and the IFLASH1 (SEFC1) access. IFLASH1 is a separate flash panel, so it
    can be programmed while Core0 runs from IFLASH0.
 *******************************************************************************/

#include <string.h>
#include "definitions.h"
#include "app_fwupdate.h"
#include "fwu_proto.h"

/* The flash layout in fw_update_if.h must fit the device (header from device.h) */
_Static_assert((FWU_RECORD_ADDR + FWU_ERASE_UNIT) == (IFLASH1_ADDR + IFLASH1_SIZE),
               "FWU record is not the last erase unit of IFLASH1: device.h and layout disagree");
_Static_assert(FWU_STAGING_ADDR >= IFLASH1_ADDR, "FWU staging must be in IFLASH1 (SEFC1)");
_Static_assert((FWU_ERASE_UNIT % FWU_EPA_SIZE) == 0U, "erase unit must be whole EPA commands");
_Static_assert(FWU_RAM_END == (IRAM0_ADDR + IRAM0_SIZE), "FWU_RAM_END does not match IRAM0");

#define FWU_IDLE_TIMEOUT_MS     (10000U)

#define FWU_FSR_ERRORS  (SEFC_EEFC_FSR_FCMDE_Msk | SEFC_EEFC_FSR_FLOCKE_Msk | \
                         SEFC_EEFC_FSR_FLERR_Msk | SEFC_EEFC_FSR_WPERR_Msk)

/* First flash failure of the command (diagnostics): FSR error bits, address */
static uint32_t gAppFwuFailFsr, gAppFwuFailAddr;

static bool lAPP_FWU_Fail(uint32_t fsr, uint32_t addr)
{
    if (gAppFwuFailAddr == 0U)
    {
        gAppFwuFailFsr = fsr;
        gAppFwuFailAddr = addr;
    }
    return false;
}

/* Issues one SEFC1 command and waits for it. Not the plib busy/error calls:
   they OR every FSR read into a sticky status, so one stale FRDY read ends
   the wait early and any status bit counts as an error. Error bits clear on
   read, so they are collected while polling. */
static bool lAPP_FWU_FlashCommand(uint32_t fcmd, uint32_t addr, uint32_t fargLow)
{
    uint32_t page = (addr - IFLASH1_ADDR) / FWU_PAGE_SIZE;
    uint32_t fsr, errors = 0U;

    SEFC1_REGS->SEFC_EEFC_FCR = SEFC_EEFC_FCR_FKEY_PASSWD | fcmd | SEFC_EEFC_FCR_FARG(page | fargLow);
    __DSB();
    do
    {
        fsr = SEFC1_REGS->SEFC_EEFC_FSR;
        errors |= (fsr & FWU_FSR_ERRORS);
    } while ((fsr & SEFC_EEFC_FSR_FRDY_Msk) == 0U);

    return (errors == 0U) ? true : lAPP_FWU_Fail(errors, addr);
}

static bool lAPP_FWU_Erase(uint32_t addr, uint32_t len)
{
    if (((addr | len) & (FWU_EPA_SIZE - 1U)) != 0U)
    {
        return false;               /* EPA with FARG 2 needs 16-page aligned start */
    }
    for (uint32_t a = addr; a < (addr + len); a += FWU_LOCK_REGION)
    {
        if (!lAPP_FWU_FlashCommand(SEFC_EEFC_FCR_FCMD_CLB, a, 0U))
        {
            return false;
        }
    }
    for (uint32_t a = addr; a < (addr + len); a += FWU_EPA_SIZE)
    {
        DWDT_WDT0_Clear();              /* staging erase alone can outlast WDT0 */
        if (!lAPP_FWU_FlashCommand(SEFC_EEFC_FCR_FCMD_EPA, a, FWU_EPA_FARG))
        {
            return false;
        }
    }
    return true;
}

static const uint8_t *lAPP_FWU_Map(uint32_t addr)
{
    /* Flash content changed behind the cache */
    CMCC_ICacheInvalidateAll();
    CMCC_DCacheInvalidateAll();
    return (const uint8_t *)addr;
}

static bool lAPP_FWU_WritePage(uint32_t addr, const uint32_t *page)
{
    volatile uint32_t *latch = (volatile uint32_t *)addr;

    for (uint32_t i = 0U; i < (FWU_PAGE_SIZE / 4U); i++)
    {
        latch[i] = page[i];             /* fills the page latch buffer */
    }
    __DSB();
    __ISB();
    if (!lAPP_FWU_FlashCommand(SEFC_EEFC_FCR_FCMD_WP, addr, 0U))
    {
        return false;
    }
    /* Read back: a page that does not match must not reach the SHA-256 check */
    if (memcmp(lAPP_FWU_Map(addr), page, FWU_PAGE_SIZE) != 0)
    {
        return lAPP_FWU_Fail(0U, addr);
    }
    return true;
}

static const fwu_flash_ops_t gAppFwuFlashOps =
{
    .erase      = lAPP_FWU_Erase,
    .write_page = lAPP_FWU_WritePage,
    .map        = lAPP_FWU_Map,
};

static uint32_t lAPP_FWU_NowMs(void)
{
    return (uint32_t)((SYS_TIME_Counter64Get() * 1000ULL) / SYS_TIME_FrequencyGet());
}

static void lAPP_FWU_Send(uint8_t *data, size_t len)
{
    while (len > 0U)
    {
        size_t n = FLEXCOM0_USART_Write(data, len);
        data += n;
        len -= n;
    }
}

static void lAPP_FWU_Command(SYS_CMD_DEVICE_NODE *pCmdIO, int argc, char **argv)
{
    static fwu_decoder_t dec;
    static fwu_session_t session;
    static uint8_t frame[FWU_MAX_FRAME];
    uint32_t lastRx;
    uint8_t c;
    /* Diagnostics, printed when the command ends */
    uint32_t rxBytes = 0U, frames = 0U, overruns = 0U, framing = 0U;
    size_t maxBacklog = 0U;

    (void) pCmdIO; (void) argc; (void) argv;
    (void) FLEXCOM0_USART_ErrorGet();   /* start with no stale error */
    gAppFwuFailFsr = 0U;
    gAppFwuFailAddr = 0U;

    fwu_decoder_reset(&dec);
    fwu_session_init(&session, &gAppFwuFlashOps);
    lAPP_FWU_Send(frame, fwu_ready_encode(frame));

    lastRx = lAPP_FWU_NowMs();
    while ((lAPP_FWU_NowMs() - lastRx) < FWU_IDLE_TIMEOUT_MS)
    {
        /* The main loop (APP_DISPLAY_Tasks reloads WDT0, ~9.8 s) is paused for
           the whole transfer, so the command keeps the watchdog alive. */
        DWDT_WDT0_Clear();
        FLEXCOM_USART_ERROR err = FLEXCOM0_USART_ErrorGet();
        if ((err & FLEXCOM_USART_ERROR_OVERRUN) != 0U) { overruns++; }
        if ((err & FLEXCOM_USART_ERROR_FRAMING) != 0U) { framing++; }
        size_t backlog = FLEXCOM0_USART_ReadCountGet();
        if (backlog > maxBacklog) { maxBacklog = backlog; }
        if (FLEXCOM0_USART_Read(&c, 1U) == 0U)
        {
            continue;
        }
        rxBytes++;
        lastRx = lAPP_FWU_NowMs();
        if (fwu_decoder_feed(&dec, c))
        {
            frames++;
            lAPP_FWU_Send(frame, fwu_session_handle(&session, dec.type, dec.buf, dec.len, frame));
            if ((dec.type == FWU_T_ABORT) || fwu_session_finished(&session))
            {
                break;
            }
        }
    }

    while (!FLEXCOM0_USART_TransmitComplete())
    {
    }
    SYS_CONSOLE_Print(SYS_CONSOLE_INDEX_0,
                      "\r\nFWU diag: rx %lu B, frames %lu, bad CRC %lu, OVRE %lu, FRAME %lu, max backlog %u/%u, next offset 0x%lX, flash fail FSR 0x%lX @0x%08lX",
                      (unsigned long)rxBytes, (unsigned long)frames, (unsigned long)dec.crc_errors,
                      (unsigned long)overruns, (unsigned long)framing, (unsigned int)maxBacklog,
                      (unsigned int)FLEXCOM0_USART_ReadFreeBufferCountGet() + (unsigned int)FLEXCOM0_USART_ReadCountGet(),
                      (unsigned long)session.expected, (unsigned long)gAppFwuFailFsr, (unsigned long)gAppFwuFailAddr);
    SYS_CONSOLE_Print(SYS_CONSOLE_INDEX_0, fwu_session_finished(&session) ?
                      "\r\nFWU: image staged, reset to install\r\n" : "\r\nFWU: no image staged\r\n");
}

static const SYS_CMD_DESCRIPTOR gAppFwuCmdTbl[] =
{
    {"FWU", lAPP_FWU_Command, ": Receive firmware block image (use tools/fwupdate.py)"},
};

void APP_FWUPDATE_Initialize(void)
{
    if (!SYS_CMD_ADDGRP(gAppFwuCmdTbl, (int)(sizeof(gAppFwuCmdTbl) / sizeof(gAppFwuCmdTbl[0])), "FWU", ": Firmware update"))
    {
        SYS_CONSOLE_Print(SYS_CONSOLE_INDEX_0, "Failed to create FWU command\r\n");
    }
}

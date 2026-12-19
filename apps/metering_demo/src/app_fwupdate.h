/*******************************************************************************
  Firmware Update Receiver (Core0)

  File Name:
    app_fwupdate.h

  Summary:
    Console command "FWU": receives a block image over FLEXCOM0 into the
    IFLASH1 staging area (see fwu_proto.h, tools/fwupdate.py). With a hot
    update (core0, END flag) it then jumps to the bootloader without a reset,
    so Core1 keeps metering.
 *******************************************************************************/

#ifndef APP_FWUPDATE_H
#define APP_FWUPDATE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

void APP_FWUPDATE_Initialize(void);

/* Hot update of core0 (fw_update_if.h): call first in main(), before
   SYS_Initialize(). Reads and clears the hot flag in GPBR5/6. */
void APP_FWUPDATE_HotStartLatch(void);

/* true: Core0 was started by the bootloader after a hot update and Core1
   kept running. Init code then behaves as after a WDT0 reset: no PMC/RSTC
   setup, no Core1 reset/reload, metrology DRV_METROLOGY_START_SOFT. */
bool APP_FWUPDATE_IsHotStart(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_FWUPDATE_H */

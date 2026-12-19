/*******************************************************************************
  Firmware Update Receiver (Core0)

  File Name:
    app_fwupdate.h

  Summary:
    Console command "FWU": receives a block image over FLEXCOM0 into the
    IFLASH1 staging area (see fwu_proto.h, tools/fwupdate.py).
 *******************************************************************************/

#ifndef APP_FWUPDATE_H
#define APP_FWUPDATE_H

#ifdef __cplusplus
extern "C" {
#endif

void APP_FWUPDATE_Initialize(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_FWUPDATE_H */

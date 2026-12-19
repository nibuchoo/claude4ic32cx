/*******************************************************************************
  DLMS Application

  File Name:
    app_dlms.h

  Summary:
    DLMS communication, run from the Core0 task loop.
 *******************************************************************************/

#ifndef APP_DLMS_H
#define APP_DLMS_H

#ifdef __cplusplus
extern "C" {
#endif

void APP_DLMS_Initialize(void);
void APP_DLMS_Tasks(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_DLMS_H */

/*******************************************************************************
  DLMS Application

  File Name:
    app_dlms.c

  Summary:
    DLMS communication, compiled and linked with Core0.

  Description:
    The linker scripts place the code and constants of this file (app_dlms.o)
    in the DLMS block at 0x01070000 (320 KB, section .dlms); its variables
    share RAM with Core0. It may call any Core0 function directly, so it is
    updated together with Core0 (FWU block core0). Keep the DLMS protocol in
    this one file: only app_dlms.o is placed in the DLMS block.
 *******************************************************************************/

#include "definitions.h"
#include "app_dlms.h"

typedef enum
{
    DLMS_PORT_OPTICAL = 0,      /* IEC 62056-21 optical port */
    DLMS_PORT_UART    = 1,      /* Wired UART communication port */
} DLMS_PORT;

/* TODO: map DLMS_PORT_OPTICAL / DLMS_PORT_UART to their UART drivers.
   Until then no data is exchanged. */
static size_t lAPP_DLMS_PortRead(DLMS_PORT port, uint8_t *buf, size_t max)
{
    (void) port; (void) buf; (void) max;
    return 0U;
}

static size_t lAPP_DLMS_PortWrite(DLMS_PORT port, const uint8_t *buf, size_t len)
{
    (void) port; (void) buf; (void) len;
    return 0U;
}

void APP_DLMS_Initialize(void)
{
    /* TODO: initialize the DLMS server */
}

/* Non-blocking: called every Core0 task loop. Until the DLMS server is
   integrated, bytes received on a port are looped back for bring-up. */
void APP_DLMS_Tasks(void)
{
    static const DLMS_PORT ports[] = { DLMS_PORT_OPTICAL, DLMS_PORT_UART };
    uint8_t buf[64];

    for (size_t i = 0U; i < (sizeof(ports) / sizeof(ports[0])); i++)
    {
        size_t n = lAPP_DLMS_PortRead(ports[i], buf, sizeof(buf));
        if (n > 0U)
        {
            (void) lAPP_DLMS_PortWrite(ports[i], buf, n);
        }
    }
}

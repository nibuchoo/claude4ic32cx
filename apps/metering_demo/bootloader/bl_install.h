/*******************************************************************************
  Bootloader Installer

  File Name:
    bl_install.h

  Summary:
    Installs a staged block image (see src/fw_update_if.h). Hardware
    independent: flash access goes through fwu_flash_ops_t, so the same code
    runs in host tests (tests/fwu_host) and in the bootloader.
 *******************************************************************************/

#ifndef BL_INSTALL_H
#define BL_INSTALL_H

#include <stdint.h>
#include <stdbool.h>
#include "fw_update_if.h"

typedef enum
{
    BL_NO_REQUEST = 0,      /* No valid update request record */
    BL_INSTALLED,           /* Image copied and verified, request cleared */
    BL_REJECTED,            /* Request invalid or staging corrupt: request cleared, nothing changed */
    BL_FLASH_ERROR,         /* Erase/write/verify failed: request kept, retried on next boot */
} BL_RESULT;

/* kick: called between long steps (watchdog restart), may be NULL */
BL_RESULT bl_install_pending(const fwu_flash_ops_t *ops, void (*kick)(void));

/* Why the last bl_install_pending() call decided as it did (diagnostics) */
#define BL_REJ_VERSION  (0x01U)
#define BL_REJ_BLOCK    (0x02U)
#define BL_REJ_DEST     (0x04U)
#define BL_REJ_SIZE     (0x08U)
#define BL_REJ_STAGING  (0x10U)
#define BL_REJ_HASH     (0x20U)

/* BL_FLASH_ERROR: step that failed */
typedef enum
{
    BL_PHASE_NONE = 0,
    BL_PHASE_ERASE,         /* erase command reported an error */
    BL_PHASE_ERASE_VERIFY,  /* erase reported success, unit not blank */
    BL_PHASE_WRITE,         /* write command reported an error */
    BL_PHASE_WRITE_VERIFY,  /* write reported success, page reads back wrong */
    BL_PHASE_HASH,          /* final SHA-256 of the destination */
} BL_PHASE;

typedef struct
{
    uint32_t magic;     /* record magic as read */
    uint32_t size;      /* record size as read */
    uint32_t reject;    /* BL_REJ_* bits when BL_REJECTED */
    uint32_t fail_addr; /* BL_FLASH_ERROR: erase/write address (verify: first wrong byte), 0xFFFFFFFF = final SHA-256 */
    uint32_t phase;     /* BL_FLASH_ERROR: BL_PHASE */
} bl_diag_t;

extern bl_diag_t gBlDiag;

/* Core0 vector table check before jumping: SP inside RAM and word aligned,
   reset handler Thumb and inside the Core0 block */
bool bl_app_vector_valid(uint32_t sp, uint32_t resetHandler);

#endif /* BL_INSTALL_H */

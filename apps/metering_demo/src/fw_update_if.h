/*******************************************************************************
  Firmware Update Interface

  File Name:
    fw_update_if.h

  Summary:
    Flash layout and update request record shared by Core0, the bootloader
    and the PC tool (tools/fwupdate.py).

  Description:
    Core0 receives a block image into the IFLASH1 staging area, checks its
    SHA-256 and then writes an update request record. On the next reset the
    bootloader finds the record, checks the staging SHA-256 again, erases the
    destination block, copies the image, checks the SHA-256 at the destination,
    erases the record and starts Core0.
    Until the copy is confirmed the staging area and the record stay intact,
    so an interrupted copy is simply repeated on the next boot.
    core0 hot update: instead of waiting for a reset, Core0 jumps to the
    bootloader right after END (FWU_END_FLAG_HOT), Core1 keeps running
    (FWU_HOT_* below).
 *******************************************************************************/

#ifndef FW_UPDATE_IF_H
#define FW_UPDATE_IF_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Flash layout (PIC32CX2051MTC128 / PIC32CX2051MTSH128).
   Must match the Core0 linker scripts and tools/fwupdate.py.
 * IFLASH0 0x01000000 1 MB, IFLASH1 0x01100000 1 MB, IRAM0 512 KB
 *   0x01000000  32 KB  Bootloader
 *   0x01008000 736 KB  Core0 block: Core0 416 KB ('rom') + DLMS 320 KB
 *                      ('dlms', app_dlms.o at 0x01070000), one image
 *   0x010C0000  64 KB  Core1 metrology image
 *   0x01100000 736 KB  Staging                 (IFLASH1)
 *   0x011FC000  16 KB  Update request record   (IFLASH1)
 * RAM: Core0 + DLMS 0x20000000-0x2007FFFF */
#define FWU_CORE0_ADDR          (0x01008000UL)
#define FWU_CORE0_SIZE          (0x000B8000UL)  /* 736 KB */
#define FWU_CORE1_ADDR          (0x010C0000UL)
#define FWU_CORE1_SIZE          (0x00010000UL)  /* 64 KB */
#define FWU_STAGING_ADDR        (0x01100000UL)
#define FWU_RECORD_ADDR         (0x011FC000UL)  /* Last erase unit of IFLASH1 */
#define FWU_RAM_START           (0x20000000UL)
#define FWU_RAM_END             (0x20080000UL)  /* End of IRAM0 (512 KB) */

/* Block ids on the wire and in the record. 1 was the separate DLMS block;
   DLMS is part of core0 now and id 1 is rejected. */
typedef enum
{
    FWU_BLOCK_CORE0 = 0,
    FWU_BLOCK_CORE1 = 2,
} FWU_BLOCK;

/* IFLASH1 usage */
#define FWU_PAGE_SIZE           (512UL)         /* Flash write unit */
#define FWU_ERASE_UNIT          (0x4000UL)      /* 16 KB: EPA command, 32 pages (FARG[1:0] = 2) */
#define FWU_LOCK_REGION         (0x2000UL)      /* 8 KB lock regions, unlocked before erase */
#define FWU_STAGING_SIZE        (FWU_CORE0_SIZE) /* Largest block */

/* Update request record at FWU_RECORD_ADDR (erased = no request) */
#define FWU_RECORD_MAGIC        (0x52555746UL)  /* "FWUR" */
#define FWU_RECORD_VERSION      (1UL)

typedef struct
{
    uint32_t magic;             /* FWU_RECORD_MAGIC */
    uint32_t version;           /* FWU_RECORD_VERSION */
    uint32_t block_id;          /* FWU_BLOCK */
    uint32_t dest_addr;         /* Destination block start */
    uint32_t size;              /* Image size in bytes */
    uint32_t staging_addr;      /* FWU_STAGING_ADDR */
    uint8_t  sha256[32];        /* SHA-256 of the image */
} fwu_record_t;

/* Hot update of core0 (Core1 keeps running, see docs/block_partition_design.md 7.6):
   after END with FWU_END_FLAG_HOT, Core0 writes the flag to GPBR5/6 and jumps
   to the bootloader (no reset). The bootloader installs the staged image and
   starts Core0, which then starts like after a WDT0 reset: no PMC/RSTC
   setup, Core1 is not reset or reloaded, metrology is opened with
   DRV_METROLOGY_START_SOFT.
   The flag only counts while Core1 is really running (RSTC_MR.CPROCEN = 1):
   any reset that stopped Core1 (power loss during the install) makes it a
   normal cold start. GPBR0-4 are the bootloader diagnostics. */
#define FWU_HOT_GPBR_FLAG       (5U)            /* GPBR5 = FWU_HOT_MAGIC */
#define FWU_HOT_GPBR_CHECK      (6U)            /* GPBR6 = ~FWU_HOT_MAGIC */
#define FWU_HOT_MAGIC           (0x484F5430U)  /* "HOT0" */
#define FWU_BOOT_ADDR           (0x01000000UL)  /* Bootloader vector table */

/* END payload (optional, 1 byte) */
#define FWU_END_FLAG_HOT        (0x01U)         /* core0 only: jump to the bootloader after END */

static inline bool fwu_hot_start_valid(uint32_t flag, uint32_t check, bool core1Running)
{
    return (flag == FWU_HOT_MAGIC) && (check == (uint32_t)~FWU_HOT_MAGIC) && core1Running;
}

/* Flash access used by the update receiver (Core0) and the installer (bootloader) */
typedef struct
{
    bool (*erase)(uint32_t addr, uint32_t len);             /* addr, len multiples of FWU_ERASE_UNIT */
    bool (*write_page)(uint32_t addr, const uint32_t *page); /* FWU_PAGE_SIZE bytes, page aligned */
    const uint8_t *(*map)(uint32_t addr);                   /* Readable view of flash content */
} fwu_flash_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* FW_UPDATE_IF_H */

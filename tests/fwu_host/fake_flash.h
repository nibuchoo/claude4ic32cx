/* Fake flash for host tests: IFLASH1 staging + record, IFLASH0 destination blocks; NOR semantics
   (erase sets 0xFF, a page may only be written once after erase). */
#ifndef FAKE_FLASH_H
#define FAKE_FLASH_H

#include <stdbool.h>
#include <stdint.h>
#include "fw_update_if.h"

extern const fwu_flash_ops_t gFakeFlashOps;
extern bool gFakeFlashFailWrites;
extern int gFakeFlashWritesLeft;

void fake_flash_reset(void);
const uint8_t *fake_flash_map(uint32_t addr);
uint32_t fake_flash_erased_bytes(uint32_t addr);   /* erased bytes from addr in its area */
bool fake_flash_erase_order_ok(void);              /* record erased before staging on last START */

#endif

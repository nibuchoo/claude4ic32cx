/*******************************************************************************
  Small portable SHA-256 (FIPS 180-4) for firmware image checks.
  No dependencies, so it can also be used by the bootloader.
 *******************************************************************************/

#ifndef FWU_SHA256_H
#define FWU_SHA256_H

#include <stdint.h>
#include <stddef.h>

void fwu_sha256(const uint8_t *data, size_t len, uint8_t digest[32]);

/* Same, calling kick (may be NULL) every 64 KB: watchdog restart during long hashes */
void fwu_sha256_kick(const uint8_t *data, size_t len, uint8_t digest[32], void (*kick)(void));

#endif /* FWU_SHA256_H */

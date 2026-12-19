/*******************************************************************************
  Firmware Update Protocol

  File Name:
    fwu_proto.h

  Summary:
    Hardware independent framing and receive session for block updates.

  Description:
    Frame:  SOF(0xA5) | type | len (LE16) | payload[len] | CRC16 (LE)
            CRC-16/CCITT-FALSE over type, len and payload.
    The PC tool sends one request and waits for the response (stop-and-wait):
      START  block(1) | size(4) | sha256(32)   erase record + staging
      DATA   offset(4) | data(1..512)          offset page aligned, in order;
                                               every chunk but the last is 512 B
      END    [flags(1)]                        check SHA-256, write record;
                                               flags FWU_END_FLAG_HOT (core0 only):
                                               Core0 then jumps to the bootloader
                                               (hot update, Core1 keeps running)
      ABORT  -
    Every request is answered with RESP: req_type | status | expected_offset(4).
    Frames with a bad CRC are dropped; the PC tool resends after a timeout.
    Flash access goes through fwu_flash_ops_t, so this file runs unchanged in
    host tests (tests/fwu_host) and on the target (app_fwupdate.c).
 *******************************************************************************/

#ifndef FWU_PROTO_H
#define FWU_PROTO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "fw_update_if.h"

#define FWU_PROTOCOL_VERSION    (1U)
#define FWU_SOF                 (0xA5U)
#define FWU_FRAME_OVERHEAD      (6U)
#define FWU_MAX_PAYLOAD         (4U + FWU_PAGE_SIZE)
#define FWU_MAX_FRAME           (FWU_MAX_PAYLOAD + FWU_FRAME_OVERHEAD)

/* Frame types */
#define FWU_T_START             (0x01U)
#define FWU_T_DATA              (0x02U)
#define FWU_T_END               (0x03U)
#define FWU_T_ABORT             (0x04U)
#define FWU_T_RESP              (0x80U)
#define FWU_T_READY             (0x81U)

/* Response status */
#define FWU_ST_OK               (0U)
#define FWU_ST_BAD_STATE        (2U)
#define FWU_ST_BAD_PARAM        (3U)
#define FWU_ST_BAD_OFFSET       (4U)
#define FWU_ST_FLASH            (5U)
#define FWU_ST_HASH             (6U)

typedef struct
{
    uint8_t  state;
    uint8_t  type;
    uint16_t len;
    uint16_t idx;
    uint16_t crc;
    uint32_t crc_errors;        /* frames dropped for a bad CRC (diagnostics) */
    uint8_t  buf[FWU_MAX_PAYLOAD];
} fwu_decoder_t;

typedef struct
{
    const fwu_flash_ops_t *ops;
    uint8_t  state;
    uint8_t  block;
    uint32_t dest;
    uint32_t size;
    uint32_t expected;
    uint8_t  sha256[32];
    bool     hot;               /* END asked for a hot update */
    uint32_t page[FWU_PAGE_SIZE / 4U];
} fwu_session_t;

uint16_t fwu_crc16(const uint8_t *data, size_t len);
size_t   fwu_frame_encode(uint8_t type, const uint8_t *payload, uint16_t len, uint8_t *out);
size_t   fwu_ready_encode(uint8_t *out);

void     fwu_decoder_reset(fwu_decoder_t *dec);
bool     fwu_decoder_feed(fwu_decoder_t *dec, uint8_t byte);   /* true: complete frame in dec */

void     fwu_session_init(fwu_session_t *s, const fwu_flash_ops_t *ops);
size_t   fwu_session_handle(fwu_session_t *s, uint8_t type, const uint8_t *payload, uint16_t len, uint8_t *out);
bool     fwu_session_finished(const fwu_session_t *s);         /* record written */
bool     fwu_session_hot_requested(const fwu_session_t *s);    /* finished, END had FWU_END_FLAG_HOT */

#endif /* FWU_PROTO_H */

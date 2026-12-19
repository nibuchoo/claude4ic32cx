/*******************************************************************************
  Firmware Update Protocol (see fwu_proto.h)
 *******************************************************************************/

#include <string.h>
#include "fwu_proto.h"
#include "fwu_sha256.h"

enum { DEC_SOF, DEC_TYPE, DEC_LEN0, DEC_LEN1, DEC_DATA, DEC_CRC0, DEC_CRC1 };
enum { SES_IDLE, SES_RECEIVING, SES_DONE };

static uint16_t lFWU_Crc16Update(uint16_t crc, uint8_t byte)
{
    crc ^= (uint16_t)((uint16_t)byte << 8);
    for (uint8_t i = 0U; i < 8U; i++)
    {
        crc = ((crc & 0x8000U) != 0U) ? (uint16_t)((crc << 1) ^ 0x1021U) : (uint16_t)(crc << 1);
    }
    return crc;
}

uint16_t fwu_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFU;
    for (size_t i = 0U; i < len; i++)
    {
        crc = lFWU_Crc16Update(crc, data[i]);
    }
    return crc;
}

size_t fwu_frame_encode(uint8_t type, const uint8_t *payload, uint16_t len, uint8_t *out)
{
    out[0] = FWU_SOF;
    out[1] = type;
    out[2] = (uint8_t)len;
    out[3] = (uint8_t)(len >> 8);
    if (len > 0U)
    {
        (void) memcpy(&out[4], payload, len);
    }
    uint16_t crc = fwu_crc16(&out[1], (size_t)len + 3U);
    out[4U + len] = (uint8_t)crc;
    out[5U + len] = (uint8_t)(crc >> 8);
    return (size_t)len + FWU_FRAME_OVERHEAD;
}

size_t fwu_ready_encode(uint8_t *out)
{
    uint8_t version = FWU_PROTOCOL_VERSION;
    return fwu_frame_encode(FWU_T_READY, &version, 1U, out);
}

void fwu_decoder_reset(fwu_decoder_t *dec)
{
    dec->state = DEC_SOF;
    dec->crc_errors = 0U;
}

bool fwu_decoder_feed(fwu_decoder_t *dec, uint8_t byte)
{
    bool complete = false;

    switch (dec->state)
    {
        case DEC_SOF:
            if (byte == FWU_SOF)
            {
                dec->crc = 0xFFFFU;
                dec->state = DEC_TYPE;
            }
            break;
        case DEC_TYPE:
            dec->type = byte;
            dec->crc = lFWU_Crc16Update(dec->crc, byte);
            dec->state = DEC_LEN0;
            break;
        case DEC_LEN0:
            dec->len = byte;
            dec->crc = lFWU_Crc16Update(dec->crc, byte);
            dec->state = DEC_LEN1;
            break;
        case DEC_LEN1:
            dec->len |= (uint16_t)((uint16_t)byte << 8);
            dec->crc = lFWU_Crc16Update(dec->crc, byte);
            dec->idx = 0U;
            if (dec->len > FWU_MAX_PAYLOAD)
            {
                dec->state = DEC_SOF;
            }
            else
            {
                dec->state = (dec->len == 0U) ? DEC_CRC0 : DEC_DATA;
            }
            break;
        case DEC_DATA:
            dec->buf[dec->idx++] = byte;
            dec->crc = lFWU_Crc16Update(dec->crc, byte);
            if (dec->idx == dec->len)
            {
                dec->state = DEC_CRC0;
            }
            break;
        case DEC_CRC0:
            dec->idx = byte;    /* low byte of received CRC */
            dec->state = DEC_CRC1;
            break;
        default:    /* DEC_CRC1 */
            complete = (dec->crc == (uint16_t)(dec->idx | ((uint16_t)byte << 8)));
            if (!complete)
            {
                dec->crc_errors++;
            }
            dec->state = DEC_SOF;
            break;
    }
    return complete;
}

void fwu_session_init(fwu_session_t *s, const fwu_flash_ops_t *ops)
{
    s->ops = ops;
    s->state = SES_IDLE;
    s->expected = 0U;
    s->hot = false;
}

bool fwu_session_finished(const fwu_session_t *s)
{
    return (s->state == SES_DONE);
}

bool fwu_session_hot_requested(const fwu_session_t *s)
{
    return (s->state == SES_DONE) && s->hot;
}

static uint32_t lFWU_Get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool lFWU_BlockInfo(uint8_t block, uint32_t *dest, uint32_t *maxSize)
{
    switch (block)
    {
        case FWU_BLOCK_CORE0: *dest = FWU_CORE0_ADDR; *maxSize = FWU_CORE0_SIZE; return true;
        case FWU_BLOCK_CORE1: *dest = FWU_CORE1_ADDR; *maxSize = FWU_CORE1_SIZE; return true;
        default: return false;
    }
}

static uint8_t lFWU_Start(fwu_session_t *s, const uint8_t *p, uint16_t len)
{
    uint32_t dest, maxSize, size;

    s->state = SES_IDLE;
    if ((len != 37U) || !lFWU_BlockInfo(p[0], &dest, &maxSize))
    {
        return FWU_ST_BAD_PARAM;
    }
    size = lFWU_Get32(&p[1]);
    if ((size == 0U) || (size > maxSize) || (size > FWU_STAGING_SIZE))
    {
        return FWU_ST_BAD_PARAM;
    }

    /* Invalidate any pending request before touching the staging area */
    if (!s->ops->erase(FWU_RECORD_ADDR, FWU_ERASE_UNIT) ||
        !s->ops->erase(FWU_STAGING_ADDR, (size + FWU_ERASE_UNIT - 1U) & ~(FWU_ERASE_UNIT - 1U)))
    {
        return FWU_ST_FLASH;
    }

    s->block = p[0];
    s->dest = dest;
    s->size = size;
    s->expected = 0U;
    (void) memcpy(s->sha256, &p[5], 32U);
    s->state = SES_RECEIVING;
    return FWU_ST_OK;
}

static uint8_t lFWU_Data(fwu_session_t *s, const uint8_t *p, uint16_t len)
{
    uint32_t offset, n;

    if (s->state != SES_RECEIVING)
    {
        return FWU_ST_BAD_STATE;
    }
    if ((len < 5U) || (len > FWU_MAX_PAYLOAD))
    {
        return FWU_ST_BAD_PARAM;
    }
    offset = lFWU_Get32(p);
    n = (uint32_t)len - 4U;

    if ((offset < s->expected) && ((offset % FWU_PAGE_SIZE) == 0U))
    {
        return FWU_ST_OK;   /* Resent chunk (response was lost): already written */
    }
    if (offset != s->expected)
    {
        return FWU_ST_BAD_OFFSET;
    }
    if (((offset + n) > s->size) || ((n != FWU_PAGE_SIZE) && ((offset + n) != s->size)))
    {
        return FWU_ST_BAD_PARAM;
    }

    (void) memset(s->page, 0xFF, sizeof(s->page));
    (void) memcpy(s->page, &p[4], n);
    if (!s->ops->write_page(FWU_STAGING_ADDR + offset, s->page))
    {
        s->state = SES_IDLE;    /* Page state unknown: transfer must restart */
        return FWU_ST_FLASH;
    }
    s->expected += n;
    return FWU_ST_OK;
}

static uint8_t lFWU_End(fwu_session_t *s, const uint8_t *p, uint16_t len)
{
    uint8_t digest[32];
    fwu_record_t rec;
    uint8_t flags = (len > 0U) ? p[0] : 0U;

    if (s->state == SES_DONE)
    {
        return FWU_ST_OK;   /* Resent END */
    }
    if ((s->state != SES_RECEIVING) || (s->expected != s->size))
    {
        return FWU_ST_BAD_STATE;
    }
    /* Hot update only for core0: a new Core1 image needs Core1 to be reset */
    if ((len > 1U) || ((flags & ~FWU_END_FLAG_HOT) != 0U) ||
        (((flags & FWU_END_FLAG_HOT) != 0U) && (s->block != (uint8_t)FWU_BLOCK_CORE0)))
    {
        return FWU_ST_BAD_PARAM;
    }

    fwu_sha256(s->ops->map(FWU_STAGING_ADDR), s->size, digest);
    if (memcmp(digest, s->sha256, sizeof(digest)) != 0)
    {
        s->state = SES_IDLE;
        return FWU_ST_HASH;
    }

    rec.magic = FWU_RECORD_MAGIC;
    rec.version = FWU_RECORD_VERSION;
    rec.block_id = s->block;
    rec.dest_addr = s->dest;
    rec.size = s->size;
    rec.staging_addr = FWU_STAGING_ADDR;
    (void) memcpy(rec.sha256, s->sha256, sizeof(rec.sha256));

    (void) memset(s->page, 0xFF, sizeof(s->page));
    (void) memcpy(s->page, &rec, sizeof(rec));
    if (!s->ops->write_page(FWU_RECORD_ADDR, s->page))
    {
        s->state = SES_IDLE;
        return FWU_ST_FLASH;
    }
    s->hot = ((flags & FWU_END_FLAG_HOT) != 0U);
    s->state = SES_DONE;
    return FWU_ST_OK;
}

size_t fwu_session_handle(fwu_session_t *s, uint8_t type, const uint8_t *payload, uint16_t len, uint8_t *out)
{
    uint8_t status;
    uint8_t resp[6];

    switch (type)
    {
        case FWU_T_START: status = lFWU_Start(s, payload, len); break;
        case FWU_T_DATA:  status = lFWU_Data(s, payload, len);  break;
        case FWU_T_END:   status = lFWU_End(s, payload, len);   break;
        case FWU_T_ABORT: s->state = SES_IDLE; status = FWU_ST_OK; break;
        default:          status = FWU_ST_BAD_PARAM;             break;
    }

    resp[0] = type;
    resp[1] = status;
    resp[2] = (uint8_t)s->expected;
    resp[3] = (uint8_t)(s->expected >> 8);
    resp[4] = (uint8_t)(s->expected >> 16);
    resp[5] = (uint8_t)(s->expected >> 24);
    return fwu_frame_encode(FWU_T_RESP, resp, sizeof(resp), out);
}

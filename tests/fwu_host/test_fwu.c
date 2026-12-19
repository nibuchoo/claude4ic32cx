/* Host unit tests for the firmware update protocol (fwu_proto.c, fwu_sha256.c).
   Build and run: tests/fwu_host/run.sh (gcc, e.g. inside WSL). */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "fw_update_if.h"
#include "fwu_proto.h"
#include "fwu_sha256.h"
#include "fake_flash.h"

static int gFail = 0;
#define CHECK(c) do { if (!(c)) { printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); gFail++; } } while (0)

static void hex(const uint8_t *d, size_t n, char *out) { for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", d[i]); }

/* ---- SHA-256 ------------------------------------------------------------ */
static void test_sha256(void)
{
    uint8_t d[32]; char s[65];
    fwu_sha256((const uint8_t *)"abc", 3, d); hex(d, 32, s);
    CHECK(strcmp(s, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);
    fwu_sha256((const uint8_t *)"", 0, d); hex(d, 32, s);
    CHECK(strcmp(s, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    fwu_sha256((const uint8_t *)m, strlen(m), d); hex(d, 32, s);
    CHECK(strcmp(s, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0);
}

/* ---- CRC / framing ------------------------------------------------------ */
static void test_crc_and_frames(void)
{
    CHECK(fwu_crc16((const uint8_t *)"123456789", 9) == 0x29B1);   /* CRC-16/CCITT-FALSE check value */

    uint8_t payload[5] = {1, 2, 3, 4, 5}, frame[32];
    size_t n = fwu_frame_encode(FWU_T_DATA, payload, 5, frame);
    CHECK(n == 5 + FWU_FRAME_OVERHEAD);
    CHECK(frame[0] == FWU_SOF);

    fwu_decoder_t dec; fwu_decoder_reset(&dec);
    /* garbage before the frame must be skipped */
    CHECK(!fwu_decoder_feed(&dec, 'x'));
    CHECK(!fwu_decoder_feed(&dec, 0x00));
    int got = 0;
    for (size_t i = 0; i < n; i++) got += fwu_decoder_feed(&dec, frame[i]);
    CHECK(got == 1);
    CHECK(dec.type == FWU_T_DATA && dec.len == 5 && memcmp(dec.buf, payload, 5) == 0);

    /* corrupted CRC: frame dropped */
    frame[n - 1] ^= 0xFF;
    got = 0;
    for (size_t i = 0; i < n; i++) got += fwu_decoder_feed(&dec, frame[i]);
    CHECK(got == 0);

    /* oversize length: frame dropped, decoder recovers on next good frame */
    uint8_t bad[4] = {FWU_SOF, FWU_T_DATA, 0xFF, 0xFF};
    for (size_t i = 0; i < 4; i++) (void)fwu_decoder_feed(&dec, bad[i]);
    frame[n - 1] ^= 0xFF;
    got = 0;
    for (size_t i = 0; i < n; i++) got += fwu_decoder_feed(&dec, frame[i]);
    CHECK(got == 1);
}

/* ---- Session ------------------------------------------------------------ */
static uint8_t gResp[64];

static uint8_t send(fwu_session_t *s, uint8_t type, const uint8_t *p, uint16_t len, uint32_t *expected)
{
    size_t n = fwu_session_handle(s, type, p, len, gResp);
    fwu_decoder_t dec; fwu_decoder_reset(&dec);
    int got = 0;
    for (size_t i = 0; i < n; i++) got += fwu_decoder_feed(&dec, gResp[i]);
    if (got != 1 || dec.type != FWU_T_RESP || dec.len != 6 || dec.buf[0] != type) return 0xEE;
    if (expected) *expected = (uint32_t)dec.buf[2] | ((uint32_t)dec.buf[3] << 8) | ((uint32_t)dec.buf[4] << 16) | ((uint32_t)dec.buf[5] << 24);
    return dec.buf[1];
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static uint16_t mk_start(uint8_t *p, uint8_t block, uint32_t size, const uint8_t *sha)
{
    p[0] = block; put32(p + 1, size); memcpy(p + 5, sha, 32); return 37;
}

static uint8_t send_data(fwu_session_t *s, const uint8_t *img, uint32_t size, uint32_t off)
{
    uint8_t p[4 + FWU_PAGE_SIZE];
    uint32_t n = (size - off) < FWU_PAGE_SIZE ? (size - off) : FWU_PAGE_SIZE;
    put32(p, off); memcpy(p + 4, img + off, n);
    return send(s, FWU_T_DATA, p, (uint16_t)(4 + n), NULL);
}

static void test_session_full_transfer(void)
{
    const uint32_t size = 1300;     /* not page aligned: last page padded */
    uint8_t img[1300], sha[32], p[64];
    for (uint32_t i = 0; i < size; i++) img[i] = (uint8_t)(i * 7 + 3);
    fwu_sha256(img, size, sha);

    fake_flash_reset();
    fwu_session_t s; fwu_session_init(&s, &gFakeFlashOps);

    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, size, sha), NULL) == FWU_ST_OK);
    CHECK(fake_flash_erased_bytes(FWU_STAGING_ADDR) >= size);
    for (uint32_t off = 0; off < size; off += FWU_PAGE_SIZE) CHECK(send_data(&s, img, size, off) == FWU_ST_OK);
    /* retransmission of an already accepted chunk is acknowledged, not rewritten */
    CHECK(send_data(&s, img, size, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, NULL, 0, NULL) == FWU_ST_OK);
    CHECK(fwu_session_finished(&s));

    CHECK(memcmp(fake_flash_map(FWU_STAGING_ADDR), img, size) == 0);
    CHECK(fake_flash_map(FWU_STAGING_ADDR)[size] == 0xFF);

    fwu_record_t rec; memcpy(&rec, fake_flash_map(FWU_RECORD_ADDR), sizeof(rec));
    CHECK(rec.magic == FWU_RECORD_MAGIC && rec.version == FWU_RECORD_VERSION);
    CHECK(rec.block_id == FWU_BLOCK_CORE1 && rec.dest_addr == FWU_CORE1_ADDR && rec.size == size);
    CHECK(rec.staging_addr == FWU_STAGING_ADDR && memcmp(rec.sha256, sha, 32) == 0);
}

static void test_session_rejects(void)
{
    uint8_t img[600], sha[32], p[128]; uint32_t exp;
    memset(img, 0x5A, sizeof(img));
    fwu_sha256(img, sizeof(img), sha);
    fwu_session_t s;

    /* DATA/END before START */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_BAD_STATE);
    CHECK(send(&s, FWU_T_END, NULL, 0, NULL) == FWU_ST_BAD_STATE);

    /* unknown block, zero size, image larger than block */
    CHECK(send(&s, FWU_T_START, p, mk_start(p, 7, 600, sha), NULL) == FWU_ST_BAD_PARAM);
    /* block 1 (former DLMS block): DLMS is part of core0 now */
    CHECK(send(&s, FWU_T_START, p, mk_start(p, 1, 600, sha), NULL) == FWU_ST_BAD_PARAM);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 0, sha), NULL) == FWU_ST_BAD_PARAM);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, FWU_CORE1_SIZE + 1, sha), NULL) == FWU_ST_BAD_PARAM);
    CHECK(send(&s, FWU_T_START, p, 10, NULL) == FWU_ST_BAD_PARAM);   /* short payload */

    /* skipped chunk -> BAD_OFFSET with the expected offset */
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 600, sha), NULL) == FWU_ST_OK);
    put32(p, 512); memcpy(p + 4, img, 88);
    CHECK(send(&s, FWU_T_DATA, p, 4 + 88, &exp) == FWU_ST_BAD_OFFSET && exp == 0);
    /* END before all data */
    CHECK(send(&s, FWU_T_END, NULL, 0, &exp) == FWU_ST_BAD_STATE);

    /* hash mismatch: no record written */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    uint8_t wrong[32]; memcpy(wrong, sha, 32); wrong[0] ^= 1;
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 600, wrong), NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, NULL, 0, NULL) == FWU_ST_HASH);
    CHECK(fake_flash_map(FWU_RECORD_ADDR)[0] == 0xFF);
    CHECK(!fwu_session_finished(&s));

    /* flash write failure is reported */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 600, sha), NULL) == FWU_ST_OK);
    gFakeFlashFailWrites = true;
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_FLASH);
    gFakeFlashFailWrites = false;

    /* a new START invalidates an old record before erasing staging */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 600, sha), NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, NULL, 0, NULL) == FWU_ST_OK);
    fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 600, sha), NULL) == FWU_ST_OK);
    CHECK(fake_flash_map(FWU_RECORD_ADDR)[0] == 0xFF);
    CHECK(fake_flash_erase_order_ok());

    /* ABORT returns to idle */
    CHECK(send(&s, FWU_T_ABORT, NULL, 0, NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_BAD_STATE);
}

/* END flags byte: hot update (jump to the bootloader) is only for core0 */
static void test_session_hot_end(void)
{
    uint8_t img[600], sha[32], p[64], hot = FWU_END_FLAG_HOT, bad = 0x80;
    memset(img, 0x3C, sizeof(img));
    fwu_sha256(img, sizeof(img), sha);
    fwu_session_t s;

    /* plain END: staged only, no hot request */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE0, 600, sha), NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_OK && send_data(&s, img, 600, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, NULL, 0, NULL) == FWU_ST_OK);
    CHECK(fwu_session_finished(&s) && !fwu_session_hot_requested(&s));

    /* core0 + hot flag: record written and hot requested */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE0, 600, sha), NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_OK && send_data(&s, img, 600, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, &bad, 1, NULL) == FWU_ST_BAD_PARAM);     /* unknown flag bit */
    CHECK(!fwu_session_finished(&s));
    CHECK(send(&s, FWU_T_END, &hot, 1, NULL) == FWU_ST_OK);
    CHECK(fwu_session_finished(&s) && fwu_session_hot_requested(&s));
    CHECK(((const fwu_record_t *)fake_flash_map(FWU_RECORD_ADDR))->magic == FWU_RECORD_MAGIC);

    /* core1 + hot flag: rejected, nothing written; plain END still works (Core1 needs a reset) */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE1, 600, sha), NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_OK && send_data(&s, img, 600, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, &hot, 1, NULL) == FWU_ST_BAD_PARAM);
    CHECK(!fwu_session_finished(&s) && !fwu_session_hot_requested(&s));
    CHECK(fake_flash_map(FWU_RECORD_ADDR)[0] == 0xFF);
    CHECK(send(&s, FWU_T_END, NULL, 0, NULL) == FWU_ST_OK);
    CHECK(fwu_session_finished(&s) && !fwu_session_hot_requested(&s));

    /* hash mismatch with hot flag: no record, no hot request */
    fake_flash_reset(); fwu_session_init(&s, &gFakeFlashOps);
    uint8_t wrong[32]; memcpy(wrong, sha, 32); wrong[5] ^= 1;
    CHECK(send(&s, FWU_T_START, p, mk_start(p, FWU_BLOCK_CORE0, 600, wrong), NULL) == FWU_ST_OK);
    CHECK(send_data(&s, img, 600, 0) == FWU_ST_OK && send_data(&s, img, 600, 512) == FWU_ST_OK);
    CHECK(send(&s, FWU_T_END, &hot, 1, NULL) == FWU_ST_HASH);
    CHECK(!fwu_session_hot_requested(&s));

    /* a new session forgets an earlier hot request */
    fwu_session_init(&s, &gFakeFlashOps);
    CHECK(!fwu_session_hot_requested(&s));
}

/* Hot start flag (GPBR5/6) only counts while Core1 runs */
static void test_hot_start_flag(void)
{
    CHECK(fwu_hot_start_valid(FWU_HOT_MAGIC, ~FWU_HOT_MAGIC, true));
    CHECK(!fwu_hot_start_valid(FWU_HOT_MAGIC, ~FWU_HOT_MAGIC, false));  /* Core1 was reset */
    CHECK(!fwu_hot_start_valid(FWU_HOT_MAGIC, 0U, true));
    CHECK(!fwu_hot_start_valid(0U, 0U, true));
    CHECK(!fwu_hot_start_valid(0xFFFFFFFFU, 0xFFFFFFFFU, true));
}

static void test_ready_frame(void)
{
    uint8_t out[16]; fwu_decoder_t dec; fwu_decoder_reset(&dec);
    size_t n = fwu_ready_encode(out);
    int got = 0;
    for (size_t i = 0; i < n; i++) got += fwu_decoder_feed(&dec, out[i]);
    CHECK(got == 1 && dec.type == FWU_T_READY && dec.len == 1 && dec.buf[0] == FWU_PROTOCOL_VERSION);
}

int main(void)
{
    test_sha256();
    test_crc_and_frames();
    test_ready_frame();
    test_session_full_transfer();
    test_session_rejects();
    test_session_hot_end();
    test_hot_start_flag();
    printf(gFail ? "FWU HOST TESTS: %d FAILED\n" : "FWU HOST TESTS: ALL PASSED\n", gFail);
    return gFail ? 1 : 0;
}

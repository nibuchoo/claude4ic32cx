/* Device simulator for end-to-end tests of tools/fwupdate.py.
   Behaves like the Core0 console + FWU command on stdin/stdout, using the real
   fwu_proto.c on a fake IFLASH1. On exit it writes the record page (512 B)
   followed by the staging area to the file given as argv[1]. */

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "fw_update_if.h"
#include "fwu_proto.h"
#include "fake_flash.h"

static void out(const void *d, size_t n) { (void)!write(1, d, n); }

int main(int argc, char **argv)
{
    char line[16]; size_t ln = 0; uint8_t c;
    static uint8_t frame[FWU_MAX_FRAME];
    fwu_decoder_t dec; fwu_session_t s;

    if (argc < 2) return 2;
    fake_flash_reset();

    /* Console: echo until the "FWU" command line, like SYS_CMD does */
    out("\r\n>", 3);
    while (read(0, &c, 1) == 1)
    {
        out(&c, 1);
        if (c == '\r') { line[ln] = 0; if (strcmp(line, "FWU") == 0) break; ln = 0; out("\r\n>", 3); }
        else if (ln < sizeof(line) - 1) line[ln++] = (char)c;
    }

    out(frame, fwu_ready_encode(frame));
    fwu_decoder_reset(&dec);
    fwu_session_init(&s, &gFakeFlashOps);
    while (read(0, &c, 1) == 1)
    {
        if (fwu_decoder_feed(&dec, c))
        {
            out(frame, fwu_session_handle(&s, dec.type, dec.buf, dec.len, frame));
            if (dec.type == FWU_T_ABORT || fwu_session_finished(&s)) break;
        }
    }
    out("\r\n>", 3);

    FILE *f = fopen(argv[1], "wb");
    if (!f) return 1;
    fwrite(fake_flash_map(FWU_RECORD_ADDR), 1, FWU_PAGE_SIZE, f);
    fwrite(fake_flash_map(FWU_STAGING_ADDR), 1, FWU_STAGING_SIZE, f);
    fclose(f);
    return 0;
}

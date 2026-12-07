/* The firmware's AFSK demodulator (src/services/aprs_demod.c) on the PC: int16 samples (8 kHz, little endian) from
   a file or stdin, each frame out as a hex line. Built by tools/aprs/afsk_c_check.py. */
#include <stdio.h>
#include <stdlib.h>

#include "aprs_demod.h"

static void frame(void *ctx, const uint8_t *f, int n)
{
    (void)ctx;
    for (int i = 0; i < n; i++) {
        printf("%02x", f[i]);
    }
    printf("\n");
}

int main(int argc, char **argv)
{
    FILE *in = (argc > 1) ? fopen(argv[1], "rb") : stdin;
    static aprs_demod d;
    int16_t buf[256];
    size_t n;

    if (!in) {
        return 1;
    }
    aprs_demod_init(&d, frame, NULL);
    while ((n = fread(buf, 2, 256, in)) > 0) {
        aprs_demod_samples(&d, buf, (int)n);
    }
    fprintf(stderr, "frames %u, crc errors %u\n", (unsigned)d.frames, (unsigned)d.crc_errors);
    return 0;
}

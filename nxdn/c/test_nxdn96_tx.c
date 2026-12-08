// Host-only framing probe. Emits one dibit per byte; no modem or radio I/O.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nxdn_core.h"

int main(int argc, char **argv)
{
    if (argc != 6) {
        return 2;
    }
    FILE *in = fopen(argv[1], "rb");
    if (!in) {
        return 2;
    }
    uint16_t src = (uint16_t)atoi(argv[2]), dst = (uint16_t)atoi(argv[3]);
    uint8_t ran = (uint8_t)atoi(argv[4]), type = (uint8_t)atoi(argv[5]);
    nxdn_tx state;
    uint8_t out[2 * NXDN_FRAME_SYMS];
#ifdef NXDN96_PREAMBLE_SYMS
    int n = nxdn_tx_begin96(&state, src, dst, ran, type, out);
#else
    // Exercise the original TX path as the negative control on rx5.
    int n = nxdn_tx_begin(&state, src, dst, ran, type, out);
#endif
    if (fwrite(out, 1, n, stdout) != (size_t)n) {
        return 2;
    }
    uint8_t voice[4][9];
    size_t frames;
    while ((frames = fread(voice, 9, 4, in)) > 0) {
        for (size_t i = frames; i < 4; ++i) {
            memcpy(voice[i], voice[frames - 1], 9);
        }
#ifdef NXDN96_PREAMBLE_SYMS
        n = nxdn_tx_voice96(&state, (const uint8_t (*)[9])voice, out);
#else
        n = nxdn_tx_voice(&state, (const uint8_t (*)[9])voice, out);
#endif
        if (fwrite(out, 1, n, stdout) != (size_t)n) {
            return 2;
        }
    }
    if (ferror(in) || fclose(in)) {
        return 2;
    }
#ifdef NXDN96_PREAMBLE_SYMS
    n = nxdn_tx_end96(&state, out);
#else
    n = nxdn_tx_end(&state, out);
#endif
    return fwrite(out, 1, n, stdout) == (size_t)n ? 0 : 2;
}

/* Host-only raw symbol regression for NXDN96 payload selection. */
#include <stdio.h>
#include "nxdn_core.c" // symbol centres are exact here; capture replay tests actual timing and filtering

static int test_frame(uint8_t lich_value, unsigned voice_half)
{
    static nxdn_rx r;
    nxdn_frame_t f;
    const uint8_t idle[10] = {0x10};
    const uint8_t release[10] = {NXDN_MSG_TX_REL};
    const int levels[4] = {500, 1500, -500, -1500};
    uint8_t mid[144], syms[NXDN_FRAME_SYMS];
    // Voice bits that would incorrectly decode as a CRC-valid FACCH1 if sent through the wrong decoder.
    nxdn_tx_facch1(idle, &mid[(1 - voice_half) * 72]);
    nxdn_tx_facch1(release, &mid[voice_half * 72]);
    nxdn_tx_frame(lich_value, 0xC1, 0, mid, syms);
    nxdn_rx_init_rate(&r, NULL, NULL, true);
    r.period = 2 * ONE;
    for (unsigned j = 0; j < 8; j++) {
        fsk4_put(&r.ring, 0);
    }
    for (unsigned j = 0; j < NXDN_FRAME_SYMS; j++) {
        fsk4_put(&r.ring, levels[syms[j]]);
        fsk4_put(&r.ring, levels[syms[j]]);
    }
    for (unsigned j = 0; j < 8; j++) {
        fsk4_put(&r.ring, 0);
    }
    if (!frame_decode(&r, 8 * ONE, 1, ONE, &f) || !f.lich_ok || !f.sacch_ok || (f.lich != lich_value)) {
        fputs("Invalid test frame\n", stderr);
        return 1;
    }
    const bool idle_payload = NXDN_LICH_FUNC(f.lich) == 3;
    const unsigned want_voice = idle_payload ? 0u : 1u << voice_half;
    const unsigned want_ctrl = idle_payload ? 0u : 1u << (1 - voice_half);
    if (f.halves != want_voice || f.facch_ok != want_ctrl) {
        fprintf(stderr, "LICH %02x: got VCH/FACCH masks %u/%u, expected %u/%u\n", f.lich, f.halves, f.facch_ok,
                want_voice, want_ctrl);
        return 1;
    }
    if (want_voice) {
        uint8_t received[72];
        nxdn_tx_vch(f.vch[voice_half * 2], received);
        nxdn_tx_vch(f.vch[voice_half * 2 + 1], &received[36]);
        if (memcmp(received, &mid[voice_half * 72], sizeof(received)) != 0) {
            fputs("Voice bits were changed\n", stderr);
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    nxdn_rx_opt = 0;
    int failed = test_frame(0x52, 1);
    failed |= test_frame(0x54, 0);
    failed |= test_frame(0x58, 0);
    if (!failed) {
        puts("PASS: raw NXDN96 symbols preserve both mixed-half voice layouts and ignore idle payload.");
    }
    return failed;
}

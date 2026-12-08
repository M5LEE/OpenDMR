/* Host-only exercise of the real playback feeder and queue, with a clock and FIFO seam. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "voice_play.h"

typedef uint32_t TickType_t;
#define MODEM_BEEP_BLOCK 32
#define pdMS_TO_TICKS(n) (n)
static uint32_t ticks, samples[4];
static TickType_t xTaskGetTickCount(void) { return ticks; }
static void p25_ev_log(uint16_t type, uint16_t data) { (void)type; (void)data; }
static void radio_beep_path(bool on) { (void)on; }
static void radio_beep_amp(bool on) { (void)on; }
static void radio_dmr_audio(bool on) { (void)on; }
static void modem_beep(bool on) { (void)on; }
static void leds_green(bool on) { (void)on; }
static bool modem_beep_fifo_full(void) { return ticks % 2 != 0; }
static void modem_beep_write(const uint8_t *block)
{
    for (int i = 0; i < MODEM_BEEP_BLOCK; i += 2) {
        unsigned x = block[i] | ((unsigned)block[i + 1] << 8);
        if (x < 4) {
            samples[x]++;
        }
    }
}

#include "nxdn96_play_test.inc"

static unsigned fails;
#define CHECK(e) do { if (!(e)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #e); fails++; } } while (0)

static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; i++) {
        vTaskDelay(1);
    }
}

static void queue(unsigned frames, int16_t value)
{
    for (unsigned f = 0; f < frames; f++) {
        int16_t *pcm = voice_play_frame();
        CHECK(pcm != NULL);
        if (!pcm) {
            return;
        }
        for (unsigned i = 0; i < VOICE_PLAY_SAMPLES; i++) {
            pcm[i] = value;
        }
        voice_play_put();
    }
}

static void short_call_drains_without_stealing_from_next(const voice_play_cfg_t *c)
{
    voice_play_start(c);
    voice_play_prepare();
    queue(2, 1);
    advance(2);
    voice_play_end(); // fewer than cfg.start frames; amp still waiting
    advance(275);
    CHECK(samples[1] == 2 * VOICE_PLAY_SAMPLES);
    CHECK(voice_play_frame() == c->frames[2]); // producer is free to fill the next slot
    unsigned short_voice = samples[1];
    voice_play_prepare();
    queue(4, 2);
    advance(275);
    voice_play_end();
    CHECK(samples[1] == short_voice && samples[2] == 4 * VOICE_PLAY_SAMPLES);
}

static void call_boundary_cuts_old_queue(const voice_play_cfg_t *c)
{
    memset(samples, 0, sizeof(samples));
    voice_play_start(c);
    voice_play_prepare();
    queue(2, 1);
    voice_play_end();
    advance(2);
#ifdef HAVE_NX96_TAIL
    voice_play_cut();
#endif
    voice_play_prepare();
    queue(4, 3);
    advance(275);
    voice_play_end();
    CHECK(samples[1] == 0 && samples[3] == 4 * VOICE_PLAY_SAMPLES);
}

int main(void)
{
    static int16_t frames[16][VOICE_PLAY_SAMPLES];
    const voice_play_cfg_t c = {.frames = frames, .count = 16, .start = 4, .start_ms = 10,
#ifdef HAVE_NX96_TAIL
                                .finish_short = true,
#endif
    };
    short_call_drains_without_stealing_from_next(&c);
    call_boundary_cuts_old_queue(&c);
    if (!fails) {
        puts("PASS: short-call PCM drains exactly once; interrupted calls cannot leave old samples for the next call.");
    }
    return fails != 0;
}

/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR: the frame buffer in true colour, drawn strip by strip (framebuffer.h). RGB565 for the whole screen would take
 * 150 KB of RAM; one strip of FB_STRIP_HEIGHT rows takes 30 KB, less than the 4 bit palette buffer with its blend
 * tables did (52 KB). The screens draw as before; ui.c draws them once per strip. Measured on the radio: a frame
 * 21 ms on average, 26 ms at most (the palette buffer: 13 ms).
 */

#include <stdbool.h>
#include <string.h>
#include "hw.h"
#include "hal.h"
#include "framebuffer.h"
#include "panel.h"
#include "util.h"

uint16_t fb_strip_buffer[FB_STRIP_HEIGHT * FB_WIDTH] __attribute__((aligned(4))); // read 4 bytes at a time
static int32_t strip_top = 0;
static int32_t strip_bottom = FB_STRIP_HEIGHT;

volatile uint32_t fb_capture_strip = FB_STRIPS;
volatile uint32_t fb_capture_held = FB_STRIPS;

static bool solid_levels = false;

static inline uint16_t *pixel(int32_t x, int32_t y)
{
    return &fb_strip_buffer[((y - strip_top) * FB_WIDTH) + x];
}

// alpha 0 to FB_ALPHA_OPAQUE of fg over bg (native colours: byte swapped)
static uint16_t RAM_CODE blend(uint16_t fg, uint16_t bg, int32_t alpha)
{
    fg = __builtin_bswap16(fg);
    bg = __builtin_bswap16(bg);
    int32_t inv = FB_ALPHA_OPAQUE - alpha;
    uint16_t r = ((((fg >> 11) & 0x1F) * alpha) + (((bg >> 11) & 0x1F) * inv)) / FB_ALPHA_OPAQUE;
    uint16_t g = ((((fg >> 5) & 0x3F) * alpha) + (((bg >> 5) & 0x3F) * inv)) / FB_ALPHA_OPAQUE;
    uint16_t b = (((fg & 0x1F) * alpha) + ((bg & 0x1F) * inv)) / FB_ALPHA_OPAQUE;

    return __builtin_bswap16((r << 11) | (g << 5) | b);
}

// blend() of the last foreground over the last background at each alpha, worked out once: text and shapes are drawn
// over a plain background (a card, a band), the same pair pixel after pixel (each blend pulled apart and put back the
// three channels: the frequency digits and the status bar took half of a frame)
static uint16_t cache_fg = 0;
static uint16_t cache_bg = 0;
static uint32_t cache_valid = 0; // bit per alpha
static uint16_t cache[FB_ALPHA_OPAQUE + 1];

static inline uint16_t RAM_CODE blend_cached(uint16_t fg, uint16_t bg, int32_t alpha)
{
    if ((fg != cache_fg) || (bg != cache_bg)) {
        cache_fg = fg;
        cache_bg = bg;
        cache_valid = 0;
    }
    if ((cache_valid & (1UL << alpha)) == 0) {
        cache[alpha] = blend(fg, bg, alpha);
        cache_valid |= (1UL << alpha);
    }
    return cache[alpha];
}

void fb_strip_begin(int32_t strip)
{
    strip_top = strip * FB_STRIP_HEIGHT;
    strip_bottom = MIN(strip_top + FB_STRIP_HEIGHT, FB_HEIGHT);
}

int32_t fb_strip_top(void)
{
    return strip_top;
}

int32_t fb_strip_bottom(void)
{
    return strip_bottom;
}

bool fb_strip_hits(int32_t y0, int32_t y1)
{
    return (y0 < strip_bottom) && (y1 > strip_top);
}

void RAM_CODE fb_clear(uint16_t colour)
{
    uint32_t both = ((uint32_t)colour << 16) | colour;
    uint32_t *p = (uint32_t *)fb_strip_buffer;

    for (int32_t i = 0; i < (FB_STRIP_HEIGHT * FB_WIDTH) / 2; i++) {
        p[i] = both;
    }
}

void RAM_CODE fb_fill(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t colour)
{
    x0 = CLAMP(x0, 0, FB_WIDTH);
    x1 = CLAMP(x1, 0, FB_WIDTH);
    y0 = CLAMP(y0, strip_top, strip_bottom);
    y1 = CLAMP(y1, strip_top, strip_bottom);

    // two pixels a word (a card's face is most of a strip: a pixel a store took it 1 ms)
    uint32_t both = ((uint32_t)colour << 16) | colour;

    for (int32_t y = y0; y < y1; y++) {
        uint16_t *p = pixel(x0, y);
        int32_t x = x0;

        if ((x < x1) && (((uintptr_t)p & 2) != 0)) {
            *p++ = colour;
            x++;
        }

        uint32_t *w = (uint32_t *)p;

        for (; (x + 1) < x1; x += 2) {
            *w++ = both;
        }
        if (x < x1) {
            *(uint16_t *)w = colour;
        }
    }
}

void RAM_CODE fb_set_pixel(int32_t x, int32_t y, uint16_t colour)
{
    if ((x >= 0) && (x < FB_WIDTH) && (y >= strip_top) && (y < strip_bottom)) {
        *pixel(x, y) = colour;
    }
}

void RAM_CODE fb_blend_pixel(int32_t x, int32_t y, uint16_t colour, int32_t alpha)
{
    if ((alpha <= 0) || (x < 0) || (x >= FB_WIDTH) || (y < strip_top) || (y >= strip_bottom)) {
        return;
    }

    uint16_t *p = pixel(x, y);

    *p = (alpha >= FB_ALPHA_OPAQUE) ? colour : blend_cached(colour, *p, alpha);
}

void RAM_CODE fb_blend_span(int32_t x0, int32_t x1, int32_t y, uint16_t colour, int32_t alpha)
{
    x0 = MAX(x0, 0);
    x1 = MIN(x1, FB_WIDTH);
    if ((alpha <= 0) || (x0 >= x1) || (y < strip_top) || (y >= strip_bottom)) {
        return;
    }
    uint16_t *p = pixel(x0, y);

    if (alpha >= FB_ALPHA_OPAQUE) {
        for (int32_t x = x0; x < x1; x++) {
            *p++ = colour;
        }
        return;
    }
    // the background is mostly plain: its blend worked out again only where it changes
    uint16_t under = (uint16_t)~*p;
    uint16_t over = 0;

    for (int32_t x = x0; x < x1; x++, p++) {
        if (*p != under) {
            under = *p;
            over = blend(colour, under, alpha);
        }
        *p = over;
    }
}

void RAM_CODE fb_blend_column(int32_t x, int32_t y0, int32_t y1, uint16_t colour, int32_t alpha)
{
    y0 = MAX(y0, strip_top);
    y1 = MIN(y1, strip_bottom);
    if ((alpha <= 0) || (x < 0) || (x >= FB_WIDTH) || (y0 >= y1)) {
        return;
    }
    uint16_t *p = pixel(x, y0);
    uint16_t c = (alpha >= FB_ALPHA_OPAQUE) ? colour : blend(colour, *p, alpha);

    for (int32_t y = y0; y < y1; y++, p += FB_WIDTH) {
        *p = c;
    }
}

void RAM_CODE fb_draw_row(int32_t x, int32_t y, const uint16_t *pixels, int32_t w)
{
    int32_t x0 = MAX(x, 0);
    int32_t x1 = MIN(x + w, FB_WIDTH);

    if ((y >= strip_top) && (y < strip_bottom) && (x0 < x1)) {
        memcpy(pixel(x0, y), &pixels[x0 - x], (size_t)(x1 - x0) * sizeof(uint16_t));
    }
}

void fb_set_solid_levels(bool on)
{
    solid_levels = on;
}

// A font level 1..15 of colour over the pixel
static inline void RAM_CODE level_pixel(uint16_t *p, uint16_t colour, uint32_t level, bool solid)
{
    if (solid) {
        if (level >= 8) {
            *p = colour;
        }
    } else if (level >= 15) {
        *p = colour;
    } else {
        *p = blend_cached(colour, *p, (int32_t)((level * FB_ALPHA_OPAQUE) / 15));
    }
}

// A level 1..15 as an alpha of FB_ALPHA_OPAQUE: (level * 16) / 15 is the level itself up to 14, 15 opaque
#define LEVEL_ALPHA(level) (((level) >= 15) ? FB_ALPHA_OPAQUE : (int32_t)(level))

void RAM_CODE fb_draw_levels(int32_t x0, int32_t y0, const uint8_t *levels, int32_t width, int32_t height,
                             uint16_t colour)
{
    int32_t bytes_per_row = (width + 1) >> 1;
    // the rows in the strip and the columns on the screen, worked out once (not a pixel at a time)
    int32_t gy0 = MAX(0, strip_top - y0);
    int32_t gy1 = MIN(height, strip_bottom - y0);
    int32_t gx0 = MAX(0, -x0);
    int32_t gx1 = MIN(width, FB_WIDTH - x0);
    bool solid = solid_levels;
    // the blends over the last background met, kept here (a glyph is mostly over one plain colour): a level and the
    // pixel under it give the colour without pulling the channels apart
    uint16_t under = 0;
    uint32_t valid = 0; // bit per alpha, for under
    uint16_t blended[FB_ALPHA_OPAQUE + 1];

    for (int32_t gy = gy0; gy < gy1; gy++) {
        const uint8_t *row = levels + (gy * bytes_per_row);
        uint16_t *p = pixel(x0 + gx0, y0 + gy);

        for (int32_t gx = gx0; gx < gx1; gx++, p++) {
            uint8_t two = row[gx >> 1];

            if (two == 0) { // both pixels of the byte empty (most of a glyph's box)
                if ((gx & 1) == 0) {
                    gx++;
                    p++;
                }
                continue;
            }

            uint32_t level = (gx & 1) ? (two & 0x0F) : (two >> 4);

            if (level == 0) {
                continue;
            }
            if (solid) {
                if (level >= 8) {
                    *p = colour;
                }
                continue;
            }
            if (level >= 15) {
                *p = colour;
                continue;
            }
            if (*p != under) {
                under = *p;
                valid = 0;
            }
            if ((valid & (1UL << level)) == 0) {
                blended[level] = blend(colour, under, LEVEL_ALPHA(level));
                valid |= (1UL << level);
            }
            *p = blended[level];
        }
    }
}

void RAM_CODE fb_draw_level(int32_t x, int32_t y, uint16_t colour, uint8_t level)
{
    if ((level != 0) && (x >= 0) && (x < FB_WIDTH) && (y >= strip_top) && (y < strip_bottom)) {
        level_pixel(pixel(x, y), colour, level, false);
    }
}

// What the LCD shows: a hash of each 32 pixels (64 bytes) of each row as it was sent (a copy of the screen doesn't
// fit in RAM), so only what changed is sent, as the stock firmware writes only what changes
#define SEG_PIXELS 32
#define ROW_SEGS   ((FB_WIDTH + SEG_PIXELS - 1) / SEG_PIXELS)
static uint32_t sent_seg_hash[FB_HEIGHT][ROW_SEGS];
static uint8_t row_sent_valid[(FB_HEIGHT + 7) / 8]; // 0 at start: the first frame sends everything

static uint32_t RAM_CODE seg_hash(const uint16_t *p, int32_t pixels)
{
    const uint32_t *w = (const uint32_t *)p;
    uint32_t h = 2166136261u;

    for (pixels >>= 1; pixels > 0; pixels--) { // FNV-1a over the words
        h = (h ^ *w++) * 16777619u;
    }
    return h;
}

// Pixels [x0, x1) x [y0, y1) of the strip
static void RAM_CODE send_rect(int32_t x0, int32_t x1, int32_t y0, int32_t y1)
{
    uint8_t opts_x[] = {(x0 >> 8), (x0 & 0xFF), ((x1 - 1) >> 8), ((x1 - 1) & 0xFF)};
    uint8_t opts_y[] = {(y0 >> 8), (y0 & 0xFF), ((y1 - 1) >> 8), ((y1 - 1) & 0xFF)};

    panel_write_cmd_data(PANEL_CMD_CASET, opts_x, sizeof(opts_x));
    panel_write_cmd_data(PANEL_CMD_RASET, opts_y, sizeof(opts_y));
    panel_write_cmd(PANEL_CMD_RAMWR);
    for (int32_t y = y0; y < y1; y++) {
        const uint16_t *p = pixel(x0, y);

        for (int32_t x = x0; x < x1; x++, p++) {
            panel_write_data(*p & 0xFF);
            panel_write_data(*p >> 8);
        }
    }
}

// Runs of changed rows of the strip, each sent as the rectangle around their changed segments. The bus is taken: the
// keypad scan uses LCD_DB0 - DB4 (keys.c)
void RAM_CODE fb_flush(void)
{
    int32_t run_start = -1;
    int32_t run_x0 = FB_WIDTH;
    int32_t run_x1 = 0;

    panel_bus_take();
    for (int32_t y = strip_top; y <= strip_bottom; y++) {
        int32_t x0 = FB_WIDTH;
        int32_t x1 = 0;

        if (y < strip_bottom) {
            bool valid = ((row_sent_valid[y >> 3] >> (y & 7)) & 1) != 0;

            for (int32_t seg = 0; seg < ROW_SEGS; seg++) {
                int32_t s0 = seg * SEG_PIXELS;
                int32_t len = MIN(SEG_PIXELS, FB_WIDTH - s0);
                uint32_t h = seg_hash(pixel(s0, y), len);

                if (!valid || (h != sent_seg_hash[y][seg])) {
                    sent_seg_hash[y][seg] = h;
                    x0 = MIN(x0, s0);
                    x1 = MAX(x1, s0 + len);
                }
            }
            row_sent_valid[y >> 3] |= (1 << (y & 7));
        }
        if (x0 < x1) {
            if (run_start < 0) {
                run_start = y;
            }
            run_x0 = MIN(run_x0, x0);
            run_x1 = MAX(run_x1, x1);
        } else if (run_start >= 0) {
            send_rect(run_x0, run_x1, run_start, y);
            run_start = -1;
            run_x0 = FB_WIDTH;
            run_x1 = 0;
        }
    }
    panel_bus_give();
}

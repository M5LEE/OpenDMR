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
 * OpenDMR: the frame buffer in true colour, drawn window by window (framebuffer.h). RGB565 for the whole screen would
 * take 150 KB of RAM; the window buffer takes 30 KB. A frame is first drawn with nothing written: each drawing call
 * only goes into a hash of each tile it touches. The tiles whose hash differs from the last frame's are the ones that
 * changed; only they are drawn and sent, in windows around them.
 *
 * Why not the whole screen each time: the display's bus and the drawing near the transmitter's audio put a pulse on
 * the FM transmission (a full frame each second for the transmit timer: about 8 dB over the noise a second, measured
 * at the receiver; the timer's tiles alone: not measurable, as v0.11.0).
 */

#include <stdbool.h>
#include <string.h>
#include "hw.h"
#include "hal.h"
#include "framebuffer.h"
#include "panel.h"
#include "util.h"

uint16_t fb_window_buffer[FB_WINDOW_PIXELS] __attribute__((aligned(4))); // read 4 bytes at a time

// The window drawn now: pixels [left, right) x [top, bottom), stored rows of (right - left) pixels
static int32_t win_left = 0;
static int32_t win_right = FB_WIDTH;
static int32_t win_top = 0;
static int32_t win_bottom = FB_STRIP_HEIGHT;

volatile uint32_t fb_capture_strip = FB_STRIPS;
volatile uint32_t fb_capture_held = FB_STRIPS;

static bool solid_levels = false;

static inline uint16_t *pixel(int32_t x, int32_t y)
{
    return &fb_window_buffer[((y - win_top) * (win_right - win_left)) + (x - win_left)];
}

/* The tiles: what each frame draws in each, as a hash */

#define TILE_COUNT (FB_TILE_COLS * FB_TILE_ROWS)
#define HASH_START 2166136261u // FNV-1a
#define HASH_PRIME 16777619u
#define MAX_WINDOWS 24 // more: the whole screen in full width strips

static bool hashing = false;
static uint32_t tile_hash[TILE_COUNT];  // this frame's, while it is hashed
static uint32_t tile_shown[TILE_COUNT]; // what the display shows
static bool shown_valid = false;        // false: the display shows nothing known (at start, fb_invalidate())

typedef struct {
    int16_t left, top, right, bottom;
} window_t;

static window_t windows[MAX_WINDOWS]; // the windows of this frame (fb_next_window())
static int32_t window_count = 0;
static int32_t window_next = 0;

static inline uint32_t mix(uint32_t h, uint32_t v)
{
    return (h ^ v) * HASH_PRIME;
}

uint32_t fb_hash_key(uint32_t kind, int32_t a, int32_t b, int32_t c, int32_t d, uint32_t e)
{
    uint32_t h = mix(HASH_START, kind);

    h = mix(h, (uint32_t)a);
    h = mix(h, (uint32_t)b);
    h = mix(h, (uint32_t)c);
    h = mix(h, (uint32_t)d);
    return mix(h, e);
}

static uint32_t bytes_hash(uint32_t h, const uint8_t *p, int32_t n)
{
    while (n-- > 0) {
        h = mix(h, *p++);
    }
    return h;
}

enum { // the kinds of drawing call (FB_KEY_CHAR: font.c)
    KEY_CLEAR = 1,
    KEY_FILL,
    KEY_PIXEL,
    KEY_BLEND_PIXEL,
    KEY_BLEND_SPAN,
    KEY_BLEND_COLUMN,
    KEY_ROW,
    KEY_LEVELS,
    KEY_LEVEL,
};

bool fb_hashing(void)
{
    return hashing;
}

void fb_hash_rect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t key)
{
    x0 = MAX(x0, 0);
    y0 = MAX(y0, 0);
    x1 = MIN(x1, FB_WIDTH);
    y1 = MIN(y1, FB_HEIGHT);
    if ((x0 >= x1) || (y0 >= y1)) {
        return;
    }
    for (int32_t ty = y0 / FB_TILE_H; ty <= ((y1 - 1) / FB_TILE_H); ty++) {
        uint32_t *row = &tile_hash[ty * FB_TILE_COLS];

        for (int32_t tx = x0 / FB_TILE_W; tx <= ((x1 - 1) / FB_TILE_W); tx++) {
            row[tx] = mix(row[tx], key);
        }
    }
}

static void set_window(int32_t left, int32_t top, int32_t right, int32_t bottom)
{
    win_left = left;
    win_right = right;
    win_top = top;
    win_bottom = bottom;
}

void fb_hash_begin(void)
{
    for (int32_t t = 0; t < TILE_COUNT; t++) {
        tile_hash[t] = HASH_START;
    }
    hashing = true;
    set_window(0, 0, FB_WIDTH, FB_HEIGHT); // the whole screen: every part of it is drawn (fb_window_rows())
}

// Dirty tiles one tile apart are drawn as one: a window costs a draw of the whole screen's layout
static uint32_t close_gaps(uint32_t mask)
{
    return mask | ((mask >> 1) & (mask << 1));
}

static int32_t widest_run(uint32_t mask)
{
    int32_t widest = 0;
    int32_t run = 0;

    for (int32_t c = 0; c < FB_TILE_COLS; c++) {
        run = ((mask >> c) & 1) ? (run + 1) : 0;
        widest = MAX(widest, run);
    }
    return widest;
}

static int32_t tile_x(int32_t col)
{
    return MIN(col * FB_TILE_W, FB_WIDTH);
}

static void plan_strips(void)
{
    window_count = 0;
    for (int32_t strip = 0; strip < FB_STRIPS; strip++) {
        windows[window_count++] = (window_t){0, (int16_t)(strip * FB_STRIP_HEIGHT), FB_WIDTH,
                                             (int16_t)MIN((strip + 1) * FB_STRIP_HEIGHT, FB_HEIGHT)};
    }
}

// Runs of tile rows with dirty tiles; in each, a window for each run of dirty columns, as tall as the buffer allows
static void plan_windows(const uint8_t dirty[FB_TILE_ROWS])
{
    window_count = 0;
    for (int32_t r = 0; r < FB_TILE_ROWS;) {
        if (dirty[r] == 0) {
            r++;
            continue;
        }
        int32_t r0 = r;
        uint32_t mask = 0;

        while ((r < FB_TILE_ROWS) && (dirty[r] != 0)) {
            uint32_t m = close_gaps(mask | dirty[r]);

            if ((mask != 0) && ((widest_run(m) * FB_TILE_W * (r + 1 - r0) * FB_TILE_H) > FB_WINDOW_PIXELS)) {
                break;
            }
            mask = m;
            r++;
        }
        for (int32_t c = 0; c < FB_TILE_COLS;) {
            if (((mask >> c) & 1) == 0) {
                c++;
                continue;
            }
            int32_t c0 = c;

            while ((c < FB_TILE_COLS) && ((mask >> c) & 1)) {
                c++;
            }
            if (window_count == MAX_WINDOWS) {
                plan_strips();
                return;
            }
            windows[window_count++] = (window_t){(int16_t)tile_x(c0), (int16_t)(r0 * FB_TILE_H), (int16_t)tile_x(c),
                                                 (int16_t)MIN(r * FB_TILE_H, FB_HEIGHT)};
        }
    }
}

void fb_hash_end(void)
{
    uint8_t dirty[FB_TILE_ROWS];

    hashing = false;
    for (int32_t r = 0; r < FB_TILE_ROWS; r++) {
        dirty[r] = 0;
        for (int32_t c = 0; c < FB_TILE_COLS; c++) {
            int32_t t = (r * FB_TILE_COLS) + c;

            if (!shown_valid || (tile_hash[t] != tile_shown[t])) {
                dirty[r] |= (uint8_t)(1 << c);
                tile_shown[t] = tile_hash[t];
            }
        }
    }
    shown_valid = true;
    plan_windows(dirty);
    window_next = 0;
}

bool fb_next_window(void)
{
    if (window_next >= window_count) {
        return false;
    }
    const window_t *w = &windows[window_next++];

    set_window(w->left, w->top, w->right, w->bottom);
    return true;
}

void fb_invalidate(void)
{
    shown_valid = false;
}

void fb_strip_begin(int32_t strip)
{
    set_window(0, strip * FB_STRIP_HEIGHT, FB_WIDTH, MIN((strip + 1) * FB_STRIP_HEIGHT, FB_HEIGHT));
}

int32_t fb_window_top(void)
{
    return win_top;
}

int32_t fb_window_bottom(void)
{
    return win_bottom;
}

bool fb_window_rows(int32_t y0, int32_t y1)
{
    return (y0 < win_bottom) && (y1 > win_top);
}

bool fb_window_hits(int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    return (x0 < win_right) && (x1 > win_left) && (y0 < win_bottom) && (y1 > win_top);
}

/* Drawing: in the window; while hashing, only the tiles' hashes */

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

void RAM_CODE fb_clear(uint16_t colour)
{
    if (hashing) {
        fb_hash_rect(0, 0, FB_WIDTH, FB_HEIGHT, fb_hash_key(KEY_CLEAR, 0, 0, 0, 0, colour));
        return;
    }
    uint32_t both = ((uint32_t)colour << 16) | colour;
    uint32_t *p = (uint32_t *)fb_window_buffer;
    int32_t words = ((win_bottom - win_top) * (win_right - win_left)) / 2; // the windows are an even width

    for (int32_t i = 0; i < words; i++) {
        p[i] = both;
    }
}

void RAM_CODE fb_fill(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t colour)
{
    x0 = CLAMP(x0, win_left, win_right);
    x1 = CLAMP(x1, win_left, win_right);
    y0 = CLAMP(y0, win_top, win_bottom);
    y1 = CLAMP(y1, win_top, win_bottom);
    if (hashing) {
        fb_hash_rect(x0, y0, x1, y1, fb_hash_key(KEY_FILL, x0, y0, x1, y1, colour));
        return;
    }

    // two pixels a word (a card's face is most of a window: a pixel a store took it 1 ms)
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

static inline bool in_window(int32_t x, int32_t y)
{
    return (x >= win_left) && (x < win_right) && (y >= win_top) && (y < win_bottom);
}

void RAM_CODE fb_set_pixel(int32_t x, int32_t y, uint16_t colour)
{
    if (!in_window(x, y)) {
        return;
    }
    if (hashing) {
        fb_hash_rect(x, y, x + 1, y + 1, fb_hash_key(KEY_PIXEL, x, y, 0, 0, colour));
        return;
    }
    *pixel(x, y) = colour;
}

void RAM_CODE fb_blend_pixel(int32_t x, int32_t y, uint16_t colour, int32_t alpha)
{
    if ((alpha <= 0) || !in_window(x, y)) {
        return;
    }
    if (hashing) {
        fb_hash_rect(x, y, x + 1, y + 1, fb_hash_key(KEY_BLEND_PIXEL, x, y, alpha, 0, colour));
        return;
    }

    uint16_t *p = pixel(x, y);

    *p = (alpha >= FB_ALPHA_OPAQUE) ? colour : blend_cached(colour, *p, alpha);
}

void RAM_CODE fb_blend_span(int32_t x0, int32_t x1, int32_t y, uint16_t colour, int32_t alpha)
{
    x0 = MAX(x0, win_left);
    x1 = MIN(x1, win_right);
    if ((alpha <= 0) || (x0 >= x1) || (y < win_top) || (y >= win_bottom)) {
        return;
    }
    if (hashing) {
        fb_hash_rect(x0, y, x1, y + 1, fb_hash_key(KEY_BLEND_SPAN, x0, x1, y, alpha, colour));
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
    y0 = MAX(y0, win_top);
    y1 = MIN(y1, win_bottom);
    if ((alpha <= 0) || (x < win_left) || (x >= win_right) || (y0 >= y1)) {
        return;
    }
    if (hashing) {
        fb_hash_rect(x, y0, x + 1, y1, fb_hash_key(KEY_BLEND_COLUMN, x, y0, y1, alpha, colour));
        return;
    }
    uint16_t *p = pixel(x, y0);
    int32_t stride = win_right - win_left;

    if (alpha >= FB_ALPHA_OPAQUE) {
        for (int32_t y = y0; y < y1; y++, p += stride) {
            *p = colour;
        }
        return;
    }
    // the background is mostly plain: its blend worked out again only where it changes (the same pixels whatever row
    // the window starts at)
    uint16_t under = (uint16_t)~*p;
    uint16_t over = 0;

    for (int32_t y = y0; y < y1; y++, p += stride) {
        if (*p != under) {
            under = *p;
            over = blend(colour, under, alpha);
        }
        *p = over;
    }
}

void RAM_CODE fb_draw_row(int32_t x, int32_t y, const uint16_t *pixels, int32_t w)
{
    int32_t x0 = MAX(x, win_left);
    int32_t x1 = MIN(x + w, win_right);

    if ((y < win_top) || (y >= win_bottom) || (x0 >= x1)) {
        return;
    }
    if (hashing) { // the pixels themselves: the same row may hold another picture
        uint32_t key = bytes_hash(fb_hash_key(KEY_ROW, x0, x1, y, 0, 0), (const uint8_t *)&pixels[x0 - x],
                                  (x1 - x0) * (int32_t)sizeof(uint16_t));

        fb_hash_rect(x0, y, x1, y + 1, key);
        return;
    }
    memcpy(pixel(x0, y), &pixels[x0 - x], (size_t)(x1 - x0) * sizeof(uint16_t));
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
    // the rows and the columns in the window, worked out once (not a pixel at a time)
    int32_t gy0 = MAX(0, win_top - y0);
    int32_t gy1 = MIN(height, win_bottom - y0);
    int32_t gx0 = MAX(0, win_left - x0);
    int32_t gx1 = MIN(width, win_right - x0);
    bool solid = solid_levels;

    if ((gy0 >= gy1) || (gx0 >= gx1)) {
        return;
    }
    if (hashing) { // the levels themselves: a buffer filled again for each glyph (font_cjk.c)
        uint32_t key = bytes_hash(fb_hash_key(KEY_LEVELS, x0, y0, width, height, colour ^ ((uint32_t)solid << 16)),
                                  levels, bytes_per_row * height);

        fb_hash_rect(x0 + gx0, y0 + gy0, x0 + gx1, y0 + gy1, key);
        return;
    }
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
    if ((level == 0) || !in_window(x, y)) {
        return;
    }
    if (hashing) {
        fb_hash_rect(x, y, x + 1, y + 1, fb_hash_key(KEY_LEVEL, x, y, level, 0, colour));
        return;
    }
    level_pixel(pixel(x, y), colour, level, false);
}

// The window to the display. The bus is taken: the keypad scan uses LCD_DB0 - DB4 (keys.c)
void RAM_CODE fb_flush(void)
{
    uint8_t opts_x[] = {(win_left >> 8), (win_left & 0xFF), ((win_right - 1) >> 8), ((win_right - 1) & 0xFF)};
    uint8_t opts_y[] = {(win_top >> 8), (win_top & 0xFF), ((win_bottom - 1) >> 8), ((win_bottom - 1) & 0xFF)};
    const uint16_t *p = fb_window_buffer;
    int32_t pixels = (win_bottom - win_top) * (win_right - win_left);

    if (pixels <= 0) {
        return;
    }
    panel_bus_take();
    panel_write_cmd_data(PANEL_CMD_CASET, opts_x, sizeof(opts_x));
    panel_write_cmd_data(PANEL_CMD_RASET, opts_y, sizeof(opts_y));
    panel_write_cmd(PANEL_CMD_RAMWR);
    for (int32_t i = 0; i < pixels; i++, p++) {
        panel_write_data(*p & 0xFF);
        panel_write_data(*p >> 8);
    }
    panel_bus_give();
}

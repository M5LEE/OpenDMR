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

#ifndef DM32_FRAMEBUFFER_H
#define DM32_FRAMEBUFFER_H

#include <stdbool.h>
#include <stdint.h>

// The 240 x 320 LCD in true colour (docs/ui-design.md, 6.1). A whole frame in RGB565 (150 KB) doesn't fit in RAM, so
// the screen is drawn in windows of at most FB_WINDOW_PIXELS pixels: the UI (ui.c) draws the screen once per window,
// each drawing function writes only the pixels in the window, and each window is sent.
// Colours are in the native format (byte swapped BGR565, panel_rgb888_to_native()), as the theme stores them.
#define FB_WIDTH               240
#define FB_HEIGHT              320
#define FB_STRIP_HEIGHT        64
#define FB_STRIPS              ((FB_HEIGHT + FB_STRIP_HEIGHT - 1) / FB_STRIP_HEIGHT)
#define FB_WINDOW_PIXELS       (FB_STRIP_HEIGHT * FB_WIDTH) // the window buffer: a full width strip, or a taller narrow one
#define FB_TILE_W              32                           // what changed is found per tile
#define FB_TILE_H              8
#define FB_TILE_COLS           ((FB_WIDTH + FB_TILE_W - 1) / FB_TILE_W)
#define FB_TILE_ROWS           ((FB_HEIGHT + FB_TILE_H - 1) / FB_TILE_H)
#define FB_ALPHA_OPAQUE        16                           // alpha of fb_blend_pixel(): 0 (nothing) to 16 (the colour)
#define FB_PALETTE_IMAGE_BYTES ((FB_WIDTH * FB_HEIGHT) / 2) // a 4 bit palette image of the screen (boot image)

// A frame (ui.c): fb_hash_begin(), the screen drawn with nothing written (each drawing call only noted in a hash of
// each tile it touches), fb_hash_end(); then, while fb_next_window(), the screen drawn again and fb_flush(). Only the
// tiles whose drawing calls changed since the last frame are in the windows: the screens draw everything each time,
// and what they draw the same way is neither drawn again nor sent.
void fb_hash_begin(void);
void fb_hash_end(void);
bool fb_next_window(void); // the next window to draw; false: the frame is done
void fb_invalidate(void);  // the next frame drawn whole (the display shows something else)
// While hashing: font.c notes a character without unpacking its glyph (a Han glyph read from the SPI flash): a key
// of the call (its kind and arguments) into the tiles of pixels [x0, x1) x [y0, y1)
#define FB_KEY_CHAR 0x100
bool fb_hashing(void);
uint32_t fb_hash_key(uint32_t kind, int32_t a, int32_t b, int32_t c, int32_t d, uint32_t e);
void fb_hash_rect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t key);

void fb_strip_begin(int32_t strip); // a full width strip as the window (screenshots: every strip drawn)
int32_t fb_window_top(void);        // the rows of the window: [top, bottom)
int32_t fb_window_bottom(void);
// Rows [y0, y1) reach into the window: a part of the screen that doesn't is skipped whole (its text laid out, its
// values formatted: the screen is drawn once per window)
bool fb_window_rows(int32_t y0, int32_t y1);
bool fb_window_hits(int32_t x0, int32_t y0, int32_t x1, int32_t y1); // pixels [x0, x1) x [y0, y1) reach into it

void fb_clear(uint16_t colour);                                                // the whole window
void fb_fill(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t colour); // pixels [x0, x1) x [y0, y1), clipped
void fb_set_pixel(int32_t x, int32_t y, uint16_t colour);
void fb_blend_pixel(int32_t x, int32_t y, uint16_t colour, int32_t alpha); // colour over what is there (anti-aliasing)
// Pixels [x0, x1) of row y, colour over what is there at alpha, in one go (translucent fills); clipped
void fb_blend_span(int32_t x0, int32_t x1, int32_t y, uint16_t colour, int32_t alpha);
// Rows [y0, y1) of column x, colour at alpha over what is there (a blend worked out again only where it changes)
void fb_blend_column(int32_t x, int32_t y0, int32_t y1, uint16_t colour, int32_t alpha);
// A row of an image, w pixels in the native format, at x, y (the boot image, photos)
void fb_draw_row(int32_t x, int32_t y, const uint16_t *pixels, int32_t w);

// Font pixels: levels 0 (nothing) to 15 (the colour) blended over what is there. Small text (fb_set_solid_levels())
// drawn solid, a level of half or more the colour: sharper on this screen. The Han glyphs (fb_draw_level()) are
// always anti-aliased: thin strokes vanish when solid (#316)
void fb_set_solid_levels(bool on);
void fb_draw_levels(int32_t x0, int32_t y0, const uint8_t *levels, int32_t width, int32_t height,
                    uint16_t colour); // 2 a byte, rows of (width + 1) / 2 bytes
void fb_draw_level(int32_t x, int32_t y, uint16_t colour, uint8_t level);

// Sends the window to the display
void fb_flush(void);

// Screenshots over the cable (tools/debug/fshot.py): the UI draws the frame in full width strips and holds the strip
// asked for in fb_window_buffer after its flush until the tool has read it (ui.c)
extern volatile uint32_t fb_capture_strip; // set by the tool: the strip to hold (FB_STRIPS: none)
extern volatile uint32_t fb_capture_held;  // the strip held now (FB_STRIPS: none); the tool then sets fb_capture_strip
                                           // to FB_STRIPS to let it go
extern uint16_t fb_window_buffer[FB_WINDOW_PIXELS];

#endif /* DM32_FRAMEBUFFER_H */

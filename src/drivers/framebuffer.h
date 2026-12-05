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
// the screen is drawn in horizontal strips of FB_STRIP_HEIGHT rows: the UI (ui.c) draws the screen once per strip,
// each drawing function writes only the rows of the current strip, and each strip is sent where it changed.
// Colours are in the native format (byte swapped BGR565, panel_rgb888_to_native()), as the theme stores them.
#define FB_WIDTH               240
#define FB_HEIGHT              320
#define FB_STRIP_HEIGHT        64
#define FB_STRIPS              ((FB_HEIGHT + FB_STRIP_HEIGHT - 1) / FB_STRIP_HEIGHT)
#define FB_ALPHA_OPAQUE        16                           // alpha of fb_blend_pixel(): 0 (nothing) to 16 (the colour)
#define FB_PALETTE_IMAGE_BYTES ((FB_WIDTH * FB_HEIGHT) / 2) // a 4 bit palette image of the screen (boot image)

// A frame: fb_strip_begin() for each strip from 0, then draw everything and fb_flush() (ui.c)
void fb_strip_begin(int32_t strip);
int32_t fb_strip_top(void); // the rows of the current strip: [top, bottom)
int32_t fb_strip_bottom(void);
// Rows [y0, y1) reach into the current strip: a part of the screen that doesn't is skipped whole (its text laid out,
// its values formatted: the screen is drawn once per strip)
bool fb_strip_hits(int32_t y0, int32_t y1);

void fb_clear(uint16_t colour);                                                // the whole strip
void fb_fill(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t colour); // pixels [x0, x1) x [y0, y1), clipped
void fb_set_pixel(int32_t x, int32_t y, uint16_t colour);
void fb_blend_pixel(int32_t x, int32_t y, uint16_t colour, int32_t alpha); // colour over what is there (anti-aliasing)
// Pixels [x0, x1) of row y, colour over what is there at alpha, in one go (translucent fills); clipped
void fb_blend_span(int32_t x0, int32_t x1, int32_t y, uint16_t colour, int32_t alpha);
// Rows [y0, y1) of column x, colour at alpha over a plain background (its first row's): one blend for them all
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

// Sends the display what changed in the current strip: unchanged pixels are never sent
void fb_flush(void);

// Screenshots over the cable (tools/debug/fshot.py): the UI holds the strip asked for in fb_strip_buffer after its
// flush until the tool has read it (ui.c)
extern volatile uint32_t fb_capture_strip; // set by the tool: the strip to hold (FB_STRIPS: none)
extern volatile uint32_t fb_capture_held;  // the strip held now (FB_STRIPS: none); the tool then sets fb_capture_strip
                                           // to FB_STRIPS to let it go
extern uint16_t fb_strip_buffer[FB_STRIP_HEIGHT * FB_WIDTH];

#endif /* DM32_FRAMEBUFFER_H */

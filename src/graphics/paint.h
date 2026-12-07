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

#ifndef DM32_PAINT_H
#define DM32_PAINT_H

// Drawing in true colour (framebuffer.h): colours as native values (theme_colour(), paint_rgb(), paint_mix()), alpha 0
// (nothing) to FB_ALPHA_OPAQUE over what is there. The card style of the screens (docs/ui-design.md): rounded boxes
// with anti-aliased corners, colour edges, the signal meter's gradient.

#include <stdbool.h>
#include <stdint.h>

uint16_t paint_rgb(uint32_t rgb888);                   // 0xRRGGBB to the native format
uint16_t paint_mix(uint16_t a, uint16_t b, int32_t t); // a to b, t 0 (a) to 256 (b)

void paint_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t colour, int32_t alpha);
// Rows from top to bottom colour (the bands: the status bar, the bottom bar, list titles)
void paint_vgradient(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t top, uint16_t bottom);
// A box with its corners cut at 45 degrees by r (cards, chips, tiles: cheaper than round ones); a pill (r half its
// height: switches) round and anti-aliased. Only its columns [clip_x0, clip_x1) (a card's colour edge: its left part)
void paint_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour, int32_t alpha);
void paint_round_rect_cols(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour, int32_t alpha,
                           int32_t clip_x0, int32_t clip_x1);
// The signal meter's colour at pos (0 to 256 along the S units): green to yellow
uint16_t paint_meter_colour(int32_t pos);
// A bar of the meter: green to yellow up to over_x (S9), then over (the dB over S9, red); lit to `lit` pixels from x,
// the rest a faint tint of the same colours
void paint_meter_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha, int32_t over_x,
                     uint16_t over);
// The same upright, from the bottom: green to yellow up to over_h pixels high, then over; lit to `lit` pixels high
void paint_meter_column(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha, int32_t over_h,
                        uint16_t over);

#endif

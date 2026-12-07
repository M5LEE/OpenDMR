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
 * OpenDMR: drawing in true colour (paint.h).
 */

#include "framebuffer.h"
#include "panel.h"
#include "util.h"
#include "paint.h"

uint16_t paint_rgb(uint32_t rgb888)
{
    return panel_rgb888_to_native(rgb888);
}

// Native colours are byte swapped BGR565: mixed per channel after swapping
uint16_t paint_mix(uint16_t a, uint16_t b, int32_t t)
{
    uint16_t x = __builtin_bswap16(a);
    uint16_t y = __builtin_bswap16(b);
    int32_t r = ((int32_t)((x >> 11) & 0x1F) * (256 - t) + (int32_t)((y >> 11) & 0x1F) * t) >> 8;
    int32_t g = ((int32_t)((x >> 5) & 0x3F) * (256 - t) + (int32_t)((y >> 5) & 0x3F) * t) >> 8;
    int32_t bl = ((int32_t)(x & 0x1F) * (256 - t) + (int32_t)(y & 0x1F) * t) >> 8;

    return __builtin_bswap16((uint16_t)((r << 11) | (g << 5) | bl));
}

void paint_fill(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t colour, int32_t alpha)
{
    int32_t y0 = MAX(y, fb_window_top());
    int32_t y1 = MIN(y + h, fb_window_bottom());

    if (alpha >= FB_ALPHA_OPAQUE) {
        fb_fill(x, y0, x + w, y1, colour);
        return;
    }
    for (int32_t yy = y0; yy < y1; yy++) {
        fb_blend_span(x, x + w, yy, colour, alpha);
    }
}

void paint_vgradient(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t top, uint16_t bottom)
{
    int32_t y0 = MAX(y, fb_window_top());
    int32_t y1 = MIN(y + h, fb_window_bottom());

    for (int32_t yy = y0; yy < y1; yy++) {
        fb_fill(x, yy, x + w, yy + 1, paint_mix(top, bottom, (h > 1) ? (((yy - y) * 256) / (h - 1)) : 0));
    }
}

// Coverage (0 - 256) of a corner pixel whose centre is dx, dy (in quarter pixels) from the corner's centre, for a
// radius r_q (quarter pixels): full inside r - 0.5 px, none outside r + 0.5 px, linear in the squared distance between
static int32_t corner_coverage(int32_t dx_q, int32_t dy_q, int32_t r_q)
{
    int32_t d2 = (dx_q * dx_q) + (dy_q * dy_q);
    int32_t inner = (r_q - 2) * (r_q - 2);
    int32_t outer = (r_q + 2) * (r_q + 2);

    if (d2 <= inner) {
        return 256;
    }
    if (d2 >= outer) {
        return 0;
    }
    return ((outer - d2) * 256) / (outer - inner);
}

// Columns [x0, x1) of a row in colour at alpha: a fill when opaque, else blended pixel by pixel
static void span(int32_t x0, int32_t x1, int32_t yy, uint16_t colour, int32_t alpha)
{
    if (x0 >= x1) {
        return;
    }
    if (alpha >= FB_ALPHA_OPAQUE) {
        fb_fill(x0, yy, x1, yy + 1, colour);
        return;
    }
    fb_blend_span(x0, x1, yy, colour, alpha);
}

// The corner pixels [from, to) of a row: dx of each from the corner's centre (quarter pixels), its coverage
static void corner_pixels(int32_t from, int32_t to, int32_t centre_q, int32_t dy, int32_t r, int32_t yy,
                          uint16_t colour, int32_t alpha)
{
    for (int32_t xx = from; xx < to; xx++) {
        int32_t dx = (xx * 4) + 2 - centre_q;
        int32_t cover = corner_coverage((dx < 0) ? -dx : dx, dy, r * 4);

        if (cover > 0) {
            fb_blend_pixel(xx, yy, colour, (alpha * cover) >> 8);
        }
    }
}

// A rectangle with its corners cut at 45 degrees by r: each row's inset straight (no coverage worked out)
static void paint_chamfer_rect_cols(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour,
                                    int32_t alpha, int32_t clip_x0, int32_t clip_x1)
{
    int32_t y0 = MAX(y, fb_window_top());
    int32_t y1 = MIN(y + h, fb_window_bottom());

    for (int32_t yy = y0; yy < y1; yy++) {
        int32_t from_edge = MIN(yy - y, (y + h - 1) - yy); // rows from the top or bottom edge
        int32_t inset = MAX(0, r - from_edge - 1);

        span(MAX(x + inset, clip_x0), MIN(x + w - inset, clip_x1), yy, colour, alpha);
    }
}

// Each row: the corners' pixels worked out one by one, the run between them filled at once (a card is mostly the
// run: drawing it pixel by pixel took a frame from 28 to over 100 ms). Only the pills (r half the height) are round:
// the rest chamfered
void paint_round_rect_cols(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour, int32_t alpha,
                           int32_t clip_x0, int32_t clip_x1)
{
    if ((2 * r) < MIN(w, h)) { // not a pill: chamfered corners (round ones cost a frame 4 ms)
        paint_chamfer_rect_cols(x, y, w, h, r, colour, alpha, clip_x0, clip_x1);
        return;
    }
    int32_t y0 = MAX(y, fb_window_top());
    int32_t y1 = MIN(y + h, fb_window_bottom());
    int32_t cx0 = MAX(x, clip_x0);
    int32_t cx1 = MIN(x + w, clip_x1);

    r = MIN(r, MIN(w, h) / 2);
    for (int32_t yy = y0; yy < y1; yy++) {
        // the row's distance into a corner (0: none), in quarter pixels from the corner's centre
        int32_t dy = 0;

        if (yy < (y + r)) {
            dy = ((y + r) - yy) * 4 - 2;
        } else if (yy >= (y + h - r)) {
            dy = (yy - (y + h - r)) * 4 + 2;
        }
        if (dy == 0) {
            span(cx0, cx1, yy, colour, alpha);
            continue;
        }
        corner_pixels(cx0, MIN(x + r, cx1), (x + r) * 4, dy, r, yy, colour, alpha);
        span(MAX(x + r, cx0), MIN(x + w - r, cx1), yy, colour, alpha);
        corner_pixels(MAX(x + w - r, cx0), cx1, (x + w - r) * 4, dy, r, yy, colour, alpha);
    }
}

void paint_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t colour, int32_t alpha)
{
    paint_round_rect_cols(x, y, w, h, r, colour, alpha, 0, FB_WIDTH);
}

#define METER_GREEN  0x34C759
#define METER_YELLOW 0xFFCC00

uint16_t paint_meter_colour(int32_t pos)
{
    static uint16_t green, yellow;

    if (green == 0) {
        green = paint_rgb(METER_GREEN);
        yellow = paint_rgb(METER_YELLOW);
    }
    return paint_mix(green, yellow, CLAMP(pos, 0, 256));
}

void paint_meter_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha, int32_t over_x,
                     uint16_t over)
{
    if ((y + h <= fb_window_top()) || (y >= fb_window_bottom()) || (w <= 0)) {
        return;
    }
    for (int32_t i = 0; i < w; i++) {
        uint16_t c = (i < over_x) ? paint_meter_colour((i * 256) / MAX(1, over_x)) : over;

        // a column on the plain card or background: one blend for its rows
        fb_blend_column(x + i, y, y + h, c, (i < lit) ? FB_ALPHA_OPAQUE : unlit_alpha);
    }
}

void paint_meter_column(int32_t x, int32_t y, int32_t w, int32_t h, int32_t lit, int32_t unlit_alpha, int32_t over_h,
                        uint16_t over)
{
    int32_t y0 = MAX(y, fb_window_top());
    int32_t y1 = MIN(y + h, fb_window_bottom());

    for (int32_t row = y0; row < y1; row++) {
        int32_t i = (y + h - 1) - row; // from the bottom
        uint16_t c = (i < over_h) ? paint_meter_colour((i * 256) / MAX(1, over_h)) : over;

        fb_blend_span(x, x + w, row, c, (i < lit) ? FB_ALPHA_OPAQUE : unlit_alpha);
    }
}

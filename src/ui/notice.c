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
 * OpenDMR, UI: the notice bubble (ui_notify() in ui.h, shown by the UI task over the screen on top), as the toasts of
 * the phone apps: a white box in the middle of the screen, the same on every theme (seen over any screen), the kind's
 * badge on top (a circle of its colour: done green, an error or a transmission red, the rest blue; the icon white in
 * it), the dark text centred under it. A faint shadow under it on a light theme.
 */

#include <stddef.h>
#include <stdio.h>
#include "framebuffer.h"
#include "theme.h"
#include "draw.h"
#include "paint.h"
#include "widgets.h"
#include "fonts.h"
#include "ui.h"

#define WIDTH_MIN   180
#define WIDTH_MAX   (FB_WIDTH - (2 * WIDGET_SAFE))
#define PADDING_X   20
#define PADDING_TOP 14
#define PADDING_BOT 12
#define ICON_H      44 // the kind's badge: a circle of its colour, the icon white in it
#define ICON_GAP    10
#define LINE_GAP    2
#define RADIUS      4 // a small cut, as the chips and tags (10 was too large for a box this size)
#define SHADOW      3  // under it, light themes: faint
#define SHADOW_ALPHA 5 // of FB_ALPHA_OPAQUE
#define FACE        0xFFFFFF // white on every theme: seen over any screen
#define INK         0x1C1C1E // the text: dark on the white
#define HUE_OK      0x34C759
#define HUE_ERROR   0xFF453A
#define HUE_INFO    0x0A84FF
#define TEXT_SIZE   96

// A line 4 pixels wide (draw_line()'s thick one is 2 x 2: four of them)
static void wide_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, theme_colour_t colour)
{
    for (int32_t dy = -1; dy <= 1; dy += 2) {
        for (int32_t dx = -1; dx <= 1; dx += 2) {
            draw_line(x0 + dx, y0 + dy, x1 + dx, y1 + dy, colour, true);
        }
    }
}

// The sides of a ring round (cx, cy), radius r, 3 pixels wide: "( )", the waves of the transmit icon
static void wave(int32_t cx, int32_t cy, int32_t r, uint16_t c)
{
    for (int32_t y = -r - 1; y <= r + 1; y++) {
        for (int32_t x = -r - 1; x <= r + 1; x++) {
            int32_t d2 = (x * x) + (y * y);
            int32_t ax = (x < 0) ? -x : x;
            int32_t ay = (y < 0) ? -y : y;

            if (((4 * d2) >= (((2 * r) - 3) * ((2 * r) - 3))) && ((4 * d2) <= (((2 * r) + 3) * ((2 * r) + 3))) &&
                ((ax * 5) > (ay * 6))) {
                fb_fill(cx + x, cy + y, cx + x + 1, cy + y + 1, c);
            }
        }
    }
}

// The kind's icon, centred on (cx, cy), about 30 pixels high, its lines 4 pixels wide
static void icon(ui_notice_kind_t kind, int32_t cx, int32_t cy, theme_colour_t colour)
{
    switch (kind) {
        case UI_NOTICE_UNLOCK: // a tick, as UI_NOTICE_OK (the padlock is on the status bar; locked: the i below)
        case UI_NOTICE_OK: // a tick
            wide_line(cx - 12, cy + 1, cx - 4, cy + 9, colour);
            wide_line(cx - 4, cy + 9, cx + 12, cy - 9, colour);
            break;
        case UI_NOTICE_ERROR: // a cross
            wide_line(cx - 10, cy - 10, cx + 10, cy + 10, colour);
            wide_line(cx - 10, cy + 10, cx + 10, cy - 10, colour);
            break;
        case UI_NOTICE_TX: { // an antenna: the mast, its tip, two waves each side
            uint16_t c = theme_colour(colour);

            fb_fill(cx - 2, cy - 4, cx + 2, cy + 15, c);
            draw_fill_circle(cx, cy - 6, 4 * 4, colour);
            wave(cx, cy - 6, 9, c);
            wave(cx, cy - 6, 15, c);
            break;
        }
        case UI_NOTICE_MAIL: { // an envelope: its outline, the flap
            uint16_t c = theme_colour(colour);

            fb_fill(cx - 17, cy - 12, cx + 17, cy - 8, c);
            fb_fill(cx - 17, cy + 8, cx + 17, cy + 12, c);
            fb_fill(cx - 17, cy - 12, cx - 13, cy + 12, c);
            fb_fill(cx + 13, cy - 12, cx + 17, cy + 12, c);
            wide_line(cx - 14, cy - 9, cx, cy + 3, colour);
            wide_line(cx, cy + 3, cx + 14, cy - 9, colour);
            break;
        }
        default: // an i in a ring (UI_NOTICE_INFO, UI_NOTICE_LOCK)
            draw_ring(cx, cy, 4 * 13, 4 * 3, colour);
            draw_fill_circle(cx, cy - 6, 4 * 2, colour);
            fb_fill(cx - 2, cy - 2, cx + 2, cy + 8, theme_colour(colour));
            break;
    }
}

void ui_notice_draw(text_id_t line1, text_id_t line2, const char *line2_text, ui_notice_kind_t kind)
{
    const font_t *font = &font_roboto20;
    bool dark = theme_dark();
    // a white box (the same on every theme: seen over any screen), the kind's badge on top (done green, an error or a
    // transmission red, the rest blue) with the icon white in it, the text dark under it
    uint32_t hue = ((kind == UI_NOTICE_OK) || (kind == UI_NOTICE_UNLOCK)) ? HUE_OK
                   : ((kind == UI_NOTICE_ERROR) || (kind == UI_NOTICE_TX)) ? HUE_ERROR
                                                                           : HUE_INFO;
    const char *t1 = text(line1);
    const char *t2 = line2_text ? line2_text : (line2 < TEXT_COUNT) ? text(line2) : NULL;
    char joined[TEXT_SIZE];
    const char *lines[2] = {t1, NULL};
    int32_t widest;

    // one line ("APRS Sent"); two when that is too wide
    if (t2) {
        snprintf(joined, sizeof(joined), "%s %s", t1, t2);
        if (font_text_width(font, joined) <= (WIDTH_MAX - (2 * PADDING_X))) {
            lines[0] = joined;
        } else {
            lines[1] = t2;
        }
    }
    widest = font_text_width(font, lines[0]);
    if (lines[1] && (font_text_width(font, lines[1]) > widest)) {
        widest = font_text_width(font, lines[1]);
    }

    int32_t w = widest + (2 * PADDING_X);
    int32_t h = PADDING_TOP + ICON_H + ICON_GAP + font->line_height + PADDING_BOT;

    if (lines[1]) {
        h += LINE_GAP + font->line_height;
    }
    w = (w < WIDTH_MIN) ? WIDTH_MIN : ((w > WIDTH_MAX) ? WIDTH_MAX : w);

    int32_t x = (FB_WIDTH - w) / 2;
    int32_t y = (FB_HEIGHT - h) / 2;
    int32_t inner = w - (2 * PADDING_X);

    if (!dark) { // the shadow
        paint_round_rect(x + 1, y + SHADOW, w, h, RADIUS, theme_colour(THEME_COLOUR_TEXT_DIM), SHADOW_ALPHA);
    }
    paint_round_rect(x, y, w, h, RADIUS, paint_rgb(FACE), FB_ALPHA_OPAQUE);
    paint_round_rect(x + ((w - ICON_H) / 2), y + PADDING_TOP, ICON_H, ICON_H, ICON_H / 2, paint_rgb(hue),
                     FB_ALPHA_OPAQUE); // a circle: round, anti-aliased
    icon(kind, x + (w / 2), y + PADDING_TOP + (ICON_H / 2), THEME_COLOUR_WHITE);

    int32_t ty = y + PADDING_TOP + ICON_H + ICON_GAP;

    for (int i = 0; (i < 2) && lines[i]; i++) {
        int32_t lw = font_text_width(font, lines[i]);

        lw = (lw > inner) ? inner : lw; // the lines were made to fit (one, or two when that is too wide)
        font_draw_text(x + ((w - lw) / 2), ty, lines[i], font, FONT_ALIGN_LEFT, paint_rgb(INK));
        ty += font->line_height + LINE_GAP;
    }
}

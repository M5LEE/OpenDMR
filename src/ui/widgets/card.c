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
 * OpenDMR, widgets: cards, chips and the modes' colours of the true colour style (widgets.h).
 */

#include <string.h>
#include "codeplug.h"
#include "paint.h"
#include "widgets.h"
#include "fonts.h"
#include "util.h"
#include "draw.h"
#include "text.h"

#define CHIP_PADDING 9
#define CHIP_RADIUS  3 // a small cut, as the cards'
#define CHIP_GAP     6
#define CHIP_TINT    3 // of FB_ALPHA_OPAQUE: the chip's box, a tint of its colour

void card_draw(int32_t y0, int32_t y1, int32_t radius, bool has_edge, uint16_t edge)
{
    card_box_draw(WIDGET_SAFE, y0, FB_WIDTH - (2 * WIDGET_SAFE), y1 - y0, radius, has_edge, edge);
}

void card_box_draw(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, bool has_edge, uint16_t edge)
{
    paint_round_rect(x, y, w, h, radius, theme_card(), FB_ALPHA_OPAQUE);
    if (has_edge) {
        paint_round_rect_cols(x, y, w, h, radius, edge, FB_ALPHA_OPAQUE, 0, x + CARD_EDGE);
    }
}

// A faded card: its face halfway to the background, its edge too (the dual watch's other path while one receives)
void card_draw_faded(int32_t y0, int32_t y1, int32_t radius, bool has_edge, uint16_t edge)
{
    int32_t w = FB_WIDTH - (2 * WIDGET_SAFE);
    uint16_t background = theme_colour(THEME_COLOUR_BACKGROUND);

    paint_round_rect(WIDGET_SAFE, y0, w, y1 - y0, radius, paint_mix(theme_card(), background, CARD_FADE),
                     FB_ALPHA_OPAQUE);
    if (has_edge) {
        paint_round_rect_cols(WIDGET_SAFE, y0, w, y1 - y0, radius, paint_mix(edge, background, CARD_FADE),
                              FB_ALPHA_OPAQUE, 0, WIDGET_SAFE + CARD_EDGE);
    }
}

uint16_t card_edge_dimmed(uint16_t edge)
{
    return paint_mix(edge, theme_card(), CARD_EDGE_DIM);
}

// A framed card: a frame all round in the colour, its face tinted toward it by tint (of 256), the colour's edge on
// the left when edge (the dual watch: the selected path framed in the accent colour; the receiving one lit)
void card_draw_framed(int32_t y0, int32_t y1, int32_t radius, uint16_t colour, int32_t tint, bool edge)
{
    card_box_framed_draw(WIDGET_SAFE, y0, FB_WIDTH - (2 * WIDGET_SAFE), y1 - y0, radius, colour, tint, edge);
}

void card_box_framed_draw(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, uint16_t colour, int32_t tint,
                          bool edge)
{
    paint_round_rect(x, y, w, h, radius, colour, FB_ALPHA_OPAQUE);
    paint_round_rect(x + CARD_FRAME, y + CARD_FRAME, w - (2 * CARD_FRAME), h - (2 * CARD_FRAME), radius - CARD_FRAME,
                     paint_mix(theme_card(), colour, tint), FB_ALPHA_OPAQUE);
    if (edge) {
        paint_round_rect_cols(x, y, w, h, radius, colour, FB_ALPHA_OPAQUE, 0, x + CARD_EDGE);
    }
}

static int32_t icon_width(icons_id_t icon)
{
    return (icon == ICONS_COUNT) ? 0 : (((icon == ICONS_SQUELCH) ? ICONS_SQUELCH_WIDTH : ICONS_WIDTH) + 3);
}

int32_t chip_width(icons_id_t icon, const char *text, const font_t *font)
{
    return icon_width(icon) + font_text_width(font, text) + (2 * CHIP_PADDING);
}

int32_t chip_draw_icon(int32_t x, int32_t y, icons_id_t icon, const char *text, const font_t *font,
                       theme_colour_t colour, bool strong)
{
    theme_colour_t fg = strong ? colour : THEME_COLOUR_TEXT_LABEL;
    int32_t icon_w = icon_width(icon);
    int32_t w = chip_width(icon, text, font);

    if (!fb_strip_hits(y, y + WIDGET_CHIP_HEIGHT)) {
        return x + w + CHIP_GAP;
    }
    paint_round_rect(x, y, w, WIDGET_CHIP_HEIGHT, CHIP_RADIUS, theme_colour(colour), CHIP_TINT);
    if (icon != ICONS_COUNT) {
        icons_draw(x + CHIP_PADDING - 2, y + ((WIDGET_CHIP_HEIGHT - ICONS_SIZE) / 2), icon, fg);
    }
    font_draw_text(x + CHIP_PADDING + icon_w, y + ((WIDGET_CHIP_HEIGHT - font->line_height) / 2), text, font,
                   FONT_ALIGN_LEFT, theme_colour(fg));
    return x + w + CHIP_GAP;
}

int32_t chip_draw(int32_t x, int32_t y, const char *text, const font_t *font, theme_colour_t colour, bool strong)
{
    return chip_draw_icon(x, y, ICONS_COUNT, text, font, colour, strong);
}

void band_draw(int32_t y, int32_t h, uint16_t colour, bool lighter_top)
{
    uint16_t edge = paint_mix(colour, paint_rgb(lighter_top ? 0xFFFFFF : 0x000000), lighter_top ? 28 : 56);

    paint_vgradient(0, y, FB_WIDTH, h, lighter_top ? edge : colour, lighter_top ? colour : edge);
}

// The tiles' colours by icon (the same on every theme, as the modes' colours)
static uint32_t tile_rgb(icons_id_t icon)
{
    static const uint32_t rgb[ICONS_COUNT] = {
        [ICONS_TALKGROUP] = 0x2F80ED,   [ICONS_CONTACT] = 0x2F80ED,  [ICONS_TONE] = 0xBB6BD9,
        [ICONS_SCAN] = 0xF2994A,        [ICONS_TX] = 0xEB5757,       [ICONS_ZONE] = 0xF2994A,
        [ICONS_CHANNEL] = 0x2BB3A3,     [ICONS_SIGNAL] = 0x27AE60,   [ICONS_INFO] = 0x828282,
        [ICONS_SETTINGS] = 0x6C7A89,    [ICONS_HISTORY] = 0x9B51E0,  [ICONS_RADIO_INFO] = 0x27AE60,
        [ICONS_SATELLITE] = 0x5B7CFA,   [ICONS_LOCATION] = 0xEB5757, [ICONS_KEYPAD] = 0x6C7A89,
        [ICONS_CONTACT_ADD] = 0x2F80ED, [ICONS_SLIDERS] = 0x6C7A89,  [ICONS_DISPLAY] = 0x2D9CDB,
        [ICONS_SOUND] = 0xE0A800,       [ICONS_LANGUAGE] = 0x2D9CDB, [ICONS_WRENCH] = 0x6C7A89,
        [ICONS_THEME] = 0xBB6BD9,       [ICONS_FM_RADIO] = 0xEB5757, [ICONS_STEREO] = 0xEB5757,
        [ICONS_LOCK] = 0x828282,        [ICONS_MAIL] = 0x2BA3D9,     [ICONS_SQUELCH] = 0x828282,
    };

    return rgb[icon];
}

int32_t tile_draw(int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, icons_id_t icon)
{
    paint_round_rect(x, y, w, h, radius, paint_rgb(tile_rgb(icon)), FB_ALPHA_OPAQUE);
    icons_draw(x + ((w - ICONS_WIDTH) / 2), y + ((h - ICONS_SIZE) / 2), icon, THEME_COLOUR_WHITE);
    return x + w;
}

#define MODE_BOX_RADIUS 3 // a small cut: the box is only 18 - 22 px high
#define MODE_BOX_PAD    8 // each side of the widest name

int32_t mode_box_width(const font_t *font)
{
    // the widest name of each font asked for, worked out once (the dual watch's header and the bottom bar: two fonts)
    static const font_t *measured[2];
    static int32_t widths[2];
    static uint8_t next;

    for (int i = 0; i < 2; i++) {
        if (measured[i] == font) {
            return widths[i] + (2 * MODE_BOX_PAD);
        }
    }

    int32_t width = 0;

    for (uint8_t mode = 0; mode < CODEPLUG_MODES; mode++) {
        int32_t w = font_text_width(font, codeplug_mode_name(mode));

        width = (w > width) ? w : width;
    }
    measured[next] = font;
    widths[next] = width;
    next ^= 1;
    return width + (2 * MODE_BOX_PAD);
}

int32_t mode_box_draw(int32_t x, int32_t y, int32_t h, const char *mode, const font_t *font)
{
    int32_t w = mode_box_width(font);

    if (!fb_strip_hits(y, y + h)) {
        return x + w;
    }
    paint_round_rect(x, y, w, h, MODE_BOX_RADIUS, theme_colour(THEME_COLOUR_ACCENT), FB_ALPHA_OPAQUE);
    font_draw_text(x + (w / 2), y + ((h - font->line_height) / 2), mode, font, FONT_ALIGN_CENTER,
                   theme_colour(THEME_COLOUR_ON_ACCENT));
    return x + w;
}

#define SWITCH_KNOB 14

int32_t switch_draw(int32_t right, int32_t y, bool on)
{
    int32_t x = right - SWITCH_WIDTH;
    int32_t kx = on ? (x + SWITCH_WIDTH - 2 - SWITCH_KNOB) : (x + 2);

    paint_round_rect(x, y, SWITCH_WIDTH, SWITCH_HEIGHT, SWITCH_HEIGHT / 2,
                     theme_colour(on ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_DIM), FB_ALPHA_OPAQUE);
    paint_round_rect(kx, y + 2, SWITCH_KNOB, SWITCH_KNOB, SWITCH_KNOB / 2, paint_rgb(0xFFFFFF), FB_ALPHA_OPAQUE);
    return x;
}

int switch_value(const char *value)
{
    if (!value) {
        return -1;
    }
    return (strcmp(value, text(TEXT_ON)) == 0) ? 1 : ((strcmp(value, text(TEXT_OFF)) == 0) ? 0 : -1);
}

#define LEVEL_ALPHA     4 // of FB_ALPHA_OPAQUE: a level bar's empty part, faint
#define SEPARATOR_ALPHA 7 // of FB_ALPHA_OPAQUE: a separator, faint

void level_bar_draw(int32_t x, int32_t y, int32_t w, int32_t h, int level, theme_colour_t colour)
{
    int32_t fill = (w * CLAMP(level, 0, 100)) / 100;

    paint_round_rect(x, y, w, h, h / 2, theme_colour(THEME_COLOUR_TEXT_DIM), LEVEL_ALPHA);
    if (fill > 0) {
        paint_round_rect(x, y, fill, h, h / 2, theme_colour(colour), FB_ALPHA_OPAQUE); // short: its ends smaller
    }
}

void level_bar_draw_vertical(int32_t x, int32_t y, int32_t w, int32_t h, int level, theme_colour_t colour)
{
    int32_t fill = (h * CLAMP(level, 0, 100)) / 100;

    paint_round_rect(x, y, w, h, w / 2, theme_colour(THEME_COLOUR_TEXT_DIM), LEVEL_ALPHA);
    if (fill > 0) {
        paint_round_rect(x, y + h - fill, w, fill, w / 2, theme_colour(colour), FB_ALPHA_OPAQUE); // as filled, no more
    }
}

void separator_draw(int32_t x, int32_t y, int32_t w)
{
    paint_fill(x, y, w, 1, theme_colour(THEME_COLOUR_TEXT_DIM), SEPARATOR_ALPHA);
}

#define TAG_RADIUS 3 // a small cut: a tag is about 20 px high
#define TAG_PAD    6

int32_t tag_width(icons_id_t icon, const char *text, const font_t *font)
{
    return (2 * TAG_PAD) + ((icon < ICONS_COUNT) ? ICONS_WIDTH : 0) +
           ((text && text[0]) ? (font_text_width(font, text) + ((icon < ICONS_COUNT) ? 4 : 0)) : 0);
}

int32_t tag_draw(int32_t x, int32_t y, int32_t h, icons_id_t icon, const char *text, const font_t *font,
                 theme_colour_t fill)
{
    int32_t w = tag_width(icon, text, font);
    int32_t cx = x + TAG_PAD;

    if (!fb_strip_hits(y, y + h)) {
        return x + w;
    }
    paint_round_rect(x, y, w, h, TAG_RADIUS, theme_colour(fill), FB_ALPHA_OPAQUE);
    if (icon < ICONS_COUNT) {
        cx += icons_draw(cx, y + ((h - ICONS_SIZE) / 2), icon, THEME_COLOUR_WHITE) + 4;
    }
    if (text && text[0]) {
        draw_text(cx, y + ((h - font->line_height) / 2), text, font, FONT_ALIGN_LEFT, THEME_COLOUR_WHITE);
    }
    return x + w;
}

void header_line_draw(int32_t y, const char *left, const char *right)
{
    int32_t right_x = FB_WIDTH - WIDGET_SAFE;

    if (!fb_strip_hits(y - 4, y + font_roboto17_bold.line_height + 4)) {
        return;
    }
    if (right && right[0]) {
        draw_text(right_x, y, right, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_LABEL);
        right_x -= font_text_width(&font_roboto17, right) + 12;
    }
    if (left && left[0]) {
        draw_text_fitted(WIDGET_SAFE, y, left, &font_roboto17_bold, right_x - WIDGET_SAFE, THEME_COLOUR_TEXT);
    }
}

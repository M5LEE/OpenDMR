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

#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "util.h"
#include "paint.h"
#include "text.h"

// Lists of docs/ui-design.md (5.6) in the card style (widgets.h): rows of an icon on a coloured tile and a name (a
// value on the right, On / Off as a switch), the selected row on a faint band of the accent colour, faint lines between
// the others. Their title: bars.c
#define ROW_X        (WIDGET_SAFE + 6) // the text in a row
#define ROW_RIGHT    (FB_WIDTH - WIDGET_SAFE - 8)
#define TILE_WIDTH   26
#define TILE_HEIGHT  24
#define TILE_RADIUS  WIDGET_CORNER
#define TILE_GAP     10 // after the tile
#define ARROW_W      5  // a chevron: 5 wide, 9 high
#define ARROW_GAP    6  // between a chevron and the value
#define LEVEL_W      56 // the percentage's bar
#define LEVEL_H      4

// A row's box: the selected one a faint band of the accent colour across the screen (the line above it cleared; the
// text on it in its usual colours), else the background and a faint line along its bottom from the text (the last row
// on the screen: none)
#define SELECTED_ALPHA_DARK  4 // of FB_ALPHA_OPAQUE: the selected band
#define SELECTED_ALPHA_LIGHT 3
static void draw_row_box(int32_t y, int32_t h, bool selected, int32_t line_x, bool line)
{
    draw_fill_rect(0, y, FB_WIDTH, h, THEME_COLOUR_BACKGROUND);
    if (selected) {
        draw_fill_rect(0, y - 1, FB_WIDTH, 1, THEME_COLOUR_BACKGROUND);
        paint_fill(0, y, FB_WIDTH, h, theme_colour(THEME_COLOUR_ACCENT),
                   theme_dark() ? SELECTED_ALPHA_DARK : SELECTED_ALPHA_LIGHT);
    } else if (line) {
        separator_draw(line_x, y + h - 1, FB_WIDTH - WIDGET_SAFE - line_x);
    }
}

// The icon on its tile at x, centred on a row of height h from y; returns the text's x after it
static int32_t draw_tile(int32_t x, int32_t y, int32_t h, icons_id_t icon)
{
    return tile_draw(x, y + ((h - TILE_HEIGHT) / 2), TILE_WIDTH, TILE_HEIGHT, TILE_RADIUS, icon) + TILE_GAP;
}

// A chevron, 2 px thick, pointing left or right, centred on cy from x (ARROW_W wide)
static void draw_chevron(int32_t x, int32_t cy, bool left, theme_colour_t colour)
{
    for (int32_t d = 0; d < ARROW_W - 1; d++) {
        int32_t px = left ? (x + (ARROW_W - 2) - d) : (x + d);

        draw_fill_rect(px, cy - 4 + d, 2, 1, colour);
        draw_fill_rect(px, cy + 4 - d, 2, 1, colour);
    }
    draw_fill_rect(left ? x : (x + ARROW_W - 2), cy, 2, 1, colour);
}

// A value that is a percentage ("80%"): its number, 0 - 100; -1 another value
static int percentage(const char *value)
{
    int n = 0;
    const char *c = value;

    if (!value || !*value) {
        return -1;
    }
    for (; (*c >= '0') && (*c <= '9'); c++) {
        n = (n * 10) + (*c - '0');
        if (n > 100) {
            return -1;
        }
    }
    return ((c != value) && (c[0] == '%') && (c[1] == '\0')) ? n : -1;
}

// Bytes of the UTF-8 character starting with c
static int32_t utf8_length(uint8_t c)
{
    return (((c & 0x80) == 0) ? 1 : (((c & 0xE0) == 0xC0) ? 2 : (((c & 0xF0) == 0xE0) ? 3 : 4)));
}

// At most len bytes of src, and at most size - 1
static void copy_text(char *dst, int32_t size, const char *src, int32_t len)
{
    len = MIN(len, (size - 1));
    memcpy(dst, src, len);
    dst[len] = 0;
}

// The text cut (whole characters) to fit in width pixels
static const char *fit_text(char *buffer, int32_t size, const char *text, const font_t *font, int32_t width)
{
    int32_t len;

    if (font_text_width(font, text) <= width) {
        return text;
    }

    copy_text(buffer, size, text, strlen(text));
    len = strlen(buffer);

    while ((len > 0) && (font_text_width(font, buffer) > width)) {
        do {
            len--;
        } while ((len > 0) && ((buffer[len] & 0xC0) == 0x80));
        buffer[len] = 0;
    }

    return buffer;
}

// Value right aligned at x, with the text entry cursor (an underline) if any
static void draw_value(int32_t x, int32_t y, const list_view_row_t *data, const font_t *font, theme_colour_t colour,
                       theme_colour_t cursor_colour)
{
    char part[48];
    int32_t len, index, before, char_width, total;

    if (data->cursor <= 0) {
        draw_text(x, y, data->value, font, FONT_ALIGN_RIGHT, colour);
        return;
    }

    len = strlen(data->value);
    index = MIN(data->cursor - 1, len);

    copy_text(part, sizeof(part), data->value, index);
    before = font_text_width(font, part);

    if (index < len) {
        copy_text(part, sizeof(part), &data->value[index], MIN(utf8_length(data->value[index]), (len - index)));
        char_width = font_text_width(font, part);
        total = font_text_width(font, data->value);
    } else {
        // after the text: room for one more character
        char_width = font_text_width(font, "0");
        total = font_text_width(font, data->value) + char_width;
    }

    x -= total;
    draw_text(x, y, data->value, font, FONT_ALIGN_LEFT, colour);
    draw_fill_rect(x + before, y + font->line_height - 1, MAX(char_width, 4), 2, cursor_colour);
}

// The width of a value as draw_value() draws it (with room for the cursor after the text)
static int32_t value_width(const list_view_row_t *data, const font_t *font)
{
    int32_t width = font_text_width(font, data->value);

    if ((data->cursor > 0) && ((data->cursor - 1) >= (int32_t)strlen(data->value))) {
        width += font_text_width(font, "0");
    }
    return width;
}

#define NAME_GAP      8 // at least between the name and the value
#define SWATCH_WIDTH  28
#define SWATCH_HEIGHT 18
#define SWATCH_X      (ROW_RIGHT - SWATCH_WIDTH)

void list_view_draw_row(int32_t row, const list_view_row_t *data)
{
    if ((row >= 0) && (row < LIST_VIEW_ROWS)) {
        list_view_draw_row_at(LIST_VIEW_TOP + (row * LIST_VIEW_ROW_HEIGHT), data, row < (LIST_VIEW_ROWS - 1));
    }
}

void list_view_draw_row_at(int32_t y, const list_view_row_t *data, bool separator)
{
    const font_t *font = &font_roboto20;
    int32_t text_y = y + ((LIST_VIEW_ROW_HEIGHT - font->line_height) / 2);
    int32_t x = ROW_X;
    theme_colour_t name_colour = (data->dimmed ? THEME_COLOUR_TEXT_DIM : THEME_COLOUR_TEXT);
    theme_colour_t value_colour = (data->changed ? THEME_COLOUR_ACCENT : THEME_COLOUR_TEXT_LABEL);
    bool arrows = data->selected && data->adjustable && (data->cursor <= 0) && !data->swatch;
    // a percentage keeps its bar while it is changed: the arrows around the bar and the value
    bool level_arrows = arrows && (percentage(data->value) >= 0);

    arrows = arrows && !level_arrows;
    int on = (data->is_bool && (data->cursor <= 0)) ? switch_value(data->value) : -1; // a bool: a switch

    draw_row_box(y, LIST_VIEW_ROW_HEIGHT, data->selected,
                 ((data->icon < ICONS_COUNT) ? (ROW_X + TILE_WIDTH + TILE_GAP) : ROW_X), separator);

    if (data->icon < ICONS_COUNT) {
        x = draw_tile(x, y, LIST_VIEW_ROW_HEIGHT, data->icon);
    }

    // the value first, the name in what is left: a long value (a key combination) a size smaller, then the name too,
    // then the name cut
    int32_t right = ROW_RIGHT - (data->swatch ? (SWATCH_WIDTH + 8) : 0);
    int32_t name_right = right;
    const font_t *name_font = font;

    if (on >= 0) {
        name_right = switch_draw(right, y + ((LIST_VIEW_ROW_HEIGHT - SWITCH_HEIGHT) / 2), (on == 1)) - NAME_GAP;
    } else if (data->value && arrows) {
        // the value the keys change: between arrows, in the text colour (the accent one changed)
        int32_t cy = y + (LIST_VIEW_ROW_HEIGHT / 2);
        int32_t width = font_text_width(font, data->value);

        draw_chevron(right - ARROW_W, cy, false, THEME_COLOUR_ACCENT);
        draw_text(right - ARROW_W - ARROW_GAP, text_y, data->value, font, FONT_ALIGN_RIGHT,
                  data->changed ? THEME_COLOUR_ACCENT : THEME_COLOUR_TEXT);
        draw_chevron(right - ARROW_W - (2 * ARROW_GAP) - width - ARROW_W, cy, true, THEME_COLOUR_ACCENT);
        name_right = right - (2 * (ARROW_W + ARROW_GAP)) - width - NAME_GAP;
    } else if (data->value) {
        const font_t *value_font = (data->small_value ? &font_roboto17 : font);
        int level = (data->cursor <= 0) ? percentage(data->value) : -1;

        // a value the keys change ends where the right arrow starts, selected or not: nothing moves when it is
        if (data->adjustable && (data->cursor <= 0) && !data->swatch) {
            if (level_arrows) {
                draw_chevron(right - ARROW_W, y + (LIST_VIEW_ROW_HEIGHT / 2), false, THEME_COLOUR_ACCENT);
                value_colour = data->changed ? THEME_COLOUR_ACCENT : THEME_COLOUR_TEXT;
            }
            right -= ARROW_W + ARROW_GAP;
        }
        int32_t name_width = (data->name ? font_text_width(font, data->name) : 0);
        int32_t width = value_width(data, value_font);

        if ((x + name_width + NAME_GAP + width) > right) {
            value_font = &font_roboto17;
            width = value_width(data, value_font);
            if ((x + name_width + NAME_GAP + width) > right) {
                name_font = &font_roboto17;
            }
        }
        draw_value(right, text_y + (font->ascent - value_font->ascent), data, value_font, value_colour,
                   THEME_COLOUR_ACCENT);
        name_right = right - width - NAME_GAP;
        // a percentage: in a room as wide as "100%", its bar before it at the same place on every row
        int32_t bx = right - font_text_width(value_font, "100%") - NAME_GAP - LEVEL_W;

        if ((level >= 0) && ((bx - NAME_GAP) > x)) {
            int32_t by = y + ((LIST_VIEW_ROW_HEIGHT - LEVEL_H) / 2);

            level_bar_draw(bx, by, LEVEL_W, LEVEL_H, level,
                           (data->changed || level_arrows) ? THEME_COLOUR_ACCENT : THEME_COLOUR_TEXT_LABEL);
            if (level_arrows) { // the left arrow before the bar, in the gap kept for it
                draw_chevron(bx - ARROW_GAP - ARROW_W, y + (LIST_VIEW_ROW_HEIGHT / 2), true, THEME_COLOUR_ACCENT);
            }
            name_right = bx - ARROW_GAP - ARROW_W - NAME_GAP;
        }
    }

    if (data->name) {
        char buffer[64];

        draw_text(x, text_y + (font->ascent - name_font->ascent),
                  fit_text(buffer, sizeof(buffer), data->name, name_font, name_right - x), name_font, FONT_ALIGN_LEFT,
                  name_colour);
    }

    if (data->swatch) {
        // the frame, filled later (list_view_fill_swatch())
        int32_t sy = y + ((LIST_VIEW_ROW_HEIGHT - SWATCH_HEIGHT) / 2);
        theme_colour_t frame = THEME_COLOUR_TEXT_LABEL;

        draw_fill_rect(SWATCH_X, sy, SWATCH_WIDTH, 1, frame);
        draw_fill_rect(SWATCH_X, sy + SWATCH_HEIGHT - 1, SWATCH_WIDTH, 1, frame);
        draw_fill_rect(SWATCH_X, sy, 1, SWATCH_HEIGHT, frame);
        draw_fill_rect(SWATCH_X + SWATCH_WIDTH - 1, sy, 1, SWATCH_HEIGHT, frame);
    }
}

void list_view_fill_swatch(int32_t row, uint16_t colour)
{
    int32_t sy = LIST_VIEW_TOP + (row * LIST_VIEW_ROW_HEIGHT) + ((LIST_VIEW_ROW_HEIGHT - SWATCH_HEIGHT) / 2);

    if ((row >= 0) && (row < LIST_VIEW_ROWS)) {
        fb_fill(SWATCH_X + 1, sy + 1, SWATCH_X + SWATCH_WIDTH - 1, sy + SWATCH_HEIGHT - 1, colour);
    }
}

void list_view_draw_row2(int32_t y, const list_view_row_t *data)
{
    const font_t *font = &font_roboto17;
    const font_t *sub_font = &font_roboto14;
    const int32_t name_y = y + 3;
    const int32_t sub_y = name_y + font->line_height;
    int32_t x = ROW_X;
    int32_t right = ROW_RIGHT;
    char buffer[64];

    draw_row_box(y, LIST_VIEW_ROW2_HEIGHT, data->selected,
                 ((data->icon < ICONS_COUNT) ? (ROW_X + TILE_WIDTH + TILE_GAP) : ROW_X),
                 ((y + LIST_VIEW_ROW2_HEIGHT) < WIDGET_BOTTOM_BAR_TOP - 4));

    if (data->icon < ICONS_COUNT) {
        x = draw_tile(x, y, LIST_VIEW_ROW2_HEIGHT, data->icon);
    }

    if (data->value) {
        draw_text(right, y + ((LIST_VIEW_ROW2_HEIGHT - font->line_height) / 2), data->value, font, FONT_ALIGN_RIGHT,
                  THEME_COLOUR_TEXT_LABEL);
        right -= font_text_width(font, data->value) + 8;
    }

    if (data->name) {
        draw_text(x, name_y, fit_text(buffer, sizeof(buffer), data->name, font, right - x), font, FONT_ALIGN_LEFT,
                  (data->dimmed ? THEME_COLOUR_TEXT_DIM : THEME_COLOUR_TEXT));
    }

    if (data->sub) {
        draw_text(x, sub_y, fit_text(buffer, sizeof(buffer), data->sub, sub_font, right - x), sub_font, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_LABEL);
    }
}

void list_view_draw_text(const char *line1, const char *line2, theme_colour_t colour)
{
    const font_t *font = &font_roboto20;
    const int32_t y = WIDGET_MAIN_TOP + 18;

    if (line1) {
        draw_text(ROW_X, y, line1, font, FONT_ALIGN_LEFT, colour);
    }

    if (line2) {
        draw_text(ROW_X, y + font->line_height + 8, line2, font, FONT_ALIGN_LEFT, colour);
    }
}

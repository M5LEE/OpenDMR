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
 * OpenDMR, widget: a column of rows where any row can be left out, its room given to the row that grows (a name), and
 * the text of that row in the largest font it fits with, on one line or two.
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "draw.h"

#define LINE_OVERLAP 4 // two lines of a font: the second this much closer than its line height (no descenders between)

int32_t layout_column(layout_row_t *rows, int count, int grow, int32_t top)
{
    int32_t freed = 0;
    int32_t y = top;

    for (int i = 0; i < count; i++) {
        if (rows[i].removed && (i != grow)) {
            freed += rows[i].height;
        }
    }
    for (int i = 0; i < count; i++) {
        rows[i].y = y;
        if (i == grow) {
            y += rows[i].height + freed;
        } else if (!rows[i].removed) {
            y += rows[i].height;
        }
    }
    return rows[grow].height + freed;
}

// Rows of lines of font
static int32_t text_height(const font_t *font, int lines)
{
    return (lines * font->line_height) - ((lines - 1) * LINE_OVERLAP);
}

// Ends of a cut at text[cut]: the first line without the spaces before it, the second without those after
static void cut_lines(const char *text, size_t cut, layout_text_t *fit)
{
    size_t end = cut;
    size_t rest = cut;

    while ((end > 0) && (text[end - 1] == ' ')) {
        end--;
    }
    while (text[rest] == ' ') {
        rest++;
    }
    snprintf(fit->line[0], sizeof(fit->line[0]), "%.*s", (int)end, text);
    snprintf(fit->line[1], sizeof(fit->line[1]), "%s", &text[rest]);
}

// The text in two lines that each fit width: cut at the last space that does it, or (anywhere) after the last
// character that does (a name without spaces, Chinese). false: no such cut
static bool split(const char *text, const font_t *font, int32_t width, bool anywhere, layout_text_t *fit)
{
    size_t length = strlen(text);
    size_t best = 0;

    for (size_t cut = 1; cut < length; cut++) {
        if (((text[cut] & 0xC0) == 0x80) || ((text[cut] != ' ') && !anywhere)) {
            continue; // inside a UTF-8 character, or not at a space
        }
        cut_lines(text, cut, fit);
        if ((fit->line[0][0] != 0) && (fit->line[1][0] != 0) && (font_text_width(font, fit->line[0]) <= width) &&
            (font_text_width(font, fit->line[1]) <= width)) {
            best = cut;
        }
    }
    if (best == 0) {
        return false;
    }
    cut_lines(text, best, fit);
    return true;
}

void layout_text_fit(layout_text_t *fit, const char *text, const font_t *const *fonts, int fonts_count,
                     int32_t width, int32_t height)
{
    // each font, largest first: on one line, in two at a space; then each in two cut anywhere
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < fonts_count; i++) {
            const font_t *font = fonts[i];

            fit->font = font;
            if (!font_has_text_sized(font, text)) {
                continue; // Chinese has no 44 px: not 44 px Latin beside 32 px Chinese
            }
            if ((pass == 0) && (text_height(font, 1) <= height) && (font_text_width(font, text) <= width)) {
                snprintf(fit->line[0], sizeof(fit->line[0]), "%s", text);
                fit->lines = 1;
                return;
            }
            if ((text_height(font, 2) <= height) && split(text, font, width, (pass == 1), fit)) {
                fit->lines = 2;
                return;
            }
        }
    }
    fit->font = fonts[fonts_count - 1];
    snprintf(fit->line[0], sizeof(fit->line[0]), "%s", text);
    fit->lines = 0;
}

void layout_text_draw(const layout_text_t *fit, int32_t x, int32_t y, int32_t width, int32_t height,
                      theme_colour_t colour)
{
    int lines = (fit->lines > 0) ? fit->lines : 1;
    int32_t top = y + ((height - text_height(fit->font, lines)) / 2);

    if (fit->lines == 0) {
        draw_text_fitted(x, top, fit->line[0], fit->font, width, colour);
        return;
    }
    for (int i = 0; i < fit->lines; i++) {
        draw_text(x, top + (i * (fit->font->line_height - LINE_OVERLAP)), fit->line[i], fit->font, FONT_ALIGN_LEFT,
                  colour);
    }
}

void layout_text(const char *text, const font_t *const *fonts, int fonts_count, int32_t x, int32_t y, int32_t width,
                 int32_t height, theme_colour_t colour)
{
    static layout_text_t fit; // 84 bytes: not on the UI task's stack

    if (!fb_window_rows(y - 4, y + height + 4)) {
        return; // fitted (each font tried, each cut) only in the strips it is drawn in
    }
    layout_text_fit(&fit, text, fonts, fonts_count, width, height);
    layout_text_draw(&fit, x, y, width, height, colour);
}

bool layout_row_drawn(const layout_row_t *row, int32_t over)
{
    // a glyph may reach a little over its row (the header's text one row above it)
    return !row->removed && fb_window_rows(row->y - 4, row->y + row->height + 4 + over);
}

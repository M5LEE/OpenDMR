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

// A frequency as the radios show it: the digits large, the last ones (the 10 Hz digits) small, both on one baseline.
// Saira SemiBold, the digits and the dot only (tools/fonts/regen_fonts.py)

const freq_style_t FREQ_STYLE_VFO = {&font_saira40_semibold, &font_saira22_semibold, 2};     // "433.500" "00"
const freq_style_t FREQ_STYLE_CHANNEL = {&font_saira30_semibold, &font_saira17_semibold, 2}; // "462.662" "50"
const freq_style_t FREQ_STYLE_DUAL_WATCH = {&font_saira17_semibold, NULL, 0}; // the paths' cards: all 17 px

// The font of text's character at
static const font_t *font_at(const freq_style_t *style, size_t length, size_t at)
{
    return (style->small && ((at + style->small_count) >= length)) ? style->small : style->large;
}

int32_t freq_text_width(const freq_style_t *style, const char *text, size_t at)
{
    size_t length = strlen(text);
    int32_t width = 0;
    char one[2] = {0, 0};

    for (size_t i = 0; (i < at) && (i < length); i++) {
        one[0] = text[i];
        width += font_text_width(font_at(style, length, i), one);
    }
    return width;
}

int32_t freq_text_draw(int32_t x, int32_t y, const char *text, const freq_style_t *style, theme_colour_t colour)
{
    size_t length = strlen(text);
    size_t split = (style->small && (length > style->small_count)) ? (length - style->small_count) : length;
    char part[16];

    memcpy(part, text, split);
    part[split] = '\0';
    x = font_draw_text(x, y, part, style->large, FONT_ALIGN_LEFT, theme_colour(colour));
    if (split < length) {
        x = font_draw_text(x, y + style->large->ascent - style->small->ascent, &text[split], style->small,
                           FONT_ALIGN_LEFT, theme_colour(colour));
    }
    return x;
}

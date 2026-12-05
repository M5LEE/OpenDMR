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

#ifndef DM32_DUAL_WATCH_H
#define DM32_DUAL_WATCH_H

#include <stdbool.h>
#include "ui.h"

// Dual watch (docs/ui-design.md 5.5): two paths, each any channel or VFO, watched in turn on the one receiver. On
// (the quick menus), the channel and VFO screens show it over themselves (dual_watch_show()); off: back to them.
extern const ui_screen_t dual_watch_screen;

bool dual_watch_is_on(void);
void dual_watch_set(bool on);
bool dual_watch_show(void); // from the enter of the channel / VFO screen: pushed when on; true: pushed
void dual_watch_scan_ended(void); // scan_stop(): the dual watch paused by the scan is back

// What it does, for the cable command line ("state dual"): the paths (channel number, -1 VFO A, -2 VFO B), the
// selected one (0 / 1), the one on the radio now, the PTT's, its state (watching, checking, receiving, hang)
typedef struct {
    bool on;
    int16_t path[2];
    int selected;
    int current;
    int tx; // the path the PTT would transmit on now
    const char *state;
} dual_watch_info_t;
void dual_watch_info(dual_watch_info_t *info);
// A VFO or channel changed from outside the screens (the command line's "set vfo="): the paths loaded again
void dual_watch_paths_changed(void);

#endif

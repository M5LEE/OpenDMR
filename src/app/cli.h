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
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * OpenDMR, the command line over the programming cable (docs/cli.md, tools/debug/radio.py): one text
 * command per request, its text reply, so a test drives the radio and reads its state by words, without screenshots
 * and without the ELF's addresses.
 *
 *   request: 'D' 't' length(2, big endian) line        reply: 'D' 't' length(2, big endian) text
 *
 * A line is a command and its words: "set mode=P25 nac=293", "aprs beacon", "state channel". A reply is "ok",
 * "error: why", or "key=value" lines. The commands are in tables (cli_command_t), one per part of the firmware
 * (cli_ui.c, cli_radio.c); a new command is a row in one of them, and a line in docs/cli.md.
 */

#ifndef DM32_CLI_H
#define DM32_CLI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "codeplug.h"

#define CLI_PROTOCOL 1 // "version": raised when a command changes in a way an older script would misread
#define CLI_ARGS_MAX      16

// The words after the command's name; key=value words as they came ("nac=293")
typedef struct {
    char *word[CLI_ARGS_MAX];
    int count;
} cli_args_t;

// The reply being written
typedef struct {
    char *at;
    char *end;
} cli_out_t;

typedef struct {
    const char *name;  // one or two words: "key", "aprs beacon"
    const char *usage; // for help; "" while flash is short (the usage is then a comment above the row)
    void (*run)(cli_args_t *args, cli_out_t *out);
} cli_command_t;

// A group of the state ("state", "state radio"): its key=value lines
typedef struct {
    const char *name;
    void (*put)(cli_out_t *out);
} cli_state_t;

// The tables, each ended by a row with name NULL
extern const cli_command_t cli_ui_commands[];
extern const cli_command_t cli_radio_commands[];
extern const cli_command_t cli_debug_commands[];
extern const cli_state_t cli_ui_states[];
extern const cli_state_t cli_radio_states[];

// The reply: "key=value" lines, "ok", "error: why"
void cli_put(cli_out_t *out, const char *key, const char *format, ...) __attribute__((format(printf, 3, 4)));
void cli_ok(cli_out_t *out);
void cli_lines(cli_out_t *out, const char *lines); // key=value lines already written
void cli_error(cli_out_t *out, const char *format, ...) __attribute__((format(printf, 2, 3)));

// A word as a number: decimal, or hex with 0x; false (and "error: WORD" written, unless out is NULL) when it isn't
// one in min .. max
bool cli_number(cli_out_t *out, const char *word, int32_t min, int32_t max, int32_t *value);
// The value of "key=..." among the words, or NULL
const char *cli_value(const cli_args_t *args, const char *key);
// A word as an unsigned 32-bit number (decimal, 0x hex: addresses); false and "error: WORD" (unless out is NULL)
bool cli_unsigned(cli_out_t *out, const char *word, uint32_t min, uint32_t max, uint32_t *value);
// A word of hex digits ("0102ff") as bytes, decoded in place; false and "error: hex"
bool cli_hex(cli_out_t *out, char *word, uint8_t **data, uint32_t *n);
// Bytes as they are into the reply ("mem read"), and the room left for them
void cli_raw(cli_out_t *out, const uint8_t *data, uint32_t n);
uint32_t cli_room(const cli_out_t *out);

// The cable's 'D' 't' (debug.c's debug_app_command): the reply's length, 0 for a request that isn't one
uint32_t cli_command(volatile uint8_t *request, volatile uint8_t *reply, uint32_t reply_size);

// The home screens on UI_DATA_CLI_SET: a "set" command's values into the VFO or the channel shown, in the UI task
// (false: none waiting)
bool cli_apply_set(codeplug_channel_t *c);
// main.c's UI event hook, before the screen on top: a "set vfo=" and "dual on|off" done in the UI task
#include "ui.h"
void cli_ui_event(const ui_event_t *ev);

#endif

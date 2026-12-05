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
 * OpenDMR, the cable command line's core (cli.h, docs/cli.md): the 'D' 't' request split into words, the
 * command found in the tables by its name, its reply; the commands that belong to no part of the firmware (help,
 * version, state). The commands themselves are in cli_ui.c and cli_radio.c. Run in the cable task: a value read
 * may be one event old, and what changes the UI goes to the UI task (ui_post()).
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cli.h"
#include "cable_link.h"

#define STRINGIFY(x)  #x
#define XSTRINGIFY(x) STRINGIFY(x)

static const cli_state_t *const STATES[] = {cli_ui_states, cli_radio_states};

#define TABLES(t) ((int)(sizeof(t) / sizeof((t)[0])))

/* ---- The reply ---- */

static void vput(cli_out_t *out, const char *format, va_list args)
{
    if (out->at >= out->end) {
        return;
    }
    int n = vsnprintf(out->at, (size_t)(out->end - out->at), format, args);

    out->at += (n < 0) ? 0 : (((out->at + n) < out->end) ? n : (out->end - out->at - 1));
}

static void puts_out(cli_out_t *out, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void puts_out(cli_out_t *out, const char *format, ...)
{
    va_list args;

    va_start(args, format);
    vput(out, format, args);
    va_end(args);
}

void cli_put(cli_out_t *out, const char *key, const char *format, ...)
{
    va_list args;

    puts_out(out, "%s=", key);
    va_start(args, format);
    vput(out, format, args);
    va_end(args);
    puts_out(out, "\n");
}

void cli_ok(cli_out_t *out)
{
    puts_out(out, "ok\n");
}

void cli_lines(cli_out_t *out, const char *lines)
{
    puts_out(out, "%s", lines);
}

void cli_error(cli_out_t *out, const char *format, ...)
{
    va_list args;

    puts_out(out, "error: ");
    va_start(args, format);
    vput(out, format, args);
    va_end(args);
    puts_out(out, "\n");
}

/* ---- The words ---- */

bool cli_number(cli_out_t *out, const char *word, int32_t min, int32_t max, int32_t *value)
{
    char *end;
    long v = strtol(word, &end, 0);

    if ((word[0] == '\0') || (*end != '\0') || (v < min) || (v > max)) {
        if (out) { // NULL: the caller writes its own error
            cli_error(out, "%s", word);
        }
        return false;
    }
    *value = (int32_t)v;
    return true;
}

const char *cli_value(const cli_args_t *args, const char *key)
{
    size_t n = strlen(key);

    for (int i = 0; i < args->count; i++) {
        if ((strncmp(args->word[i], key, n) == 0) && (args->word[i][n] == '=')) {
            return &args->word[i][n + 1];
        }
    }
    return NULL;
}

bool cli_unsigned(cli_out_t *out, const char *word, uint32_t min, uint32_t max, uint32_t *value)
{
    char *end;
    unsigned long v = strtoul(word, &end, 0);

    if ((word[0] == '\0') || (word[0] == '-') || (*end != '\0') || (v < min) || (v > max)) {
        if (out) {
            cli_error(out, "%s", word);
        }
        return false;
    }
    *value = (uint32_t)v;
    return true;
}

static int hex_digit(char c)
{
    return ((c >= '0') && (c <= '9')) ? (c - '0')
           : ((c >= 'a') && (c <= 'f')) ? (c - 'a' + 10)
           : ((c >= 'A') && (c <= 'F')) ? (c - 'A' + 10)
                                        : -1;
}

bool cli_hex(cli_out_t *out, char *word, uint8_t **data, uint32_t *n)
{
    uint8_t *bytes = (uint8_t *)word; // in place: each byte where its two digits began
    size_t length = strlen(word);

    for (size_t i = 0; (length > 0) && ((length % 2) == 0) && (i < length); i += 2) {
        int high = hex_digit(word[i]);
        int low = hex_digit(word[i + 1]);

        if ((high < 0) || (low < 0)) {
            break;
        }
        bytes[i / 2] = (uint8_t)((high << 4) | low);
        if ((i + 2) == length) {
            *data = bytes;
            *n = (uint32_t)(length / 2);
            return true;
        }
    }
    cli_error(out, "hex");
    return false;
}

uint32_t cli_room(const cli_out_t *out)
{
    return (uint32_t)(out->end - out->at);
}

void cli_raw(cli_out_t *out, const uint8_t *data, uint32_t n)
{
    n = (n < cli_room(out)) ? n : cli_room(out);
    memcpy(out->at, data, n);
    out->at += n;
}

// The line split at spaces into words (the line changed: NULs between them)
static int split(char *line, char **word, int max)
{
    int n = 0;

    for (char *p = line; *p && (n < max);) {
        while (*p == ' ') {
            *p++ = '\0';
        }
        if (*p) {
            word[n++] = p;
            while (*p && (*p != ' ')) {
                p++;
            }
        }
    }
    return n;
}

// How many words of the name ("aprs beacon": 2) the line's first words match; 0: none
static int matches(const char *name, char *const *word, int count)
{
    int n = 0;

    while (*name) {
        size_t len = strcspn(name, " ");

        if ((n >= count) || (strlen(word[n]) != len) || (strncmp(name, word[n], len) != 0)) {
            return 0;
        }
        n++;
        name += len;
        name += (*name == ' ') ? 1 : 0;
    }
    return n;
}

/* ---- The commands of no part ---- */

static void run_help(cli_args_t *args, cli_out_t *out);
static void run_version(cli_args_t *args, cli_out_t *out);
static void run_state(cli_args_t *args, cli_out_t *out);

static const cli_command_t CORE_COMMANDS[] = {
    // help [GROUP]: the commands' names (a group's: help aprs); help state: the state groups too
    {"help", "", run_help},
    // version: proto (CLI_PROTOCOL), git, build
    {"version", "", run_version},
    // state [GROUP]: key=value lines, all groups or one
    {"state", "", run_state},
    {NULL, NULL, NULL},
};

// Every table: a part of the firmware with commands adds its table here (and its state groups to STATES)
static const cli_command_t *const COMMANDS[] = {CORE_COMMANDS, cli_ui_commands, cli_radio_commands,
                                                cli_debug_commands};

static void run_help(cli_args_t *args, cli_out_t *out)
{
    for (int t = 0; t < TABLES(COMMANDS); t++) {
        for (const cli_command_t *c = COMMANDS[t]; c->name; c++) {
            if ((args->count == 0) || (strncmp(c->name, args->word[0], strlen(args->word[0])) == 0)) {
                puts_out(out, "%s\n", (c->usage && c->usage[0]) ? c->usage : c->name);
            }
        }
    }
    if ((args->count > 0) && (strcmp(args->word[0], "state") == 0)) {
        puts_out(out, "state groups:");
        for (int t = 0; t < TABLES(STATES); t++) {
            for (const cli_state_t *s = STATES[t]; s->name; s++) {
                puts_out(out, " %s", s->name);
            }
        }
        puts_out(out, "\n");
    }
}

static void run_version(cli_args_t *args, cli_out_t *out)
{
    (void)args;
    cli_put(out, "proto", "%d", CLI_PROTOCOL);
#if defined(GITVERSION)
    cli_put(out, "git", "%s", XSTRINGIFY(GITVERSION));
#endif
    cli_put(out, "build", "%s %s", __DATE__, __TIME__);
}

static void run_state(cli_args_t *args, cli_out_t *out)
{
    bool found = false;

    for (int t = 0; t < TABLES(STATES); t++) {
        for (const cli_state_t *s = STATES[t]; s->name; s++) {
            if ((args->count == 0) || (strcmp(args->word[0], s->name) == 0)) {
                s->put(out);
                found = true;
            }
        }
    }
    if (!found) {
        cli_error(out, "%s", args->word[0]);
    }
}

/* ---- The request ---- */

uint32_t cli_command(volatile uint8_t *request, volatile uint8_t *reply, uint32_t reply_size)
{
    char *word[CLI_ARGS_MAX + 2];
    char *line = (char *)&request[4]; // split where it is (the reply has its own buffer)
    uint32_t n = ((uint32_t)request[2] << 8) | request[3];

    if (request[1] != 't') {
        return 0; // not the command line's
    }
    if (n > (CABLE_LINK_BUFFER_SIZE - 5)) {
        n = CABLE_LINK_BUFFER_SIZE - 5;
    }
    line[n] = '\0';

    cli_out_t out = {(char *)&reply[4], (char *)&reply[reply_size]};
    int count = split(line, word, CLI_ARGS_MAX + 2);
    const cli_command_t *best = NULL;
    int best_words = 0;

    for (int t = 0; t < TABLES(COMMANDS); t++) {
        for (const cli_command_t *c = COMMANDS[t]; c->name; c++) {
            int m = matches(c->name, word, count);

            if (m > best_words) {
                best = c;
                best_words = m;
            }
        }
    }
    if (!best) {
        cli_error(&out, "%s", (count > 0) ? word[0] : "");
    } else if ((count - best_words) > CLI_ARGS_MAX) {
        cli_error(&out, "args");
    } else {
        cli_args_t args = {.count = count - best_words};

        for (int i = 0; i < args.count; i++) {
            args.word[i] = word[best_words + i];
        }
        best->run(&args, &out);
    }
    uint32_t length = (uint32_t)(out.at - (char *)&reply[4]);

    reply[0] = 'D';
    reply[1] = 't';
    reply[2] = (uint8_t)(length >> 8);
    reply[3] = (uint8_t)length;
    return 4 + length;
}

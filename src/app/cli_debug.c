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
 * OpenDMR, the cable command line's debug commands (cli.h, docs/cli.md): memory, a function called, the chips'
 * registers, the data flash. Addresses come from the ELF of the firmware on the radio (tools/debug/dm32dbg.py): one of
 * another build reads or writes the wrong place, or calls into the middle of a function.
 */

#include <string.h>
#include "flash.h"
#include "rda5807.h"
#include "trx_spi.h"
#include "cli.h"

#define BOOTLOADER_ENTRY 0x03001000 // jumped to: the radio restarts as at power on

static uint32_t read_value(uint32_t address, uint32_t width)
{
    switch (width) {
        case 1: return *(volatile uint8_t *)address;
        case 2: return *(volatile uint16_t *)address;
        default: return *(volatile uint32_t *)address;
    }
}

static void write_value(uint32_t address, uint32_t width, uint32_t value)
{
    switch (width) {
        case 1: *(volatile uint8_t *)address = (uint8_t)value; break;
        case 2: *(volatile uint16_t *)address = (uint16_t)value; break;
        default: *(volatile uint32_t *)address = value; break;
    }
}

static bool width_ok(cli_out_t *out, const char *word, uint32_t *width)
{
    if (!cli_unsigned(out, word, 1, 4, width)) {
        return false;
    }
    if (*width == 3) {
        cli_error(out, "%s", word);
        return false;
    }
    return true;
}

// mem read ADDR LEN: the bytes as they are (the reply's only binary one)
static void run_mem_read(cli_args_t *args, cli_out_t *out)
{
    uint32_t address;
    uint32_t length;

    if (args->count != 2) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address) &&
        cli_unsigned(out, args->word[1], 1, cli_room(out), &length)) {
        cli_raw(out, (const uint8_t *)address, length);
    }
}

// mem write ADDR HEX: bytes ("0102ff") into memory
static void run_mem_write(cli_args_t *args, cli_out_t *out)
{
    uint8_t *data;
    uint32_t address;
    uint32_t n;

    if (args->count != 2) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address) &&
        cli_hex(out, args->word[1], &data, &n)) {
        memcpy((uint8_t *)address, data, n);
        cli_ok(out);
    }
}

// mem get ADDR WIDTH: one value read with an 8, 16 or 32 bit access -> value=
static void run_mem_get(cli_args_t *args, cli_out_t *out)
{
    uint32_t address;
    uint32_t width;

    if (args->count != 2) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address) && width_ok(out, args->word[1], &width)) {
        cli_put(out, "value", "0x%lx", (unsigned long)read_value(address, width));
    }
}

// mem set ADDR WIDTH VALUE: one value written with that access -> value= (read back)
static void run_mem_set(cli_args_t *args, cli_out_t *out)
{
    uint32_t address;
    uint32_t width;
    uint32_t value;

    if (args->count != 3) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address) && width_ok(out, args->word[1], &width) &&
        cli_unsigned(out, args->word[2], 0, 0xFFFFFFFFu, &value)) {
        write_value(address, width, value);
        cli_put(out, "value", "0x%lx", (unsigned long)read_value(address, width));
    }
}

// mem bits ADDR WIDTH MASK VALUE: the mask's bits of the value written, the others kept -> old= new=
static void run_mem_bits(cli_args_t *args, cli_out_t *out)
{
    uint32_t address;
    uint32_t width;
    uint32_t mask;
    uint32_t value;

    if (args->count != 4) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address) && width_ok(out, args->word[1], &width) &&
        cli_unsigned(out, args->word[2], 0, 0xFFFFFFFFu, &mask) &&
        cli_unsigned(out, args->word[3], 0, 0xFFFFFFFFu, &value)) {
        uint32_t old = read_value(address, width);
        uint32_t new = (old & ~mask) | (value & mask);

        write_value(address, width, new);
        cli_put(out, "old", "0x%lx", (unsigned long)old);
        cli_put(out, "new", "0x%lx", (unsigned long)new);
    }
}

// call ADDR [R0 [R1 [R2 [R3]]]]: a function called in the cable task -> r0=
static void run_call(cli_args_t *args, cli_out_t *out)
{
    uint32_t address;
    uint32_t r[4] = {0, 0, 0, 0};

    if ((args->count < 1) || (args->count > 5) || !cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address)) {
        if ((args->count < 1) || (args->count > 5)) {
            cli_error(out, "args");
        }
        return;
    }
    for (int i = 1; i < args->count; i++) {
        if (!cli_unsigned(out, args->word[i], 0, 0xFFFFFFFFu, &r[i - 1])) {
            return;
        }
    }
    uint32_t (*function)(uint32_t, uint32_t, uint32_t, uint32_t) =
        (uint32_t (*)(uint32_t, uint32_t, uint32_t, uint32_t))address;

    cli_put(out, "r0", "0x%lx", (unsigned long)function(r[0], r[1], r[2], r[3]));
}

// reboot: the radio restarts as at power on (no reply)
static void run_reboot(cli_args_t *args, cli_out_t *out)
{
    (void)args;
    (void)out;
    ((void (*)(void))BOOTLOADER_ENTRY)();
}

// fd read FIRST [COUNT]: the FD6818's registers read from the chip -> XX=YYYY lines (hex)
static void run_fd_read(cli_args_t *args, cli_out_t *out)
{
    uint32_t first;
    uint32_t count = 1;

    if ((args->count < 1) || (args->count > 2)) {
        cli_error(out, "args");
        return;
    }
    if (!cli_unsigned(out, args->word[0], 0, 0xFF, &first) ||
        ((args->count == 2) && !cli_unsigned(out, args->word[1], 1, 0x100 - first, &count))) {
        return;
    }
    for (uint32_t reg = first; reg < (first + count); reg++) {
        char key[4];

        key[0] = "0123456789abcdef"[(reg >> 4) & 0x0F];
        key[1] = "0123456789abcdef"[reg & 0x0F];
        key[2] = '\0';
        cli_put(out, key, "%04x", (unsigned)trx_spi_read((uint8_t)reg));
    }
}

// fm read REG: an RDA5807M (FM broadcast receiver) register -> value=
static void run_fm_read(cli_args_t *args, cli_out_t *out)
{
    uint32_t reg;
    uint16_t value;

    if (args->count != 1) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFF, &reg)) {
        if (rda5807_read((uint8_t)reg, &value)) {
            cli_put(out, "value", "0x%04x", (unsigned)value);
        } else {
            cli_error(out, "i2c"); // no answer from the chip
        }
    }
}

// fm write REG VALUE: an RDA5807M register written
static void run_fm_write(cli_args_t *args, cli_out_t *out)
{
    uint32_t reg;
    uint32_t value;

    if (args->count != 2) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFF, &reg) && cli_unsigned(out, args->word[1], 0, 0xFFFF, &value)) {
        if (rda5807_write((uint8_t)reg, (uint16_t)value)) {
            cli_ok(out);
        } else {
            cli_error(out, "i2c");
        }
    }
}

// flash write ADDR HEX: bytes into the data flash window (flash_write(): the sector read, changed, written)
static void run_flash_write(cli_args_t *args, cli_out_t *out)
{
    uint8_t *data;
    uint32_t address;
    uint32_t n;

    if (args->count != 2) {
        cli_error(out, "args");
        return;
    }
    if (cli_unsigned(out, args->word[0], 0, 0xFFFFFFFFu, &address) &&
        cli_hex(out, args->word[1], &data, &n)) {
        if (flash_write(address, data, n)) {
            cli_ok(out);
        } else {
            cli_error(out, "flash");
        }
    }
}

const cli_command_t cli_debug_commands[] = {
    {"mem read", "", run_mem_read},
    {"mem write", "", run_mem_write},
    {"mem get", "", run_mem_get},
    {"mem set", "", run_mem_set},
    {"mem bits", "", run_mem_bits},
    {"call", "", run_call},
    {"reboot", "", run_reboot},
    {"fd read", "", run_fd_read},
    {"fm read", "", run_fm_read},
    {"fm write", "", run_fm_write},
    {"flash write", "", run_flash_write},
    {NULL, NULL, NULL},
};

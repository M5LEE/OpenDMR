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

#ifndef DM32_DMR_IDS_H
#define DM32_DMR_IDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The DMR ID database the OpenGD77 CPS writes into the flash window (dmr_ids.c, uiUtilities.c dmrIDCacheInit() /
// dmrIDLookup() of the main firmware): "callsign name ..." of a DMR ID, and the caller's text as the contact display
// priority of the settings asks (the codeplug contacts or the database first; the talker alias is the shown one's).

void dmr_ids_init(void); // reads the database header (again after a CPS write)
uint32_t dmr_ids_count(void);
bool dmr_ids_lookup(uint32_t id, char *text, size_t size);

// Ours (tools/ids/id_db.py), when it is there: a caller with its place. "" for what is not known.
typedef struct {
    char callsign[16];
    char name[64];
    char city[64];
    char state[64];
    char country[64];
} dmr_ids_info_t;

bool dmr_ids_info(uint32_t id, dmr_ids_info_t *info);           // false: not in it (or no database of ours)
bool dmr_ids_country(uint32_t id, char *country, size_t size); // from the ID's first digits, in the database or not

// The text of a caller: its private call contact or its database entry, in the order of the settings; "" when none
void dmr_ids_caller_text(uint32_t id, char *text, size_t size);
bool dmr_ids_talker_alias_first(void); // the settings prefer the talker alias to the text
// A caller of this mode (CODEPLUG_MODE_x) looked up in the DMR IDs and the contacts: DMR always; P25 unless "P25 ID
// lookup" is off (its IDs are often DMR IDs on amateur systems, not elsewhere: #126); NXDN never (its own numbering)
bool dmr_ids_lookup_for(uint8_t mode);

#endif

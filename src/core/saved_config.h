/*
 * RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
 * Copyright (C) 2026 Daniel Jameson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The unit's own settings, kept in the Pico's flash so that they stay with the unit when the SD card is changed
 * (docs/sd-card.md, "Settings in flash"). They are RMFE.CFG's options that belong to the unit (config_part_t:
 * all but idc-rom, which names a file on the card), kept as RMFE.CFG's text, so a record saved by one firmware
 * reads in another: an option it doesn't know is ignored, and one it lacks keeps its default. The images in the
 * drives aren't kept here: IMAGE_x.CFG and INIT_x.CFG stay on the card, with the images they name.
 *
 * Where the settings come from (saved_config_load):
 *   - card (the default, and with nothing saved): the defaults, then RMFE.CFG, as if there were no flash.
 *   - flash: the defaults, then the saved settings, then only the card's own options (idc-rom) from RMFE.CFG.
 *     The settings menu then saves its changes in the flash rather than in RMFE.CFG.
 *
 * The record: "RMFS", its format (1), flags (bit 0: in use, the settings come from the flash), the text's length
 * (LE16), a CRC-32 (IEEE 802.3, LE32) of the format, flags, length and text, then the text. Erased flash (FF) or a
 * record that doesn't check is none.
 */
#ifndef RMFE_CORE_SAVED_CONFIG_H
#define RMFE_CORE_SAVED_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/config.h"

#define SAVED_CONFIG_MAX    1024u /* a record's bytes, at most: the text of every unit option fits with room over */
#define SAVED_CONFIG_HEADER 12u

/* The record for c's unit options, with `in_use` its flag, into out (cap bytes), its length in *len. False if it
 * doesn't fit. */
bool saved_config_encode(const config_t *c, bool in_use, uint8_t *out, size_t cap, size_t *len);

/* Reads a record (from the start of rec, up to len bytes; what follows it is ignored): true if there is one that
 * checks, with its flag in *in_use and its settings read over c (which should hold the defaults; warn, which may be
 * NULL, is told of options it ignores). False, with c and *in_use untouched, if there is none. */
bool saved_config_decode(const uint8_t *rec, size_t len, config_t *c, bool *in_use, config_warn_fn warn, void *ctx);

/* The settings in force (see above), into c: rec and rec_len the flash's record (or none), cfg and cfg_len
 * RMFE.CFG's text (cfg_len 0 if there is none or no card). Returns true if they come from the flash. *saved is
 * whether there is a record. Warnings for RMFE.CFG go to cfg_warn, for the record to saved_warn (either may be
 * NULL). */
bool saved_config_load(config_t *c, const uint8_t *rec, size_t rec_len, const char *cfg, size_t cfg_len, bool *saved,
                       config_warn_fn cfg_warn, config_warn_fn saved_warn, void *ctx);

#endif

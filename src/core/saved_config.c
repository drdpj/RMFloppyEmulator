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

/* The unit's settings in the Pico's flash: see saved_config.h. */
#include "core/saved_config.h"

#include <string.h>

#include "core/bytes.h"
#include "core/rmfe_assert.h"

#define FORMAT     1u
#define FLAG_INUSE 0x01u
static const uint8_t magic[4] = {'R', 'M', 'F', 'S'};

/* CRC-32 (IEEE 802.3, reflected, as zlib's crc32), bit by bit: a record is checked once at start-up. */
static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
    crc = ~crc;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (unsigned b = 0; b < 8u; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

bool saved_config_encode(const config_t *c, bool in_use, uint8_t *out, size_t cap, size_t *len) {
    RMFE_ASSERT(c && out && len);
    if (cap < SAVED_CONFIG_HEADER) return false;
    size_t text_len = 0;
    size_t room = cap - SAVED_CONFIG_HEADER;
    if (room > 0xFFFFu) room = 0xFFFFu;
    /* char and uint8_t are the same size: the text is bytes in the record */
    if (!config_format_unit(c, (char *)(out + SAVED_CONFIG_HEADER), room, &text_len)) return false;
    memcpy(out, magic, sizeof magic);
    out[4] = FORMAT;
    out[5] = in_use ? FLAG_INUSE : 0u;
    bytes_put_le16(out + 6, (uint16_t)text_len);
    uint32_t crc = crc32_update(0, out + 4, 4u);
    crc = crc32_update(crc, out + SAVED_CONFIG_HEADER, text_len);
    bytes_put_le32(out + 8, crc);
    *len = SAVED_CONFIG_HEADER + text_len;
    return true;
}

bool saved_config_decode(const uint8_t *rec, size_t len, config_t *c, bool *in_use, config_warn_fn warn, void *ctx) {
    RMFE_ASSERT(c && in_use && (rec || len == 0));
    if (len < SAVED_CONFIG_HEADER || memcmp(rec, magic, sizeof magic) != 0 || rec[4] != FORMAT) return false;
    size_t text_len = bytes_get_le16(rec + 6);
    if (text_len > len - SAVED_CONFIG_HEADER) return false;
    uint32_t crc = crc32_update(0, rec + 4, 4u);
    crc = crc32_update(crc, rec + SAVED_CONFIG_HEADER, text_len);
    if (crc != bytes_get_le32(rec + 8)) return false;
    *in_use = (rec[5] & FLAG_INUSE) != 0;
    /* char and uint8_t are the same size: the text is bytes in the record */
    config_parse_part(c, (const char *)(rec + SAVED_CONFIG_HEADER), text_len, CONFIG_PART_UNIT, warn, ctx);
    return true;
}

bool saved_config_load(config_t *c, const uint8_t *rec, size_t rec_len, const char *cfg, size_t cfg_len, bool *saved,
                       config_warn_fn cfg_warn, config_warn_fn saved_warn, void *ctx) {
    RMFE_ASSERT(c && saved && (cfg || cfg_len == 0));
    config_defaults(c);
    bool in_use = false;
    *saved = saved_config_decode(rec, rec_len, c, &in_use, saved_warn, ctx);
    if (*saved && in_use) {
        config_parse_part(c, cfg, cfg_len, CONFIG_PART_CARD, cfg_warn, ctx);
        return true;
    }
    config_defaults(c); /* a record not in use has been read over them */
    config_parse(c, cfg, cfg_len, cfg_warn, ctx);
    return false;
}

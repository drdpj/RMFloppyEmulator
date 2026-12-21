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
#include "core/disk.h"

#include <string.h>

#include "core/rmfe_assert.h"

#define FMT_FM_FIRST_MARK  (73u + 6u)
#define FMT_FM_SECTOR      188u
#define FMT_FM_CELLS       32u /* per byte at 125 kbit/s */
#define FMT_MFM_FIRST_MARK (146u + 15u)
#define FMT_MFM_SECTOR     654u
#define FMT_MFM_CELLS      16u /* per byte at 250 kbit/s */

#define FMT8_FM_FIRST_MARK  (73u + 6u)
#define FMT8_FM_SECTOR      190u
#define FMT8_MFM_FIRST_MARK (146u + 15u)
#define FMT8_MFM_SECTOR     378u
/* Cells per byte, as a fraction: a revolution (DISK_CELLS_PER_REV) over its bytes at 360 rpm, 250000 / 8 / 6 FM
 * and 500000 / 8 / 6 MFM: 19.2 and 9.6. */
#define FMT8_FM_CELLS_NUM  96u
#define FMT8_MFM_CELLS_NUM 48u
#define FMT8_CELLS_DEN     5u

uint32_t disk_rm_format_pos(bool fm, unsigned i) {
    return fm ? (FMT_FM_FIRST_MARK + FMT_FM_SECTOR * i) * FMT_FM_CELLS
              : (FMT_MFM_FIRST_MARK + FMT_MFM_SECTOR * i) * FMT_MFM_CELLS;
}

uint32_t disk_rm_format_pos_8in(bool fm, unsigned i) {
    return fm ? (FMT8_FM_FIRST_MARK + FMT8_FM_SECTOR * i) * FMT8_FM_CELLS_NUM / FMT8_CELLS_DEN
              : (FMT8_MFM_FIRST_MARK + FMT8_MFM_SECTOR * i) * FMT8_MFM_CELLS_NUM / FMT8_CELLS_DEN;
}

void disk_track_clear(disk_track_t *t, uint8_t cyl, uint8_t side) {
    t->cyl = cyl;
    t->side = side;
    t->fm = false;
    t->rate_kbps = 250;
    t->count = 0;
    t->data_used = 0;
}

disk_status_t disk_track_add(disk_track_t *t, const disk_sector_t *s, const uint8_t *data) {
    if (t->count >= DISK_MAX_SECTORS || s->size > DISK_MAX_TRACK_DATA - t->data_used) return DISK_ERR_FULL;
    disk_sector_t *d = &t->secs[t->count++];
    *d = *s;
    d->data_off = t->data_used;
    if (data) {
        memcpy(t->data + t->data_used, data, s->size);
    } else {
        memset(t->data + t->data_used, 0, s->size);
    }
    t->data_used += s->size;
    return DISK_OK;
}

int disk_track_find(const disk_track_t *t, uint8_t r, uint32_t pos) {
    int best = -1;
    uint32_t best_wait = UINT32_MAX;
    for (unsigned i = 0; i < t->count; i++) {
        if (t->secs[i].r != r) continue;
        uint32_t wait = (t->secs[i].pos + DISK_CELLS_PER_REV - pos % DISK_CELLS_PER_REV) % DISK_CELLS_PER_REV;
        if (wait < best_wait) {
            best_wait = wait;
            best = (int)i;
        }
    }
    return best;
}

void disk_track_write_part(disk_track_t *t, unsigned idx, uint32_t offset, const uint8_t *data, uint32_t len) {
    disk_sector_t *s = &t->secs[idx];
    RMFE_ASSERT(offset <= s->size && len <= s->size - offset);
    memcpy(t->data + s->data_off + offset, data, len);
    s->flags = 0;
}

void disk_track_write(disk_track_t *t, unsigned idx, const uint8_t *data) {
    disk_sector_t *s = &t->secs[idx];
    memcpy(t->data + s->data_off, data, s->size);
    s->flags = 0;
}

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
#include "core/disk_img.h"

#include <stddef.h>
#include <string.h>

typedef struct {
    uint32_t file_len;
    uint8_t cylinders, sides;
    bool mfm;
} img_geometry_t;

/* RM's formats (disk_img.h): cylinder 0 is FM, 2048 bytes a side; the rest 2048 (FM) or 4608 (MFM). */
static const img_geometry_t geometries[] = {
    {40u * DISK_IMG_FM_TRACK, 40, 1, false},
    {2u * 40u * DISK_IMG_FM_TRACK, 40, 2, false},
    {DISK_IMG_FM_TRACK + 39u * DISK_IMG_MFM_TRACK, 40, 1, true},
    {2u * (DISK_IMG_FM_TRACK + 39u * DISK_IMG_MFM_TRACK), 40, 2, true},
    {DISK_IMG_FM_TRACK + 79u * DISK_IMG_MFM_TRACK, 80, 1, true},
    {2u * (DISK_IMG_FM_TRACK + 79u * DISK_IMG_MFM_TRACK), 80, 2, true},
};

disk_status_t disk_img_open(disk_img_t *img, disk_read_fn read, void *ctx, uint32_t file_len) {
    memset(img, 0, sizeof *img);
    for (size_t i = 0; i < sizeof geometries / sizeof geometries[0]; i++) {
        const img_geometry_t *g = &geometries[i];
        if (g->file_len != file_len) continue;
        img->read = read;
        img->ctx = ctx;
        img->cylinders = g->cylinders;
        img->sides = g->sides;
        img->mfm = g->mfm;
        img->side_size = file_len / g->sides;
        return DISK_OK;
    }
    return DISK_ERR_FORMAT;
}

/* The shape of a track: is it FM, its sectors and their size, and where its data starts in the file. */
typedef struct {
    bool fm;
    unsigned count;
    uint16_t size;
    uint32_t at;
} img_track_t;

static img_track_t track_shape(const disk_img_t *img, unsigned cyl, unsigned side) {
    img_track_t s;
    s.fm = !img->mfm || cyl == 0;
    s.count = s.fm ? DISK_IMG_FM_SECTORS : DISK_IMG_MFM_SECTORS;
    s.size = (uint16_t)(s.fm ? DISK_IMG_FM_SIZE : DISK_IMG_MFM_SIZE);
    s.at = side * img->side_size;
    if (cyl > 0) s.at += DISK_IMG_FM_TRACK + (cyl - 1u) * (uint32_t)(s.count * s.size);
    return s;
}

disk_status_t disk_img_load(const disk_img_t *img, unsigned cyl, unsigned side, disk_track_t *out) {
    if (side > 1) return DISK_ERR_RANGE;
    disk_track_clear(out, (uint8_t)cyl, (uint8_t)side);
    if (cyl >= img->cylinders || side >= img->sides) return DISK_OK; /* unformatted */

    img_track_t s = track_shape(img, cyl, side);
    out->fm = s.fm;
    out->rate_kbps = s.fm ? 125u : 250u;
    for (unsigned i = 0; i < s.count; i++) {
        disk_sector_t sec = {.c = (uint8_t)cyl,
                             .h = 0,
                             .r = (uint8_t)(i + 1u),
                             .n = s.fm ? 0u : 2u,
                             .size = s.size,
                             .pos = disk_rm_format_pos(s.fm, i)};
        disk_status_t st = disk_track_add(out, &sec, NULL);
        if (st != DISK_OK) return st;
    }
    if (!img->read(img->ctx, s.at, out->data, s.count * s.size)) return DISK_ERR_IO;
    return DISK_OK;
}

disk_status_t disk_img_save(const disk_img_t *img, disk_write_fn write, void *ctx, const disk_track_t *t) {
    if (t->cyl >= img->cylinders || t->side >= img->sides) return DISK_ERR_RANGE;
    img_track_t s = track_shape(img, t->cyl, t->side);
    if (t->fm != s.fm || t->count != s.count) return DISK_ERR_LAYOUT;
    uint16_t seen = 0; /* bit r-1 for each ID */
    for (unsigned i = 0; i < t->count; i++) {
        const disk_sector_t *x = &t->secs[i];
        if (x->r < 1u || x->r > s.count || (seen & (1u << (x->r - 1u)))) return DISK_ERR_LAYOUT;
        if (x->c != t->cyl || x->h != 0 || x->size != s.size || x->flags) return DISK_ERR_LAYOUT;
        seen = (uint16_t)(seen | (1u << (x->r - 1u)));
    }
    /* Usually the sectors are in ID order with their data together, and the whole track is one write. */
    bool in_order = true;
    for (unsigned i = 0; i < t->count && in_order; i++)
        in_order = t->secs[i].r == i + 1u && t->secs[i].data_off == t->secs[0].data_off + i * s.size;
    if (in_order) return write(ctx, s.at, t->data + t->secs[0].data_off, s.count * s.size) ? DISK_OK : DISK_ERR_IO;
    for (unsigned i = 0; i < t->count; i++) {
        const disk_sector_t *x = &t->secs[i];
        if (!write(ctx, s.at + (uint32_t)(x->r - 1u) * s.size, t->data + x->data_off, s.size)) return DISK_ERR_IO;
    }
    return DISK_OK;
}

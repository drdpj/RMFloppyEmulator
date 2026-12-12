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

#include "support/synth_disc.h"

#include <string.h>

/* xorshift32, seeded per sector: the data is the same however the disc is built. */
static uint32_t next(uint32_t *x) {
    *x ^= *x << 13;
    *x ^= *x >> 17;
    *x ^= *x << 5;
    return *x;
}

static void fill(uint8_t *p, uint32_t n, uint32_t seed) {
    uint32_t x = seed ? seed : 1u;
    for (uint32_t k = 0; k < n; k++)
        p[k] = (uint8_t)next(&x);
}

static void add(synth_track_t *t, const synth_disc_t *d, unsigned cyl, unsigned side, uint8_t r, uint32_t copy) {
    unsigned i = t->count++;
    enc_sector_t *s = &t->secs[i];
    memset(s, 0, sizeof *s);
    s->c = (uint8_t)cyl;
    s->h = 0; /* RM discs record head 0 on side 1 too */
    s->r = r;
    s->n = t->fm ? 0 : 2;
    s->data = t->data[i];
    fill(t->data[i], 128u << s->n, d->seed ^ (cyl << 24) ^ (side << 20) ^ ((uint32_t)r << 8) ^ copy);
}

void synth_track(const synth_disc_t *d, unsigned cyl, unsigned side, synth_track_t *t) {
    memset(t, 0, sizeof *t);
    t->fm = d->all_fm || cyl == 0;
    t->gap3 = t->fm ? 27 : 80; /* RM FORMAT's gaps (core/disk.h, disk_rm_format_pos) */
    unsigned n = t->fm ? 16 : 9;
    bool p = d->protect;
    for (unsigned r = 1; r <= n; r++) {
        if (p && cyl == SYNTH_MISSING_CYL && side == 0 && r == SYNTH_MISSING_R) continue;
        add(t, d, cyl, side, (uint8_t)r, 0);
        if (p && cyl == SYNTH_DUP_CYL && side == SYNTH_DUP_SIDE && r == 7) {
            add(t, d, cyl, side, SYNTH_DUP_R, 0x5A5A); /* the same ID again, other data */
            t->gap3 = 30;                              /* ten sectors: shorter gaps, so they fit */
        }
    }
    for (unsigned i = 0; p && i < t->count; i++) {
        enc_sector_t *s = &t->secs[i];
        if (cyl == SYNTH_BADCRC_CYL && side == 1 && s->r == SYNTH_BADCRC_R) s->bad_data_crc = true;
        if (cyl == SYNTH_NODATA_CYL && side == 0 && s->r == SYNTH_NODATA_R) s->no_data = true;
    }
}

/* ---- IMD (Dave Dunfield's ImageDisk format) ---------------------------------------------------------------------- */

uint32_t synth_imd(const synth_disc_t *d, uint8_t *out, uint32_t cap) {
    static const char head[] = "IMD 1.18: 01/01/2026 00:00:00\r\nsynthetic test disc\r\n\x1a";
    static synth_track_t t;
    uint32_t n = 0;
#define PUT(b)                                                                                                         \
    do {                                                                                                               \
        if (n >= cap) return 0;                                                                                        \
        out[n++] = (uint8_t)(b);                                                                                       \
    } while (0)
    for (unsigned k = 0; k + 1 < sizeof head; k++)
        PUT(head[k]);
    for (unsigned c = 0; c < d->cylinders; c++) {
        for (unsigned s = 0; s < d->sides; s++) {
            synth_track(d, c, s, &t);
            PUT(t.fm ? 2 : 5); /* 250 kbit/s FM (125 kbit/s data), 250 kbit/s MFM */
            PUT(c);
            PUT(s | 0x40u); /* a head map: H is 0 on side 1 */
            PUT(t.count);
            PUT(t.secs[0].n);
            for (unsigned i = 0; i < t.count; i++)
                PUT(t.secs[i].r);
            for (unsigned i = 0; i < t.count; i++)
                PUT(t.secs[i].h);
            for (unsigned i = 0; i < t.count; i++) {
                const enc_sector_t *x = &t.secs[i];
                if (x->no_data) {
                    PUT(0); /* data unavailable */
                    continue;
                }
                PUT(x->bad_data_crc ? 5 : 1);
                for (unsigned k = 0; k < 128u << x->n; k++)
                    PUT(x->data[k]);
            }
        }
    }
#undef PUT
    return n;
}

/* ---- HFE v1 (HxC Floppy Emulator): a 512-byte header, the track list, then each track's sides in 256-byte halves of
 * 512-byte blocks, every byte's cells LSB first ------------------------------------------------------------------- */

static uint8_t rev(uint8_t b) {
    uint8_t r = 0;
    for (int k = 0; k < 8; k++)
        r = (uint8_t)(r | (((b >> k) & 1u) << (7 - k)));
    return r;
}

uint32_t synth_hfe(const synth_disc_t *d, uint8_t *out, uint32_t cap) {
    static synth_track_t t;
    static uint8_t cells[2][SYNTH_HFE_SIDE];
    const uint32_t blocks_per_track = (SYNTH_HFE_SIDE + 255u) / 256u;
    const uint32_t len = (2u + d->cylinders * blocks_per_track) * 512u;
    if (len > cap) return 0;
    memset(out, 0xFF, len);
    memcpy(out, "HXCPICFE", 8);
    out[0x08] = 0; /* revision */
    out[0x09] = d->cylinders;
    out[0x0A] = d->sides;
    out[0x0B] = 0x00; /* ISO/IBM MFM */
    out[0x0C] = 250 & 0xFF;
    out[0x0D] = 0; /* 250 kbit/s */
    out[0x0E] = 300 & 0xFF;
    out[0x0F] = 300 >> 8; /* rpm */
    out[0x10] = 0x07;     /* generic Shugart */
    out[0x12] = 1;        /* track list at block 1 */
    out[0x13] = 0;
    if (!d->all_fm) {
        out[0x16] = 0x00; /* cylinder 0, each side: its own encoding, ISO/IBM FM */
        out[0x17] = 0x02;
        out[0x18] = 0x00;
        out[0x19] = 0x02;
    } else {
        out[0x0B] = 0x02;
    }
    for (unsigned c = 0; c < d->cylinders; c++) {
        uint32_t block = 2u + c * blocks_per_track;
        out[512 + c * 4] = (uint8_t)block;
        out[512 + c * 4 + 1] = (uint8_t)(block >> 8);
        out[512 + c * 4 + 2] = (uint8_t)(SYNTH_HFE_SIDE * 2u);
        out[512 + c * 4 + 3] = (uint8_t)((SYNTH_HFE_SIDE * 2u) >> 8);
        for (unsigned s = 0; s < 2; s++) {
            memset(cells[s], s < d->sides ? 0x00 : 0xAA, SYNTH_HFE_SIDE);
            if (s >= d->sides) continue;
            synth_track(d, c, s, &t);
            enc_t e;
            enc_init(&e, cells[s], SYNTH_HFE_SIDE, t.fm ? 2 : 1);
            if (t.fm)
                enc_fm_track(&e, t.secs, t.count, t.gap3);
            else
                enc_mfm_track(&e, t.secs, t.count, t.gap3);
            if (e.overflow) return 0;
        }
        uint8_t *p = out + block * 512u;
        for (uint32_t done = 0; done < SYNTH_HFE_SIDE; done += 256, p += 512) {
            uint32_t m = SYNTH_HFE_SIDE - done < 256 ? SYNTH_HFE_SIDE - done : 256;
            for (uint32_t k = 0; k < m; k++) {
                p[k] = rev(cells[0][done + k]);
                p[256 + k] = rev(cells[1][done + k]);
            }
        }
    }
    return len;
}

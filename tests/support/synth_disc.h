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
 * Test-only: whole synthetic discs, built in memory as an IMD and as an HFE of the same disc, for the tests that
 * would otherwise need real discs (testdata/, never in the repo). Nothing in them comes from a real disc: the layout
 * follows RM's FORMAT as docs/protocol.md describes it (cylinder 0 FM 16 x 128 on each side, the rest MFM 9 x 512,
 * C the cylinder, H 0 on both sides), the data is pseudo-random from a seed, and the "protected" disc adds
 * features of their own kind, not copied from any disc: a duplicate sector ID, a missing sector, a data CRC error
 * and an ID with no data field. The HFE's tracks come from support/ibm_encode.c, which shares no code with the
 * library under test.
 */
#ifndef RMFE_TESTS_SYNTH_DISC_H
#define RMFE_TESTS_SYNTH_DISC_H

#include <stdbool.h>
#include <stdint.h>

#include "support/ibm_encode.h"

#define SYNTH_MAX_SECTORS 16u
#define SYNTH_HFE_SIDE    12500u /* bytes of cells per side: 100000 cells, one revolution at 500k cells/s */

typedef struct {
    bool fm;
    uint8_t count;
    unsigned gap3;
    enc_sector_t secs[SYNTH_MAX_SECTORS];
    uint8_t data[SYNTH_MAX_SECTORS][512];
} synth_track_t;

/* A disc: its shape, and what each track holds. */
typedef struct {
    uint8_t cylinders, sides;
    bool all_fm;   /* single density: every track FM 16 x 128 */
    bool protect;  /* add the protection-like features (needs 2 sides and at least 5 cylinders) */
    uint32_t seed; /* for the sector data */
} synth_disc_t;

/* Track (cyl, side) of the disc. */
void synth_track(const synth_disc_t *d, unsigned cyl, unsigned side, synth_track_t *t);

/* The disc as an IMD file in out: its length, or 0 if it doesn't fit in cap. */
uint32_t synth_imd(const synth_disc_t *d, uint8_t *out, uint32_t cap);

/* The disc as an HFE (v1) file in out, 250 kbit/s, FM tracks at half rate: its length, or 0 if it doesn't fit. */
uint32_t synth_hfe(const synth_disc_t *d, uint8_t *out, uint32_t cap);

/* The protected disc's features, for the tests to check. */
#define SYNTH_DUP_CYL     2u /* side 1: IDs 1-7, 6 again (other data), 8, 9 */
#define SYNTH_DUP_SIDE    1u
#define SYNTH_DUP_R       6u
#define SYNTH_MISSING_CYL 3u /* side 0: no sector 4 */
#define SYNTH_MISSING_R   4u
#define SYNTH_BADCRC_CYL  3u /* side 1: sector 2's data CRC is wrong */
#define SYNTH_BADCRC_R    2u
#define SYNTH_NODATA_CYL  4u /* side 0: sector 9 has an ID and no data field */
#define SYNTH_NODATA_R    9u

#endif

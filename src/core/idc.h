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
 * The disc unit's command layer: what the IDC firmware does with each command byte from the 480Z
 * (docs/protocol.md, "Command layer"). This is the high-level reimplementation; every behaviour cites
 * the IDC3 ROM address or MAME trace it copies.
 *
 * Every command is implemented. 0B runs the routines we know (the Prestel software's modem driver and the code of
 * RM's test programs, core/idc_routine.h) and reports anything else, unrun (see idc_exec_hook_t). The disc commands are
 * in idc_disk.c, the aux port's (12-15, 17) in idc_aux.c. docs/protocol.md, "Implementation status", lists the choices
 * made where the ROM leaves the device free. The MAME comparison tests (tests/mame/) check all of this byte for byte
 * against the real IDC3 firmware.
 */
#ifndef RMFE_CORE_IDC_H
#define RMFE_CORE_IDC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/aux_port.h"
#include "core/disk.h"
#include "core/link.h"

/* Command bytes [IDC3 jump table 0ac2] */
#define IDC_CMD_MONITOR     0xFEu
#define IDC_CMD_BOOT_BLOCK  0xFFu
#define IDC_CMD_GO_FAST     0x00u
#define IDC_CMD_CONFIGURE   0x05u
#define IDC_CMD_SET_RETRIES 0x07u
#define IDC_CMD_ERROR_LOG   0x09u
#define IDC_CMD_UPLOAD      0x0Au
#define IDC_CMD_EXECUTE     0x0Bu
#define IDC_CMD_VERSION     0x11u
#define IDC_CMD_AUX_RATE    0x12u /* the aux port (SIO channel A): core/aux_port.h */
#define IDC_CMD_AUX_SEND    0x13u
#define IDC_CMD_AUX_RX_ST   0x14u
#define IDC_CMD_AUX_RECEIVE 0x15u
#define IDC_CMD_AUX_TX_ST   0x17u
#define IDC_CMD_NOP         0x16u

/* Status bytes [docs/protocol.md "Status / error bytes"] */
#define IDC_STATUS_OK          0x00u
#define IDC_STATUS_BAD_PARAM   0x20u /* IDC3 0ecb, 0edd */
#define IDC_STATUS_UNKNOWN_CMD 0x40u /* IDC3 0a77 */
#define IDC_STATUS_CHECKSUM    0x10u /* IDC3 0ce5: upload checksum wrong */
#define IDC_VERSION_BYTE       0x31u /* IDC3 0d66: '1' */

#define IDC_DRIVES 8u /* logical drives: one side of one physical drive (docs/protocol.md "Parameter bytes") */
/* Drives this device presents: drive 0 holds CP/M's A: (side 0) and C: (side 1), drive 1 B: and D:
 * (docs/protocol.md, "The drive byte"). The IDC addresses up to 4; drives 2 and 3 are never ready. */
#define IDC_PHYS_DRIVES 2u

#define IDC_CMD_LOGIN      0x01u
#define IDC_CMD_READ       0x02u
#define IDC_CMD_WRITE      0x03u
#define IDC_CMD_WRITE_VER  0x04u
#define IDC_CMD_PROBE      0x06u
#define IDC_CMD_FLUSH      0x08u
#define IDC_CMD_FORMAT     0x0Cu
#define IDC_CMD_VERIFY     0x0Du
#define IDC_CMD_READ_ID    0x0Eu
#define IDC_CMD_WRITE_ID   0x0Fu
#define IDC_CMD_WRITE_ID_V 0x10u

/* Probe (06) format byte [IDC3 0bf9-0c71; traces: 0A for a 40-track disc and 0E for an 80-track one, both in
 * 80-track drives] */
#define IDC_PROBE_8_INCH   0x01u /* the drive is 8-inch: then neither bit below is set [IDC3 0c5a] */
#define IDC_PROBE_MFM      0x02u
#define IDC_PROBE_96TPI    0x04u /* the disc is 80-track */
#define IDC_PROBE_QD_DRIVE 0x08u /* the drive is 80-track */
#define IDC_QD_CYLINDERS   43u   /* an image with this many cylinders or more is an 80-track (QD) disc */

/* Disc errors: WD1793 status bits, as the IDC passes them on [IDC3 02c3, 0314] */
#define IDC_STATUS_NOT_READY     0x80u
#define IDC_STATUS_WRITE_PROTECT 0x40u
#define IDC_STATUS_NOT_FOUND     0x10u /* record not found (also: wrong density) */
#define IDC_STATUS_CRC           0x08u
#define IDC_STATUS_VERIFY        0x02u /* the read-back after a write differed [IDC3 11a1] */
#define IDC_STATUS_WRITE_BACK                                                                                          \
    0x01u /* added to an error writing the cache back (08, or to free a buffer) [IDC3 109f]                            \
           */

/* Drive byte fields, after idc_param_byte() */
#define IDC_PARAM_SIDE  0x01u
#define IDC_PARAM_DRIVE 0x06u
#define IDC_PARAM_MFM   0x20u
#define IDC_PARAM_ALL   0x08u /* command 08: flush every drive */

/*
 * The discs, supplied by the platform (images on the SD card; the tests' in-memory discs).
 * position() is the drive's disc's rotational position now, in cells from the index (0 .. DISK_CELLS_PER_REV-1):
 * it decides which of several sectors with the same ID a read finds, as on a real drive. Each drive spins on
 * its own, so each has its own index.
 */
typedef struct {
    void *ctx;
    bool (*present)(void *ctx, unsigned drive);
    unsigned (*cylinders)(void *ctx, unsigned drive);
    disk_status_t (*load)(void *ctx, unsigned drive, unsigned cyl, unsigned side, disk_track_t *t);
    disk_status_t (*save)(void *ctx, unsigned drive, const disk_track_t *t);
    uint32_t (*position)(void *ctx, unsigned drive);
    /* Optional (NULL: never): whether the drive's disc is an 8-inch one, which a drive whose type follows the
     * image (IDC_DRIVE_FOLLOW_IMAGE) then is (docs/protocol.md, "8-inch drives"). */
    bool (*eight_inch)(void *ctx, unsigned drive);
} idc_drives_t;

/*
 * What kind of drive each of ours is. The IDC finds out when a drive is first used: 8-inch if an index pulse comes
 * with the 8-inch select on [IDC3 054b-05a0], else 5.25", which it then steps to tell 40 tracks from 80
 * [IDC3 0255-0297]. We have no drive to ask, so it is a setting, and it decides the drive bits of the 06 probe,
 * the track limit and, for 8-inch, the formats (docs/protocol.md, "8-inch drives").
 * FOLLOW_IMAGE (the default) makes an 8-inch image (idc_drives_t.eight_inch) an 8-inch drive, an image of
 * IDC_QD_CYLINDERS cylinders or more an 80-track drive, and anything else a 40-track one. MAME's
 * MQ2 has 80-track drives (525qd), so the MAME comparison sets IDC_DRIVE_80_TRACK.
 */
typedef enum {
    IDC_DRIVE_FOLLOW_IMAGE = 0,
    IDC_DRIVE_40_TRACK,
    IDC_DRIVE_80_TRACK,
    IDC_DRIVE_8_INCH, /* 77 tracks, 26 sectors of 128 (FM) or 256 (MFM) */
} idc_drive_type_t;

/* One cached track per drive, like the IDC's write-back cache [IDC3 108f-11c8]. */
/*
 * The IDC caches in 512-byte buffers of four records, with a state per record [IDC3 1221-126e, IX+7]. A buffer
 * whose four records have all been written goes to the disc at once [10a6-10b2]; the rest wait for 08 or for
 * the buffer to be needed. We keep the whole track, and per buffer which records were written (a bit each)
 * and whether its sector is missing from the track, so errors come out where the IDC's do.
 */
#define IDC_CACHE_BUFFERS 13u /* per track: 52 records of 8-inch MFM / 4 */
typedef struct {
    bool valid, dirty;                  /* dirty: the track differs from the disc */
    uint8_t written[IDC_CACHE_BUFFERS]; /* records written since the buffer was last on the disc */
    uint16_t missing;                   /* buffers written whose sector the track doesn't have (bit each) */
    disk_track_t t;
} idc_cache_t;
#define IDC_RAM_BASE  0xE000u /* 2 KB of RAM at E000, mirrored up to FFFF [MAME rm_mq2] */
#define IDC_RAM_BYTES 0x0800u

/*
 * Called when the 480Z asks the unit to run code it uploaded (command 0B) that isn't a routine we know
 * (core/idc_aux.h). The reimplementation has no Z80, so the code is not run: the platform shows it and saves ram
 * (the unit's 2 KB, as uploaded) for analysis.
 */
typedef void (*idc_exec_hook_t)(void *ctx, uint16_t address, const uint8_t ram[IDC_RAM_BYTES]);

/*
 * What the unit is doing, for a display (core/ui.h): told when a command starts, when a disc command's drive
 * (and track and record, or sector ID or count) have come, and when it ends, however it ends. Nothing in the
 * command layer depends on it.
 */
typedef enum {
    IDC_ACT_START = 0, /* cmd is set */
    IDC_ACT_DRIVE,     /* drive, side, and (has_track) track and third are set */
    IDC_ACT_END,
} idc_act_stage_t;

typedef struct {
    idc_act_stage_t stage;
    uint8_t cmd;
    bool has_drive;      /* a disc command, whose drive byte has come */
    uint8_t drive, side; /* physical drive and side, after the drive map */
    bool has_track;
    uint8_t track, third; /* the track, and the record (02/03/04), sector ID (0E/0F/10) or count (0C/0D) */
} idc_activity_t;

typedef void (*idc_activity_hook_t)(void *ctx, const idc_activity_t *a);

/*
 * The IDC's error log for one logical drive (one side of one drive), which 09 sends [IDC3 0ca3; the drive table's
 * IY+8 to IY+14]. A failed operation, after its retries, adds 1 to the total and to the counter of each of its
 * WD1793 status bits below [IDC3 0814-0832]; the narrow counters wrap, as the IDC's INC does.
 */
typedef struct {
    uint16_t total;   /* every failure [IDC3 0829-082e] */
    uint8_t seek;     /* status bit 4: record not found, seek error [0814] */
    uint8_t crc;      /* bit 3 [081b] */
    uint8_t verify;   /* bit 1 [0822] */
    uint16_t retries; /* retries used by operations that then worked [07f5-0811]: always 0 here, as an image never
                       * gives a different answer on a second try */
} idc_error_log_t;

typedef struct {
    link_t link;
    const uint8_t *boot_block; /* sent for command FF (from the user's IDC ROM: idc_find_boot_block) */
    size_t boot_len;
    uint8_t retries;               /* FE9D */
    uint8_t drive_map[IDC_DRIVES]; /* logical -> physical drive, FEA4-FEAB [IDC3 007f, 0b8d] */
    uint8_t sticky;                /* first error of the current command, echoed as status (FEA3) */
    uint8_t ram[IDC_RAM_BYTES];    /* the unit's RAM, as far as uploads (0A) are concerned */
    idc_exec_hook_t exec_hook;     /* optional */
    void *exec_ctx;
    const aux_io_t *aux;               /* the aux port; NULL: nothing plugged in (idc_set_aux) */
    aux_format_t aux_format;           /* as last set (12, or the Prestel routine's 17) */
    uint8_t aux_last;                  /* the last character received: the SIO's data register */
    idc_activity_hook_t activity_hook; /* optional */
    void *activity_ctx;
    idc_activity_t activity;
    /* Optional: told true just before the unit waits for a command byte, and false as soon as that wait ends.
     * Between the two the unit is idle, with nothing in progress: the platform may change a disc then
     * (idc_change_disc), or do other work in short steps while it waits (docs/plan.md, milestone 6). The same
     * while the Prestel routine waits for its next call (core/idc_aux.h), which touches no disc. */
    void (*idle_hook)(void *ctx, bool idle);
    void *idle_ctx;
    const idc_drives_t *drives; /* NULL: no drives (every disc command answers not ready) */
    idc_cache_t cache[IDC_PHYS_DRIVES];
    idc_drive_type_t drive_type[IDC_PHYS_DRIVES];
    idc_error_log_t error_log[IDC_DRIVES]; /* by logical drive, after the drive map [IDC3 0527: FEAD + 16n] */
} idc_t;

/* Sets up the unit: link at 9600 baud, identity drive map, retry count 1. boot_block may be NULL
 * (command FF is then answered as unknown). */
void idc_init(idc_t *d, const link_io_t *io, const uint8_t *boot_block, size_t boot_len);

/* Connects the discs (before idc_run). */
void idc_set_drives(idc_t *d, const idc_drives_t *drives);

/* Connects the aux port (before idc_run); NULL: nothing plugged in. */
void idc_set_aux(idc_t *d, const aux_io_t *aux);

/* Sets a drive's type (what the IDC's stepping test finds). drive is 0 (A:) or 1 (B:). */
void idc_set_drive_type(idc_t *d, unsigned drive, idc_drive_type_t type);

/* Writes every changed cached track back, as command 08 does with its all-drives bit. Returns the first error as
 * an IDC status byte, or IDC_STATUS_OK. (Before swapping an image the platform calls idc_change_disc instead.) */
uint8_t idc_flush_all(idc_t *d);

/*
 * A drive's disc is changing (the platform is about to take its image out, or put another in): only between
 * commands (see idle_hook). The drive's cached track is written back to the image it came from, as an 08 would,
 * and then forgotten, so the next command reads the new disc and nothing meant for the old one reaches it.
 * Returns the write-back's error as an IDC status (as 08 gives it, without bit 0), or IDC_STATUS_OK. The track
 * is forgotten either way. The 480Z isn't told: the protocol has no disc-change signal (docs/protocol.md).
 */
uint8_t idc_change_disc(idc_t *d, unsigned drive);

/* Waits for one command and serves it. LINK_RESET: the 480Z interrupted (the link is at 9600 again);
 * LINK_CLOSED: stop. */
link_status_t idc_serve_one(idc_t *d);

/* Serves commands until the link closes, starting afresh after every reset. */
void idc_run(idc_t *d);

/* A command's name, in a few lowercase words ("read", "boot block"), or "?" for a byte that isn't a command
 * (docs/protocol.md, "Command table"). */
const char *idc_command_name(uint8_t cmd);

/* Whether a command writes to the disc: 03, 04, 08 (writing the cache back), 0C, 0F and 10. */
bool idc_command_writes(uint8_t cmd);

/*
 * The drive/flags parameter byte as the IDC reads it [IDC3 0f77]: if the low two bits are 01 or 10
 * they are swapped (a parity trick); 00 and 11 are unchanged. Other bits pass through.
 */
uint8_t idc_param_byte(uint8_t raw);

/*
 * Finds the boot block (what command FF sends) in an IDC ROM image, by locating the FF handler
 * (ld bc,(len) / ld hl,block / ld a,(hl) / call send) and following its operands, so it works for any
 * revision laid out that way (IDC3: 1049 bytes at 1B2A; IDC5: 1181 bytes at 1B2A). Returns false if
 * the ROM isn't recognised. The block stays in the caller's ROM buffer; nothing is copied.
 */
bool idc_find_boot_block(const uint8_t *rom, size_t rom_len, const uint8_t **block, size_t *len);

#endif

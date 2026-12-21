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
 * Code the 480Z runs in the unit (0B) that we recognise and do ourselves (core/idc_routine.h). Facts from the
 * programs that send it, RM's MOTOR 1.0a (21.9.83) and IDC4FT 1.0a (21.10.83), from the IDC3 ROM, and from the
 * IDC's circuit diagram: docs/protocol.md, "RM's test programs". "MOTOR xxxx" and "IDC4FT xxxx" are addresses in
 * the programs as CP/M loads them (at 0100); "routine Exxx" is an address in the code as uploaded.
 */
#include "core/idc_routine.h"

#include "core/disk.h"
#include "core/idc_aux.h"
#include "core/rmfe_assert.h"

/* ---- recognising the code ---------------------------------------------------------------------------------------- */

#define NO_VARIABLE 0xFFFFu

typedef struct {
    uint16_t address, bytes;
    uint16_t variable; /* the offset of a byte the program sets before uploading, taken as 0 by the fingerprint */
    uint32_t fnv;      /* FNV-1a (32-bit) of the bytes as uploaded */
    idc_routine_t routine;
} known_t;

/* Longest first: a routine whose first bytes are a shorter one's is that one (they return before the rest). */
static const known_t known[] = {
    {0xE200u, 0x01FEu, NO_VARIABLE, 0xA3B2DAD7u, IDC_ROUTINE_PRESTEL},        /* BASICSV4 4e00, DISPLAY 4881 */
    {0xE200u, 0x00C4u, 0x00C2u, 0xA20F0D40u, IDC_ROUTINE_MOTOR_SPEED},        /* MOTOR 0470; the drive at E2C2 */
    {0xE000u, 0x00BFu, NO_VARIABLE, 0x82FA3405u, IDC_ROUTINE_FT_NOP},         /* IDC4FT 0457, its count 0521 (2 KB) */
    {0xE000u, 0x00A0u, NO_VARIABLE, 0xC8269DEEu, IDC_ROUTINE_FT_SIO_LINES},   /* IDC4FT 0857 */
    {0xE000u, 0x0097u, NO_VARIABLE, 0x110EACDBu, IDC_ROUTINE_FT_SIO_DATA},    /* IDC4FT 07bc */
    {0xE000u, 0x0060u, NO_VARIABLE, 0xC3A38890u, IDC_ROUTINE_FT_MOTOR_MONO},  /* IDC4FT 0b78 */
    {0xE000u, 0x004Fu, NO_VARIABLE, 0xCC4F9460u, IDC_ROUTINE_FT_CTC},         /* IDC4FT 062a */
    {0xE000u, 0x0048u, NO_VARIABLE, 0x37E40B7Du, IDC_ROUTINE_FT_RAM_PATTERN}, /* IDC4FT 051a, its count 0521 */
    {0xE000u, 0x0045u, NO_VARIABLE, 0x9832D5DEu, IDC_ROUTINE_FT_ROM_WAITS},   /* IDC4FT 0a34 */
    {0xE000u, 0x0019u, NO_VARIABLE, 0x5F1C04EAu, IDC_ROUTINE_FT_LED},         /* IDC4FT 146b */
    {0xE000u, 0x000Eu, NO_VARIABLE, 0x2AC878B6u, IDC_ROUTINE_FT_RAM_SIZE},    /* IDC4FT 0445 */
    {0xE000u, 0x0004u, NO_VARIABLE, 0x0863DA2Cu, IDC_ROUTINE_FT_ROM_ID},      /* IDC4FT 0a7d */
    {0xE000u, 0x0003u, NO_VARIABLE, 0x9260DE70u, IDC_ROUTINE_FT_ACK},         /* IDC4FT 043e */
};

static uint32_t fingerprint(const uint8_t ram[IDC_RAM_BYTES], const known_t *k) {
    uint32_t h = 0x811C9DC5u; /* FNV-1a's offset basis and prime */
    for (uint32_t i = 0; i < k->bytes; i++) {
        h ^= i == k->variable ? 0u : ram[(k->address + i) % IDC_RAM_BYTES];
        h *= 0x01000193u;
    }
    return h;
}

idc_routine_t idc_routine_identify(const uint8_t ram[IDC_RAM_BYTES], uint16_t address) {
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (known[i].address == address && fingerprint(ram, &known[i]) == known[i].fnv) return known[i].routine;
    }
    return IDC_ROUTINE_NONE;
}

const char *idc_routine_name(idc_routine_t r) {
    switch (r) {
        case IDC_ROUTINE_NONE:
            return "unknown";
        case IDC_ROUTINE_PRESTEL:
            return "Prestel modem";
        case IDC_ROUTINE_MOTOR_SPEED:
            return "MOTOR speed";
        case IDC_ROUTINE_FT_ACK:
            return "IDC4FT download";
        case IDC_ROUTINE_FT_RAM_SIZE:
            return "IDC4FT RAM size";
        case IDC_ROUTINE_FT_RAM_PATTERN:
            return "IDC4FT RAM pattern";
        case IDC_ROUTINE_FT_NOP:
            return "IDC4FT NOP";
        case IDC_ROUTINE_FT_CTC:
            return "IDC4FT CTC";
        case IDC_ROUTINE_FT_SIO_DATA:
            return "IDC4FT SIO data";
        case IDC_ROUTINE_FT_SIO_LINES:
            return "IDC4FT SIO lines";
        case IDC_ROUTINE_FT_ROM_WAITS:
            return "IDC4FT ROM waits";
        case IDC_ROUTINE_FT_ROM_ID:
            return "IDC4FT ROM id";
        case IDC_ROUTINE_FT_MOTOR_MONO:
            return "IDC4FT motor mono";
        case IDC_ROUTINE_FT_LED:
            return "IDC4FT LED";
    }
    return "unknown";
}

/* ---- waiting as the hardware would ------------------------------------------------------------------------------- */

/* The unit is idle meanwhile, as between commands (idc_t.idle_hook): none of these routines touches a disc's
 * contents, and MOTOR's can run for as long as the user likes. */
static link_status_t pause(idc_t *d, uint32_t us) {
    if (d->idle_hook) d->idle_hook(d->idle_ctx, true);
    link_status_t st = link_pause(&d->link, us);
    if (d->idle_hook) d->idle_hook(d->idle_ctx, false);
    return st;
}

/* ---- MOTOR: the speed of a drive ------------------------------------------------------------------------------------
 *
 * The routine selects the drive named by the active-low bits at E2C2 (0E A, 0D B, 0B E, 07 F: MOTOR 01df-0213)
 * [routine E2AE], waits for an index pulse to end and the next to begin, then counts passes of a loop of 400 T
 * states, 100 us at 4 MHz from RAM, which has no wait states (the ROM has: IDC4FT's test 5, below), until the next
 * index [routine E24F-E271]. The count plus 100, the delay before it began, is the revolution in units of 100 us:
 * 2000 at 300 rpm. It sends that less 1900 (076C), FF if 1899 (076B) or less (too fast), FE above 2153 (0869, too
 * slow) [routine E27B-E294], then polls the 480Z (ROM service 3): AA ends the routine with AA in A, any other byte
 * restarts it, and with none it measures again [routine E296-E2A9]. Each measurement starts at the index that ended
 * the last, so the drive goes round twice for each byte: one every 400 ms, as MAME's IDC sends them. MOTOR shows
 * (1900 + the byte) / 10 ms, and passes 5A-6E (199.0-200.9 ms) [MOTOR 0308-0322, 0432-0446]. With no index pulse
 * (no disc), the wait for one gives up after 65536 polls of 55 T states [routine E21C-E229] and sends 00.
 */
#define MOTOR_DRIVE_SELECT 0xE2C2u
#define MOTOR_UNITS_US     100u  /* one pass of the counting loop */
#define MOTOR_BASE         1900u /* 076C */
#define MOTOR_TOO_FAST     0xFFu /* the count + 100 at most 076B */
#define MOTOR_TOO_SLOW     0xFEu /* above 0869 */
#define MOTOR_SLOWEST      0x0869u
#define MOTOR_END          0xAAu
#define MOTOR_NO_INDEX     0x00u
#define MOTOR_NO_INDEX_US  901120u /* 65536 x 55 T states at 4 MHz */
#define MOTOR_US_PER_REV   (DISK_CELLS_PER_REV * DISK_US_PER_CELL)

static uint8_t motor_speed_byte(uint32_t rev_us) {
    uint32_t units = rev_us / MOTOR_UNITS_US;
    if (units < MOTOR_BASE) return MOTOR_TOO_FAST;
    if (units > MOTOR_SLOWEST) return MOTOR_TOO_SLOW;
    return (uint8_t)(units - MOTOR_BASE);
}

/* The physical drive selected by the active-low bits, or IDC_PHYS_DRIVES for one we don't have. */
static unsigned motor_drive(const idc_t *d) {
    unsigned selected = ~d->ram[MOTOR_DRIVE_SELECT % IDC_RAM_BYTES] & 0x0Fu;
    for (unsigned drive = 0; drive < IDC_PHYS_DRIVES; drive++) {
        if (selected == 1u << drive) return drive;
    }
    return IDC_PHYS_DRIVES;
}

/* One measurement: the wait for the next index, a revolution timed, and the byte. */
static link_status_t motor_measure(idc_t *d, uint8_t *speed) {
    unsigned drive = motor_drive(d);
    if (drive >= IDC_PHYS_DRIVES || !d->drives || !d->drives->present(d->drives->ctx, drive)) {
        *speed = MOTOR_NO_INDEX;
        return pause(d, MOTOR_NO_INDEX_US);
    }
    uint32_t pos = d->drives->position(d->drives->ctx, drive);
    link_status_t st = pause(d, (DISK_CELLS_PER_REV - pos % DISK_CELLS_PER_REV) * DISK_US_PER_CELL);
    if (st == LINK_OK) st = pause(d, MOTOR_US_PER_REV);
    *speed = motor_speed_byte(MOTOR_US_PER_REV); /* our discs turn at exactly 300 rpm */
    return st;
}

static link_status_t motor_speed(idc_t *d, uint8_t *result) {
    for (;;) {
        uint8_t speed, c;
        bool waiting = false;
        link_status_t st = motor_measure(d, &speed);
        if (st == LINK_OK) st = link_put(&d->link, speed);
        if (st == LINK_OK) st = link_poll(&d->link, &waiting);
        if (st == LINK_OK && waiting) st = link_get(&d->link, &c);
        if (st != LINK_OK) return st;
        if (waiting && c == MOTOR_END) {
            *result = MOTOR_END;
            return LINK_OK;
        }
    }
}

/* ---- IDC4FT: RM's final test of the disc unit -----------------------------------------------------------------------
 *
 * Each test uploads its code to E000 and runs it, then judges what it leaves in A [IDC4FT 153f]. The answers below
 * are a healthy unit's: what IDC4FT takes as a pass. Where the code measures hardware we don't have (the CTC's
 * clocks, the aux port through the shorting plug, the ROM's wait state, the motor's monostable), it is the
 * hardware's design that gives them; where it tests the RAM, our 2 KB mirrored through E000-FFFF does.
 */
#define FT_ACK          0x02u /* the code's own LD A,02 [routine E000]; anything else, "DOWNLOADING FAILED" [0326] */
#define FT_RAM_OK       0x02u /* "PATTERN TEST FAILED", "NOP TEST FAILED" unless 02 [IDC4FT 0353-0366] */
#define FT_CTC_OK       0x00u /* 10-13 name a fault [IDC4FT 057b-059e] */
#define FT_SIO_DATA_OK  0x55u /* 20: "RS232 DEAD"; 0-6: the rate that failed [IDC4FT 0692-06b9] */
#define FT_SIO_LINES_OK 0xAAu /* 21-25 name a line that failed [IDC4FT 06c2-06ec] */
/*
 * 65: the ROM's checksum (the sum of 0000-1FFD against the word at 1FFE) is right, and CTC1, counting 64 us ticks
 * down from 256, reads 1F-22 when it is done. Its loop takes 86 T states, plus one wait state for its one read
 * from the ROM: 8190 passes then leave it at 20 or 21 [routine E00E-E044; IDC4FT 0910-0929]. Without the ROM's
 * wait state it would read 40, "NO/TOO FEW WAITS" (31), as MAME's IDC, which has none, does.
 */
#define FT_ROM_WAITS_OK 0x65u
/*
 * ROM service 0 returns HL = 314D in IDC 3.1 [IDC3 01f4], whose version we answer to 11 (IDC_VERSION_BYTE). IDC4FT
 * takes L's bit 1 as "one drive" (clear: two), bits 0-2 + '2' as a version digit, and L shifted right three + '@' as
 * the revision letter ('I', which must be 'C' or later) [IDC4FT 093b-0986].
 */
#define FT_ROM_ID_L 0x4Du
/*
 * The motor-on monostable, a 74LS123 (IC21) with R11 220K and C25 150uF [IDC sch sheet 3]: about 0.37 R C, 12.2 s,
 * by the LS123's data sheet for a large capacitor (some give 0.45, 14.9 s). Its clear input is port 0E bit 4
 * (SMOTOR). The code sets and clears it 20 times, checking port 04 bit 0 follows (else 41 or 42), then sets it and
 * counts CTC1's 16 ms periods until it drops [routine E000-E04C]. It sends 40 and the count's low byte, and returns
 * the high byte [routine E04D-E05B]; IDC4FT shows 16 x the count in ms, and passes 8000-14999 [IDC4FT 0a9a-0ae1].
 */
#define FT_MONO_SENT     0x40u
#define FT_MONO_MS       12210u
#define FT_MONO_COUNT_MS 16u     /* CTC1: 4 MHz / 256 / 250 [routine E01A-E023] */
#define FT_LED_HALF_US   106500u /* 4000h passes of 26 T states [routine E010-E018], then it toggles the LED */

/* 8 at E400, then 2 at EC00: on a unit with 2 KB, mirrored, the second lands on the first [routine E000-E00D]. */
static uint8_t ft_ram_size(idc_t *d) {
    d->ram[0xE400u % IDC_RAM_BYTES] = 0x08u;
    d->ram[0xEC00u % IDC_RAM_BYTES] = 0x02u;
    return d->ram[0xE400u % IDC_RAM_BYTES];
}

static link_status_t ft_motor_mono(idc_t *d, uint8_t *result) {
    uint16_t count = (uint16_t)(FT_MONO_MS / FT_MONO_COUNT_MS);
    link_status_t st = pause(d, FT_MONO_MS * 1000u);
    if (st == LINK_OK) st = link_put(&d->link, FT_MONO_SENT);
    if (st == LINK_OK) st = link_put(&d->link, (uint8_t)(count & 0xFFu));
    *result = (uint8_t)(count >> 8);
    return st;
}

/* The LED flashes until the 480Z resets the unit, which is how IDC4FT's test 11 checks the reset [IDC4FT 12d1-1330]. */
static link_status_t ft_led(idc_t *d) {
    for (;;) {
        link_status_t st = pause(d, FT_LED_HALF_US);
        if (st != LINK_OK) return st;
    }
}

link_status_t idc_routine_run(idc_t *d, idc_routine_t r, uint8_t *result, bool *has_result) {
    RMFE_ASSERT(d && result && has_result);
    *has_result = true;
    switch (r) {
        case IDC_ROUTINE_NONE:
            break;
        case IDC_ROUTINE_PRESTEL:
            return idc_routine_prestel(d, result, has_result);
        case IDC_ROUTINE_MOTOR_SPEED:
            return motor_speed(d, result);
        case IDC_ROUTINE_FT_ACK:
            *result = FT_ACK;
            return LINK_OK;
        case IDC_ROUTINE_FT_RAM_SIZE:
            *result = ft_ram_size(d);
            return LINK_OK;
        case IDC_ROUTINE_FT_RAM_PATTERN:
        case IDC_ROUTINE_FT_NOP:
            *result = FT_RAM_OK;
            return LINK_OK;
        case IDC_ROUTINE_FT_CTC:
            *result = FT_CTC_OK;
            return LINK_OK;
        case IDC_ROUTINE_FT_SIO_DATA:
            *result = FT_SIO_DATA_OK;
            return LINK_OK;
        case IDC_ROUTINE_FT_SIO_LINES:
            *result = FT_SIO_LINES_OK;
            return LINK_OK;
        case IDC_ROUTINE_FT_ROM_WAITS:
            *result = FT_ROM_WAITS_OK;
            return LINK_OK;
        case IDC_ROUTINE_FT_ROM_ID:
            *result = FT_ROM_ID_L;
            return LINK_OK;
        case IDC_ROUTINE_FT_MOTOR_MONO:
            return ft_motor_mono(d, result);
        case IDC_ROUTINE_FT_LED:
            *has_result = false;
            return ft_led(d);
    }
    RMFE_ASSERT(false); /* a routine idc_routine_identify() never gives */
    return LINK_CLOSED;
}

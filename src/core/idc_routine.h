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
 * Internal to the command layer: code the 480Z uploads (0A) and runs (0B) in the unit, which we recognise and do
 * ourselves instead of running it, as we have no Z80 (docs/protocol.md, "Implementation decision" and "RM's test
 * programs"). Each is known by a fingerprint of its bytes in RAM, so it is the very code its program sends.
 *
 * Where the code tests the unit's hardware, we give what a healthy unit gives, which the program that sends it
 * takes as a pass: the answers are what its pass criteria accept (the program's addresses are cited with each).
 * Code that answers at the pace of the hardware (a revolution of the disc, the motor's monostable) waits as long
 * on the link (link_pause), so the 480Z sees its answers when it would.
 */
#ifndef RMFE_CORE_IDC_ROUTINE_H
#define RMFE_CORE_IDC_ROUTINE_H

#include <stdbool.h>
#include <stdint.h>

#include "core/idc.h"

typedef enum {
    IDC_ROUTINE_NONE = 0,
    IDC_ROUTINE_PRESTEL,     /* RM's Prestel software: the modem on the aux port, at E200 (core/idc_aux.h) */
    IDC_ROUTINE_MOTOR_SPEED, /* MOTOR 1.0a: times a drive's revolutions, a byte for each one measured, at E200 */
    /* IDC4FT 1.0a, RM's final test of the disc unit; each at E000 */
    IDC_ROUTINE_FT_ACK,         /* test 2: returns 02 */
    IDC_ROUTINE_FT_RAM_SIZE,    /* test 2: 02 for 2 KB of RAM, 08 for 8 KB */
    IDC_ROUTINE_FT_RAM_PATTERN, /* test 2: writes and reads back a pattern */
    IDC_ROUTINE_FT_NOP,         /* test 2: runs through RAM full of NOPs, checking the registers survive */
    IDC_ROUTINE_FT_CTC,         /* test 3: the CTC's channels and clocks */
    IDC_ROUTINE_FT_SIO_DATA,    /* test 4: the aux port at each rate, through the shorting plug */
    IDC_ROUTINE_FT_SIO_LINES,   /* test 4: the aux port's handshake lines, through the shorting plug */
    IDC_ROUTINE_FT_ROM_WAITS,   /* test 5: the ROM's checksum, and its wait states, timed by the CTC */
    IDC_ROUTINE_FT_ROM_ID,      /* test 5: ROM service 0's L: the firmware's version and revision */
    IDC_ROUTINE_FT_MOTOR_MONO,  /* test 6: the motor-on monostable, set, cleared and timed */
    IDC_ROUTINE_FT_LED,         /* test 11: flashes the LED until the 480Z resets the unit */
} idc_routine_t;

/* Which routine the code at address is, by a fingerprint of its bytes in ram. */
idc_routine_t idc_routine_identify(const uint8_t ram[IDC_RAM_BYTES], uint16_t address);

/* A short name for the routine, for the console. */
const char *idc_routine_name(idc_routine_t r);

/*
 * Does what the routine does, as the unit would once 0B has sent its 00 and CALLed it. It ends one of two ways:
 * returning, when *has_result is set and *result is what it left in A, for 0B to send; or not returning, when
 * *has_result is false and nothing more is sent (the Prestel routine's 1B, ROM service 9). Routines that never
 * return end with the 480Z's reset (LINK_RESET).
 */
link_status_t idc_routine_run(idc_t *d, idc_routine_t r, uint8_t *result, bool *has_result);

#endif

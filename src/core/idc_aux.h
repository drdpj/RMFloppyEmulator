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
 * Internal to the command layer: the aux port (core/aux_port.h). The ROM's own aux commands, and the modem routine
 * that the Prestel software uploads (0A) and runs (0B) in the unit, which we recognise and do ourselves instead of
 * running it (docs/protocol.md, "Implementation decision").
 */
#ifndef RMFE_CORE_IDC_AUX_H
#define RMFE_CORE_IDC_AUX_H

#include "core/idc.h"

/* The ROM's aux commands, after the command's accept byte [IDC3 0dcf, 0e06, 0e42, 0e5f, 0e37]. */
link_status_t idc_cmd_aux_set_rate(idc_t *d);  /* 12 */
link_status_t idc_cmd_aux_transmit(idc_t *d);  /* 13 */
link_status_t idc_cmd_aux_rx_status(idc_t *d); /* 14 */
link_status_t idc_cmd_aux_receive(idc_t *d);   /* 15 */
link_status_t idc_cmd_aux_tx_status(idc_t *d); /* 17 */

/* Code in unit RAM that we know and do ourselves. */
typedef enum {
    IDC_ROUTINE_NONE = 0,
    IDC_ROUTINE_PRESTEL, /* the modem routine of RM's Prestel software, at E200 */
} idc_routine_t;

/* Which routine the code at address is, by a fingerprint of its bytes in ram (docs/protocol.md). */
idc_routine_t idc_routine_identify(const uint8_t ram[IDC_RAM_BYTES], uint16_t address);

/*
 * Runs the Prestel modem routine, as the unit would once 0B has sent its 00 and CALLed it. It ends one of two ways:
 * returning, when *has_result is set and *result is what it left in A, for 0B to send; or going back to the idle
 * loop through ROM service 9 [IDC3 0077], when *has_result is false and nothing more is sent.
 */
link_status_t idc_routine_prestel(idc_t *d, uint8_t *result, bool *has_result);

#endif

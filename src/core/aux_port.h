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
 * The disc unit's second serial port: the IDC's SIO channel A (docs/protocol.md, "The aux port"). The 480Z reaches
 * it through the ROM's aux commands (12-15, 17) and through the modem routine the Prestel software runs in the unit
 * (core/idc_aux.h). The platform supplies aux_io_t; the Pico carries the port over USB as a serial device
 * (pico/usb_serial.c), so a program on the PC plays whatever is plugged in: a printer, a modem and Prestel.
 *
 * The rates are the IDC's: its CTC channels 1 and 2 clock channel A's transmitter and receiver, from a table of time
 * constants indexed by a rate code [IDC3 0df6 for 12; the Prestel routine has its own copy, with one more code]. The
 * baud rates below are what those constants give (timer mode, prescale 16, from the 4 MHz clock, or counter mode
 * from 2 MHz, at 16 clocks a bit): 110 is 110.04, 75 is 75.1, and the rest are as named.
 */
#ifndef RMFE_CORE_AUX_PORT_H
#define RMFE_CORE_AUX_PORT_H

#include <stdbool.h>
#include <stdint.h>

#include "core/link.h"

#define AUX_RATE_CODES 9u /* 0-7 for 12; 8 (150) only for the Prestel routine */

typedef enum {
    AUX_PARITY_NONE = 0,
    AUX_PARITY_EVEN,
} aux_parity_t;

typedef struct {
    uint32_t rx_baud, tx_baud;
    uint8_t data_bits; /* 7 or 8 */
    uint8_t stop_bits; /* 1 or 2 */
    aux_parity_t parity;
} aux_format_t;

typedef struct {
    void *ctx;
    /* Sets the port's rates and frame (a platform without real rates may only note them). */
    void (*configure)(void *ctx, const aux_format_t *f);
    /* Whether a received character is waiting. */
    bool (*rx_ready)(void *ctx);
    /* Takes the waiting character: only after rx_ready() said there is one. */
    uint8_t (*rx)(void *ctx);
    /* Waits until a character is waiting: LINK_OK, or LINK_RESET if the 480Z reset the unit meanwhile (the platform
     * leaves the reset for the link to take as well, so the link drops to 9600 as usual). */
    link_status_t (*wait_rx)(void *ctx);
    /* Whether the transmitter can take a character now. */
    bool (*tx_ready)(void *ctx);
    /* Sends a character, waiting for room if it must; LINK_RESET as wait_rx(). A port with nothing listening drops it,
     * as a line with nothing on its other end would. */
    link_status_t (*tx)(void *ctx, uint8_t c);
    /* The 480Z has opened the line (true) or let it go (false): the uploaded routine opens it at its 17 and lets it go
     * when it returns, however it returns; the ROM's 12 opens it for good. A modem's carrier: a platform may tell the
     * other end, which a service uses to send its first page. The routine is left and run again in the middle of a
     * call (to save a page, say), so a platform should wait a while before it takes a closing as the call's end. */
    void (*line)(void *ctx, bool open);
} aux_io_t;

/* The baud rate for a rate code below AUX_RATE_CODES (see above). */
uint32_t aux_rate_baud(uint8_t code);

#endif

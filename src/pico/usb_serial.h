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
 * The unit's aux port (core/aux_port.h) as a USB serial port: the CDC interface beside the card's mass storage
 * (pico/usb_disk.c), so a program on the PC plays the printer or modem on the IDC's channel A. Rates mean nothing
 * on USB: they are shown on the console when they change, and the PC's program paces itself if it wants to.
 * Core 0 only. Each call does TinyUSB's work (usb_disk_poll) first: the Prestel routine runs inside command 0B for
 * as long as the 480Z keeps it, when the firmware's between-commands polling doesn't happen.
 *
 * The line (aux_io_t.line) is the port's DCD, as a modem's carrier: up as soon as the 480Z opens it, down only once
 * it has been closed for CARRIER_HOLD_US, as the Prestel software leaves its routine and runs it again in the middle
 * of a call (to save or print a page). The PC sees it in TIOCMGET's TIOCM_CD (pyserial's port.cd).
 */
#ifndef RMFE_PICO_USB_SERIAL_H
#define RMFE_PICO_USB_SERIAL_H

#include "core/aux_port.h"

/* The aux_io_t for idc_set_aux(). With no PC listening (the port not open), received characters never come and sent
 * ones are dropped. */
const aux_io_t *usb_serial_aux(void);

/* The carrier's timing and its notification to the PC: call often, between the 480Z's commands. */
void usb_serial_poll(void);

#endif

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
#include "pico/usb_serial.h"

#include "pico/link_uart.h"
#include "pico/usb_disk.h"

#include <stdio.h>
#include <string.h>

#include "device/usbd_pvt.h"
#include "pico/time.h"
#include "tusb.h"

#define CARRIER_HOLD_US 10000000u /* closed this long: the call has ended */

/* CDC PSTN 1.2, 6.5.4 SERIAL_STATE: bit 0 bRxCarrier (DCD), bit 1 bTxCarrier (DSR). */
#define SERIAL_STATE_DCD 0x01u
#define SERIAL_STATE_DSR 0x02u

/* Core 0 only. */
static aux_format_t shown; /* the format last printed */
static bool carrier;       /* DCD as the PC should see it */
static bool closing;       /* the line was let go at closed_us; the carrier drops CARRIER_HOLD_US later */
static uint32_t closed_us;
static bool notified;  /* the PC has been told the present carrier */
static bool was_open;  /* the PC had the port open (DTR) at the last look */
static bool was_ready; /* configured, at the last look */

/* ---- the carrier, told to the PC ------------------------------------------------------------------------------- */

/*
 * TinyUSB 0.18's CDC driver never sends SERIAL_STATE, so it is sent here, on the notification endpoint the driver
 * opens and leaves alone. The endpoint's completions would go to the driver, which asserts it doesn't know the
 * endpoint (and stops the CPU at a breakpoint when a debugger is attached): so the interface is served by a copy of the
 * driver, given to TinyUSB as an application driver (tried before its own), whose only difference is that it takes
 * those completions itself.
 */
static bool cdc_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) {
    if (ep_addr == USB_DISK_EP_CDC_NOTIFY) return true; /* a notification has gone */
    return cdcd_xfer_cb(rhport, ep_addr, result, xferred_bytes);
}

static void cdc_init(void) {} /* TinyUSB's own CDC driver, still in its list, inits and resets the shared state */
static bool cdc_deinit(void) {
    return true;
}
static void cdc_reset(uint8_t rhport) {
    (void)rhport;
}

static const usbd_class_driver_t cdc_driver = {
    .name = "CDC+state",
    .init = cdc_init,
    .deinit = cdc_deinit,
    .reset = cdc_reset,
    .open = cdcd_open,
    .control_xfer_cb = cdcd_control_xfer_cb,
    .xfer_cb = cdc_xfer_cb,
    .sof = NULL,
};

usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *driver_count) {
    *driver_count = 1;
    return &cdc_driver;
}

static bool send_state(bool dcd) {
    static CFG_TUSB_MEM_ALIGN uint8_t note[10];
    if (!tud_ready() || usbd_edpt_busy(0, USB_DISK_EP_CDC_NOTIFY)) return false;
    if (!usbd_edpt_claim(0, USB_DISK_EP_CDC_NOTIFY)) return false;
    const uint8_t n[10] = {0xA1u,
                           CDC_NOTIF_SERIAL_STATE,
                           0,
                           0,
                           USB_DISK_ITF_CDC,
                           0,
                           2u,
                           0,
                           (uint8_t)(SERIAL_STATE_DSR | (dcd ? SERIAL_STATE_DCD : 0u)),
                           0};
    memcpy(note, n, sizeof note);
    if (!usbd_edpt_xfer(0, USB_DISK_EP_CDC_NOTIFY, note, sizeof note)) {
        (void)usbd_edpt_release(0, USB_DISK_EP_CDC_NOTIFY);
        return false;
    }
    return true;
}

void usb_serial_poll(void) {
    if (closing && time_us_32() - closed_us >= CARRIER_HOLD_US) {
        closing = false;
        carrier = false;
        notified = false;
        printf("aux port: line closed\n");
    }
    /* The PC hears a notification only while it has the port open: tell it again when it opens it or finds the
     * device afresh. */
    bool ready = tud_ready();
    bool open = ready && tud_cdc_connected();
    if ((open && !was_open) || (ready && !was_ready)) notified = false;
    was_open = open;
    was_ready = ready;
    if (!notified && open && send_state(carrier)) notified = true;
    /* With the line down nothing reads what the PC sends, and the PC would stop when its buffers filled: it is lost,
     * as on a line nobody is listening to. (While it is up, even between the routine's calls, it waits.) */
    if (!carrier && ready && tud_cdc_available() > 0) tud_cdc_read_flush();
}

/* TinyUSB's work, then whether a PC has the port open (CDC's DTR, which pyserial and terminals raise). */
static bool listening(void) {
    usb_disk_poll();
    usb_serial_poll();
    return usb_disk_host() && tud_cdc_connected();
}

static void us_configure(void *ctx, const aux_format_t *f) {
    (void)ctx;
    if (f->rx_baud == shown.rx_baud && f->tx_baud == shown.tx_baud && f->data_bits == shown.data_bits &&
        f->stop_bits == shown.stop_bits && f->parity == shown.parity) {
        return; /* the Prestel software opens the port at every call from BASIC */
    }
    shown = *f;
    printf("aux port: receive %lu baud, send %lu baud, %u%c%u\n", (unsigned long)f->rx_baud, (unsigned long)f->tx_baud,
           f->data_bits, f->parity == AUX_PARITY_EVEN ? 'E' : 'N', f->stop_bits);
}

static bool us_rx_ready(void *ctx) {
    (void)ctx;
    return listening() && tud_cdc_available() > 0;
}

static uint8_t us_rx(void *ctx) {
    (void)ctx;
    uint8_t c = 0;
    if (usb_disk_host()) (void)tud_cdc_read(&c, 1); /* rx_ready() said one is there */
    return c;
}

static link_status_t us_wait_rx(void *ctx) {
    for (;;) {
        if (us_rx_ready(ctx)) return LINK_OK;
        if (link_uart_reset_pending()) return LINK_RESET;
    }
}

static bool us_tx_ready(void *ctx) {
    (void)ctx;
    return !listening() || tud_cdc_write_available() > 0;
}

static link_status_t us_tx(void *ctx, uint8_t c) {
    (void)ctx;
    for (;;) {
        if (!listening()) return LINK_OK; /* nothing on the line */
        if (tud_cdc_write_available() > 0) break;
        if (link_uart_reset_pending()) return LINK_RESET;
    }
    (void)tud_cdc_write(&c, 1);
    (void)tud_cdc_write_flush(); /* a character at a time: these are slow devices, and the PC sees it at once */
    return LINK_OK;
}

static void us_line(void *ctx, bool open) {
    (void)ctx;
    if (!open) {
        if (carrier && !closing) {
            closing = true;
            closed_us = time_us_32();
        }
        return;
    }
    closing = false;
    if (carrier) return;
    carrier = true;
    notified = false;
    if (usb_disk_host()) tud_cdc_read_flush(); /* what the PC sent before the call isn't the call's */
    printf("aux port: line open\n");
    usb_serial_poll();
}

static const aux_io_t io = {NULL, us_configure, us_rx_ready, us_rx, us_wait_rx, us_tx_ready, us_tx, us_line};

const aux_io_t *usb_serial_aux(void) {
    return &io;
}

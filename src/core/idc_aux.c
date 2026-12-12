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
#include "core/idc_aux.h"

#include "core/aux_port.h"

/* The ROM's aux commands [IDC3 0dcf-0e6f] */
#define AUX_ROM_RATE_CODES 8u    /* 12 takes 0-7, else 20 [IDC3 0dd2] */
#define AUX_ESCAPE         0x10u /* 13: the next byte is sent as it is [IDC3 0e1c] */
#define AUX_END            0x16u /* 13: the end of the stream, answered 00 [IDC3 0e2f] */
#define AUX_NO             0x00u /* 14 and 17 [IDC3 0e3d, 0e4b] */
#define AUX_YES            0xFFu

/* The Prestel routine (docs/protocol.md, "Something does use them"): uploaded to E200, 01FE bytes. */
#define PRESTEL_ADDRESS     0xE200u
#define PRESTEL_BYTES       0x01FEu
#define PRESTEL_FINGERPRINT 0xA3B2DAD7u /* FNV-1a (32-bit) of its 01FE bytes; the same in both packages */
#define PRESTEL_OPEN        0x17u       /* must come first: type, receive rate, transmit rate */
#define PRESTEL_STATUS      0x18u
#define PRESTEL_RECEIVE     0x19u
#define PRESTEL_TRANSMIT    0x1Au
#define PRESTEL_CLOSE       0x1Bu /* ROM service 9: back to the idle loop, nothing more sent */
#define PRESTEL_RETURN      0x1Cu /* returns 00, which 0B sends */
#define PRESTEL_ACK         0x00u
/* Its status byte: the SIO's RR0 and RR1 rearranged into an 8251's order */
#define PRESTEL_ST_TX_READY  0x01u /* RR0 bit 2, transmit buffer empty */
#define PRESTEL_ST_RX_READY  0x02u /* RR0 bit 0, character available */
#define PRESTEL_ST_ALL_SENT  0x04u /* RR1 bit 0 */
#define PRESTEL_ST_RX_READY2 0x40u /* RR0 bit 0 again, shifted up */

/* Codes 0-8: see core/aux_port.h. */
uint32_t aux_rate_baud(uint8_t code) {
    static const uint32_t baud[AUX_RATE_CODES] = {110u, 300u, 600u, 1200u, 2400u, 4800u, 9600u, 75u, 150u};
    return code < AUX_RATE_CODES ? baud[code] : 0u;
}

/* ---- the port, or nothing plugged in when the platform gives none ------------------------------------------------ */

static void configure(idc_t *d, const aux_format_t *f) {
    d->aux_format = *f;
    if (d->aux) d->aux->configure(d->aux->ctx, f);
}

static void line(idc_t *d, bool open) {
    if (d->aux) d->aux->line(d->aux->ctx, open);
}

static bool rx_ready(const idc_t *d) {
    return d->aux && d->aux->rx_ready(d->aux->ctx);
}

static bool tx_ready(const idc_t *d) {
    return !d->aux || d->aux->tx_ready(d->aux->ctx);
}

/* Bits beyond the character's size aren't sent; and a 7-bit character is read without its eighth bit (what the real
 * SIO puts there is not known: docs/protocol.md, open questions). */
static uint8_t char_mask(const idc_t *d) {
    return d->aux_format.data_bits == 7u ? 0x7Fu : 0xFFu;
}

static uint8_t rx(idc_t *d) {
    if (rx_ready(d)) d->aux_last = (uint8_t)(d->aux->rx(d->aux->ctx) & char_mask(d));
    return d->aux_last; /* the SIO's data register keeps the last character */
}

static link_status_t tx(idc_t *d, uint8_t c) {
    return d->aux ? d->aux->tx(d->aux->ctx, (uint8_t)(c & char_mask(d))) : LINK_OK;
}

/* With no port the wait never ends; in the host builds that is the end of serving. */
static link_status_t wait_rx(idc_t *d) {
    return d->aux ? d->aux->wait_rx(d->aux->ctx) : LINK_CLOSED;
}

/* ---- the ROM's commands --------------------------------------------------------------------------------------------
 */

/* 12: rate code 0-7, both directions, and channel A at 8N2 (WR4 4C, WR3 E1, WR5 EA) [IDC3 0dcf-0df5, 012d]. */
link_status_t idc_cmd_aux_set_rate(idc_t *d) {
    uint8_t code;
    link_status_t st = link_get(&d->link, &code);
    if (st != LINK_OK) return st;
    if (code >= AUX_ROM_RATE_CODES) return link_put(&d->link, IDC_STATUS_BAD_PARAM); /* [IDC3 0edd] */
    st = link_put(&d->link, d->sticky);                                              /* [IDC3 0ea4] */
    if (st != LINK_OK) return st;
    uint32_t baud = aux_rate_baud(code);
    aux_format_t f = {baud, baud, 8u, 2u, AUX_PARITY_NONE};
    configure(d, &f);
    line(d, true);
    return LINK_OK;
}

/*
 * 13: every byte that follows is sent, except that 10 sends the next byte as it is, and 16 ends the stream and is
 * answered 00 [IDC3 0e06-0e34]. (The ROM also drops channel A's DTR while a received character waits, to hold the
 * sender off; a port that buffers, as ours does, doesn't need it.)
 */
link_status_t idc_cmd_aux_transmit(idc_t *d) {
    for (;;) {
        uint8_t b;
        link_status_t st = link_get(&d->link, &b);
        if (st != LINK_OK) return st;
        if (b == AUX_END) return link_put(&d->link, IDC_STATUS_OK);
        if (b == AUX_ESCAPE) {
            st = link_get(&d->link, &b);
            if (st != LINK_OK) return st;
        }
        st = tx(d, b);
        if (st != LINK_OK) return st;
    }
}

/* 14: FF if a character is waiting, else 00 [IDC3 0e42]. */
link_status_t idc_cmd_aux_rx_status(idc_t *d) {
    return link_put(&d->link, rx_ready(d) ? AUX_YES : AUX_NO);
}

/* 15: waits for a character and sends it [IDC3 0e5f]. Only a reset ends the wait, as on the IDC. */
link_status_t idc_cmd_aux_receive(idc_t *d) {
    link_status_t st = wait_rx(d);
    if (st != LINK_OK) return st;
    return link_put(&d->link, rx(d));
}

/* 17: FF if the transmitter can take a character, else 00 [IDC3 0e37]. */
link_status_t idc_cmd_aux_tx_status(idc_t *d) {
    return link_put(&d->link, tx_ready(d) ? AUX_YES : AUX_NO);
}

/* ---- the Prestel routine ------------------------------------------------------------------------------------------
 */

idc_routine_t idc_routine_identify(const uint8_t ram[IDC_RAM_BYTES], uint16_t address) {
    if (address != PRESTEL_ADDRESS) return IDC_ROUTINE_NONE;
    uint32_t h = 0x811C9DC5u; /* FNV-1a's offset basis and prime */
    for (uint32_t i = 0; i < PRESTEL_BYTES; i++) {
        h ^= ram[(address + i) % IDC_RAM_BYTES];
        h *= 0x01000193u;
    }
    return h == PRESTEL_FINGERPRINT ? IDC_ROUTINE_PRESTEL : IDC_ROUTINE_NONE;
}

static uint8_t prestel_status(const idc_t *d) {
    uint8_t s = 0;
    if (tx_ready(d)) s |= PRESTEL_ST_TX_READY | PRESTEL_ST_ALL_SENT;
    if (rx_ready(d)) s |= PRESTEL_ST_RX_READY | PRESTEL_ST_RX_READY2;
    return s;
}

/* 17 t r x: the interface type (ignored: 8 for the IDC), the receive and transmit rate codes. Channel A at 7E1
 * (WR4 47, WR3 41, WR5 AA); a code of 9 or more leaves that direction's rate as it was [routine E209-E2DE]. */
static link_status_t prestel_open(idc_t *d) {
    uint8_t p[3];
    link_status_t st = link_put(&d->link, PRESTEL_ACK);
    for (unsigned i = 0; i < 3u && st == LINK_OK; i++)
        st = link_get(&d->link, &p[i]);
    if (st == LINK_OK) st = link_put(&d->link, PRESTEL_ACK);
    if (st != LINK_OK) return st;
    aux_format_t f = d->aux_format;
    if (p[1] < AUX_RATE_CODES) f.rx_baud = aux_rate_baud(p[1]);
    if (p[2] < AUX_RATE_CODES) f.tx_baud = aux_rate_baud(p[2]);
    f.data_bits = 7u;
    f.stop_bits = 1u;
    f.parity = AUX_PARITY_EVEN;
    configure(d, &f);
    return LINK_OK;
}

/* Waits for the routine's next call. The unit is idle then, as between commands (idc_t.idle_hook): the 480Z runs
 * the Prestel software, which leaves the routine before it touches a disc, so the platform may change a disc or
 * lend the card meanwhile. Otherwise the menu would wait for the whole call, minutes or hours. */
static link_status_t prestel_next_call(idc_t *d, uint8_t *c) {
    if (d->idle_hook) d->idle_hook(d->idle_ctx, true);
    link_status_t st = link_get(&d->link, c);
    if (d->idle_hook) d->idle_hook(d->idle_ctx, false);
    return st;
}

/* The routine after its 17, until it is left. */
static link_status_t prestel_serve(idc_t *d, uint8_t *result, bool *has_result) {
    uint8_t c;
    link_status_t st = LINK_OK;
    while (st == LINK_OK) {
        st = prestel_next_call(d, &c);
        if (st != LINK_OK) break;
        switch (c) {
            case PRESTEL_STATUS:
                st = link_put(&d->link, PRESTEL_ACK);
                if (st == LINK_OK) st = link_put(&d->link, prestel_status(d));
                break;
            case PRESTEL_RECEIVE:
                st = link_put(&d->link, PRESTEL_ACK);
                if (st == LINK_OK) st = link_put(&d->link, rx(d)); /* it doesn't wait: the 480Z asks 18 first */
                break;
            case PRESTEL_TRANSMIT:
                st = link_put(&d->link, PRESTEL_ACK);
                if (st == LINK_OK) st = link_get(&d->link, &c);
                if (st == LINK_OK) st = tx(d, c);
                break;
            case PRESTEL_CLOSE:
                *has_result = false;
                return link_put(&d->link, PRESTEL_ACK);
            case PRESTEL_RETURN:
                *result = IDC_STATUS_OK;
                return LINK_OK;
            default:
                return LINK_OK;
        }
    }
    return st;
}

link_status_t idc_routine_prestel(idc_t *d, uint8_t *result, bool *has_result) {
    *has_result = true;
    *result = IDC_STATUS_UNKNOWN_CMD; /* anything unexpected: the routine returns with 40 in A */
    uint8_t c;
    link_status_t st = link_get(&d->link, &c);
    if (st != LINK_OK || c != PRESTEL_OPEN) return st;
    st = prestel_open(d);
    if (st != LINK_OK) return st;
    line(d, true);
    st = prestel_serve(d, result, has_result);
    line(d, false);
    return st;
}

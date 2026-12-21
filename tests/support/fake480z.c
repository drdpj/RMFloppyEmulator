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
#include "fake480z.h"

#include <string.h>

static link_status_t f_recv(void *ctx, uint8_t *byte, bool *parity_error) {
    fake480z_t *f = ctx;
    if (f->pos >= f->nin) return LINK_CLOSED;
    const fake_in_t *x = &f->in[f->pos++];
    if (x->kind == FAKE_RESET) return LINK_RESET;
    *byte = x->byte;
    *parity_error = x->kind == FAKE_PARITY_BYTE;
    return LINK_OK;
}

static link_status_t f_send(void *ctx, uint8_t byte) {
    fake480z_t *f = ctx;
    if (f->nout >= FAKE_MAX_OUT) return LINK_CLOSED;
    f->out[f->nout++] = byte;
    if (f->paced) f->paced_out++;
    return LINK_OK;
}

static link_status_t f_drain(void *ctx) {
    fake480z_t *f = ctx;
    f->drains++;
    return LINK_OK;
}

static void f_set_baud(void *ctx, uint32_t baud) {
    fake480z_t *f = ctx;
    f->baud = baud;
    if (f->nbauds < FAKE_MAX_EVENTS) {
        f->bauds[f->nbauds].out_at = f->nout;
        f->bauds[f->nbauds].in_at = f->pos;
        f->bauds[f->nbauds].baud = baud;
        f->nbauds++;
    }
}

static void f_set_paced(void *ctx, bool paced) {
    fake480z_t *f = ctx;
    f->paced = paced;
    f->paced_since = f->nout;
}

/* A unit that waits for ever (code that never returns, with no reset in the script) is a failing test, not a hang. */
#define FAKE_MAX_PAUSES 100000u

static link_status_t f_pause(void *ctx, uint32_t us) {
    fake480z_t *f = ctx;
    if (f->pauses < FAKE_MAX_EVENTS) {
        f->pause_at[f->pauses] = f->nout;
        f->pause_us[f->pauses] = us;
    }
    f->pauses++;
    if (f->pos >= f->nin || f->pauses > FAKE_MAX_PAUSES) return LINK_CLOSED;
    if (f->in[f->pos].kind == FAKE_RESET && f->nout >= f->reset_after_out) {
        f->pos++;
        return LINK_RESET;
    }
    f->paused_us += us;
    return LINK_OK;
}

static link_status_t f_poll(void *ctx, bool *waiting) {
    fake480z_t *f = ctx;
    f->polls++;
    if (f->pos >= f->nin) return LINK_CLOSED;
    if (f->in[f->pos].kind == FAKE_RESET) {
        if (f->nout < f->reset_after_out) return LINK_OK;
        f->pos++;
        return LINK_RESET;
    }
    *waiting = true;
    return LINK_OK;
}

void fake480z_init(fake480z_t *f, const fake_in_t *script, size_t n) {
    memset(f, 0, sizeof *f);
    f->in = script;
    f->nin = n;
    f->io = (link_io_t){f, f_recv, f_send, f_drain, f_set_baud, f_set_paced, f_pause, f_poll};
}

size_t fake_bytes(fake_in_t *buf, size_t at, const uint8_t *bytes, size_t n) {
    for (size_t i = 0; i < n; i++)
        buf[at + i] = (fake_in_t){FAKE_BYTE, bytes[i]};
    return at + n;
}

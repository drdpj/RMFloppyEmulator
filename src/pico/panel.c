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
 * Core 1: see panel.h. The knob's pins interrupt core 1 on every edge, and the handler only notes the pins' levels
 * and the time, so no quadrature state is missed while a row is being drawn (a full screen takes about 40 ms);
 * the loop also samples them every pass, which times the switch's debounce and long press (core/rotary.h).
 * GPIO interrupts rather than PIO: the knob changes a few hundred times a second at most, and core 1 has nothing
 * more urgent to do; core 0's GPIO interrupt (the 480Z's RTS) is its own.
 *
 * The display is the OLED if RMFE.CFG's display-type asks for one (or is auto) and one answers on I2C, otherwise
 * the TFT. On the OLED the menu's rows (core/ui.h, its OLED layouts) are 7 x 13 rows from the top, then the status
 * line at the bottom: under a rule in 5 x 8 on a 128 x 64 panel, in the last 6 rows in 4 x 6 on a 128 x 32.
 *
 * After display-off-secs with nothing happening, the menu says the display should go dark (core/ui.h,
 * ui_display_on): the TFT's backlight goes off, or the OLED's panel (which would otherwise wear, its pixels burning
 * in). Drawing goes on meanwhile, so it lights with the screen up to date.
 */
#include "pico/panel.h"

#include "core/disk_blank.h"
#include "core/rotary.h"
#include "core/ui.h"
#include "pico/link_uart.h"
#include "pico/mailbox.h"
#include "pico/menu_host.h"
#include "pico/oled.h"
#include "pico/sd_store.h"
#include "pico/stack_meter.h"
#include "pico/tft.h"

#include <stdio.h>

#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

/* docs/hardware.md, "Pin plan" */
#define PIN_ENC_A  2u
#define PIN_ENC_B  3u
#define PIN_ENC_SW 26u
#define ENC_MASK   ((1u << PIN_ENC_A) | (1u << PIN_ENC_B) | (1u << PIN_ENC_SW))

#define TICK_MS 20u

/* Everything here is core 1's alone, except the ring: written by enc_irq(), read by the loop, both core 1. */
typedef struct {
    uint32_t pins;
    uint32_t ms;
} sample_t;
static volatile sample_t ring[64];
static volatile uint32_t ring_head, ring_tail, ring_dropped;
static volatile uint32_t ring_peak; /* the most samples ever waiting: written by enc_irq(), read by report() */
static uint32_t pass_max_us;        /* the loop's longest pass, which the ring must outlast: core 1's alone */
static uint32_t knob_moves, knob_cw, knob_ccw, knob_rests_without_step; /* what the knob did: core 1's alone */
/* The knob's last contact changes, to see what it really does (G on the console): core 1's alone. */
#define KNOB_TRACE 128u
static struct {
    uint32_t us;
    uint8_t ab;    /* the contacts after the change: bit 1 A, bit 0 B, 1 = open */
    uint8_t steps; /* what the change gave: 0 none, 1 clockwise, 2 counter-clockwise */
} knob_trace[KNOB_TRACE];
static uint32_t knob_trace_n;

static const config_t *settings;
static ui_t ui;
static rotary_t knob;
static tft_controller_t controller;
static uint32_t tft_hz;
static bool on_oled;
static bool rotated;         /* the picture, the OLED's or the TFT's, is turned 180 degrees (display-type's -rotate) */
static unsigned oled_height; /* 64 or 32 */
static uint32_t oled_hz;
static bool lit; /* the display is lit, as last set */

_Static_assert(UI_DOT_LIT == OLED_DOT_FILLED && UI_DOT_OUT == OLED_DOT_HOLLOW && UI_ELLIPSIS == OLED_ELLIPSIS,
               "the menu's own characters are the OLED's");
_Static_assert(UI_MORE_UP == OLED_MORE_UP && UI_MORE_DOWN == OLED_MORE_DOWN && UI_PADLOCK == OLED_PADLOCK,
               "the scroll markers and the padlock too");
_Static_assert(UI_ELLIPSIS == TFT_ELLIPSIS && UI_MORE_UP == TFT_MORE_UP && UI_MORE_DOWN == TFT_MORE_DOWN &&
                   UI_PADLOCK == TFT_PADLOCK,
               "and the TFT's");

static void oled_layout(void);

static const uint16_t fg[] = {
    [UI_ATTR_NORMAL] = TFT_RGB565(230, 230, 230), [UI_ATTR_TITLE] = TFT_RGB565(0, 0, 0),
    [UI_ATTR_CURSOR] = TFT_RGB565(0, 0, 0),       [UI_ATTR_FAINT] = TFT_RGB565(140, 140, 140),
    [UI_ATTR_WARN] = TFT_RGB565(255, 100, 60),    [UI_ATTR_READ] = TFT_RGB565(60, 230, 60),
    [UI_ATTR_WRITE] = TFT_RGB565(255, 150, 0),
};
static const uint16_t bg[] = {
    [UI_ATTR_NORMAL] = 0,
    [UI_ATTR_TITLE] = TFT_RGB565(255, 176, 0),
    [UI_ATTR_CURSOR] = TFT_RGB565(0, 190, 255),
    [UI_ATTR_FAINT] = 0,
    [UI_ATTR_WARN] = 0,
    [UI_ATTR_READ] = 0,
    [UI_ATTR_WRITE] = 0,
};

static uint32_t now_ms(void) {
    return to_ms_since_boot(get_absolute_time());
}

static void enc_irq(void) {
    for (unsigned pin = 0; pin < 32; pin++) {
        if (!(ENC_MASK & (1u << pin))) continue;
        uint32_t ev = gpio_get_irq_event_mask(pin);
        if (ev) gpio_acknowledge_irq(pin, ev);
    }
    uint32_t h = ring_head;
    if (h - ring_tail >= sizeof ring / sizeof ring[0]) {
        ring_dropped++;
        return;
    }
    if (h - ring_tail + 1u > ring_peak) ring_peak = h - ring_tail + 1u;
    ring[h % (sizeof ring / sizeof ring[0])].pins = gpio_get_all();
    ring[h % (sizeof ring / sizeof ring[0])].ms = now_ms();
    __compiler_memory_barrier();
    ring_head = h + 1;
}

static void knob_init(void) {
    for (unsigned pin = 0; pin < 32; pin++) {
        if (!(ENC_MASK & (1u << pin))) continue;
        gpio_init(pin);
        gpio_pull_up(pin);
    }
    rotary_init(&knob, settings->rotary, settings->rotary_reverse, now_ms());
    gpio_add_raw_irq_handler_masked(ENC_MASK, enc_irq);
    for (unsigned pin = 0; pin < 32; pin++) {
        if (ENC_MASK & (1u << pin)) gpio_set_irq_enabled(pin, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true);
    }
    irq_set_enabled(IO_IRQ_BANK0, true);
}

static void feed(uint32_t pins, uint32_t ms) {
    unsigned ab = ((pins >> PIN_ENC_A) & 1u) << 1 | ((pins >> PIN_ENC_B) & 1u);
    bool pressed = !((pins >> PIN_ENC_SW) & 1u);
    rotary_event_t ev[ROTARY_MAX_EVENTS];
    unsigned was = knob.ab;
    unsigned n = rotary_update(&knob, ab, pressed, ms, ev);
    uint8_t stepped = 0; /* as knob_trace's steps */
    for (unsigned i = 0; i < n; i++) {
        if (ev[i] == ROTARY_CW) {
            knob_cw++;
            stepped = 1u;
        }
        if (ev[i] == ROTARY_CCW) {
            knob_ccw++;
            stepped = 2u;
        }
        ui_event(&ui, ev[i], ms);
    }
    if (ab != was) {
        knob_trace[knob_trace_n % KNOB_TRACE].us = time_us_32();
        knob_trace[knob_trace_n % KNOB_TRACE].ab = (uint8_t)ab;
        knob_trace[knob_trace_n % KNOB_TRACE].steps = stepped;
        knob_trace_n++;
        knob_moves++;
        if (ab == ROTARY_AB_REST && stepped == 0u) knob_rests_without_step++;
    }
}

static void report(void) {
    uint32_t size0, size1;
    uint32_t peak0 = stack_meter_peak(0, &size0), peak1 = stack_meter_peak(1, &size1);
    printf("STATS: core0_stack=%lu/%lu core1_stack=%lu/%lu menu_step_max_us=%lu ", (unsigned long)peak0,
           (unsigned long)size0, (unsigned long)peak1, (unsigned long)size1,
           (unsigned long)menu_host_longest_step_us());
    if (on_oled) {
        printf("oled_khz=%lu oled_errors=%lu ", (unsigned long)(oled_hz / 1000u), (unsigned long)oled_errors());
    } else {
        printf("tft_khz=%lu ", (unsigned long)(tft_hz / 1000u));
    }
    printf("knob_missed=%lu knob_dropped=%lu knob_peak=%lu/%u core1_pass_max_us=%lu\n", (unsigned long)knob.missed,
           (unsigned long)ring_dropped, (unsigned long)ring_peak, (unsigned)(sizeof ring / sizeof ring[0]),
           (unsigned long)pass_max_us);
    printf("KNOB: moves=%lu cw=%lu ccw=%lu rests_without_step=%lu\n", (unsigned long)knob_moves, (unsigned long)knob_cw,
           (unsigned long)knob_ccw, (unsigned long)knob_rests_without_step);
}

/* The knob's pins as the chip has them: level, function, pad (input enable, pull-up, pull-down, output disable)
 * and core 1's interrupt enables, to see whether a contact really changes (g on the console). */
static void report_knob_pins(void) {
    static const unsigned pins[] = {PIN_ENC_A, PIN_ENC_B, PIN_ENC_SW};
    uint32_t all = gpio_get_all();
    printf("PINS:");
    for (unsigned i = 0; i < sizeof pins / sizeof pins[0]; i++) {
        unsigned p = pins[i];
        uint32_t pad = pads_bank0_hw->io[p];
        uint32_t inte = io_bank0_hw->proc1_irq_ctrl.inte[p / 8u] >> (4u * (p % 8u)) & 0xFu;
        printf(" GP%u=%lu fn=%u ie=%u pu=%u pd=%u od=%u inte=%lx", p, (unsigned long)(all >> p & 1u),
               (unsigned)gpio_get_function(p), (unsigned)!!(pad & PADS_BANK0_GPIO0_IE_BITS),
               (unsigned)!!(pad & PADS_BANK0_GPIO0_PUE_BITS), (unsigned)!!(pad & PADS_BANK0_GPIO0_PDE_BITS),
               (unsigned)!!(pad & PADS_BANK0_GPIO0_OD_BITS), (unsigned long)inte);
    }
    printf(" ab=%u\n", knob.ab);
}

static void report_knob_trace(void) {
    static const char *const ab_names[] = {"00", "01", "10", "11"};
    static const char *const step_names[] = {"", " CW", " CCW"};
    uint32_t first = knob_trace_n > KNOB_TRACE ? knob_trace_n - KNOB_TRACE : 0u;
    uint32_t prev = 0;
    for (uint32_t i = first; i < knob_trace_n; i++) {
        unsigned k = i % KNOB_TRACE;
        printf("KT %lu %s +%lu us%s\n", (unsigned long)i, ab_names[knob_trace[k].ab & 3u],
               (unsigned long)(i == first ? 0u : knob_trace[k].us - prev), step_names[knob_trace[k].steps % 3u]);
        prev = knob_trace[k].us;
    }
    report_knob_pins();
}

static void console_key(uint32_t ms) {
    int c = getchar_timeout_us(0);
    switch (c) {
        case '+':
            ui_event(&ui, ROTARY_CW, ms);
            break;
        case '-':
            ui_event(&ui, ROTARY_CCW, ms);
            break;
        case 'p':
            ui_event(&ui, ROTARY_PRESS, ms);
            break;
        case 'l':
            ui_event(&ui, ROTARY_LONG_PRESS, ms);
            break;
        case 'r':
            ui.screen.dirty = (1u << UI_ROWS) - 1u;
            break;
        case 's':
            report();
            break;
        case 'g':
            report_knob_pins();
            break;
        case 'G':
            report_knob_trace();
            break;
        case 'k': /* the link's last exchanges */
            link_uart_print_log();
            break;
        case 't': /* the link's last bytes */
            link_uart_print_trace();
            break;
        case 'c': /* show-commands, until the next start */
            ui_set_options(&ui, !ui.show_commands);
            break;
        case 'h': /* the OLED's height, until the next start */
            if (on_oled) {
                uint8_t addr;
                oled_height = oled_height == 64u ? 32u : 64u;
                (void)oled_init(oled_height, rotated, &addr, &oled_hz);
                lit = true; /* oled_init lights it */
                oled_layout();
                printf("UI: OLED 128x%u until the next start\n", oled_height);
            }
            break;
        case 'w': { /* test hook: slow saves (sd_store_set_save_delay) */
            static const uint32_t delays[] = {0, 250, 500, 1000, 2000, 4000};
            static unsigned k;
            k = (k + 1u) % (sizeof delays / sizeof delays[0]);
            sd_store_set_save_delay(delays[k]);
            printf("TEST: each save now takes %lu ms longer\n", (unsigned long)delays[k]);
            break;
        }
        case 'd':
            for (unsigned row = 0; row < UI_ROWS; row++)
                printf("SCREEN %2u %u|%s|\n", row, ui.screen.attr[row], ui.screen.text[row]);
            for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) /* last: the end of the dump, for the test scripts */
                printf("DRIVE %c|%s|\n", 'A' + (int)d, ui.unit.drive[d].present ? ui.unit.drive[d].path : "");
            break;
        default:
            break;
    }
}

static const char *const request_names[] = {
    [UI_REQ_LIST] = "list", [UI_REQ_INSERT] = "insert", [UI_REQ_EJECT] = "eject",
    [UI_REQ_SET] = "set",   [UI_REQ_FLASH] = "flash",   [UI_REQ_NEW] = "new"};

/* A request's name for the console: "?" for one the table doesn't name. */
static const char *request_name(ui_request_kind_t k) {
    const char *n = (unsigned)k < sizeof request_names / sizeof request_names[0] ? request_names[k] : NULL;
    return n ? n : "?";
}

/* The settings core 1 uses, as core 0 posts them: the knob, show-commands, and the display turned round. Each is
 * taken only when it changes, so the console's c (show-commands until the next start) holds until then. */
static void follow_settings(const config_t *c) {
    static bool seen;
    static config_t last;
    if (seen && (c->rotary != last.rotary || c->rotary_reverse != last.rotary_reverse)) {
        rotary_init(&knob, c->rotary, c->rotary_reverse, now_ms());
    }
    if (seen && c->show_commands != last.show_commands) ui_set_options(&ui, c->show_commands);
    if (c->display_rotate != rotated) {
        rotated = c->display_rotate;
        if (on_oled) {
            oled_set_rotate(rotated); /* the OLED turns what it shows */
        } else {
            tft_set_rotate(rotated);
            ui.screen.dirty = (1u << UI_ROWS) - 1u; /* the TFT doesn't: drawn again, the new way up */
        }
        printf("UI: display %s\n", rotated ? "turned round" : "upright");
    }
    last = *c;
    seen = true;
}

static void talk_to_core0(uint32_t ms) {
    static uint32_t unit_seen;
    static ui_unit_t u;                         /* 900 bytes: not on the 4 KB stack */
    if (mailbox_unit_changed(&unit_seen, &u)) { /* before the answer: the menu then shows it */
        ui_set_unit(&ui, &u);
        follow_settings(&u.config);
    }
    bool ok;
    char message[MAILBOX_MESSAGE_MAX];
    if (mailbox_take_done(&ok, message)) {
        printf("UI: done %s%s%s\n", ok ? "ok" : "failed", message[0] ? ": " : "", message);
        ui_request_done(&ui, ok, message[0] ? message : NULL, ms);
    }
    ui_request_t r;
    if (ui_take_request(&ui, &r)) {
        if (r.kind == UI_REQ_SET) {
            printf("UI: set %s = %s\n", config_item_key(r.item), config_item_value(&ui.unit.config, r.item, r.choice));
        } else if (r.kind == UI_REQ_FLASH) {
            static const char *const ops[] = {[UI_FLASH_USE_CARD] = "use card",
                                              [UI_FLASH_USE_FLASH] = "use flash",
                                              [UI_FLASH_SAVE] = "save",
                                              [UI_FLASH_CLEAR] = "clear"};
            printf("UI: flash %s\n", ops[r.flash_op]);
        } else if (r.kind == UI_REQ_NEW) {
            printf("UI: new %s disc for %c in \"/%s\"\n", disk_blank_label((disk_blank_format_t)r.choice),
                   'A' + (int)r.drive, r.path);
        } else if (r.kind == UI_REQ_PROTECT) {
            printf("UI: %s \"%s\"\n", r.choice ? "protect" : "unprotect", r.path);
        } else if (r.kind == UI_REQ_FIRMWARE) {
            printf("UI: install firmware v%s\n", r.path);
        } else {
            printf("UI: %s %c \"%s\"\n", request_name(r.kind), 'A' + (int)r.drive, r.path);
        }
        (void)mailbox_post_request(&r); /* the slot is free: one request at a time, and core 0 took the last */
    }
}

/* The OLED: the menu's rows in 7 x 13 from the top, then its status line at the bottom (core/ui.h). */
static void draw_oled(uint32_t dirty) {
    unsigned main_rows = oled_height == 32u ? 2u : 4u;
    oled_font_t status_font = oled_height == 32u ? OLED_FONT_4X6 : OLED_FONT_5X8;
    for (unsigned row = 0; row <= main_rows; row++) {
        if (!(dirty & (1u << row))) continue;
        bool inverse = ui.screen.attr[row] == UI_ATTR_CURSOR;
        if (row < main_rows) {
            oled_text(row * oled_font_height(OLED_FONT_7X13B), OLED_FONT_7X13B, ui.screen.text[row], inverse);
        } else {
            oled_text(oled_height - oled_font_height(status_font), status_font, ui.screen.text[row], inverse);
        }
    }
    (void)oled_flush(); /* a write not acknowledged is counted (oled_errors, on the s key) */
}

/* The discs' pictures' colours (core/disc_pic.h), by the light: green reading, orange writing, as the rows'. */
static const uint16_t disc_colours[DISC_PIC_LIGHTS][DISC_PIC_COLOURS] = {
    [DISC_PIC_IDLE] = {[DISC_PIC_BACK] = 0,
                       [DISC_PIC_EDGE] = TFT_RGB565(95, 95, 105),
                       [DISC_PIC_SLEEVE] = TFT_RGB565(45, 45, 52),
                       [DISC_PIC_DISC] = TFT_RGB565(92, 62, 44),
                       [DISC_PIC_SHEEN] = TFT_RGB565(128, 92, 68),
                       [DISC_PIC_HUB] = TFT_RGB565(175, 175, 180),
                       [DISC_PIC_HOLE] = 0,
                       [DISC_PIC_SLOT] = TFT_RGB565(20, 20, 24),
                       [DISC_PIC_HEAD] = TFT_RGB565(200, 200, 200),
                       [DISC_PIC_TAB] = TFT_RGB565(205, 205, 212),
                       [DISC_PIC_SCREEN] = TFT_RGB565(20, 50, 90)},
    [DISC_PIC_READING] = {[DISC_PIC_BACK] = 0,
                          [DISC_PIC_EDGE] = TFT_RGB565(60, 170, 60),
                          [DISC_PIC_SLEEVE] = TFT_RGB565(45, 45, 52),
                          [DISC_PIC_DISC] = TFT_RGB565(58, 92, 50),
                          [DISC_PIC_SHEEN] = TFT_RGB565(86, 140, 74),
                          [DISC_PIC_HUB] = TFT_RGB565(175, 175, 180),
                          [DISC_PIC_HOLE] = 0,
                          [DISC_PIC_SLOT] = TFT_RGB565(20, 20, 24),
                          [DISC_PIC_HEAD] = TFT_RGB565(60, 230, 60),
                          [DISC_PIC_TAB] = TFT_RGB565(205, 205, 212),
                          [DISC_PIC_SCREEN] = TFT_RGB565(60, 230, 60)},
    [DISC_PIC_WRITING] = {[DISC_PIC_BACK] = 0,
                          [DISC_PIC_EDGE] = TFT_RGB565(190, 120, 20),
                          [DISC_PIC_SLEEVE] = TFT_RGB565(45, 45, 52),
                          [DISC_PIC_DISC] = TFT_RGB565(120, 74, 26),
                          [DISC_PIC_SHEEN] = TFT_RGB565(170, 110, 46),
                          [DISC_PIC_HUB] = TFT_RGB565(175, 175, 180),
                          [DISC_PIC_HOLE] = 0,
                          [DISC_PIC_SLOT] = TFT_RGB565(20, 20, 24),
                          [DISC_PIC_HEAD] = TFT_RGB565(255, 150, 0),
                          [DISC_PIC_TAB] = TFT_RGB565(205, 205, 212),
                          [DISC_PIC_SCREEN] = TFT_RGB565(255, 150, 0)},
};

_Static_assert(DISC_PIC_SIZE *DISC_PIC_SIZE <= TFT_W * TFT_ROW_H, "a picture fits tft_picture's buffer");
_Static_assert(UI_DISC_ROWS *TFT_ROW_H == DISC_PIC_SIZE, "and is as high as its rows");
_Static_assert(UI_DISC_TEXT_COLS * 8u + DISC_PIC_SIZE == TFT_W, "and as wide as they leave");

/* The discs' pictures, those that have changed; all: whatever they were. At most one is sent a tick or so
 * (UI_DISC_STEP_MS), about 2 ms of the SPI each. */
static void draw_discs(bool all) {
    static disc_pic_t drawn[IDC_PHYS_DRIVES];
    static bool on_screen;
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        disc_pic_t p;
        if (!ui_disc(&ui, d, &p)) {
            on_screen = false; /* their rows, drawn at full width, have covered them */
            return;
        }
        if (on_screen && !all && disc_pic_same(&p, &drawn[d])) continue;
        uint16_t *px = tft_picture();
        for (unsigned y = 0; y < DISC_PIC_SIZE; y++) {
            uint8_t row[DISC_PIC_SIZE];
            disc_pic_row(&p, y, row);
            for (unsigned x = 0; x < DISC_PIC_SIZE; x++)
                *px++ = disc_colours[p.light][row[x]];
        }
        tft_send_picture(TFT_W - DISC_PIC_SIZE, (UI_DISC_FIRST_ROW + d * UI_DISC_ROWS) * TFT_ROW_H, DISC_PIC_SIZE,
                         DISC_PIC_SIZE);
        drawn[d] = p;
    }
    on_screen = true;
}

static void draw(void) {
    uint32_t dirty = ui.screen.dirty;
    if (on_oled) {
        if (!dirty) return;
        ui_drawn(&ui);
        draw_oled(dirty);
        return;
    }
    ui_drawn(&ui);
    for (unsigned row = 0; row < UI_ROWS; row++) {
        if (!(dirty & (1u << row))) continue;
        unsigned a = ui.screen.attr[row];
        tft_text_row(row * TFT_ROW_H, ui.screen.text[row], ui_row_cols(&ui, row), fg[a], bg[a]);
    }
    draw_discs(dirty == (1u << UI_ROWS) - 1u); /* every row: the screen is drawn afresh */
    tft_wait();
}

/* The TFT's controller has twice come up deaf, needing a power cycle (a power-up glitch): so while it is lit, and
 * before it is lit again after being dark, ask it for its ID, and if it doesn't answer (twice, so a bad read isn't
 * taken for it) start it again and redraw. */
#define TFT_CHECK_MS 5000u

static void tft_recover_if_deaf(void) {
    if (tft_answering() || tft_answering()) return;
    printf("UI: display not answering: starting it again\n");
    controller = tft_init(rotated, &tft_hz);
    printf("UI: display %s, %lu kHz\n", controller == TFT_UNKNOWN ? "still not answering" : "answers again",
           (unsigned long)(tft_hz / 1000u));
    ui.screen.dirty = (1u << UI_ROWS) - 1u;
    draw();
    if (lit) tft_backlight(100u); /* tft_init put it out */
}

/* Lights the display or puts it out, as the menu says. */
static void follow_dark(uint32_t ms) {
    static uint32_t last_check;
    bool on = ui_display_on(&ui);
    if (!on_oled && on && ms - last_check >= TFT_CHECK_MS) {
        last_check = ms;
        tft_recover_if_deaf();
    }
    if (on == lit) return;
    lit = on;
    printf("UI: display %s\n", on ? "lit" : "dark");
    if (on_oled) {
        oled_power(on);
    } else {
        if (on) tft_recover_if_deaf(); /* before the light, so it never shows a white screen */
        tft_backlight(on ? 100u : 0u);
    }
}

static void oled_layout(void) {
    if (oled_height == 64u) oled_rule(oled_height - oled_font_height(OLED_FONT_5X8) - 2u); /* a blank row between */
    ui_set_layout(&ui, oled_height == 32u ? UI_LAYOUT_OLED_32 : UI_LAYOUT_OLED_64);
}

/* The OLED if display-type allows one and one answers; else the TFT. */
static void display_init(void) {
    config_display_t want = settings->display;
    rotated = settings->display_rotate;
    if (want != CONFIG_DISPLAY_TFT) {
        uint8_t addr;
        oled_height = want == CONFIG_DISPLAY_OLED_128X32 ? 32u : 64u;
        on_oled = oled_init(oled_height, rotated, &addr, &oled_hz);
        if (on_oled) {
            printf("UI: display OLED 128x%u at %02X, I2C %lu kHz\n", oled_height, addr,
                   (unsigned long)(oled_hz / 1000u));
            return;
        }
        if (want != CONFIG_DISPLAY_AUTO) printf("UI: no OLED answers at 3C or 3D: using the TFT\n");
    }
    controller = tft_init(rotated, &tft_hz);
    printf("UI: display %s, %lu kHz\n",
           controller == TFT_ILI9341  ? "ILI9341"
           : controller == TFT_ST7789 ? "ST7789"
                                      : "not answering (driven as an ILI9341)",
           (unsigned long)(tft_hz / 1000u));
}

static void core1_main(void) {
    /* core 0 may write the settings to the flash (pico/flash_store.h): this core then waits in RAM */
    if (!flash_safe_execute_core_init()) printf("PANEL: no flash lockout: settings can't be saved in the flash\n");
    display_init();
    uint32_t ms = now_ms();
    ui_init(&ui, mailbox_list(), ms);
    if (on_oled) {
        oled_layout();
        ui_splash(&ui, ms);
    }
    ui_set_options(&ui, settings->show_commands);
    knob_init();
    draw();
    if (!on_oled) tft_backlight(100);
    lit = true;
    uint32_t last_tick = ms;
    uint32_t pass_start = time_us_32();
    for (;;) {
        uint32_t t = time_us_32();
        if (t - pass_start > pass_max_us) pass_max_us = t - pass_start;
        pass_start = t;
        while (ring_tail != ring_head) {
            __compiler_memory_barrier();
            sample_t s = ring[ring_tail % (sizeof ring / sizeof ring[0])];
            ring_tail = ring_tail + 1;
            feed(s.pins, s.ms);
        }
        ms = now_ms();
        feed(gpio_get_all(), ms);
        console_key(ms);
        talk_to_core0(ms);
        if (ms - last_tick >= TICK_MS) {
            last_tick = ms;
            ui_activity_t a;
            mailbox_activity(&a);
            ui_set_activity(&ui, &a, ms);
            ui_tick(&ui, ms);
        }
        draw();
        follow_dark(ms);
    }
}

void panel_start(const config_t *c) {
    settings = c;
    stack_meter_paint_core1();
    multicore_launch_core1(core1_main);
}

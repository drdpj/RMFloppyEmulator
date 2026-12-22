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
 * The TFT: see tft.h. Commands are from the ILI9341 and ST7789 datasheets (section 8; the system commands are
 * common to both). Found with tests/hil/display_probe.c on the module in docs/hardware.md:
 *   - ILI9341: ID4 (D3, read a byte at a time through the undocumented index register D9) is 00 93 41; RDDID (04)
 *     is all zero. ST7789: RDDID is 85 85 52.
 *   - Reads come back with a dummy cycle first, and RAMRD (2E) gives 18-bit colour, 3 bytes a pixel, the colour in
 *     each byte's top bits, after 8 bits of dummy.
 */
#include "pico/tft.h"

#include "pico/font_8x13.h"

#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/dma.h"
#include "hardware/pwm.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"

#define TFT_SPI spi1

#define CMD_SWRESET   0x01u
#define CMD_RDDID     0x04u
#define CMD_SLPOUT    0x11u
#define CMD_NORON     0x13u
#define CMD_INVON     0x21u
#define CMD_DISPON    0x29u
#define CMD_CASET     0x2Au
#define CMD_PASET     0x2Bu
#define CMD_RAMWR     0x2Cu
#define CMD_RAMRD     0x2Eu
#define CMD_MADCTL    0x36u
#define CMD_COLMOD    0x3Au
#define CMD_ILI_RDID4 0xD3u
#define CMD_ILI_INDEX 0xD9u
#define COLMOD_16BIT  0x55u
#define MADCTL_MY     0x80u /* MADCTL bits, the same on both: rows bottom to top */
#define MADCTL_MX     0x40u /* columns right to left */
#define MADCTL_MV     0x20u /* rows and columns swapped: landscape */
#define MADCTL_BGR    0x08u /* the panel's colour filter is BGR */
#define ST7789_RDDID  0x858552u

#define READ_HZ 4000000u /* ILI9341: a serial read cycle of at least 150 ns */

/* What differs between controllers, and between panels with the same controller. tests/hil/run_display_probe.py
 * finds each: its DISP-PANEL line (keys o, b, i) gives madctl and invert, and its DISP-SPI lines the read-back's
 * shift. */
typedef struct {
    uint8_t madctl;      /* landscape, the right way round, the colours in order */
    bool invert;         /* INVON: IPS panels want it */
    uint8_t ramrd_shift; /* the dummy bits (1-16) before RAMRD's first pixel, which comes as 18-bit RGB; 0: don't
                            read back, which leaves the clock at the slowest */
} panel_t;

static const panel_t panels[] = {
    [TFT_UNKNOWN] = {MADCTL_MV | MADCTL_BGR, false, 0}, /* as an ILI9341, with nothing to read back */
    [TFT_ILI9341] = {MADCTL_MV | MADCTL_BGR, false, 8}, /* seen right on the panel, and the shift found by the probe */
    /* Not yet seen on a panel: madctl and invert are the common IPS module's, and the shift the ILI9341's. If the
       read-back is wrong the clock stays at the slowest (choose_clock), so the shift can't break the screen. */
    [TFT_ST7789] = {MADCTL_MX | MADCTL_MV, true, 8},
};

#define BL_PWM_WRAP  999u
#define BL_PWM_HZ    5000u
#define FONT_TOP_PAD 2u

/* Fastest first; clk_peri is 150 MHz, and the SPI divides it by an even number. */
static const uint32_t clocks_hz[] = {37500000u, 25000000u, 18750000u, 12500000u};
#define TFT_SOAK_STRIPS    16u
#define TFT_RESET_ATTEMPTS 3u
#define RESET_EXTRA_MS     20u  /* more RESET low time with each retry */
#define SETTLE_EXTRA_MS    100u /* and more wait after it */

static int dma_chan = -1;
static uint32_t write_hz;
static tft_controller_t identified;         /* what answered at the last tft_init */
static bool rotated;                        /* the picture is turned 180 degrees (tft_set_rotate) */
static uint8_t ramrd_shift;                 /* panels[identified].ramrd_shift */
static uint16_t line[2][TFT_W * TFT_ROW_H]; /* one sent by DMA while the other is drawn */
static unsigned next_line;
static bool sending; /* a DMA transfer, and the window it writes, may still be going */

/* ---- the bus ------------------------------------------------------------------------------------------------- */

static void chip_select(bool on) {
    gpio_put(TFT_PIN_CS, !on);
}

static void bits(unsigned n) {
    spi_set_format(TFT_SPI, n, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
}

/* After writing without reading, the receive FIFO has overflowed: empty it and clear the overrun. */
static void settle(void) {
    while (spi_is_busy(TFT_SPI))
        tight_loop_contents();
    while (spi_is_readable(TFT_SPI))
        (void)spi_get_hw(TFT_SPI)->dr;
    spi_get_hw(TFT_SPI)->icr = SPI_SSPICR_RORIC_BITS;
}

void tft_wait(void) {
    if (!sending) return;
    dma_channel_wait_for_finish_blocking((uint)dma_chan);
    settle();
    bits(8);
    chip_select(false);
    sending = false;
}

static void command(uint8_t cmd, const uint8_t *data, size_t n) {
    chip_select(true);
    gpio_put(TFT_PIN_DC, 0);
    spi_write_blocking(TFT_SPI, &cmd, 1);
    gpio_put(TFT_PIN_DC, 1);
    if (n) spi_write_blocking(TFT_SPI, data, n);
    chip_select(false);
}

static void command1(uint8_t cmd, uint8_t arg) {
    command(cmd, &arg, 1);
}

static void read_reg(uint8_t cmd, uint8_t *out, size_t n) {
    spi_set_baudrate(TFT_SPI, READ_HZ);
    chip_select(true);
    gpio_put(TFT_PIN_DC, 0);
    spi_write_blocking(TFT_SPI, &cmd, 1);
    gpio_put(TFT_PIN_DC, 1);
    spi_read_blocking(TFT_SPI, 0x00, out, n);
    chip_select(false);
    spi_set_baudrate(TFT_SPI, write_hz);
}

/* Sets the window and starts a memory write or read, leaving the controller selected for the pixels. */
static void window(unsigned x, unsigned y, unsigned w, unsigned h, uint8_t ram) {
    unsigned x1 = x + w - 1u, y1 = y + h - 1u;
    const uint8_t ca[4] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x1 >> 8), (uint8_t)x1};
    const uint8_t pa[4] = {(uint8_t)(y >> 8), (uint8_t)y, (uint8_t)(y1 >> 8), (uint8_t)y1};
    command(CMD_CASET, ca, sizeof ca);
    command(CMD_PASET, pa, sizeof pa);
    chip_select(true);
    gpio_put(TFT_PIN_DC, 0);
    spi_write_blocking(TFT_SPI, &ram, 1);
    gpio_put(TFT_PIN_DC, 1);
}

/* Sends n pixels by DMA into the window just set; tft_wait() finishes it. */
static void send_pixels(const uint16_t *px, unsigned n, bool repeat) {
    bits(16);
    dma_channel_config c = dma_channel_get_default_config((uint)dma_chan);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
    channel_config_set_read_increment(&c, !repeat);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, spi_get_dreq(TFT_SPI, true));
    dma_channel_configure((uint)dma_chan, &c, &spi_get_hw(TFT_SPI)->dr, px, n, true);
    sending = true;
}

static void fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t colour) {
    static uint16_t fill_colour; /* read by the DMA after this returns */
    tft_wait();
    fill_colour = colour;
    window(x, y, w, h, CMD_RAMWR);
    send_pixels(&fill_colour, w * h, true);
    tft_wait();
}

/* ---- choosing the clock -------------------------------------------------------------------------------------- */

static uint16_t soak_px[TFT_W];
static uint8_t soak_raw[2 + TFT_W * 3u + 1]; /* up to 16 bits of dummy, the pixels, and a spare byte */

/* The 8 bits of buf starting at bit `bit` (MSB first): RAMRD's dummy needn't be a whole byte. */
static uint8_t byte_at(const uint8_t *buf, size_t bit) {
    size_t i = bit / 8u;
    unsigned off = bit % 8u;
    return off ? (uint8_t)((buf[i] << off) | (buf[i + 1u] >> (8u - off))) : buf[i];
}

/* A strip of pseudo-random pixels written at the clock being tried and read back slowly: true if every pixel's
 * colour came back. RAMRD gives each colour in the top bits of a byte, RGB, after ramrd_shift bits of dummy. */
static bool strip_ok(unsigned y, uint32_t seed) {
    uint32_t x = seed;
    for (unsigned i = 0; i < TFT_W; i++) {
        x = x * 1664525u + 1013904223u; /* Numerical Recipes LCG */
        soak_px[i] = (uint16_t)(x >> 16);
    }
    tft_wait();
    window(0, y, TFT_W, 1, CMD_RAMWR);
    bits(16);
    spi_write16_blocking(TFT_SPI, soak_px, TFT_W);
    settle();
    bits(8);
    chip_select(false);
    spi_set_baudrate(TFT_SPI, READ_HZ);
    window(0, y, TFT_W, 1, CMD_RAMRD);
    spi_read_blocking(TFT_SPI, 0x00, soak_raw, sizeof soak_raw);
    chip_select(false);
    spi_set_baudrate(TFT_SPI, write_hz);
    for (unsigned i = 0; i < TFT_W; i++) {
        size_t at = ramrd_shift + 24u * i;
        uint16_t want = soak_px[i];
        if ((byte_at(soak_raw, at) >> 3) != (want >> 11) ||
            (byte_at(soak_raw, at + 8u) >> 2) != ((want >> 5) & 0x3Fu) ||
            (byte_at(soak_raw, at + 16u) >> 3) != (want & 0x1Fu)) {
            return false;
        }
    }
    return true;
}

static void choose_clock(void) {
    size_t n = sizeof clocks_hz / sizeof clocks_hz[0];
    write_hz = spi_set_baudrate(TFT_SPI, clocks_hz[n - 1]);
    if (!ramrd_shift) return; /* nothing to check with: the slowest */
    if (!strip_ok(0, 1u)) {   /* the read-back isn't understood, or the slowest clock fails: nothing faster will do */
        printf("TFT: pixels don't read back at %lu kHz: staying there\n", (unsigned long)(write_hz / 1000u));
        return;
    }
    for (size_t k = 0; k < n; k++) {
        write_hz = spi_set_baudrate(TFT_SPI, clocks_hz[k]);
        bool ok = true;
        for (unsigned i = 0; i < TFT_SOAK_STRIPS && ok; i++)
            ok = strip_ok((i * 37u) % TFT_H, 0x2545F491u * (i + 1u));
        if (ok) return;
        printf("TFT: writes at %lu kHz don't read back: slower\n", (unsigned long)(write_hz / 1000u));
    }
}

/* ---- start-up ------------------------------------------------------------------------------------------------ */

static void out_pin(unsigned pin, bool level) {
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_OUT);
    gpio_put(pin, level);
}

/* Reads the controller's ID registers, as it is after a reset or while it runs. */
static tft_controller_t identify(void) {
    uint8_t rddid[4], id4[3];
    read_reg(CMD_RDDID, rddid, sizeof rddid);
    uint32_t w = (uint32_t)rddid[0] << 24 | (uint32_t)rddid[1] << 16 | (uint32_t)rddid[2] << 8 | rddid[3];
    /* RDDID: one dummy bit, then 24. An ST7789 isn't sent the ILI9341's D9, which its datasheet doesn't list. */
    if (((w >> 7) & 0xFFFFFFu) == ST7789_RDDID) return TFT_ST7789;
    for (unsigned i = 0; i < 3; i++) {
        command1(CMD_ILI_INDEX, (uint8_t)(0x10u + i + 1u));
        read_reg(CMD_ILI_RDID4, &id4[i], 1);
    }
    if (id4[1] == 0x93u && id4[2] == 0x41u) return TFT_ILI9341;
    return TFT_UNKNOWN;
}

/* Resets the controller and says what answers. Each retry holds RESET longer and waits longer after it: twice the
 * controller has come up deaf (2026-11-22 and 12-01, after a power-up glitch), and a retry costs little. */
static tft_controller_t reset_and_identify(unsigned attempt) {
    gpio_put(TFT_PIN_RESET, 0);
    sleep_ms(1u + RESET_EXTRA_MS * attempt); /* at least 10 us */
    gpio_put(TFT_PIN_RESET, 1);
    sleep_ms(120u + SETTLE_EXTRA_MS * attempt); /* both: 120 ms before SLPOUT */
    return identify();
}

/* The panel's MADCTL, turned round if rotated: the row and column orders both reversed, a 180-degree turn of the whole
 * panel, which needs no window offset on either controller (each has exactly 320 x 240 of RAM). */
static uint8_t madctl(void) {
    uint8_t m = panels[identified].madctl;
    return rotated ? (uint8_t)(m ^ (MADCTL_MX | MADCTL_MY)) : m;
}

tft_controller_t tft_init(bool rotate, uint32_t *clock_hz) {
    rotated = rotate;
    gpio_set_function(TFT_PIN_LED, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(TFT_PIN_LED);
    pwm_config pc = pwm_get_default_config();
    pwm_config_set_wrap(&pc, BL_PWM_WRAP);
    pwm_config_set_clkdiv(&pc, (float)clock_get_hz(clk_sys) / (float)(BL_PWM_HZ * (BL_PWM_WRAP + 1u)));
    pwm_init(slice, &pc, true);
    tft_backlight(0);

    out_pin(TFT_PIN_CS, true);
    out_pin(TFT_PIN_DC, true);
    out_pin(TFT_PIN_RESET, true);
    write_hz = spi_init(TFT_SPI, clocks_hz[sizeof clocks_hz / sizeof clocks_hz[0] - 1]);
    bits(8);
    gpio_set_function(TFT_PIN_SCK, GPIO_FUNC_SPI);
    gpio_set_function(TFT_PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(TFT_PIN_MISO, GPIO_FUNC_SPI);
    gpio_pull_up(TFT_PIN_MISO); /* unconnected, it reads FF: no controller */
    if (dma_chan < 0) dma_chan = dma_claim_unused_channel(true);
    tft_wait(); /* a DMA from before a re-init */

    sleep_ms(5);
    tft_controller_t ctrl = TFT_UNKNOWN;
    for (unsigned attempt = 0; attempt < TFT_RESET_ATTEMPTS && ctrl == TFT_UNKNOWN; attempt++) {
        ctrl = reset_and_identify(attempt);
        if (ctrl == TFT_UNKNOWN && attempt + 1u < TFT_RESET_ATTEMPTS) printf("TFT: no answer to reset: trying again\n");
    }
    identified = ctrl;
    const panel_t *panel = &panels[ctrl];
    ramrd_shift = panel->ramrd_shift;

    command(CMD_SWRESET, NULL, 0);
    sleep_ms(150);
    command(CMD_SLPOUT, NULL, 0);
    sleep_ms(120);
    command1(CMD_COLMOD, COLMOD_16BIT);
    command1(CMD_MADCTL, madctl());
    if (panel->invert) command(CMD_INVON, NULL, 0);
    command(CMD_NORON, NULL, 0);
    command(CMD_DISPON, NULL, 0);
    sleep_ms(20);

    choose_clock();
    fill(0, 0, TFT_W, TFT_H, 0);
    *clock_hz = write_hz;
    return ctrl;
}

void tft_set_rotate(bool rotate) {
    tft_wait(); /* a row still going is drawn the way it was started */
    rotated = rotate;
    command1(CMD_MADCTL, madctl());
}

bool tft_answering(void) {
    if (identified == TFT_UNKNOWN) return true; /* nothing answered at start-up either: nothing to lose */
    tft_wait();
    return identify() == identified;
}

void tft_backlight(unsigned percent) {
    if (percent > 100u) percent = 100u;
    pwm_set_gpio_level(TFT_PIN_LED, (uint16_t)(percent * (BL_PWM_WRAP + 1u) / 100u));
}

/* ---- text ---------------------------------------------------------------------------------------------------- */

/* TFT_ELLIPSIS, which the font hasn't got: three dots on the row "A" stands on. */
#define ELLIPSIS_ROW  10u
#define ELLIPSIS_BITS 0x92u

/* TFT_MORE_UP and TFT_MORE_DOWN, which it hasn't got either: a triangle 7 pixels wide and 4 high, in the middle of
 * the capitals' height. */
#define TRIANGLE_TOP  4u
#define TRIANGLE_ROWS 4u
static const uint8_t triangle_up[TRIANGLE_ROWS] = {0x10, 0x38, 0x7C, 0xFE};

/* The glyph's row gr of one of the triangles. */
static uint8_t triangle_row(char ch, unsigned gr) {
    if (gr < TRIANGLE_TOP || gr - TRIANGLE_TOP >= TRIANGLE_ROWS) return 0;
    unsigned k = gr - TRIANGLE_TOP;
    return triangle_up[ch == TFT_MORE_UP ? k : TRIANGLE_ROWS - 1u - k];
}

/* TFT_PADLOCK: 7 pixels wide, as tall as a capital, standing on the same row. */
#define PADLOCK_TOP  2u
#define PADLOCK_ROWS 9u
static const uint8_t padlock[PADLOCK_ROWS] = {0x38, 0x44, 0x44, 0x44, 0xFE, 0xFE, 0xEE, 0xEE, 0xFE};

void tft_text_row(unsigned y, const char *text, unsigned cols, uint16_t fg, uint16_t bg) {
    uint16_t *px = line[next_line];
    next_line ^= 1u;
    size_t len = strlen(text);
    if (cols > TFT_W / FONT_8X13_WIDTH) cols = TFT_W / FONT_8X13_WIDTH;
    const unsigned w = cols * FONT_8X13_WIDTH;
    for (unsigned r = 0; r < TFT_ROW_H; r++) {
        uint16_t *out = px + r * w;
        unsigned gr = r - FONT_TOP_PAD; /* wraps for the padding rows: tested below */
        for (unsigned c = 0; c < cols; c++) {
            char ch = c < len ? text[c] : ' ';
            uint8_t g = 0;
            if (gr < FONT_8X13_HEIGHT && ch >= FONT_8X13_FIRST && ch <= FONT_8X13_LAST) {
                g = font_8x13_glyphs[ch - FONT_8X13_FIRST][gr];
            } else if (ch == TFT_ELLIPSIS && gr == ELLIPSIS_ROW) {
                g = ELLIPSIS_BITS;
            } else if (ch == TFT_MORE_UP || ch == TFT_MORE_DOWN) {
                g = triangle_row(ch, gr);
            } else if (ch == TFT_PADLOCK && gr >= PADLOCK_TOP && gr - PADLOCK_TOP < PADLOCK_ROWS) {
                g = padlock[gr - PADLOCK_TOP];
            }
            for (unsigned b = 0; b < FONT_8X13_WIDTH; b++)
                *out++ = (g & (0x80u >> b)) ? fg : bg;
        }
    }
    tft_wait(); /* the previous row: its buffer is the other one */
    window(0, y, w, TFT_ROW_H, CMD_RAMWR);
    send_pixels(px, w * TFT_ROW_H, false);
}

uint16_t *tft_picture(void) {
    return line[next_line]; /* free: the one being sent is the other */
}

void tft_send_picture(unsigned x, unsigned y, unsigned w, unsigned h) {
    uint16_t *px = line[next_line];
    next_line ^= 1u;
    tft_wait();
    window(x, y, w, h, CMD_RAMWR);
    send_pixels(px, w * h, false);
}

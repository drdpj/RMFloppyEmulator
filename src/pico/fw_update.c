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
 * Updating the firmware from the SD card: see fw_update.h. The boot ROM calls are the SDK's (pico/bootrom.h), as
 * its OTA example (pico-examples, pico_w/wifi/ota_update) uses them; their behaviour is the RP2350 datasheet's
 * (5.1.16 flash update boot, 5.1.17 try before you buy, 5.4.8 the API).
 */
#include "pico/fw_update.h"

#include "core/version.h"
#include "pico/link_uart.h"

#include <stdio.h>
#include <string.h>

#include "boot/picobin.h"
#include "boot/picoboot_constants.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#include "ff.h"

#define WORKAREA_BYTES 4096u /* the boot ROM's pick and get-target calls want 3064; explicit_buy 4 KB */
#define LOCKOUT_MS     100u  /* for core 1 to park, as pico/flash_store.c */
#define BLOCKS_A_STEP  16u   /* 8 KB of the file: one 4 KB sector of the image */

typedef enum {
    PHASE_IDLE,
    PHASE_CHECK, /* reading the whole file, writing nothing */
    PHASE_WRITE,
} phase_t;

/* All core 0's. */
static uint8_t workarea[WORKAREA_BYTES] __attribute__((aligned(4)));
static boot_info_t boot;
static bool booted_info; /* boot holds the boot ROM's answer */
static bool slots;       /* there is a slot to update, other than the one running */
static int running = -1, target = -1;
static uint32_t target_start, target_size; /* the target slot, in bytes from the flash's start */

static phase_t phase;
static FIL file;
static fw_image_stream_t stream;
static uint32_t sector_no; /* the image's sector being filled */
static fw_image_info_t found;
static uint8_t blk[FW_IMAGE_UF2_BLOCK];
static uint8_t sector_buf[FLASH_SECTOR_SIZE] __attribute__((aligned(4)));
static uint8_t first_sector[FLASH_SECTOR_SIZE] __attribute__((aligned(4))); /* written last */

/* ---- the slots ------------------------------------------------------------------------------------------------ */

void fw_update_init(void) {
    booted_info = rom_get_boot_info(&boot);
    running = booted_info ? boot.partition : -1;
    slots = false;
    if (running < 0) {
        printf("FW: no partition table: the firmware can't be updated from the SD card until it is installed once "
               "(docs/firmware.md)%s\n",
               booted_info && (boot.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) ? "; newly installed"
                                                                                                  : "");
        return;
    }
    printf("FW: running from slot %c%s\n", 'A' + running,
           boot.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING ? ", newly installed" : "");
}

/* The slot an update goes to: the one a UF2 would go to in BOOTSEL, which is the one not running. Only after the
 * buy: before it, the boot ROM's choosing of a slot would forget the erase that a downgrade's buy does (the SDK's
 * pico/bootrom.h, rom_pick_ab_partition_during_update). */
static void find_target(void) {
    /* loaded already after a normal boot, but not after some resets (datasheet 5.4.8.16) */
    int rc = rom_load_partition_table(workarea, sizeof workarea, false);
    resident_partition_t part;
    if (rc == BOOTROM_OK) {
        rc = rom_get_uf2_target_partition(workarea, sizeof workarea, FW_IMAGE_FAMILY_RP2350_ARM_S, &part);
    }
    if (rc < 0 || rc == running) {
        printf("FW: no other slot for an update (%d)\n", rc);
        return;
    }
    target = rc;
    uint32_t first = (part.permissions_and_location & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >>
                     PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    uint32_t last = (part.permissions_and_location & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >>
                    PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    target_start = first * FLASH_SECTOR_SIZE;
    target_size = (last + 1u - first) * FLASH_SECTOR_SIZE;
    slots = true;
    printf("FW: an update goes to slot %c (%lu KB at 0x%06lx)\n", 'A' + target, (unsigned long)(target_size / 1024u),
           (unsigned long)target_start);
}

void fw_update_buy(void) {
    if (!booted_info) return;
#ifdef RMFE_FW_TEST_NO_BUY /* the bench's test of the fall back (docs/testing.md, "Firmware updates") */
    if (boot.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) {
        printf("FW: a test build that doesn't confirm itself: the old firmware comes back in 16.7 s\n");
        return;
    }
#endif
    if (boot.tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) {
        /* the buy writes the flash, so core 1 must be ready to park (flash_safe_execute) */
        absolute_time_t until = make_timeout_time_ms(1000);
        while (!multicore_lockout_victim_is_initialized(1) && !time_reached(until))
            tight_loop_contents();
        int rc = rom_explicit_buy(workarea, sizeof workarea);
        if (rc != BOOTROM_OK) {
            printf("FW: couldn't confirm the new firmware (%d): the old one comes back at the next start\n", rc);
            return; /* and no update meanwhile: the slot to write may be the old one's */
        }
        /* The boot ROM started this firmware under the watchdog (datasheet 5.1.17), which the buy may not stop;
         * nothing else here uses the watchdog. */
        watchdog_disable();
        printf("FW: v" RMFE_VERSION " installed and confirmed: it stays\n");
    }
    /* Without the partition table too: copied alone in BOOTSEL, this firmware was started for a try as well, and
     * unconfirmed it wouldn't start again at the next power-on. */
    if (running >= 0) find_target();
}

bool fw_update_slots(void) {
    return slots;
}

/* ---- reading the file ------------------------------------------------------------------------------------------ */

static bool file_read(void *ctx, uint32_t offset, void *buf, uint32_t len) {
    FIL *f = ctx;
    UINT got = 0;
    return f_lseek(f, offset) == FR_OK && f_read(f, buf, len, &got) == FR_OK && got == len;
}

/* The file's first image block, from the start, skipping the absolute block that picotool adds (E10). */
static bool find_first_block(FIL *f, uint32_t *at) {
    for (uint32_t i = 0; i < 4u; i++) {
        fw_image_uf2_block_t b;
        if (!file_read(f, i * FW_IMAGE_UF2_BLOCK, blk, sizeof blk) || fw_image_uf2_block(blk, &b) != FW_IMAGE_OK) {
            return false;
        }
        if (b.family == FW_IMAGE_FAMILY_RP2350_ARM_S) {
            *at = i;
            return true;
        }
    }
    return false;
}

/* What the image in the open file is, its size taken from its first block's count. */
static fw_image_status_t identify_open(FIL *f, fw_image_info_t *info) {
    uint32_t at = 0;
    if (!find_first_block(f, &at)) return FW_IMAGE_ERR_NOT_UF2;
    fw_image_uf2_block_t b;
    (void)fw_image_uf2_block(blk, &b); /* the block find_first_block read last: it checked it */
    fw_image_uf2_reader_t r = {file_read, f, at};
    return fw_image_identify(fw_image_uf2_read, &r, b.num_blocks * FW_IMAGE_UF2_PAYLOAD, sector_buf, sizeof sector_buf,
                             info);
}

bool fw_update_identify(const char *path, fw_image_info_t *info) {
    FIL f;
    if (phase != PHASE_IDLE || f_open(&f, path, FA_READ) != FR_OK) return false;
    fw_image_status_t st = identify_open(&f, info);
    (void)f_close(&f); /* reading only */
    if (st != FW_IMAGE_OK) printf("FW: %s: %s\n", path, fw_image_status_text(st));
    return st == FW_IMAGE_OK;
}

/* ---- what the card holds ---------------------------------------------------------------------------------------- */

static bool have_update;
static fw_image_info_t update_info;
static char update_path[CONFIG_PATH_MAX];
static char scan_path[CONFIG_PATH_MAX];

static void scan_folder(const char *folder) {
    DIR dir;
    FILINFO fi;
    if (f_opendir(&dir, folder) != FR_OK) return;
    while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
        if ((fi.fattrib & (AM_DIR | AM_HID | AM_SYS)) || !fw_image_is_update_name(fi.fname)) continue;
        int n = snprintf(scan_path, sizeof scan_path, "%s%s%s", folder, folder[0] ? "/" : "", fi.fname);
        if (n < 0 || (size_t)n >= sizeof scan_path) continue;
        fw_image_info_t info;
        if (!fw_update_identify(scan_path, &info)) continue;
        if (have_update && fw_image_version_compare(&info.v, &update_info.v) <= 0) continue;
        have_update = true;
        update_info = info;
        strcpy(update_path, scan_path);
    }
    (void)f_closedir(&dir);
}

void fw_update_scan(void) {
    have_update = false;
    scan_folder("");
    scan_folder("RMFE");
    if (have_update) printf("FW: the card has v%s (%s)\n", update_info.version, update_path);
}

void fw_update_forget(void) {
    have_update = false;
}

bool fw_update_found(fw_image_info_t *info, const char **path) {
    if (!have_update) return false;
    *info = update_info;
    *path = update_path;
    return true;
}

/* ---- writing the flash ----------------------------------------------------------------------------------------- */

typedef struct {
    uint32_t offset;
    const uint8_t *data; /* NULL: erase only */
} sector_op_t;

/* Run by flash_safe_execute, with interrupts off and core 1 parked. */
static void do_sector(void *param) {
    const sector_op_t *op = param;
    flash_range_erase(op->offset, FLASH_SECTOR_SIZE);
    if (op->data) flash_range_program(op->offset, op->data, FLASH_SECTOR_SIZE);
}

/* Erases the target slot's sector n and writes data into it (NULL: leaves it erased), then reads it back through
 * the untranslated window: the slot isn't mapped at 0x10000000 while the other runs (datasheet 5.1.19). */
static bool write_sector(uint32_t n, const uint8_t *data) {
    if (!slots || (n + 1u) * FLASH_SECTOR_SIZE > target_size) return false;
    sector_op_t op = {target_start + n * FLASH_SECTOR_SIZE, data};
    link_uart_hold_off();
    int rc = flash_safe_execute(do_sector, &op, LOCKOUT_MS);
    if (rc != PICO_OK) {
        printf("FW: couldn't write the flash (%d)\n", rc);
        return false;
    }
    if (data && memcmp((const void *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + op.offset), data, FLASH_SECTOR_SIZE)) {
        printf("FW: sector %lu didn't read back as written\n", (unsigned long)n);
        return false;
    }
    return true;
}

/* The image's sector just filled: the first is kept to write last, the others written now. */
static bool put_sector(uint32_t n, const uint8_t *data) {
    if (n == 0) {
        memcpy(first_sector, data, FLASH_SECTOR_SIZE);
        return true;
    }
    return write_sector(n, data);
}

/* ---- the update, a step at a time -------------------------------------------------------------------------------- */

static sd_step_t failed(const char *why_now, const char **why) {
    if (phase != PHASE_IDLE) (void)f_close(&file);
    phase = PHASE_IDLE;
    *why = why_now;
    printf("FW: update stopped: %s\n", why_now);
    return SD_STEP_FAILED;
}

bool fw_update_begin(const char *path, const char **why) {
    if (phase != PHASE_IDLE) (void)f_close(&file);
    phase = PHASE_IDLE;
    if (!slots) {
        *why = "needs the partition table";
        return false;
    }
    if (f_open(&file, path, FA_READ) != FR_OK) {
        *why = "can't open the file";
        return false;
    }
    fw_image_status_t st = identify_open(&file, &found);
    fw_image_version_t mine;
    if (st == FW_IMAGE_OK && fw_image_version_parse(RMFE_VERSION, &mine) &&
        fw_image_version_compare(&found.v, &mine) == 0) {
        (void)f_close(&file);
        *why = "that version is running";
        return false;
    }
    if (st != FW_IMAGE_OK) {
        (void)f_close(&file);
        *why = fw_image_status_text(st);
        return false;
    }
    printf("FW: checking %s (v%s)\n", path, found.version);
    if (f_lseek(&file, 0) != FR_OK) {
        (void)f_close(&file);
        *why = "can't read the file";
        return false;
    }
    fw_image_stream_init(&stream, target_size);
    phase = PHASE_CHECK;
    return true;
}

/* The next block of the file into blk: false at its end, with *ok false if it couldn't be read or ends inside a
 * block. */
static bool next_block(bool *ok) {
    UINT got = 0;
    *ok = f_read(&file, blk, sizeof blk, &got) == FR_OK && (got == sizeof blk || got == 0);
    return got == sizeof blk;
}

static sd_step_t check_step(const char **why) {
    for (unsigned k = 0; k < BLOCKS_A_STEP; k++) {
        bool ok = true, use = false;
        uint32_t offset = 0;
        if (!next_block(&ok)) {
            if (!ok) return failed("can't read the file", why);
            if (!fw_image_stream_done(&stream)) return failed(fw_image_status_text(FW_IMAGE_ERR_INCOMPLETE), why);
            /* whole and in order: now write it, from the start */
            if (f_lseek(&file, 0) != FR_OK) return failed("can't read the file", why);
            uint32_t size = fw_image_stream_size(&stream);
            fw_image_stream_init(&stream, target_size);
            sector_no = 0;
            memset(sector_buf, 0xFF, sizeof sector_buf);
            if (!write_sector(0, NULL)) return failed("can't write the flash", why); /* no image there meanwhile */
            printf("FW: writing v%s (%lu KB) into slot %c\n", found.version, (unsigned long)(size / 1024u),
                   'A' + target);
            phase = PHASE_WRITE;
            return SD_STEP_MORE;
        }
        fw_image_status_t st = fw_image_stream_block(&stream, blk, &use, &offset);
        if (st != FW_IMAGE_OK) return failed(fw_image_status_text(st), why);
    }
    return SD_STEP_MORE;
}

static sd_step_t write_step(const char **why) {
    for (unsigned k = 0; k < BLOCKS_A_STEP + 1u; k++) { /* one more: the skipped block comes in the first step */
        bool ok = true, use = false;
        uint32_t offset = 0;
        if (!next_block(&ok)) {
            if (!ok || !fw_image_stream_done(&stream)) return failed("the file changed", why);
            if (!put_sector(sector_no, sector_buf)) return failed("can't write the flash", why); /* the last part */
            if (!write_sector(0, first_sector)) return failed("can't write the flash", why);
            (void)f_close(&file);
            phase = PHASE_IDLE;
            printf("FW: v%s written into slot %c and read back\n", found.version, 'A' + target);
            return SD_STEP_DONE;
        }
        /* checked whole already, so an error now means the file changed under us */
        if (fw_image_stream_block(&stream, blk, &use, &offset) != FW_IMAGE_OK) return failed("the file changed", why);
        if (!use) continue;
        uint32_t n = offset / FLASH_SECTOR_SIZE;
        if (n != sector_no) {
            if (!put_sector(sector_no, sector_buf)) return failed("can't write the flash", why);
            sector_no = n;
            memset(sector_buf, 0xFF, sizeof sector_buf);
        }
        memcpy(sector_buf + offset % FLASH_SECTOR_SIZE, blk + FW_IMAGE_UF2_DATA_OFFSET, FW_IMAGE_UF2_PAYLOAD);
        if (offset % FLASH_SECTOR_SIZE + FW_IMAGE_UF2_PAYLOAD == FLASH_SECTOR_SIZE)
            return SD_STEP_MORE; /* a sector a step */
    }
    return SD_STEP_MORE;
}

sd_step_t fw_update_step(const char **why) {
    switch (phase) {
        case PHASE_IDLE:
            *why = "nothing to install";
            return SD_STEP_FAILED;
        case PHASE_CHECK:
            return check_step(why);
        case PHASE_WRITE:
            return write_step(why);
    }
    return SD_STEP_FAILED;
}

_Noreturn void fw_update_restart(void) {
    printf("FW: restarting into slot %c\n", 'A' + target);
    stdio_flush();
    link_uart_hold_for_restart(); /* the 480Z hears nothing */
    (void)rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS, 10,
                     XIP_BASE + target_start, 0);
    for (;;)
        tight_loop_contents();
}

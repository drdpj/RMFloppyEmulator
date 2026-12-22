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
 * The SD card through FatFs (third_party/no-OS-FatFS-SD-SDIO-SPI-RPi-Pico): see sd_store.h.
 *
 * Saving an IMD whose records change length writes a new file beside the image, "<image>.new", and renames it over
 * the image once it is complete (core/disk_image.h). FatFs can't rename over an existing file, so the old image is
 * deleted first: if power is lost between the two, there is only the .new, and open_drive() finishes the rename
 * at the next start. A .new beside an image that still exists is an unfinished one, and is deleted.
 */
#include "pico/sd_store.h"

#include "core/disk.h"
#include "core/disk_blank.h"
#include "core/disk_image.h"
#include "core/saved_config.h"
#include "pico/flash_store.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "pico/time.h"

#include "ff.h"
#include "hw_config.h"
#include "sd_card.h"

#define CELL_BYTES   16384u /* one HFE track side's cells (core/disk_image.h) */
#define TEXT_MAX     2048u  /* the most of a configuration file read */
#define NEW_SUFFIX   ".new"
#define NEW_PATH_MAX (CONFIG_PATH_MAX + sizeof NEW_SUFFIX)

typedef struct {
    bool present;
    char letter;
    char path[CONFIG_PATH_MAX], new_path[NEW_PATH_MAX];
    FIL f, nf;          /* the image, and an IMD's replacement while it is written */
    bool fat_read_only; /* the file has the FAT read-only attribute */
    disk_image_io_t io;
    disk_image_t img;
    uint64_t index_us; /* when the disc started turning: its rotational position counts from here */
} sd_drive_t;

static FATFS fs;
static bool mounted;
/* RMFE.CFG and the IMAGE and INIT files live in the card's root, and are always written there. Until 1.6.1 they
 * moved to RMFE/ whenever that folder existed (FlashFloppy's FF/ rule), which a folder made for firmware updates then
 * triggered unseen; so one found only in RMFE/ is still read, and the unit's next write of it puts it in the root. */
#define CFG_OLD_DIR  "RMFE/"
#define CFG_PATH_MAX (sizeof CFG_OLD_DIR + 16)
static char text_path[CFG_PATH_MAX]; /* where read_text found the file it read last */
/* Three slots: the two drives' images, and one being opened for the menu (core/ui.h), a step at a time between
 * commands, which then takes a drive's place. */
static sd_drive_t slots[IDC_PHYS_DRIVES + 1];
static sd_drive_t *drives[IDC_PHYS_DRIVES];
static sd_drive_t *opening; /* the slot being opened, or NULL */
static unsigned opening_for;
static const config_t *cfg;       /* the settings in force (sd_store_insert_startup_images) */
static bool flash_saved;          /* settings are saved in the Pico's flash (core/saved_config.h) */
static bool flash_in_use;         /* and those in force come from there */
static uint8_t cells[CELL_BYTES]; /* shared: the drives are only ever used one at a time */
static char text[TEXT_MAX];

/* ---- files ---------------------------------------------------------------------------------------- */

static bool exists(const char *path, FILINFO *fi) {
    return f_stat(path, fi) == FR_OK;
}

/* A whole small file into buf; false if it's missing, unreadable or bigger than cap. */
static bool read_file(const char *path, void *buf, size_t cap, size_t *len) {
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    UINT got = 0;
    bool ok = f_size(&f) <= cap && f_read(&f, buf, (UINT)cap, &got) == FR_OK;
    (void)f_close(&f); /* reading only: nothing to lose */
    *len = got;
    return ok;
}

/* Where a configuration file is to be read from: the root, or RMFE/ if it is only there (above). Into path; false if
 * it is in neither. *fi is the file's. */
static bool find_cfg(const char *name, char path[CFG_PATH_MAX], FILINFO *fi) {
    snprintf(path, CFG_PATH_MAX, "%s", name);
    if (exists(path, fi)) return true;
    snprintf(path, CFG_PATH_MAX, "%s%s", CFG_OLD_DIR, name);
    return exists(path, fi);
}

/* A configuration file's text, or false if it isn't there; text_path says where it was. One longer than TEXT_MAX is
 * read only that far. */
static bool read_text(const char *name, size_t *len) {
    char *path = text_path;
    static FILINFO fi; /* about 290 bytes, with its long name: not on core 0's 4 KB stack */
    if (!find_cfg(name, path, &fi)) return false;
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    UINT got = 0;
    FRESULT fr = f_read(&f, text, sizeof text, &got);
    if (f_size(&f) > sizeof text) printf("SD: %s is over %u bytes: only the start is read\n", path, TEXT_MAX);
    (void)f_close(&f);
    *len = got;
    return fr == FR_OK;
}

/* ---- the drives' file operations (core/disk_image.h) ------------------------------------------------- */

/*
 * Reads go through a read-ahead cache of one block of one drive's image: the image code reads in small pieces
 * (128 bytes at a time when an IMD is rewritten), and each small FatFs read costs about 0.37 ms on its own.
 */
static uint8_t cache[4096];
static const sd_drive_t *cache_drive; /* NULL: the cache holds nothing */
static uint32_t cache_off, cache_len;

static void cache_forget(const sd_drive_t *d) {
    if (cache_drive == d) cache_drive = NULL;
}

static bool d_read(void *ctx, uint32_t off, void *buf, uint32_t len) {
    sd_drive_t *d = ctx;
    uint8_t *out = buf;
    while (len) {
        if (cache_drive != d || off < cache_off || off >= cache_off + cache_len) {
            UINT got = 0;
            cache_drive = NULL;
            if (f_lseek(&d->f, off) != FR_OK || f_read(&d->f, cache, sizeof cache, &got) != FR_OK || got == 0) {
                return false;
            }
            cache_drive = d;
            cache_off = off;
            cache_len = got;
        }
        uint32_t n = cache_off + cache_len - off;
        if (n > len) n = len;
        memcpy(out, cache + (off - cache_off), n);
        out += n;
        off += n;
        len -= n;
    }
    return true;
}

static bool d_write(void *ctx, uint32_t off, const void *buf, uint32_t len) {
    sd_drive_t *d = ctx;
    UINT put = 0;
    cache_forget(d);
    return f_lseek(&d->f, off) == FR_OK && f_write(&d->f, buf, len, &put) == FR_OK && put == len;
}

/* The replacement is written through this buffer: disk_imd_rewrite() hands it over 128 bytes at a time, and the
 * card is much faster at writing many sectors at once than one at a time (a 300 KB image took 4.4 s unbuffered). */
static uint8_t sink_buf[16384];
static uint32_t sink_n;

static bool sink_flush(sd_drive_t *d) {
    UINT put = 0;
    bool ok = sink_n == 0 || (f_write(&d->nf, sink_buf, sink_n, &put) == FR_OK && put == sink_n);
    sink_n = 0;
    return ok;
}

static bool d_replace_begin(void *ctx) {
    sd_drive_t *d = ctx;
    sink_n = 0;
    return f_open(&d->nf, d->new_path, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK;
}

static bool d_replace_sink(void *ctx, const void *buf, uint32_t len) {
    sd_drive_t *d = ctx;
    const uint8_t *p = buf;
    while (len) {
        uint32_t n = len < sizeof sink_buf - sink_n ? len : (uint32_t)sizeof sink_buf - sink_n;
        memcpy(sink_buf + sink_n, p, n);
        sink_n += n;
        p += n;
        len -= n;
        if (sink_n == sizeof sink_buf && !sink_flush(d)) return false;
    }
    return true;
}

static bool reopen(sd_drive_t *d, uint32_t *len) {
    cache_forget(d);
    if (f_open(&d->f, d->path, FA_READ | FA_WRITE) != FR_OK) return false;
    *len = (uint32_t)f_size(&d->f);
    return true;
}

static bool d_replace_commit(void *ctx, uint32_t *new_len) {
    sd_drive_t *d = ctx;
    if (!sink_flush(d) || f_close(&d->nf) != FR_OK) {
        (void)f_close(&d->nf);
        (void)f_unlink(d->new_path);
        return false; /* the image is untouched */
    }
    if (f_close(&d->f) != FR_OK || f_unlink(d->path) != FR_OK) {
        (void)f_unlink(d->new_path);
        uint32_t len;
        if (!reopen(d, &len)) d->present = false; /* still the old image, if it can be opened at all */
        return false;
    }
    if (f_rename(d->new_path, d->path) != FR_OK) {
        printf("SD: %c: couldn't rename %s: the image is in %s\n", d->letter, d->new_path, d->new_path);
        d->present = false;
        return false;
    }
    return reopen(d, new_len);
}

static void d_replace_abort(void *ctx) {
    sd_drive_t *d = ctx;
    sink_n = 0;
    (void)f_close(&d->nf);
    (void)f_unlink(d->new_path); /* best effort: the image itself is untouched */
}

/* ---- idc_drives_t ---------------------------------------------------------------------------------- */

static bool s_present(void *ctx, unsigned drive) {
    (void)ctx;
    return drive < IDC_PHYS_DRIVES && drives[drive]->present;
}

static unsigned s_cylinders(void *ctx, unsigned drive) {
    (void)ctx;
    return disk_image_cylinders(&drives[drive]->img);
}

static disk_status_t s_load(void *ctx, unsigned drive, unsigned cyl, unsigned side, disk_track_t *t) {
    (void)ctx;
    return disk_image_load(&drives[drive]->img, cyl, side, t);
}

/* A test hook (src/pico/panel.h, key w): extra time added to every save, to find how long the 480Z waits for a slow
 * card. Written by core 1, read by core 0. */
static volatile uint32_t save_delay_ms;

void sd_store_set_save_delay(uint32_t ms) {
    save_delay_ms = ms;
}

static disk_status_t s_save(void *ctx, unsigned drive, const disk_track_t *t) {
    (void)ctx;
    sd_drive_t *d = drives[drive];
    disk_status_t st = disk_image_save(&d->img, t);
    if (save_delay_ms) sleep_ms(save_delay_ms);
    if (st == DISK_OK && f_sync(&d->f) != FR_OK) st = DISK_ERR_IO; /* on the card before the 480Z hears OK */
    if (st != DISK_OK && st != DISK_ERR_READ_ONLY)
        printf("SD: %c: saving cylinder %u side %u failed (%d)\n", d->letter, t->cyl, t->side, st);
    return st;
}

/* Each disc turns at 300 rpm from when its image went in. */
static uint32_t s_position(void *ctx, unsigned drive) {
    (void)ctx;
    uint64_t cells_since = (time_us_64() - drives[drive]->index_us) / DISK_US_PER_CELL;
    return (uint32_t)(cells_since % DISK_CELLS_PER_REV);
}

static bool s_eight_inch(void *ctx, unsigned drive) {
    (void)ctx;
    return disk_image_eight_inch(&drives[drive]->img);
}

static const idc_drives_t sd_drives = {NULL, s_present, s_cylinders, s_load, s_save, s_position, s_eight_inch};

const idc_drives_t *sd_store_drives(void) {
    return &sd_drives;
}

/* ---- putting images in ----------------------------------------------------------------------------- */

/* Starts opening the image at path into slot d, for the drive with that letter: the checks, finishing or deleting
 * an interrupted save, opening the file and the first step of reading it (disk_image_open_begin). On failure *why
 * says why in a few words (for the menu), and the console has the details. */
static bool open_begin(sd_drive_t *d, char letter, const char *path, const config_t *c, const char **why) {
    d->letter = letter;
    d->present = false;
    disk_image_kind_t kind;
    if (strlen(path) >= sizeof d->path || !disk_image_kind_from_name(path, &kind)) {
        printf("SD: %c: %s isn't an IMD, HFE or IMG image\n", letter, path);
        *why = "not an IMD, HFE or IMG";
        return false;
    }
    snprintf(d->new_path, sizeof d->new_path, "%s%s", path, NEW_SUFFIX);
    FILINFO fi;
    bool have_new = exists(d->new_path, &fi);
    if (!exists(path, &fi)) {
        if (!have_new || f_rename(d->new_path, path) != FR_OK || !exists(path, &fi)) {
            printf("SD: %c: %s isn't on the card\n", letter, path);
            *why = "not on the card";
            return false;
        }
        printf("SD: %c: finished saving %s, interrupted when the power went\n", letter, path);
    } else if (have_new) {
        (void)f_unlink(d->new_path);
        printf("SD: %c: deleted %s, an unfinished save; the image is as it was before it\n", letter, d->new_path);
    }
    cache_forget(d);
    /* Opened for writing unless the file is read-only, so write-protect can change while it is in the drive
     * (sd_store_apply_write_protect); opening for writing writes nothing. */
    d->fat_read_only = (fi.fattrib & AM_RDO) != 0;
    bool read_only = c->write_protect || d->fat_read_only;
    if (f_open(&d->f, path, FA_READ | (d->fat_read_only ? 0 : FA_WRITE)) != FR_OK) {
        printf("SD: %c: can't open %s\n", letter, path);
        *why = "can't open it";
        return false;
    }
    strcpy(d->path, path);
    d->io = (disk_image_io_t){d, d_read, d_write, d_replace_begin, d_replace_sink, d_replace_commit, d_replace_abort};
    disk_status_t st =
        disk_image_open_begin(&d->img, kind, &d->io, (uint32_t)f_size(&d->f), read_only, cells, sizeof cells);
    if (st == DISK_ERR_FORMAT && kind == DISK_IMAGE_IMG) {
        unsigned long len = (unsigned long)f_size(&d->f);
        (void)f_close(&d->f);
        printf("SD: %c: %s is %lu bytes, not the size of an RM disc (docs/sd-card.md)\n", letter, path, len);
        *why = "not an RM disc's size";
        return false;
    }
    if (st != DISK_OK) {
        (void)f_close(&d->f);
        printf("SD: %c: %s isn't a usable image (%d)\n", letter, path, st);
        *why = "not a usable image";
        return false;
    }
    return true;
}

/* One more step of opening: a track record (disk_image_open_step). */
static bool open_step(sd_drive_t *d, bool *done, const char **why) {
    disk_status_t st = disk_image_open_step(&d->img, done);
    if (st == DISK_OK) return true;
    (void)f_close(&d->f);
    cache_forget(d);
    printf("SD: %c: %s isn't a usable image (%d)\n", d->letter, d->path, st);
    *why = "not a usable image";
    return false;
}

/* The image is open: it is in the drive, and the disc starts turning. */
static void open_finish(sd_drive_t *d) {
    d->present = true;
    d->index_us = time_us_64();
    printf("SD: %c: %s (%s, %u cylinders%s)\n", d->letter, d->path, disk_image_kind_name(d->img.kind),
           disk_image_cylinders(&d->img), d->img.read_only ? ", write-protected" : "");
}

/* The whole of it at once: at start-up, when nothing waits. */
static bool open_drive(unsigned n, const char *path, const config_t *c) {
    sd_drive_t *d = drives[n];
    const char *why;
    bool done = false;
    if (!open_begin(d, (char)('A' + n), path, c, &why)) return false;
    while (!done) {
        if (!open_step(d, &done, &why)) return false;
    }
    open_finish(d);
    return true;
}

/* The first image in the root, as FlashFloppy's native mode lists them (core/config.h). */
static bool first_listed_image(char path[CONFIG_PATH_MAX]) {
    DIR dir;
    FILINFO fi;
    bool found = false;
    if (f_opendir(&dir, "/") != FR_OK) return false;
    while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
        if ((fi.fattrib & AM_DIR) || !config_is_listed_image(fi.fname, fi.fattrib & AM_HID)) continue;
        if (strlen(fi.fname) >= CONFIG_PATH_MAX) continue;
        if (!found || config_compare_names(fi.fname, path) < 0) {
            strcpy(path, fi.fname);
            found = true;
        }
    }
    (void)f_closedir(&dir);
    return found;
}

/* The image named in IMAGE_x.CFG or INIT_x.CFG, as image-on-startup says; false for init or no name. */
static bool named_image(unsigned n, const config_t *c, char path[CONFIG_PATH_MAX]) {
    const char *stem = c->image_on_startup == CONFIG_STARTUP_LAST     ? "IMAGE"
                       : c->image_on_startup == CONFIG_STARTUP_STATIC ? "INIT"
                                                                      : NULL;
    if (!stem) return false;
    char name[16];
    snprintf(name, sizeof name, "%s_%c.CFG", stem, drives[n]->letter);
    size_t len;
    if (!read_text(name, &len)) return false;
    if (config_image_path(text, len, path, CONFIG_PATH_MAX)) return true;
    printf("SD: %s names no image\n", text_path);
    return false;
}

bool sd_store_startup_path(unsigned n, const config_t *c, char path[CONFIG_PATH_MAX]) {
    if (!mounted) return false;
    if (named_image(n, c, path)) {
        FILINFO fi;
        unsigned other = n ^ 1u;
        bool taken = drives[other]->present && config_compare_names(path, drives[other]->path) == 0;
        if (exists(path, &fi) && !taken) return true;
    }
    return n == 0 && first_listed_image(path); /* init: A gets the first image, B none */
}

void sd_store_insert_startup_images(const config_t *c) {
    char path[CONFIG_PATH_MAX];
    cfg = c;
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++) {
        drives[n] = &slots[n];
        drives[n]->letter = (char)('A' + n);
        drives[n]->present = false;
    }
    if (!mounted) return;
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++) {
        bool named = named_image(n, c, path);
        if (named && n == 1 && drives[0]->present && config_compare_names(path, drives[0]->path) == 0) {
            printf("SD: B: %s is already in A\n", path);
            continue;
        }
        if (named && open_drive(n, path, c)) continue;
        /* init, or the named image wouldn't go in: A gets the first image on the card, B none */
        if (n == 0 && first_listed_image(path)) (void)open_drive(n, path, c);
        if (!drives[n]->present) printf("SD: %c: empty\n", drives[n]->letter);
    }
}

/* ---- the card, its configuration and the ROM --------------------------------------------------------- */

static void warn(void *ctx, unsigned line, const char *why) {
    (void)ctx;
    printf("SD: %s line %u ignored: %s\n", text_path, line, why);
}

bool sd_store_mount(void) {
    /* The card is set up afresh (CMD0, ACMD41: as at power-up) at every mount, not just the first. After the PC has
     * had it over USB, the driver would otherwise carry on with the card as the PC's session left it, and every
     * one-sector write then took 118 ms instead of 1.9 ms: a save of a track 2.3 s instead of 0.13 s (issue #1,
     * 2026-11-28; why the card does that isn't known). A mount happens only at start-up and between commands. */
    sd_card_t *sd = sd_get_by_num(0);
    if (sd) sd->state.m_Status |= STA_NOINIT;
    FRESULT fr = f_mount(&fs, "", 1);
    if (fr != FR_OK) {
        printf("SD: no card, or it can't be read (FatFs %d)\n", fr);
        return false;
    }
    mounted = true;
    printf("SD: card mounted (%s)\n", fs.fs_type == FS_EXFAT ? "exFAT" : fs.fs_type == FS_FAT32 ? "FAT32" : "FAT");
    return true;
}

static void warn_saved(void *ctx, unsigned line, const char *why) {
    (void)ctx;
    printf("FLASH: saved settings, line %u ignored: %s\n", line, why);
}

void sd_store_read_config(config_t *c) {
    size_t len = 0, rec_len = 0;
    if (mounted && read_text("RMFE.CFG", &len)) {
        printf("SD: reading %s\n", text_path);
    } else {
        len = 0;
    }
    const uint8_t *rec = flash_store_bytes(&rec_len);
    flash_in_use = saved_config_load(c, rec, rec_len, text, len, &flash_saved, warn, warn_saved, NULL);
    if (flash_in_use) printf("FLASH: the settings come from the flash; only idc-rom from RMFE.CFG\n");
}

bool sd_store_settings_from_flash(void) {
    return flash_in_use;
}

bool sd_store_save_flash(const config_t *c, bool in_use, const char **why) {
    static uint8_t rec[SAVED_CONFIG_MAX]; /* not on the 4 KB stack */
    size_t len = 0;
    if (!saved_config_encode(c, in_use, rec, sizeof rec, &len)) {
        *why = "too big for the flash"; /* can't happen: SAVED_CONFIG_MAX has room for every option */
        return false;
    }
    if (!flash_store_write(rec, len)) {
        *why = "can't write the flash";
        return false;
    }
    flash_saved = true;
    flash_in_use = in_use;
    printf("FLASH: settings saved%s\n", in_use ? ", and in use" : "");
    return true;
}

bool sd_store_clear_flash(const char **why) {
    if (!flash_store_erase()) {
        *why = "can't erase the flash";
        return false;
    }
    flash_saved = false;
    flash_in_use = false;
    printf("FLASH: settings cleared\n");
    return true;
}

static bool rom_ok(const char *path, uint8_t *rom, size_t *len) {
    const uint8_t *blk;
    size_t blen;
    return read_file(path, rom, SD_STORE_ROM_MAX, len) && idc_find_boot_block(rom, *len, &blk, &blen);
}

static bool is_rom_name(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot && name[0] != '.' && strcasecmp(dot, ".rom") == 0;
}

/* Why the named IDC ROM can't be used, for the console. */
static const char *rom_problem(const char *path, uint8_t *rom, size_t *len) {
    FILINFO fi;
    if (!exists(path, &fi) || (fi.fattrib & AM_DIR)) return "isn't on the card";
    if (fi.fsize > SD_STORE_ROM_MAX) return "is too big for an IDC ROM";
    if (!read_file(path, rom, SD_STORE_ROM_MAX, len)) return "can't be read";
    return "isn't an IDC ROM with a boot block";
}

bool sd_store_read_rom(const config_t *c, uint8_t rom[SD_STORE_ROM_MAX], size_t *len) {
    if (!mounted) return false;
    if (rom_ok(c->idc_rom, rom, len)) {
        printf("SD: IDC ROM %s\n", c->idc_rom);
        return true;
    }
    printf("SD: %s %s; looking for another\n", c->idc_rom, rom_problem(c->idc_rom, rom, len));
    char best[CONFIG_PATH_MAX] = "";
    DIR dir;
    FILINFO fi;
    if (f_opendir(&dir, "/") == FR_OK) {
        while (f_readdir(&dir, &fi) == FR_OK && fi.fname[0]) {
            if ((fi.fattrib & AM_DIR) || !is_rom_name(fi.fname) || strlen(fi.fname) >= sizeof best) continue;
            if ((!best[0] || config_compare_names(fi.fname, best) < 0) && rom_ok(fi.fname, rom, len)) {
                strcpy(best, fi.fname);
            }
        }
        (void)f_closedir(&dir);
    }
    if (best[0] && rom_ok(best, rom, len)) {
        printf("SD: IDC ROM %s\n", best);
        return true;
    }
    printf("SD: no IDC ROM: command FF (the boot block) will be answered as unknown\n");
    return false;
}

/* ---- the menu's work, a step at a time (core/ui.h requests; sd_store.h) ----------------------------------------- */

static DIR list_dir;
static bool listing;

bool sd_store_list_begin(const char *folder) {
    if (listing) (void)f_closedir(&list_dir);
    listing = false;
    if (!mounted) return false;
    char path[CONFIG_PATH_MAX + 1];
    snprintf(path, sizeof path, "/%s", folder);
    FRESULT fr = f_opendir(&list_dir, path);
    if (fr != FR_OK) {
        printf("SD: can't list %s (FatFs %d)\n", path, fr);
        return false;
    }
    listing = true;
    return true;
}

sd_step_t sd_store_list_step(dirlist_t *l) {
    if (!listing) return SD_STEP_FAILED;
    FILINFO fi;
    FRESULT fr = f_readdir(&list_dir, &fi);
    if (fr != FR_OK || !fi.fname[0]) {
        (void)f_closedir(&list_dir);
        listing = false;
        if (fr != FR_OK) printf("SD: listing a folder failed (FatFs %d)\n", fr);
        return fr == FR_OK ? SD_STEP_DONE : SD_STEP_FAILED;
    }
    if (dirlist_add(l, fi.fname, (fi.fattrib & AM_DIR) != 0, (fi.fattrib & AM_HID) != 0)) {
        dirlist_set_protected(l, l->count - 1u, !(fi.fattrib & AM_DIR) && (fi.fattrib & AM_RDO));
    }
    return SD_STEP_MORE;
}

bool sd_store_insert_begin(unsigned drive, const char *path, const char **why) {
    if (!mounted || !cfg) {
        *why = "no SD card";
        return false;
    }
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++) {
        if (n != drive && drives[n]->present && config_compare_names(drives[n]->path, path) == 0) {
            *why = "it is in the other drive"; /* docs/sd-card.md: the same image can't be in both */
            return false;
        }
    }
    /* the free slot: the one neither drive uses */
    opening = NULL;
    for (unsigned k = 0; k < IDC_PHYS_DRIVES + 1u && !opening; k++) {
        if (&slots[k] != drives[0] && &slots[k] != drives[1]) opening = &slots[k];
    }
    opening_for = drive;
    if (!open_begin(opening, (char)('A' + drive), path, cfg, why)) {
        opening = NULL;
        return false;
    }
    return true;
}

sd_step_t sd_store_insert_step(const char **why) {
    if (!opening) return SD_STEP_FAILED;
    bool done = false;
    if (!open_step(opening, &done, why)) {
        opening = NULL;
        return SD_STEP_FAILED;
    }
    return done ? SD_STEP_DONE : SD_STEP_MORE;
}

/* ---- a blank disc (core/disk_blank.h) --------------------------------------------------------------------------- */

#define BLANK_NUMBER_MAX  999u /* BLANK001.IMD .. BLANK999.IMD */
#define BLANK_CYLS_A_STEP 8u   /* under 1 KB a step: a few milliseconds of the card */

static FIL blank_f;
static bool blank_open;    /* blank_f is open */
static bool blank_ours;    /* blank_path is a file this made, not yet finished: deleted if it can't be */
static bool blank_started; /* between sd_store_blank_begin and done or failed */
static disk_blank_format_t blank_format;
static char blank_folder[CONFIG_PATH_MAX], blank_path[CONFIG_PATH_MAX];
static unsigned blank_number, blank_cyl;

/* Stops making it: an unfinished file is deleted, so no half disc is left to be chosen. */
static void blank_abandon(void) {
    if (blank_open) (void)f_close(&blank_f);
    if (blank_ours) {
        if (f_unlink(blank_path) == FR_OK) {
            printf("SD: deleted %s, unfinished\n", blank_path);
        } else {
            printf("SD: %s is unfinished, and couldn't be deleted: delete it on a PC\n", blank_path);
        }
    }
    blank_open = blank_ours = blank_started = false;
}

static sd_step_t blank_failed(const char *why_now, const char **why) {
    blank_abandon();
    *why = why_now;
    return SD_STEP_FAILED;
}

bool sd_store_blank_begin(const char *folder, disk_blank_format_t f, const char **why) {
    blank_abandon();
    if (!mounted) {
        *why = "no SD card";
        return false;
    }
    if ((unsigned)f >= DISK_BLANK_FORMATS || strlen(folder) >= sizeof blank_folder) {
        *why = "can't make that";
        return false;
    }
    strcpy(blank_folder, folder);
    blank_format = f;
    blank_number = 1;
    blank_cyl = 0;
    blank_started = true;
    return true;
}

sd_step_t sd_store_blank_step(char path[CONFIG_PATH_MAX], const char **why) {
    static uint8_t buf[BLANK_CYLS_A_STEP * DISK_BLANK_CYLINDER_MAX];
    if (!blank_started) return blank_failed("can't make it", why);
    if (!mounted) return blank_failed("no SD card", why);
    UINT put = 0;
    size_t len = 0;
    if (!blank_open) { /* a name: one try a step, the first number free */
        char name[16];
        snprintf(name, sizeof name, "BLANK%03u.IMD", blank_number);
        if (!dirlist_path_join(blank_path, sizeof blank_path, blank_folder, name)) {
            return blank_failed("path too long", why);
        }
        FRESULT fr = f_open(&blank_f, blank_path, FA_CREATE_NEW | FA_WRITE);
        if (fr == FR_EXIST || fr == FR_LOCKED) { /* FR_LOCKED: it is open, in a drive (FF_FS_LOCK) */
            if (++blank_number > BLANK_NUMBER_MAX) return blank_failed("no BLANKnnn.IMD name free", why);
            return SD_STEP_MORE;
        }
        if (fr != FR_OK) {
            printf("SD: can't make %s (FatFs %d)\n", blank_path, fr);
            return blank_failed("can't write the card", why);
        }
        blank_open = blank_ours = true;
        if (disk_blank_header(buf, sizeof buf, &len) != DISK_OK || f_write(&blank_f, buf, (UINT)len, &put) != FR_OK ||
            put != len) {
            printf("SD: writing %s failed\n", blank_path);
            return blank_failed("can't write the card", why);
        }
        return SD_STEP_MORE;
    }
    unsigned cylinders = disk_blank_cylinders(blank_format);
    if (blank_cyl < cylinders) {
        size_t used = 0;
        for (unsigned k = 0; k < BLANK_CYLS_A_STEP && blank_cyl < cylinders; k++, blank_cyl++) {
            if (disk_blank_cylinder(blank_format, blank_cyl, buf + used, sizeof buf - used, &len) != DISK_OK) {
                return blank_failed("can't make it", why); /* buf is sized for it: can't happen */
            }
            used += len;
        }
        if (f_write(&blank_f, buf, (UINT)used, &put) != FR_OK || put != used) {
            printf("SD: writing %s failed (the card full?)\n", blank_path);
            return blank_failed("can't write the card", why);
        }
        return SD_STEP_MORE;
    }
    blank_open = false;
    if (f_close(&blank_f) != FR_OK) {
        printf("SD: writing %s failed\n", blank_path);
        return blank_failed("can't write the card", why);
    }
    blank_ours = blank_started = false;
    strcpy(path, blank_path);
    printf("SD: made %s, a blank %s disc\n", blank_path, disk_blank_label(blank_format));
    return SD_STEP_DONE;
}

/* Takes a drive's image out: its file closed, the drive empty. */
static void take_out(unsigned drive) {
    sd_drive_t *d = drives[drive];
    if (!d->present) return;
    cache_forget(d);
    if (f_close(&d->f) != FR_OK) printf("SD: %c: closing %s failed\n", d->letter, d->path);
    d->present = false;
    printf("SD: %c: %s taken out\n", d->letter, d->path);
}

void sd_store_insert_commit(void) {
    if (!opening) return;
    unsigned drive = opening_for;
    take_out(drive);
    drives[drive] = opening;
    opening = NULL;
    open_finish(drives[drive]);
}

void sd_store_apply_write_protect(void) {
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++) {
        sd_drive_t *d = drives[n];
        if (d && d->present) d->img.read_only = cfg->write_protect || d->fat_read_only;
    }
}

unsigned sd_store_drive_of(const char *path) {
    unsigned n = 0;
    while (n < IDC_PHYS_DRIVES && !(drives[n]->present && config_compare_names(drives[n]->path, path) == 0))
        n++;
    return n;
}

bool sd_store_protect(const char *path, bool on, const char **why) {
    if (!mounted) {
        *why = "no SD card";
        return false;
    }
    FRESULT fr = f_chmod(path, on ? AM_RDO : 0, AM_RDO);
    if (fr != FR_OK) {
        printf("SD: can't change %s's read-only attribute (FatFs %d)\n", path, fr);
        *why = fr == FR_NO_FILE || fr == FR_NO_PATH ? "not on the card" : "can't write the card";
        return false;
    }
    printf("SD: %s %s\n", path, on ? "write-protected" : "unprotected");
    unsigned n = sd_store_drive_of(path);
    if (n == IDC_PHYS_DRIVES) return true;
    sd_drive_t *d = drives[n];
    d->fat_read_only = on;
    /* Protected, it can stay open for writing: nothing writes to it. Unprotected, it may be open only for reading
     * (open_begin), so open it again. */
    uint32_t len;
    if (!on && (f_close(&d->f) != FR_OK || !reopen(d, &len))) {
        printf("SD: %c: can't open %s again: the drive is empty\n", d->letter, path);
        cache_forget(d);
        d->present = false;
        *why = "can't open it again";
        return false;
    }
    sd_store_apply_write_protect();
    return true;
}

void sd_store_eject(unsigned drive) {
    take_out(drive);
    printf("SD: %c: empty\n", drives[drive]->letter);
}

bool sd_store_save_choice(unsigned drive) {
    if (!mounted) return false;
    char name[CFG_PATH_MAX];
    snprintf(name, sizeof name, "IMAGE_%c.CFG", (char)('A' + drive));
    FIL f;
    if (f_open(&f, name, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
        printf("SD: can't write %s\n", name);
        return false;
    }
    const sd_drive_t *d = drives[drive];
    UINT put = 0;
    bool ok = true;
    if (d->present) {
        size_t n = strlen(d->path);
        ok = f_write(&f, d->path, (UINT)n, &put) == FR_OK && put == n && f_write(&f, "\n", 1, &put) == FR_OK;
    }
    ok = f_close(&f) == FR_OK && ok;
    if (!ok) printf("SD: writing %s failed\n", name);
    return ok;
}

bool sd_store_save_option(const char *key, const char *value, const char **why) {
    static char out[TEXT_MAX]; /* no bigger than read_text reads */
    if (!mounted) {
        *why = "no SD card";
        return false;
    }
    char found[CFG_PATH_MAX];
    const char *path = "RMFE.CFG"; /* written in the root, whichever copy it starts from (find_cfg) */
    FILINFO fi;
    size_t len = 0, out_len = 0;
    if (find_cfg(path, found, &fi)) {
        if (fi.fsize > TEXT_MAX) { /* only its start is read: rewriting it would lose the rest */
            printf("SD: %s is over %u bytes: not changed\n", found, TEXT_MAX);
            *why = "RMFE.CFG is too big";
            return false;
        }
        if (!read_text("RMFE.CFG", &len)) {
            *why = "can't read RMFE.CFG";
            return false;
        }
    }
    if (!config_set_line(text, len, key, value, out, sizeof out, &out_len)) {
        printf("SD: %s would be over %u bytes: not changed\n", path, TEXT_MAX);
        *why = "RMFE.CFG is too big";
        return false;
    }
    FIL f;
    UINT put = 0;
    bool ok = f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE) == FR_OK;
    if (ok) {
        ok = f_write(&f, out, (UINT)out_len, &put) == FR_OK && put == out_len;
        ok = f_close(&f) == FR_OK && ok;
    }
    if (!ok) {
        printf("SD: writing %s failed\n", path);
        *why = "can't write RMFE.CFG";
        return false;
    }
    printf("SD: %s: %s = %s\n", path, key, value);
    return true;
}

void sd_store_unit(ui_unit_t *u) {
    memset(u, 0, sizeof *u);
    u->card = mounted;
    u->flash_saved = flash_saved;
    u->from_flash = flash_in_use;
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++) {
        const sd_drive_t *d = drives[n];
        ui_drive_t *out = &u->drive[n];
        if (!d || !d->present) continue;
        out->present = true;
        out->read_only = d->img.read_only;
        out->kind = d->img.kind;
        out->cylinders = disk_image_cylinders(&d->img);
        strcpy(out->path, d->path);
    }
}

/* ---- the card coming and going (sd_store.h) ------------------------------------------------------------------- */

bool sd_store_mounted(void) {
    return mounted;
}

bool sd_store_card_responds(void) {
    sd_card_t *sd = sd_get_by_num(0);
    return sd && sd->sd_test_com(sd);
}

void sd_store_release(void) {
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++)
        take_out(n);
    if (listing) (void)f_closedir(&list_dir);
    listing = false;
    opening = NULL;
    blank_abandon();
    (void)f_unmount("");
    mounted = false;
    printf("SD: the card is let go: both drives are empty\n");
}

void sd_store_card_gone(void) {
    for (unsigned n = 0; n < IDC_PHYS_DRIVES; n++) {
        cache_forget(drives[n]);
        drives[n]->present = false; /* its file went with the card: nothing to close */
    }
    listing = false;
    opening = NULL;
    blank_open = blank_ours = blank_started = false; /* its file went with the card: nothing to close or delete */
    (void)f_unmount("");
    mounted = false;
    printf("SD: the card has gone: both drives are empty\n");
}

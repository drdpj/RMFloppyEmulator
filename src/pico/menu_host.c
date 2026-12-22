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

/* Core 0's half of the menu: see menu_host.h. */
#include "pico/menu_host.h"

#include "core/disk_blank.h"
#include "core/saved_config.h"
#include "core/usb_share.h"
#include "pico/flash_store.h"
#include "pico/fw_update.h"
#include "pico/mailbox.h"
#include "pico/sd_store.h"
#include "pico/usb_disk.h"
#include "pico/usb_serial.h"

#include <stdio.h>
#include <string.h>

#include "pico/time.h"

typedef enum {
    HOST_WAITING, /* for a request */
    HOST_LISTING,
    HOST_MAKING, /* a blank disc (UI_REQ_NEW), then opened as an insert */
    HOST_OPENING,
    HOST_SAVING,      /* IMAGE_x.CFG, after a change */
    HOST_REINSERTING, /* a card has come back: putting the start-up images back, drive by drive */
    HOST_UPDATING,    /* installing a firmware update (UI_REQ_FIRMWARE, pico/fw_update.h) */
} host_state_t;

#define CARD_CHECK_US 2000000u

/* All of it core 0's alone. */
static idc_t *unit;
static bool rom_found;
static volatile bool between_commands; /* written by idc's idle hook, read by menu_host_poll: both core 0 */
static host_state_t state;
static ui_request_t cur;
static volatile uint32_t longest_us; /* written by core 0; core 1 reads it for its report */
static config_t *settings;
static bool (*card_back_fn)(void);
static void (*apply_fn)(void);
static usb_share_t share;
static uint64_t next_check_us;
static bool reinserting; /* the insert under way puts a start-up image back: no request to answer */
static unsigned reinsert_next;

static void post_unit(void) {
    static ui_unit_t u; /* 900 bytes: not on the 4 KB stack */
    sd_store_unit(&u);
    u.rom = rom_found;
    u.usb = share.lent;
    u.config = *settings;
    u.fw_slots = fw_update_slots();
    fw_image_info_t fw;
    const char *fw_path = NULL;
    if (sd_store_mounted() && !share.lent && fw_update_found(&fw, &fw_path)) strcpy(u.fw_version, fw.version);
    mailbox_post_unit(&u);
}

/* usb-storage and usb-serial are as the settings say: the device is on the bus while either is on, so ejecting the
 * card or turning usb-storage off leaves the serial port as it was. */
static void follow_usb_setting(void) {
    usb_share_set_enabled(&share, settings->usb_storage);
    if (!share.lent) usb_disk_set_connected(settings->usb_storage || settings->usb_serial);
}

void menu_host_init(idc_t *idc, bool rom, config_t *c, bool (*card_back)(void), void (*apply)(void)) {
    unit = idc;
    rom_found = rom;
    settings = c;
    card_back_fn = card_back;
    apply_fn = apply;
    next_check_us = time_us_64() + CARD_CHECK_US;
    state = HOST_WAITING;
    usb_share_init(&share, c->usb_storage);
    follow_usb_setting();
    post_unit();
}

void menu_host_idle(void *ctx, bool idle) {
    (void)ctx;
    between_commands = idle;
}

/* The drive's disc is changing: what is cached for the old one goes to it first (idc_change_disc). False if that
 * failed, which the console reports and most callers can do nothing about: the change goes on. */
static bool change_disc(unsigned drive) {
    uint8_t st = idc_change_disc(unit, drive);
    if (st != IDC_STATUS_OK) {
        printf("SD: %c: writing back to the old image failed (%02X): that change is lost, as 08 would report\n",
               'A' + (int)drive, st);
    }
    return st == IDC_STATUS_OK;
}

static void finish(bool ok, const char *message) {
    state = HOST_WAITING;
    mailbox_post_done(ok, message);
}

/* Putting the start-up images back after a card came back: the next drive's, or done. */
static void reinsert_step(void) {
    const char *why = NULL;
    while (reinsert_next < IDC_PHYS_DRIVES) {
        unsigned d = reinsert_next++;
        if (sd_store_startup_path(d, settings, cur.path) && sd_store_insert_begin(d, cur.path, &why)) {
            cur.drive = d;
            reinserting = true;
            state = HOST_OPENING;
            return;
        }
    }
    reinserting = false;
    state = HOST_WAITING;
    post_unit();
}

/* A card is mounted again (it came back, or the PC gave it back): the settings and ROM were read afresh by
 * card_back; put the start-up images back, a step at a time. */
static void card_is_back(void) {
    follow_usb_setting();
    if (!sd_store_mounted()) return;
    reinsert_next = 0;
    state = HOST_REINSERTING;
}

/* ---- the card on USB (core/usb_share.h) ------------------------------------------------------------------------ */

static void lend(void) {
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++)
        (void)change_disc(d); /* what the 480Z wrote goes to the card first */
    sd_store_release();
    usb_disk_lend(true);
    printf("USB: the card is the PC's until it ejects it\n");
    post_unit();
}

static void take_back(void) {
    usb_disk_lend(false);
    printf("USB: the card is the unit's again\n");
    rom_found = card_back_fn && card_back_fn();
    card_is_back();
    post_unit();
}

/* Lends or takes back the card if it is time. Only between requests. */
static void share_step(void) {
    usb_share_input_t in = {
        .host = usb_disk_host(),
        .connected = usb_disk_connections(),
        .eject = usb_disk_take_eject(),
        .ready = sd_store_mounted(),
    };
    switch (usb_share_step(&share, &in)) {
        case USB_SHARE_NOTHING:
            return;
        case USB_SHARE_LEND:
            lend();
            return;
        case USB_SHARE_TAKE_BACK:
            take_back();
            return;
    }
}

/* ---- the settings menu (UI_REQ_SET) ------------------------------------------------------------------------------ */

/* Sets the option, applies it at once, and writes it into RMFE.CFG (or the flash, when the settings come from there).
 * While the PC has the card only usb-storage can change: turning it off takes the card back first, which reads RMFE.CFG
 * again, so the option is set after that. */
static void set_option(void) {
    static char message[MAILBOX_MESSAGE_MAX];
    config_item_t item = cur.item;
    if ((unsigned)item >= CONFIG_ITEM_COUNT || cur.choice >= config_item_choices(item)) {
        finish(false, "no such setting");
        return;
    }
    if (share.lent && item != CONFIG_ITEM_USB_STORAGE) {
        finish(false, "the card is on USB");
        return;
    }
    config_item_set(settings, item, cur.choice);
    if (item == CONFIG_ITEM_USB_STORAGE) {
        usb_share_set_enabled(&share, settings->usb_storage);
        if (share.lent && !settings->usb_storage) {
            share_step(); /* takes it back */
            config_item_set(settings, item, cur.choice);
        }
        follow_usb_setting();
    }
    if (item == CONFIG_ITEM_WRITE_PROTECT) {
        for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++)
            (void)change_disc(d); /* what was written under the old setting goes first */
        sd_store_apply_write_protect();
    }
    if (item == CONFIG_ITEM_DRIVE_A || item == CONFIG_ITEM_DRIVE_B) {
        (void)change_disc(item == CONFIG_ITEM_DRIVE_A ? 0u : 1u); /* the cached track was found with the old type */
    }
    if (apply_fn) apply_fn();
    const char *why = NULL;
    bool saved = sd_store_settings_from_flash()
                     ? sd_store_save_flash(settings, true, &why)
                     : sd_store_save_option(config_item_key(item), config_item_value(settings, item, cur.choice), &why);
    post_unit();
    bool reinserting_after = state == HOST_REINSERTING;
    snprintf(message, sizeof message, "Not saved: %s", why ? why : "?");
    finish(saved, saved ? NULL : message); /* set all the same, until the next start */
    if (reinserting_after) state = HOST_REINSERTING;
}

/* ---- write-protecting an image (UI_REQ_PROTECT) ------------------------------------------------------------------ */

/* What the 480Z wrote goes to the image first. If that fails the image isn't protected: the 480Z may yet write it
 * again. Unprotecting goes on regardless: a protected disc's writes were never going to be kept. */
static void protect(void) {
    const char *why = NULL;
    bool on = cur.choice != 0;
    if (share.lent || !sd_store_mounted()) {
        finish(false, "no SD card");
        return;
    }
    unsigned drive = sd_store_drive_of(cur.path);
    if (drive < IDC_PHYS_DRIVES && !change_disc(drive) && on) {
        finish(false, "Not protected: a save failed");
        return;
    }
    bool ok = sd_store_protect(cur.path, on, &why);
    post_unit();
    finish(ok, ok ? NULL : why);
}

/* ---- the settings in the Pico's flash (UI_REQ_FLASH, core/saved_config.h) ------------------------------------- */

/* The settings have been read again, from another source: apply them all, as set_option does each. Drive types and
 * write-protect may have changed, so what the drives have cached goes first. */
static void apply_all(void) {
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++)
        (void)change_disc(d);
    sd_store_apply_write_protect();
    if (apply_fn) apply_fn();
    follow_usb_setting();
}

/* The settings saved in the flash, over the defaults, into c: false if there are none. */
static bool saved_settings(config_t *c) {
    bool in_use = false;
    size_t len = 0;
    const uint8_t *rec = flash_store_bytes(&len);
    config_defaults(c);
    return saved_config_decode(rec, len, c, &in_use, NULL, NULL);
}

/* Not while the PC has the card (the menu refuses it too): RMFE.CFG may have to be read again. */
static void flash_op(void) {
    const char *why = NULL;
    bool ok = false, reread = false;
    if (share.lent) {
        finish(false, "the card is on USB");
        return;
    }
    static config_t saved_now; /* not on the 4 KB stack */
    switch (cur.flash_op) {
        case UI_FLASH_USE_CARD:
        case UI_FLASH_USE_FLASH:
            /* only the flag changes; with nothing saved, the settings in force are saved */
            ok = sd_store_save_flash(saved_settings(&saved_now) ? &saved_now : settings,
                                     cur.flash_op == UI_FLASH_USE_FLASH, &why);
            reread = ok;
            break;
        case UI_FLASH_SAVE:
            ok = sd_store_save_flash(settings, sd_store_settings_from_flash(), &why);
            break;
        case UI_FLASH_CLEAR: {
            bool was_in_use = sd_store_settings_from_flash();
            ok = sd_store_clear_flash(&why);
            reread = ok && was_in_use; /* otherwise those in force are RMFE.CFG's already */
            break;
        }
    }
    if (reread) {
        sd_store_read_config(settings);
        apply_all();
    }
    post_unit();
    finish(ok, ok ? NULL : why);
}

/* ---- the card coming and going ----------------------------------------------------------------------------------- */

/* Is the card still there, or back? Only between requests, and not while the PC has it. */
static void check_card(void) {
    if (sd_store_mounted()) {
        if (sd_store_card_responds()) return;
        sd_store_card_gone(); /* first: so writing back the caches fails at once, not after the card's timeouts */
        fw_update_forget();
        for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++)
            (void)change_disc(d);
        post_unit();
    } else if (sd_store_card_responds()) {
        rom_found = card_back_fn && card_back_fn();
        if (!sd_store_mounted()) return;
        card_is_back();
        post_unit();
    }
}

/* ---- the firmware update (UI_REQ_FIRMWARE, pico/fw_update.h) ---------------------------------------------------- */

/* The update the menu showed, if the card still has it. */
static void begin_update(void) {
    fw_image_info_t fw;
    const char *path = NULL, *why = NULL;
    if (share.lent || !sd_store_mounted()) {
        finish(false, "the card is away");
    } else if (!fw_update_found(&fw, &path) || strcmp(fw.version, cur.path) != 0) {
        finish(false, "the card has changed");
    } else if (!fw_update_begin(path, &why)) {
        finish(false, why);
    } else {
        state = HOST_UPDATING;
    }
}

/* The new firmware is in its slot: write back what the drives hold, as for a change of disc, and restart into it.
 * The 480Z sees the unit go, as if switched off, for a few seconds. */
static void restart(void) {
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++)
        (void)change_disc(d);
    sd_store_release();
    mailbox_post_done(true, NULL); /* "Restarting..." */
    sleep_ms(300);                 /* for core 1 to show it */
    fw_update_restart();
}

static void step(void) {
    const char *why = NULL;
    switch (state) {
        case HOST_WAITING:
            share_step();
            if (state != HOST_WAITING) return; /* the PC gave the card back: putting the images back */
            if (!share.lent && time_us_64() >= next_check_us) {
                next_check_us = time_us_64() + CARD_CHECK_US;
                check_card();
                return;
            }
            if (!mailbox_take_request(&cur)) return;
            switch (cur.kind) {
                case UI_REQ_LIST:
                    dirlist_clear(mailbox_list());
                    if (sd_store_list_begin(cur.path)) {
                        state = HOST_LISTING;
                    } else {
                        finish(false, "can't read the card");
                    }
                    return;
                case UI_REQ_INSERT:
                    if (sd_store_insert_begin(cur.drive, cur.path, &why)) {
                        state = HOST_OPENING;
                    } else {
                        finish(false, why);
                    }
                    return;
                case UI_REQ_NEW:
                    if (cur.choice < DISK_BLANK_FORMATS &&
                        sd_store_blank_begin(cur.path, (disk_blank_format_t)cur.choice, &why)) {
                        state = HOST_MAKING;
                    } else {
                        finish(false, why ? why : "can't make that");
                    }
                    return;
                case UI_REQ_EJECT:
                    (void)change_disc(cur.drive);
                    sd_store_eject(cur.drive);
                    post_unit();
                    state = HOST_SAVING;
                    return;
                case UI_REQ_SET:
                    set_option();
                    return;
                case UI_REQ_FLASH:
                    flash_op();
                    return;
                case UI_REQ_PROTECT:
                    protect();
                    return;
                case UI_REQ_FIRMWARE:
                    begin_update();
                    return;
            }
            return;
        case HOST_UPDATING:
            switch (fw_update_step(&why)) {
                case SD_STEP_MORE:
                    return;
                case SD_STEP_FAILED:
                    finish(false, why);
                    return;
                case SD_STEP_DONE:
                    restart();
                    return;
            }
            return;
        case HOST_LISTING:
            switch (sd_store_list_step(mailbox_list())) {
                case SD_STEP_MORE:
                    return;
                case SD_STEP_DONE:
                    finish(true, NULL);
                    return;
                case SD_STEP_FAILED:
                    finish(false, "can't read the folder");
                    return;
            }
            return;
        case HOST_MAKING:
            switch (sd_store_blank_step(cur.path, &why)) {
                case SD_STEP_MORE:
                    return;
                case SD_STEP_FAILED:
                    finish(false, why);
                    return;
                case SD_STEP_DONE: /* into the drive, as UI_REQ_INSERT */
                    if (sd_store_insert_begin(cur.drive, cur.path, &why)) {
                        state = HOST_OPENING;
                    } else {
                        finish(false, why);
                    }
                    return;
            }
            return;
        case HOST_OPENING:
            switch (sd_store_insert_step(&why)) {
                case SD_STEP_MORE:
                    return;
                case SD_STEP_FAILED:
                    if (reinserting) {
                        state = HOST_REINSERTING;
                    } else {
                        finish(false, why);
                    }
                    return;
                case SD_STEP_DONE:
                    (void)change_disc(cur.drive);
                    sd_store_insert_commit();
                    post_unit();
                    state = reinserting ? HOST_REINSERTING : HOST_SAVING;
                    return;
            }
            return;
        case HOST_REINSERTING:
            reinsert_step();
            return;
        case HOST_SAVING:
            /* the change is made whether or not it can be remembered */
            if (!sd_store_save_choice(cur.drive)) printf("SD: the choice won't be remembered at the next start\n");
            finish(true, NULL);
            return;
    }
}

void menu_host_poll(void) {
    if (!between_commands) return;
    uint64_t t0 = time_us_64();
    usb_disk_poll();
    usb_serial_poll();
    step();
    uint32_t took = (uint32_t)(time_us_64() - t0);
    if (took > longest_us) longest_us = took;
}

void menu_host_poll_usb(void) {
    usb_disk_poll(); /* as the aux port's own waits do in the middle of a command (pico/usb_serial.c) */
    usb_serial_poll();
}

uint32_t menu_host_longest_step_us(void) {
    return longest_us;
}

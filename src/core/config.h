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
 * The SD card's configuration files, after FlashFloppy's (Keir Fraser, https://github.com/keirf/flashfloppy/wiki):
 * our RMFE.CFG is its FF.CFG, and IMAGE_A.CFG and INIT_A.CFG are its files of the same names, with a B pair for our
 * second drive. Option names and values are FlashFloppy's where it has the same option; there is only one system
 * to serve, so there are far fewer. docs/sd-card.md is the user's description.
 *
 * RMFE.CFG lives in the card's root, and so do the IMAGE and INIT files (one only in RMFE/, where firmware up to
 * 1.6.1 kept them when that folder existed, is still read: src/pico/sd_store.c). Lines are "key = value"; blank lines
 * and lines starting with # are ignored; keys and keywords are case-insensitive, and a value may be in double quotes.
 * An unknown key or a bad value is reported (by line) and ignored, leaving the default.
 *
 *   image-on-startup = last | static | init   (default last)
 *       last: the image named in IMAGE_A.CFG (IMAGE_B.CFG for B), the last one chosen; static: the one in
 *       INIT_A.CFG (INIT_B.CFG); init: the first image in the root. A missing or empty file, or a missing image,
 *       falls back to init. For drive B, init is an empty drive.
 *   write-protect = yes | no                  (default no)
 *       yes: every image is write-protected; no: an image is write-protected if it has the FAT read-only attribute.
 *   drive-a = auto | 40 | 80 | 8in, drive-b = ...   (default auto)
 *       The drive's type, which the IDC found by stepping the head (core/idc.h, idc_drive_type_t). auto: 8-inch
 *       for an 8-inch image, else 80-track for an image of 43 cylinders or more.
 *   idc-rom = <path>                          (default IDC.ROM)
 *       The IDC ROM image the boot block (command FF) comes from (docs/hardware.md).
 *   rotary = full | half | quarter [,reverse] (default full)
 *       The knob, as FlashFloppy's option of the same name: one step per full quadrature cycle (an EC11 with as
 *       many detents as pulses), per half cycle, or per quarter cycle (core/rotary.h). ",reverse" turns the other
 *       way round, for an encoder wired or built the other way.
 *   show-commands = yes | no                  (default no)
 *   show-discs = yes | no                     (default yes)
 *       yes: a TFT's home screen has a picture of each drive's disc, turning while the drive is used (core/disc_pic.h).
 *       yes: the display also shows each command as the unit serves it (core/ui.h).
 *   fast-baud = 125000 | 62500                (default 125000)
 *       The rate the link goes fast to (command 00). 125000 is the IDC's; the 480Z takes the rate from the unit's
 *       reply (core/link.h), so 62500 works too, for an RS-232 interface that can't drive the 480Z at 125000.
 *   boot-baud = 125000 | 62500                (default 125000)
 *       The same, for the 480Z's ROS loading the boot block (core/link.h, link_set_boot_baud). 125000 is the
 *       IDC's; the block goes paced, two bytes per DTR pulse (link_set_paced). 62500 is a fallback.
 *   display-type = auto | tft | oled-128x64 | oled-128x32, each optionally with -rotate (default auto)
 *       -rotate turns the picture round 180 degrees. FlashFloppy's option has it for an OLED; auto-rotate and
 *       tft-rotate are ours: auto-rotate turns whichever display is found.
 *   usb-storage = yes | no                    (default no; ours, FlashFloppy has none)
 *       yes: a PC on the Pico's USB socket gets the card as a USB drive, taking it from the 480Z until the PC
 *       ejects it (core/usb_share.h).
 *   usb-serial = yes | no                     (default yes; ours)
 *       yes: the Pico's USB socket is also a serial port, carrying the unit's aux port (core/aux_port.h) to a PC.
 *       The USB device is on the bus while either this or usb-storage is on. Not in the settings menu, which is full.
 *
 * The settings menu (core/ui.h) changes the options that are a choice from a list (config_item_t), and writes each
 * change into RMFE.CFG (config_set_line), keeping the rest of the file as it was; or, when the settings come from
 * the Pico's flash, into the flash (core/saved_config.h).
 *
 * The images listed (for init, and later the display) are as in FlashFloppy's native mode: .imd, .hfe and .img files,
 * leaving out names starting with "." and hidden files, sorted by name ignoring case.
 */
#ifndef RMFE_CORE_CONFIG_H
#define RMFE_CORE_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/idc.h"
#include "core/link.h"

#define CONFIG_PATH_MAX 256u /* a path from the card's root, with its terminating NUL */

typedef enum {
    CONFIG_STARTUP_LAST = 0,
    CONFIG_STARTUP_STATIC,
    CONFIG_STARTUP_INIT,
} config_startup_t;

typedef enum {
    CONFIG_ROTARY_FULL = 0,
    CONFIG_ROTARY_HALF,
    CONFIG_ROTARY_QUARTER,
} config_rotary_t;

/* The display (FlashFloppy's display-type, with our TFT added and its LCDs left out). Auto: an OLED if one answers on
 * I2C, taken as 128 x 64 (FlashFloppy's auto takes 128 x 32), otherwise the TFT. */
typedef enum {
    CONFIG_DISPLAY_AUTO = 0,
    CONFIG_DISPLAY_TFT,
    CONFIG_DISPLAY_OLED_128X64,
    CONFIG_DISPLAY_OLED_128X32,
} config_display_t;

typedef struct {
    config_startup_t image_on_startup;
    bool write_protect;
    idc_drive_type_t drive_type[IDC_PHYS_DRIVES];
    char idc_rom[CONFIG_PATH_MAX];
    config_rotary_t rotary;
    bool rotary_reverse;
    bool show_commands;
    bool show_discs;
    uint32_t fast_baud; /* LINK_BAUD_FAST or LINK_BAUD_HALF */
    uint32_t boot_baud; /* the same, for the ROS's boot block */
    config_display_t display;
    bool display_rotate; /* the display's picture turned 180 degrees, the OLED's or the TFT's */
    bool usb_storage;
    bool usb_serial;
    uint8_t display_off_secs; /* CONFIG_DISPLAY_OFF_NEVER: never */
} config_t;

#define CONFIG_DISPLAY_OFF_DEFAULT 60u  /* FlashFloppy's default */
#define CONFIG_DISPLAY_OFF_NEVER   255u /* and its "never" */

/* Told of each line of RMFE.CFG that is ignored: its number (from 1) and why. */
typedef void (*config_warn_fn)(void *ctx, unsigned line, const char *why);

/* The defaults: as if RMFE.CFG were empty. */
void config_defaults(config_t *c);

/* Reads RMFE.CFG's text (len bytes, not necessarily NUL-terminated) over c, which should hold the defaults.
 * warn may be NULL. */
void config_parse(config_t *c, const char *text, size_t len, config_warn_fn warn, void *ctx);

/* Which of RMFE.CFG's options a parse takes. The card's own are those that name something on it (idc-rom); the
 * unit's are all the others (core/saved_config.h keeps them in the Pico's flash). */
typedef enum {
    CONFIG_PART_ALL = 0,
    CONFIG_PART_CARD,
    CONFIG_PART_UNIT,
} config_part_t;

/* config_parse, taking only the options of `part`: the others are skipped without a warning. */
void config_parse_part(config_t *c, const char *text, size_t len, config_part_t part, config_warn_fn warn, void *ctx);

/* The unit's options in c (CONFIG_PART_UNIT: every option but idc-rom) as RMFE.CFG lines, "key = value" and LF
 * each, into out (cap bytes, not NUL-terminated), its length in *out_len. config_parse reads them back as c.
 * False if they don't fit. */
bool config_format_unit(const config_t *c, char *out, size_t cap, size_t *out_len);

/* The image path in an IMAGE_x.CFG or INIT_x.CFG: its first line that isn't blank or a comment, trimmed and
 * unquoted, into path (cap bytes). Returns false if there is none, or it doesn't fit. */
bool config_image_path(const char *text, size_t len, char *path, size_t cap);

/* Whether a file in a folder is one of the images listed (see above). */
bool config_is_listed_image(const char *name, bool hidden);

/* The order of the listing: by name, ignoring case; names differing only in case, byte by byte. */
int config_compare_names(const char *a, const char *b);

/* Whether two paths name the same file on the card: FAT ignores case, and config_compare_names() tells names that
 * differ only in case apart (it puts them in order). */
bool config_same_path(const char *a, const char *b);

/* ---- the settings menu's options ---------------------------------------------------------------------- */

/* The options the menu changes, in its order (they are kept by key, never by number, so it can change): each is a
 * choice from a short list. Not idc-rom (a path), or display-type's kind
 * (the menu is on the display); CONFIG_ITEM_ROTATE is its -rotate, the kind kept. */
typedef enum {
    /* the ones changed most often */
    CONFIG_ITEM_USB_STORAGE = 0,
    CONFIG_ITEM_WRITE_PROTECT,
    /* the discs */
    CONFIG_ITEM_IMAGE_ON_STARTUP,
    CONFIG_ITEM_DRIVE_A,
    CONFIG_ITEM_DRIVE_B,
    /* the panel: set once, when the unit is built */
    CONFIG_ITEM_DISPLAY_OFF,
    CONFIG_ITEM_SHOW_COMMANDS,
    CONFIG_ITEM_SHOW_DISCS,
    CONFIG_ITEM_ROTARY,
    CONFIG_ITEM_ROTATE, /* display-type's -rotate */
    /* the link: for an RS-232 interface that can't keep up */
    CONFIG_ITEM_FAST_BAUD,
    CONFIG_ITEM_BOOT_BAUD,
    CONFIG_ITEM_COUNT
} config_item_t;

#define CONFIG_ITEM_LABEL_MAX  11u /* a label's characters, at most */
#define CONFIG_ITEM_CHOICE_MAX 11u /* a choice's label's characters, at most */

/* RMFE.CFG's key ("usb-storage"), and the menu's short label ("USB storage"). */
const char *config_item_key(config_item_t item);
const char *config_item_label(config_item_t item);

/* How many choices the option has; each one's value as RMFE.CFG has it ("full,reverse"), and as the menu shows it
 * ("full rev"). choice must be below config_item_choices(). The value of CONFIG_ITEM_ROTATE's is display-type's,
 * with the kind c has ("oled-128x32-rotate", "auto", "tft-rotate"). The rest don't depend on c. */
unsigned config_item_choices(config_item_t item);
const char *config_item_value(const config_t *c, config_item_t item, unsigned choice);
const char *config_item_choice_label(config_item_t item, unsigned choice);

/* Which of the option's choices c holds: config_item_choices(item) if none. That is a set of settings that
 * config_defaults and config_parse couldn't make, or a display-off-secs from RMFE.CFG that isn't one of the menu's. */
unsigned config_item_get(const config_t *c, config_item_t item);

/* Sets the option to a choice, exactly as RMFE.CFG's "key = value" line would. */
void config_item_set(config_t *c, config_item_t item, unsigned choice);

/* RMFE.CFG's text (len bytes) with the option `key` set to `value`, into out (cap bytes, not NUL-terminated),
 * its length in *out_len. Every line that sets key becomes "key = value", keeping its line ending; if none does,
 * the line is added at the end, with the file's first line ending (LF if it has none). Comments, blank lines,
 * other options and lines that can't be read are kept byte for byte. False if the result doesn't fit. */
bool config_set_line(const char *text, size_t len, const char *key, const char *value, char *out, size_t cap,
                     size_t *out_len);

#endif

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
 * The menu on the display (docs/sd-card.md, "Choosing an image"): which image is in each drive, and choosing
 * another, after FlashFloppy's native mode. Driven by the knob's events (core/rotary.h) and a tick count; it draws
 * into a screen of text rows, which the platform puts on the display, and asks the platform for what only it can
 * do (list a folder, put an image in a drive, empty one), one request at a time.
 *
 *   Home: both drives, each with its image's name (not its folder) and kind, and a light: "reading" or "writing" and
 * the track, while a command for that drive is served and for UI_LIGHT_HOLD_MS after, like a drive's light. With
 *   show-commands (RMFE.CFG), also the last command the unit served. The cursor is hidden until the knob is used:
 *   the first turn or press only shows it, on the drive it was last on, and it hides again after UI_CURSOR_MS
 *   without the knob. Then turn to pick a drive, press to choose its image.
 *   On the TFT, with show-discs (RMFE.CFG), each drive also has a picture of its disc at the right (core/disc_pic.h,
 *   ui_disc): it turns while the drive's light is on and for UI_DISC_RUN_ON_MS after, about once a second (a real one's
 *   five times would only flicker), with the head over the track the drive is on. While the card is on USB one PC,
 *   halfway between the two, takes their place. The drives' rows are then UI_DISC_TEXT_COLS wide (ui_row_cols).
 *   Choosing: the folder of the drive's image (the root if it is empty), listed by core/dirlist.h, after
 *   "(eject)" when the drive has an image, "(new disc)", and ".." when not in the root. Turn to move, press to open
 *   a folder or choose an image; a long press, or UI_IDLE_MS without touching the knob, goes back home. On an image
 *   the first long press offers to write-protect it, "<Protect?>", or "<Unprotect?>" if it is (its FAT read-only
 *   attribute: a UI_REQ_PROTECT request): a press does it and stays in the list, a second long press goes home, and
 *   a turn drops the offer. An image with the attribute has UI_PADLOCK before its name. Choosing the
 *   image in the other drive is refused (docs/sd-card.md: the same image can't be in both). A press on "(new disc)"
 *   shows a blank disc's format in angle brackets (core/disk_blank.h: SD, DD or QD, starting at the drive's type,
 *   or its image's), turning steps through them, a second press makes one (a UI_REQ_NEW request) and goes home, and
 *   a long press leaves it.
 *   Settings: a long press at home (whether or not the cursor shows) lists the options of RMFE.CFG that are a
 *   choice from a list (core/config.h, config_item_t), each with its value. Turn to pick one, press to change it:
 *   its value goes in angle brackets, turning steps through its choices, a press saves the one shown (a
 *   UI_REQ_SET request; the platform applies it and writes it into RMFE.CFG, or into the flash when the settings
 *   come from there) and a long press leaves it as it was. After the options come three rows for the settings kept
 *   in the Pico's flash (core/saved_config.h, a UI_REQ_FLASH request each): "Settings", card or flash, where they
 *   come from, changed as an option is; then "Save to flash" and "Clear flash", which a press arms (in angle
 *   brackets, with a question mark) and a second press does (a long press leaves them). Last, "Firmware", with the
 *   version of the update on the card (ui_unit_t.fw_version), armed and done the same way ("<Install 1.5.0?>", a
 *   UI_REQ_FIRMWARE request); refused with no partition table, no update, or the version running. The TFT shows ten
 * rows at once, and scrolls to the rest. A column of the rows shown (the TFT's next-to-last, an OLED's last) has
 *   UI_MORE_UP on the first while there are rows above it, and UI_MORE_DOWN on the last while there are rows below,
 *   for the platform to draw.
 *   A long press, or UI_IDLE_MS without the knob, goes back home. While the card is on USB (ui_unit_t.usb) only
 *   usb-storage can be changed, and no image can be chosen; home says so, with a light under it, "PC reading" or
 *   "PC writing", while the PC uses the card and for UI_LIGHT_HOLD_MS after, as a drive's light.
 *   A name too long to show ends in UI_ELLIPSIS, a character of its own for the platform to draw as "..." in one
 *   cell. When the cursor comes to it, it scrolls once (a pause at each end), then stays at its start.
 *
 * Two layouts (ui_set_layout): the TFT's 15 rows of 40 columns (core/ui.c), and a small OLED's, after FlashFloppy's
 * OLED: rows of 18 characters in a large font, then a status line of what is happening in a small one. At home,
 * an OLED marks a write-protected drive with UI_PADLOCK after its dot; the TFT says "write-protected".
 *   128 x 64 (UI_LAYOUT_OLED_64): rows 0-3, then the status line in row 4, 21 columns. Home: "A: " and the drive's
 *   dot over its image's name, the same for B. Choosing: "Image for A:", then three rows of the list.
 *   128 x 32 (UI_LAYOUT_OLED_32): rows 0-1, then the status line in row 2, 32 columns. Home: a row for each drive,
 *   "A", its dot, a space and the name. Choosing: two rows of the list.
 *   Settings: "Settings", with the version at the right, over three rows of options on a 128 x 64, two rows on a
 *   128 x 32: the label, and the value at the right of the next-to-last column (the last is for UI_MORE_UP and
 * UI_MORE_DOWN). The status line has the copyright (and on a 128 x 32 the version) until the knob is used, then
 * RMFE.CFG's key for the option picked ("Pico's flash" for the flash's rows). Splash (ui_splash): the name, version,
 * copyright and licence, for UI_SPLASH_MS or until the knob is used. The TFT has no splash: its title bar has the
 * version, and its settings the copyright. A drive's dot is a character of its own, UI_DOT_LIT or UI_DOT_OUT, for the
 * platform to draw: lit while the drive's light is on. The cursor is UI_ATTR_CURSOR, for the platform to show in
 * inverse. The status line says, first that comes: a message; at home, the card on USB ("On USB: PC reading" while
 * lit), a missing card or ROM, the last command (show-commands), or each drive's light ("A read T12  B idle"); while
 * choosing, the folder and where the cursor is ("/GAMES  3 of 12"). A status that doesn't fit scrolls once, as a long
 * name does. Rows after the status line stay blank.
 *
 * The display goes dark (ui_display_on, for the platform to switch off its backlight or panel) after RMFE.CFG's
 * display-off-secs (ui_unit_t.config) with nothing happening, after FlashFloppy's option of the same name: no knob,
 * no drive's or the PC's light, no message showing and no request being served. Then any of them lights it again:
 * a drive's or the PC's light coming on, a message, what the unit holds changing, or the knob. The knob's event that
 * lights it does only that, so a turn or press in the dark doesn't change anything unseen. The screen is kept up to
 * date while dark. 255 seconds is never.
 *
 * Deterministic: time comes in as milliseconds (wrapping is fine). Nothing is allocated.
 */
#ifndef RMFE_CORE_UI_H
#define RMFE_CORE_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "core/config.h"
#include "core/dirlist.h"
#include "core/disc_pic.h"
#include "core/disk_image.h"
#include "core/fw_image.h"
#include "core/idc.h"
#include "core/rotary.h"

#define UI_ROWS            15u /* 16-pixel rows of 8 x 13 characters on the 320 x 240 display */
#define UI_COLS            40u
#define UI_LIST_FIRST_ROW  2u
#define UI_LIST_ROWS       11u    /* rows 2-12 */
#define UI_IDLE_MS         30000u /* choosing: back home after this long without the knob */
#define UI_MESSAGE_MS      4000u
#define UI_SCROLL_PAUSE_MS 1000u  /* a long name under the cursor waits this long at each end */
#define UI_SCROLL_STEP_MS  250u   /* and moves a character this often */
#define UI_LIGHT_HOLD_MS   300u   /* a drive's light stays on this long after its last command */
#define UI_CURSOR_MS       10000u /* home: the cursor hides after this long without the knob */
#define UI_DISC_TEXT_COLS  32u    /* home, with the discs' pictures: the drives' rows end where the pictures start */
#define UI_DISC_FIRST_ROW  2u     /* drive A's picture goes down from this row, and B's from UI_DISC_ROWS after */
#define UI_DISC_ROWS       4u     /* 16-pixel rows: DISC_PIC_SIZE */
#define UI_DISC_STEP_MS    40u    /* a turning disc's picture moves on this often: DISC_PIC_ANGLES steps a turn */
#define UI_DISC_RUN_ON_MS  1000u  /* it goes on turning this long after the drive's light goes out */
#define UI_SPLASH_MS       2000u  /* the OLED's splash at start-up */

typedef enum {
    UI_LAYOUT_TFT = 0,
    UI_LAYOUT_OLED_64,
    UI_LAYOUT_OLED_32,
} ui_layout_t;

#define UI_OLED_COLS 18u    /* a row of 7 x 13 characters, 128 pixels wide */
#define UI_DOT_LIT   '\x01' /* OLED: a drive's light, on */
#define UI_DOT_OUT   '\x02' /* and off */
#define UI_ELLIPSIS  '\x03' /* the end of a name cut short, for the platform to draw as "..." in one cell */
#define UI_MORE_UP   '\x04' /* settings: more rows above, for the platform to draw as a small triangle pointing up */
#define UI_MORE_DOWN '\x05' /* and below, pointing down */
#define UI_PADLOCK   '\x06' /* write-protected, for the platform to draw as a small closed padlock */

typedef enum {
    UI_ATTR_NORMAL = 0,
    UI_ATTR_TITLE,
    UI_ATTR_CURSOR,
    UI_ATTR_FAINT,
    UI_ATTR_WARN,
    UI_ATTR_READ,  /* a drive's light: reading */
    UI_ATTR_WRITE, /* writing */
} ui_attr_t;

typedef struct {
    char text[UI_ROWS][UI_COLS + 1]; /* NUL-terminated, padded with spaces to UI_COLS */
    uint8_t attr[UI_ROWS];           /* ui_attr_t */
    uint32_t dirty;                  /* a bit per row changed since the platform last drew it (ui_drawn) */
} ui_screen_t;

typedef enum {
    UI_REQ_LIST = 1, /* fill the dirlist with the folder `path` */
    UI_REQ_INSERT,   /* put the image `path` in `drive`, and name it in IMAGE_x.CFG */
    UI_REQ_EJECT,    /* empty `drive` */
    UI_REQ_SET,   /* set option `item` to `choice`, and write it into RMFE.CFG (or the flash, ui_unit_t.from_flash) */
    UI_REQ_FLASH, /* `flash_op` on the settings kept in the Pico's flash (core/saved_config.h) */
    UI_REQ_NEW,   /* make a blank disc of format `choice` (disk_blank_format_t) in the folder `path`, named
                     BLANKnnn.IMD (the first number free), and put it in `drive` as UI_REQ_INSERT does */
    UI_REQ_FIRMWARE, /* install the firmware update on the card (ui_unit_t.fw_version, which `path` repeats), and
                        restart into it: done is answered only if it fails */
    UI_REQ_PROTECT,  /* write-protect the image `path` (`choice` 1), or unprotect it (0): its FAT read-only attribute.
                        It may be in either drive, or neither */
} ui_request_kind_t;

typedef enum {
    UI_FLASH_USE_CARD = 0, /* the settings come from RMFE.CFG again; the saved ones are kept */
    UI_FLASH_USE_FLASH,    /* they come from the flash: the saved ones, or the ones in force if none are saved */
    UI_FLASH_SAVE,         /* save the ones in force in the flash */
    UI_FLASH_CLEAR,        /* forget the saved ones: the settings come from RMFE.CFG */
} ui_flash_op_t;

typedef struct {
    ui_request_kind_t kind;
    unsigned drive;
    char path[CONFIG_PATH_MAX];
    config_item_t item;
    unsigned choice; /* UI_REQ_SET: the option's choice; UI_REQ_NEW: the disc's format; UI_REQ_PROTECT: 1 or 0 */
    ui_flash_op_t flash_op;
} ui_request_t;

typedef struct {
    bool present;
    bool read_only;
    disk_image_kind_t kind;
    unsigned cylinders;
    char path[CONFIG_PATH_MAX];
} ui_drive_t;

/* What the platform tells the menu about the unit. */
typedef struct {
    bool card; /* the SD card is mounted */
    bool rom;  /* the IDC ROM's boot block was found */
    bool usb;  /* the card is lent to a PC over USB (core/usb_share.h); card is then false */
    ui_drive_t drive[IDC_PHYS_DRIVES];
    config_t config;  /* the settings in force */
    bool flash_saved; /* settings are saved in the Pico's flash (core/saved_config.h) */
    bool from_flash;  /* and the ones in force come from there, not RMFE.CFG */
    bool fw_slots;    /* the flash has the partition table's two slots, so the firmware can be updated from the card */
    char fw_version[FW_IMAGE_VERSION_MAX]; /* the newest firmware update on the card (pico/fw_update.h), "" none */
} ui_unit_t;

/* What the unit has been doing: the platform keeps it from the command layer's activity hook (core/idc.h). */
typedef struct {
    uint32_t commands;                        /* commands started so far */
    bool busy;                                /* `last` is still being served */
    idc_activity_t last;                      /* the last command started (stage: how far it has got) */
    uint32_t drive_commands[IDC_PHYS_DRIVES]; /* commands so far for each drive */
    bool drive_writing[IDC_PHYS_DRIVES];      /* the drive's last command writes (idc_command_writes) */
    bool drive_has_track[IDC_PHYS_DRIVES];
    uint8_t drive_track[IDC_PHYS_DRIVES];
    uint32_t usb_reads, usb_writes; /* the PC's reads and writes of the card so far, while it has it (USB storage) */
} ui_activity_t;

typedef enum {
    UI_HOME,
    UI_CHOOSE,
    UI_SETTINGS,
} ui_mode_t;

typedef struct {
    ui_screen_t screen;
    ui_layout_t layout;
    ui_unit_t unit;
    dirlist_t *list; /* the platform fills it for UI_REQ_LIST; the menu reads it only once that is done */
    ui_mode_t mode;
    unsigned home_cursor; /* the drive picked at home */
    bool cursor_shown;    /* home: shown once the knob is used, until UI_CURSOR_MS without it */
    unsigned drive;       /* the drive being chosen for */
    char folder[CONFIG_PATH_MAX];
    char select[CONFIG_PATH_MAX]; /* the name the cursor goes to when the list comes */
    bool listed;                  /* the list holds `folder` */
    bool list_failed;             /* the folder couldn't be read */
    unsigned cursor, top;
    ui_request_t request;
    bool request_ready;     /* made, not yet taken by the platform */
    bool request_in_flight; /* taken, not yet done */
    char message[UI_COLS + 1];
    bool message_warn;
    uint32_t message_since;
    uint32_t last_input;
    uint32_t scroll_since; /* when the cursor last moved */
    uint32_t now;
    bool show_commands;
    ui_activity_t act;
    uint32_t lit_until[IDC_PHYS_DRIVES];
    bool discs_shown;                      /* the discs' pictures are on the screen */
    bool disc_turning[IDC_PHYS_DRIVES];    /* the picture's disc: lit, or running on after */
    uint32_t disc_turned[IDC_PHYS_DRIVES]; /* how far, in milliseconds of turning, less than a turn's */
    uint8_t disc_head[IDC_PHYS_DRIVES];    /* where the picture's head is (disc_pic_t), on its way to the track */
    uint32_t ticked;                       /* the last ui_tick */
    uint32_t usb_lit_until;                /* the PC's light: on until then, while the card is on USB */
    bool usb_writing;                      /* the PC's last access was a write */
    idc_activity_t shown;                  /* the command on the command row: the last with its drive known, or ended */
    uint32_t shown_number;                 /* its number (ui_activity_t.commands), 0 for none */
    unsigned set_cursor, set_top;          /* settings: the option picked, and the first shown */
    bool editing;                          /* its value is being changed */
    unsigned edit_choice;                  /* to this */
    uint32_t last_happened;                /* the last time something happened (ui_display_on) */
    bool dark;                             /* the display is off */
    bool splash;                           /* the OLED's splash is showing (ui_splash) */
    uint32_t splash_since;
    bool set_about;      /* settings: the OLED's status line has the copyright, until the knob is used */
    bool new_disc;       /* choosing: "(new disc)" pressed, its format being picked (while the cursor stays on it) */
    unsigned new_format; /* that format (disk_blank_format_t) */
    bool protecting;     /* choosing: a long press has offered to protect or unprotect the image under the cursor */
} ui_t;

/* Starts at home, with no card, empty drives and the default settings until ui_set_unit(). list is the platform's,
 * filled for UI_REQ_LIST requests. */
void ui_init(ui_t *u, dirlist_t *list, uint32_t now_ms);

/* The layout to draw (the TFT's until this is called); every row is redrawn. */
void ui_set_layout(ui_t *u, ui_layout_t layout);

/* Shows the OLED's splash (name, version, copyright) from now_ms, for UI_SPLASH_MS or until the knob's next event,
 * which does nothing else. Nothing on the TFT. Call at start-up, after ui_set_layout. */
void ui_splash(ui_t *u, uint32_t now_ms);

/* show_commands: RMFE.CFG's show-commands. */
void ui_set_options(ui_t *u, bool show_commands);

/* What the unit has been doing, at now_ms. Call often (every tick): a drive's light comes on for each command it
 * has had since the last call, even one that has already ended, and the PC's light for each read or write of the
 * card while it is on USB. */
void ui_set_activity(ui_t *u, const ui_activity_t *a, uint32_t now_ms);

/* What the unit holds now. Call whenever it changes (and after each request is done). */
void ui_set_unit(ui_t *u, const ui_unit_t *unit);

/* A knob event, at now_ms. */
void ui_event(ui_t *u, rotary_event_t e, uint32_t now_ms);

/* Time passing: timeouts, messages and scrolling. Call every few tens of milliseconds. */
void ui_tick(ui_t *u, uint32_t now_ms);

/* Puts an image in a drive, or empties one, by a line typed on the console instead of the knob: the drive's letter,
 * then the image's path from the card's root ("A games/x.imd"), or nothing to empty it ("B"). It asks the platform as
 * the menu does (UI_REQ_INSERT, UI_REQ_EJECT) and takes the menu home. NULL if it was taken, or what is wrong with it.
 * An image that is in the drive already, or an empty drive to be emptied, makes no request. */
const char *ui_insert(ui_t *u, const char *line, uint32_t now_ms);

/* Asks for the list of `folder` (from the card's root, "" for the root) for the console: a UI_REQ_LIST. The menu goes
 * home, as the dirlist is its own too. When ui_request_done() has been called the dirlist holds the folder, unsorted,
 * until the next request. NULL if it was asked for, or why not. */
const char *ui_list(ui_t *u, const char *folder, uint32_t now_ms);

/* The next request for the platform, if there is one: true and a copy in *out. The menu makes no other until
 * ui_request_done(). */
bool ui_take_request(ui_t *u, ui_request_t *out);

/* The request taken is done. ok false: it failed, and message (may be NULL) says why, in a few words. For
 * UI_REQ_LIST, the dirlist now holds the folder (unsorted; the menu sorts it). */
void ui_request_done(ui_t *u, bool ok, const char *message, uint32_t now_ms);

/* How many characters of a row the platform draws: beyond them, a picture may be there. */
unsigned ui_row_cols(const ui_t *u, unsigned row);

/* Drive d's picture as it is now, into *out; false if the screen doesn't show the pictures. It isn't part of the
 * screen's dirty rows: the platform draws it when it isn't the same (disc_pic_same) as the one it drew last. When the
 * pictures come or go, the rows beside them are all dirty. */
bool ui_disc(const ui_t *u, unsigned d, disc_pic_t *out);

/* The platform has drawn the rows marked dirty. */
void ui_drawn(ui_t *u);

/* Whether the display should be lit: false after display-off-secs with nothing happening (see above). Changes only in
 * the calls above. */
bool ui_display_on(const ui_t *u);

#endif

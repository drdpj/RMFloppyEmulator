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
 * The menu: see ui.h. Every change of state redraws the whole screen into ui_screen_t, and only rows whose text or
 * attribute changed are marked dirty, so the platform redraws just those. Each row is cut to the width it has on the
 * display, so the screen holds only what is shown.
 *
 * The TFT's layout (rows of 40 characters):
 *   home:     0 title, with the version at its right; 2-5 drive A (its image's name over two rows, its kind, its
 * light); 6-9 drive B, each with its disc's picture at the right (show-discs); 10 the last command (show-commands); 11
 * a card or ROM warning; 13 a message; 14 help. choosing: 0 title; 1 the folder; 2-12 the list (a marker column, a
 * space, 38 columns of name); 13 a message; 14 help. The marker is "*" for this drive's image and "A" or "B" for the
 * other drive's; the space is a padlock for a write-protected image. The list starts with "(eject)" (a drive with an
 * image), "(new disc)" and "../" (not in the root). settings: 0 title, with the version at its right; 1 RMFE.CFG's key
 * for the option picked (or what a flash row does); 2-11 ten of the rows, scrolling (two spaces, the label in 12
 * columns, a space, the value); 12 the copyright; 13 a message; 14 help.
 */
#include "core/ui.h"

#include "core/disk_blank.h"
#include "core/rmfe_assert.h"
#include "core/version.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ROW_HOME_DRIVE(d) (2u + 4u * (d))
#define ROW_COMMAND       10u
#define ROW_CARD          11u
#define ROW_MESSAGE       13u
#define ROW_HELP          14u
#define HOME_NAME_COLS    (UI_COLS - 3u)                          /* home: a name's, after "A: ", at most */
#define ITEM_COLS         (UI_COLS - 2u)                          /* choosing: after the marker and a space */
#define OLED_STATUS_64    21u                                     /* 5 x 8 characters */
#define OLED_STATUS_32    32u                                     /* 4 x 6 */
#define LABEL_COLS        12u                                     /* settings, on the TFT: the labels' column */
#define ROW_COPYRIGHT     (UI_LIST_FIRST_ROW + UI_LIST_ROWS - 1u) /* settings, on the TFT */

/* The settings' rows: RMFE.CFG's options, then the flash's (core/saved_config.h). */
#define SET_ROW_SOURCE CONFIG_ITEM_COUNT /* where the settings come from: card or flash */
#define SET_ROW_SAVE   (CONFIG_ITEM_COUNT + 1u)
#define SET_ROW_CLEAR  (CONFIG_ITEM_COUNT + 2u)
#define SET_ROW_FW     (CONFIG_ITEM_COUNT + 3u) /* the firmware update on the card (pico/fw_update.h) */
#define SET_ROWS       (CONFIG_ITEM_COUNT + 4u)

typedef enum {
    ITEM_EJECT,
    ITEM_NEW, /* a blank disc (core/disk_blank.h), made in the folder shown and put in the drive */
    ITEM_UP,
    ITEM_ENTRY,
} item_kind_t;

/* ---- the layouts ------------------------------------------------------------------------------------------- */

static bool oled(const ui_t *u) {
    return u->layout != UI_LAYOUT_TFT;
}

/* OLED: the rows in the large font; the status line is the row after them. */
static unsigned oled_rows(const ui_t *u) {
    return u->layout == UI_LAYOUT_OLED_32 ? 2u : 4u;
}

static unsigned status_cols(const ui_t *u) {
    return u->layout == UI_LAYOUT_OLED_32 ? OLED_STATUS_32 : OLED_STATUS_64;
}

/* The discs' pictures are to be on the screen. */
static bool wants_discs(const ui_t *u) {
    return !oled(u) && u->mode == UI_HOME && u->unit.config.show_discs;
}

#define DISC_ROWS_END (UI_DISC_FIRST_ROW + UI_DISC_ROWS * IDC_PHYS_DRIVES)
_Static_assert(UI_DISC_FIRST_ROW == ROW_HOME_DRIVE(0u) && DISC_ROWS_END == ROW_HOME_DRIVE(IDC_PHYS_DRIVES),
               "each picture is beside its drive's rows");

unsigned ui_row_cols(const ui_t *u, unsigned row) {
    RMFE_ASSERT(u && row < UI_ROWS);
    if (!oled(u)) {
        bool beside = u->discs_shown && row >= UI_DISC_FIRST_ROW && row < DISC_ROWS_END;
        return beside ? UI_DISC_TEXT_COLS : UI_COLS;
    }
    if (row < oled_rows(u)) return UI_OLED_COLS;
    return row == oled_rows(u) ? status_cols(u) : 0u;
}

static unsigned list_first_row(const ui_t *u) {
    switch (u->layout) {
        case UI_LAYOUT_TFT:
            return UI_LIST_FIRST_ROW;
        case UI_LAYOUT_OLED_64:
            return 1u; /* under the title */
        case UI_LAYOUT_OLED_32:
            return 0u;
    }
    return 0u;
}

static unsigned list_rows(const ui_t *u) {
    return oled(u) ? oled_rows(u) - list_first_row(u) : UI_LIST_ROWS;
}

/* The columns of a list entry's name: after the marker and a space. */
static size_t item_cols(const ui_t *u) {
    return oled(u) ? UI_OLED_COLS - 2u : ITEM_COLS;
}

/* ---- the screen -------------------------------------------------------------------------------------------- */

static void set_row(ui_t *u, unsigned row, ui_attr_t attr, const char *text) {
    char line[UI_COLS + 1];
    size_t n = strlen(text);
    if (n > ui_row_cols(u, row)) n = ui_row_cols(u, row);
    memcpy(line, text, n);
    memset(line + n, ' ', UI_COLS - n);
    line[UI_COLS] = '\0';
    ui_screen_t *s = &u->screen;
    if (s->attr[row] != (uint8_t)attr || memcmp(s->text[row], line, sizeof line) != 0) {
        memcpy(s->text[row], line, sizeof line);
        s->attr[row] = (uint8_t)attr;
        s->dirty |= 1u << row;
    }
}

static void set_rowf(ui_t *u, unsigned row, ui_attr_t attr, const char *fmt, ...) {
    char line[UI_COLS * 2 + 1];
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof line, fmt, ap); /* longer than a row: set_row cuts it */
    va_end(ap);
    set_row(u, row, attr, line);
}

/* The TFT's title row: `title` at the left, "v" and the version at the right. */
static void set_title(ui_t *u, const char *title) {
    const char version[] = "v" RMFE_VERSION " ";
    set_rowf(u, 0, UI_ATTR_TITLE, "%-*s%s", (int)(UI_COLS - (sizeof version - 1u)), title, version);
}

/* `width` characters of `name` from `from`, into out; a name that doesn't fit (and isn't scrolled) ends in
 * UI_ELLIPSIS. */
static void fit(char *out, const char *name, size_t width, size_t from) {
    size_t n = strlen(name);
    if (from > n) from = n;
    size_t take = n - from;
    if (take > width) take = width;
    memcpy(out, name + from, take);
    out[take] = '\0';
    if (from == 0 && n > width) out[width - 1] = UI_ELLIPSIS;
}

/* ---- home -------------------------------------------------------------------------------------------------- */

static bool lit(const ui_t *u, unsigned d) {
    return (int32_t)(u->lit_until[d] - u->now) > 0;
}

/* The PC's light: on USB, and lit. */
static bool usb_lit(const ui_t *u) {
    return u->unit.usb && (int32_t)(u->usb_lit_until - u->now) > 0;
}

static void draw_light(ui_t *u, unsigned d, unsigned row) {
    if (!lit(u, d)) {
        set_row(u, row, UI_ATTR_NORMAL, "");
        return;
    }
    bool w = u->act.drive_writing[d];
    if (u->act.drive_has_track[d]) {
        set_rowf(u, row, w ? UI_ATTR_WRITE : UI_ATTR_READ, "   %s, track %u", w ? "writing" : "reading",
                 u->act.drive_track[d]);
    } else {
        set_row(u, row, w ? UI_ATTR_WRITE : UI_ATTR_READ, w ? "   writing" : "   reading");
    }
}

/* The third byte's meaning, by command (docs/protocol.md "Parameter bytes"): record, sector ID or count. */
static char third_letter(uint8_t cmd) {
    if (cmd == IDC_CMD_READ_ID || cmd == IDC_CMD_WRITE_ID || cmd == IDC_CMD_WRITE_ID_V) return 'S';
    if (cmd == IDC_CMD_FORMAT || cmd == IDC_CMD_VERIFY) return 'N';
    return 'R';
}

static void draw_command(ui_t *u) {
    const idc_activity_t *a = &u->shown;
    if (!u->show_commands || u->shown_number == 0) {
        set_row(u, ROW_COMMAND, UI_ATTR_FAINT, "");
        return;
    }
    char where[24] = "";
    if (a->has_drive && a->has_track) {
        snprintf(where, sizeof where, "%c/%u T%u %c%u", 'A' + a->drive, a->side, a->track, third_letter(a->cmd),
                 a->third);
    } else if (a->has_drive) {
        snprintf(where, sizeof where, "%c/%u", 'A' + a->drive, a->side);
    }
    set_rowf(u, ROW_COMMAND, UI_ATTR_FAINT, " %02X %-14s %-15s#%lu", a->cmd, idc_command_name(a->cmd), where,
             (unsigned long)u->shown_number);
}

static void draw_home(ui_t *u) {
    const size_t cols = u->discs_shown ? UI_DISC_TEXT_COLS - 3u : HOME_NAME_COLS; /* a name's, after "A: " */
    set_title(u, " RMFloppyEmulator");
    set_row(u, 1, UI_ATTR_NORMAL, "");
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        const ui_drive_t *dr = &u->unit.drive[d];
        unsigned row = ROW_HOME_DRIVE(d);
        ui_attr_t attr = d == u->home_cursor && u->cursor_shown ? UI_ATTR_CURSOR : UI_ATTR_NORMAL;
        char first[HOME_NAME_COLS + 1], second[HOME_NAME_COLS + 1];
        if (!dr->present) {
            strcpy(first, "(empty)");
            second[0] = '\0';
        } else {
            const char *name = dirlist_path_name(dr->path);
            size_t n = strlen(name);
            memcpy(first, name, n < cols ? n : cols);
            first[n < cols ? n : cols] = '\0';
            fit(second, n > cols ? name + cols : "", cols, 0);
        }
        set_rowf(u, row, attr, "%c: %s", 'A' + (int)d, first);
        set_rowf(u, row + 1, attr, "   %s", second);
        if (dr->present) {
            set_rowf(u, row + 2, UI_ATTR_FAINT, "   %s, %u %s%s", disk_image_kind_name(dr->kind), dr->cylinders,
                     u->discs_shown ? "cyl" : "cylinders", dr->read_only ? ", write-protected" : "");
        } else {
            set_row(u, row + 2, UI_ATTR_FAINT, "");
        }
        draw_light(u, d, row + 3);
    }
    draw_command(u);
    if (u->unit.usb) {
        set_row(u, ROW_CARD, UI_ATTR_WARN, " On USB: eject it on the PC to use it");
    } else if (!u->unit.card) {
        set_row(u, ROW_CARD, UI_ATTR_WARN, " No SD card");
    } else if (!u->unit.rom) {
        set_row(u, ROW_CARD, UI_ATTR_WARN, " No IDC ROM: the 480Z can't boot");
    } else {
        set_row(u, ROW_CARD, UI_ATTR_NORMAL, "");
    }
    if (usb_lit(u)) {
        set_row(u, ROW_CARD + 1, u->usb_writing ? UI_ATTR_WRITE : UI_ATTR_READ,
                u->usb_writing ? " PC writing to the card" : " PC reading the card");
    } else {
        set_row(u, ROW_CARD + 1, UI_ATTR_NORMAL, "");
    }
    set_row(u, ROW_HELP, UI_ATTR_FAINT,
            u->request_ready || u->request_in_flight ? " Working..." : " Turn, press: choose. Hold: settings");
}

/* ---- choosing ---------------------------------------------------------------------------------------------- */

static unsigned specials(const ui_t *u) {
    return (u->unit.drive[u->drive].present ? 1u : 0u) + 1u + (u->folder[0] ? 1u : 0u);
}

static unsigned item_count(const ui_t *u) {
    return specials(u) + (u->listed ? u->list->count : 0u);
}

static item_kind_t item_kind(const ui_t *u, unsigned i, unsigned *entry) {
    unsigned eject = u->unit.drive[u->drive].present ? 1u : 0u;
    if (eject && i == 0) return ITEM_EJECT;
    if (i == eject) return ITEM_NEW;
    if (u->folder[0] && i == eject + 1u) return ITEM_UP;
    *entry = i - specials(u);
    return ITEM_ENTRY;
}

/* The format of a new disc is being picked: the cursor is on "(new disc)", pressed once. */
static bool picking_format(const ui_t *u) {
    unsigned entry = 0;
    return u->new_disc && u->cursor < item_count(u) && item_kind(u, u->cursor, &entry) == ITEM_NEW;
}

/* A long press has offered to protect or unprotect the image under the cursor, which is list entry *entry. */
static bool offering_protect(const ui_t *u, unsigned *entry) {
    return u->protecting && u->cursor < item_count(u) && item_kind(u, u->cursor, entry) == ITEM_ENTRY &&
           !dirlist_is_dir(u->list, *entry);
}

/* The path of a list entry, or false if it doesn't fit. */
static bool entry_path(const ui_t *u, unsigned entry, char out[CONFIG_PATH_MAX]) {
    return dirlist_path_join(out, CONFIG_PATH_MAX, u->folder, dirlist_name(u->list, entry));
}

static char marker(const ui_t *u, unsigned entry) {
    if (dirlist_is_dir(u->list, entry)) return ' ';
    char path[CONFIG_PATH_MAX];
    if (!entry_path(u, entry, path)) return ' ';
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        const ui_drive_t *dr = &u->unit.drive[d];
        if (dr->present && config_same_path(dr->path, path)) return d == u->drive ? '*' : (char)('A' + d);
    }
    return ' ';
}

/* How far text of len characters, in width columns, has scrolled since `since`: a pause at each end, once, and then
 * back to the start to stay. */
static size_t scroll_offset(const ui_t *u, size_t len, size_t width, uint32_t since) {
    if (len <= width) return 0;
    size_t max = len - width;
    uint32_t cycle = 2u * UI_SCROLL_PAUSE_MS + (uint32_t)max * UI_SCROLL_STEP_MS;
    uint32_t t = u->now - since;
    if (t >= cycle) return 0;
    if (t < UI_SCROLL_PAUSE_MS) return 0;
    t -= UI_SCROLL_PAUSE_MS;
    size_t steps = t / UI_SCROLL_STEP_MS;
    return steps < max ? steps : max;
}

static void draw_list(ui_t *u);

static void draw_choose(ui_t *u) {
    set_rowf(u, 0, UI_ATTR_TITLE, " Drive %c: choose an image", 'A' + (int)u->drive);
    char folder[UI_COLS + 1] = " /";
    size_t fl = strlen(u->folder), room = UI_COLS - 2u;
    const char *tail = u->folder;
    if (fl > room) { /* too long: its end */
        folder[1] = '~';
        tail += fl - room;
    }
    strcpy(folder + 2, tail);
    set_row(u, 1, UI_ATTR_FAINT, folder);

    draw_list(u);
    unsigned entry = 0;
    const char *help = " Press: choose. Hold: back";
    if (picking_format(u)) {
        help = " Turn: SD, DD or QD. Press: make it";
    } else if (offering_protect(u, &entry)) {
        help = " Press: do it. Turn: cancel. Hold: home";
    } else if (u->cursor < item_count(u) && item_kind(u, u->cursor, &entry) == ITEM_ENTRY &&
               !dirlist_is_dir(u->list, entry)) {
        help = dirlist_is_protected(u->list, entry) ? " Press: choose. Hold: unprotect, or back"
                                                    : " Press: choose. Hold: protect, or back";
    }
    set_row(u, ROW_HELP, UI_ATTR_FAINT, help);
}

/* The list's rows, in either layout: a marker column, a space or a padlock, and the name. */
static void draw_list(ui_t *u) {
    unsigned n = item_count(u);
    for (unsigned k = 0; k < list_rows(u); k++) {
        unsigned row = list_first_row(u) + k, i = u->top + k;
        if (i >= n) {
            if (i == n && !u->listed) {
                set_row(u, row, u->list_failed ? UI_ATTR_WARN : UI_ATTR_FAINT,
                        u->list_failed ? "  Can't read this folder" : "  Reading the card...");
            } else if (i == n && u->list->count == 0) {
                set_row(u, row, UI_ATTR_FAINT, "  (no images here)");
            } else {
                set_row(u, row, UI_ATTR_NORMAL, "");
            }
            continue;
        }
        unsigned entry = 0;
        char text[CONFIG_PATH_MAX + 1], shown[ITEM_COLS + 1];
        char mark = ' ', lock = ' ';
        unsigned offered = 0;
        switch (item_kind(u, i, &entry)) {
            case ITEM_EJECT:
                strcpy(text, "(eject)");
                break;
            case ITEM_NEW:
                if (picking_format(u)) {
                    snprintf(text, sizeof text, "New disc <%s>", disk_blank_label((disk_blank_format_t)u->new_format));
                } else {
                    strcpy(text, "(new disc)");
                }
                break;
            case ITEM_UP:
                strcpy(text, "../");
                break;
            case ITEM_ENTRY:
                if (dirlist_is_protected(u->list, entry)) lock = UI_PADLOCK;
                if (offering_protect(u, &offered) && offered == entry) {
                    strcpy(text, dirlist_is_protected(u->list, entry) ? "<Unprotect?>" : "<Protect?>");
                } else {
                    snprintf(text, sizeof text, "%s%s", dirlist_name(u->list, entry),
                             dirlist_is_dir(u->list, entry) ? "/" : "");
                }
                mark = marker(u, entry);
                break;
        }
        bool at = i == u->cursor;
        fit(shown, text, item_cols(u), at ? scroll_offset(u, strlen(text), item_cols(u), u->scroll_since) : 0);
        set_rowf(u, row, at ? UI_ATTR_CURSOR : UI_ATTR_NORMAL, "%c%c%s", mark, lock, shown);
    }
}

/* ---- settings ---------------------------------------------------------------------------------------------- */

static bool busy(const ui_t *u);

/* The settings' rows shown at once: on the TFT, the list's rows but the last, which has the copyright. */
static unsigned settings_rows(const ui_t *u) {
    return oled(u) ? list_rows(u) : UI_LIST_ROWS - 1u;
}

/* The settings' rows are numbered SET_ROW_*: the options' by config_item_t, then the flash's and the firmware's.
 * set_cursor and set_top count them; every layout shows them all. */
static unsigned picked(const ui_t *u) {
    return u->set_cursor;
}

/* The choice shown for an option: the one being picked, the one being saved, or the one in force. */
static unsigned shown_choice(const ui_t *u, config_item_t item) {
    if (u->editing && (unsigned)item == picked(u)) return u->edit_choice;
    if (busy(u) && u->request.kind == UI_REQ_SET && u->request.item == item) return u->request.choice;
    return config_item_get(&u->unit.config, item);
}

/* Where the settings come from, as shown: 0 card, 1 flash; the one being picked or asked for, or the one in force. */
static unsigned shown_source(const ui_t *u) {
    if (u->editing && picked(u) == SET_ROW_SOURCE) return u->edit_choice;
    if (busy(u) && u->request.kind == UI_REQ_FLASH) {
        if (u->request.flash_op == UI_FLASH_USE_CARD || u->request.flash_op == UI_FLASH_CLEAR) return 0u;
        if (u->request.flash_op == UI_FLASH_USE_FLASH) return 1u;
    }
    return u->unit.from_flash ? 1u : 0u;
}

/* A settings row's label, and its value as shown: in angle brackets while it is being changed, or "<sure?>" while
 * a flash row's press is armed. */
static const char *row_label(unsigned i) {
    return i == SET_ROW_SOURCE ? "Settings" : config_item_label((config_item_t)i);
}

static void row_value(const ui_t *u, unsigned i, char *out, size_t cap) {
    const char *v;
    if (i < CONFIG_ITEM_COUNT) {
        config_item_t item = (config_item_t)i;
        unsigned k = shown_choice(u, item);
        v = k < config_item_choices(item) ? config_item_choice_label(item, k) : "?";
    } else {
        v = shown_source(u) ? "flash" : "card";
    }
    snprintf(out, cap, u->editing && i == picked(u) ? "<%s>" : "%s", v);
}

/* A settings row's text, without the scroll marker: an option, or where the settings come from, is its label and
 * value; Save and Clear are a sentence, "<Save to flash?>" while armed. */
static void row_text(const ui_t *u, unsigned i, char *out, size_t cap) {
    if (i == SET_ROW_SAVE || i == SET_ROW_CLEAR) {
        const char *what = i == SET_ROW_SAVE ? "Save to flash" : "Clear flash";
        bool armed = u->editing && i == picked(u);
        snprintf(out, cap, "%s%s%s%s", oled(u) ? "" : "  ", armed ? "<" : "", what, armed ? "?>" : "");
        return;
    }
    if (i == SET_ROW_FW) {
        const char *v = u->unit.fw_version[0] ? u->unit.fw_version : "none";
        if (u->editing && i == picked(u)) {
            /* an OLED's row is 18 characters: a long version goes without the word */
            bool word = !oled(u) || strlen("<Install ?>") + strlen(v) <= UI_OLED_COLS;
            snprintf(out, cap, "%s<%s%s?>", oled(u) ? "" : "  ", word ? "Install " : "", v);
        } else if (oled(u)) {
            snprintf(out, cap, "Firmware%*s", (int)(UI_OLED_COLS - 1u - 8u), v);
        } else {
            snprintf(out, cap, "  %-*s %s", (int)LABEL_COLS, "Firmware", v);
        }
        return;
    }
    char value[CONFIG_ITEM_CHOICE_MAX + 3];
    row_value(u, i, value, sizeof value);
    const char *label = row_label(i);
    if (oled(u)) {
        /* the value ends at the next-to-last column; one too long for that ("Knob <quarter rev>") takes the last,
         * and that row has no marker */
        size_t room = strlen(label) + 1u + strlen(value) > UI_OLED_COLS - 1u ? UI_OLED_COLS : UI_OLED_COLS - 1u;
        snprintf(out, cap, "%s%*s", label, (int)(room - strlen(label)), value);
    } else {
        snprintf(out, cap, "  %-*s %s", (int)LABEL_COLS, label, value);
    }
}

/* What the picked row is, for the TFT's row 1 and the OLED's status line, into out (cap bytes). */
static void row_hint(const ui_t *u, bool tft, char *out, size_t cap) {
    const char *hint;
    unsigned row = picked(u);
    if (row == SET_ROW_FW) {
        snprintf(out, cap, tft ? " Update from the SD card (now v%s)" : "Running v%s", RMFE_VERSION);
        return;
    }
    if (row >= CONFIG_ITEM_COUNT) {
        hint = !tft                    ? "Pico's flash"
               : row == SET_ROW_SOURCE ? " From RMFE.CFG, or the Pico's flash"
               : row == SET_ROW_SAVE   ? " Keep these in the Pico's flash"
                                       : " Forget those kept in the Pico's flash";
        snprintf(out, cap, "%s", hint);
        return;
    }
    const char *key = config_item_key((config_item_t)row);
    if (!tft) {
        snprintf(out, cap, "%s", key);
    } else {
        snprintf(out, cap, u->unit.from_flash ? " Flash: %s" : " RMFE.CFG: %s", key);
    }
}

static void draw_settings_rows(ui_t *u) {
    unsigned shown = settings_rows(u), rows = SET_ROWS;
    /* the scroll marker's column: an OLED's last (it has none to spare), the TFT's next-to-last (in from the edge) */
    int width = oled(u) ? (int)UI_OLED_COLS - 1 : (int)UI_COLS - 2;
    for (unsigned k = 0; k < shown; k++) {
        unsigned row = list_first_row(u) + k, at = u->set_top + k;
        if (at >= rows) {
            set_row(u, row, UI_ATTR_NORMAL, "");
            continue;
        }
        char text[UI_COLS + 1];
        row_text(u, at, text, sizeof text);
        char mark = ' ';
        if (strlen(text) > (size_t)width) {
            mark = text[width]; /* the row needs the last column itself */
        } else if (k == 0 && u->set_top > 0) {
            mark = UI_MORE_UP;
        } else if (k + 1u == shown && u->set_top + shown < rows) {
            mark = UI_MORE_DOWN;
        }
        set_rowf(u, row, at == u->set_cursor ? UI_ATTR_CURSOR : UI_ATTR_NORMAL, "%-*.*s%c ", width, width, text, mark);
    }
}

static void draw_settings(ui_t *u) {
    set_title(u, " Settings");
    char hint[UI_COLS + 1];
    row_hint(u, true, hint, sizeof hint);
    set_row(u, 1, UI_ATTR_FAINT, hint);
    draw_settings_rows(u);
    set_row(u, ROW_COPYRIGHT, UI_ATTR_FAINT, " " RMFE_COPYRIGHT ", GPLv3+");
    const char *help = " Press: change. Hold: back";
    if (u->editing) {
        help = picked(u) > SET_ROW_SOURCE ? " Press: do it. Hold: cancel" : " Turn: change. Press: save. Hold: cancel";
    }
    set_row(u, ROW_HELP, UI_ATTR_FAINT, help);
}

/* ---- the OLED's layouts (ui.h) ------------------------------------------------------------------------------ */

/* A row that scrolls when it is too long: `width` characters of text, from where it has got to since `since`. */
static void set_row_scrolled(ui_t *u, unsigned row, ui_attr_t attr, const char *text, size_t width, uint32_t since) {
    size_t len = strlen(text), from = scroll_offset(u, len, width, since);
    set_row(u, row, attr, text + (from < len ? from : len));
}

/* Each drive's light: "A read T12  B idle", made shorter until it fits. */
static void oled_lights(const ui_t *u, char *out, size_t cap) {
    char drive[IDC_PHYS_DRIVES][16];
    for (unsigned brief = 0; brief < 2u; brief++) {
        for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
            bool w = u->act.drive_writing[d];
            const char *what = !lit(u, d) ? "idle" : brief ? (w ? "wr" : "rd") : (w ? "write" : "read");
            if (lit(u, d) && u->act.drive_has_track[d]) {
                snprintf(drive[d], sizeof drive[d], "%c %s T%u", 'A' + (int)d, what, u->act.drive_track[d]);
            } else {
                snprintf(drive[d], sizeof drive[d], "%c %s", 'A' + (int)d, what);
            }
        }
        snprintf(out, cap, "%s  %s", drive[0], drive[1]);
        if (strlen(out) <= status_cols(u)) return;
        snprintf(out, cap, "%s %s", drive[0], drive[1]);
        if (strlen(out) <= status_cols(u)) return;
    }
}

/* The last command (show-commands): "02 read A/1 T12 R5", without its name if that doesn't fit. */
static void oled_command(const ui_t *u, char *out, size_t cap) {
    const idc_activity_t *a = &u->shown;
    char where[24] = "";
    if (a->has_drive && a->has_track) {
        snprintf(where, sizeof where, " %c/%u T%u %c%u", 'A' + a->drive, a->side, a->track, third_letter(a->cmd),
                 a->third);
    } else if (a->has_drive) {
        snprintf(where, sizeof where, " %c/%u", 'A' + a->drive, a->side);
    }
    snprintf(out, cap, "%02X %s%s", a->cmd, idc_command_name(a->cmd), where);
    if (strlen(out) > status_cols(u)) snprintf(out, cap, "%02X%s", a->cmd, where);
}

static void oled_home(ui_t *u) {
    bool tall = u->layout == UI_LAYOUT_OLED_64;
    size_t width = tall ? UI_OLED_COLS - 1u : UI_OLED_COLS - 3u; /* after " ", or after "A* " */
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        const ui_drive_t *dr = &u->unit.drive[d];
        bool at = d == u->home_cursor;
        ui_attr_t attr = at && u->cursor_shown ? UI_ATTR_CURSOR : UI_ATTR_NORMAL;
        const char *name = dr->present ? dirlist_path_name(dr->path) : "(empty)";
        char shown[UI_OLED_COLS + 1];
        fit(shown, name, width, at && u->cursor_shown ? scroll_offset(u, strlen(name), width, u->scroll_since) : 0);
        char dot = lit(u, d) ? UI_DOT_LIT : UI_DOT_OUT;
        char lock = dr->present && dr->read_only ? UI_PADLOCK : ' ';
        if (tall) {
            set_rowf(u, 2u * d, attr, "%c: %c %c", 'A' + (int)d, dot, lock);
            set_rowf(u, 2u * d + 1u, attr, " %s", shown);
        } else {
            set_rowf(u, d, attr, "%c%c%c%s", 'A' + (int)d, dot, lock, shown);
        }
    }
}

static void oled_choose(ui_t *u) {
    if (u->layout == UI_LAYOUT_OLED_64) set_rowf(u, 0, UI_ATTR_TITLE, "Image for %c:", 'A' + (int)u->drive);
    draw_list(u);
}

/* While choosing, with nothing else to say: the folder, cut from the left if it must be, and where the cursor is. */
static void oled_where(const ui_t *u, char *out, size_t cap) {
    char pos[24] = "", start[8];
    if (u->listed && item_count(u)) snprintf(pos, sizeof pos, "%u of %u", u->cursor + 1u, item_count(u));
    snprintf(start, sizeof start, u->layout == UI_LAYOUT_OLED_32 ? "%c: /" : "/", 'A' + (int)u->drive);
    size_t cols = status_cols(u), used = strlen(pos) + (pos[0] ? 1u : 0u) + strlen(start);
    /* at most "515 of 515" (DIRLIST_MAX_ENTRIES and the three specials) after "A: /": room for 6 at least */
    size_t room = used + 2u < cols ? cols - used : 2u;
    const char *folder = u->folder;
    size_t fl = strlen(folder);
    char shown[CONFIG_PATH_MAX + 1];
    if (fl > room) { /* its end, after a "~" */
        snprintf(shown, sizeof shown, "~%s", folder + fl - (room - 1u));
    } else {
        snprintf(shown, sizeof shown, "%s", folder);
    }
    snprintf(out, cap, "%s%s%*s", start, shown, (int)(cols - strlen(start) - strlen(shown)), pos);
}

static void oled_status(ui_t *u) {
    unsigned row = oled_rows(u);
    char text[CONFIG_PATH_MAX + 32];
    unsigned entry = 0;
    if (u->message[0]) {
        set_row_scrolled(u, row, u->message_warn ? UI_ATTR_WARN : UI_ATTR_FAINT, u->message, status_cols(u),
                         u->message_since);
    } else if (u->mode == UI_CHOOSE && offering_protect(u, &entry)) { /* the row has the offer: which image */
        set_row_scrolled(u, row, UI_ATTR_FAINT, dirlist_name(u->list, entry), status_cols(u), u->scroll_since);
    } else if (u->mode == UI_CHOOSE) {
        if (u->listed && u->list->truncated) {
            set_row(u, row, UI_ATTR_WARN, "Too many to list");
        } else {
            oled_where(u, text, sizeof text);
            set_row(u, row, UI_ATTR_FAINT, text);
        }
    } else if (u->mode == UI_SETTINGS && u->set_about) {
        set_row_scrolled(u, row, UI_ATTR_FAINT,
                         u->layout == UI_LAYOUT_OLED_64 ? RMFE_COPYRIGHT : "v" RMFE_VERSION " " RMFE_COPYRIGHT,
                         status_cols(u), u->scroll_since);
    } else if (u->mode == UI_SETTINGS) {
        row_hint(u, false, text, sizeof text);
        set_row(u, row, UI_ATTR_FAINT, text);
    } else if (u->unit.usb) {
        set_row(u, row, UI_ATTR_WARN,
                usb_lit(u) ? (u->usb_writing ? "On USB: PC writing" : "On USB: PC reading") : "On USB: eject on PC");
    } else if (!u->unit.card) {
        set_row(u, row, UI_ATTR_WARN, "No SD card");
    } else if (!u->unit.rom) {
        set_row(u, row, UI_ATTR_WARN, "No IDC ROM");
    } else if (u->show_commands && u->shown_number) {
        oled_command(u, text, sizeof text);
        set_row(u, row, UI_ATTR_FAINT, text);
    } else {
        oled_lights(u, text, sizeof text);
        set_row(u, row, UI_ATTR_FAINT, text);
    }
}

/* The splash (ui_splash): on a 128 x 64, the name, version, copyright over two rows, and the licence on the status
 * line; on a 128 x 32, the name, the version and year, and the author and licence. */
static void oled_splash(ui_t *u) {
    if (u->layout == UI_LAYOUT_OLED_64) {
        set_row(u, 0, UI_ATTR_NORMAL, "RMFloppyEmulator");
        set_row(u, 1, UI_ATTR_NORMAL, "v" RMFE_VERSION);
        set_row(u, 2, UI_ATTR_NORMAL, "(C) " RMFE_YEARS);
        set_row(u, 3, UI_ATTR_NORMAL, RMFE_AUTHOR);
    } else {
        set_row(u, 0, UI_ATTR_NORMAL, "RMFloppyEmulator");
        set_row(u, 1, UI_ATTR_NORMAL, "v" RMFE_VERSION " (C) " RMFE_YEARS);
    }
    set_row(u, oled_rows(u), UI_ATTR_FAINT,
            u->layout == UI_LAYOUT_OLED_64 ? RMFE_LICENCE : RMFE_AUTHOR ", " RMFE_LICENCE);
}

static void draw_oled(ui_t *u) {
    for (unsigned row = 0; row < oled_rows(u); row++)
        set_row(u, row, UI_ATTR_NORMAL, ""); /* what the mode leaves alone */
    if (u->splash) {
        oled_splash(u);
        for (unsigned row = oled_rows(u) + 1u; row < UI_ROWS; row++)
            set_row(u, row, UI_ATTR_NORMAL, "");
        return;
    }
    switch (u->mode) {
        case UI_HOME:
            oled_home(u);
            break;
        case UI_CHOOSE:
            oled_choose(u);
            break;
        case UI_SETTINGS:
            if (u->layout == UI_LAYOUT_OLED_64) {
                set_rowf(u, 0, UI_ATTR_TITLE, "%-*s%s", (int)(UI_OLED_COLS - strlen("v" RMFE_VERSION)), "Settings",
                         "v" RMFE_VERSION);
            }
            draw_settings_rows(u);
            break;
    }
    oled_status(u);
    for (unsigned row = oled_rows(u) + 1u; row < UI_ROWS; row++)
        set_row(u, row, UI_ATTR_NORMAL, "");
}

/* ---- both -------------------------------------------------------------------------------------------------- */

static void draw(ui_t *u) {
    if (u->discs_shown != wants_discs(u)) { /* the rows' width changes, and what was beside them goes */
        u->discs_shown = !u->discs_shown;
        for (unsigned row = UI_DISC_FIRST_ROW; row < DISC_ROWS_END; row++)
            u->screen.dirty |= 1u << row;
    }
    if (oled(u)) {
        draw_oled(u);
        return;
    }
    switch (u->mode) {
        case UI_HOME:
            draw_home(u);
            break;
        case UI_CHOOSE:
            draw_choose(u);
            break;
        case UI_SETTINGS:
            draw_settings(u);
            break;
    }
    if (u->message[0]) {
        set_rowf(u, ROW_MESSAGE, u->message_warn ? UI_ATTR_WARN : UI_ATTR_NORMAL, " %s", u->message);
    } else if (u->mode == UI_CHOOSE && u->listed && u->list->truncated) {
        set_row(u, ROW_MESSAGE, UI_ATTR_WARN, " Too many to list: some are left out");
    } else {
        set_row(u, ROW_MESSAGE, UI_ATTR_NORMAL, "");
    }
}

/* Something has happened: the display lights, and stays lit for display-off-secs from now. */
static void happened(ui_t *u) {
    u->last_happened = u->now;
    u->dark = false;
}

static void say(ui_t *u, bool warn, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    (void)vsnprintf(u->message, sizeof u->message - 1, fmt, ap); /* the row has a space before it */
    va_end(ap);
    u->message_warn = warn;
    u->message_since = u->now;
    happened(u);
}

static bool busy(const ui_t *u) {
    return u->request_ready || u->request_in_flight;
}

static void request(ui_t *u, ui_request_kind_t kind, unsigned drive, const char *path) {
    memset(&u->request, 0, sizeof u->request);
    u->request.kind = kind;
    u->request.drive = drive;
    strcpy(u->request.path, path);
    u->request_ready = true;
}

/* Lists `folder` (which may be u->folder itself), with the cursor to go on the entry named `select` (may be NULL)
 * once the list comes. */
static void open_folder(ui_t *u, const char *folder, const char *select) {
    char sel[CONFIG_PATH_MAX];
    snprintf(sel, sizeof sel, "%s", select ? select : "");
    memmove(u->folder, folder, strlen(folder) + 1);
    strcpy(u->select, sel);
    u->listed = false;
    u->list_failed = false;
    u->protecting = false;
    u->cursor = 0;
    u->top = 0;
    u->scroll_since = u->now;
    request(u, UI_REQ_LIST, u->drive, u->folder);
}

static void go_home(ui_t *u) {
    u->mode = UI_HOME;
    u->editing = false;
    u->new_disc = false;
    u->protecting = false;
    u->scroll_since = u->now; /* the drive just chosen for shows its cursor, and on the OLED its name scrolls once */
    u->cursor_shown = true;
}

/* Home hides its cursor until the knob is used: the first turn or press only shows it. True if this event was
 * that one. */
static bool wakes_cursor(ui_t *u) {
    if (u->cursor_shown) return false;
    u->cursor_shown = true;
    u->scroll_since = u->now;
    return true;
}

static void start_choosing(ui_t *u, unsigned drive) {
    if (u->unit.usb) {
        say(u, true, "The card is on USB");
        return;
    }
    if (busy(u)) {
        say(u, true, "Busy: try again in a moment");
        return;
    }
    u->mode = UI_CHOOSE;
    u->drive = drive;
    const ui_drive_t *dr = &u->unit.drive[drive];
    char folder[CONFIG_PATH_MAX] = "";
    if (dr->present) (void)dirlist_path_folder(folder, sizeof folder, dr->path);
    open_folder(u, folder, dr->present ? dirlist_path_name(dr->path) : NULL);
}

/* The format a new disc starts at: the drive's, if drive-a or drive-b says, else the image's in it; double density
 * for an empty drive that follows its image, as the CP/M system disc is. */
static disk_blank_format_t first_format(const ui_t *u) {
    const ui_drive_t *dr = &u->unit.drive[u->drive];
    switch (u->unit.config.drive_type[u->drive]) {
        case IDC_DRIVE_40_TRACK:
            return DISK_BLANK_DD;
        case IDC_DRIVE_80_TRACK:
            return DISK_BLANK_QD;
        case IDC_DRIVE_8_INCH: /* no 8-inch blank disc yet */
        case IDC_DRIVE_FOLLOW_IMAGE:
            break;
    }
    return dr->present && dr->cylinders > disk_blank_cylinders(DISK_BLANK_DD) ? DISK_BLANK_QD : DISK_BLANK_DD;
}

/* A press on "(new disc)": the first shows the formats, the second makes one. */
static void press_new_disc(ui_t *u) {
    if (!picking_format(u)) {
        u->new_disc = true;
        u->new_format = (unsigned)first_format(u);
        return;
    }
    request(u, UI_REQ_NEW, u->drive, u->folder);
    u->request.choice = u->new_format;
    say(u, false, "%c: making a %s disc...", 'A' + (int)u->drive, disk_blank_label((disk_blank_format_t)u->new_format));
    go_home(u);
}

/* A long press in the list: on an image, the first offers to protect it, or to unprotect it. Anything else goes home.
 */
static void hold_in_list(ui_t *u) {
    unsigned entry = 0;
    if (picking_format(u)) {
        u->new_disc = false;
        return;
    }
    if (offering_protect(u, &entry) || u->cursor >= item_count(u) || item_kind(u, u->cursor, &entry) != ITEM_ENTRY ||
        dirlist_is_dir(u->list, entry)) {
        go_home(u);
        return;
    }
    u->protecting = true;
    u->scroll_since = u->now;
}

/* A press on the offer: does it, and stays in the list. */
static void press_protect(ui_t *u, unsigned entry) {
    char path[CONFIG_PATH_MAX];
    if (busy(u)) {
        say(u, true, "Busy: try again in a moment");
        return;
    }
    u->protecting = false;
    u->scroll_since = u->now;
    if (!entry_path(u, entry, path)) {
        say(u, true, "Path too long");
        return;
    }
    bool on = !dirlist_is_protected(u->list, entry);
    request(u, UI_REQ_PROTECT, u->drive, path);
    u->request.choice = on ? 1u : 0u;
    say(u, false, on ? "Protecting..." : "Unprotecting...");
}

/* UI_REQ_PROTECT is done: the list, if it still shows the image, follows. */
static void protect_done(ui_t *u) {
    bool on = u->request.choice != 0;
    char path[CONFIG_PATH_MAX];
    for (unsigned k = 0; u->mode == UI_CHOOSE && u->listed && k < u->list->count; k++) {
        if (dirlist_is_dir(u->list, k) || !entry_path(u, k, path)) continue;
        if (config_compare_names(path, u->request.path) == 0) dirlist_set_protected(u->list, k, on);
    }
    if (!on && u->unit.config.write_protect) {
        say(u, true, "Unprotected, but Write-prot is on"); /* the setting still protects every image */
    } else {
        say(u, false, on ? "Protected" : "Unprotected");
    }
}

static void choose(ui_t *u) {
    unsigned entry = 0;
    if (offering_protect(u, &entry)) {
        press_protect(u, entry);
        return;
    }
    if (busy(u)) return; /* the list is still coming */
    if (u->cursor >= item_count(u)) return;
    switch (item_kind(u, u->cursor, &entry)) {
        case ITEM_EJECT:
            request(u, UI_REQ_EJECT, u->drive, "");
            say(u, false, "%c: emptying...", 'A' + (int)u->drive);
            go_home(u);
            return;
        case ITEM_NEW:
            press_new_disc(u);
            return;
        case ITEM_UP: {
            char from[CONFIG_PATH_MAX], up[CONFIG_PATH_MAX];
            strcpy(from, dirlist_path_name(u->folder));
            (void)dirlist_path_folder(up, sizeof up, u->folder);
            open_folder(u, up, from);
            return;
        }
        case ITEM_ENTRY:
            break;
    }
    char path[CONFIG_PATH_MAX];
    if (!entry_path(u, entry, path)) {
        say(u, true, "Path too long");
        return;
    }
    if (dirlist_is_dir(u->list, entry)) {
        open_folder(u, path, NULL);
        return;
    }
    const ui_drive_t *mine = &u->unit.drive[u->drive];
    if (mine->present && config_same_path(mine->path, path)) {
        go_home(u);
        return;
    }
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        if (d != u->drive && u->unit.drive[d].present && config_same_path(u->unit.drive[d].path, path)) {
            say(u, true, "That image is in drive %c", 'A' + (int)d);
            return;
        }
    }
    request(u, UI_REQ_INSERT, u->drive, path);
    say(u, false, "%c: inserting...", 'A' + (int)u->drive);
    go_home(u);
}

static void move_cursor(ui_t *u, int by) {
    if (picking_format(u)) {
        if (by < 0 && u->new_format > 0) u->new_format--;
        if (by > 0 && u->new_format + 1 < DISK_BLANK_FORMATS) u->new_format++;
        return;
    }
    u->new_disc = false;
    if (u->protecting) { /* the turn only drops the offer */
        u->protecting = false;
        u->scroll_since = u->now;
        return;
    }
    unsigned n = item_count(u);
    if (n == 0) return;
    if (by < 0 && u->cursor > 0) u->cursor--;
    if (by > 0 && u->cursor + 1 < n) u->cursor++;
    if (u->cursor < u->top) u->top = u->cursor;
    if (u->cursor >= u->top + list_rows(u)) u->top = u->cursor - list_rows(u) + 1;
    u->scroll_since = u->now;
}

static void open_settings(ui_t *u) {
    u->mode = UI_SETTINGS;
    u->set_about = true;
    u->scroll_since = u->now; /* the copyright scrolls once, if it must */
    u->set_cursor = 0;
    u->set_top = 0;
    u->editing = false;
}

static void move_setting(ui_t *u, int by) {
    if (u->editing) {
        unsigned row = picked(u);
        unsigned n = row < CONFIG_ITEM_COUNT ? config_item_choices((config_item_t)row)
                     : row == SET_ROW_SOURCE ? 2u
                                             : 1u;
        if (by < 0 && u->edit_choice > 0) u->edit_choice--;
        if (by > 0 && u->edit_choice + 1 < n) u->edit_choice++;
        return;
    }
    if (by < 0 && u->set_cursor > 0) u->set_cursor--;
    if (by > 0 && u->set_cursor + 1 < SET_ROWS) u->set_cursor++;
    if (u->set_cursor < u->set_top) u->set_top = u->set_cursor;
    if (u->set_cursor >= u->set_top + settings_rows(u)) u->set_top = u->set_cursor - settings_rows(u) + 1;
}

/* A press on one of the flash's rows (core/saved_config.h). */
static void press_flash_row(ui_t *u) {
    unsigned row = picked(u);
    unsigned now_source = u->unit.from_flash ? 1u : 0u;
    if (!u->editing) {
        if (u->unit.usb) { /* RMFE.CFG may be read again, and the card is the PC's */
            say(u, true, "The card is on USB");
            return;
        }
        if (row == SET_ROW_CLEAR && !u->unit.flash_saved) {
            say(u, true, "Nothing saved in flash");
            return;
        }
        u->editing = true;
        u->edit_choice = row == SET_ROW_SOURCE ? now_source : 0u;
        return;
    }
    if (row == SET_ROW_SOURCE && u->edit_choice == now_source) {
        u->editing = false;
        return;
    }
    if (busy(u)) {
        say(u, true, "Busy: try again in a moment");
        return;
    }
    request(u, UI_REQ_FLASH, 0, "");
    if (row == SET_ROW_SOURCE) {
        u->request.flash_op = u->edit_choice ? UI_FLASH_USE_FLASH : UI_FLASH_USE_CARD;
    } else {
        u->request.flash_op = row == SET_ROW_SAVE ? UI_FLASH_SAVE : UI_FLASH_CLEAR;
    }
    u->editing = false;
    say(u, false, row == SET_ROW_CLEAR ? "Clearing..." : "Saving...");
}

/* A press on "Firmware": arms the install of the card's update, or installs it (pico/fw_update.h). */
static void press_firmware_row(ui_t *u) {
    if (!u->editing) {
        fw_image_version_t found, mine;
        if (u->unit.usb) {
            say(u, true, "The card is on USB");
        } else if (!u->unit.fw_version[0]) {
            say(u, true, "No firmware on the card");
        } else if (!u->unit.fw_slots) {
            say(u, true, "Needs the partition table");
        } else if (fw_image_version_parse(u->unit.fw_version, &found) && fw_image_version_parse(RMFE_VERSION, &mine) &&
                   fw_image_version_compare(&found, &mine) == 0) {
            say(u, true, "v%s is running already", RMFE_VERSION);
        } else {
            u->editing = true;
            u->edit_choice = 0;
        }
        return;
    }
    if (busy(u)) {
        say(u, true, "Busy: try again in a moment");
        return;
    }
    request(u, UI_REQ_FIRMWARE, 0, u->unit.fw_version);
    u->editing = false;
    say(u, false, "Installing %s...", u->unit.fw_version);
}

static void press_setting(ui_t *u) {
    unsigned row = picked(u);
    if (row == SET_ROW_FW) {
        press_firmware_row(u);
        return;
    }
    if (row >= CONFIG_ITEM_COUNT) {
        press_flash_row(u);
        return;
    }
    config_item_t item = (config_item_t)row;
    unsigned now_choice = config_item_get(&u->unit.config, item);
    if (!u->editing) {
        if (u->unit.usb && item != CONFIG_ITEM_USB_STORAGE) {
            say(u, true, "The card is on USB");
            return;
        }
        u->editing = true;
        u->edit_choice = now_choice < config_item_choices(item) ? now_choice : 0u;
        return;
    }
    if (u->edit_choice == now_choice) {
        u->editing = false;
        return;
    }
    if (busy(u)) {
        say(u, true, "Busy: try again in a moment");
        return;
    }
    request(u, UI_REQ_SET, 0, "");
    u->request.item = item;
    u->request.choice = u->edit_choice;
    u->editing = false;
    say(u, false, "Saving...");
}

/* ---- the interface ------------------------------------------------------------------------------------------ */

void ui_init(ui_t *u, dirlist_t *list, uint32_t now_ms) {
    RMFE_ASSERT(u && list);
    memset(u, 0, sizeof *u);
    u->list = list;
    u->now = now_ms;
    u->ticked = now_ms;
    u->last_input = now_ms;
    u->scroll_since = now_ms;
    u->usb_lit_until = now_ms; /* out */
    u->last_happened = now_ms;
    config_defaults(&u->unit.config);
    for (unsigned row = 0; row < UI_ROWS; row++)
        u->screen.attr[row] = 0xFF; /* nothing drawn yet: every row is dirty */
    draw(u);
}

void ui_set_layout(ui_t *u, ui_layout_t layout) {
    RMFE_ASSERT(u);
    u->layout = layout; /* the settings' cursor stays on its row: every layout has them all */
    for (unsigned row = 0; row < UI_ROWS; row++) {
        u->screen.text[row][0] = '\0'; /* not a padded row: drawn again whatever it holds */
        u->screen.attr[row] = 0xFF;
    }
    if (u->cursor >= u->top + list_rows(u)) u->top = u->cursor - list_rows(u) + 1;
    if (u->set_cursor >= u->set_top + settings_rows(u)) u->set_top = u->set_cursor - settings_rows(u) + 1;
    draw(u);
}

void ui_splash(ui_t *u, uint32_t now_ms) {
    RMFE_ASSERT(u);
    u->now = now_ms;
    if (!oled(u)) return;
    u->splash = true;
    u->splash_since = now_ms;
    happened(u);
    draw(u);
}

void ui_set_options(ui_t *u, bool show_commands) {
    RMFE_ASSERT(u);
    u->show_commands = show_commands;
    draw(u);
}

void ui_set_activity(ui_t *u, const ui_activity_t *a, uint32_t now_ms) {
    RMFE_ASSERT(u && a);
    u->now = now_ms;
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        bool serving = a->busy && a->last.stage == IDC_ACT_DRIVE && a->last.drive == d;
        if (a->drive_commands[d] != u->act.drive_commands[d] || serving) {
            u->lit_until[d] = now_ms + UI_LIGHT_HOLD_MS;
            happened(u);
        }
    }
    bool usb_read = a->usb_reads != u->act.usb_reads, usb_write = a->usb_writes != u->act.usb_writes;
    if (usb_read || usb_write) {
        u->usb_lit_until = now_ms + UI_LIGHT_HOLD_MS;
        u->usb_writing = usb_write; /* both since the last call: the write is what matters */
        happened(u);
    }
    u->act = *a;
    /* a command just started has no drive yet: keep the last one whole, rather than flicker */
    if (a->commands && a->last.stage != IDC_ACT_START) {
        u->shown = a->last;
        u->shown_number = a->commands;
    }
    draw(u);
}

void ui_set_unit(ui_t *u, const ui_unit_t *unit) {
    RMFE_ASSERT(u && unit);
    if (memcmp(&u->unit, unit, sizeof *unit) != 0) {
        happened(u);
        u->protecting = false; /* "(eject)" may come or go, which puts the cursor on another image */
    }
    /* an install armed for one update isn't for another, or for none (the card gone) */
    if (u->mode == UI_SETTINGS && u->editing && picked(u) == SET_ROW_FW &&
        strcmp(u->unit.fw_version, unit->fw_version) != 0) {
        u->editing = false;
    }
    u->unit = *unit;
    if (u->mode == UI_CHOOSE && u->cursor >= item_count(u)) u->cursor = item_count(u) ? item_count(u) - 1u : 0u;
    draw(u);
}

void ui_event(ui_t *u, rotary_event_t e, uint32_t now_ms) {
    RMFE_ASSERT(u);
    u->now = now_ms;
    u->last_input = now_ms;
    if (u->dark) { /* only lights it: nothing changes unseen */
        happened(u);
        return;
    }
    happened(u);
    if (u->splash) { /* only ends it */
        u->splash = false;
        draw(u);
        return;
    }
    switch (u->mode) {
        case UI_HOME:
            if (e == ROTARY_LONG_PRESS) { /* deliberate, so it needn't wake the cursor first */
                open_settings(u);
                break;
            }
            if (wakes_cursor(u)) break;
            switch (e) {
                case ROTARY_CW:
                    if (u->home_cursor + 1 < IDC_PHYS_DRIVES) u->home_cursor++;
                    u->scroll_since = now_ms; /* the OLED scrolls the picked drive's name once */
                    break;
                case ROTARY_CCW:
                    if (u->home_cursor > 0) u->home_cursor--;
                    u->scroll_since = now_ms;
                    break;
                case ROTARY_PRESS:
                    start_choosing(u, u->home_cursor);
                    break;
                case ROTARY_LONG_PRESS:
                    break;
            }
            break;
        case UI_SETTINGS:
            u->set_about = false;
            switch (e) {
                case ROTARY_CW:
                    move_setting(u, 1);
                    break;
                case ROTARY_CCW:
                    move_setting(u, -1);
                    break;
                case ROTARY_PRESS:
                    press_setting(u);
                    break;
                case ROTARY_LONG_PRESS:
                    if (u->editing) {
                        u->editing = false;
                    } else {
                        go_home(u);
                    }
                    break;
            }
            break;
        case UI_CHOOSE:
            switch (e) {
                case ROTARY_CW:
                    move_cursor(u, 1);
                    break;
                case ROTARY_CCW:
                    move_cursor(u, -1);
                    break;
                case ROTARY_PRESS:
                    choose(u);
                    break;
                case ROTARY_LONG_PRESS:
                    hold_in_list(u);
                    break;
            }
            break;
    }
    draw(u);
}

/* The discs' pictures: turning while lit and a while after, and the head a pixel at a time towards its track. */
static void turn_discs(ui_t *u, uint32_t passed) {
    const uint32_t turn = UI_DISC_STEP_MS * DISC_PIC_ANGLES;
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        const ui_drive_t *dr = &u->unit.drive[d];
        if (lit(u, d)) {
            u->disc_turning[d] = true;
        } else if (u->now - u->lit_until[d] >= UI_DISC_RUN_ON_MS) {
            u->disc_turning[d] = false;
        }
        if (!u->disc_turning[d] || !dr->present) continue;
        u->disc_turned[d] = (u->disc_turned[d] + passed % turn) % turn;
        if (!u->act.drive_has_track[d] || dr->cylinders < 2u) continue;
        unsigned to = u->act.drive_track[d] * DISC_PIC_HEAD_MAX / (dr->cylinders - 1u);
        if (to > DISC_PIC_HEAD_MAX) to = DISC_PIC_HEAD_MAX;
        if (u->disc_head[d] < to) u->disc_head[d]++;
        if (u->disc_head[d] > to) u->disc_head[d]--;
    }
}

bool ui_disc(const ui_t *u, unsigned d, disc_pic_t *out) {
    RMFE_ASSERT(u && d < IDC_PHYS_DRIVES && out);
    if (!u->discs_shown) return false;
    const ui_drive_t *dr = &u->unit.drive[d];
    *out = (disc_pic_t){.kind = DISC_PIC_EMPTY, .light = DISC_PIC_IDLE};
    if (u->unit.usb) {
        out->kind = d == 0 ? DISC_PIC_PC_TOP : DISC_PIC_PC_BOTTOM; /* one between the two */
        if (usb_lit(u)) out->light = u->usb_writing ? DISC_PIC_WRITING : DISC_PIC_READING;
    } else if (dr->present) {
        out->kind = DISC_PIC_WITH_DISC;
        if (lit(u, d)) out->light = u->act.drive_writing[d] ? DISC_PIC_WRITING : DISC_PIC_READING;
        out->is_protected = dr->read_only;
        out->angle = (uint8_t)(u->disc_turned[d] / UI_DISC_STEP_MS);
        out->head = u->disc_head[d];
    }
    return true;
}

/* Nothing showing that is happening, and display-off-secs isn't never. */
static bool quiet(const ui_t *u) {
    if (u->unit.config.display_off_secs == CONFIG_DISPLAY_OFF_NEVER || u->message[0] || busy(u) || usb_lit(u))
        return false;
    for (unsigned d = 0; d < IDC_PHYS_DRIVES; d++) {
        if (lit(u, d)) return false;
    }
    return true;
}

void ui_tick(ui_t *u, uint32_t now_ms) {
    RMFE_ASSERT(u);
    u->now = now_ms;
    turn_discs(u, now_ms - u->ticked);
    u->ticked = now_ms;
    if (u->mode != UI_HOME && now_ms - u->last_input >= UI_IDLE_MS) {
        go_home(u);
        u->cursor_shown = false; /* not chosen: left */
    }
    if (u->mode == UI_HOME && now_ms - u->last_input >= UI_CURSOR_MS) u->cursor_shown = false;
    if (u->splash && now_ms - u->splash_since >= UI_SPLASH_MS) u->splash = false;
    if (u->message[0] && !busy(u) && now_ms - u->message_since >= UI_MESSAGE_MS) u->message[0] = '\0';
    if (quiet(u) && now_ms - u->last_happened >= (uint32_t)u->unit.config.display_off_secs * 1000u) u->dark = true;
    draw(u);
}

/* Why the console can't ask for something on the card now; NULL if it can. */
static const char *not_now(const ui_t *u) {
    if (busy(u)) return "busy";
    if (u->unit.usb) return "The card is on USB";
    return u->unit.card ? NULL : "No SD card";
}

/* The menu home, for the console: with no cursor, as the knob hasn't been used. */
static void home_for_console(ui_t *u, uint32_t now_ms) {
    u->now = now_ms;
    go_home(u);
    u->cursor_shown = false;
}

const char *ui_list(ui_t *u, const char *folder, uint32_t now_ms) {
    RMFE_ASSERT(u && folder);
    if (*folder == '/') folder++;
    char path[CONFIG_PATH_MAX];
    size_t len = strlen(folder);
    if (len && folder[len - 1u] == '/') len--;
    if (len >= sizeof path) return "Path too long";
    memcpy(path, folder, len);
    path[len] = '\0';
    const char *why = not_now(u);
    if (why) return why;
    home_for_console(u, now_ms);
    request(u, UI_REQ_LIST, 0, path);
    draw(u);
    return NULL;
}

const char *ui_insert(ui_t *u, const char *line, uint32_t now_ms) {
    RMFE_ASSERT(u && line);
    unsigned drive = 0;
    if (line[0] == 'B' || line[0] == 'b') {
        drive = 1;
    } else if (line[0] != 'A' && line[0] != 'a') {
        return "no such drive";
    }
    const char *path = line + 1;
    if (*path && *path != ' ') return "no such drive";
    while (*path == ' ')
        path++;
    if (*path == '/') path++;
    if (strlen(path) >= CONFIG_PATH_MAX) return "Path too long";
    if (strchr(path, '\\') || strstr(path, "//")) return "not a path"; /* FatFs would take them: one path a file */
    const char *why = not_now(u);
    if (why) return why;

    const ui_drive_t *mine = &u->unit.drive[drive], *other = &u->unit.drive[1u - drive];
    if (*path && other->present && config_same_path(other->path, path)) return "it is in the other drive";
    bool as_it_is = *path ? mine->present && config_same_path(mine->path, path) : !mine->present;
    home_for_console(u, now_ms);
    if (!as_it_is) {
        request(u, *path ? UI_REQ_INSERT : UI_REQ_EJECT, drive, path);
        say(u, false, *path ? "%c: inserting..." : "%c: emptying...", 'A' + (int)drive);
    }
    draw(u);
    return NULL;
}

bool ui_take_request(ui_t *u, ui_request_t *out) {
    RMFE_ASSERT(u && out);
    if (!u->request_ready) return false;
    *out = u->request;
    u->request_ready = false;
    u->request_in_flight = true;
    draw(u);
    return true;
}

/* The list has come: sort it, and put the cursor on the entry asked for, if it is there. Otherwise it stays where
 * it was, but never on "(new disc)" if there is more, so pressing twice can't make a disc by mistake. */
static void listed(ui_t *u) {
    dirlist_sort(u->list);
    u->listed = true;
    for (unsigned k = 0; u->select[0] && k < u->list->count; k++) {
        if (config_same_path(dirlist_name(u->list, k), u->select)) {
            u->cursor = specials(u) + k;
            break;
        }
    }
    unsigned entry = 0;
    if (u->cursor + 1u < item_count(u) && item_kind(u, u->cursor, &entry) == ITEM_NEW) u->cursor++;
    if (u->cursor >= u->top + list_rows(u)) u->top = u->cursor - list_rows(u) + 1;
}

void ui_request_done(ui_t *u, bool ok, const char *message, uint32_t now_ms) {
    RMFE_ASSERT(u);
    if (!u->request_in_flight) return;
    u->request_in_flight = false;
    u->now = now_ms;
    happened(u);
    unsigned d = u->request.drive;
    switch (u->request.kind) {
        case UI_REQ_LIST:
            /* only if it is still the folder being shown */
            if (u->mode == UI_CHOOSE && strcmp(u->request.path, u->folder) == 0) {
                if (ok) {
                    listed(u);
                } else {
                    u->list_failed = true;
                }
            }
            break;
        case UI_REQ_INSERT:
            if (ok) {
                say(u, false, "%c: %s", 'A' + (int)d, dirlist_path_name(u->request.path));
            } else {
                say(u, true, "%c: %s", 'A' + (int)d, message ? message : "couldn't insert it");
            }
            break;
        case UI_REQ_NEW: {
            const ui_drive_t *dr = &u->unit.drive[d];
            if (ok && dr->present) {
                say(u, false, "%c: %s", 'A' + (int)d, dirlist_path_name(dr->path));
            } else {
                say(u, true, "%c: %s", 'A' + (int)d, !ok && message ? message : "couldn't make a disc");
            }
            break;
        }
        case UI_REQ_EJECT:
            if (ok) {
                say(u, false, "%c: empty", 'A' + (int)d);
            } else {
                say(u, true, "%c: %s", 'A' + (int)d, message ? message : "couldn't empty it");
            }
            break;
        case UI_REQ_SET: {
            config_item_t item = u->request.item;
            if (ok) {
                say(u, false, "%s: %s", config_item_label(item), config_item_choice_label(item, u->request.choice));
            } else {
                say(u, true, "%s", message ? message : "couldn't change it");
            }
            break;
        }
        case UI_REQ_FLASH:
            if (!ok) {
                say(u, true, "%s", message ? message : "Flash: couldn't do it");
                break;
            }
            switch (u->request.flash_op) {
                case UI_FLASH_USE_CARD:
                    say(u, false, "Settings: from RMFE.CFG");
                    break;
                case UI_FLASH_USE_FLASH:
                    say(u, false, "Settings: from flash");
                    break;
                case UI_FLASH_SAVE:
                    say(u, false, "Saved in flash");
                    break;
                case UI_FLASH_CLEAR:
                    say(u, false, "Flash cleared");
                    break;
            }
            break;
        case UI_REQ_PROTECT:
            if (ok) {
                protect_done(u);
            } else {
                say(u, true, "%s", message ? message : "couldn't change it");
            }
            break;
        case UI_REQ_FIRMWARE: /* a success restarts the unit, so this comes only if the platform says otherwise */
            if (ok) {
                say(u, false, "Restarting...");
            } else {
                say(u, true, "Firmware: %s", message ? message : "couldn't install it");
            }
            break;
    }
    draw(u);
}

void ui_drawn(ui_t *u) {
    RMFE_ASSERT(u);
    u->screen.dirty = 0;
}

bool ui_display_on(const ui_t *u) {
    RMFE_ASSERT(u);
    return !u->dark;
}

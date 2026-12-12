#!/usr/bin/env python3
# RMFloppyEmulator - a Raspberry Pi Pico 2 replacement for the RML 480Z's disk unit
# Copyright (C) 2026 Daniel Jameson
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
"""Play the device on the disc unit's aux port, which the firmware carries over USB as a serial port.

The aux port is the IDC's second serial channel (docs/protocol.md, "The aux port"). The 480Z reaches it through
the IDC ROM's commands (12-15, 17: a printer, say) and through the modem routine RM's Prestel software runs in the
unit. Rates mean nothing on USB; --pace sends at the speeds a real line would have.

usage: rmfe_comms.py [--port PORT] [--pace RX/TX] [--log FILE] MODE ...

modes:
  term                 your terminal is the device: keys go to the 480Z, what it sends is shown
  print FILE           a printer: everything the 480Z sends is appended to FILE (and shown)
  viewdata             a tiny Prestel-like host, for trying the Prestel software without a modem: it answers
                       when the 480Z opens the line (the port's DCD), with its index page; page 6 lists
                       viewdata services on the internet, and keying one's number connects to it (*90#, the
                       Prestel log-off, or the service hanging up, comes back)
  tcp HOST:PORT        a modem that has dialled HOST:PORT (a viewdata service over telnet, say)

The port is found by its USB name ("RMFloppyEmulator aux port") unless --port names it. Prestel paced as a real
line: --pace 1200/75 (the 480Z receives at 1200 and sends at 75 baud, 10 bits a character at 7E1).
"""

import argparse
import json
import os
import selectors
import socket
import sys
import termios
import time
import tty
from pathlib import Path

import serial
import serial.tools.list_ports

USB_NAME = "RMFloppyEmulator aux port"
BITS_PER_CHAR = 10  # start, 7 data, parity, stop (Prestel); 8N2 has 11, near enough

# Prestel's control codes (BT's Prestel terminal specification): what the viewdata mode sends.
BLOCKED_RETRY = 0.05  # seconds before trying again when the port can take no more
CARRIER_POLL = 0.25  # seconds between looks at DCD, which the firmware raises while the 480Z has the line open

# Viewdata (Prestel) control codes: the screen is 40 x 24, and a colour or other change takes a cell of its own.
CLS, HOME, CR, LF, CURSOR_ON, CURSOR_OFF, ESC = 0x0C, 0x1E, 0x0D, 0x0A, 0x11, 0x14, 0x1B
COLOURS = ("red", "green", "yellow", "blue", "magenta", "cyan", "white")
COLS, ROWS = 40, 24
LOG_OFF = b"*90#"  # Prestel's log-off: back from an online service to the directory

# Viewdata services on the internet, all answering on 2026-12-11 (Shades on 2026-12-12). Addresses change: the community's lists (the
# Telstar pages at glasstty.com, telnetbbsguide.com) have the latest. Services added from the 480Z (page *8#) are
# kept in the services file (Directory).
SERVICES = (
    ("Telstar", "glasstty.com", 6502, "Prestel-like"),
    ("CCl4", "fish.ccl4.org", 23, "\"Solvent Abuse\""),
    ("Night Owl", "nightowlbbs.ddns.net", 6400, "BBC Master BBS"),
    ("The Gongpit", "bbs.gongpit.com", 2323, "Micronet-style"),
    ("Shades", "games.world.co.uk", 23, "Micronet's MUD"),  # answering 2026-12-12; shades.thestrongs.org
)
MAX_SERVICES = 9  # keyed 1-9 on the directory page
TELNET_PORT = 23


def default_services_file():
    """Where services added from the 480Z are kept: $RMFE_COMMS_SERVICES, else the user's config folder."""
    if os.environ.get("RMFE_COMMS_SERVICES"):
        return Path(os.environ["RMFE_COMMS_SERVICES"])
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA", Path.home()))
    else:
        base = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    return base / "rmfe-comms" / "services.json"


def parse_address(text):
    """host, host:port or host port: (host, port), or None if it isn't one."""
    text = text.strip()
    host, port = text, TELNET_PORT
    for sep in (":", " "):
        if sep in text:
            host, _, p = text.rpartition(sep)
            if not p.strip().isdigit():
                return None
            port = int(p)
            break
    host = host.strip()
    if not host or " " in host or not 0 < port < 65536:
        return None
    return host, port


class Directory:
    """The online services: the built-in ones, then those added from the 480Z, kept in a JSON file."""

    def __init__(self, path):
        self.path = Path(path)
        self.added = []
        try:
            for e in json.loads(self.path.read_text()):
                self.added.append((str(e["name"]), str(e["host"]), int(e["port"]), str(e.get("about", ""))))
        except FileNotFoundError:
            pass
        except (OSError, ValueError, KeyError, TypeError) as e:
            print(f"rmfe-comms: {self.path}: {e}; starting without the added services", file=sys.stderr)

    def all(self):
        return (list(SERVICES) + self.added)[:MAX_SERVICES]

    def full(self):
        return len(SERVICES) + len(self.added) >= MAX_SERVICES

    def save(self):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.path.with_suffix(".tmp")
        tmp.write_text(json.dumps([{"name": n, "host": h, "port": p, "about": a} for n, h, p, a in self.added],
                                  indent=2) + "\n")
        tmp.replace(self.path)

    def add(self, name, host, port, about):
        self.added.append((name, host, port, about))
        self.save()

    def remove(self, n):
        """Removes service n (from 1) if it was added, not built in: its name, or None."""
        i = n - 1 - len(SERVICES)
        if not 0 <= i < len(self.added):
            return None
        name = self.added.pop(i)[0]
        self.save()
        return name


def find_port(quiet=False):
    """The aux port's device, found by its USB name; None (if quiet) or the end of the program if it isn't there."""
    for p in serial.tools.list_ports.comports():
        if USB_NAME in (p.interface or "") or USB_NAME in (p.description or ""):
            return p.device
    for p in serial.tools.list_ports.comports():  # the interface name isn't always reported
        if p.vid == 0x1209 and p.pid == 0x0001:
            return p.device
    if quiet:
        return None
    sys.exit("rmfe-comms: no aux port found (is usb-serial on, and the unit plugged in?); give --port")


class Pacer:
    """Holds bytes back to a baud rate: at most one character per character time."""

    def __init__(self, baud):
        self.gap = BITS_PER_CHAR / baud if baud else 0.0
        self.queue = bytearray()
        self.next = 0.0

    def add(self, data):
        self.queue += data

    def due(self, now):
        if not self.gap:
            out, self.queue = bytes(self.queue), bytearray()
            return out
        out = bytearray()
        while self.queue and now >= self.next:
            out.append(self.queue.pop(0))
            self.next = max(self.next + self.gap, now)
        return bytes(out)

    def wait(self, now):
        return max(0.0, self.next - now) if self.queue else None

    def put_back(self, data, now):
        """Takes back what couldn't be sent, to try again a little later."""
        self.queue[:0] = data
        self.next = now + BLOCKED_RETRY


class Telnet:
    """Just enough telnet to talk to a viewdata service: refuse every option, unescape IAC IAC."""

    IAC, DONT, DO, WONT, WILL, SB, SE = 255, 254, 253, 252, 251, 250, 240

    def __init__(self, sock):
        self.sock = sock
        self.state = None

    def filter(self, data):
        out = bytearray()
        for b in data:
            if self.state is None:
                if b == self.IAC:
                    self.state = "iac"
                else:
                    out.append(b)
            elif self.state == "iac":
                if b == self.IAC:
                    out.append(b)
                    self.state = None
                elif b in (self.DO, self.DONT, self.WILL, self.WONT):
                    self.state = b
                elif b == self.SB:
                    self.state = "sb"
                else:
                    self.state = None
            elif self.state == "sb":
                if b == self.IAC:
                    self.state = "sb-iac"
            elif self.state == "sb-iac":
                self.state = None if b == self.SE else "sb"
            else:  # the option after DO/DONT/WILL/WONT
                if self.state == self.DO:
                    self.sock.sendall(bytes([self.IAC, self.WONT, b]))
                elif self.state == self.WILL:
                    self.sock.sendall(bytes([self.IAC, self.DONT, b]))
                self.state = None
        return bytes(out)

    @staticmethod
    def escape(data):
        return data.replace(b"\xff", b"\xff\xff")


def alpha(colour):
    """Text in a colour from here to the end of the row (or the next change)."""
    return bytes([ESC, 0x41 + COLOURS.index(colour)])


def mosaic(colour):
    """Block graphics in a colour: the codes 20-3F and 60-7F are then 2 x 3 blocks."""
    return bytes([ESC, 0x51 + COLOURS.index(colour)])


FLASH, STEADY, DOUBLE, NORMAL = b"\x1bH", b"\x1bI", b"\x1bM", b"\x1bL"
SEPARATED, CONTIGUOUS, BLACK_BG, NEW_BG = b"\x1bZ", b"\x1bY", b"\x1b\\", b"\x1b]"
BLOCK = b"\x7f"


def background(colour):
    """The rest of the row on this colour; what follows is drawn in white until changed."""
    return mosaic(colour) + NEW_BG


def sixel(*pixels):
    """The mosaic character for a 2 x 3 cell, its pixels (left to right, top to bottom) 1 or 0."""
    bits = (1, 2, 4, 8, 16, 64)
    return 0x20 + sum(b for b, on in zip(bits, pixels) if on)


# A 3 x 5 font for the banner, drawn at twice its size in mosaic blocks.
FONT = {
    "R": ("110", "101", "110", "101", "101"), "M": ("101", "111", "111", "101", "101"),
    "F": ("111", "100", "110", "100", "100"), "E": ("111", "100", "110", "100", "111"),
    "4": ("101", "101", "111", "001", "001"), "8": ("111", "101", "111", "101", "111"),
    "0": ("111", "101", "101", "101", "111"), "Z": ("111", "001", "010", "100", "111"),
    " ": ("000",) * 5,
}


def big(text):
    """Mosaic rows that spell text: each letter 4 cells wide (one a gap), 4 rows high."""
    width = 8 * len(text)  # pixels: each font pixel is 2 x 2, each letter 3 + 1 font pixels wide
    grid = [[0] * width for _ in range(12)]
    for i, ch in enumerate(text):
        for y, line in enumerate(FONT[ch]):
            for x, on in enumerate(line):
                if on == "1":
                    for dy in (0, 1):
                        for dx in (0, 1):
                            grid[2 * y + dy + 1][8 * i + 2 * x + dx] = 1
    return [bytes(sixel(*(grid[3 * row + dy][2 * cell + dx] for dy in range(3) for dx in range(2)))
                  for cell in range(width // 2)) for row in range(4)]


def cells(row):
    """How many cells a row takes: each ESC and its letter take one."""
    return len(row) - row.count(ESC)


class Viewdata:
    """A few frames, enough to see the Prestel software work. As on Prestel: a number on an index page goes to that
    choice, *page# to a page, # to the next one, *# back, and 0 to the index."""

    NAME = "RMFE Viewdata"

    def __init__(self, directory=None):
        self.directory = directory or getattr(self, "directory", None) or Directory(default_services_file())
        self.page = 0
        self.history = []
        self.entry = None
        self.dial = None  # (name, host, port) the 480Z has chosen, for the caller to connect to
        self.form = None  # on pages 7-9: the fields still to key, and what has been keyed
        self.note = None  # a line for the directory page: what has just happened

    # ---- the frames ----

    def header(self, page):
        left = alpha("white") + self.NAME.encode()
        right = alpha("cyan") + f"{page}a".encode() + alpha("white") + b"  0p"
        return left + b" " * (COLS - 1 - cells(left) - cells(right)) + right

    @staticmethod
    def footer(text):
        return background("blue") + alpha("yellow") + text.encode()

    @staticmethod
    def rainbow():
        return b"".join(mosaic(c) + BLOCK * 4 for c in ("red", "yellow", "green", "cyan", "blue", "magenta",
                                                          "red")) + mosaic("yellow") + BLOCK

    def index(self):
        rows = [b"", self.rainbow()]
        rows += [background("blue") + mosaic("yellow") + b" " * 10 + art for art in big("RMFE")]
        rows += [self.rainbow(), b"",
                 alpha("cyan") + DOUBLE + b"   Floppy disc unit for the 480Z", b"",
                 alpha("white") + b"     Aux port test service", b""]
        for n, (colour, title) in enumerate((("yellow", "About this service"), ("yellow", "The disc unit"),
                                             ("green", "Characters"), ("green", "Colours and graphics"),
                                             ("magenta", "Test card"), ("cyan", "Online services")), start=1):
            dots = b"." * (26 - len(title))
            rows.append(alpha("white") + f"  {n}".encode() + alpha(colour) + title.encode() + alpha("blue") + dots
                        + alpha("white") + f"{n}".encode())
        return rows, self.footer(" Key a number, or *page#")

    def about(self):
        text = ("These frames come from rmfe-comms on",
                "the PC. They reach the 480Z through",
                "the unit's USB serial port, which is",
                "the disc unit's aux port: SIO channel",
                "A, run by the routine the Prestel",
                "software uploaded into the unit.",
                "",
                "Keys go back the same way, 75 baud",
                "from the 480Z, 1200 to it, as on a",
                "real Prestel line.")
        rows = [b"", alpha("yellow") + DOUBLE + b"About this service", b""]
        rows += [b" " + t.encode() for t in text]
        return rows, self.footer(" 0 Index  2 The disc unit  # Next")

    def disc_unit(self):
        rows = [b"", alpha("yellow") + DOUBLE + b"The disc unit", b""]
        rows += [b" " + t.encode() for t in (
            "The 480Z reaches its MD1 disc unit",
            "over a serial link. RMFloppyEmulator",
            "is the disc unit: it answers the",
            "480Z's commands from disc images on",
            "an SD card.",
            "")]
        floppy = ("111111111111111111",  # a 5.25 inch disc in its sleeve: hub, index hole, head slot
                  "111111100001111111",
                  "111111000000111111",
                  "111110001100011111",
                  "111110001100011111",
                  "111111000000111111",
                  "111111100001111110",
                  "111111111111111111",
                  "111111110011111111",
                  "111111110011111111",
                  "111111110011111111",
                  "111111111111111111")
        grid = [[int(ch) for ch in line] for line in floppy]
        for row in range(4):
            art = bytes(sixel(*(grid[3 * row + dy][2 * cell + dx] for dy in range(3) for dx in range(2)))
                        for cell in range(9))
            rows.append(b" " * 4 + mosaic("cyan") + art + alpha("white") + (b"   5.25 inch", b"   40 tracks",
                                                                           b"   double density", b"")[row])
        return rows, self.footer(" 0 Index  1 About  # Next")

    def characters(self):
        rows = [b"", alpha("green") + DOUBLE + b"Characters", b""]
        for lo in (0x20, 0x40, 0x60):
            rows.append(alpha("white") + bytes(range(lo, lo + 0x20)).replace(b"\x7f", b" "))
        rows += [b"", alpha("cyan") + b"Mosaics, joined and separated:"]
        for style in (CONTIGUOUS, SEPARATED):
            rows.append(mosaic("yellow") + style + bytes(range(0x20, 0x40)))
            rows.append(mosaic("yellow") + style + bytes(range(0x60, 0x80)))
        return rows, self.footer(" 0 Index  4 Colours  # Next")

    def colours(self):
        rows = [b"", alpha("green") + DOUBLE + b"Colours and graphics", b""]
        for c in COLOURS:
            rows.append(alpha(c) + c.ljust(8).encode() + mosaic(c) + BLOCK * 12 + SEPARATED + BLOCK * 12)
        rows += [b"", alpha("white") + b"Text " + FLASH + b"flashes" + STEADY + b" or is steady,",
                 alpha("yellow") + DOUBLE + b"is double height,", b"",
                 background("red") + alpha("yellow") + b"or sits on a background colour."]
        return rows, self.footer(" 0 Index  5 Test card  # Next")

    def test_card(self):
        bars = b"".join(mosaic(c) + BLOCK * 4 for c in ("white", "yellow", "cyan", "green", "magenta", "red",
                                                        "blue"))
        fine = mosaic("white") + bytes([sixel(1, 0, 1, 0, 1, 0)]) * 17 + bytes([sixel(1, 1, 0, 0, 1, 1),
                                                                                    sixel(0, 0, 1, 1, 0, 0)]) * 9
        rows = [b""] + [bars] * 7
        rows += [background("blue") + alpha("white") + DOUBLE + b"       TEST CARD   480Z", b""]
        rows += [fine, fine] + [bars] * 6
        return rows, self.footer(" 0 Index  6 Online services  # Next")

    def services(self):
        title = self.note or "Online services"
        self.note = None
        rows = [b"", alpha("cyan") + DOUBLE + title[:COLS - 3].encode(), b"",
                alpha("white") + b" Viewdata on the internet, reached", alpha("white") + b" through the PC.", b""]
        for n, (name, _, _, about) in enumerate(self.directory.all(), start=1):
            row = alpha("white") + f" {n}".encode() + alpha("yellow") + name[:16].ljust(16).encode() + alpha("cyan")
            rows.append(row + about[:COLS - 2 - cells(row)].encode())
        rows += [b"", alpha("green") + b" Key " + alpha("white") + b"*90#" + alpha("green") + b"there to come back.",
                 b"", alpha("white") + b" *7#" + alpha("cyan") + b"connect to an address",
                 alpha("white") + b" *8#" + alpha("cyan") + b"add a service   " + alpha("white") + b"*9#"
                 + alpha("cyan") + b"remove one"]
        return rows, self.footer(" Key a number to connect  0 Index")

    def calling(self, name, host, port):
        rows = [b"", b"", alpha("yellow") + DOUBLE + f" Connecting to {name}"[:COLS - 3].encode(), b"",
                alpha("cyan") + f" {host} port {port}"[:COLS - 2].encode()]
        return self.page_bytes(6, rows, self.footer(" Please wait"))

    def failed(self, name, why):
        rows = [b"", b"", alpha("red") + DOUBLE + f" {name} didn't answer"[:COLS - 3].encode(), b"",
                alpha("white") + f" {why}"[:COLS - 2].encode()]
        return self.page_bytes(6, rows, self.footer(" Key a number to try again  0 Index"))

    def back(self, name):
        """The directory again, after a service."""
        self.page = 6
        self.note = f"Back from {name}"
        rows, footer = self.services()
        return self.page_bytes(6, rows, footer)

    # ---- the forms: pages 7-9, keyed on the bottom row, each field ended with # ----

    FORMS = {
        7: ("Connect to an address", ["Address"],
            ["Key the address: a host, or host:port", "(telnet's port, 23, if none). Then #.",
             "", "Viewdata services speak raw TCP or", "telnet; either will do."]),
        8: ("Add a service", ["Name", "Address", "About"],
            ["Key its name, then its address (host", "or host:port), then a few words about",
             "it, each followed by #. It is kept on", "the PC, for next time."]),
        9: ("Remove a service", ["Number"],
            ["Key the number of a service you added,", "then #. The built-in ones stay."]),
    }
    FIELD_ROW = 12  # where the first keyed field is shown, two rows apart

    def form_frame(self, page):
        title, fields, text = self.FORMS[page]
        rows = [b"", alpha("cyan") + DOUBLE + title.encode(), b""] + [b" " + t.encode() for t in text]
        rows += [b""] * (self.FIELD_ROW - 1 - len(rows))
        for f in fields:
            rows += [alpha("yellow") + f"{f}:".encode(), b""]
        self.form = {"page": page, "fields": list(fields), "values": []}
        return rows, self.footer(" Key * to leave  ")

    def form_prompt(self):
        return self.bottom_row(f"{self.form['fields'][len(self.form['values'])]}: ")

    def at(self, row, col):
        return bytes([HOME]) + bytes([LF]) * row + b"\x09" * col

    def form_key(self, c, b):
        """A key while a form is on the screen: bytes to send."""
        form = self.form
        value = form.setdefault("value", "")
        if c in "#_" or b == CR:
            form["value"] = ""
            if not value:
                return self.form_prompt()
            n = len(form["values"])
            form["values"].append(value)
            shown = self.at(self.FIELD_ROW + 2 * n, 1 + len(form["fields"][n]) + 2) + alpha("white") + value.encode()
            if len(form["values"]) < len(form["fields"]):
                return shown + self.form_prompt()
            self.form = None
            return self.form_done(form["page"], form["values"])
        if b in (0x08, 0x7F):
            if value:
                form["value"] = value[:-1]
                return b"\x08 \x08"
            return b""
        if c == "*" and not value:
            self.form = None
            self.entry = ""
            return self.bottom_row("*")
        if " " <= c <= "~" and len(value) < COLS - 12:
            form["value"] = value + c
            return c.encode()
        return b""

    def form_done(self, page, values):
        if page == 7:
            address = parse_address(values[0])
            if not address:
                self.note = "Not an address"
                return self.go(6)
            self.dial = (f"{address[0]}", *address)
            return self.calling(*self.dial)
        if page == 8:
            address = parse_address(values[1])
            if not address:
                self.note = "Not an address"
            elif self.directory.full():
                self.note = "The list is full"
            else:
                self.directory.add(values[0], *address, values[2])
                self.note = f"Added {values[0]}"
            return self.go(6)
        n = int(values[0]) if values[0].isdigit() else 0
        name = self.directory.remove(n)
        self.note = f"Removed {name}" if name else "Only added ones go"
        return self.go(6)

    def missing(self, page):
        rows = [b"", b"", alpha("red") + DOUBLE + f" Page {page} not found".encode(), b"",
                alpha("white") + b" Key 0 for the index."]
        return rows, self.footer(" 0 Index")

    PAGES = {0: index, 1: about, 2: disc_unit, 3: characters, 4: colours, 5: test_card, 6: services}
    LAST = 6

    def frame(self, page):
        self.form = None
        if page in self.FORMS:
            rows, footer = self.form_frame(page)
            return self.page_bytes(page, rows, footer) + self.form_prompt()
        maker = self.PAGES.get(page)
        rows, footer = maker(self) if maker else self.missing(page)
        return self.page_bytes(page, rows, footer)

    def page_bytes(self, page, rows, footer):
        rows = [self.header(page)] + rows
        rows = rows[:ROWS - 1] + [b""] * (ROWS - 1 - len(rows))
        out = bytearray([CLS, CURSOR_OFF])
        for row in rows:
            assert cells(row) < COLS, (page, row)
            out += row + b"\r\n"
        out += footer + bytes([CURSOR_ON])
        return bytes(out)

    def bottom_row(self, text):
        """Writes text on the bottom row, as Prestel shows what is keyed, and leaves the cursor after it."""
        return bytes([HOME]) + bytes([LF]) * (ROWS - 1) + alpha("white") + text.encode() + b" " * (
            COLS - 2 - len(text)) + bytes([CR]) + b"\x09" * (1 + len(text))

    def go(self, page, remember=True):
        if remember and page != self.page:
            self.history.append(self.page)
        self.page = page
        return self.frame(page)

    def start(self):
        self.__init__()
        return self.frame(0)

    def key(self, data):
        out = bytearray()
        for b in data:
            b &= 0x7F
            c = chr(b)
            if self.form:
                out += self.form_key(c, b)
                if self.dial:
                    break
            elif c == "*":
                self.entry = ""
                out += self.bottom_row("*")
            elif self.entry is not None and c.isdigit():
                self.entry += c
                out += c.encode("ascii")
            elif c in "#_":  # # (shown as _ on some keyboards) sends the page or goes on
                entry, self.entry = self.entry, None
                if entry:
                    out += self.go(int(entry))
                elif entry == "" and self.history:  # *#: back
                    out += self.go(self.history.pop(), remember=False)
                else:
                    out += self.go(self.page + 1 if self.page < self.LAST else 0)
            elif c.isdigit():  # a choice from the frame: an index's number, or 0 for the index
                n = int(c)
                services = self.directory.all()
                if self.page == 6 and 1 <= n <= len(services):
                    self.dial = services[n - 1][:3]
                    out += self.calling(*self.dial)
                    break
                if n == 0 or (self.page == 0 and n in self.PAGES):
                    out += self.go(n)
                elif self.page != 0 and n in self.PAGES:
                    out += self.go(n)
        return bytes(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", help="the aux port's serial device (default: found by its USB name)")
    ap.add_argument("--pace", metavar="RX/TX", help="baud rates to pace at, the 480Z's receive/send (e.g. 1200/75)")
    ap.add_argument("--log", help="append everything, both ways, to this file, hex, with times")
    ap.add_argument("--services", help="viewdata: the file for services added from the 480Z (default: "
                                       "rmfe-comms/services.json in your config folder, or $RMFE_COMMS_SERVICES)")
    sub = ap.add_subparsers(dest="mode", required=True)
    sub.add_parser("term")
    pr = sub.add_parser("print")
    pr.add_argument("file")
    sub.add_parser("viewdata")
    tc = sub.add_parser("tcp")
    tc.add_argument("address", metavar="HOST:PORT")
    args = ap.parse_args()

    rx_baud = tx_baud = 0
    if args.pace:
        rx_baud, tx_baud = (int(x) for x in args.pace.split("/"))
    to_480z, from_480z = Pacer(rx_baud), Pacer(tx_baud)

    # Opening raises DTR, which is how the firmware knows a program is listening: it drops what the 480Z sends
    # while the port is closed.
    port = serial.Serial(args.port or find_port(), timeout=0)
    try:
        port.cd
        has_lines = True
    except OSError:  # a port without modem lines (a pty, say): always connected
        has_lines = False
    log = open(args.log, "a") if args.log else None
    start = time.monotonic()

    def note(direction, data):
        if log and data:
            log.write(f"{time.monotonic() - start:10.3f} {direction} {data.hex(' ')}\n")
            log.flush()

    sel = selectors.DefaultSelector()
    sel.register(port, selectors.EVENT_READ, "port")
    stdin_fd = sys.stdin.fileno()
    saved = None
    sock = telnet = view = printer = None
    online = None  # in viewdata: the name of the service the 480Z is connected to
    keyed = bytearray()  # what the 480Z keyed while online, for spotting the log-off

    if args.mode == "term":
        if os.isatty(stdin_fd):
            saved = termios.tcgetattr(stdin_fd)
            tty.setraw(stdin_fd)
        sel.register(stdin_fd, selectors.EVENT_READ, "stdin")
        print("rmfe-comms: terminal; Ctrl-] quits\r", file=sys.stderr)
    elif args.mode == "print":
        printer = open(args.file, "ab")
    elif args.mode == "viewdata":
        view = Viewdata(Directory(args.services or default_services_file()))
        print("rmfe-comms: viewdata; waiting for the 480Z to open the line", file=sys.stderr)
    elif args.mode == "tcp":
        host, _, p = args.address.rpartition(":")
        sock = socket.create_connection((host, int(p)))
        sock.setblocking(False)
        telnet = Telnet(sock)
        sel.register(sock, selectors.EVENT_READ, "tcp")

    def from_unit(data):
        """What the 480Z sent, once its line has carried it."""
        note(">", data)
        if args.mode == "term":
            os.write(sys.stdout.fileno(), data)
        elif printer:
            printer.write(data)
            printer.flush()
            os.write(sys.stdout.fileno(), data)
        elif view and online:
            sock.sendall(Telnet.escape(data))
            keyed.extend(data)
            del keyed[:-len(LOG_OFF)]
            if bytes(b & 0x7F for b in keyed) == LOG_OFF:
                hang_up("logged off")
        elif view:
            to_480z.add(view.key(data))
            if view.dial:
                dial(view.dial)
        elif sock:
            sock.sendall(Telnet.escape(data))

    def dial(target):
        """Connects to an online service, for viewdata."""
        nonlocal sock, telnet, online
        view.dial = None
        name, host, p = target
        print(f"rmfe-comms: connecting to {name}, {host}:{p}\r", file=sys.stderr)
        try:
            sock = socket.create_connection((host, p), timeout=15)
        except OSError as e:
            print(f"rmfe-comms: {name}: {e}\r", file=sys.stderr)
            to_480z.add(view.failed(name, str(e)))
            return
        sock.setblocking(False)
        telnet = Telnet(sock)
        sel.register(sock, selectors.EVENT_READ, "tcp")
        online = name
        keyed.clear()

    def hang_up(why):
        """Leaves an online service, for viewdata: back to the directory unless the line has gone."""
        nonlocal sock, online
        if not online:
            return
        print(f"rmfe-comms: {online}: {why}\r", file=sys.stderr)
        sel.unregister(sock)
        sock.close()
        name, sock, online = online, None, None
        to_480z.queue.clear()
        if carrier:
            to_480z.add(view.back(name))

    carrier, next_look = False, 0.0

    def look_at_carrier(now):
        """DCD: the 480Z has opened the line, or it has been closed for a while (the call is over)."""
        nonlocal carrier
        up = port.cd if has_lines else True
        if up == carrier:
            return
        carrier = up
        note("!", b"\x01" if up else b"\x00")
        print(f"rmfe-comms: the 480Z has {'opened' if up else 'closed'} the line\r", file=sys.stderr)
        if view:
            hang_up("the 480Z closed the line")
            to_480z.queue.clear()  # the line was dropped, or this is a new call
            if up:
                to_480z.next = now + 0.5  # as a host answering
                to_480z.add(view.start())

    def send_to_unit(data, now):
        """Writes without blocking: when nothing on the unit reads the port (the 480Z reset in the middle of a
        call, say), a blocking write would stop everything, the carrier's watch with it. What doesn't fit waits."""
        try:
            n = os.write(port.fd, data)
        except BlockingIOError:
            n = 0
        except OSError as e:
            raise serial.SerialException(str(e)) from e
        note("<", data[:n])
        if n < len(data):
            to_480z.put_back(data[n:], now)

    def reopen():
        """The port has gone (the unit unplugged or reset, or rejoining the bus after an eject): wait for it."""
        nonlocal port, carrier
        sel.unregister(port)
        try:
            port.close()
        except OSError:
            pass
        print("rmfe-comms: the aux port has gone; waiting for it to come back\r", file=sys.stderr)
        if carrier:
            carrier = False
            if view:
                hang_up("the aux port went")
            to_480z.queue.clear()
        while True:
            time.sleep(1)
            device = args.port if args.port and os.path.exists(args.port) else find_port(quiet=True)
            if device:
                try:
                    port = serial.Serial(device, timeout=0)
                    break
                except OSError:
                    pass
        sel.register(port, selectors.EVENT_READ, "port")
        print(f"rmfe-comms: the aux port is back ({device})\r", file=sys.stderr)

    try:
        while True:
            try:
                now = time.monotonic()
                if now >= next_look:
                    look_at_carrier(now)
                    next_look = now + CARRIER_POLL
                out = to_480z.due(now)
                if out:
                    send_to_unit(out, now)
                sent = from_480z.due(now)
                if sent:
                    from_unit(sent)
                waits = [w for w in (to_480z.wait(now), from_480z.wait(now)) if w is not None]
                for key, _ in sel.select(min(waits + [max(0.0, next_look - now)])):
                    if key.data == "port":
                        data = port.read(4096)
                        if data:
                            from_480z.add(data)
                    elif key.data == "stdin":
                        data = os.read(stdin_fd, 1024)
                        if b"\x1d" in data or not data:
                            return
                        to_480z.add(data)
                    elif key.data == "tcp":
                        try:
                            data = sock.recv(4096)
                        except OSError as e:
                            data = b""
                            print(f"rmfe-comms: {e}\r", file=sys.stderr)
                        if not data and online:
                            hang_up("the service hung up")
                            continue
                        if not data:
                            print("\r\nrmfe-comms: the service hung up\r", file=sys.stderr)
                            return
                        to_480z.add(telnet.filter(data))
            except serial.SerialException:
                reopen()
    except KeyboardInterrupt:
        pass
    finally:
        if saved:
            termios.tcsetattr(stdin_fd, termios.TCSADRAIN, saved)
        port.close()


if __name__ == "__main__":
    main()

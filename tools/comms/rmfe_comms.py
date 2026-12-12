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
  print                a printer: everything the 480Z sends goes to Papyrium, the virtual printer, found on the
                       network (it advertises itself with --advertise) or on this computer
  print --to HOST[:PORT]  the same, to the Papyrium (or raw port-9100 printer) at HOST (port 9100 by default)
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
import re
import select
import selectors
import socket
import sys
import threading
import time
from pathlib import Path

if os.name == "nt":
    import msvcrt
else:
    import termios
    import tty

import serial
import serial.tools.list_ports

USB_NAME = "RMFloppyEmulator aux port"
BITS_PER_CHAR = 10  # start, 7 data, parity, stop (Prestel); 8N2 has 11, near enough

# Prestel's control codes (BT's Prestel terminal specification): what the viewdata mode sends.
WRITE_TIMEOUT = 2.0  # Windows: a write to the aux port that takes longer than this is abandoned
PROMPT_WAIT = 0.3  # a text service's partial line is shown once it has sent nothing for this long
BLOCKED_RETRY = 0.05  # seconds before trying again when the port can take no more
CARRIER_POLL = 0.25  # seconds between looks at DCD, which the firmware raises while the 480Z has the line open

# Viewdata (Prestel) control codes: the screen is 40 x 24, and a colour or other change takes a cell of its own.
CLS, HOME, CR, LF, CURSOR_ON, CURSOR_OFF, ESC = 0x0C, 0x1E, 0x0D, 0x0A, 0x11, 0x14, 0x1B
COLOURS = ("red", "green", "yellow", "blue", "magenta", "cyan", "white")
COLS, ROWS = 40, 24
# Viewdata's character set differs from ASCII at a few codes: 23 is the pound sign, and # is at 5F (where ASCII has
# the underline). Text is sent through this; mosaic graphics, where those codes are blocks, aren't.
VIEWDATA_CHARS = str.maketrans({"#": "\x5f", "\u00a3": "\x23"})


def vd(text):
    """Text in viewdata's character set."""
    return text.translate(VIEWDATA_CHARS).encode("ascii", "replace")
LOG_OFF = b"*90#"  # Prestel's log-off: back from an online service to the directory

# Viewdata services on the internet, all answering on 2026-12-11 (Shades on 2026-12-12). Addresses change: the
# community's lists (the Telstar pages at glasstty.com, telnetbbsguide.com) have the latest. Services added from
# the 480Z (page *8#) are kept in the services file (Directory).
# A service is viewdata (its frames go to the 480Z as they come) or text (a line-by-line service, such as a MUD,
# shown through TextScreen).
VIEWDATA, TEXT = "viewdata", "text"
SERVICES = (
    ("Telstar", "glasstty.com", 6502, "Prestel-like", VIEWDATA),
    ("CCl4", "fish.ccl4.org", 23, "\"Solvent Abuse\"", VIEWDATA),
    ("Night Owl", "nightowlbbs.ddns.net", 6400, "BBC Master BBS", VIEWDATA),
    ("The Gongpit", "bbs.gongpit.com", 2323, "Micronet-style", VIEWDATA),
    ("Shades", "games.world.co.uk", 23, "Micronet's MUD", TEXT),  # answering 2026-12-12; shades.thestrongs.org
)
MAX_SERVICES = 9  # keyed 1-9 on the directory page
TELNET_PORT = 23

# The printer: Papyrium (github.com/rob-smallshire/papyrium), a virtual printer that takes raw bytes on TCP, as a
# port-9100 network printer does, and prints them as PNG and PDF.
RAW_PRINTER_PORT = 9100
PRINTER_TYPE = "_pdl-datastream._tcp.local."  # how Papyrium advertises itself (--advertise), as network printers do
PAPYRIUM_TYPE = "_papyrium._tcp.local."  # advertised by early versions of papyrium-pico-bridge's helper
FIND_WAIT = 3.0  # seconds to look for an advertised Papyrium
PRINTER_IDLE = 10.0  # seconds without printing before the connection is let go (Papyrium reads one at a time)
PRINTER_RETRY = 5.0  # seconds between tries at a printer that can't be reached
PRINTER_BUSY = 0.05  # seconds before trying again when the printer takes no more for now
CONNECT_TIMEOUT = 5.0


def default_services_file():
    """Where services added from the 480Z are kept: $RMFE_COMMS_SERVICES, else the user's config folder."""
    if os.environ.get("RMFE_COMMS_SERVICES"):
        return Path(os.environ["RMFE_COMMS_SERVICES"])
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA", Path.home()))
    else:
        base = Path(os.environ.get("XDG_CONFIG_HOME") or Path.home() / ".config")
    return base / "rmfe-comms" / "services.json"


def parse_address(text, default_port=TELNET_PORT):
    """host, host:port or host port: (host, port), or None if it isn't one."""
    text = text.strip()
    host, port = text, default_port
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
                kind = TEXT if e.get("kind") == TEXT else VIEWDATA
                self.added.append((str(e["name"]), str(e["host"]), int(e["port"]), str(e.get("about", "")), kind))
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
        tmp.write_text(json.dumps([{"name": n, "host": h, "port": p, "about": a, "kind": k}
                                   for n, h, p, a, k in self.added], indent=2) + "\n")
        tmp.replace(self.path)

    def add(self, name, host, port, about, kind=VIEWDATA):
        self.added.append((name, host, port, about, kind))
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


class Events:
    """Waits for something to read: the aux port, the keyboard (in term mode) or a service's socket.

    On Linux, select() waits on them all. macOS's default selector, kqueue, can't watch a serial port, so select() is
    used there too. Windows' select() takes only sockets, so sockets are waited on in short slices, and the port
    (and keyboard) looked at in between."""

    SLICE = 0.01

    def __init__(self):
        self.polling = os.name == "nt"
        self.sel = None if self.polling else selectors.SelectSelector()
        self.items = {}  # what is watched -> what it is: "port", "stdin" or "tcp"
        self.keys = None  # on Windows, keys from a pipe, gathered by a thread

    def register(self, obj, what):
        self.items[obj] = what
        if self.polling and what == "stdin" and not sys.stdin.isatty():
            self.keys = Keys()
        elif not self.polling:
            self.sel.register(obj, selectors.EVENT_READ, what)

    def unregister(self, obj):
        self.items.pop(obj, None)
        if self.sel:
            self.sel.unregister(obj)

    def select(self, timeout):
        """What is ready to read: a list of "port", "stdin" and "tcp"."""
        if not self.polling:
            return [key.data for key, _ in self.sel.select(timeout)]
        end = time.monotonic() + timeout
        while True:
            ready = []
            for obj, what in self.items.items():
                if what == "port" and obj.in_waiting:
                    ready.append(what)
                elif what == "stdin" and (self.keys.ready() if self.keys else msvcrt.kbhit()):
                    ready.append(what)
            sockets = [obj for obj, what in self.items.items() if what == "tcp"]
            wait = 0.0 if ready else max(0.0, min(self.SLICE, end - time.monotonic()))
            if sockets:
                ready += ["tcp" for _ in select.select(sockets, [], [], wait)[0]]
            elif wait:
                time.sleep(wait)
            if ready or time.monotonic() >= end:
                return ready

    def read_keys(self, fd):
        """The keys waiting (b"" at the end of piped input)."""
        if not self.polling:
            return os.read(fd, 1024)
        if self.keys:
            return self.keys.take()
        out = bytearray()
        while msvcrt.kbhit():
            c = msvcrt.getch()
            if c in (b"\x00", b"\xe0"):  # a function or arrow key: its second byte says which; neither is sent
                msvcrt.getch()
            else:
                out += c
        return bytes(out)


class Keys:
    """Windows: piped input, read by a thread, since select() can't wait on a pipe there."""

    def __init__(self):
        self.lock = threading.Lock()
        self.data = bytearray()
        self.ended = False
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                chunk = os.read(sys.stdin.fileno(), 1024)  # not sys.stdin's buffer: its lock would stop the exit
            except OSError:
                chunk = b""
            with self.lock:
                if not chunk:
                    self.ended = True
                    return
                self.data += chunk

    def ready(self):
        with self.lock:
            return bool(self.data) or self.ended

    def take(self):
        with self.lock:
            out, self.data = bytes(self.data), bytearray()
            return out


def find_papyrium(wait=FIND_WAIT):
    """A Papyrium printer advertised on the network: (name, its addresses, port), or None. Papyrium advertises as a network
    printer does, so a printer is taken only if "Papyrium" is in its name or its TXT record: a real printer must
    never be sent what the 480Z prints for another. Needs zeroconf; None without it."""
    try:
        from zeroconf import IPVersion, ServiceBrowser, Zeroconf
    except ImportError:
        return None
    seen = []  # (type, name) as they are heard; resolved here, not in zeroconf's thread

    class Listener:
        def add_service(self, zc, type_, name):
            seen.append((type_, name))

        def update_service(self, zc, type_, name):
            pass

        def remove_service(self, zc, type_, name):
            pass

    zc = Zeroconf(ip_version=IPVersion.V4Only)
    try:
        browsers = [ServiceBrowser(zc, t, Listener()) for t in (PRINTER_TYPE, PAPYRIUM_TYPE)]
        done, end = 0, time.monotonic() + wait
        while time.monotonic() < end:
            while done < len(seen):
                type_, name = seen[done]
                done += 1
                info = zc.get_service_info(type_, name, timeout=1500)
                if not info or not info.port:
                    continue
                txt = " ".join(str(v) for v in (info.properties or {}).values())
                if type_ != PAPYRIUM_TYPE and "papyrium" not in (name + txt).lower():
                    continue
                hosts = (tuple(info.parsed_addresses(IPVersion.V4Only) + info.parsed_addresses(IPVersion.V6Only))
                         or ((info.server or "").rstrip("."),))
                if hosts[0]:
                    return name[:-len(type_) - 1] if name.endswith("." + type_) else name, hosts, info.port
            time.sleep(0.05)
        for b in browsers:
            b.cancel()
    finally:
        zc.close()
    return None


class Printer:
    """Papyrium, or any printer that takes raw bytes on TCP: sent what the 480Z prints.

    It connects when there is something to print and lets go once printing stops, since Papyrium reads one
    connection at a time (a disconnect doesn't end its job: it ends a job after a few seconds without bytes). What
    can't go yet waits here, and goes when the printer can be reached. Without an address, the printer is a Papyrium
    advertised on the network, else one on this computer."""

    def __init__(self, address=None):
        self.address = address  # (host, port), or None: found
        self.where = None  # (name, addresses, port) of the printer in use
        self.sock = None
        self.waiting = bytearray()
        self.sent = 0  # on this connection
        self.last = 0.0  # when something last went
        self.retry_at = 0.0
        self.failing = False  # said so already

    def add(self, data):
        self.waiting += data

    def wait(self, now):
        """Seconds until work() has something to do, or None."""
        if self.waiting:
            return max(0.0, self.retry_at - now)
        if self.sock:
            return max(0.0, self.last + PRINTER_IDLE - now)
        return None

    def work(self, now):
        """Sends what is waiting, as much as the printer takes now, and lets go of an idle connection."""
        if self.sock and not self.waiting and now >= self.last + PRINTER_IDLE:
            self.close()
        if not self.waiting or now < self.retry_at:
            return
        if self.sock and self.hung_up():
            self.close()
        if not self.sock:
            why = self.connect()
            if why:
                if not self.failing:
                    print(f"rmfe-comms: {why}; trying again every {PRINTER_RETRY:.0f} s "
                          f"({len(self.waiting)} bytes waiting)\r", file=sys.stderr)
                    self.failing = True
                self.retry_at = time.monotonic() + PRINTER_RETRY
                return
        try:
            n = self.sock.send(self.waiting)
        except (BlockingIOError, socket.timeout):
            n = 0
        except OSError as e:
            print(f"rmfe-comms: {self.where[0]}: {e}\r", file=sys.stderr)
            self.close()
            self.where = None if not self.address else self.where  # found again: it may have moved
            return
        del self.waiting[:n]
        self.sent += n
        self.last = time.monotonic()
        if self.waiting:
            self.retry_at = self.last + PRINTER_BUSY

    def connect(self):
        """Connects to the printer: None, or why it couldn't."""
        if self.address:
            host, port = self.address
            self.where = (f"{host}:{port}", (host,), port)
        elif not self.where:
            self.where = find_papyrium()
        found = self.where is not None
        name, hosts, port = self.where or ("Papyrium on this computer", ("localhost",), RAW_PRINTER_PORT)
        for host in hosts:  # an advertised printer gives every address it has, some unreachable from here
            try:
                self.sock = socket.create_connection((host, port), timeout=CONNECT_TIMEOUT)
                break
            except OSError as e:
                why = e
        else:
            if self.address or found:
                if not self.address:
                    self.where = None  # looked for again next time: it may have moved
                return f"printer {name} ({', '.join(hosts)}, port {port}): {why}"
            return f"no Papyrium advertised on the network, nor one on this computer (localhost:{port}: {why})"
        self.sock.setblocking(False)
        self.where, self.sent, self.failing = (name, (host,), port), 0, False
        print(f"rmfe-comms: printing on {name} ({host}:{port})\r", file=sys.stderr)
        return None

    def hung_up(self):
        """The printer has closed the connection (it sends nothing otherwise; what it might send is dropped)."""
        try:
            if not select.select([self.sock], [], [], 0)[0]:
                return False
            return self.sock.recv(4096) == b""
        except (BlockingIOError, socket.timeout):
            return False
        except OSError:
            return True

    def close(self):
        if self.sock:
            self.sock.close()
            self.sock = None
            print(f"rmfe-comms: {self.sent} bytes sent to {self.where[0]}\r", file=sys.stderr)


def open_port(device):
    """The aux port: a device (COM3, /dev/ttyACM0, /dev/cu.usbmodem1101) or a pyserial URL such as socket://host:port.
    Reads never wait. Writes go through send_to_unit."""
    port = serial.serial_for_url(device, timeout=0, write_timeout=WRITE_TIMEOUT if os.name == "nt" else None)
    if os.name != "nt" and getattr(port, "fd", None) is not None:
        os.set_blocking(port.fd, False)
    return port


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
        self.dial = None  # (name, host, port, kind) the 480Z has chosen, for the caller to connect to
        self.form = None  # on pages 7-9: the fields still to key, and what has been keyed
        self.note = None  # a line for the directory page: what has just happened

    # ---- the frames ----

    def header(self, page):
        left = alpha("white") + vd(self.NAME)
        right = alpha("cyan") + vd(f"{page}a") + alpha("white") + b"  0p"
        return left + b" " * (COLS - 1 - cells(left) - cells(right)) + right

    @staticmethod
    def footer(text):
        return background("blue") + alpha("yellow") + vd(text)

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
            rows.append(alpha("white") + vd(f"  {n}") + alpha(colour) + vd(title) + alpha("blue") + dots
                        + alpha("white") + vd(f"{n}"))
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
        rows += [b" " + vd(t) for t in text]
        return rows, self.footer(" 0 Index  2 The disc unit  # Next")

    def disc_unit(self):
        rows = [b"", alpha("yellow") + DOUBLE + b"The disc unit", b""]
        rows += [b" " + vd(t) for t in (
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
            rows.append(alpha(c) + vd(c.ljust(8)) + mosaic(c) + BLOCK * 12 + SEPARATED + BLOCK * 12)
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
        rows = [b"", alpha("cyan") + DOUBLE + vd(title[:COLS - 3]), b"",
                alpha("white") + b" Viewdata on the internet, reached", alpha("white") + b" through the PC.", b""]
        for n, (name, _, _, about, _) in enumerate(self.directory.all(), start=1):
            row = alpha("white") + vd(f" {n}") + alpha("yellow") + vd(name[:16].ljust(16)) + alpha("cyan")
            rows.append(row + vd(about[:COLS - 2 - cells(row)]))
        rows += [b"", alpha("green") + b" Key " + alpha("white") + b"*90\x5f" + alpha("green") + b"there to come back.",
                 b"", alpha("white") + b" *7\x5f" + alpha("cyan") + b"connect to an address",
                 alpha("white") + b" *8\x5f" + alpha("cyan") + b"add a service   " + alpha("white") + b"*9\x5f"
                 + alpha("cyan") + b"remove one"]
        return rows, self.footer(" Key a number to connect  0 Index")

    def calling(self, name, host, port):
        rows = [b"", b"", alpha("yellow") + DOUBLE + vd(f" Connecting to {name}"[:COLS - 3]), b"",
                alpha("cyan") + vd(f" {host} port {port}"[:COLS - 2])]
        return self.page_bytes(6, rows, self.footer(" Please wait"))

    def failed(self, name, why):
        rows = [b"", b"", alpha("red") + DOUBLE + vd(f" {name} didn't answer"[:COLS - 3]), b"",
                alpha("white") + vd(f" {why}"[:COLS - 2])]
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
        8: ("Add a service", ["Name", "Address", "About", "V or T"],
            ["Key its name, its address (host or", "host:port), a few words about it, and",
             "V for viewdata or T for text (a MUD,", "say), each followed by #. It is kept",
             "on the PC, for next time."]),
        9: ("Remove a service", ["Number"],
            ["Key the number of a service you added,", "then #. The built-in ones stay."]),
    }
    FIELD_ROW = 12  # where the first keyed field is shown, two rows apart

    def form_frame(self, page):
        title, fields, text = self.FORMS[page]
        rows = [b"", alpha("cyan") + DOUBLE + vd(title), b""] + [b" " + vd(t) for t in text]
        rows += [b""] * (self.FIELD_ROW - 1 - len(rows))
        for f in fields:
            rows += [alpha("yellow") + vd(f"{f}:"), b""]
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
            shown = self.at(self.FIELD_ROW + 2 * n, 1 + len(form["fields"][n]) + 2) + alpha("white") + vd(value)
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
            return vd(c)
        return b""

    def form_done(self, page, values):
        if page == 7:
            address = parse_address(values[0])
            if not address:
                self.note = "Not an address"
                return self.go(6)
            self.dial = (f"{address[0]}", *address, VIEWDATA)
            return self.calling(*self.dial[:3])
        if page == 8:
            address = parse_address(values[1])
            if not address:
                self.note = "Not an address"
            elif self.directory.full():
                self.note = "The list is full"
            else:
                kind = TEXT if values[3].strip().upper().startswith("T") else VIEWDATA
                self.directory.add(values[0], *address, values[2], kind)
                self.note = f"Added {values[0]}"
            return self.go(6)
        n = int(values[0]) if values[0].isdigit() else 0
        name = self.directory.remove(n)
        self.note = f"Removed {name}" if name else "Only added ones go"
        return self.go(6)

    def missing(self, page):
        rows = [b"", b"", alpha("red") + DOUBLE + vd(f" Page {page} not found"), b"",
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
        return bytes([HOME]) + bytes([LF]) * (ROWS - 1) + alpha("white") + vd(text) + b" " * (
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
                    name, host, port, _, kind = services[n - 1]
                    self.dial = (name, host, port, kind)
                    out += self.calling(name, host, port)
                    break
                if n == 0 or (self.page == 0 and n in self.PAGES):
                    out += self.go(n)
                elif self.page != 0 and n in self.PAGES:
                    out += self.go(n)
        return bytes(out)


class TextScreen:
    """A line-by-line text service (a MUD, say) on the 480Z's viewdata screen, which has 40 columns, no scrolling and
    no line editing. Row 0 is a title, rows 1-22 the service's text, word-wrapped and started again from the top
    (with the last lines kept) when full, and row 23 the line being keyed: shown as it is keyed, with backspace, and
    sent on Return or _ (the viewdata keyboard's #)."""

    WIDTH = COLS - 1  # never the last column, which would wrap the cursor
    FIRST, LAST, INPUT = 1, ROWS - 2, ROWS - 1
    KEEP = 2  # lines carried over when the screen starts again
    PROMPT = alpha("yellow") + b">"
    MAX_LINE = 120
    # Viewdata's character set puts other characters at these codes (the pound sign at 23, # at 5F, and so on).
    CHARS = str.maketrans({"#": "\x5f", "\u00a3": "\x23", "_": "-", "[": "(", "]": ")", "{": "(", "}": ")",
                           "|": "!", "\\": "/", "~": "-", "`": "'", "^": "\x5e"})
    ENTER = (CR, LF, 0x5F)  # Return, or the viewdata # (_ on the 480Z's keyboard)
    ERASE = (0x08, 0x7F)

    def __init__(self, name):
        self.name = name
        self.row = self.FIRST  # the next row to write
        self.shown = []  # the lines on the screen now
        self.partial = ""  # text received without its end of line yet
        self.line = ""  # what is being keyed

    def title(self):
        right = b"*90\x5f leaves "
        left = background("blue") + alpha("yellow") + self.name[:24].translate(self.CHARS).encode("ascii", "replace")
        return left + b" " * (COLS - 1 - cells(left) - len(right)) + right

    def input_room(self):
        return self.WIDTH - cells(self.PROMPT) - 1

    def input_row(self):
        """Row 23 redrawn: the prompt and the end of the line being keyed, the cursor after it."""
        shown = self.line[-self.input_room():].translate(self.CHARS).encode("ascii", "replace")
        cursor = cells(self.PROMPT) + 1 + len(shown)
        return (bytes([HOME]) + bytes([LF]) * self.INPUT + self.PROMPT + b" " + shown
                + b" " * (self.input_room() - len(shown)) + bytes([CR]) + b"\x09" * cursor)

    def start(self):
        self.row, self.shown = self.FIRST, []
        return bytes([CLS, CURSOR_ON]) + self.title() + self.input_row()

    @staticmethod
    def clean(text):
        """The service's text without its terminal codes (ANSI's ESC [ ... and others), tabs as spaces."""
        text = re.sub(r"\x1b\[[0-9;?]*[ -/]*[@-~]|\x1b[@-_]", "", text)
        text = text.replace("\r\n", "\n").replace("\n\r", "\n").replace("\r", "\n").expandtabs(8)
        return "".join(c for c in text if c == "\n" or " " <= c <= "~" or c == "\u00a3")

    @classmethod
    def wrap(cls, line):
        """A line as rows of at most WIDTH, broken at spaces where it can be."""
        rows = []
        while len(line) > cls.WIDTH:
            cut = line.rfind(" ", 0, cls.WIDTH + 1)
            if cut <= 0:
                cut = cls.WIDTH
            rows.append(line[:cut].rstrip())
            line = line[cut:].lstrip()
        rows.append(line)
        return rows

    def show(self, lines):
        """The rows to write for these lines, starting the screen again when it fills."""
        out = bytearray()
        for line in lines:
            for row in self.wrap(line):
                if self.row > self.LAST:
                    kept = self.shown[-self.KEEP:]
                    out += bytes([CLS]) + self.title()
                    self.row, self.shown = self.FIRST, []
                    for k in kept:
                        out += bytes([HOME]) + bytes([LF]) * self.row + alpha("cyan") + k
                        self.shown.append(k)
                        self.row += 1
                text = row.translate(self.CHARS).encode("ascii", "replace")
                out += bytes([HOME]) + bytes([LF]) * self.row + text
                self.shown.append(text)
                self.row += 1
        return bytes(out)

    def feed(self, data):
        """Text from the service: the screen's bytes for its complete lines (a partial one waits for flush())."""
        text = self.partial + self.clean(data.decode("latin-1"))
        *lines, self.partial = text.split("\n")
        if not lines:
            return b""
        return self.show(lines) + self.input_row()

    def flush(self):
        """A partial line shown as it is (a prompt waiting for an answer, say)."""
        if not self.partial:
            return b""
        line, self.partial = self.partial, ""
        return self.show([line]) + self.input_row()

    def key(self, data):
        """Keys from the 480Z: (bytes for its screen, a line for the service or None, whether it logs off)."""
        out, send = bytearray(), None
        for b in data:
            b &= 0x7F
            if b in self.ENTER:
                line, self.line = self.line, ""
                if line.strip() == LOG_OFF[:-1].decode():
                    return bytes(out), None, True
                send = (send or "") + line + "\r\n"
                out += self.input_row()
            elif b in self.ERASE:
                if self.line:
                    self.line = self.line[:-1]
                    out += self.input_row() if len(self.line) >= self.input_room() else b"\x08 \x08"
            elif 0x20 <= b < 0x7F and len(self.line) < self.MAX_LINE:
                self.line += chr(b)
                if len(self.line) > self.input_room():
                    out += self.input_row()
                else:
                    out += chr(b).translate(self.CHARS).encode("ascii", "replace")
        return bytes(out), send, False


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
    pr.add_argument("file", nargs="?", help="append to this file (default: print on Papyrium)")
    pr.add_argument("--to", metavar="HOST[:PORT]", help="the printer's address (default: a Papyrium found on the "
                                                         "network, else one on this computer)")
    sub.add_parser("viewdata")
    tc = sub.add_parser("tcp")
    tc.add_argument("address", metavar="HOST:PORT")
    args = ap.parse_args()
    to = None
    if args.mode == "print" and args.to:
        if args.file:
            ap.error("print: a FILE or --to, not both")
        to = parse_address(args.to, RAW_PRINTER_PORT)
        if not to:
            ap.error(f"print: --to {args.to}: not HOST or HOST:PORT")

    rx_baud = tx_baud = 0
    if args.pace:
        rx_baud, tx_baud = (int(x) for x in args.pace.split("/"))
    to_480z, from_480z = Pacer(rx_baud), Pacer(tx_baud)

    # Opening raises DTR, which is how the firmware knows a program is listening: it drops what the 480Z sends
    # while the port is closed.
    port = open_port(args.port or find_port())
    try:
        port.cd
        has_lines = True
    except OSError:  # a port without modem lines (a pty, say): always connected
        has_lines = False
    log = open(args.log, "a") if args.log else None
    start = time.monotonic()

    def note(direction, data):
        if log and data:
            text = data.decode(errors="replace") if direction == "x" else data.hex(" ")  # x: the port, in words
            log.write(f"{time.monotonic() - start:10.3f} {direction} {text}\n")
            log.flush()

    sel = Events()
    sel.register(port, "port")
    stdin_fd = sys.stdin.fileno()
    saved = None
    sock = telnet = view = printer = papyrium = None
    online = None  # in viewdata: the name of the service the 480Z is connected to
    text_screen = None  # and, for a text service, its TextScreen
    last_heard = 0.0  # when the service last sent something, for showing a partial line (a prompt) once it stops
    keyed = bytearray()  # what the 480Z keyed while online, for spotting the log-off

    if args.mode == "term":
        if os.name != "nt" and os.isatty(stdin_fd):
            saved = termios.tcgetattr(stdin_fd)
            tty.setraw(stdin_fd)
        sel.register(stdin_fd, "stdin")
        print("rmfe-comms: terminal; Ctrl-] quits\r", file=sys.stderr)
    elif args.mode == "print" and args.file:
        printer = open(args.file, "ab")
    elif args.mode == "print":
        papyrium = Printer(to)
        print(f"rmfe-comms: printer; what the 480Z prints goes to "
              f"{'the printer at ' + args.to if to else 'Papyrium'}\r", file=sys.stderr)
    elif args.mode == "viewdata":
        view = Viewdata(Directory(args.services or default_services_file()))
        print("rmfe-comms: viewdata; waiting for the 480Z to open the line", file=sys.stderr)
    elif args.mode == "tcp":
        host, _, p = args.address.rpartition(":")
        sock = socket.create_connection((host, int(p)))
        sock.setblocking(False)
        telnet = Telnet(sock)
        sel.register(sock, "tcp")

    def from_unit(data):
        """What the 480Z sent, once its line has carried it."""
        note(">", data)
        if args.mode == "term":
            os.write(sys.stdout.fileno(), data)
        elif printer:
            printer.write(data)
            printer.flush()
            os.write(sys.stdout.fileno(), data)
        elif papyrium:
            papyrium.add(data)
        elif view and online and text_screen:
            out, line, log_off = text_screen.key(data)
            to_480z.add(out)
            if line:
                sock.sendall(Telnet.escape(line.encode("latin-1")))
            if log_off:
                hang_up("logged off")
        elif view and online:
            sock.sendall(Telnet.escape(data))
            keyed.extend(data)
            del keyed[:-len(LOG_OFF)]
            if bytes(b & 0x7F for b in keyed).replace(b"\x5f", b"#") == LOG_OFF:  # # is 23 or 5F
                hang_up("logged off")
        elif view:
            to_480z.add(view.key(data))
            if view.dial:
                dial(view.dial)
        elif sock:
            sock.sendall(Telnet.escape(data))

    def dial(target):
        """Connects to an online service, for viewdata."""
        nonlocal sock, telnet, online, text_screen
        view.dial = None
        name, host, p, kind = target
        print(f"rmfe-comms: connecting to {name}, {host}:{p}\r", file=sys.stderr)
        try:
            sock = socket.create_connection((host, p), timeout=15)
        except OSError as e:
            print(f"rmfe-comms: {name}: {e}\r", file=sys.stderr)
            to_480z.add(view.failed(name, str(e)))
            return
        sock.setblocking(False)
        telnet = Telnet(sock)
        sel.register(sock, "tcp")
        online = name
        keyed.clear()
        if kind == TEXT:
            text_screen = TextScreen(name)
            to_480z.add(text_screen.start())

    def hang_up(why):
        """Leaves an online service, for viewdata: back to the directory unless the line has gone."""
        nonlocal sock, online, text_screen
        text_screen = None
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
        fd = getattr(port, "fd", None) if os.name != "nt" else None
        try:
            if fd is not None:
                n = os.write(fd, data)  # the fd doesn't block: pyserial's own write would wait, or spin
            else:
                n = port.write(data)  # Windows (WRITE_TIMEOUT), or a socket:// port
        except BlockingIOError:
            n = 0
        except serial.SerialTimeoutException:
            n = len(data)
            print(f"rmfe-comms: the unit took nothing for {WRITE_TIMEOUT:.0f} s; {n} bytes lost\r", file=sys.stderr)
        except OSError as e:
            raise serial.SerialException(str(e)) from e
        note("<", data[:n])
        if n < len(data):
            to_480z.put_back(data[n:], now)

    def reopen(why):
        """The port has gone (the unit unplugged or reset, or rejoining the bus after an eject): wait for it."""
        nonlocal port, carrier
        note("x", str(why).encode())
        sel.unregister(port)
        try:
            port.close()
        except OSError:
            pass
        print(f"rmfe-comms: the aux port has gone ({why}); waiting for it to come back\r", file=sys.stderr)
        if carrier:
            carrier = False
            if view:
                hang_up("the aux port went")
            to_480z.queue.clear()
        while True:
            time.sleep(1)
            device = args.port or find_port(quiet=True)
            if device:
                try:
                    port = open_port(device)
                    break
                except (OSError, ValueError):
                    pass
        sel.register(port, "port")
        note("x", b"back")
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
                if papyrium:
                    papyrium.work(now)
                waits = [w for w in (to_480z.wait(now), from_480z.wait(now), papyrium and papyrium.wait(now))
                         if w is not None]
                if text_screen and text_screen.partial:
                    waits.append(max(0.0, last_heard + PROMPT_WAIT - now))
                for what in sel.select(min(waits + [max(0.0, next_look - now)])):
                    if what == "port":
                        data = port.read(4096)
                        if data:
                            from_480z.add(data)
                    elif what == "stdin":
                        data = sel.read_keys(stdin_fd)
                        if b"\x1d" in data or not data:
                            return
                        to_480z.add(data)
                    elif what == "tcp":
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
                        if text_screen:
                            to_480z.add(text_screen.feed(telnet.filter(data)))
                            last_heard = time.monotonic()
                        else:
                            to_480z.add(telnet.filter(data))
                if text_screen and text_screen.partial and time.monotonic() - last_heard >= PROMPT_WAIT:
                    to_480z.add(text_screen.flush())
            except serial.SerialException as e:
                reopen(e)
    except KeyboardInterrupt:
        pass
    finally:
        if saved:
            termios.tcsetattr(stdin_fd, termios.TCSADRAIN, saved)
        if papyrium:
            papyrium.close()
            if papyrium.waiting:
                print(f"rmfe-comms: {len(papyrium.waiting)} bytes the 480Z printed were never sent", file=sys.stderr)
        port.close()


if __name__ == "__main__":
    main()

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
"""Checks of tools/comms/rmfe_comms.py, the PC side of the aux port (usage: check_comms.py RMFE_COMMS.PY).

Every frame the viewdata service can send fits the 40-column screen; addresses parse; the services file keeps what
is added from the 480Z; the keys go where Prestel's do; and the program runs end to end (viewdata, a text service,
term mode, printing to a raw TCP printer such as Papyrium) with this check playing the unit through a socket:// port, as it can on Windows, macOS and Linux alike
(.github/workflows/comms.yml runs it on all three). On Linux and macOS, also on a pty: the service keeps working
when nothing reads the port (as when the 480Z is reset in the middle of a call). Needs pyserial, as the program
does.
"""
import importlib.util
import json
import os
import select
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

SCRIPT = Path(sys.argv.pop(1)).resolve()
spec = importlib.util.spec_from_file_location("rmfe_comms", SCRIPT)
rc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rc)


def screen_rows(data):
    """The rows a frame writes, split at CR LF, for checking their widths."""
    return data.split(b"\r\n")


class Frames(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.view = rc.Viewdata(rc.Directory(Path(self.tmp.name) / "services.json"))

    def tearDown(self):
        self.tmp.cleanup()

    def test_every_page_fits_the_screen(self):
        for page in list(range(0, 13)) + [99, 123]:
            with self.subTest(page=page):
                data = self.view.frame(page)  # page_bytes asserts each row is under 40 cells
                self.assertLessEqual(len(screen_rows(data)), rc.ROWS)
                self.assertIn(f"{page}a".encode(), data[:60])

    def test_text_never_sends_23_which_viewdata_shows_as_a_pound_sign(self):
        """# is 5F in viewdata; 23 may appear only as a mosaic (graphics) character. Page 3 shows every code."""
        for page in [p for p in range(0, 10) if p != 3]:
            data = self.view.frame(page)
            graphics = False
            for i, b in enumerate(data):
                if b in (rc.CLS, rc.CR, rc.LF, rc.HOME):
                    graphics = False
                elif i and data[i - 1] == rc.ESC:
                    graphics = 0x50 <= b <= 0x57 or (graphics and b not in range(0x40, 0x48))
                elif b == 0x23 and (i == 0 or data[i - 1] != rc.ESC):
                    self.assertTrue(graphics, f"page {page}: 23 as text at byte {i}")
        self.assertIn(b"*90\x5f", self.view.frame(6))
        self.assertIn(b"*page\x5f", self.view.frame(0))

    def test_a_full_directory_and_long_names_fit(self):
        for n in range(rc.MAX_SERVICES):
            self.view.directory.add("A very long service name indeed", "host.example", 23, "x" * 60)
        self.view.frame(6)
        self.view.note = "A note far too long to fit on the double-height title row"
        self.view.frame(6)
        self.view.calling("A very long service name indeed, longer still", "a.very.long.host.name.example", 65535)
        self.view.failed("A very long service name indeed", "a long error message " * 5)

    def test_keys(self):
        self.assertIn(b"4a", self.view.key(b"*4#"))
        self.assertIn(b"5a", self.view.key(b"#"))
        self.assertIn(b"4a", self.view.key(b"*#"))
        self.assertIn(b"0a", self.view.key(b"0"))
        self.assertIn(b"1a", self.view.key(b"1"))

    def test_a_number_on_the_directory_dials(self):
        self.view.key(b"*6#")
        self.view.key(b"1")
        name, host, port, _, kind = rc.SERVICES[0]
        self.assertEqual(self.view.dial, (name, host, port, kind))

    def test_keyed_address_dials(self):
        self.view.key(b"*7#")
        self.view.key(b"bbs.example:6502#")
        self.assertEqual(self.view.dial, ("bbs.example", "bbs.example", 6502, rc.VIEWDATA))

    def test_added_services_are_kept_and_only_those_removed(self):
        path = Path(self.tmp.name) / "services.json"
        self.view.key(b"*8#")
        self.view.key(b"Mine#bbs.example#a test#T#")
        again = rc.Directory(path)
        self.assertEqual(again.added, [("Mine", "bbs.example", 23, "a test", rc.TEXT)])
        self.assertIsNone(again.remove(1))  # built in
        self.assertEqual(again.remove(len(rc.SERVICES) + 1), "Mine")
        self.assertEqual(rc.Directory(path).added, [])


def visible_rows(screen_bytes):
    """What a viewdata screen shows after these bytes, row by row (a small model of the terminal: CLS, HOME, CR, LF,
    TAB, BS, ESC and a letter taking a cell, wrapping at 40)."""
    rows = [[" "] * rc.COLS for _ in range(rc.ROWS)]
    x = y = 0
    esc = False
    for b in screen_bytes:
        if esc:
            rows[y][x], esc, x = "^", False, x + 1
        elif b == rc.ESC:
            esc = True
            continue
        elif b == rc.CLS:
            rows, x, y = [[" "] * rc.COLS for _ in range(rc.ROWS)], 0, 0
            continue
        elif b == rc.HOME:
            x = y = 0
            continue
        elif b == rc.CR:
            x = 0
            continue
        elif b == rc.LF:
            y = (y + 1) % rc.ROWS
            continue
        elif b == 0x09:
            x += 1
        elif b == 0x08:
            x -= 1
            continue
        elif b < 0x20:
            continue
        else:
            rows[y][x], x = chr(b), x + 1
        if x >= rc.COLS:
            x, y = 0, (y + 1) % rc.ROWS
    return ["".join(r) for r in rows], (x, y)


class Text(unittest.TestCase):
    """TextScreen: a line-by-line service (Shades) on the viewdata screen."""

    def setUp(self):
        self.t = rc.TextScreen("Shades")
        self.screen = bytearray(self.t.start())

    def rows(self):
        return visible_rows(bytes(self.screen))

    def test_long_lines_wrap_at_spaces_and_never_reach_the_last_column(self):
        line = "You need to create an account before you can play Shades, and to enable us to register you"
        self.screen += self.t.feed(line.encode() + b"\r\n")
        rows, _ = self.rows()
        self.assertEqual(rows[1].rstrip(), "You need to create an account before")
        self.assertEqual(rows[2].rstrip(), "you can play Shades, and to enable us")  # 40 with "to": too long
        self.assertEqual(rows[3].rstrip(), "to register you")
        for row in rows[1:-1]:
            self.assertEqual(row[-1], " ")

    def test_a_full_screen_starts_again_keeping_the_last_lines(self):
        for n in range(30):
            self.screen += self.t.feed(f"line {n}\r\n".encode())
        rows, _ = self.rows()
        self.assertEqual([r.strip("^ ") for r in rows[1:4]], ["line 20", "line 21", "line 22"])
        self.assertIn("line 29", rows[10])
        self.assertIn("*90\x5f leaves", rows[0])  # viewdata's #, not 23 (its pound sign)

    def test_terminal_codes_are_stripped_and_viewdata_characters_mapped(self):
        self.screen += self.t.feed(b"\x1b[1;33mGold\x1b[0m #1 [x]\tend\r\n")
        rows, _ = self.rows()
        self.assertEqual(rows[1].rstrip(), "Gold \x5f1 (x)     end")  # the tab to column 16

    def test_a_partial_line_waits_for_flush(self):
        self.assertEqual(self.t.feed(b"1) Your real name: "), b"")
        self.screen += self.t.flush()
        rows, _ = self.rows()
        self.assertEqual(rows[1].rstrip(), "1) Your real name:")

    def test_keys_show_at_once_and_a_line_goes_on_return_or_underscore(self):
        out, line, off = self.t.key(b"NONX")
        self.screen += out
        out, line, off = self.t.key(b"\x7fE")
        self.screen += out
        rows, cursor = self.rows()
        self.assertEqual(rows[rc.ROWS - 1][:8], "^> NONE ")
        self.assertEqual(cursor, (7, rc.ROWS - 1))
        out, line, off = self.t.key(b"\r")
        self.assertEqual((line, off), ("NONE\r\n", False))
        out, line, off = self.t.key(b"look_")
        self.assertEqual(line, "look\r\n")

    def test_a_long_line_being_keyed_shows_its_end(self):
        out, _, _ = self.t.key(b"x" * 50 + b"END")
        self.screen += out
        rows, cursor = self.rows()
        self.assertTrue(rows[rc.ROWS - 1].rstrip().endswith("END"))
        self.assertLess(cursor[0], rc.COLS)

    def test_the_pound_sign_and_hash_are_viewdata_s(self):
        self.screen += self.t.feed("£5 or #5\r\n".encode("latin-1"))
        self.assertIn(b"\x235 or \x5f5", bytes(self.screen))
        self.assertIn(b"*90\x5f leaves", self.t.title())

    def test_star_90_logs_off_without_going_to_the_service(self):
        out, line, off = self.t.key(b"*90_")
        self.assertEqual((line, off), (None, True))


class Addresses(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(rc.parse_address("glasstty.com:6502"), ("glasstty.com", 6502))
        self.assertEqual(rc.parse_address("fish.ccl4.org"), ("fish.ccl4.org", 23))
        self.assertEqual(rc.parse_address("host 2323"), ("host", 2323))
        for bad in ("", "host:port", "host:0", "host:70000", "two words here"):
            self.assertIsNone(rc.parse_address(bad), bad)


class Unit:
    """Plays the unit: the program connects to it as its aux port, socket://127.0.0.1:port."""

    def __init__(self):
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.url = f"socket://127.0.0.1:{self.listener.getsockname()[1]}"
        self.conn = None
        self.got = bytearray()  # everything the program has sent to the 480Z

    def accept(self):
        self.listener.settimeout(15)
        self.conn, _ = self.listener.accept()
        self.conn.settimeout(0.1)

    def send(self, data):
        self.conn.sendall(data)

    def wait_for(self, text, secs=15):
        """Reads until text has come (in viewdata's character set, # is 5F), or fails."""
        end = time.time() + secs
        while text not in self.got and time.time() < end:
            try:
                data = self.conn.recv(65536)
                if not data:
                    break
                self.got += data
            except socket.timeout:
                pass
        if text not in self.got:
            raise AssertionError(f"{text!r} never came; got {bytes(self.got[-300:])!r}")

    def close(self):
        if self.conn:
            self.conn.close()
        self.listener.close()


class Service:
    """A line-by-line text service on localhost, like Shades: a welcome, then each line keyed echoed back."""

    WELCOME = (b"Welcome to the test service, whose first line is long enough to need wrapping on a 40-column "
               b"screen.\r\nWhat now? ")

    def __init__(self):
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.heard = bytearray()
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        conn, _ = self.listener.accept()
        conn.sendall(self.WELCOME)
        while True:
            data = conn.recv(1024)
            if not data:
                return
            self.heard += data
            if b"\n" in data:
                conn.sendall(b"You said: " + bytes(self.heard).strip().split(b"\r\n")[-1] + b"\r\n")


class EndToEnd(unittest.TestCase):
    """The program as people run it, on any OS: rmfe-comms --port socket://... MODE."""

    def start(self, *mode, services=(), stdin=subprocess.DEVNULL):
        self.unit = Unit()
        self.tmp = tempfile.TemporaryDirectory()
        path = Path(self.tmp.name) / "services.json"
        path.write_text(json.dumps(list(services)))
        env = dict(os.environ, RMFE_COMMS_SERVICES=str(path))
        self.p = subprocess.Popen([sys.executable, "-I", str(SCRIPT), "--port", self.unit.url, *mode], env=env,
                                  stdin=stdin, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.unit.accept()

    def tearDown(self):
        if self.p.poll() is None:
            self.p.kill()
        out, err = self.p.communicate()
        self.unit.close()
        self.tmp.cleanup()
        if self._outcome_failed():
            print(err.decode(errors="replace"), file=sys.stderr)

    def _outcome_failed(self):
        result = getattr(self, "_outcome", None)
        errors = getattr(getattr(result, "result", None), "errors", []) + getattr(
            getattr(result, "result", None), "failures", [])
        return any(test is self for test, _ in errors)

    def test_viewdata_answers_and_goes_to_pages(self):
        self.start("viewdata")
        self.unit.wait_for(b"Key a number")  # a socket:// port has its carrier up: the index comes at once
        self.unit.send(b"*6\x5f")
        self.unit.wait_for(b"Online services")
        self.unit.send(b"*1#")  # either # code
        self.unit.wait_for(b"1a")

    def test_a_text_service_is_wrapped_echoed_and_left(self):
        service = Service()
        self.start("viewdata", services=[{"name": "Testing", "host": "127.0.0.1", "port": service.port,
                                          "about": "local", "kind": "text"}])
        self.unit.wait_for(b"Key a number")
        self.unit.send(b"*6#")
        self.unit.wait_for(b"Testing")
        self.unit.send(str(len(rc.SERVICES) + 1).encode())
        self.unit.wait_for(b"What now?")
        for row in (b"Welcome to the test service, whose", b"first line is long enough to need",
                    b"wrapping on a 40-column screen."):  # wrapped at spaces, each row on its own line
            self.assertIn(b"\n" + row + b"\x1e", self.unit.got)
        self.unit.send(b"look")
        self.unit.wait_for(b"look")  # shown as it is keyed
        self.unit.send(b"\r")
        self.unit.wait_for(b"You said: look")
        self.assertIn(b"look\r\n", service.heard)
        self.unit.send(b"*90\r")
        self.unit.wait_for(b"Back from Testing")

    def test_term_mode_passes_keys_and_output_both_ways(self):
        self.start("term", stdin=subprocess.PIPE)
        shown = bytearray()

        def read():
            for chunk in iter(lambda: self.p.stdout.read1(1024), b""):
                shown.extend(chunk)

        reader = threading.Thread(target=read, daemon=True)
        reader.start()
        self.p.stdin.write(b"from the PC")
        self.p.stdin.flush()
        self.unit.wait_for(b"from the PC")
        # Only now: a socket:// port discards what came before it had connected, which a serial port doesn't.
        self.unit.send(b"from the 480Z")
        end = time.time() + 15
        while b"from the 480Z" not in shown and time.time() < end:
            time.sleep(0.05)
        self.assertIn(b"from the 480Z", bytes(shown))
        self.p.stdin.write(b"\x1d")  # Ctrl-] ends it
        self.p.stdin.flush()
        self.assertEqual(self.p.wait(timeout=10), 0)
        reader.join(10)  # the output ends with the program; tearDown reads none of it


class Printing(unittest.TestCase):
    """print --to HOST:PORT: Papyrium, or any raw port-9100 printer, played here by a socket that takes bytes."""

    def test_what_the_480z_prints_reaches_the_printer_as_it_was_even_if_it_starts_late(self):
        unit = Unit()
        spare = socket.create_server(("127.0.0.1", 0))  # a free port for the printer, which isn't there yet
        address = spare.getsockname()
        spare.close()
        p = subprocess.Popen([sys.executable, "-I", str(SCRIPT), "--port", unit.url, "print", "--to",
                              f"127.0.0.1:{address[1]}"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            unit.accept()
            # Only once it says it is printing, its port open: opening a socket:// port discards what has come already,
            # which a loaded PC gives time for (a serial port can't lose it so: the unit sends only to an open one).
            self.assertIn(b"the printer at", p.stderr.readline())
            page = b"Hello\r\n" + bytes(range(256)) + b"\x1bE bold\x1bF\r\n\x0c"  # every byte, FF too: no telnet
            unit.send(page)
            time.sleep(1)  # nothing listens: it must wait, not give up
            self.assertIsNone(p.poll(), "the program stopped")
            printer = socket.create_server(address)
            printer.settimeout(rc.PRINTER_RETRY + 10)
            conn, _ = printer.accept()
            conn.settimeout(5)
            got = bytearray()
            while len(got) < len(page):
                data = conn.recv(65536)
                if not data:
                    break
                got += data
            self.assertEqual(bytes(got), page)
            unit.send(b"more\r\n")  # the same connection, still open
            self.assertEqual(conn.recv(100), b"more\r\n")
            conn.close()
            printer.close()
        finally:
            p.kill()
            p.communicate()
            unit.close()

    def test_a_file_or_an_address_not_both(self):
        r = subprocess.run([sys.executable, "-I", str(SCRIPT), "--port", "loop://", "print", "out.txt", "--to",
                            "host"], capture_output=True, timeout=30)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn(b"not both", r.stderr)

    def test_the_default_port_is_9100(self):
        self.assertEqual(rc.parse_address("papyrium.local", rc.RAW_PRINTER_PORT), ("papyrium.local", 9100))


class WindowsWaits(unittest.TestCase):
    """Events as on Windows (sockets selected in slices, the port looked at between), here on any OS."""

    def test_the_port_and_a_socket_are_both_seen(self):
        unit = Unit()
        events = rc.Events()
        events.polling, events.sel = True, None
        port = rc.open_port(unit.url)
        unit.accept()
        a, b = socket.socketpair()
        try:
            events.register(port, "port")
            events.register(a, "tcp")
            t = time.monotonic()
            self.assertEqual(events.select(0.2), [])
            self.assertGreaterEqual(time.monotonic() - t, 0.19)
            unit.send(b"x")
            b.sendall(b"y")
            time.sleep(0.1)
            self.assertEqual(sorted(events.select(1)), ["port", "tcp"])
            events.unregister(a)
            self.assertEqual(events.select(1), ["port"])
        finally:
            port.close()
            a.close()
            b.close()
            unit.close()


@unittest.skipUnless(os.name == "posix", "a pty is Linux's and macOS's; EndToEnd covers Windows")
class NothingReading(unittest.TestCase):
    def test_the_service_keeps_working_when_nothing_reads_the_port(self):
        import pty

        master, slave = pty.openpty()
        with tempfile.TemporaryDirectory() as tmp:
            env = dict(os.environ, RMFE_COMMS_SERVICES=str(Path(tmp) / "services.json"))
            p = subprocess.Popen([sys.executable, "-I", str(SCRIPT), "--port", os.ttyname(slave), "viewdata"],
                                 stderr=subprocess.PIPE, env=env)
            try:
                time.sleep(1.5)
                os.write(master, b"#" * 40)  # 40 frames, about 25 KB, more than a pty holds, with nobody reading
                time.sleep(3)
                os.write(master, b"*4#")
                time.sleep(1)
                self.assertIsNone(p.poll(), "the service stopped")
                got, end = b"", time.time() + 20
                while time.time() < end and not got.rstrip(b"\x11").endswith(b"Next"):
                    if select.select([master], [], [], 0.2)[0]:
                        got += os.read(master, 65536)
                last = got[got.rfind(b"\x0c"):]
                self.assertIn(b"4a", last[:60], "the key sent while the port was full was lost")
            finally:
                p.terminate()
                p.wait()
                p.stderr.close()
                os.close(master)
                os.close(slave)


if __name__ == "__main__":
    unittest.main(verbosity=2)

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
is added from the 480Z; the keys go where Prestel's do; and the service keeps working when nothing reads the port
(as when the 480Z is reset in the middle of a call), on a pty. Needs pyserial, as the program does.
"""
import importlib.util
import os
import pty
import select
import subprocess
import sys
import tempfile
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
        self.assertEqual(self.view.dial, rc.SERVICES[0][:3])

    def test_keyed_address_dials(self):
        self.view.key(b"*7#")
        self.view.key(b"bbs.example:6502#")
        self.assertEqual(self.view.dial, ("bbs.example", "bbs.example", 6502))

    def test_added_services_are_kept_and_only_those_removed(self):
        path = Path(self.tmp.name) / "services.json"
        self.view.key(b"*8#")
        self.view.key(b"Mine#bbs.example#a test#")
        again = rc.Directory(path)
        self.assertEqual(again.added, [("Mine", "bbs.example", 23, "a test")])
        self.assertIsNone(again.remove(1))  # built in
        self.assertEqual(again.remove(len(rc.SERVICES) + 1), "Mine")
        self.assertEqual(rc.Directory(path).added, [])


class Addresses(unittest.TestCase):
    def test_parse(self):
        self.assertEqual(rc.parse_address("glasstty.com:6502"), ("glasstty.com", 6502))
        self.assertEqual(rc.parse_address("fish.ccl4.org"), ("fish.ccl4.org", 23))
        self.assertEqual(rc.parse_address("host 2323"), ("host", 2323))
        for bad in ("", "host:port", "host:0", "host:70000", "two words here"):
            self.assertIsNone(rc.parse_address(bad), bad)


class NothingReading(unittest.TestCase):
    def test_the_service_keeps_working_when_nothing_reads_the_port(self):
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
    unittest.main(verbosity=1)

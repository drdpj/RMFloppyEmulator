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
"""Write-protecting an image from the menu (docs/sd-card.md, "Choosing an image"), on the unit as it is: the firmware
under test must be on it already (tests/pico/install_slots.py).

usage: run_hil_protect.py [--port LINK_PORT] [--console CONSOLE_PORT]

Plays the 480Z through the USB RS-232 adapter and works the menu through the console: the discs go in and out of the
drives that way too, and the user's go back the same way at the end. They are the test's own, in the card's RMFE-TEST/
folder (tests/hil/test_card.py), put there first if they aren't. It checks, with drive B's disc:
  - a second long press goes home and changes nothing;
  - protecting it saves what the 480Z had written but not flushed, then a write answers 41 (docs/protocol.md; MAME
    trace write_protect) and the disc keeps what it had;
  - taken out and put in again, so opened afresh and read-only, it has that data and is still protected;
  - unprotecting it then lets the 480Z write again at once;
  - drive A's disc can be protected and unprotected from drive B's list;
  - the PC sees the FAT read-only attribute on the one protected and not on the other, and the data. This is the one
    time the card is lent.
"""
import argparse
import os
import pathlib
import signal
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests"))
sys.path.insert(0, str(ROOT / "tests" / "hil"))
import check_hfe_vs_imd  # noqa: E402  (the independent IMD reader)
import run_hil  # noqa: E402  (the adapter as the 480Z, and the checks)
import run_hil_sd  # noqa: E402  (the 480Z's commands)
import test_card  # noqa: E402  (the test's own discs on the card)

bench_update = test_card.bench_update

PADLOCK = "\x06"  # UI_PADLOCK (src/core/ui.h)
NAME_COLS = test_card.LIST_NAME_COLS
DISCS = {"A": test_card.DRIVE_A, "B": test_card.DRIVE_B}
TRACK, REC = 5, 3
WRITE_PROTECTED = 0x41  # 08's answer


def record_on_card(path):
    sid, off = run_hil_sd.record_location(TRACK, REC)
    _, secs = check_hfe_vs_imd.read_imd(path)[(TRACK, 0)]
    return next(d for r, d, _ in secs if r == sid)[off:off + 128]


def cursor_row(con):
    return next((t.rstrip() for a, t in con.screen() if a == 2), "")


def open_b(con, name):
    """Drive B's list, with the cursor on name."""
    bench_update.go_home(con)
    for _ in range(4):
        if test_card._home_cursor_drive(con.screen()) == "B":
            break
        con.keys("+")
    con.keys("p")
    test_card._open_folder(con, test_card.TEST_DIR)
    test_card._move_to(con, name)


def toggle(con, c, name, offer):
    """From drive B's list: a long press on name, which must make this offer, and a press."""
    open_b(con, name)
    con.keys("l")
    c.check(offer in cursor_row(con), f"a long press on {name} offers {offer}", repr(cursor_row(con)))
    m = con.mark()
    con.keys("p")
    done = con.wait_for(r"^UI: done ", m, 20, f"{offer} {name}")
    row = cursor_row(con)
    c.check(done == "UI: done ok", f"{offer} is done", done)
    same = row[2:] == name if len(name) <= NAME_COLS else row[2:][:8] in name  # a long one may be scrolling
    c.check(row[1:2] == (PADLOCK if offer == "<Protect?>" else " ") and same,
            "it stays in the list, and the padlock follows", repr(row))
    bench_update.go_home(con)


def home_protected(con, drive):
    rows = [t for _, t in con.screen()]
    at = next(i for i, t in enumerate(rows) if t.startswith(f"{drive}: "))
    return "write-protected" in rows[at + 2]  # the TFT's layout (src/core/ui.c)


def put(u, data):
    """The 480Z writes the record and flushes it: 08's answer."""
    db = run_hil_sd.drive_byte(1, 0, True)
    wrote = u.write(db, TRACK, REC, data)
    return wrote, u.flush(db)


def held(u):
    st, data = u.read(run_hil_sd.drive_byte(1, 0, True), TRACK, REC)
    return data if st == [0, 0, 0] else st


def on_pc(args):
    """As the PC sees them: (drive A's disc's read-only attribute, drive B's, B's record)."""

    def work(mnt):
        a, b = (os.path.join(mnt, DISCS[d]) for d in "AB")
        return test_card.read_only(a), test_card.read_only(b), record_on_card(b)

    return test_card._with_card(args.console, args.port, work)


def with_unit(args, work):
    """work(console, the 480Z's commands), with the link going fast."""
    con, far = bench_update.Console(args.console), run_hil.Far480Z(args.port)
    try:
        u = run_hil_sd.Unit(far, None)
        if not u.go_fast():
            raise bench_update.Failed("the link didn't go fast")
        work(con, u)
        bench_update.go_home(con)
    finally:
        far.p.close()
        con.close()


def run_checks(args, c):
    one, two, three, four = (bytes([v]) * 64 + bytes(range(64)) for v in (0x11, 0x22, 0x33, 0x44))
    a_name, b_name = test_card.SYSTEM_DISC, test_card.SCRATCH_B
    db = run_hil_sd.drive_byte(1, 0, True)

    def protecting(con, u):
        print("protecting drive B's disc")
        c.check(put(u, one) == ([0, 0, 0, 0], [0, 0, 0]), "unprotected, a record is written")
        open_b(con, b_name)
        m = con.mark()
        con.keys("ll")
        c.check(bench_update.mode(con.screen()) == "home" and not any("UI: protect" in l for l in con.since(m)),
                "a second long press goes home and asks for nothing")
        c.check(u.write(db, TRACK, REC, two) == [0, 0, 0, 0], "a record is written, and not flushed")
        toggle(con, c, b_name, "<Protect?>")
        c.check(home_protected(con, "B"), "home says write-protected")
        c.check(held(u) == two, "the record not flushed was saved")
        wrote, flushed = put(u, three)
        c.check(flushed[-1:] == [WRITE_PROTECTED], "a write now answers 41", (wrote, flushed))
        c.check(held(u) == two, "and the disc keeps what it had")

        print("taken out and put in again, then unprotected")
        test_card.choose_from_menu(con, {**DISCS, "B": None})
        test_card.choose_from_menu(con, DISCS)
        c.check(home_protected(con, "B"), "opened afresh, home still says write-protected")
        c.check(held(u) == two, "the card has the record as it was when it was protected")
        _, flushed = put(u, three)
        c.check(flushed[-1:] == [WRITE_PROTECTED], "and a write still answers 41", flushed)
        toggle(con, c, b_name, "<Unprotect?>")
        c.check(not home_protected(con, "B"), "home no longer says write-protected")
        got = put(u, four)
        c.check(got == ([0, 0, 0, 0], [0, 0, 0]), "a write is taken at once", got)
        c.check(held(u) == four, "and reads back")
        print("drive A's disc, from drive B's list")
        toggle(con, c, a_name, "<Protect?>")
        c.check(home_protected(con, "A"), "A is write-protected")
        toggle(con, c, a_name, "<Unprotect?>")
        c.check(not home_protected(con, "A"), "and not any more")

        toggle(con, c, b_name, "<Protect?>")

    with_unit(args, protecting)
    print("on the PC")
    a_ro, b_ro, data = on_pc(args)
    c.check(b_ro, "the PC sees the read-only attribute on B's disc")
    c.check(not a_ro, "and not on A's, protected and unprotected")
    c.check(data == four, "and B's record as last written")


def unprotect(args):
    """The test's discs, if a run (this one, or one cut short) left them protected."""
    con = bench_update.Console(args.console)
    try:
        for drive in "AB":
            if test_card.home_images(con)[drive] == DISCS[drive] and home_protected(con, drive):
                toggle(con, run_hil.Checks(), DISCS[drive].rpartition("/")[2], "<Unprotect?>")
    finally:
        con.close()


def main():
    # timeout(1) stops a run with SIGTERM: as an exit, so the card is still put back
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="the adapter playing the 480Z (default: found by USB ID, or RMFE_LINK_PORT)")
    ap.add_argument("--console", help="the probe's console port (default: found by USB ID, or RMFE_CONSOLE_PORT)")
    args = ap.parse_args()
    args.port = run_hil_sd.PORTS.find_port("link", args.port)
    args.console = run_hil_sd.PORTS.find_port("console", args.console)

    test_card.set_up(args.console, args.port, ROOT / "testdata")
    unprotect(args)
    c = run_hil.Checks()
    try:
        run_checks(args, c)
    finally:
        unprotect(args)
        test_card.tear_down(args.console, args.port, ROOT / "testdata")
        print("the user's discs are in the drives again")
    print(f"\n{c.passed} passed, {len(c.failures)} failed")
    for f in c.failures:
        print(f"FAIL {f}")
    sys.exit(1 if c.failures else 0)


if __name__ == "__main__":
    main()

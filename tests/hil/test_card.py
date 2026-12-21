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
"""The level-3 tests' discs on the unit's own card (docs/testing.md section 4), kept apart from the user's.

The tests that use the card (run_hil_sd.py, run_mame_linked.py) put fresh copies of the system disc in their own
folder, RMFE-TEST/ (A: the system disc; B: RMFE-TEST-B.IMD, a copy for the tests to change), and point the drives at
them for the run by IMAGE_A.CFG and IMAGE_B.CFG in the card's root (docs/sd-card.md). A scenario with other discs
has copies of them put in those two files instead (load), and the system disc back afterwards (collect). The user's own two files are kept on the PC first, in testdata/linked/card-backup.json,
with the user's drive-a/drive-b if a scenario needs another (set_drive_types), and put back afterwards, even after
a failure; until then the backup stays, and a later set-up keeps it (it never
saves the test's names over it), so `--restore` (run_mame_linked.py) can put the user's back. The user's images
are never opened by the tests: the scripts check the start-up report shows these two in the drives before anything
is written to a drive.

The card goes to the PC over USB from the settings menu, and back by an eject (tests/pico/bench_update.py), which
needs the bench's udev rule (docs/testing.md, "Releases").
"""
import json
import os
import pathlib
import shutil
import sys
import time

import serial

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "pico"))
import bench_update  # noqa: E402  (the console, the menu, lending the card)

TEST_DIR = "RMFE-TEST"
SYSTEM_DISC = "480Z_RML_system-cpm2.2f-basic5.3g-basic6.3b.imd"
SCRATCH_B = "RMFE-TEST-B.IMD"
DRIVE_A = f"{TEST_DIR}/{SYSTEM_DISC}"  # as the start-up report gives the path: from the card's root
DRIVE_B = f"{TEST_DIR}/{SCRATCH_B}"


def backup_file(testdata):
    return pathlib.Path(testdata) / "linked" / "card-backup.json"


def reset_link(link_port):
    """RTS pulsed, as the 480Z resets the unit: ends any command left open by a run cut short. The menu does its work
    on the card (a setting saved, say) only between commands, so until then it would wait."""
    with serial.Serial(link_port, 9600, parity=serial.PARITY_EVEN) as p:
        p.dtr, p.rts = True, True
        time.sleep(0.05)
        p.rts = False
        time.sleep(0.2)


def _cfg_dir(mnt):
    """Where the unit reads IMAGE_A.CFG and IMAGE_B.CFG: the root (docs/sd-card.md). A user's copies only in RMFE/,
    which the unit still reads when there are none in the root, are never touched: the test's root copies win while
    it runs, and are deleted again afterwards."""
    return mnt


def set_up(console_port, link_port, testdata):
    """Fresh test discs in RMFE-TEST/, and the drives pointed at them from the next start. The caller restarts the
    unit and checks the start-up report."""
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        bench_update.card_settled()
        part, mnt = bench_update.lend_card(con)
        cfg = _cfg_dir(mnt)
        backup = backup_file(testdata)
        if not backup.exists():
            saved = {}
            for drive in "AB":
                f = os.path.join(cfg, f"IMAGE_{drive}.CFG")
                saved[drive] = open(f, encoding="latin-1", newline="").read() if os.path.exists(f) else None
            backup.parent.mkdir(parents=True, exist_ok=True)
            backup.write_text(json.dumps({"cfg_dir": os.path.relpath(cfg, mnt), "files": saved}, indent=1))
        os.makedirs(os.path.join(mnt, TEST_DIR), exist_ok=True)
        disc = pathlib.Path(testdata) / "images" / SYSTEM_DISC
        for path in (DRIVE_A, DRIVE_B):
            shutil.copyfile(disc, os.path.join(mnt, path))
        for drive, path in (("A", DRIVE_A), ("B", DRIVE_B)):
            with open(os.path.join(cfg, f"IMAGE_{drive}.CFG"), "w", encoding="latin-1") as f:
                f.write(path + "\n")
        bench_update.give_back_card(part)
    finally:
        con.close()


def load(console_port, link_port, testdata, discs):
    """For a scenario with other discs (discs {'A': image, 'B': image}, from testdata/images/): copies of them go
    into the test's two files on the card, under the same names, so the start-up report check (check_report) still
    holds. The next collect() puts the system disc back in both."""
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        bench_update.card_settled()
        part, mnt = bench_update.lend_card(con)
        for letter, path in (("A", DRIVE_A), ("B", DRIVE_B)):
            shutil.copyfile(pathlib.Path(testdata) / "images" / discs[letter], os.path.join(mnt, path))
        bench_update.give_back_card(part)
    finally:
        con.close()


def has_saved_settings(testdata):
    backup = backup_file(testdata)
    return backup.exists() and bool(json.loads(backup.read_text()).get("settings"))


def collect(console_port, link_port, testdata, out_dir, refresh=True):
    """After a scenario: copies the two test discs off the card into out_dir (A.imd, B.imd), and (unless not refresh)
    puts fresh copies in their place for the next. Returns the two paths."""
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        bench_update.card_settled()
        part, mnt = bench_update.lend_card(con)
        got = {}
        disc = pathlib.Path(testdata) / "images" / SYSTEM_DISC
        for letter, path in (("A", DRIVE_A), ("B", DRIVE_B)):
            got[letter] = pathlib.Path(out_dir) / f"{letter}.imd"
            shutil.copyfile(os.path.join(mnt, path), got[letter])
            if refresh:
                shutil.copyfile(disc, os.path.join(mnt, path))
        bench_update.give_back_card(part)
    finally:
        con.close()
    return got


def set_drive_types(console_port, link_port, testdata, types):
    """Sets the unit's drive-a/drive-b ("Drive A"/"Drive B" in the settings menu) to types {'B': '80', ...}, and to
    the user's own values for the drives not named. The user's values are kept in the backup first, for
    tear_down."""
    backup = backup_file(testdata)
    saved = json.loads(backup.read_text())
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        user = saved.setdefault("settings", {})
        for letter in "AB":
            label = f"Drive {letter}"
            if letter in types and label not in user:
                user[label] = bench_update.get_choice(con, label)
                backup.write_text(json.dumps(saved, indent=1))
            want = types.get(letter, user.get(label))
            if want and bench_update.get_choice(con, label) != want:
                bench_update.set_choice(con, label, want)
        bench_update.go_home(con)
    finally:
        con.close()


def tear_down(console_port, link_port, testdata):
    """Puts the user's IMAGE_A.CFG and IMAGE_B.CFG back from the backup (removing one that wasn't there), and
    deletes the backup. The unit loads the user's images at its next start. Nothing to do without a backup."""
    backup = backup_file(testdata)
    if not backup.exists():
        return False
    saved = json.loads(backup.read_text())
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        for label, value in saved.get("settings", {}).items():
            if bench_update.get_choice(con, label) != value:
                bench_update.set_choice(con, label, value)
        bench_update.go_home(con)
        bench_update.card_settled()
        part, mnt = bench_update.lend_card(con)
        cfg = os.path.join(mnt, saved["cfg_dir"])
        for drive, text in saved["files"].items():
            f = os.path.join(cfg, f"IMAGE_{drive}.CFG")
            if text is None:
                if os.path.exists(f):
                    os.remove(f)
            else:
                with open(f, "w", encoding="latin-1", newline="") as out:
                    out.write(text)
        bench_update.give_back_card(part)
    finally:
        con.close()
    backup.unlink()
    return True


def check_report(report):
    """The lines a start-up report must have for the tests to use the drives; the missing ones."""
    want = (f"SD: A: {DRIVE_A} (IMD", f"SD: B: {DRIVE_B} (IMD")
    return [w for w in want if not any(l.startswith(w) for l in report)]

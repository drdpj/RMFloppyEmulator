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

The tests that use the card keep their discs in their own folder, RMFE-TEST/, and point the drives at them by
IMAGE_A.CFG and IMAGE_B.CFG in the card's root (docs/sd-card.md). run_hil_sd.py uses fresh copies of the system disc
(A: the system disc; B: RMFE-TEST-B.IMD, a copy for the tests to change: set_up). run_mame_linked.py puts every
scenario's discs on the card at once (S01-A.IMD, S01-B.IMD, ...: set_up_all), has the menu put each scenario's in
the drives in turn (choose, through the console), and takes them all off at the end (collect_all): the card is lent
to the PC twice in a run, however many scenarios it has. The user's own two files are kept on the PC first, in
testdata/linked/card-backup.json, with the user's drive-a/drive-b if a scenario needs another (set_drive_types),
and put back afterwards, even after a failure; until then the backup stays, and a later set-up keeps it (it never
saves the test's names over it), so `--restore` (run_mame_linked.py) can put the user's back. The user's images
are never opened by the tests: the scripts check the start-up report shows the test's two in the drives before
anything is written to a drive.

The card goes to the PC over USB from the settings menu, and back by an eject (tests/pico/bench_update.py), which
needs the bench's udev rule (docs/testing.md, "Releases").
"""
import json
import os
import pathlib
import re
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


def system_discs():
    return {"A": SYSTEM_DISC, "B": SYSTEM_DISC}


def scenario_paths(n):
    """Where scenario n's two discs are on the card (from its root, as the start-up report gives them)."""
    return {"A": f"{TEST_DIR}/S{n:02d}-A.IMD", "B": f"{TEST_DIR}/S{n:02d}-B.IMD"}


SCENARIO_FILE = re.compile(r"S\d\d-[AB]\.IMD")


def _with_card(console_port, link_port, work):
    """Lends the card to the PC, runs work(mount point), and gives the card back (even if work fails)."""
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        bench_update.card_settled()
        part, mnt = bench_update.lend_card(con)
        try:
            return work(mnt)
        finally:
            bench_update.give_back_card(part)
    finally:
        con.close()


def _keep_users_files(mnt, testdata):
    """The user's IMAGE_A.CFG and IMAGE_B.CFG into the backup, unless one is there already (from a run cut short)."""
    cfg = _cfg_dir(mnt)
    backup = backup_file(testdata)
    if backup.exists():
        return
    saved = {}
    for drive in "AB":
        f = os.path.join(cfg, f"IMAGE_{drive}.CFG")
        saved[drive] = open(f, encoding="latin-1", newline="").read() if os.path.exists(f) else None
    backup.parent.mkdir(parents=True, exist_ok=True)
    backup.write_text(json.dumps({"cfg_dir": os.path.relpath(cfg, mnt), "files": saved}, indent=1))


def _point_drives(mnt, paths):
    for drive in "AB":
        with open(os.path.join(_cfg_dir(mnt), f"IMAGE_{drive}.CFG"), "w", encoding="latin-1") as f:
            f.write(paths[drive] + "\n")


def _restore_files(mnt, saved):
    cfg = os.path.join(mnt, saved["cfg_dir"])
    for drive, text in saved["files"].items():
        f = os.path.join(cfg, f"IMAGE_{drive}.CFG")
        if text is None:
            if os.path.exists(f):
                os.remove(f)
        else:
            with open(f, "w", encoding="latin-1", newline="") as out:
                out.write(text)


def set_up(console_port, link_port, testdata):
    """Fresh copies of the system disc in RMFE-TEST/, for drives A and B, and the drives pointed at them from the
    next start (run_hil_sd.py). The caller restarts the unit and checks the start-up report."""

    def work(mnt):
        _keep_users_files(mnt, testdata)
        os.makedirs(os.path.join(mnt, TEST_DIR), exist_ok=True)
        disc = pathlib.Path(testdata) / "images" / SYSTEM_DISC
        for path in (DRIVE_A, DRIVE_B):
            shutil.copyfile(disc, os.path.join(mnt, path))
        _point_drives(mnt, {"A": DRIVE_A, "B": DRIVE_B})

    _with_card(console_port, link_port, work)


def set_up_all(console_port, link_port, testdata, plan):
    """Every scenario's discs on the card at once, in one lend (run_mame_linked.py): plan is a list of
    {'A': image, 'B': image} (from testdata/images/), or None for a scenario that won't run; scenario n's go to
    scenario_paths(n), fresh copies, after any left from an earlier run are deleted. The drives are pointed at the
    first scenario's from the next start; choose() puts each later one's in through the menu, with no lend. Returns
    the paths, in plan's order (None where plan has None)."""

    def work(mnt):
        _keep_users_files(mnt, testdata)
        folder = os.path.join(mnt, TEST_DIR)
        os.makedirs(folder, exist_ok=True)
        for f in os.listdir(folder):
            if SCENARIO_FILE.fullmatch(f):
                os.remove(os.path.join(folder, f))
        paths = []
        for n, discs in enumerate(plan, 1):
            if not discs:
                paths.append(None)
                continue
            p = scenario_paths(n)
            for letter in "AB":
                shutil.copyfile(pathlib.Path(testdata) / "images" / discs[letter], os.path.join(mnt, p[letter]))
            paths.append(p)
        first = next((p for p in paths if p), None)
        if first:
            _point_drives(mnt, first)
        return paths

    return _with_card(console_port, link_port, work)


# ---- putting a scenario's discs in, from the menu (core/ui.h), through the console --------------------------------

LIST_FIRST_ROW = 2  # the TFT's chooser: the title, the folder, then the list (src/core/ui.c)


def _home_cursor_drive(rows):
    for attr, text in rows:
        if attr == 2 and text[1:2] == ":":  # UI_ATTR_CURSOR, on a drive's "A: ..." row
            return text[0]
    return None


def _list(rows):
    """The chooser's rows: (index on screen, entry name, under the cursor). Each is a marker column (the drive an
    image is in), a space, and the name (src/core/ui.c, draw_list)."""
    out = []
    for i, (attr, text) in enumerate(rows[LIST_FIRST_ROW:-1], LIST_FIRST_ROW):
        name = text[2:].rstrip()
        if name:
            out.append((i, name, attr == 2))
    return out


def _move_to(con, name):
    """Turns the knob until the chooser's cursor is on name: a page at a time down to the end while it isn't on the
    screen, then up (the list opens at the drive's image, which may be below it)."""
    last, step = None, "+"
    for _ in range(200):
        rows = con.screen()
        entries = _list(rows)
        at = next((i for i, _, cur in entries if cur), None)
        want = next((i for i, n, _ in entries if n == name), None)
        if at is None:
            raise bench_update.Failed(f"no cursor in the list looking for {name}: {rows}")
        if want is not None:
            if want == at:
                return
            con.keys(("+" if want > at else "-") * abs(want - at))
            continue
        if entries == last:  # that end of the list
            if step == "-":
                raise bench_update.Failed(f"{name} isn't in {rows[1][1].strip()}")
            step = "-"
        last = entries
        con.keys(step * len(entries))
    raise bench_update.Failed(f"couldn't get to {name}")


def _folder(con):
    time.sleep(0.5)  # the list is asked for and comes back between commands
    return con.screen()[1][1].strip().rstrip("/") or "/"


def _open_folder(con, folder):
    """From wherever the drive's list opened (the folder of its image, or the root), into /folder: up by "..", then
    down a folder at a time."""
    want = "/" + folder.strip("/")
    for _ in range(16):
        here = _folder(con)
        if here == want:
            return
        if want.startswith(here.rstrip("/") + "/"):
            _move_to(con, want[len(here.rstrip("/")) + 1:].split("/")[0] + "/")
        else:
            _move_to(con, "..")
        con.keys("p")
    raise bench_update.Failed(f"couldn't open {want} in the list")


def choose(console_port, link_port, paths):
    """Puts paths ({'A': path, 'B': path}, in RMFE-TEST/, as set_up_all() left them) in the drives from the menu, as
    the knob would: no lend of the card. Each choice is saved in IMAGE_x.CFG, so the unit's next start loads them too."""
    reset_link(link_port)  # the menu works on the card only between commands
    con = bench_update.Console(console_port)
    try:
        for drive in "AB":
            folder, name = paths[drive].rsplit("/", 1)
            bench_update.go_home(con)
            for _ in range(4):
                rows = con.screen()
                at = _home_cursor_drive(rows)
                if at == drive:
                    break
                con.keys("+" if at is None or at < drive else "-")  # the first turn only shows the cursor
            else:
                raise bench_update.Failed(f"the cursor won't go to drive {drive}")
            con.keys("p")
            _open_folder(con, folder)
            _move_to(con, name)
            m = con.mark()
            con.keys("p")
            done = con.wait_for(r"^UI: done ", m, 20, f"putting {name} in drive {drive}")
            if not done.startswith("UI: done ok"):
                raise bench_update.Failed(f"putting {name} in drive {drive}: {done}")
        bench_update.go_home(con)
        rows = con.screen()
        for drive in "AB":
            name = paths[drive].rsplit("/", 1)[1]
            if not any(t.startswith(f"{drive}: ") and name in t for _, t in rows):
                raise bench_update.Failed(f"drive {drive} doesn't show {name} at home: {rows}")
    finally:
        con.close()


def collect_all(console_port, link_port, testdata, got, keep=False):
    """After the last scenario, in one lend: each scenario's discs off the card (got: [(paths, out_dir)], into
    out_dir/A.imd and B.imd), the scenarios' files deleted (unless keep), and the user's IMAGE_A.CFG and IMAGE_B.CFG
    put back, as tear_down() does (whose menu half, restore_settings(), must come first). Returns
    [{'A': path, 'B': path}] in got's order."""
    backup = backup_file(testdata)

    def work(mnt):
        out = []
        for paths, out_dir in got:
            copied = {}
            for letter in "AB":
                copied[letter] = pathlib.Path(out_dir) / f"{letter}.imd"
                shutil.copyfile(os.path.join(mnt, paths[letter]), copied[letter])
            out.append(copied)
        if not keep:
            folder = os.path.join(mnt, TEST_DIR)
            for f in os.listdir(folder):
                if SCENARIO_FILE.fullmatch(f):
                    os.remove(os.path.join(folder, f))
        if backup.exists():
            _restore_files(mnt, json.loads(backup.read_text()))
        return out

    out = _with_card(console_port, link_port, work)
    if backup.exists():
        backup.unlink()
    return out


def has_saved_settings(testdata):
    backup = backup_file(testdata)
    return backup.exists() and bool(json.loads(backup.read_text()).get("settings"))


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


def restore_settings(console_port, link_port, testdata):
    """The menu half of tear_down(): the user's drive-a/drive-b back, if a scenario changed them (set_drive_types).
    The unit saves them on the card, so this comes before the card is lent."""
    backup = backup_file(testdata)
    if not backup.exists():
        return
    saved = json.loads(backup.read_text())
    if not saved.get("settings"):
        return
    reset_link(link_port)
    con = bench_update.Console(console_port)
    try:
        for label, value in saved["settings"].items():
            if bench_update.get_choice(con, label) != value:
                bench_update.set_choice(con, label, value)
        bench_update.go_home(con)
    finally:
        con.close()
    del saved["settings"]
    backup.write_text(json.dumps(saved, indent=1))


def tear_down(console_port, link_port, testdata):
    """Puts the user's drive settings, IMAGE_A.CFG and IMAGE_B.CFG back from the backup (removing a file that wasn't
    there), and deletes the backup. The unit loads the user's images at its next start. Nothing to do without a
    backup (collect(finish=True) has done it)."""
    backup = backup_file(testdata)
    if not backup.exists():
        return False
    restore_settings(console_port, link_port, testdata)
    saved = json.loads(backup.read_text())
    _with_card(console_port, link_port, lambda mnt: _restore_files(mnt, saved))
    backup.unlink()
    return True


def check_report(report, paths=None):
    """The lines a start-up report must have for the tests to use the drives (paths, or the system disc's two
    files); the missing ones."""
    paths = paths or {"A": DRIVE_A, "B": DRIVE_B}
    want = (f"SD: A: {paths['A']} (IMD", f"SD: B: {paths['B']} (IMD")
    return [w for w in want if not any(l.startswith(w) for l in report)]

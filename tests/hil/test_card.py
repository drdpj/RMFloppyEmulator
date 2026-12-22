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

The tests that use the card keep their discs in their own folder, RMFE-TEST/, and put them in the drives by
the console's i command (choose; docs/testing.md, rule 10); the unit remembers a choice for its next
start itself (docs/sd-card.md). run_hil_sd.py and run_hil_protect.py use copies of the system disc (A: the system disc;
B: RMFE-TEST-B.IMD, a copy for the tests to change: set_up), copied onto the card only if they aren't on it.
run_mame_linked.py puts every scenario's discs on the card at once (S01-A.IMD, S01-B.IMD, ...: copy_all), chooses each
scenario's in turn, and copies them all off at the end, leaving fresh ones for the next run (collect_all): the card is
lent to the PC twice in a run, or once if the last run had the same scenarios, however many it has. What the user had in the drives is kept on the PC first (keep_users), in
testdata/linked/card-backup.json, with the user's drive-a/drive-b if a scenario needs another (set_drive_types), and
put back afterwards the same way (tear_down), even after a failure; until then the backup stays, and a later
set-up keeps it, so `--restore` (run_mame_linked.py) can put the user's back. The user's images are never written by
the tests: the scripts check the test's two are in the drives before anything is.

The card goes to the PC over USB from the settings menu, and back by an eject (tests/pico/bench_update.py), which
needs the bench's udev rule (docs/testing.md, "Releases").
"""
import fcntl
import hashlib
import json
import os
import pathlib
import re
import shutil
import struct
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


FAT_IOCTL_GET_ATTRIBUTES, FAT_IOCTL_SET_ATTRIBUTES = 0x80047210, 0x40047211  # linux/msdos_fs.h
ATTR_RO = 0x01


def _attributes(fd):
    return struct.unpack("I", fcntl.ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, bytes(4)))[0]


def read_only(path):
    """The file's FAT read-only attribute, as the card has it."""
    fd = os.open(path, os.O_RDONLY)
    try:
        return bool(_attributes(fd) & ATTR_RO)
    finally:
        os.close(fd)


def set_read_only(path, on):
    """Sets or clears it. Not with chmod: on exFAT, Linux's leaves the attribute on the card as it was."""
    fd = os.open(path, os.O_RDONLY)
    try:
        attr = _attributes(fd)
        want = attr | ATTR_RO if on else attr & ~ATTR_RO
        if want != attr:
            fcntl.ioctl(fd, FAT_IOCTL_SET_ATTRIBUTES, struct.pack("I", want))
    finally:
        os.close(fd)


def reset_link(link_port):
    """RTS pulsed, as the 480Z resets the unit: ends any command left open by a run cut short. The menu does its work
    on the card (a setting saved, say) only between commands, so until then it would wait."""
    with serial.Serial(link_port, 9600, parity=serial.PARITY_EVEN) as p:
        p.dtr, p.rts = True, True
        time.sleep(0.05)
        p.rts = False
        time.sleep(0.2)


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


def keep_users(console_port, testdata):
    """What the user has in the drives, into the backup, unless there is one already (from a run cut short, or with
    --leave-discs). While the PC has the card the drives are empty, whatever is in them, so that is waited out first."""
    bench_update.card_with_unit()
    backup = backup_file(testdata)
    if backup.exists():
        return
    con = bench_update.Console(console_port)
    try:
        con.folder("")  # fails if the unit hasn't its card
        images = home_images(con)
    finally:
        con.close()
    backup.parent.mkdir(parents=True, exist_ok=True)
    backup.write_text(json.dumps({"images": images}, indent=1))


def _copy_discs(mnt, testdata):
    os.makedirs(os.path.join(mnt, TEST_DIR), exist_ok=True)
    disc = pathlib.Path(testdata) / "images" / SYSTEM_DISC
    for path in (DRIVE_A, DRIVE_B):
        to = os.path.join(mnt, path)
        if os.path.exists(to):
            set_read_only(to, False)  # run_hil_protect.py cut short, or the menu, may have left it so
        shutil.copyfile(disc, to)


def set_up(console_port, link_port, testdata, fresh=False):
    """The test's copies of the system disc in drives A and B (DRIVE_A, DRIVE_B); tear_down() puts the
    user's back. They are copied onto the card, in a lend, only if they aren't on it, or if fresh."""
    keep_users(console_port, testdata)
    if fresh or not {SYSTEM_DISC, SCRATCH_B} <= on_card(console_port, link_port).keys():
        print("copying the test's discs onto the card")
        _with_card(console_port, link_port, lambda mnt: _copy_discs(mnt, testdata))
    choose(console_port, link_port, {"A": DRIVE_A, "B": DRIVE_B})


def on_card(console_port, link_port):
    """What is in RMFE-TEST/, as Console.folder() gives it ({} if there is no such folder), with no lend."""
    reset_link(link_port)  # the card is read only between commands
    con = bench_update.Console(console_port)
    try:
        return con.folder(TEST_DIR) or {}
    finally:
        con.close()


def _ready_file(testdata):
    """The scenarios' discs collect_all() left fresh on the card: {path on the card: its SHA-256}. Only while they
    are: copy_all() deletes it before a scenario can write to them."""
    return pathlib.Path(testdata) / "linked" / "card-discs.json"


def _scenario_files(testdata, plan):
    """{path on the card: the image it is a copy of}, for copy_all()'s plan."""
    return {path: pathlib.Path(testdata) / "images" / discs[letter]
            for n, discs in enumerate(plan, 1) if discs for letter, path in scenario_paths(n).items()}


def _sums(files):
    return {path: hashlib.sha256(image.read_bytes()).hexdigest() for path, image in files.items()}


def _fresh_scenario_files(mnt, files):
    """files, and no other scenario's, in RMFE-TEST/."""
    folder = os.path.join(mnt, TEST_DIR)
    os.makedirs(folder, exist_ok=True)
    for f in os.listdir(folder):
        if SCENARIO_FILE.fullmatch(f):
            os.remove(os.path.join(folder, f))
    for path, image in files.items():
        shutil.copyfile(image, os.path.join(mnt, path))


def copy_all(console_port, link_port, testdata, plan):
    """Every scenario's discs onto the card at once (run_mame_linked.py), in one lend, or none if the last run left
    them there fresh: plan is a list of {'A': image, 'B': image} (from testdata/images/), or None for a scenario that
    won't run; scenario n's go to scenario_paths(n). choose() then puts each one's in the drives. Returns the paths,
    in plan's order (None where plan has None)."""
    keep_users(console_port, testdata)
    files, ready = _scenario_files(testdata, plan), _ready_file(testdata)
    there = json.loads(ready.read_text()) if ready.exists() else {}
    ready.unlink(missing_ok=True)
    listed = on_card(console_port, link_port)
    if any(there.get(path) != sha or path.rpartition("/")[2] not in listed for path, sha in _sums(files).items()):
        _with_card(console_port, link_port, lambda mnt: _fresh_scenario_files(mnt, files))
    else:
        print("   on the card already, from the last run")
    return [scenario_paths(n) if discs else None for n, discs in enumerate(plan, 1)]


# ---- the drives, through the console; and the menu's list, for run_hil_protect.py ---------------------------------

LIST_NAME_COLS, ELLIPSIS = 38, "\x03"  # its names' width, and UI_ELLIPSIS (src/core/ui.h)
SCROLL_PAUSE, SCROLL_STEP = 1.0, 0.25  # seconds (UI_SCROLL_PAUSE_MS, UI_SCROLL_STEP_MS)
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


def _is_under_cursor(con, name):
    """Whether the entry under the cursor is name, which is too long for the list. Another may be cut to the same
    text, so this waits for it to scroll to its end (core/ui.c does it once, when the cursor comes to it)."""
    steps = len(name) - LIST_NAME_COLS
    end = time.monotonic() + SCROLL_PAUSE + (steps + 1) * SCROLL_STEP + SCROLL_PAUSE
    while time.monotonic() < end:
        if next((n for _, n, cur in _list(con.screen()) if cur), "") == name[-LIST_NAME_COLS:]:
            return True
    return False


def _move_to(con, name, step="+"):
    """Turns the knob until the chooser's cursor is on name: a page at a time to the end that way while it isn't on
    the screen, then the other (the list opens at the drive's image, which may be on either side of it)."""
    first, last = step, None
    long = len(name) > LIST_NAME_COLS
    listed = name[:LIST_NAME_COLS - 1] + ELLIPSIS if long else name
    for _ in range(200):
        rows = con.screen()
        entries = _list(rows)
        at = next((i for i, _, cur in entries if cur), None)
        if at is None:
            raise bench_update.Failed(f"no cursor in the list looking for {name}: {rows}")
        # the cursor's own row may be scrolling, so for a long name it is looked at by itself
        alike = [i for i, n, cur in entries if n == listed or (long and cur and n.strip(ELLIPSIS) in name)]
        for want in alike:
            if want != at:
                con.keys(("+" if want > at else "-") * abs(want - at))
                at = next((i for i, _, cur in _list(con.screen()) if cur), None)
            if not long or _is_under_cursor(con, name):
                return
            if at != want:
                break  # the list scrolled under it: look again
        if entries == last:  # that end of the list
            if step != first:
                raise bench_update.Failed(f"{name} isn't in {rows[1][1].strip()}")
            step = "-" if step == "+" else "+"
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
            _move_to(con, "../", "-")  # above the images
        con.keys("p")
    raise bench_update.Failed(f"couldn't open {want} in the list")


def home_images(con):
    """The menu taken home, and what is in the drives: {'A': path or None, 'B': ...}."""
    bench_update.go_home(con)
    return con.images()


def choose_discs(con, paths):
    """Puts paths ({'A': path or None to empty it, 'B': ...}, from the card's root) in the drives, by the console's i
    (src/pico/panel.h). The link must be between commands. The unit remembers them in IMAGE_x.CFG itself."""
    now = con.images()
    for drive, other in ("AB", "BA"):
        if now[drive] and now[drive] == paths[other]:
            con.insert(drive, None)  # out of the way first: an image can't be in both
    for drive in "AB":
        con.insert(drive, paths[drive])
    now = con.images()
    if now != paths:
        raise bench_update.Failed(f"the drives hold {now}, not {paths}")


def choose(console_port, link_port, paths):
    """choose_discs() for a script that has neither port open; any command left open on the link is ended first."""
    reset_link(link_port)  # the card is worked on only between commands
    con = bench_update.Console(console_port)
    try:
        choose_discs(con, paths)
    finally:
        con.close()


def collect_all(console_port, link_port, testdata, plan, got, keep=False):
    """After the last scenario, in one lend: each scenario's discs off the card (got: [(paths, out_dir)], into
    out_dir/A.imd and B.imd), and fresh copies of plan's in their place for the next run (unless keep). tear_down()
    comes first: the discs mustn't be in the drives. Returns [{'A': path, 'B': path}] in got's order."""
    files = _scenario_files(testdata, plan)

    def work(mnt):
        out = []
        for paths, out_dir in got:
            copied = {}
            for letter in "AB":
                copied[letter] = pathlib.Path(out_dir) / f"{letter}.imd"
                shutil.copyfile(os.path.join(mnt, paths[letter]), copied[letter])
            out.append(copied)
        if not keep:
            _fresh_scenario_files(mnt, files)
        return out

    out = _with_card(console_port, link_port, work)
    if not keep:
        _ready_file(testdata).write_text(json.dumps(_sums(files), indent=1))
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
    """The user's drive-a/drive-b back, if a scenario changed them (set_drive_types): tear_down() does it."""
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
    """Puts the user's drive settings and discs back from the backup, and deletes it. False if there
    was no backup: nothing to do."""
    backup = backup_file(testdata)
    if not backup.exists():
        return False
    restore_settings(console_port, link_port, testdata)
    choose(console_port, link_port, json.loads(backup.read_text())["images"])
    backup.unlink()
    return True


def finish(console_port, link_port, testdata, leave):
    """The end of a run: tear_down(), unless the test's discs are to be left in for another run (--leave-discs)."""
    if leave:
        print("the test's discs are still in the drives: run_mame_linked.py --restore puts the user's back")
    elif tear_down(console_port, link_port, testdata):
        print("the user's discs are in the drives again")


def add_leave_discs(ap):
    ap.add_argument("--leave-discs", action="store_true", help="more runs follow: don't put the user's discs back in"
                    " the drives (the last run without this does, or run_mame_linked.py --restore)")


def check_report(report, paths=None):
    """The lines a start-up report must have for the tests to use the drives (paths, or the system disc's two
    files); the missing ones."""
    paths = paths or {"A": DRIVE_A, "B": DRIVE_B}
    want = (f"SD: A: {paths['A']} (IMD", f"SD: B: {paths['B']} (IMD")
    return [w for w in want if not any(l.startswith(w) for l in report)]

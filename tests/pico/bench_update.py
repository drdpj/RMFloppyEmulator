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
"""The bench check before a release is tagged (docs/testing.md, "Releases", step 3), as one command: a user's
update, from the last release to the new firmware, on the bench's unit.

usage: bench_update.py [--last vX.Y.Z] [--uf2 FILE] [--keep-file] [--console PORT] [--port LINK_PORT] [--no-link]

  1. Gets the last published release's partition table and firmware UF2 (gh; checked against its SHA256SUMS), and
     the new UF2: by default the one GitHub's CI built for HEAD (the Firmware run of a pushed commit, waited for if
     it is still running), or --uf2. tools/fwinfo must find the new one installable, and newer.
  2. Installs the last release as a user would over BOOTSEL: the debugger puts the chip in BOOTSEL (the boot ROM's
     one-shot request, docs/testing.md "Firmware updates"), then the partition table and the UF2 are copied onto
     the RP2350 drive. A unit with firmware in a slot starts it after the table instead of coming back as the drive,
     so then BOOTSEL again for the UF2. The console must show the last version starting.
  3. Reads every row of the settings menu.
  4. Lends the card to the PC from the menu (USB storage no, then yes), copies the new UF2 onto it, and gives the card
     back (a SCSI eject).
  5. Installs it from the settings' Firmware row, listening on the link as a 480Z would (unless --no-link). The
     console must show it written, restarted into, newly installed and confirmed, and no restart in the 20 s after
     (a firmware that didn't confirm itself would be replaced by the old one at 16.7 s).
  6. Reads the settings again: each must be as before (matched by label: a new version may add options, which are
     printed). The link must have been quiet through the restart if the
     version restarting (the last one) holds the line through it (1.6.1 and later; before, one 00 is expected).
  7. Deletes the UF2 from the card (unless --keep-file) and gives the card back.

It needs an OpenOCD server (run_on_target.py's Tcl port), the probe's console, gh, udisksctl, and a udev rule that
ejects the card the first time it appears after the unit connects (docs/testing.md, "Releases"): the unit lends
the card to the PC whenever it connects, at every restart and after every eject by udisksctl power-off (the only
eject a user can make without root), and the menu can't use the card until it is back. Nothing may hold the
console or the link adapter, and no 480Z may be on the link. The unit is left on the new firmware, with the card.
Fails on anything unexpected, printing what it saw.
"""
import argparse
import glob
import hashlib
import json
import os
import pathlib
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

import serial

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import run_on_target as rot  # noqa: E402  (ports, the probe's Tcl, the whole-chip reset)

ROOT = rot.ROOT
REPO = "drdpj/RMFloppyEmulator"
FWINFO = ROOT / "build-tests" / "fwinfo"
QUIET_FROM = (1, 6, 1)  # the first version that holds the link at mark through its own restart
# The boot ROM's one-shot BOOTSEL request: watchdog scratch 4 to 7, then the whole-chip reset without clearing 4.
BOOTSEL = ("mww 0x400d801c 0xb007c0d3; mww 0x400d8020 0xfffffffe; mww 0x400d8024 2; mww 0x400d8028 0xb007c0d3; "
           f"mww 0x{rot.PSM_WDSEL:08x} 0x{rot.WDSEL_ALL_BUT_OSCILLATORS:08x}; "
           f"mww 0x{rot.WATCHDOG_CTRL:08x} 0x{rot.WATCHDOG_TRIGGER:08x}")
CARD_PART = "/dev/disk/by-id/usb-RMFE_SD_card_*-part1"
KEY_GAP = 0.35  # seconds between console keys: the menu takes them as a knob's


class Failed(Exception):
    pass


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if r.returncode:
        raise Failed(f"{' '.join(map(str, cmd))}: {(r.stderr or r.stdout).strip()}")
    return r.stdout


def mount(part):
    """Mounts a partition with udisksctl and returns where, or where it already is: the desktop may mount it itself
    (automount), even between our look and our mount."""
    for _ in range(10):
        where = run(["lsblk", "-no", "MOUNTPOINT", part]).strip()
        if where:
            return where
        try:
            return re.search(r" at (.+?)\.?$", run(["udisksctl", "mount", "-b", part]).strip())[1]
        except Failed as e:
            if "AlreadyMounted" not in str(e):
                raise
        time.sleep(0.5)
    raise Failed(f"{part}: mounted, but lsblk doesn't say where")


def vtuple(v):
    return tuple(int(x) for x in v.lstrip("v").split("."))


# ---- the console: a reader thread keeps every line with its time ------------------------------------------------

class Console:
    def __init__(self, port):
        self.p = serial.Serial(port, 115200, timeout=0.1)
        self.lines, self.lock, self.running = [], threading.Lock(), True
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def close(self):
        self.running = False
        self.reader.join()
        self.p.close()

    def _read(self):
        buf = b""
        while self.running:
            buf += self.p.read(4096)
            *done, buf = buf.split(b"\n")
            if done:
                now = time.monotonic()
                with self.lock:
                    self.lines += [(now, l.decode(errors="replace").rstrip("\r")) for l in done]

    def mark(self):
        with self.lock:
            return len(self.lines)

    def since(self, mark):
        with self.lock:
            return [l for _, l in self.lines[mark:]]

    def wait_for(self, pattern, mark, timeout, what):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            for l in self.since(mark):
                if re.search(pattern, l):
                    return l
            time.sleep(0.1)
        raise Failed(f"{what}: no '{pattern}' on the console within {timeout} s")

    def keys(self, keys):
        for k in keys:
            self.p.write(k.encode())
            time.sleep(KEY_GAP)

    def screen(self):
        """The menu's screen, as rows of (attribute, text), from the console's d."""
        m = self.mark()
        self.p.write(b"d")
        end, check, last_n = time.monotonic() + 3, time.monotonic() + 0.3, -1
        while time.monotonic() < end:
            time.sleep(0.02)
            lines = self.since(m)
            if any(l.startswith("DRIVE B|") for l in lines):  # the dump's last line
                break
            if time.monotonic() < check:
                continue
            check += 0.3  # firmware up to 1.6.4 has no such line: until no more rows come
            n = sum(l.startswith("SCREEN ") for l in lines)
            if n and n == last_n:
                break
            last_n = n
        out = {}
        for l in self.since(m):
            g = re.match(r"SCREEN +(\d+) (\d+)\|(.*)\|$", l)
            if g:
                out[int(g[1])] = (int(g[2]), g[3])
        if not out:
            raise Failed("the console's d printed no screen")
        return [out[i] for i in sorted(out)]

    def images(self):
        """What is in the drives, {'A': path or None, 'B': ...}, from the console's d (firmware after 1.6.4)."""
        m = self.mark()
        self.p.write(b"d")
        self.wait_for(r"^DRIVE B\|", m, 3, "the drives' images")
        found = [re.match(r"DRIVE ([AB])\|(.*)\|$", l) for l in self.since(m)]
        return {g[1]: g[2] or None for g in found if g}

    def insert(self, drive, path):
        """Puts path in drive ('A' or 'B'), or empties it for None, by the console's i (firmware after 1.7.0)."""
        m = self.mark()
        self.p.write(b"i")
        self.wait_for(r"^INSERT:", m, 3, "the console's i")
        self.p.write(f"{drive} {path or ''}\n".encode("latin-1"))
        done = self.wait_for(r"^UI: done ", m, 20, f"putting {path} in drive {drive}")
        if not done.startswith("UI: done ok"):
            raise Failed(f"putting {path} in drive {drive}: {done}")

    def folder(self, path):
        """What the menu would list in a folder of the card ("" for the root), by the console's f (firmware after
        1.7.0): {name: 'dir', 'img' or 'pro' (a write-protected image)}, or None if it can't be read."""
        m = self.mark()
        self.p.write(b"f")
        self.wait_for(r"^FOLDER:", m, 3, "the console's f")
        self.p.write(f"{path}\n".encode("latin-1"))
        done = self.wait_for(r"^UI: done ", m, 20, f"listing /{path}")
        if not done.startswith("UI: done ok"):
            if "can't read" in done:
                return None
            raise Failed(f"listing /{path}: {done}")
        lines = self.since(m)
        if "LIST more" in lines:
            raise Failed(f"/{path} has more than the unit lists")
        found = [re.match(r"LIST (dir|img|pro)\|(.*)\|$", l) for l in lines]
        return {g[2]: g[1] for g in found if g}


# ---- the menu --------------------------------------------------------------------------------------------------

def mode(rows):
    top = rows[0][1].strip()
    if top.startswith("Settings"):
        return "settings"
    if top.startswith("Image for") or top.endswith("choose an image"):  # an OLED's title, the TFT's
        return "choose"
    return "home"


def cursor_text(rows):
    for attr, text in rows:
        if attr == 2:  # UI_ATTR_CURSOR
            return text.strip()
    return None


def go_home(con):
    for _ in range(4):
        if mode(con.screen()) == "home":
            return
        con.keys("l")  # a long press: cancels an edit, else goes home, in the settings and the lists
    raise Failed("couldn't get the menu home")


def open_settings(con):
    go_home(con)
    for _ in range(3):  # after a start the first key only puts the splash screen away (core/ui.c)
        con.keys("l")
        rows = con.screen()
        if mode(rows) == "settings":
            return rows
    raise Failed(f"a long press at home didn't open the settings: {rows[0][1]!r}")


def settings_rows(con):
    """Every row of the settings menu, as the cursor passes it, from the top to Firmware."""
    open_settings(con)
    seen = []
    for _ in range(40):
        t = cursor_text(con.screen())
        if t is None:
            raise Failed("no cursor in the settings")
        if seen and t == seen[-1]:
            raise Failed(f"the settings stopped at {t!r} before the Firmware row")
        seen.append(t)
        if t.startswith("Firmware"):
            go_home(con)
            return seen
        con.keys("+")
    raise Failed("no Firmware row in the settings")


def settings_by_label(rows):
    """The settings' rows (settings_rows) as label: value, without the scroll markers, which move with the rows, or
    the Firmware row, which names the update on the card. Every option the old version has must come back with its
    value; a new version may add options (a row the old one hasn't got), which are printed."""
    out = {}
    for t in rows:
        if t.startswith(("Firmware", "Running")):
            continue
        label, _, value = t.rstrip(" \x04\x05").partition("  ")
        out[label] = value.strip()
    return out


def to_row(con, label):
    open_settings(con)
    for _ in range(40):
        t = cursor_text(con.screen()) or ""
        if t.startswith(label):
            return t
        con.keys("+")
    raise Failed(f"no {label!r} row in the settings")


def row_value(text):
    """A settings row's value: its last word, without the angle brackets it has while it is being changed, or the
    arrow that ends the top or bottom row when there are more rows above or below (UI_MORE_UP, UI_MORE_DOWN in
    src/core/ui.h)."""
    words = (text or "").replace("\x04", " ").replace("\x05", " ").split()
    return words[-1].strip("<>") if words else ""


def set_choice(con, label, want):
    """Sets a setting from the knob, turning through its values until the row shows `want`, and saves it (a
    press)."""
    t = to_row(con, label)
    if row_value(t) == want:
        return
    con.keys("p")
    for turn, times in (("+", 4), ("-", 8)):  # the end of the list may stop the turn rather than wrap
        for _ in range(times):
            con.keys(turn)
            if row_value(cursor_text(con.screen())) != want:
                continue
            con.keys("p")
            end = time.monotonic() + 10  # the press saves it, to the card or the flash: "Saving..." meanwhile
            while time.monotonic() < end:
                rows = con.screen()
                if not any("Saving" in text for _, text in rows):
                    if row_value(cursor_text(rows)) != want:
                        raise Failed(f"{label} didn't stay {want}: {cursor_text(rows)!r}")
                    return
                time.sleep(0.5)
            raise Failed(f"{label}: still saving after 10 s")
    con.keys("l")
    raise Failed(f"couldn't set {label} to {want}: the row shows {cursor_text(con.screen())!r}")


def get_choice(con, label):
    return row_value(to_row(con, label))


# ---- the card, over USB ------------------------------------------------------------------------------------------

def card_part():
    found = glob.glob(CARD_PART)
    return os.path.realpath(found[0]) if found else None


def lend_card(con):
    """Gives the card to the PC (USB storage off, then on) and mounts it; returns the mount point."""
    for attempt in range(2):  # the bench's udev rule ejects the first lend after the unit (re)connects
        set_choice(con, "USB storage", "no")
        time.sleep(1)
        set_choice(con, "USB storage", "yes")
        go_home(con)
        end = time.monotonic() + 20
        while time.monotonic() < end and not card_part():
            time.sleep(0.5)
        time.sleep(8)  # long enough for the udev rule's eject, if it is going to
        part = card_part()
        if part:
            return part, mount(part)
    raise Failed("the card didn't stay lent to the PC")


def card_settled(timeout=45, quiet=8):
    """Waits until the card has been with the unit for `quiet` s. The unit lends it whenever it (re)connects to the PC
    (a restart, or udisksctl power-off), and the bench's udev rule ejects that first lend: so after either, the card
    goes to the PC for a few seconds and comes back."""
    end, since = time.monotonic() + timeout, time.monotonic()
    while time.monotonic() < end:
        if card_part():
            since = time.monotonic()
        elif time.monotonic() - since >= quiet:
            return
        time.sleep(0.5)
    raise Failed("the card stays on the PC: the bench's udev rule (docs/testing.md, \"Releases\") should eject it "
                 "when the unit connects")


def give_back_card(part):
    """Unmounts the card and ejects it (udisksctl power-off: a SCSI START STOP UNIT, then the USB device is dropped,
    and reconnects), which gives it back to the unit."""
    run(["sync"])
    if run(["lsblk", "-no", "MOUNTPOINT", part]).strip():
        run(["udisksctl", "unmount", "-b", part])
    time.sleep(2)  # an eject straight after the unmount can be missed, and the unit then keeps the card lent
    run(["udisksctl", "power-off", "-b", "/dev/" + run(["lsblk", "-no", "PKNAME", part]).strip()])
    time.sleep(3)
    card_settled()


def card_with_unit():
    """Waits until the unit has its card, and takes it back from the PC if the udev rule doesn't: after two restarts
    close together the PC sees a reset, not a new device, and the rule ejects nothing. Never if it is mounted."""
    try:
        card_settled(timeout=20)
    except Failed:
        part = card_part()
        if not part or run(["lsblk", "-no", "MOUNTPOINT", part]).strip():
            raise
        give_back_card(part)


# ---- BOOTSEL ---------------------------------------------------------------------------------------------------

def rp2350_drive(timeout):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        for dev in json.loads(run(["lsblk", "-J", "-o", "PATH,LABEL,MOUNTPOINT"]))["blockdevices"]:
            for d in [dev] + dev.get("children", []):
                if d.get("label") == "RP2350":
                    return d.get("mountpoint") or mount(d["path"])
        time.sleep(0.5)
    return None


def bootsel(server):
    rot.tcl(server, "catch {targets rp2350.dap.core0; halt}")
    rot.tcl(server, "catch {%s}" % BOOTSEL)
    time.sleep(0.2)
    rot.tcl(server, "catch {targets rp2350.dap.core0; resume}")
    drive = rp2350_drive(20)
    if not drive:
        raise Failed("the chip didn't come up as the RP2350 drive in BOOTSEL")
    return drive


def install_over_bootsel(con, server, table, uf2, version):
    print(f"installing {version} over BOOTSEL: the partition table, then {uf2.name}")
    drive = bootsel(server)
    run(["cp", str(table), drive + "/"])
    run(["sync"])
    time.sleep(3)
    drive = rp2350_drive(10)
    if not drive:  # it started the firmware in a slot instead
        print("        (the unit started its firmware after the table: BOOTSEL again)")
        drive = bootsel(server)
    m = con.mark()
    run(["cp", str(uf2), drive + "/"])
    run(["sync"])
    con.wait_for(rf"^RMFloppyEmulator v{re.escape(version)} ", m, 30, f"{version} from BOOTSEL")
    slot = con.wait_for(r"^FW: running from slot", m, 10, f"{version} from BOOTSEL")
    print(f"        {slot}")


# ---- the files ---------------------------------------------------------------------------------------------------

def fwinfo(uf2):
    out = run([str(FWINFO), str(uf2)]).strip().splitlines()[-1]
    g = re.match(r"installable: RMFloppyEmulator (\S+) ", out)
    if not g:
        raise Failed(f"fwinfo: {uf2} isn't installable: {out}")
    return g[1]


def last_release(tag, work):
    if not tag:
        tag = run(["gh", "release", "view", "-R", REPO, "--json", "tagName", "--jq", ".tagName"]).strip()
    d = work / "last"
    d.mkdir()
    run(["gh", "release", "download", tag, "-R", REPO, "-D", str(d), "-p", "rmfloppyemulator-partitions.uf2",
         "-p", f"rmfloppyemulator-{tag[1:]}.uf2", "-p", "SHA256SUMS"])
    for line in (d / "SHA256SUMS").read_text().splitlines():
        digest, name = line.split()
        if (d / name).exists() and hashlib.sha256((d / name).read_bytes()).hexdigest() != digest:
            raise Failed(f"{tag}'s {name} doesn't match its SHA256SUMS")
    return tag, d / "rmfloppyemulator-partitions.uf2", d / f"rmfloppyemulator-{tag[1:]}.uf2"


def ci_uf2(work):
    sha = run(["git", "-C", str(ROOT), "rev-parse", "HEAD"]).strip()
    if run(["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"]).strip():
        print("        (the working tree has changes: CI's UF2 is HEAD's, without them)")
    if not run(["git", "-C", str(ROOT), "branch", "-r", "--contains", sha]).strip():
        raise Failed(f"HEAD ({sha[:7]}) isn't pushed, so CI hasn't built it: push it, or give --uf2")
    runs = json.loads(run(["gh", "run", "list", "-R", REPO, "--commit", sha, "--workflow", "firmware.yml", "--json",
                           "databaseId,status,conclusion"]))
    if not runs:
        raise Failed(f"no Firmware run for {sha[:7]} (a commit of docs alone doesn't build): give --uf2")
    rid = runs[0]["databaseId"]
    if runs[0]["status"] != "completed":
        print(f"        waiting for CI's Firmware run {rid}")
        subprocess.run(["gh", "run", "watch", str(rid), "-R", REPO, "--exit-status"], capture_output=True)
    d = work / "new"
    run(["gh", "run", "download", str(rid), "-R", REPO, "-n", f"rmfloppyemulator-{sha}", "-D", str(d)])
    return d / "rmfloppyemulator.uf2", f"CI's build of {sha[:7]}"


# ---- the link, heard as a 480Z ------------------------------------------------------------------------------------

class Listener:
    def __init__(self, port):
        self.p = serial.Serial(port, 9600, parity=serial.PARITY_EVEN, timeout=0.05)
        self.p.dtr, self.p.rts = True, False  # the unit may send; no reset
        self.heard, self.on = [], False
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        while True:
            b = self.p.read(64)
            if b and self.on:
                self.heard.append(b.hex(" "))

    def start(self):
        self.p.reset_input_buffer()
        self.heard, self.on = [], True

    def stop(self):
        time.sleep(0.2)
        self.on = False
        return self.heard


# ---- the check ---------------------------------------------------------------------------------------------------

def check(args, con, server, link, work):
    tag, table, last_uf2 = last_release(args.last, work)
    last = fwinfo(last_uf2)
    new_uf2, source = (pathlib.Path(args.uf2), args.uf2) if args.uf2 else ci_uf2(work)
    new = fwinfo(new_uf2)
    print(f"from {tag} (its table and UF2) to {new} ({source})")
    if vtuple(new) <= vtuple(last):
        raise Failed(f"{new} isn't newer than {last}: the unit would take it as a downgrade")

    install_over_bootsel(con, server, table, last_uf2, last)
    time.sleep(3)
    card_settled()

    before = settings_rows(con)
    print("settings: " + "; ".join(before))

    part, mnt = lend_card(con)
    name = f"rmfloppyemulator-{new}.uf2"
    run(["cp", str(new_uf2), f"{mnt}/{name}"])
    print(f"copied {name} onto the card")
    give_back_card(part)

    row = to_row(con, "Firmware")
    if new not in row:
        raise Failed(f"the Firmware row offers {row!r}, not {new}")
    con.keys("p")
    m = con.mark()
    if link:
        link.start()
    con.keys("p")
    con.wait_for(rf"^FW: v{re.escape(new)} written into slot", m, 60, "the update")
    con.wait_for(rf"^RMFloppyEmulator v{re.escape(new)} ", m, 20, "the restart")
    con.wait_for(rf"^FW: v{re.escape(new)} installed and confirmed: it stays", m, 20, "the confirmation")
    heard = link.stop() if link else None
    print("\n".join("        " + l for l in con.since(m) if l.startswith(("FW:", "RMFloppyEmulator v"))))
    m2 = con.mark()
    time.sleep(20)
    card_settled()
    if any(l.startswith("RMFloppyEmulator v") for l in con.since(m2)):
        raise Failed("the unit restarted again after confirming: " + "; ".join(con.since(m2)[:5]))
    print(f"{new} installed from the card, confirmed, and still running 20 s later")

    after = settings_rows(con)
    was, now = settings_by_label(before), settings_by_label(after)
    if any(now.get(label) != value for label, value in was.items()):
        raise Failed(f"the settings changed:\n  before {before}\n  after  {after}")
    added = [f"{label} {value}".strip() for label, value in now.items() if label not in was]
    print("the settings are as before" + (f"; new in {new}: {', '.join(added)}" if added else ""))

    if link:
        if vtuple(last) >= QUIET_FROM and heard:
            raise Failed(f"{last} restarting sent the 480Z {heard}: it should hold the line")
        print(f"the link through the restart: {' '.join(heard) or 'nothing'}"
              + ("" if vtuple(last) >= QUIET_FROM else f" ({last} doesn't hold the line: one 00 is expected)"))

    if not args.keep_file:
        part, mnt = lend_card(con)
        os.remove(f"{mnt}/{name}")
        give_back_card(part)
        print(f"deleted {name} from the card")
    go_home(con)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--last", help="the release to update from (default: the latest published)")
    ap.add_argument("--uf2", help="the new firmware (default: CI's build of HEAD)")
    ap.add_argument("--keep-file", action="store_true", help="leave the new UF2 on the card")
    ap.add_argument("--console", help="the probe's console port (default: by USB ID, or RMFE_CONSOLE_PORT)")
    ap.add_argument("--port", help="the adapter on the unit's link socket (default: by USB ID, or RMFE_LINK_PORT)")
    ap.add_argument("--no-link", action="store_true", help="don't listen on the link (no adapter)")
    args = ap.parse_args()
    if not FWINFO.exists():
        sys.exit(f"missing {FWINFO}: build the host tests (cmake -S tests -B build-tests) first")
    try:
        server = socket.create_connection(("localhost", rot.TCL_PORT), timeout=60)
    except OSError:
        sys.exit("no OpenOCD server: start one (CLAUDE.md, Debug) so the chip can be put in BOOTSEL")
    con = Console(rot.find_port("console", args.console))
    link = None if args.no_link else Listener(rot.find_port("link", args.port))
    git = run(["git", "-C", str(ROOT), "describe", "--always", "--dirty"]).strip()
    print(f"git {git}")
    with tempfile.TemporaryDirectory() as work:
        try:
            check(args, con, server, link, pathlib.Path(work))
        except Failed as e:
            print(f"FAIL  {e}")
            sys.exit(1)
    print("PASSED")


if __name__ == "__main__":
    main()

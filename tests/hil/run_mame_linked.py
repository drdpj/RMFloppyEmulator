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
"""MAME's emulated 480Z with the real unit: the MAME scenarios, played through the Pico 2 (docs/testing.md
section 4, "MAME in the loop").

usage: run_mame_linked.py SCENARIO.scn ... [--port LINK_PORT] [--console CONSOLE_PORT] [--out DIR] [--keep-card]
                         [--use-menu]
       run_mame_linked.py --restore      (put the user's IMAGE_A.CFG and IMAGE_B.CFG back, if a run was cut short)

Each scenario (tests/mame/scenarios/) runs in MAME's rm480z at real speed, windowless, with the rmfe_link device
(tools/mame/rmfe_link.patch) in place of MAME's own disc unit, and tools/mame/link_bridge.py relaying the link to the
adapter on the unit's link socket (docs/testing.md section 4). The Pico runs the device firmware with its card, and
the test's own discs (tests/hil/test_card.py): first, over USB, fresh copies of every scenario's discs go into the
card's RMFE-TEST/ folder at once (S01-A.IMD, S01-B.IMD, ...; B the system disc when a scenario names none), and
the drives are pointed at the first's; at the end they all come off the card together, the user's IMAGE_A.CFG and
IMAGE_B.CFG are put back, and the unit restarted with the user's discs. So the card is lent to the PC twice in a
run. A scenario without a disc in A, or with a write-protected disc or a dropped sector, is refused.

For each scenario it:
  - puts its two discs in the drives from the menu, through the console (test_card.choose), unless they are in;
  - sets the unit's drive type for a scenario that says so (drive-type B 80: format_qd; B 8in: eight_inch_*),
    from the settings menu, and back to the user's for the others;
  - restarts the Pico through the OpenOCD server (which it needs), and stops unless the start-up report shows the
    test's two discs in A and B;
  - runs the scenario, logging the link from the 480Z's side (MAME's emulated time) and the bridge's turnaround;
  - with --use-menu, works the menu through the console all the while (src/pico/panel.h: lists both drives'
    folders, scrolls, goes home, redraws the whole screen; never changes a disc), so the scenario shows the menu
    doesn't hold up the link; then prints the firmware's report (STATS: peak stacks, the longest menu step);
  - checks MAME kept real speed and the link was idle for the last second (unless the scenario says busy-at-end);
  - compares the bytes the 480Z sent and received with the MAME reference trace (testdata/traces/<name>.trace),
    reporting each difference. These are not failures: the 480Z may take another path if, say, the drive type
    differs (rm_mq2's drives are 80-track; the card's are what RMFE.CFG says);
and after the last, copies every scenario's discs off the card over USB, into OUT/<name>/A.imd and B.imd, and
compares them with the discs MAME's own unit left (testdata/traces/<name>.<drive>.imd; the original for a drive the
scenario doesn't use) as level 2 does (tests/mame/compare.py: every track's sector IDs, each sector's data and
status, with the scenario's declared differences). A difference fails. The scenarios' files are then deleted from
the card (not with --keep-card).

Writes the link log, the bridge's log, MAME's output and the screen snapshots to OUT/<name>/ (default
testdata/linked/: they hold RM bytes, so they stay out of git).

Environment: RMFE_MAME (the rm480z build with the rmfe_link patch), RMFE_MAME_ROMS (default
background-docs/mame-romsets), RMFE_TESTDATA (default testdata/), RMFE_LINK_PORT, RMFE_CONSOLE_PORT.
"""
import argparse
import concurrent.futures
import os
import pathlib
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

import serial

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "hil"))
sys.path.insert(0, str(ROOT / "tests" / "mame"))
import compare  # noqa: E402  (undo_double_step: MAME's 80-track geometry)
import run_hil  # noqa: E402
import run_hil_sd  # noqa: E402  (Unit, drive_byte, record_location, the card's images)
import scenario as scn  # noqa: E402
import test_card  # noqa: E402  (the test's own discs on the card)

SYSTEM_DISC = run_hil_sd.SYSTEM_DISC
QUIET_SECONDS = 1.0
MIN_SPEED = 95.0  # percent: MAME must keep up with real time, or the 480Z's timing isn't real


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def link_events(path):
    out = []
    for line in path.read_text().splitlines():
        p = line.split()
        if len(p) == 3:
            out.append((float(p[0]), p[1], int(p[2], 16)))
    return out


def byte_stream(events):
    """The link as the 480Z saw it: '<xx' from the 480Z, '>xx' to it, in order."""
    return [("<" if k.startswith("RX") else ">") + f"{v:02X}" for _, k, v in events if k in ("RX", "RX!", "TX")]


def compare_with_reference(trace, events):
    import difflib
    ref = byte_stream(link_events_from_trace(trace))
    ours = byte_stream(events)
    if ref == ours:
        return f"identical to the MAME reference ({len(ref)} bytes)", []
    sm = difflib.SequenceMatcher(None, ref, ours, autojunk=False)
    diffs = []
    for op, i1, i2, j1, j2 in sm.get_opcodes():
        if op == "equal":
            continue
        ctx = " ".join(ours[max(0, j1 - 6):j1])
        diffs.append(f"{op} at byte {j1} (after ...{ctx}): MAME {' '.join(ref[i1:i2][:16])}"
                     f"{' ...' if i2 - i1 > 16 else ''} ({i2 - i1}), here {' '.join(ours[j1:j2][:16])}"
                     f"{' ...' if j2 - j1 > 16 else ''} ({j2 - j1})")
    same = sum(b.size for b in sm.get_matching_blocks())
    return f"{same} of {len(ref)} reference bytes in the same order; {len(ours)} here", diffs


def link_events_from_trace(trace):
    out = []
    for line in trace.read_text().splitlines():
        p = line.split()
        if len(p) == 3 and p[1] in ("RX", "TX"):
            try:
                out.append((float(p[0]), p[1], int(p[2], 16)))
            except ValueError:
                pass
    return out


def restart_pico(server, console, far, paths):
    report = run_hil_sd.restart(server, console, far)
    if not any("serving the 480Z link" in l for l in report):
        raise SystemExit("the Pico didn't come back after a reset:\n  " + "\n  ".join(report))
    # rmfe_link serialises at the IDC's 125000, and MAME's ROS sends its 00 at 8N2 too (core/link.h)
    if not any("going fast at 125000 baud, the ROS's boot block at 125000 baud" in l for l in report):
        raise SystemExit("this test needs fast-baud and boot-baud = 125000 in RMFE.CFG:\n  " + "\n  ".join(report))
    # Afterwards every record that differs from the system disc is written back, so the drives must hold the test's
    # own discs (test_card.py), and nothing else: on 2026-12-19 the card's first image, the unit's fallback when no
    # IMAGE_x.CFG names one, was in A, and the put-back rewrote it as the system disc.
    missing = test_card.check_report(report, paths)
    if missing:
        raise SystemExit(f"the drives don't hold the test's discs (A {paths['A']}, B {paths['B']}), so nothing is"
                         " run or written. The start-up report:\n  " + "\n  ".join(report))
    return report


# From home: show the cursor (the first turn only does that), drive A's list, B's list, a full redraw
# (src/pico/panel.h). Never a setting: a long press at home opens the settings, and if a list is refused as busy the
# keys can end up there, but every press that could save follows a long press that cancelled.
MENU_KEYS = "-p+++---l" "+p----++l-" "r"
MENU_KEY_GAP = 0.1  # seconds


def go_home(console, heard):
    """Long presses until the screen (the d key's dump) is home: a long press goes home from a list or the settings,
    cancels a change to a setting, and at home opens the settings."""
    for _ in range(4):
        console.write(b"d")
        time.sleep(0.5)
        text = console.read(console.in_waiting).decode(errors="replace")
        heard.append(text)
        title = next((l for l in text.splitlines() if l.startswith("SCREEN  0 ")), "")
        if "RMFloppyEmulator" in title:
            return
        console.write(b"l")
        time.sleep(MENU_KEY_GAP)
    raise SystemExit("the menu didn't come home")


def use_menu(console, stop):
    """Works the menu through the console until stop is set; returns how many keys were sent and what the console
    said meanwhile (read as it goes, so the serial buffer never fills)."""
    sent, heard = 0, []
    go_home(console, heard)
    while not stop.is_set():
        for k in MENU_KEYS:
            console.write(k.encode())
            sent += 1
            time.sleep(MENU_KEY_GAP)
            heard.append(console.read(console.in_waiting).decode(errors="replace"))
        go_home(console, heard)
    return sent, "".join(heard)


def menu_report(console):
    """The firmware's STATS line, and the menu's requests and answers seen on the console."""
    console.reset_input_buffer()
    console.write(b"s")
    end = time.monotonic() + 2
    while time.monotonic() < end:
        line = console.readline().decode(errors="replace").strip()
        if line.startswith("STATS:"):
            return line
    return "no STATS line"


def scenario_discs(s):
    """The discs a scenario puts in A and B ({'A': image, 'B': image}; B the system disc if it names none), or None
    if it can't run on the card: no disc in A, a write-protected disc or a dropped sector."""
    if "A" not in s.drives or s.readonly or s.drops:
        return None
    return {"A": s.drives["A"], "B": s.drives.get("B", SYSTEM_DISC)}


def run_scenario(s, args, mame, roms, testdata, server, console, paths):
    print(f"== {s.name}")
    if paths is None:
        print("   refused: needs no disc in A, a write-protected disc or a dropped sector, which the card can't give")
        return None
    out = args.out / s.name
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    problems = []

    far = run_hil.Far480Z(args.port)
    restart_pico(server, console, far, paths)
    if args.save_delay:
        presses = (0, 250, 500, 1000, 2000, 4000).index(args.save_delay)
        end = time.monotonic() + 5  # core 1 reads keys once its display is up: "UI: display ..."
        while time.monotonic() < end and b"UI: display" not in console.readline():
            pass
        console.reset_input_buffer()
        console.write(b"w" * presses)
        time.sleep(0.5)
        said = console.read(console.in_waiting).decode(errors="replace")
        if f"takes {args.save_delay} ms longer" not in said:
            raise SystemExit(f"the save delay wasn't set: {said!r}")
        print(f"   test hook: every save takes {args.save_delay} ms longer")
    far.p.close()

    port = free_port()
    bridge = subprocess.Popen([sys.executable, str(ROOT / "tools" / "mame" / "link_bridge.py"), "--once",
                               "--listen", f"127.0.0.1:{port}", "--port", args.port, "--log", str(out / "bridge.log")],
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    first = bridge.stdout.readline()
    if not first.startswith("bridge:"):
        raise SystemExit(f"the bridge didn't start: {first}{bridge.stdout.read()}")

    snaps = sorted(set(s.snaps) | {s.seconds - 0.5})
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", MQ2_KEYS=s.mq2_keys(),
               MQ2_SNAP=",".join(f"{t:g}" for t in snaps), RMFE_LINK_LOG=str(out / "link.log"),
               RMFE_LINK=f"127.0.0.1:{port}")
    cmd = [str(mame), "rm480z", "-rompath", str(roms), "-rs232", "rmfe_link",
           "-autoboot_script", str(ROOT / "tools" / "mame" / "mq2trace.lua"), "-video", "none", "-sound", "none",
           "-seconds_to_run", f"{s.seconds:g}", "-skip_gameinfo"]  # no -nothrottle: real speed
    t0 = time.monotonic()
    stop, menu = threading.Event(), None
    if args.use_menu:
        console.reset_input_buffer()
        menu = concurrent.futures.ThreadPoolExecutor(1).submit(use_menu, console, stop)
    try:
        r = subprocess.run(cmd, cwd=out, env=env, capture_output=True, text=True, timeout=s.seconds * 3 + 60)
    finally:
        stop.set()
    if menu:
        sent, heard = menu.result()
        lists = heard.count("UI: list"), heard.count("UI: done ok")
        print(f"   menu: {sent} keys sent; {lists[0]} folder lists asked for, {lists[1]} answered")
        if lists[0] == 0 or lists[1] < lists[0] - 1:  # the last may still be on its way
            problems.append(f"the menu didn't work while the scenario ran ({lists[0]} lists, {lists[1]} answered)")
        print(f"   {menu_report(console)}")
    (out / "mame.out").write_text(r.stdout + r.stderr)
    bridge_out = bridge.communicate(timeout=30)[0]
    (out / "bridge.out").write_text(first + bridge_out)
    print(f"   MAME ran {s.seconds:g} s in {time.monotonic() - t0:.1f} s")
    for line in bridge_out.splitlines():
        if "turnaround" in line or "bytes to the unit" in line:
            print("   " + line)
    if r.returncode != 0:
        problems.append(f"MAME failed ({r.returncode}): {r.stderr.strip()[-300:]}")
    m = re.search(r"Average speed: ([\d.]+)%", r.stdout + r.stderr)
    speed = float(m.group(1)) if m else 0.0
    if speed < MIN_SPEED:
        problems.append(f"MAME ran at {speed:.1f}% of real speed (needs {MIN_SPEED:g}%)")

    events = link_events(out / "link.log")
    link = [t for t, k, _ in events if k in ("RX", "RX!", "TX")]
    if not link:
        problems.append("no link traffic")
    elif link[-1] > s.seconds - QUIET_SECONDS:
        if s.busy_at_end:  # declared in the scenario, as make_traces.py allows it
            print(f"   the link busy at the end, as the scenario says: {s.busy_at_end}")
        else:
            problems.append(f"the link was still busy at {link[-1]:.3f} s of {s.seconds:g} s")
    flagged = [(t, v) for t, k, v in events if k == "RX!"]
    if flagged:
        print(f"   {len(flagged)} bytes from the 480Z had bad parity as MAME sent them (relayed with good parity): "
              + ", ".join(f"{v:02X} at {t:.3f}" for t, v in flagged[:6]))

    trace = s.trace_path(testdata)
    if trace.exists():
        summary, diffs = compare_with_reference(trace, events)
        print(f"   link: {summary}")
        for d in diffs[:8]:
            print(f"     {d}")
        if len(diffs) > 8:
            print(f"     ... {len(diffs) - 8} more")
    else:
        print(f"   link: no reference trace ({trace.name}); run tests/mame/make_traces.py for one")

    return problems


def compare_card(s, testdata, got):
    """The test's discs, as copied off the card at the end (got: {'A': path, 'B': path}), against the discs MAME's
    own unit left: every track's sector IDs in order, and each sector's data and status, as level 2 compares them
    (tests/mame/compare.py, with the scenario's declared differences). A drive the scenario doesn't use is compared
    with the original."""
    problems = []
    for letter in "AB":
        mames = (s.mame_image_path(testdata, letter) if letter in s.drives
                 else testdata / "images" / SYSTEM_DISC)
        if not mames.exists():
            problems.append(f"no disc from MAME's run: {mames}")
            continue
        found = compare.compare_discs(got[letter], mames, letter, s.differs)
        verdict = "the same" if not found else f"{len(found)} differences"
        print(f"   drive {letter}: the card's disc against MAME's: {verdict}")
        problems += found[:10]
    return problems


def main():
    # timeout(1) stops a run with SIGTERM: as an exit, so the card is still put back (test_card.tear_down)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scenarios", nargs="*", type=pathlib.Path)
    ap.add_argument("--port", help="the adapter on the unit's link socket (default: by USB ID, or RMFE_LINK_PORT)")
    ap.add_argument("--console", help="the probe's console port (default: found by USB ID, or RMFE_CONSOLE_PORT)")
    ap.add_argument("--out", type=pathlib.Path, help="where to put the logs (default RMFE_TESTDATA/linked)")
    ap.add_argument("--keep-card", action="store_true", help="leave the test's discs as the last scenario left them")
    ap.add_argument("--restore", action="store_true", help="only put the user's IMAGE_A.CFG and IMAGE_B.CFG back")
    ap.add_argument("--save-delay", type=int, choices=(0, 250, 500, 1000, 2000, 4000), default=0,
                    help="test hook: make every save on the card take this many ms longer (src/pico/panel.h, key w)")
    ap.add_argument("--use-menu", action="store_true", help="work the menu through the console during each scenario")
    args = ap.parse_args()

    roms = pathlib.Path(os.environ.get("RMFE_MAME_ROMS", ROOT / "background-docs" / "mame-romsets"))
    testdata = pathlib.Path(os.environ.get("RMFE_TESTDATA", ROOT / "testdata"))
    args.out = (args.out or testdata / "linked").resolve()
    args.port = run_hil.PORTS.find_port("link", args.port)
    if not (testdata / "images" / SYSTEM_DISC).exists():
        sys.exit(f"missing {testdata / 'images' / SYSTEM_DISC}")  # missing data fails (docs/testing.md rule 7)

    console_port = run_hil.PORTS.find_port("console", args.console)
    if args.restore:
        done = test_card.tear_down(console_port, args.port, testdata)
        print("the user's IMAGE files (and drive settings) put back" if done else "nothing to put back: no backup")
        sys.exit(0)
    if not args.scenarios:
        ap.error("no scenarios")
    found = os.environ.get("RMFE_MAME") or shutil.which("rm480z")
    if not found or not pathlib.Path(found).is_file():
        sys.exit("MAME's rm480z build not found: set RMFE_MAME to it, or put it on the PATH")
    mame = pathlib.Path(found)
    try:
        server = socket.create_connection(("localhost", run_hil.run_on_target.TCL_PORT), timeout=60)
    except OSError:
        sys.exit("needs an OpenOCD server: the Pico is restarted before each scenario, and its start-up report must"
                 " show the test's discs in the drives before anything is written to them")
    git = subprocess.run(["git", "-C", str(ROOT), "describe", "--always", "--dirty"], capture_output=True,
                         text=True).stdout.strip()
    print(f"git {git}; MAME {mame}")

    plan = [scn.Scenario(path) for path in args.scenarios]
    print(f"the card: every scenario's discs in {test_card.TEST_DIR}/, and the drives pointed at the first's")
    t0 = time.monotonic()
    where = test_card.set_up_all(console_port, args.port, testdata, [scenario_discs(s) for s in plan])
    print(f"   ({time.monotonic() - t0:.0f} s)")
    results, ran = {}, []
    in_drives = next((p for p in where if p), None)  # set_up_all points the drives at the first's
    try:
        for s, paths in zip(plan, where):
            if s.drive_types or test_card.has_saved_settings(testdata):
                test_card.set_drive_types(console_port, args.port, testdata, s.drive_types)
                if s.drive_types:
                    print(f"== {s.name}: " + ", ".join(f"drive {k} " + ("8-inch" if v == "8in" else f"{v}-track")
                                                       for k, v in s.drive_types.items()))
            if paths:
                discs = scenario_discs(s)
                if discs != test_card.system_discs():
                    print(f"== {s.name}: A {discs['A']}, B {discs['B']}")
                if paths != in_drives:
                    test_card.choose(console_port, args.port, paths)
                    in_drives = paths
            with serial.Serial(console_port, 115200, timeout=0.2) as console:
                problems = run_scenario(s, args, mame, roms, testdata, server, console, paths)
            results[s.name] = problems
            if problems is not None:
                ran.append((s, paths))
        print("== the discs: all off the card, and the user's files put back")
        test_card.restore_settings(console_port, args.port, testdata)  # the menu's half, before the card is lent
        t0 = time.monotonic()
        got = test_card.collect_all(console_port, args.port, testdata,
                                    [(paths, args.out / s.name) for s, paths in ran], keep=args.keep_card)
        print(f"   ({time.monotonic() - t0:.0f} s)")
        for (s, _), discs in zip(ran, got):
            print(f"== {s.name}")
            results[s.name] += compare_card(s, testdata, discs)
        for name, problems in results.items():
            for p in problems or []:
                print(f"   FAIL {name}: {p}")
    finally:
        test_card.tear_down(console_port, args.port, testdata)
        print("the card: the user's IMAGE_A.CFG and IMAGE_B.CFG put back")
        run_hil.run_on_target.reset_chip(server)  # so the unit has the user's discs in again

    print("\nsummary")
    for name, problems in results.items():
        print(f"  {name:20} {'refused' if problems is None else 'FAIL' if problems else 'ok'}")
    sys.exit(1 if any(results.values()) else 0)


if __name__ == "__main__":
    main()

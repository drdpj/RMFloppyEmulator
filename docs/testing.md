# Testing

There are four levels of test. Each catches mistakes the others can't. Read the rules in section 1 before writing or
running any test.

| Level | What it checks | Where | Runs on | When |
|---|---|---|---|---|
| 1. Unit | each `src/core` module on its own | `tests/test_*.c` (Unity, CTest) | PC; also the Pico 2 (`tests/pico/`) | every change; on the Pico 2 at least before a release |
| 2. MAME comparison | our drive logic says exactly what the real IDC firmware says, byte for byte | `tests/mame/` (CTest label `mame`) | PC (MAME to make the traces) | every change to link or drive behaviour |
| 3. Hardware-in-the-loop | the real UART, pins and timing on the Pico 2 | `tests/hil/` | Pico 2 + probe + a USB RS-232 adapter and lead into the unit's socket | every change to `src/pico`, and before a release |
| 4. 480Z acceptance | the device works as an MD1 on a real 480Z | `docs/acceptance.md` checklist | real 480Z | before a release |

## 1. Rules

1. **Never loosen a test to make it pass.** A failing test is a regression until its cause is found. Never change an
   expected value without first establishing, from the ROM, MAME or the real machine, that the old value was wrong.
   Record that evidence in the commit message. A test that is known to fail goes in section 6 with its reason; it is
   never deleted or disabled quietly.
2. **Every bug fix comes with a test** that fails before the fix and passes after it.
3. **Every new `src/core` module comes with its unit tests**, in the same change. Test the edges as well as the normal
   case: empty input, the maximum size, the first and last track and record, wraparound, and every error status.
4. **Expected values come from an independent source**: `docs/protocol.md`, the ROM, a MAME trace, or arithmetic done
   by hand. Never take them from the code under test. A test that reads its expected value back from the
   implementation proves nothing.
5. **Wrap every test run in `timeout`** (for example `timeout 300 ctest …`). CTest also gives each test a 60-second
   limit. A hang is a failure.
6. **Tests are deterministic.** Use no wall-clock time, no random input (or a fixed seed, printed on failure), and no
   dependence on test order. `src/core` takes time as a parameter, so tests drive the clock themselves.
7. **"Couldn't run it, no data" is not a result.** A test that needs data from `testdata/` **fails** if the data is
   missing; it never skips. Report which levels were actually run.
8. **Tests never change their inputs.** Copy any disk image to a scratch location before a test, or MAME, writes to
   it.
9. **The host tests run with AddressSanitizer and UndefinedBehaviorSanitizer** (`RMFE_SANITIZE=ON`, the default).
   A sanitizer report is a failure.
10. **Tests on the unit change its discs and settings through the console**, never by lending the card to the PC and
    editing `IMAGE_x.CFG` or `RMFE.CFG`: `choose_discs()` and `choose()` in `tests/hil/test_card.py` for the discs
    (`set_up()` and `tear_down()` there keep the user's and put them back the same way), `set_choice()` in
    `tests/pico/bench_update.py` for a setting. Lend the card only for what needs a PC: copying files onto it or off
    it, or checking what a PC sees; and then once, not once a step.

## 2. Unit tests (level 1)

```
cmake -S tests -B build-tests -G Ninja      # once
ninja -C build-tests
timeout 300 ctest --test-dir build-tests --output-on-failure
```

`screens_check`, one of them, draws the documents' pictures of the displays (`docs/images/screens/`) with the menu's own code
and fails if they aren't what it shows now. After a deliberate change to the menu, make them again with
`tools/screens/make_screens.py build-tests/screens`, and look at them.

- There is one executable per module, `tests/test_<module>.c`, registered with `rmfe_add_test(test_<module>)` in
  `tests/CMakeLists.txt`.
- Test names say what they check, as a sentence: `test_read_record_bad_track_returns_status_20`.
- Each test checks one behaviour. Use the most specific Unity assert (`TEST_ASSERT_EQUAL_HEX8_ARRAY` for link bytes),
  so a failure shows the bytes.
- `tests/support/` holds code shared by tests. `assert_hook.c` makes a failed `RMFE_ASSERT` fail the current test.
  `ibm_encode.c` builds synthetic FM/MFM tracks from the IBM System 34 layout, independently of the decoder.
  `flux_synth.c` turns those cells into flux intervals, with deterministic jitter and speed error, for the PLL and
  SCP tests.
- **Real-data tests** (CTest label `realdata`): `hfe_vs_imd_*` decode each protected disc's HFE with
  `tools/hfedump` and compare it with its IMD, read by the independent `tests/check_hfe_vs_imd.py`. They need
  `testdata/` and fail without it. `scp_4mation_*` run real flux through the SCP reader, PLL and decoder and check the protected layout
  (`tests/check_4mation_scp.py`). Dragon World must read every sector good. Flowers of Crystal's one ID that the
  scratch erased on every revolution is declared with `--damaged`, never tolerated silently. Run only these with
  `ctest -L realdata`.
- `blank_check` (`tests/check_blank.py`): the blank discs the menu makes (`src/core/disk_blank.c`, written by
  `tests/blank_write.c`) are `tools/imd/make_blank.py`'s, byte for byte after the header, in each format.
- `fwinfo` (`tools/fwinfo/fwinfo.c`) isn't a test of its own: it runs the unit's checks of a firmware update
  (`src/core/fw_image.c`, unit-tested in `test_fw_image`) on a UF2, and says whether the unit would install it and
  as what version. CI runs it on every build's `rmfloppyemulator.uf2`; run it on a release's before publishing.
- `comms_check` tests `tools/comms/rmfe_comms.py` (`tests/check_comms.py`, Python's `unittest`; needs pyserial):
  every viewdata frame fits the 40-column screen, addresses parse, the services file keeps what the 480Z adds, the
  keys go where Prestel's do, and the program runs end to end (viewdata, a text service, term mode, and printing to
  a raw TCP printer that starts late, every byte arriving as sent) through a `socket://` port; on Linux and macOS, also that the service keeps working when nothing reads the port (a pty left
  full). `.github/workflows/comms.yml` runs it on Windows, macOS and Linux.
- Synthetic discs (`tests/support/synth_disc.c`): the real-disc tests of the image formats each have a
  `test_synthetic_*` twin that runs on a whole disc built in memory, as an IMD and as an HFE of the same disc, so
  they run everywhere, CI included. The layout is RM FORMAT's (docs/protocol.md), the data pseudo-random, and the
  "protected" disc has features of its own (a duplicate ID, a missing sector, a CRC error, an ID without data),
  copied from no real disc. They add to the real-disc tests, never replace them. An HFE of a whole disc is about
  1 MB, so on the Pico 2 these report IGNORE with their own message (`RMFE_PC_ONLY()`, `support/testdata.h`),
  which `run_on_target.py` lists by name. The tests that check RM's own bytes (the IDC ROMs' boot blocks, the
  Prestel routine's fingerprint) and the FlashFloppy image can't have twins: made-up data can't stand in for them.
- Unity's reference: `third_party/unity/unity.h`.

### On GitHub

`.github/workflows/firmware.yml` builds the firmware with the bench's compiler (Ubuntu's arm-none-eabi-gcc
14.2.rel1) and pico-sdk 2.3.1, and runs the unit tests on the PC. GitHub has no
testdata/, so it configures the tests with `-DRMFE_WITHOUT_TESTDATA=ON`: the unit tests that need testdata/ report
IGNORE with their own message, by name, as they do on the Pico 2, and the job fails on any other IGNORE; the
`realdata` tests aren't run. That option is for CI only: without it, missing data fails (rule 7). The unit tests
on the Pico 2, the `realdata` tests, the MAME comparison (level 2) and level 3 are still run on the bench, never
there. Each run keeps the UF2 and ELF it built.

`.github/workflows/release.yml` makes a release's files when a tag `vX.Y.Z` is pushed (below).

### Releases

A release is the firmware and manual that GitHub's CI builds from the tagged commit, byte for byte, made into a
draft release by `.github/workflows/release.yml` and published by hand once the bench has installed them:

1. Write the notes in `release-notes/vX.Y.Z.md`, wrapped at 118 columns (the workflow joins
   the lines, as a release's page shows every line break: `tools/release/join_lines.py`), in the
   last release's shape: which case is yours (a unit on 1.5.0 or later updates from the SD card; a new one, or one
   on 1.4.1 or earlier, needs the partition table and the firmware over BOOTSEL), what's changed, what was checked
   and what wasn't, You need, Files. A new feature bumps the minor version. The patch is for fixes, and for small
   completions of an existing feature (1.6.3 gave the TFT 1.6.0's Rotate 180), even when they add a setting's value.
2. Commit "Version X.Y.Z: ...", changing `src/core/version.h` (and adding the notes), and push it. Its Firmware run
   keeps the UF2 the release will ship, as the tag will be on the same commit.
3. On the bench, before tagging: the unit tests on the Pico 2 for the modules changed, and the user's update path:
   the last release installed over BOOTSEL (its partition table, then its UF2; "Firmware updates", below), then
   this commit's UF2 copied onto the card and installed from the settings' Firmware row. It must restart into the
   new version, confirm itself and keep its settings. `tests/pico/bench_update.py` does all of it, with CI's UF2
   for the pushed HEAD (after its Firmware run), listening on the link through the restart:

   ```
   timeout 900 tests/pico/bench_update.py            # [--last vX.Y.Z] [--uf2 FILE] [--keep-file] [--no-link]
   ```

   It needs an OpenOCD server and `build-tests/fwinfo`, and a udev rule on the PC that gives the card straight back
   to the unit when it connects (the unit lends it whenever it connects to the PC, which the script makes it do
   many times). As `/etc/udev/rules.d/99-rmfe-bench.rules`, with the unit's USB serial number (`udevadm info -a`
   on its disk, `ATTRS{serial}`), then `udevadm control --reload`:

   ```
   ACTION=="add", SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="1209", ATTR{idProduct}=="0001", ATTR{serial}=="SERIAL", RUN+="/usr/bin/touch /run/rmfe-bench-fresh"
   SUBSYSTEM=="block", ENV{ID_VENDOR_ID}=="1209", ENV{ID_MODEL_ID}=="0001", ENV{ID_SERIAL_SHORT}=="SERIAL", ENV{UDISKS_AUTO}="0"
   ACTION=="add", SUBSYSTEM=="block", ENV{DEVTYPE}=="partition", ENV{ID_VENDOR_ID}=="1209", ENV{ID_MODEL_ID}=="0001", ENV{ID_SERIAL_SHORT}=="SERIAL", RUN+="/bin/sh -c 'if rm /run/rmfe-bench-fresh 2>/dev/null; then /usr/bin/eject /dev/$parent; fi; true'"
   ```

   The first notes each connection; the third ejects the card the first time it appears after one, which gives it
   back; the second stops the desktop mounting it. A lend from the menu (USB storage off, then on) stays the PC's.
4. Tag it, `git tag -a vX.Y.Z -m "RMFloppyEmulator X.Y.Z"`, and push the tag. The workflow builds the firmware and
   the manual (calling `firmware.yml` and `manual.yml`), and fails if the tag isn't the version in `version.h` or
   isn't annotated, or if `tools/fwinfo` wouldn't install the UF2 as that version. It names the files
   (`rmfloppyemulator-X.Y.Z.uf2` and `.elf`, `rmfloppyemulator-partitions.uf2`,
   `rmfloppyemulator-manual-X.Y.Z.pdf`), writes `SHA256SUMS`, and makes the draft with the notes. Its run warns if
   the notes are missing or have a line over 118 columns, or if the partition table isn't the last release's (then
   the notes must tell every unit to install it again). It never changes a published release; run again on a
   draft, it replaces the draft's files and notes.
5. Read the run's warnings and the draft, then publish it: `gh release edit vX.Y.Z --draft=false`.

Run by hand (Actions, Release, "Run workflow"), the workflow is a dry run on the branch's commit: the same checks
and files, kept with the run as an artifact, and no release. If that version has a published release, the dry run
compares its UF2, ELF and partition table with that release's.

### On the Pico 2

The same tests also run on the target, so `src/core` is checked as the RP2350 compiles it (32-bit, `-O3`,
newlib) and its RAM, stack and time can be measured there.

```
cmake -S tests/pico -B build-pico-tests -G Ninja        # once
ninja -C build-pico-tests
timeout 900 tests/pico/run_on_target.py build-pico-tests [test_<module> ...] [--log FILE]
```

- Each `tests/test_<module>.c` is built, unchanged, as its own firmware, `pico_test_<module>.elf`: together the
  fixtures wouldn't fit in 520 KB of SRAM. Its `main()` is renamed `rmfe_test_main()` and called by
  `tests/pico/runner.c`, which prints Unity's output and a `RMFE-TARGET-RESULT` line on the debug console. That line
  gives the time with the console output taken out, the peak stack (by painting the 64 KB below the top of core 0's
  stack), the peak heap, the static RAM, and `sizeof(idc_t)`.
- `run_on_target.py` flashes each module through the probe (through the OpenOCD server if one is running, otherwise
  through a new OpenOCD), reads the console and prints a table. It fails if a test fails, if a module doesn't finish,
  if Unity's test count isn't the number of `RUN_TEST` lines in the source, or if a test is ignored for any reason
  other than missing test data.
- **Tests that need `testdata/` can't run on the target.** They call `RMFE_NEEDS_TESTDATA()`
  (`tests/support/testdata.h`) before reading it. On the PC this does nothing, and missing data still fails. On the
  target, Unity reports the test as `IGNORE: needs testdata/: not run on the target`, and the script lists each one
  by name. There are 19: the `test_real_*` tests in `test_disk`, `test_disk_img`, `test_disk_write`, `test_idc`,
  `test_idc_aux` and `test_idc_routine`.
- **Tests of `src/pico`** are in `tests/pico/test_<module>.c`, run only there, and are built with the `src/pico` files
  they test. `test_link_uart` checks the 480Z link driver with no wiring. The UART runs in the PL011's internal
  loopback, and the test plays the 480Z's RTS and DTR by driving those input pins. It checks: 8E1; the three baud
  rates (9600, 125000 and 62500); every byte value at each; CTS only while waiting; DCD held; sending held off until
  the 480Z's DTR, including a byte handed over while the one before is still going out; the boot block's pacing
  (two bytes per DTR pulse: a 40 us drop is seen, and with DTR held up the third byte goes after 2 ms); a record back to back at
  125000; go-fast; that a wait of 50 ms for a byte calls the stalled hook (which keeps USB served), and a shorter one
  doesn't; the RTS reset (once, from any wait, with both FIFOs emptied and the link back at 9600); and that
  undriven inputs read idle. Parity errors and the real pin levels need level 3.
  **Because it drives GP8 and GP9, disconnect the transceiver's receiver outputs from them (module 1 R2OUT and
  module 2 R1OUT, `docs/hardware.md`) before running `test_link_uart`**: otherwise two outputs fight over each pin.
  The other modules don't touch the link pins and can run with the transceivers wired.
- Fixtures must fit in the RP2350's RAM, so they are sized for the synthetic data and check their own capacity
  (`test_idc_disk` makes tracks on demand and keeps only the ones a test changes). Where only the real-data tests need
  a big buffer, `RMFE_TEST_ON_TARGET` (defined only in the target build) gives it a smaller size there
  (`test_disk_write`).

### Resetting the Pico 2

Never reset a running RP2350 with OpenOCD's `reset` (`reset run`, `program … reset`). OpenOCD resets each core in
turn with SYSRESETREQ, 50 ms apart, and on the RP2350 SYSRESETREQ resets only its own core (RP2350 datasheet;
[raspberrypi/openocd PR 153](https://github.com/raspberrypi/openocd/pull/153)). With core 1 running our firmware from
flash in that gap, its fetches collide with core 0's boot ROM driving the flash in direct mode, and the QMI can stick
busy (`DIRECT_CSR` `03010803`). Every reset after that stops in the boot ROM, and OpenOCD can't program the flash,
until the power is cycled or the chip is rescued. Measured on the bench, 2026-11-21:

| Reset | Firmware | Didn't start |
|---|---|---|
| OpenOCD `reset run` | one core (before the display) | 0 of 30 |
| OpenOCD `reset run` | two cores, core 1 never started | 0 of 30 |
| OpenOCD `reset run` | two cores | 5 of 30 |
| OpenOCD `reset run` | two cores, core 1 sleeping 20 ms a pass | 12 of 30 |
| watchdog, whole chip | two cores | 0 of 90 |

So the scripts (`tests/pico/run_on_target.py`) restart the firmware with the reset the SDK's `watchdog_reboot()`
does, written by the debugger: PSM `WDSEL` = every block but the oscillators, watchdog scratch 4 cleared, then the
watchdog's trigger. Both cores and the QMI reset together. They flash with both cores halted first (as
[hathach/agentrc](https://github.com/hathach/agentrc/issues/395) found for `program`), then that reset: 10 of 10
flashes and 10 of 10 restarts started. Power-on, the RUN pin and a watchdog reset reset both cores together, so a
unit in use is never exposed to this.

A Pico stuck this way doesn't need a power cycle: the RP2350's rescue reset, through its RP-AP (OpenOCD's
`target/rp2350-rescue.cfg` does it), resets the whole chip and holds it in the boot ROM. With an OpenOCD server
running: `rp2350.dap apreg 0x80000 0 0x80000000; rp2350.dap apreg 0x80000 0 0`, then flash as usual.

In a one-shot OpenOCD run (`-c init -c halt ...`), every halt warns "target was in unknown state when halt was
requested". That is harmless: OpenOCD hasn't polled the cores yet, and DHCSR shows the halt takes.

**An unexplained failure, 2026-11-24.** For about half an hour during the real-480Z bring-up, flashing through the
probe failed whatever was tried: ROM reads at random addresses ("Failed to read memory at 0x00007dxx", "FUNC_FLASH_...
not found"), failed SRAM accesses, "Failed to invoke rcp_init", and cores that wouldn't examine. The rescue reset,
lower SWD speeds (1 MHz, 100 kHz), `flash write_image` without `program`, and core 0 alone didn't help. It began
between two identical flash commands 13 minutes apart. Later the same day, with the same wiring, probe and commands,
nothing has failed: 39 of 39 flashes of the unit's firmware, of the firmware from before the boot block's pacing, and
of every test module, including five straight after the 480Z had booted over the link. So it isn't the firmware or the
method, and the cause is still unknown. It came back once the same day, out of about 45 flashes: "Failed to write
memory at 0x20013028" (OpenOCD's bounce buffer, in SRAM), flashing the unit's firmware over `test_link_uart` just
after it had run; the next try worked. Earlier it had also failed over `test_bytes` after its run, though the first
failure of all was over the unit's own firmware, so a test module that has finished is a lead, not the cause. Try
again first; if it sticks, load with picotool through BOOTSEL (unplug both USB cables, hold BOOTSEL while plugging in
the Pico 2's USB, then plug in the probe; the firmware has no USB stdio, so each load needs BOOTSEL again), and note
what the bench was doing just before. On 2026-12-22 an install was verified but the unit didn't start, and then
nothing could be programmed; BOOTSEL showed the flash was right, and the same build then installed six times and
restarted 20 times without a failure.

### Firmware updates

A unit has the partition table and two firmware slots (docs/firmware.md, "The flash's two slots"), but anything
flashed at the flash's start through the probe (`run_on_target.py`, the HIL scripts, the openocd line in
firmware.md) overwrites the table, and the unit then runs without the slots. To put the bench's unit back as a
unit is, run

```
timeout 300 tests/pico/install_slots.py build          # the table, and build/'s firmware in slot A
```

The `.bin` it writes has no try-before-you-buy mark (only the `.uf2` gets one, `tools/fwinfo/mark_tbyb.py`), as a
confirmed install leaves a slot. The console then says `FW: running from slot A` and `FW: an update goes to slot B`.

The updates themselves are tested by hand on the bench, with builds of other versions (edit `RMFE_VERSION` in
`src/core/version.h` for a build in a scratch directory, and put it back; check each with `fwinfo`). Each case, with
the file put on the card over USB and installed from the settings' Firmware row (console: `l`, `+` to the last row,
`p`, `p`):

- **Upgrade**: the console shows the check, the write into the other slot, the restart, `newly installed`, and
  `installed and confirmed: it stays`; no restart 17 s later; the settings in the flash still apply.
- **Copied alone over BOOTSEL** onto a unit without the table (the flash erased up to 0x302000, so the Pico
  starts in BOOTSEL): it confirms itself (`no partition table ...; newly installed`, then `confirmed`), and starts
  again after a whole-chip reset. 1.5.0 didn't confirm itself without the table, and came up in BOOTSEL after the
  reset; 1.5.1 fixed it, and also stopped marking the `.elf`, which flashed by the probe hadn't started either.
- **Fall back**: a build configured with `-DRMFE_FW_TEST_NO_BUY=ON` never confirms itself. It starts, and about
  16.7 s later the boot ROM restarts the firmware before it.
- **Downgrade**: an older version installs and confirms; after a whole-chip reset it is still the one running, and
  the other slot's first sector reads erased (`mdw 0x1c182000 4` for slot B, through the untranslated window).

2026-12-18 (on the bench, 1.4.1 in A): an upgrade to 1.4.99 (into B, 3.4 s from the press to the restart), a fall
back from a 1.4.98 that didn't confirm itself (1.4.99 again 16.8 s after it started), and a downgrade to 1.4.1
(kept over a reset, B's first sector erased) all behaved so.

The user's path, over BOOTSEL: put the unit in BOOTSEL from the debugger (watchdog scratch 4 to 7 =
`0xb007c0d3 0xfffffffe 2 0xb007c0d3`, the boot ROM's one-shot BOOTSEL request, then the whole-chip reset without
clearing scratch 4), and with the Pico 2's USB on the PC, copy the UF2s onto its `RP2350` drive. 2026-12-18, from
the released 1.4.1 at the flash's start (no table): the partitions UF2 (the drive came back), then 1.5.0, which
went into slot B and confirmed itself; dragged again later, it went into the free slot. On this chip (RP2350 A2)
each firmware UF2's E10 block erased the flash's last sector, which is why the settings moved to the next-to-last
in 1.5.0: settings saved by 1.4.1 in the last were read by 1.5.0 (installed by `install_slots.py`, which doesn't
touch it); a change was saved in the next-to-last; a BOOTSEL drag then erased the last but not the settings; and
Clear flash erased both.

## 3. MAME comparison tests (level 2)

MAME's `rm480z` driver runs the real IDC3 firmware on an emulated Z80. It is our reference for what the drive says on
the link.

```
tests/mame/make_traces.py                                  # make the reference traces (needs MAME; ~10 minutes)
timeout 300 ctest --test-dir build-tests -L mame --output-on-failure
```

MAME's `rm_mq2` has only 5.25" drives. `tools/mame/rm_mq2_8inch.patch` (in MAME's tree, `git apply`, then rebuild
rm480z) adds 8" ones, for the `eight_inch_*` scenarios: the slot options `8sssd` and `8ssdd`, the index pulse
from an 8" drive while the IDC's 8-inch select is on (MAME hides it from every drive), and the FDC at 2 MHz while
an 8" drive is selected with it on, as the IDC's circuit does (docs/protocol.md, "8-inch drives"). 5.25" drives are left
exactly as they were: the `boot`, `pip_b` and `format_sd` traces from patched and unpatched MAME are identical.

- **Scenarios** (`tests/mame/scenarios/*.scn`, format in `tests/mame/scenario.py`) say what the 480Z does: the
  images in drives A and B (from `testdata/images/`), which are write-protected, any sector to remove from the
  working copy (`drop`), the keys typed and when, and how long to run. They hold no RM material. Each one is a CTest
  test, `mame_<name>`:

  | Scenario | What it covers |
  |---|---|
  | `boot` | CP/M 2.2F boots to `A>`: `00`, `FF`, `05`, `01`, `02`, `06`, `08` |
  | `read` | `DIR`, `TYPE` of a 27-record file, `STAT` |
  | `write` | `SAVE`, a 41-record `PIP` copy, `ERA`, `DIR`: `04` and `08`, and the disc afterwards |
  | `pip_b` | a `PIP` copy from A: to B:, then `DIR B:` and `STAT B:T.COM`: two drives, and drive B's disc afterwards |
  | `disc_full` | a `PIP` copy that fills the disc (223 writes, then CP/M's DISK WRITE ERROR) |
  | `no_disc` | `DIR B:` with drive B empty: `80` |
  | `write_protect` | `SAVE` to a write-protected disc: `08` answers `41` |
  | `missing_sector` | `SAVE` to a sector removed from the disc: the fourth record answers `10` |
  | `verify` | RM's VERIFY, both sides (A: and C:): `06`, `0E`, and `02` for every record |
  | `format` | RM's FORMAT of drive B, double density: `0C`, `0D`, `0F`, and the formatted disc |
  | `format_qd` | the same in quad density: 80 tracks a side, drive bytes `41`/`43`; one declared difference (below) |
  | `format_sd` | the same in single density: FM 16 x 128 on every track |
  | `fastcopy` | RM's FASTCOPY A to B, reformatting: `0C`, `0E`, `0F`, `03` |
  | `sysgen` | RM's SYSGEN A to B: `0E`, `03` |
  | `copyfile` | RM's COPYFILE A to B |
  | `dragon_world`, `flowers_of_crystal` | the 4MATION loaders on the repaired images: two sectors 08, found by rotation |
  | `dragon_world_from_scp`, `flowers_of_crystal_rebuilt` | the same, on the images rebuilt from the SCP captures |
  | `doc` | RM's IDC diagnostic, DOC 1.0b, reads the error log (`09`) after a missing sector read by `0E` and by `02`, and a write to a write-protected disc (`0F`), and after a log-in (`01`) clears it |
  | `eight_inch_sd`, `eight_inch_dd` | 480ZSYS's CP/M (whose BIOS knows 8" discs) with an 8" drive B: the IDC finds it 8-inch by its index pulse, `06` answers `01` (FM) or `03` (MFM), and `PIP` copies a file from the 8" disc to A and another back to it. SD: FM 26 x 128, the BIOS's 6:1 skew; DD: MFM 26 x 256 after an FM track 0, the IDC's pairs. `drive-type B 8in`; needs `tools/mame/rm_mq2_8inch.patch` |
  | `eight_inch_ibm` | the MQ-22f system disc (QD, whose BIOS has 8" blocks too) with DRI's MP/M II disc 2 in an 8" drive B, an IBM 3740 disc: `DIR`, `TYPE`, a `PIP` copy on the 8" disc, `STAT` |
  | `eight_inch_mq22f_dd` | the same system disc with `RMFE-8IN-DD.IMD` in B: a `PIP` copy from A to the 8" DD disc, `STAT` |
  | `prestel` | RM's Prestel terminal (Telesoftware 3.00) uploads its modem routine (`0A`), runs it (`0B`), opens the aux port and polls it, leaves and runs it again: the routine as we do it, against the real ROM running it. Nothing is sent on the aux port, because MAME's unit doesn't clock its channel A (`docs/protocol.md`). Its link is still busy at the end (`busy-at-end`) |
  | `idc4ft_ram` | RM's IDC4FT 1.0a, the unit's final test: test 1, then test 2's four pieces of code uploaded (`0A`) and run (`0B E000`) pass after pass, each answering `02`, against the real ROM running them. Cut during test 2, in an upload (MAME runs whole seconds, so the key's time sets where the cut falls), before test 3, whose code measures hardware MAME's unit lacks (`docs/protocol.md`, "RM's test programs"). `busy-at-end` |
  | `motor` | RM's MOTOR 1.0a times drives A and B (`T`, five bytes each), then sets up A and B in turn: its routine uploaded (`0A`) and run (`0B E200`), `64` (200.0 ms) every 400 ms until the 480Z resets the unit. Ours does the routine in C, paced by the drives' rotation (`docs/protocol.md`, "RM's test programs") |

- **Declared differences from MAME** (`differs` in a scenario) are the only exception to "the discs must
  match", and need the owner's decision and a `docs/protocol.md` entry giving the cause. A `differs` line names
  one track and a range of sector IDs whose *data* may differ. IDs, order, sizes, status and every other sector
  are still compared. `compare.py` prints the difference on every run and fails if it has gone away, and the
  self-check (`mame_selfcheck_detects_mismatches`) moves the line to another track and expects both failures.
  There is one: `format_qd`, B cylinder 0 side 0 sectors 02–10, from the IDC seek bug we deliberately don't
  reproduce ("Switching a drive from double to quad density", `docs/protocol.md`).

- **Reference traces** are made by `tests/mame/make_traces.py`, which runs each scenario in MAME (headless, on
  copies of the images) with `tools/mame/mq2trace.lua`. It writes `testdata/traces/<name>.trace` and the images as
  MAME left them (`<name>.A.imd`, …). They contain RM bytes, so they stay in `testdata/` and are never committed. The
  script refuses a trace whose link is still busy within a second of the end (the scenario needs to run longer).
- **The comparison** (`tests/mame/compare.py`): `mamecmp` (`tests/mame/mamecmp.c`) replays everything the 480Z sent
  into `src/core`, built for the PC, with copies of the same images and the boot block from
  `testdata/roms/IDC3-1I.ROM`. Every byte our unit sends, and every baud change, must be the IDC's, in the same
  order. Then every track of the discs it leaves must match MAME's: IDs in order, data and status, read by the
  independent IMD reader in `tests/check_hfe_vs_imd.py`.
- What the replay takes from the trace, apart from bytes: the IDC's RTS resets (each NMI reloads CTC0 with `0D`)
  and the rotational position, for discs with duplicate sector IDs. That is the time of the IDC's next read or
  write command to its FDC, measured from when the IDC first selected the drive (MAME's index), with the IMD laid
  out as MAME lays it out (`docs/protocol.md`, "Tracing with MAME"). When an NMI arrived while the IDC still had bytes to send, our next send is reset too; `mamecmp`
  counts these. MAME's drives are 80-track, so our drives are set 80-track (`--80-track`), and MAME's saved
  images are mapped back from its double-stepped geometry before comparing.
- What it can't cover: parity errors (the trace doesn't show them, and the 480Z's software never makes them; the
  unit tests cover them), timing, and the IDC's retries (MAME's discs never fail).
- `mame_selfcheck_detects_mismatches` proves the comparison can fail: a wrong, missing or extra byte in a copy of
  the boot trace must each be reported at its line.
- When MAME and the real 480Z disagree, the real machine wins. Record the difference in `docs/protocol.md`.
- **Writing a scenario:** `tests/mame/make_traces.py --explore DIR new.scn` runs it into `DIR`, with `snap` lines
  giving screen snapshots (`DIR/new.snap/`), and doesn't insist the link was idle at the end. RM's utilities lose
  keys typed while they are busy, so leave time between answers.

## 4. Hardware-in-the-loop tests (level 3)

```
ninja -C build-pico-tests                                   # builds hil_firmware.elf too
timeout 300 tests/hil/run_hil.py build-pico-tests [--port LINK_PORT] [--console CONSOLE_PORT] [--log FILE]
```

A USB RS-232 adapter plays the 480Z through a lead into the unit's own link socket, so the tests take in the whole
unit: the Pico 2, the board's two MAX3232s and the socket, at RS-232 levels. The adapter must do 8E1 at exactly
125000 baud and bring out all of RTS, DTR, CTS and DCD; FTDI's FT232 adapters do (125000 is their 3 MHz / 24), but
many cheap adapters leave out the handshake lines. A PC's DE-9 is a DTE, like the 480Z, so the lead is wired as the
480Z's end of RM's lead (`docs/hardware.md`, "The unit's socket and the lead"), from a female DE-9 for the adapter
to an 8-pin 262° DIN plug for the unit:

| Adapter DE-9 | | Unit DIN | The unit's signal | 480Z role |
|---|---|---|---|---|
| 3 TxD | → | 8 | TxD in (GP5) | TxD |
| 2 RxD | ← | 3 | RxD out (GP4) | RxD |
| 7 RTS | → | 5 | RTS in (GP8) | RTS (reset) |
| 4 DTR | → | 7 | DTR in (GP9) | DTR (the unit may send) |
| 8 CTS | ← | 1 | CTS out (GP6) | CTS (the unit is waiting) |
| 1 DCD | ← | 2 | DCD out (GP7) | DCD |
| 5 GND | — | 4 | signal earth | |

DE-9 pins 6 (DSR) and 9 (RI), and DIN pin 6, aren't connected. As with any lead, go by the numbers moulded on the
connectors (a plug seen from its pins is the mirror image of the socket), and check each wire with a meter, DE-9
pin to DIN pin, before plugging it in. At RS-232 levels an asserted line is
positive at both ends, so the scripts' `rts`, `dtr`, `cts` and `cd` mean what they would at a real 480Z. The unit
runs from its own supply as usual; the lead carries no power.

The lead was first used on 2026-12-19. Before that the tests ran with an FT232R wired to the link pins at 3.3 V
TTL, in place of the transceivers' logic side (its handshake pins are active low, like that side's, so the firmware
was the same). That rig didn't test the transceivers, and it didn't see the reset's glitch on the TX line (below).

The scripts find the probe's console port and the adapter by USB ID: the probe is `2e8a:000c`, and the adapter is
the one other USB serial port, leaving out the unit's own (`1209:0001`, the aux port). `--console` and `--port`, or
`RMFE_CONSOLE_PORT` and `RMFE_LINK_PORT`, name them instead. While the tests run, nothing else may hold either port
(a stray `rmfe-comms` or `minicom`), and the unit's link must be free: no 480Z on it.

`run_hil.py` flashes `hil_firmware.elf` (`tests/hil/hil_firmware.c`), which is the real link driver and command layer
with a made-up disc in drive A, shaped like the RM system disc and in the same pattern as `test_idc_disk`. The
adapter flags each received byte that has bad parity (termios `PARMRK`). The script checks:

- at power-up, nothing but the reset's glitch: at most two bytes, all before the link is set up, and nothing after.
  From reset until `link_uart_init` the link's TX pin is at the RP2350's reset default, a pull-down, which the
  transceiver sends as a space, so the far end hears a byte or two (`00`; `18 00` has been seen). That is the
  hardware, which is settled, and no firmware runs early enough to stop it; it has never troubled a real 480Z,
  including the acceptance checks that switch the unit off and on in the middle of things (`docs/acceptance.md`).
  (A rig wired to the pins without the transceiver hears nothing at all.)
- 8E1 at 9600 and at 125000, and the switch after `00` → `5A 00 01`
- a single byte with bad parity is taken, as the IDC does; everything the unit sends has even parity, so the adapter,
  set to odd, flags every byte
- CTS asserted only while the unit waits; the unit sends only while DTR is asserted; DCD asserted
- 36 records read (`02`), with the data checked against the pattern and the 2:1 skew, and their times
- a record written (`04`) with one bad-parity byte is answered `FF` and taken again, and reads back after `08`
- RTS asserted in the middle of a write abandons it, and a `00` sent at 9600 straight away is answered
- a restart by the firmware itself (console key `R`, the way the firmware restarts after an update from the card)
  sends nothing at all: `link_uart_hold_for_restart` holds the line at mark through the reset; then `11` at 9600 is
  answered


**With the SD card** (`tests/hil/run_hil_sd.py build/rmfloppyemulator.elf`): the device's own firmware, with its card,
through the same adapter. The tests that use the card keep their discs apart from the user's
(`tests/hil/test_card.py`), in the card's `RMFE-TEST/` folder: copies of `testdata/images/`'s system disc,
`480Z_RML_system-cpm2.2f-basic5.3g-basic6.3b.imd` for drive A and `RMFE-TEST-B.IMD` for B. They go in the drives
through the console, and the user's go back the same way at the end, failure or not. The card is lent to the
PC only to copy them on, if they aren't there (or with `--fresh-discs`): from the settings menu, and given back by an
eject, which needs the bench's udev rule ("Releases", above). What the user had in the drives is kept first in
`testdata/linked/card-backup.json`; `run_mame_linked.py --restore` puts it back if a run was cut short. When several
runs follow one another, give each but the last `--leave-discs`: the user's discs then go back once, at the end. The
user's own images are never written: before anything is written to a drive, the start-up report must show the test's
two discs in A and B. The card also needs the IDC ROM, `IDC3-1I` as in `testdata/roms/`, where `RMFE.CFG`'s `idc-rom`
says.
`run_hil_sd.py` flashes the `.elf` at the flash's start, so put the unit back with `install_slots.py` afterwards
("Firmware updates", above). It checks:

- `FF` sends the boot block, byte for byte against the ROM's own layout (length at `1B28`, block at `1B2A`)
- every record of CP/M's A: and C:, the two sides of drive A's disc (2840: on each, track 0 FM, then 1–39 MFM),
  matches the local IMD, read by
  `tests/check_hfe_vs_imd.py`'s independent reader
- on drive B, track 5 is reformatted FM 16 × 128 (so the IMD on the card is rewritten) and a record is written;
  both survive a restart of the Pico. Then the track is put back as it was, and that survives a restart too

**Write-protecting from the menu** (`timeout 400 tests/hil/run_hil_protect.py`, about two and a half minutes): on the
unit as it is, so put the firmware on it first with `install_slots.py`. It works the menu through the console and
plays the 480Z; the test's discs go in through the console, and the user's go back the same way: protecting drive B's
disc saves a record not yet flushed, and a write then answers `41` and changes nothing; the unit still protects the disc
when it opens it afresh; the PC sees the FAT read-only attribute (the one time the card is lent); unprotecting it lets
a write through at once; and a second long press goes home and changes nothing. It reads the TFT's layout, so it needs
a unit with a TFT.

The record written to B comes from a random seed, printed with the results (`--seed` repeats a run).

`run_hil.py` and `run_hil_sd.py` print the git hash with the results, and `--log` keeps them. The timings include USB: a record takes 12–23 ms
from command to last byte, against 11.9 ms on the wire. The 480Z allows about 144 ms a byte while its ROS loads
the boot block, and has no timeout after that (`docs/protocol.md`, "The 480Z side").

### The display and encoder

```
ninja -C build-pico-tests                                   # builds display_probe.elf too
timeout 600 tests/hil/run_display_probe.py build-pico-tests [--keys KEYS] [--no-knob] [--console CONSOLE_PORT] [--clicks N] [--log FILE]
timeout 30 tests/hil/run_display_probe.py --no-flash --keys KEYS  # try panel settings on the probe running
```

Wiring in `docs/hardware.md`, "Wiring the display and encoder". `display_probe.elf` (`tests/hil/display_probe.c`)
is bring-up firmware, separate from the device's. The script flashes it and checks, from the console:

- the controller answers over MISO: its power mode (`0A`) changes from reset to on. It also says which controller
  it is: ILI9341 by its ID4 (`D3`: `00 93 41`), ST7789 by its RDDID (`04`: `85 85 52`);
- a pseudo-random pattern written into the panel's memory reads back intact (`2E`, at 4 MHz) at the slowest
  clock at least (75, 37.5, 25, 18.75 and 12.5 MHz are tried, with the time to fill the screen at each);
- the soak: at least one clock writes 100 full-width strips a text line high, each with its own window commands,
  at random rows, and every pixel reads back right. The probe then uses the fastest clean clock. A short pattern
  isn't enough: on jumper wires 75 MHz read a 32 x 4 pattern back intact but garbled 67 of 100 strips;
- the backlight's PWM ran down to off and back;
- it is interactive: N clicks clockwise give N steps of one sign, N anticlockwise N of the other, and one press of
  the knob one press and one release. It prints which sign is clockwise, and how many quadrature states were
  missed.

It ends with what to check by eye: the text reads the right way round, the eight colour bars are in order and
named, the corner marker, and the brightness following the knob.

**A panel the driver doesn't know yet** (the ST7789 hasn't been tried): keys sent with `--keys` change one setting
each and redraw: `o` the next of the four landscape orientations (MADCTL `MV`, with each of `MX` and `MY`), `b` RGB
or BGR, `i` inversion, `r` redraw. Each prints a `DISP-PANEL` line with the MADCTL and inversion. Text mirrored or
upside down, or the red marker in the wrong corner: `o`. Red and blue bars swapped: `b`. A white background: `i`.
When it looks right, copy that line into the controller's row of `panels[]` in `src/pico/tft.c`, and the `DISP-SPI`
lines' `shift=` into its `ramrd_shift`; the driver's read-back takes `fmt=rgb666` only, and with anything else it
stays at the slowest clock (12.5 MHz), which still works.

### The OLED

```
ninja -C build-pico-tests                                   # builds oled_probe.elf too
timeout 120 tests/hil/run_oled_probe.py build-pico-tests [--keys KEYS] [--console CONSOLE_PORT] [--log FILE]
timeout 30 tests/hil/run_oled_probe.py --no-flash --keys KEYS  # change the settings of the probe running
```

Wiring in `docs/hardware.md`, "An OLED instead of the TFT". `oled_probe.elf` (`tests/hil/oled_probe.c`) is bring-up
firmware for a 128 x 64 or 128 x 32 I2C OLED, SSD1306 or SH1106. The script flashes it and checks, from the console:

- something answers at 0x3C or 0x3D (it lists every address on the bus, with the status byte each returns);
- the set-up and a test screen were acknowledged;
- at least one I2C clock (100, 400 and 1000 kHz are tried) writes 50 full frames without a NAK, with the time a
  frame takes at each. The probe uses the fastest.

The panel's memory can't be read back over I2C, so whether the bytes arrived intact is for the eye. The test screen
has a one-pixel border round the panel and text rows naming the settings. Keys sent with `--keys` change one setting
each and redraw: `h` height 64/32, `m` SSD1306/SH1106 (the SH1106 shows its 132 columns from column 2), `f` turned
180 degrees, `c` contrast, `i` inverse, `k` the clock, `s` scan again. A border missing on one side, or noise down
one edge, means the wrong controller; a picture squashed or half the panel tall, the wrong height.

### MAME in the loop

MAME's emulated 480Z, running the real ROS, CP/M and RM's utilities, in place of the adapter's script: the device
firmware with its card, as for `run_hil_sd.py`, plays the disc unit instead of MAME's `rm_mq2`.

```
cd $RMFE_MAME_SRC && git apply $REPO/tools/mame/rmfe_link.patch     # once; MAME's tree, then rebuild rm480z
RMFE_MAME=.../rm480z timeout 4000 tests/hil/run_mame_linked.py tests/mame/scenarios/{boot,read,pip_b,write,verify,format,format_sd,format_qd,eight_inch_sd,eight_inch_dd,eight_inch_ibm,eight_inch_mq22f_dd}.scn
tests/hil/run_mame_linked.py --restore                              # the user's discs back in, if a run was cut short
```

- `tools/mame/rmfe_link.patch` adds `rmfe_link`, an RS-232 slot device for the 480Z's disc port. It relays bytes
  and all four handshake lines over a TCP socket to the bridge (`RMFE_LINK`, default `127.0.0.1:4480`). It
  connects by itself, and again after a hard reset in MAME, so MAME and the bridge can start in either order.
  It serialises the unit's bytes into the 480Z's SIO at 9600 or 125000, following the IDC's rule: back to 9600
  when the 480Z asserts RTS, 125000 once `5A 00 01` has been relayed for a `00`. It also does the transmit half of the IDC's auto
  enables, sending to the 480Z only while its DTR is asserted: the 480Z paces the unit with DTR, and the real
  unit only learns of a change a millisecond or so later through USB (`docs/protocol.md`, "Flow control").
  `RMFE_LINK_LOG` logs the link with MAME's emulated time; `RMFE_LINK_DTR_SLACK=n` lets n more bytes through after
  DTR drops, to test what the 480Z tolerates.
- `tools/mame/link_bridge.py` connects that socket to the adapter (low-latency mode), mirrors the 480Z's RTS and DTR
  onto the adapter's, and polls the adapter's CTS and DCD back into MAME. It can be used on its own, with MAME
  started by hand (with a window, to use the 480Z interactively).
- `run_mame_linked.py` puts every scenario's discs on the card at once, in one lend over USB, as fresh copies in
  `RMFE-TEST/` (`S01-A.IMD`, `S01-B.IMD`, ...: B the system disc when a scenario names none); before each scenario it
  puts that one's two in the drives through the console (`test_card.choose`), with
  no lend. After the last, the user's go back in the drives the same way, and one more lend copies the test's off the
  card and leaves fresh ones for the next run. So a run lends the card to the PC twice, or once if the last run had the
  same scenarios, however many it has. (With `usb-storage = yes` the unit also offers the card to the PC at every
  restart, one before each scenario, and the bench's udev rule ejects it at once.)
  It runs each scenario at real speed, windowless, and restarts the Pico first through an OpenOCD server, which it
  needs. Before each, the start-up report must show the scenario's two discs in A and B, or it stops: the scenario
  writes to whatever disc is in the drive (on 2026-12-19, before the test had its own folder, an earlier version
  rewrote the card's first image, which the unit had put in A for want of an `IMAGE_A.CFG` where it then looked). It
  fails if MAME falls below 95% of real speed, if the link is still busy in the last second (unless the scenario
  says `busy-at-end`), or if either disc, copied off the card at the end, differs from the disc MAME's own unit left
  (`testdata/traces/<name>.<drive>.imd`; the original for a drive the scenario doesn't use), compared as level 2
  compares them (`tests/mame/compare.py`: every track's sector IDs in order, each sector's data and status, with the
  scenario's declared differences). So a reformat in single or quad density is checked like any other; the copies
  are kept in `testdata/linked/<name>/`. A scenario with no disc in A, a write-protected disc or a dropped sector is
  refused. A scenario with `drive-type B 80` (`format_qd`) has the unit's drive B set 80-track from the settings
  menu while it runs (with `auto`, the card's 40-cylinder disc makes it a 40-track drive, and FORMAT wouldn't offer
  quad density), and the user's setting is put back; the user's value is kept in the same backup.
- It compares the bytes the 480Z sent and received with the MAME reference trace, and prints each difference, but
  they aren't failures: with the card's drives 40-track (`drive-a = auto`), `06`'s format byte is `02`, not
  MAME's `0A`, and CP/M then takes a slightly different path (an extra log-in and read after each warm boot).
- `--save-delay MS` (250 to 4000) makes every save on the card that much slower (`src/pico/panel.h`, key `w`), to
  find what the 480Z tolerates: it waited 4 s for FORMAT and 2 s for writes. The scenarios then fail only because
  their fixed running time is too short; judge by the 480Z's resets (`RTS 01` in `link.log` against the `CTC0`
  lines of the reference trace) and its screen.
- `--use-menu` works the menu through the console all the while (`src/pico/panel.h` lists the keys: about ten keys a second,
  listing both drives' folders, scrolling, going home and redrawing the whole screen, but never changing a disc),
  to show the display and the menu's work on the card don't hold up the link: the scenario must still pass. It
  fails if the menu stopped answering, and prints the firmware's `STATS` line: the peak stack of each core and the
  longest step of the menu's work on core 0 (the longest a 480Z command could have waited for it).
- It writes MAME's output, the screen snapshots, the link log and the bridge's log to `testdata/linked/<name>/`.
- The turnaround the bridge adds is measured both ways: by the bridge (from writing the 480Z's byte to the
  adapter to reading the first byte back) and by the 480Z, in MAME's time.

## 5. Test data

| Data | Where | Used by |
|---|---|---|
| IDC ROMs (`IDC3-1I.ROM`, `IDC5-1J.ROM`) | `testdata/roms/` (copied from `background-docs/`) | levels 2 and 3 |
| `telesoftware_480z.IMD`: a copy of `VIEWDATA.IMD` with `BASICSV4.COM` copied as `BASICSV.COM` (`cpmdw put`), as its READ.ME says | `testdata/images/` | level 2 (`prestel`) |
| `480Z_viewdata_QD.IMD`: the QD system disc with both Prestel programs: `BASICSV.COM`, `TERMINAL.BAS` and Microviewdata's programs on side 0, and side 1 of `MVIEWDTA.IMD` (its demo database, `DEMO.DBF`/`DEMO.IDX`, which Microviewdata's `STARTUP.CFG` names as `C:DEMO`) on side 1 (`cpmdw --vol=side1 put`); master in `background-docs/repaired/` | `testdata/images/` | level 4 |
| `480Z_prestel_terminal.IMD`: the CP/M system disc with `BASICSV.COM` and `TERMINAL.BAS` added, which boots and runs the Prestel terminal; master in `background-docs/repaired/` | `testdata/images/` | level 4 |
| RM's Prestel software, for its IDC routine: `BASICSV4.COM` (Telesoftware 3.00, from `VIEWDATA.IMD`) and `DISPLAY.COM` (Microviewdata 2.0) | `testdata/software/` (extracted from your images with `cpmdw get`) | `test_idc_aux` (level 1) |
| RM's test programs, for the code they run in the unit: `IDC4FT.COM` (1.0a) and `MOTOR.COM` (1.0a), from the MQ-22f system disc (`cpmdw get 480Z-MQ-22f-130B-8Dr.img 0:IDC4FT.COM 0:MOTOR.COM ...`) | `testdata/software/` | `test_idc_routine` (level 1) |
| `idctest_480z.IMD`: the CP/M system disc (`480Z_RML_system-cpm2.2f-basic5.3g-basic6.3b.imd`, 48 tpi) with `IDC4FT.COM` and `MOTOR.COM` added (`cpmdw put`); master in `background-docs/repaired/` | `testdata/images/` | level 2 (`motor`, `idc4ft_ram`) |
| `doc_480z.IMD`: the CP/M system disc with RM's IDC diagnostic `DOC.COM` added (`cpmdw put`, from `testdata/software/doc.com`); master in `background-docs/repaired/` | `testdata/images/` | level 2 (`doc`) |
| 480Z disk images | `testdata/images/` (copies of your own) | levels 2–4 |
| Repaired 4MATION IMDs that boot (`*_both-sector-08.IMD`, made with `tools/imd/add_duplicate_sector.py`); masters in `background-docs/repaired/` | `testdata/images/` | level 2 (MAME boot), level 4 |
| SCP captures of the 4MATION originals (`480Z_4MATION_*_1985.scp`, read at 360 rpm) | `testdata/images/` (copied from `background-docs/`) | `scp_4mation_*` (level 1, label `realdata`) |
| Rebuilt 4MATION images (`*_rebuilt_*rpm.scp`, `*_rebuilt.IMD`, and `*_rebuilt.hfe` made from the 300 rpm SCP with Greaseweazle's `gw convert`, which load on the unit); masters in `background-docs/repaired/` | `testdata/images/` | level 2 (MAME boot), level 4 |
| Protected 4MATION discs, HFE and IMD of each (`480Z_4MATION_Dragon_World_1985`, `480Z_4MATION_Flowers_of_Crystal_1985`) | `testdata/images/` (copied from `background-docs/`) | `hfe_vs_imd_*` (level 1, label `realdata`) |
| `480ZSYS.IMD`: a 480Z CP/M system disc whose BIOS has 8-inch disc parameter blocks (docs/protocol.md, "8-inch drives") | `testdata/images/` (a copy of your own) | level 2 (`eight_inch_*`) |
| `MPMII_1.IMD`, `MPMII_2.IMD`: DRI's MP/M II 2.1 discs, IBM 3740 (8-inch FM 26 x 128), an archived copy | `testdata/images/` (copies of your own) | `test_disk` (level 1, `realdata`), level 2 (`eight_inch_ibm`) |
| `480Z-MQ-22f-130B-8Dr.img`: a QD system disc (CP/M 2.2F whose BIOS has 8-inch blocks too), a raw image; and `480Z-MQ-22f-130B-8Dr.IMD`, made from it with `cpmdw convert ... --container=imd` and then `tools/imd/head0.py` (side 1's IDs to H = 0, as on RM's discs); master in `background-docs/repaired/` | `testdata/images/` | level 2 (`eight_inch_ibm`, `eight_inch_mq22f_dd`) |
| `RMFE-8IN-SD.IMD`, `RMFE-8IN-DD.IMD`: 8-inch discs with `TEST.TXT`, made by `tools/imd/make_8inch.py sd\|dd OUT --test-text` (needs `cpmdw`); no RM material | `testdata/images/` | level 2 (`eight_inch_*`) |
| MAME reference traces and the images MAME left (`<scenario>.trace`, `<scenario>.A.imd`) | `testdata/traces/` (made by `tests/mame/make_traces.py`) | level 2 |

`testdata/` is gitignored and must never be committed (docs/coding.md section 11). Tests find it through the CMake
cache variable `RMFE_TESTDATA`, which defaults to `<repo>/testdata`.

## 6. Known failures

None.

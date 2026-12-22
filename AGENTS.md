# Notes for coding agents

RMFloppyEmulator is firmware for a Raspberry Pi Pico 2 (RP2350) that replaces the MD1 disc unit of the Research
Machines 480Z. The 480Z talks to its disc unit over a serial link, so the unit is emulated at the protocol level: the
480Z sends commands, and the Pico answers from disc images on an SD card. There is no flux or drive-timing emulation
on the link.

## Read first

- [docs/coding.md](docs/coding.md) before writing code, and [docs/testing.md](docs/testing.md) before writing or
  running tests. Both are binding.
- [docs/protocol.md](docs/protocol.md) for what the 480Z and the unit say to each other, with the evidence for each
  fact. Keep it up to date. Don't guess at the protocol: look it up there, in the ROM or in a MAME trace.
- [docs/how-it-works.md](docs/how-it-works.md) for the design in plain terms, and [docs/hardware.md](docs/hardware.md)
  for the pins.

## Rules

- **Never commit RM material:** ROMs, bytes or tables taken from them, disc images, manuals, or MAME traces.
  `testdata/` and `background-docs/` are gitignored; keep it so.
- **Never loosen a test to make it pass.** Establish from the ROM, MAME or a real machine that an expected value is
  wrong before changing it. A test that is missing its data fails; it doesn't skip.
- **Nothing personal in the repository:** no home paths, device names or serial numbers.
- **Ask before you commit, push or tag**, and before you flash or restart a unit: someone may be using it.
- **Never write to a user's own disc images.** Work on copies.
- Every source file starts with the licence header (GPL-3.0-or-later); copy it from an existing file. Third-party code
  goes in `third_party/` and is listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
- Before you call a change finished: both builds are clean (warnings are errors), the unit tests pass, `clang-format`
  has been run on the changed C files (not on `src/pico/fatfs/ffconf.h`), and the documents say what the code now
  does. Report which test levels you ran, and which you didn't.

## Build and test

The firmware needs the Pico SDK 2.x (`PICO_SDK_PATH`), `arm-none-eabi-gcc`, CMake and Ninja
([docs/building.md](docs/building.md)):

```
cmake -S . -B build -G Ninja
ninja -C build                    # build/rmfloppyemulator.uf2 and .elf
```

The unit tests run on the PC, with the address and undefined-behaviour sanitizers, and need no Pico SDK:

```
cmake -S tests -B build-tests -G Ninja
ninja -C build-tests && timeout 300 ctest --test-dir build-tests --output-on-failure
```

Some tests need RM's ROMs, discs and traces in `testdata/`, which you probably don't have. Configure with
`-DRMFE_WITHOUT_TESTDATA=ON` and run `ctest -LE realdata`, as GitHub's CI does, and say that those tests weren't run.

The other levels need hardware or MAME: [docs/testing.md](docs/testing.md) sections 2 to 4. Two things catch people
out:

- Never use OpenOCD's `reset` on a running Pico 2: it can leave the flash controller stuck. Use the scripts in
  `tests/pico/`, or see "Resetting the Pico 2" in docs/testing.md.
- Run MAME without a window (`SDL_VIDEODRIVER=dummy`, `-video none -sound none`), on a copy of a disc image: it
  writes to them.

## Layout

- `src/core/`: hardware-independent C. No Pico SDK headers, no clock, no heap; the same inputs always give the same
  outputs. New files go in `RMFE_CORE_SOURCES` in `cmake/core.cmake`, each with a `tests/test_<module>.c`.
- `src/flux/`: a self-contained library that decodes and encodes FM/MFM tracks (HFE, SCP). It includes nothing else
  from this project.
- `src/pico/`: the RP2350 code, kept thin. New files go in `RMFE_PICO_SOURCES` in `CMakeLists.txt`. Core 0 has the
  link, the commands, the SD card and USB; core 1 has the display, the knob and the menu. They meet only in
  `mailbox.c`.
- `tests/`: the unit tests; `tests/pico/` runs them on a Pico 2, `tests/mame/` compares the command layer with RM's
  real firmware, and `tests/hil/` tests a real unit.
- `tools/`: MAME tracing, disc image tools, and `tools/comms/`, the PC's side of the aux port (a Python package).
- `docs/`: the documents for users and developers. The user's are also built into the PDF manual.

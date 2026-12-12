# RMFloppyEmulator

A Raspberry Pi Pico 2 (RP2350) replacement for the MD1 disk unit of the Research Machines 480Z. The MD1 talks to
the 480Z over a serial link, so this emulates the unit at the protocol level, serving disc images (IMD, HFE and
FlashFloppy-style raw IMG) from an SD card. There is no flux or drive-timing emulation.

## Status

- **Done:** the protocol, decoded from the IDC ROM and MAME traces (`docs/protocol.md`). The command layer, in C,
  says byte for byte what the real IDC firmware says in MAME, for CP/M and RM's utilities (`docs/testing.md`).
- **Working on a real 480Z** (on a breadboard): the firmware serves the link on a UART at the 480Z's 9600/125000
  baud with its handshake lines, through RS-232 transceivers, and the two drives from IMD, HFE and raw IMG images on an
  SD card, configured the way [FlashFloppy](https://github.com/keirf/flashfloppy) does it (`docs/sd-card.md`). The real
  480Z boots CP/M and runs everything at 125000, and passes the acceptance checklist (`docs/acceptance.md`): every
  disc format, FORMAT and VERIFY, PIP with verify, write protection, power cut during a write, and the 4MATION games
  with their own loaders. A rotary encoder and a display, a 2.8" TFT or a small 128 x 64 or 128 x 32 OLED, choose
  each drive's image and show each drive's activity and, optionally, each command. The card can be changed while it
  runs. Also tested through a USB serial adapter playing the 480Z, and with MAME's emulated 480Z using the real unit
  as its disc unit.
- **The aux port** (1.1.0): the real unit's second serial port, which RM's Prestel software uses for its modem, is
  carried over the Pico 2's USB socket as a serial port. `rmfe-comms` (`tools/comms/`, on PyPI as
  `rmfloppyemulator-comms`) plays what is plugged in: a small viewdata service and a gateway to viewdata services
  on the internet (Telstar, CCl4, Night Owl, The Gongpit, Shades), a terminal or a printer. Telesoftware 3.00's
  `TERMINAL.BAS` and RM Microviewdata have run on a real 480Z through it (`docs/sd-card.md`, "USB serial: the aux
  port").
- **To come:** a board and its cable (`docs/hardware.md`, "For a board"); a clean-room boot block, so the IDC ROM
  becomes optional (`docs/plan.md`).

## What you need

- A Pico 2, a micro-SD card breakout (SPI), a display, an EC11 rotary encoder with a push switch, two MAX3232 RS-232
  modules (or one MAX3243), a plug for the 480Z's SIO/4 socket, and a 5 V supply. The display is a 2.8" SPI TFT
  (ILI9341), or a 4-pin I2C OLED (SSD1306, 128 x 64 or 128 x 32), chosen with `display-type` (`docs/sd-card.md`).
  Wiring, pin plan and parts are in `docs/hardware.md`.
- An IDC ROM image from your own disk unit, on the SD card: the 480Z loads its boot block from it. Use **IDC 3.1**
  (`IDC3-1I`), from the double-drive units: this is a double-drive unit, and 3.1 is what MAME's MQ2 runs and what
  the project is tested against. IDC 5.1 (`IDC5-1J`), from the single-drive units, is also recognised. ROM images
  and disc images are RM copyright and are not distributed with this project.
- Blank discs: `tools/imd/make_blank.py` writes images in the layout RM's FORMAT lays down, so formatting them is
  fast (`docs/sd-card.md`).

## Installing a release

Each release on GitHub has `rmfloppyemulator-<version>.uf2` (and the `.elf`, for a debugger). Hold the Pico 2's
BOOTSEL button while plugging it into a PC, and copy the `.uf2` onto the `RP2350` drive that appears; it restarts
running the new firmware. The version shows at the right of the display's title bar, and on the debug console when
it starts.

## The debug header

The board's 6-pin `DEBUG` header takes a Raspberry Pi Pico running
[debugprobe](https://github.com/raspberrypi/debugprobe) (`debugprobe_on_pico.uf2`), for flashing and debugging over
SWD and for the debug console. Wire it pin for pin from the header's labels (the probe's GP numbers, with its
physical pins):

| Header | Probe (Pico) | |
|---|---|---|
| `GND` | GND (pin 3) | |
| `SWDIO` | GP3 (pin 5) | SWD data |
| `SWCLK` | GP2 (pin 4) | SWD clock |
| `RX` | GP4 (pin 6) | console: the probe's UART TX into the Pico 2's GP1 |
| `TX` | GP5 (pin 7) | console: the Pico 2's GP0 into the probe's UART RX |
| `+5V` | VBUS (pin 40) | powers the unit from the probe's USB; the board has its own diode, so wire it straight |

The console is 115200 8N1 on the probe's USB serial port. To flash through the probe with OpenOCD (the Raspberry
Pi fork):

```
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" -c init -c halt \
        -c "program rmfloppyemulator-1.1.0.elf verify" \
        -c "catch {mww 0x40018008 0x01fffff3; mww 0x400d801c 0; mww 0x400d8000 0x80000000}" -c exit
```

The last line restarts the whole chip through its watchdog: never use OpenOCD's own `reset` on a running Pico 2
(`docs/testing.md`, "Resetting the Pico 2").

## Building

Requires the Pico SDK 2.x (`PICO_SDK_PATH` set, or `-DPICO_SDK_PATH=…`), `arm-none-eabi-gcc`, CMake and Ninja. The
board is the Pico 2 (`PICO_BOARD=pico2`, the default here).

```
cmake -S . -B build -G Ninja
ninja -C build                    # build/rmfloppyemulator.uf2
```

## Testing

Four levels (`docs/testing.md`): unit tests on the PC, and on the Pico 2 itself; a byte-for-byte comparison with
MAME running the real IDC firmware; hardware-in-the-loop tests through a USB serial adapter, including MAME's 480Z
using the real unit; and a checklist for a real 480Z. On the bench, flash and restart the Pico 2 as
`tests/pico/run_on_target.py` does, never with OpenOCD's own `reset` (`docs/testing.md`, "Resetting the Pico 2").

```
cmake -S tests -B build-tests -G Ninja
ninja -C build-tests && ctest --test-dir build-tests --output-on-failure
```

The real-data and MAME tests need your own ROMs and images in `testdata/` (`docs/testing.md` section 5), and fail
without them.

## Documentation

- [docs/how-it-works.md](docs/how-it-works.md): how the software works, in plain terms
- [docs/plan.md](docs/plan.md): milestones and progress
- [docs/protocol.md](docs/protocol.md): the 480Z ↔ disk unit serial protocol, with the evidence for each fact
- [docs/sd-card.md](docs/sd-card.md): the SD card's files and settings
- [docs/hardware.md](docs/hardware.md): parts, pin plan and the RS-232 link to the 480Z
- [docs/coding.md](docs/coding.md) and [docs/testing.md](docs/testing.md): how the code is written and tested
- [docs/acceptance.md](docs/acceptance.md): the release checklist for a real 480Z
- [docs/disk-survey.md](docs/disk-survey.md): what the disc images on hand contain, and how to capture more
- [tools/comms/](tools/comms/): `rmfe-comms`, the PC side of the aux port (viewdata, terminal, printer)
- [tools/mame/](tools/mame/): MAME scripts for tracing the link, and the bridge connecting MAME's 480Z to the
  real unit
- [tools/imd/](tools/imd/): blank RM-format images, and repairing protected ones; [tools/hfedump/](tools/hfedump/) and
  [tools/scpdump/](tools/scpdump/): what `src/flux` decodes from HFE and SCP images; [tools/font/](tools/font/): the
  displays' fonts

## Licence

GPL-3.0-or-later; see [LICENSE](LICENSE). Third-party code, and what to pass on with a built firmware, is in
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

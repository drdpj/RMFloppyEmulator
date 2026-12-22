# Status

Where the project stands: what works, how it has been tested, and what is to come. The milestones and their history
are in [plan.md](plan.md); each release's changes are in its
[release notes](https://github.com/drdpj/RMFloppyEmulator/releases).

## Works

- **The protocol:** every command the 480Z sends its disc unit, decoded from the IDC ROM and from recordings of the
  real firmware in MAME ([protocol.md](protocol.md)). The command layer answers byte for byte as the IDC firmware
  does in MAME, for CP/M and RM's utilities.
- **On a real 480Z:** the link at the 480Z's 9600 and 125000 baud with its handshake lines, through RS-232
  transceivers; CP/M boots and everything runs at 125000. The release checklist ([acceptance.md](acceptance.md))
  passes: every disc format, FORMAT and VERIFY, PIP with verify, write protection, a power cut during a write, and
  the 4MATION games with their own loaders.
- **Disc images:** IMD, HFE and raw IMG, read and written, from an SD card set up the way
  [FlashFloppy](https://github.com/keirf/flashfloppy) does it ([sd-card.md](sd-card.md)). The card can be changed
  while the unit runs.
- **8-inch discs**, as IMD images: single density (FM, 26 x 128) and double (MFM, 26 x 256), for a system disc whose
  BIOS knows them. Both match the real firmware in MAME; single density has been read on a real 480Z, double density
  not yet ([protocol.md](protocol.md), "8-inch drives").
- **The front panel:** a rotary encoder and a display (a 2.8" TFT, or a 128 x 64 or 128 x 32 OLED) choose each
  drive's image and show each drive's activity and, optionally, each command.
- **Pictures of the discs** on a TFT's home screen, turning while the drives are used, with the head on its track
  (`show-discs`).
- **Write-protecting an image from the menu**: a long press on it in the list sets or clears its read-only attribute,
  and a padlock marks it ([sd-card.md](sd-card.md)).
- **Blank discs from the menu** (since 1.5.0): `(new disc)` makes a blank single, double or quad density disc,
  laid out as RM's FORMAT leaves one, and puts it in the drive.
- **Settings in the Pico's flash** (since 1.4.0), so they stay with the unit whatever card is in it.
- **Firmware updates from the SD card** (since 1.5.0): two slots in the flash, so an update that doesn't start
  properly gives way to the firmware before it ([firmware.md](firmware.md)).
- **USB:** the SD card is lent to a PC as a drive, and the unit takes it back when the PC ejects it.
- **The aux port** (since 1.1.0): the MD1's second serial port, carried over USB as a serial port on the PC.
  Telesoftware 3.00's `TERMINAL.BAS` and RM Microviewdata's Prestel terminal have run on a real 480Z through it,
  with [`rmfe-comms`](../tools/comms/) as a viewdata service and a gateway to viewdata on the internet.
- **The board:** [RMFloppyEmulator-Hardware](https://github.com/drdpj/RMFloppyEmulator-Hardware), with its parts
  list, production files and case.

## How it is tested

Four levels ([testing.md](testing.md)): unit tests on a PC and on the Pico 2 itself; a byte-for-byte comparison
with MAME running the real IDC firmware; hardware-in-the-loop tests, with a USB serial adapter playing the 480Z and
MAME's 480Z using the real unit as its disc unit; and the checklist on a real 480Z before each release. GitHub's CI
builds the firmware and runs the unit tests on every push, and each release's binaries match its build byte for
byte. `rmfe-comms` is tested on Windows, macOS and Linux before each of its releases.

## To come

- **A clean-room boot block**, so the IDC ROM becomes optional ([plan.md](plan.md), milestone 8).
- **A USB product ID of its own:** applied for at pid.codes (2026-12-12) and waiting to be assigned; until then
  the unit uses their test ID, `1209:0001` ([plan.md](plan.md), "Decisions still to make").
- **Uploaded code other than the Prestel routine:** `0B` runs RM's Prestel modem routine, recognised by its
  fingerprint; anything else is reported on the console and not run, as the unit has no Z80
  ([protocol.md](protocol.md), "Implementation decision").

# RMFloppyEmulator

[![Latest release](https://img.shields.io/github/v/release/drdpj/RMFloppyEmulator?label=release)](https://github.com/drdpj/RMFloppyEmulator/releases/latest)
[![Firmware](https://github.com/drdpj/RMFloppyEmulator/actions/workflows/firmware.yml/badge.svg)](https://github.com/drdpj/RMFloppyEmulator/actions/workflows/firmware.yml)
[![rmfe-comms on PyPI](https://img.shields.io/pypi/v/rmfloppyemulator-comms?label=rmfe-comms)](https://pypi.org/project/rmfloppyemulator-comms/)

A replacement for the MD1 disc unit of the Research Machines **LINK 480Z**, built around a Raspberry Pi Pico 2.
It plugs into the 480Z's serial port as the MD1 did and serves its two drives from disc images on an SD card, so
the 480Z boots CP/M and runs its software as it always did.

<p align="center"><img src="docs/images/unit.jpg" width="600" alt="The unit in its 3D-printed case: a colour display showing the images in drives A and B, a knob, and an SD card in the front"></p>

## What it does

- **Two drives from an SD card:** IMD, HFE and raw IMG images; single, double and quad density, one- or two-sided.
  Reading, writing, FORMAT and VERIFY all work, and copy-protected discs such as the 4MATION games load with their own
  loaders. 8-inch discs (IMD) too, with a CP/M that knows them.
- **Speaks the MD1's language:** it answers the 480Z byte for byte as the real unit's IDC firmware does, at the
  480Z's full 125000 baud. Nothing on the 480Z needs changing.
- **A front panel:** a knob and a display (a 2.8" colour TFT, or a small OLED) to choose each drive's image,
  write-protect one, make a blank one, and watch the drives work. The card can be changed while it runs.
- **USB to a PC:** the SD card appears on the PC as a drive, to copy images on and off without taking it out.
- **Updates from the SD card:** put a release's firmware on the card and install it from the settings menu. If the
  new firmware doesn't start properly, the unit goes back to the old one.
- **The MD1's second serial port, over USB:** RM's Prestel software (Telesoftware's `TERMINAL.BAS`, RM
  Microviewdata) drives a modem through it. With [`rmfe-comms`](tools/comms/) on the PC, the 480Z can browse
  viewdata services on today's internet, such as Telstar, or use the PC as a terminal or a printer.

Settings follow [FlashFloppy](https://github.com/keirf/flashfloppy)'s, so anyone who has set up a Gotek will feel
at home.

## Quickstart

1. **Build the unit:** the board in
   [RMFloppyEmulator-Hardware](https://github.com/drdpj/RMFloppyEmulator-Hardware) comes with its parts list, its
   production files and a 3D-printable case. Or wire one from modules ([hardware](docs/hardware.md)).
2. **Install the firmware:** hold BOOTSEL while plugging the Pico 2 into a PC, and copy
   `rmfloppyemulator-partitions.uf2` from the [latest release](https://github.com/drdpj/RMFloppyEmulator/releases/latest)
   onto the drive that appears; when it appears again, copy the firmware's `.uf2` ([firmware](docs/firmware.md)).
   Later versions can then go on from the SD card.
3. **Prepare an SD card:** your own IDC ROM image as `IDC.ROM`, and your disc images.
4. **Connect it** to the 480Z's SIO/4 socket and power it from USB.
5. **Boot:** press `B` at the 480Z's prompt, and CP/M starts from drive A.

[docs/quickstart.md](docs/quickstart.md) goes through each step, with choosing discs, the PC connection and the
Prestel software.

**You need your own IDC ROM image**, read from a real MD1 (IDC 3.1 recommended): the 480Z loads its boot program
from it. RM's ROMs and disc images are copyright and are not distributed with this project.

## Documentation

Using it:

- [The manual](https://github.com/drdpj/RMFloppyEmulator/releases/latest): the documents below for using it and how
  it works, as one indexed PDF, with each release
- [Quickstart](docs/quickstart.md): from parts to a booting 480Z
- [The SD card](docs/sd-card.md): its files, choosing images, every setting, USB storage and the aux port
- [Installing and updating the firmware](docs/firmware.md), including the debug header
- [rmfe-comms](tools/comms/): the PC side of the aux port (viewdata, terminal, printer)
- [CP/M Disk Wrangler](https://github.com/drdpj/CPMDiskWrangler) (`cpmdw`): copies files onto and off disc images,
  and knows RM's 480Z formats
- [Blank disc images](tools/imd/) in RM FORMAT's layout, on a PC (the unit's menu makes them too: `(new disc)`)

Building one:

- [RMFloppyEmulator-Hardware](https://github.com/drdpj/RMFloppyEmulator-Hardware): the board (KiCad, with production
  files), its parts list and build guide, the case and the cable to the 480Z, under the CERN-OHL-S v2
- [Hardware](docs/hardware.md): the pin plan and the RS-232 link to the 480Z, and wiring one from modules

Inside it:

- [How it works](docs/how-it-works.md), in plain terms
- [The protocol](docs/protocol.md) between the 480Z and its disc unit, with the evidence for each fact
- [Status](docs/status.md): what works, what has been tested on a real 480Z, and what is to come
- [Building and testing](docs/building.md) the firmware yourself, and the [plan](docs/plan.md)
- [Coding rules](docs/coding.md), [testing](docs/testing.md), and the [checklist](docs/acceptance.md) every release
  passes on a real 480Z
- [The disc survey](docs/disk-survey.md): what the disc images on hand contain, and how to capture more
- Tools: [tools/mame/](tools/mame/) traces the link in MAME and connects MAME's 480Z to a real unit;
  [tools/hfedump/](tools/hfedump/) and [tools/scpdump/](tools/scpdump/) show what `src/flux` decodes from HFE and
  SCP images; [tools/font/](tools/font/) makes the displays' fonts

## Licence

The firmware and tools are GPL-3.0-or-later; see [LICENSE](LICENSE). Third-party code, and what to pass on with a
built firmware, is in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

The documentation (the Markdown files, the pictures in `docs/images/`, and the manual made from them) is licensed
under [Creative Commons Attribution-ShareAlike 4.0 International](https://creativecommons.org/licenses/by-sa/4.0/)
(CC BY-SA 4.0); see [LICENSE-docs](LICENSE-docs).

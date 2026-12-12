# Quickstart

From parts to a 480Z booting CP/M from the unit, then choosing discs, copying images from a PC, and the Prestel
software. Each step links to the full details.

## 1. Build the unit

**The board:** [RMFloppyEmulator-Hardware](https://github.com/drdpj/RMFloppyEmulator-Hardware) is the unit as a board,
Open Hardware under the CERN-OHL-S v2. Its [BOM.md](https://github.com/drdpj/RMFloppyEmulator-Hardware/blob/main/BOM.md)
has the parts list with suppliers, the order to solder them in, and the wiring of the cable to the 480Z; the KiCad
project has the production files, and there is a 3D-printable case.

**Or from modules**, on a breadboard or stripboard, as the unit was developed. You need:

- a **Raspberry Pi Pico 2** (RP2350);
- an **RS-232 transceiver**: two MAX3232 modules, or one MAX3243. The 480Z's link is ±12 V RS-232, and the Pico's
  pins are 3.3 V, so the transceiver always sits between them;
- a **plug or socket for the 480Z's SIO/4 port**, the 8-pin DIN the MD1 used;
- a **micro-SD card breakout** (SPI);
- a **display**: a 2.8" SPI TFT (ILI9341), or a 4-pin I2C OLED (SSD1306, 128 x 64 or 128 x 32);
- an **EC11 rotary encoder** with a push switch;
- **5 V**: a USB lead into the Pico 2 is enough.

[docs/hardware.md](hardware.md) has the parts, the pin plan and the wiring of each piece, and how to check the
RS-232 link with a meter before connecting a 480Z.

## 2. Install the firmware

Download `rmfloppyemulator-<version>.uf2` from the
[latest release](https://github.com/drdpj/RMFloppyEmulator/releases/latest). Hold the Pico 2's **BOOTSEL** button
while plugging it into a PC, and copy the `.uf2` onto the `RP2350` drive that appears. The Pico 2 restarts running
the firmware, and the display shows the version at the right of its title bar.

Updating later is the same. [docs/firmware.md](firmware.md) also covers flashing through a debug probe.

## 3. Prepare the SD card

Format a micro-SD card FAT32 or exFAT. The board's display has a full-size SD slot, so the card goes in a
micro-SD-to-SD adapter there (a full-size SD card works too); a micro-SD breakout takes it as it is. Put on it:

- **`IDC.ROM`: your IDC ROM image** (8 KB), read from a real MD1. When it boots from disc, the 480Z asks the disc
  unit for a short boot program, which the real unit kept in this ROM. The unit sends it from your image and uses
  nothing else from it. Use **IDC 3.1** (`IDC3-1I`), from the double-drive units; IDC 5.1 (`IDC5-1J`) is also
  recognised. Without a ROM the 480Z can't boot from the unit, but the drives still work.
- **Your disc images**: `.IMD`, `.HFE` or `.IMG`, in the root or in folders. A CP/M system disc is the one to boot.
  For a blank disc, [tools/imd/make_blank.py](../tools/imd/make_blank.py) writes an image in the layout RM's FORMAT
  lays down. To put files from a PC onto an image, or get them off, use
  [CP/M Disk Wrangler](https://github.com/drdpj/CPMDiskWrangler) (its command-line tool is `cpmdw`): it recognises RM's
  480Z formats, both sides of a disc, and reads and writes IMD and raw images.

At first start, drive A gets the first image in the root (by name) and drive B starts empty; after that, each drive
keeps the last image chosen for it. Settings go in an optional `RMFE.CFG`; the defaults suit most units. All of
this is in [docs/sd-card.md](sd-card.md).

## 4. Connect it to the 480Z

Connect the unit to the 480Z's **SIO/4** socket, where the MD1 went:

- a unit with a DIN socket wired as the back of the MD1 takes a crossover lead: RM's own MD1 lead, or any lead wired
  1–5, 2–7, 3–8, 4–4 between two 8-pin DIN plugs;
- a unit with a lead of its own, such as the board's (its BOM.md), plugs straight in.

Power the unit from USB. It doesn't matter which is switched on first, the unit or the 480Z.

## 5. Boot CP/M

Put the SD card in, and choose a system disc for drive A with the knob (below) if it isn't there already. At the
480Z's prompt, press **`B`**: the 480Z loads the boot program from the unit, then CP/M from drive A, and shows
`A>`.

On the 480Z, each side of a disc is a drive of its own: the image in drive A is **A:** and **C:** (its second
side), and the image in drive B is **B:** and **D:**. **`X`** at the prompt boots from drive B instead.

## Choosing discs

The display shows what each drive holds, with a light under each while the 480Z uses it.

- **Turn** the knob to pick drive A or B, and **press** to see the images on the card.
- Turn to move, press to open a folder or choose an image. `../` goes up a folder and `(eject)` empties the drive.
- A **long press** (about a second) goes back.

The new disc is in at once. As RM's documentation says for changing a disc, type **^C** at the prompt afterwards,
so CP/M logs the new disc in. ^C reloads part of CP/M from the boot drive, so keep a system disc in drive A.

## Copying images from a PC

Plug the Pico 2's USB socket into a PC, and the SD card appears there as a drive, as in a card reader: copy images
on and off, or edit `RMFE.CFG`. While the PC has the card, the 480Z sees empty drives. **Eject** the drive on the
PC when you're done, and the unit takes the card back and carries on. This is on by default (`usb-storage`), and the
details are in [docs/sd-card.md](sd-card.md), "USB storage".

## The Prestel software and viewdata

The real MD1 has a second serial port, which RM's Prestel software uses to drive its modem: Telesoftware 3.00's
`TERMINAL.BAS`, and RM Microviewdata's Prestel terminal. The unit carries that port over the same USB lead, as a
serial port on the PC, and **`rmfe-comms`** plays what would be plugged into it. On Windows, macOS or Linux, with
[uv](https://docs.astral.sh/uv/):

```
uv tool install rmfloppyemulator-comms
rmfe-comms --pace 1200/75 viewdata
```

Then start the Prestel software on the 480Z. `rmfe-comms` answers like a viewdata service: its index page comes up,
and page 6 connects to viewdata services on the internet, such as Telstar, CCl4 and Night Owl. `*90#` comes back.
It also works as a terminal (`rmfe-comms term`) or a printer (`rmfe-comms print`, which prints on
[Papyrium](https://github.com/rob-smallshire/papyrium), a virtual printer, as PNG and PDF). To print from CP/M
through it, set the printer to SERIAL 4 with `CONFIG` on your system disc, and boot that disc
([the steps](../tools/auxprint/README.md#printing-from-cpm-itself)).
[tools/comms/](../tools/comms/) has everything it does.

## If it doesn't boot

- **The display says the card or the ROM is missing:** check the card is FAT32 or exFAT, and that `IDC.ROM` is in
  its root (or name your ROM with `idc-rom` in `RMFE.CFG`).
- **The 480Z says "Disc Error" when booting:** check the lead (step 4) and the transceiver's wiring, with the
  meter checks in [docs/hardware.md](hardware.md). The unit's debug console shows every exchange on the link
  ([docs/firmware.md](firmware.md), "The debug header").
- **`B` boots but a disc reads wrongly after changing it:** type ^C at the prompt after each change.

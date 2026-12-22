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

Since 1.5.0 the firmware lives in one of two slots in the Pico 2's flash, so that later versions can be installed
from the SD card, with the old one kept until the new one has started. The slots are set out by a partition table,
which goes on once, over USB.

**A new unit, or one running 1.4.1 or earlier.** Download `rmfloppyemulator-partitions.uf2` and
`rmfloppyemulator-<version>.uf2` from the
[latest release](https://github.com/drdpj/RMFloppyEmulator/releases/latest). Then:

1. Open the case. Hold the Pico 2's **BOOTSEL** button while plugging its USB socket into a PC: a drive called
   `RP2350` appears.
2. Copy `rmfloppyemulator-partitions.uf2` onto it. The drive goes, and after a moment comes back.
3. Copy `rmfloppyemulator-<version>.uf2` onto it. The Pico 2 restarts running the firmware, and the display shows
   the version at the right of its title bar.

The firmware that was there before is erased. Settings in `RMFE.CFG` on the card stay. Settings saved in the
Pico's flash with 1.4.x may not: on many Pico 2s, copying any UF2 in BOOTSEL erases the place where 1.4.x kept
them. If the settings menu shows `Settings  card` afterwards, set them again and choose `flash`. From 1.5.0 they're
kept where neither BOOTSEL nor an update touches them. Until the table is installed, a unit keeps working as before,
but can't update from the card.

**A unit already on 1.5.0 or later.** Copy the new `rmfloppyemulator-<version>.uf2` onto the SD card (in its root,
or in `RMFE/`). Long-press the knob for the settings, turn to the last row, **Firmware**, which shows the version on
the card, and press twice: once to arm it (`<Install x.y.z?>`), and again to install it. It takes a few seconds,
then the unit restarts, as if switched off and on: do it with nothing running on the 480Z, and type ^C there
afterwards. If the new firmware doesn't start properly, the old one comes back by itself after about 17 seconds.

[docs/firmware.md](firmware.md) has the details, and also covers flashing through a debug probe.

## 3. Prepare the SD card

Format a micro-SD card FAT32 or exFAT. The board's display has a full-size SD slot, so the card goes in a
micro-SD-to-SD adapter there (a full-size SD card works too); a micro-SD breakout takes it as it is. Put on it:

- **`IDC.ROM`: your IDC ROM image** (8 KB), read from a real MD1. When it boots from disc, the 480Z asks the disc
  unit for a short boot program, which the real unit kept in this ROM. The unit sends it from your image and uses
  nothing else from it. Use **IDC 3.1** (`IDC3-1I`), from the double-drive units; IDC 5.1 (`IDC5-1J`) is also
  recognised. Without a ROM the 480Z can't boot from the unit, but the drives still work.
- **Your disc images**: `.IMD`, `.HFE` or `.IMG`, in the root or in folders. A CP/M system disc is the one to boot.
  For a blank disc, choose `(new disc)` in the menu (below), or on a PC use
  [tools/imd/make_blank.py](../tools/imd/make_blank.py), which writes an image in the layout RM's FORMAT lays down.
  To put files from a PC onto an image, or get them off, use
  [CP/M Disk Wrangler](https://github.com/drdpj/CPMDiskWrangler) (its command-line tool is `cpmdw`): it recognises
  RM's 480Z formats, both sides of a disc, and reads and writes IMD and raw images.

At first start, drive A gets the first image in the root (by name) and drive B starts empty; after that, each drive
keeps the last image chosen for it (in `IMAGE_A.CFG` and `IMAGE_B.CFG`, which the unit writes in the card's root).
Settings go in an optional `RMFE.CFG`, also in the root; the defaults suit most units. An `RMFE/` folder is only for
firmware updates (section 2). All of this is in [docs/sd-card.md](sd-card.md).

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

The display shows what each drive holds, with a light under each while the 480Z uses it. A TFT also has a picture of
each disc, which turns while its drive is used (`Show discs` in the settings turns the pictures off).

<p align="center">
<img src="images/screens/home-reading.png" width="400" alt="The main screen: the images in drives A and B, each with a picture of its disc; drive A's is green, and the line under its name says reading, track 12">
<img src="images/screens/choose.png" width="400" alt="The list of images for drive B: (eject), (new disc), two folders, and images, the one under the cursor highlighted; a star marks the image in this drive, an A the one in drive A, and padlocks two protected ones">
</p>

- **Turn** the knob to pick drive A or B, and **press** to see the images on the card.
- Turn to move, press to open a folder or choose an image. `../` goes up a folder and `(eject)` empties the drive.
- `(new disc)` makes a blank disc, `BLANK001.IMD`, in that folder and puts it in the drive: press, turn to pick
  `SD 40`, `DD 40` or `QD 80`, and press again. It is ready to copy files onto, without FORMAT.
- A **long press** (about a second) on an image offers to write-protect it (`<Protect?>`, or `<Unprotect?>`): press to
  do it. A padlock marks a protected image.
- A **long press** on anything else goes back; on an image, a second long press does.
- A **long press** on the first screen, the one showing both drives, opens the settings.

Making a blank disc, and write-protecting an image:

<p align="center">
<img src="images/screens/new-disc.png" width="400" alt="The same list with (new disc) pressed: it has become New disc &lt;DD 40&gt;">
<img src="images/screens/protect.png" width="400" alt="The same list after a long press: the image under the cursor has become &lt;Protect?&gt;">
</p>

The new disc is in at once. As RM's documentation says for changing a disc, type **^C** at the prompt afterwards,
so CP/M logs the new disc in. ^C reloads part of CP/M from the boot drive, so keep a system disc in drive A.

## Copying images from a PC

Turn on **USB storage** first: long-press the knob for the settings, press on `USB storage`, turn to `yes`, and press
again. (It is off to begin with, because a PC that powers the unit would otherwise take the card at every start.) Then
plug the Pico 2's USB socket into a PC, and the SD card appears there as a drive, as in a card reader: copy images on
and off, or edit `RMFE.CFG`. While the PC has the card, the display says so and the 480Z sees empty drives. **Eject**
the drive on the PC when you're done, and the unit takes the card back and carries on. The details are in
[docs/sd-card.md](sd-card.md), "USB storage".

<p align="center">
<img src="images/screens/usb-setting.png" width="400" alt="The settings, with USB storage being changed to yes">
<img src="images/screens/usb-on-pc.png" width="400" alt="The main screen while the PC has the card: both drives are empty, a picture of a PC takes the discs' place, and it says to eject the card on the PC">
</p>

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
- **The Firmware row says `Needs the partition table`:** the unit was installed before 1.5.0; install the table
  once over USB (step 2).

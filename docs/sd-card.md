# The SD card

The images, the IDC ROM and the settings live on a micro-SD card, formatted FAT32 or exFAT (FAT16 works too). Any size
will do, including old cards of 2 GB or less. The board's display has a full-size SD slot, so the card goes in a
micro-SD-to-SD adapter there (a full-size SD card works too). The arrangement follows
[FlashFloppy](https://github.com/keirf/flashfloppy/wiki)'s, by Keir Fraser. `RMFE.CFG` (RMFE: RM Floppy Emulator) is
our `FF.CFG`, and `IMAGE_A.CFG` and `INIT_A.CFG` are its files of the same names. Option names are FlashFloppy's
wherever it has the same option. There's only one system to serve, so there are far fewer options. None of
FlashFloppy's code is used.

## What goes on the card

| File | What it is |
|---|---|
| `*.IMD`, `*.HFE`, `*.IMG` | disc images, in the root or in folders (`.IMG`: below, "Raw images") |
| `IDC.ROM` | your IDC ROM (8 KB): the boot block the 480Z loads comes from it. Use IDC 3.1, the double-drive units' ROM (5.1, the single-drive units', also works). Another name can be set with `idc-rom` |
| `RMFE.CFG` | settings (optional) |
| `IMAGE_A.CFG`, `IMAGE_B.CFG` | the image last chosen for each drive (optional) |
| `INIT_A.CFG`, `INIT_B.CFG` | a fixed image for each drive, for `image-on-startup = static` (optional) |
| `rmfloppyemulator-*.uf2` | a firmware update, in the root or in `RMFE/`, for the settings' Firmware row (optional; [firmware.md](firmware.md), "From the SD card") |

To copy files from a PC onto an image, or off it, use [CP/M Disk Wrangler](https://github.com/drdpj/CPMDiskWrangler)
(`cpmdw` on the command line): it recognises RM's 480Z formats and reads and writes IMD and raw images. For a
blank image, choose `(new disc)` in the menu, or use `tools/imd/make_blank.py` on a PC (below, "Blank discs").

`RMFE.CFG` and the `IMAGE`/`INIT` files go in the root, and the unit always writes them there. An `RMFE/` folder is
only for firmware updates. (Up to 1.6.1, the unit kept these files in `RMFE/` whenever that folder existed, as
FlashFloppy uses `FF/`; so one found only in `RMFE/` is still read, and moves to the root the first time the unit
writes it. Once there is a copy in the root, the one in `RMFE/` is no longer read and can be deleted.) Other files on
the card are left alone.

If `idc-rom` doesn't name a ROM that contains a boot block, the first `*.ROM` in the root (by name) that does is
used. With no ROM at all, the 480Z can't load the boot block and won't boot, but the drives still work.

## Which images are in the drives

The unit has two drives, A and B. On the 480Z each side of a disc is a CP/M drive of its own: the image in drive A
is CP/M's **A:** (its first side) and **C:** (its second), and the image in drive B is **B:** and **D:**. A
single-sided image's second side reads as an unformatted disc. Booting with the ROS's `X` command exchanges the
names, so that drive B holds A: and C:.

At start-up, `image-on-startup` decides:

| Value | Drive A | Drive B |
|---|---|---|
| `last` (default) | the image named in `IMAGE_A.CFG` | the image named in `IMAGE_B.CFG` |
| `static` | the image named in `INIT_A.CFG` | the image named in `INIT_B.CFG` |
| `init` | the first image in the root | empty |

If the file is missing, names no image, or names one that isn't on the card, the drive falls back to `init`. The
same image can't go in both drives.

An `IMAGE` or `INIT` file holds one line: the image's path from the root of the card, such as
`480Z_RML_system-cpm2.2f-basic5.3g-basic6.3b.imd` or `games/Dragon World.IMD`. Blank lines and lines starting
with `#` are skipped. The menu writes `IMAGE_A.CFG` and `IMAGE_B.CFG` whenever an image is chosen, as FlashFloppy
does; emptying a drive leaves its file empty. `INIT` files are only ever edited on a PC.

The image list, used by `init` and by the menu, follows FlashFloppy's native mode. It shows `.imd`, `.hfe` and
`.img` files, sorted by name ignoring case, and leaves out names starting with `.` (such as macOS's `._` files) and
hidden files.

## Choosing an image

The display shows the image each drive holds, by name (not its folder), with a light under each: "reading" (green) or
"writing" (orange) and the track, while the 480Z uses that drive and for a moment after, like a real drive's light. On
a TFT each drive also has a picture of its disc (`show-discs`, below): it turns while the drive is used and for a
second after, green or orange as the light, with the head over the track the drive is on, and a silver tab over the
notch of a write-protected disc. An empty drive is an empty slot, and while the card is on USB one PC takes the place
of both, its screen lit while the PC reads or writes the card.

<p align="center">
<img src="images/screens/home-reading.png" width="400" alt="The main screen: the images in drives A and B, each with a picture of its disc; drive A's is green, and the line under its name says reading, track 12">
<img src="images/screens/home-writing.png" width="400" alt="The main screen while the 480Z writes: drive B's disc is orange, and the line under its name says writing, track 27">
</p>

With `show-commands = yes` it also shows each command as the unit serves it: its byte and name, the drive and side,
the track, and the record (`R`), sector ID (`S`) or sector count (`N`), with a count of the commands so far, such as
`02 read A/0 T12 R5 #1234`.

The knob picks a drive (turn) and opens a list of images for it (press), starting in the folder of the image it holds.
The cursor is hidden until the knob is used: the first turn or press only shows it, on the drive it was last on, and
it hides again after 10 seconds without the knob. In the list:

- turn to move, and press to open a folder or choose an image;
- `../` goes up a folder, and `(eject)` empties the drive;
- `(new disc)` makes a blank disc in the folder shown and puts it in the drive. Press it, turn to pick the format,
  `SD 40`, `DD 40` or `QD 80` (single, double or quad density, two-sided), and press again; a long press leaves it.
  The format starts at the drive's type (`drive-a`, `drive-b`), or with `auto` at that of the image in the drive
  (double density for an empty drive, and for an 8-inch drive: there is no 8-inch blank disc yet). The disc is called
  `BLANK001.IMD`, or the next number free, up to `BLANK999.IMD`: rename it on a PC if you like. It is laid out as RM's
  FORMAT leaves a disc ("Blank discs", below), so it can be written to at once, without formatting it first;
- `*` marks the image in this drive, and `A` or `B` the image in the other drive, which can't be chosen;
- a padlock before a name marks a write-protected image. A long press on an image (about a second) offers to change
  that: `<Protect?>`, or `<Unprotect?>` if it is protected. Press to do it, turn to leave it as it was ("Write-protecting
  an image", below);
- a long press on anything else goes back, as does a second long press on an image, or half a minute without touching
  the knob.

<p align="center">
<img src="images/screens/choose.png" width="400" alt="The list of images for drive B: (eject), (new disc), two folders, and images, the one under the cursor highlighted; a star marks the image in this drive, an A the one in drive A, and padlocks two protected ones">
<img src="images/screens/protect.png" width="400" alt="The same list after a long press: the image under the cursor has become &lt;Protect?&gt;">
</p>

Folders come first, then images, each sorted by name ignoring case (FlashFloppy's `sort-priority = folders`), and
up to 512 entries a folder are shown. A name too long for the screen ends in "…"; when the cursor comes to it, it
scrolls once to its end and back, then stays.

**On an OLED** (`display-type`, below; wiring in `docs/hardware.md`) the same menu is smaller. On a 128 x 64 panel:
"A:" with a dot over the image's name, and the same for B, then a status line at the bottom. On a 128 x 32: a row
for each drive, "A", its dot and the name, and the status line under them. A drive's dot fills while the 480Z uses
it, as the light. The status line says what is happening: each drive's light (`A read T12  B idle`), or with
`show-commands = yes` the last command (`02 read A/0 T12 R5`), a missing card or ROM, or a message; while choosing,
the folder and where the cursor is (`/GAMES  3 of 12`). The list shows three entries at a time (two on a 128 x 32),
and the cursor is shown in inverse.

<p align="center">
<img src="images/screens/oled-home.png" width="400" alt="A 128 x 64 OLED's main screen: A with a filled dot and a padlock over SYSTEM.IMD, B with a hollow dot over LETTERS.IMD, and a status line saying A read T12, B idle">
<img src="images/screens/oled-choose.png" width="400" alt="The list of images on a 128 x 64 OLED: three entries, the one under the cursor in inverse, and a status line with the folder and where the cursor is">
</p>

**Write-protecting an image.** Protecting an image from the list sets its FAT read-only attribute, the same one a PC
sets, so it stays with the file and either can undo it (on Linux with `fatattr -r`: on an exFAT card `chmod` doesn't
change it). It can be done to any image listed, in a drive or not. For one in a drive it takes effect at once, like
the tab on a disc: what the 480Z had written is saved first (if that fails, the image isn't protected, and the display
says so), and from then on a write gets the write-protect error. With `write-protect = yes` every image is protected
whatever its attribute says: the list's padlocks still show each image's own, and unprotecting one says that the
setting is on. At home the TFT says "write-protected" under a protected image, and an OLED has the padlock after the
drive's dot.

**What the 480Z sees.** A new image goes in at once, between two of the 480Z's commands, never during one. The next
command finds the new disc, as if it had been changed in an instant; an emptied drive answers "not ready" (`80`),
as with no disc in it. Anything the 480Z had written that was still in the unit's cache for that drive goes to the
old image first. The protocol has no way to tell the 480Z the disc has changed, so do as RM's documentation says
for changing a disc: type ^C (a warm boot) at the prompt afterwards, which logs the new disc in. On a real 480Z with
RM's CP/M 2.2F, PIP did write to a newly chosen image without one (2026-11-23), but ^C is the documented, safe way.
A ^C reloads the command processor from the boot drive, so keep a system disc there. While the unit opens the new
image, the old one carries on serving the 480Z.

## RMFE.CFG

One setting per line, `key = value`. Blank lines and lines starting with `#` are ignored. Keys and keywords can be in
any case, and a value can be put in double quotes. A line that can't be read is reported on the debug console with
its line number, and that setting keeps its default.

```
# RMFE.CFG: the defaults
# image-on-startup: last | static | init
image-on-startup = last
# write-protect: yes | no
write-protect = no
# drive-a, drive-b: auto | 40 | 80 | 8in
drive-a = auto
drive-b = auto
idc-rom = IDC.ROM
# rotary: full | half | quarter, optionally followed by ,reverse
rotary = full
# show-commands: yes | no
show-commands = no
# show-discs: yes | no
show-discs = yes
# display-off-secs: 0-255 (255: never)
display-off-secs = 60
# fast-baud: 125000 | 62500
fast-baud = 125000
# boot-baud: 125000 | 62500
boot-baud = 125000
# display-type: auto | tft | oled-128x64 | oled-128x32, each optionally followed by -rotate
display-type = auto
# usb-storage: yes | no
usb-storage = no
# usb-serial: yes | no
usb-serial = yes
```

A `#` starts a comment only at the beginning of a line, because a path may contain one.

| Key | Values | Default | Meaning |
|---|---|---|---|
| `image-on-startup` | `last`, `static`, `init` | `last` | above |
| `write-protect` | `yes`, `no` | `no` | `yes`: every image is write-protected. `no`: an image is write-protected if it has the FAT read-only attribute (as FlashFloppy), which the menu can set ("Write-protecting an image", above) |
| `drive-a`, `drive-b` | `auto`, `40`, `80`, `8in` | `auto` | the drive's type, which a real IDC finds when a disc is logged in, by stepping the head or (8-inch) from the drive's index pulse. `auto`: 8-inch for an 8-inch image (an IMD with tracks at 500 kbit/s), else 80-track for an image of 43 cylinders or more. `8in`: 77 tracks of 26 sectors, 128 bytes FM or 256 MFM (`docs/protocol.md`, "8-inch drives"); the 480Z needs a BIOS that knows 8-inch discs, such as `480ZSYS`'s |
| `idc-rom` | a path | `IDC.ROM` | the IDC ROM image |
| `show-commands` | `yes`, `no` | `no` | `yes`: the display also shows each command as the unit serves it (above) |
| `show-discs` | `yes`, `no` | `yes` | `yes`: a TFT's home screen has a picture of each drive's disc, turning while the drive is used. `no`: text only, with longer rows for the names. An OLED has no room for them |
| `display-off-secs` | `0` to `255` | `60` | as FlashFloppy's option: the display goes dark after this many seconds with nothing happening, its backlight off (TFT) or its panel off (OLED, which would otherwise burn in). Nothing happening is no drive's light or the PC's, no message, nothing being changed or loaded and no knob. Any of them lights it again; the turn or press that lights it does nothing else. `255`: never. `0`: as soon as nothing is happening |
| `fast-baud` | `125000`, `62500` | `125000` | the rate the link goes fast to. `125000` is the IDC's. The 480Z takes the rate from the unit's reply to `00` (`docs/protocol.md`, "Framing and baud rate"), so `62500` works too, at about half the transfer speed, for an RS-232 interface that can't manage 125000. The level-3 and MAME-in-the-loop tests need `125000` |
| `boot-baud` | `125000`, `62500` | `125000` | the same, only for the 480Z's ROS loading the boot block (the `00` before `FF`, which the unit tells by its parity: `docs/protocol.md`). `125000` is the IDC's, and MAME in the loop needs it. The block goes two bytes per DTR pulse, as the ROS takes it, so it takes about 0.9 s at either rate. `62500` is a fallback: before the unit paced the block, a real 480Z's ROS lost a byte of it at 125000 |
| `display-type` | `auto`, `tft`, `oled-128x64`, `oled-128x32`, each optionally followed by `-rotate` | `auto` | the display, as FlashFloppy's option (which also has LCDs and more suffixes). `auto`: an OLED if one answers on I2C (at `0x3C` or `0x3D`), taken as 128 x 64, otherwise the TFT; FlashFloppy's `auto` takes an OLED as 128 x 32, so a 128 x 32 panel needs `oled-128x32`. `-rotate` turns the picture round 180 degrees, for a display mounted upside down; `auto-rotate` and `tft-rotate` are ours (FlashFloppy's `auto` takes no suffix, and it has no TFT): `auto-rotate` turns whichever display is found. The settings menu's Rotate 180 sets it. If an OLED is asked for and none answers, the TFT is used |
| `rotary` | `full`, `half`, `quarter`, each optionally followed by `,reverse` | `full` | the knob, as FlashFloppy's option: one step per detent of an encoder with as many detents as pulses (an EC11; `full`), or per half or quarter of a pulse. `,reverse` turns it round, for an encoder that steps the wrong way |
| `usb-storage` | `yes`, `no` | `no` | ours; FlashFloppy has none. `yes`: a PC on the Pico's USB socket gets the card as a USB drive (below). Off by default, because a PC that powers the unit would otherwise take the card at every start |
| `usb-serial` | `yes`, `no` | `yes` | ours. `yes`: the Pico's USB socket is also a serial port carrying the unit's aux port, for a program on the PC to play a printer or modem (below). Not in the settings menu, which is full |

## Settings

A long press of the knob at home opens the settings: the options above that are a choice from a list, with their
values. Not `idc-rom`, which is a path, or which display `display-type` names, since the menu is on it; Rotate 180
is its `-rotate`. Turn to pick one (the
TFT shows its key in `RMFE.CFG` under the title; an OLED, on its status line), press to change it, turn to step
through its values, and press again to save the one shown; a long press leaves it as it was. Another long press,
or half a minute without the knob, goes back home. On the TFT the title bar has the firmware's version at its
right, as at home, and the copyright is under the options. On a 128 x 64 OLED the version is at the right of the
"Settings" title; on either OLED the status line has the copyright (and on a 128 x 32, the version) until the knob
is used. An OLED also shows the name, version and copyright for two seconds at start-up, or until the knob is used.

The options come in this order: the two changed most often, then the discs, the panel (set once, when the unit is
built), and the link's rates, which only an RS-232 interface that can't keep up needs.

| Menu | Key |
|---|---|
| USB storage | `usb-storage` |
| Write-prot | `write-protect` |
| Startup | `image-on-startup` |
| Drive A, Drive B | `drive-a`, `drive-b` |
| Screen off | `display-off-secs` (10 s, 30 s, 1 min, 2 min, 4 min, never; another number in `RMFE.CFG` shows as `?`) |
| Show cmds | `show-commands` |
| Show discs | `show-discs` |
| Knob | `rotary` (`full rev` is `full,reverse`) |
| Rotate 180 | `display-type`'s `-rotate`: `yes` adds it, `no` takes it off, keeping the rest (`auto` becomes `auto-rotate`, `tft` becomes `tft-rotate`) |
| Fast baud, Boot baud | `fast-baud`, `boot-baud` |

A change takes effect at once, and is written into `RMFE.CFG` in the root (or the flash: "Settings in flash", below), the file made if
there is none. Only that option's line changes, to `key = value`; comments, blank lines and the other options stay
as they were, and an option that wasn't in the file is added at its end. When the card can't be written (or
`RMFE.CFG` is over 2 KB, more than the unit reads), the change still holds until the next start and the display
says it wasn't saved. When each takes effect:

- `write-protect`: on the images in the drives at once. Anything the 480Z had written that was still in the unit's
  cache goes to the image first.
- `drive-a`, `drive-b`: at once, as if the disc had been changed (what the 480Z had written goes to the image
  first). CP/M learns the drive's type when it logs the disc in, so type ^C afterwards.
- `fast-baud`, `boot-baud`: at the 480Z's next `00`, which it sends when it resets or boots.
- `image-on-startup`: at the next start, or when a card goes back in.
- `show-commands`, `show-discs`, `display-off-secs`, `rotary`, `usb-storage`, and Rotate 180: at once. `usb-serial`
  (in `RMFE.CFG` only): when the card is next read.

### Settings in flash

The unit can also keep its settings in the Pico's own flash, so that they stay with it when the card is changed:
the link's rates, the knob, the display and so on are the unit's and its 480Z's, not the card's. The flash holds
every option above except `idc-rom`. That one names a file on the card, so it is always taken from the card's
`RMFE.CFG`. The images in the drives aren't kept there either: `IMAGE_A.CFG`, `INIT_A.CFG` and the B pair stay on
the card, with the images they name. The IDC ROM itself is never copied into the flash.

Four rows follow the options in the settings menu. The TFT shows ten rows at once and scrolls to these, and an OLED
fewer. A small triangle at the right of the first row shown points up while there are more rows above it, and one at
the right of the last points down while there are more below:

| Menu | What it does |
|---|---|
| Settings: card, flash | Where the settings come from. `card` (the default): the defaults, then `RMFE.CFG`, as if there were nothing in the flash. `flash`: the settings saved in the flash, with only `idc-rom` from `RMFE.CFG`; the menu then saves its changes in the flash, not in `RMFE.CFG`, and the TFT shows "Flash:" before the key. Changing it applies the other settings at once. Choosing `flash` with nothing saved saves the settings in force first |
| Save to flash | Saves the settings in force in the flash, and leaves where they come from as it was |
| Clear flash | Forgets the settings saved in the flash. If they were in use, the settings come from `RMFE.CFG` again, at once |
| Firmware | The version of the firmware update on the card (`none` if it has none). Installs it, and the unit restarts running it ([firmware.md](firmware.md), "From the SD card") |

Save, Clear and Firmware take two presses: the first arms the row, which then reads "<Save to flash?>",
"<Clear flash?>" or "<Install 1.5.0?>", and the second does it; a long press leaves it.
None of the four can be used while the card is on USB.

The settings are kept in the flash's next-to-last 4 KB, outside the firmware's slots, so they survive putting a new
firmware on the Pico (from the SD card, by the debug probe, `picotool` or a UF2, and installing the partition table).
Versions before 1.5.0 kept them in the last 4 KB, where copying a UF2 onto many Pico 2s in BOOTSEL erases them (the
UF2's first block is a workaround for the chip's erratum E10, and the older chips write it there): on a Pico 2
whose chip skips that block, 1.5.0 reads the settings from there until they are next saved. Only erasing the whole flash loses them. A write
takes the flash from the Pico for a few tens of milliseconds. It is done only between the 480Z's commands, with the
link held off meanwhile, so the 480Z waits rather than losing anything. With no card in at start-up, settings in
use from the flash still apply.

## USB storage

With `usb-storage = yes`, plugging the Pico 2's USB socket into a PC gives the PC the card, as a USB card reader
would: it appears as a drive, to copy images on and off or edit the settings, without taking it out. A PC and the
unit can't both use a card at once (the PC caches what it reads), so while the PC has it:

- both drives are empty: the 480Z sees no disc (`80`), as when the card is out. Anything the 480Z had written goes
  to the card first. Don't plug in a PC while the 480Z is writing;
- the display says "On USB" (on the TFT, "On USB: eject it on the PC to use it"), no image can be chosen, and only
  `usb-storage` can be changed in the settings;
- a light shows the PC using the card, as a drive's light does: on the TFT, "PC reading the card" (green) or "PC
  writing to the card" (orange) under that line; on an OLED, the status line says "On USB: PC reading" or "On
  USB: PC writing". It stays on for a moment after each read or write, so wait for it to go out before pulling
  the lead (and eject first, as with any USB drive).

The unit has the card back when the PC **ejects** it (Eject or Safely Remove; on Linux, the file manager's
eject button, which works without root where `eject` doesn't), when the USB lead comes out, or when `usb-storage` is turned off in the settings. It then
reads the card again as when one is put back: the settings, the ROM and the images. After an eject the PC doesn't
get the card again until it is unplugged and plugged in again, or `usb-storage` is turned off and on again.

Eject before unplugging, as with any USB drive: the PC may not have written everything until then. Turning
`usb-storage` off takes the card from the PC at once, as unplugging it would.

A charger or power bank on the USB socket never asks for the card (it doesn't set the device up as a PC does), so
the unit keeps it. A PC that powers the unit takes it at every start, until ejected; turn `usb-storage` off if the
unit lives on a PC's USB port.

## USB serial: the aux port

The real disc unit has a second serial port, which the 480Z drives through the unit: the IDC's aux port
(`docs/protocol.md`, "The aux port"). RM's Prestel software uses it for the modem on a 480Z with a disc unit
(Telesoftware 3.00's `TERMINAL.BAS`, and RM Microviewdata's Prestel terminal). With `usb-serial = yes` (the
default), the Pico 2's USB socket is a serial port as well as the card reader, and that port is the aux port: a
program on the PC plays whatever would be plugged in. It is there while either `usb-serial` or `usb-storage` is
on; ejecting the card, or turning `usb-storage` off, leaves it. Ejecting on Linux takes the whole USB device off,
the serial port too, so the unit then leaves the bus and joins it again, and the port is back within a few seconds
(the card isn't lent again: as after any eject, that needs the lead out and in again). On Linux the port is a
`/dev/ttyACM` device named "RMFloppyEmulator aux port".

`tools/comms/rmfe_comms.py` (Python 3 with pyserial) plays the device. It is also a package,
`rmfloppyemulator-comms` on PyPI, whose command is `rmfe-comms` (`uv tool install rmfloppyemulator-comms`; it runs
on Windows, macOS and Linux; `tools/comms/README.md`):

```
tools/comms/rmfe_comms.py term                          # your terminal is the device
tools/comms/rmfe_comms.py print                         # a printer: Papyrium, the virtual printer
tools/comms/rmfe_comms.py print printout.txt            # a printer that writes a file
tools/comms/rmfe_comms.py --pace 1200/75 viewdata       # a small Prestel-like service, at Prestel's speeds,
                                                        # with a directory of viewdata services on the net
tools/comms/rmfe_comms.py --pace 1200/75 tcp HOST:PORT  # a modem that has dialled a viewdata service on the net
```

Nothing is sent to the PC while no program has the port open: what the 480Z sends then is lost, as on a line with
nothing at its other end. The port's DCD is the line's carrier: it rises when the 480Z opens the aux port (the
Prestel software's routine starting, or the ROM's set-rate command), and falls once the routine has been left for
10 seconds (the Prestel software leaves it and comes back to save or print a page, which isn't a hang-up).
`viewdata` answers when DCD rises, with its index page. Its page 6 lists viewdata services on the internet
(Telstar, CCl4, Night Owl, The Gongpit, Shades); keying one's number connects to it, and `*90#` (Prestel's
log-off) or the service hanging up comes back to the list. From the 480Z, `*7#` connects to an address keyed in,
`*8#` adds a service to the list and `*9#` removes one; added ones are kept on the PC (`tools/comms/README.md`).
A line-by-line text service such as Shades gets a 40-column screen of its own, with the line being keyed shown on
the bottom row and sent on Return or `_`.
The speeds the 480Z sets are shown on the unit's console; on USB they make no difference, so `--pace` holds the
program to them.

## Writes

Writes go to the image on the card as the 480Z makes them, and are on the card before the 480Z is told they worked.

- **HFE:** the track is re-encoded and written in place.
- **IMG:** the sectors are written in place. The file can only hold its own format (below), so formatting a track
  to another density or sector count, or quad-density FORMAT onto a double-density image (the tracks past 39), fails
  with "not ready" (`80`), as a write to a missing track does.
- **IMD:** in place when it fits. If a sector's record has to change length (a compressed sector given varied data,
  or a track reformatted to a different layout), the whole image is written to `<image>.new` and renamed over the
  old one. That takes about a second, so the new image is written **uncompressed**: every sector stored in full.
  After that, writes go in place, and so does reformatting a track to the layout it already has, as RM's FORMAT
  does. The file grows by about a fifth, and it is still a standard IMD. An image that is only ever read is
  never changed. The old image
  goes only once the new one is complete. If the power fails in the gap between deleting the old and renaming the
  new, the next start finishes the rename; a `.new` left beside an intact image is an unfinished one and is
  deleted. Both are reported on the console.

## Raw images

A `.img` file is a raw sector image of an RM disc, as FlashFloppy serves with an `IMG.CFG`: each sector's data and
nothing else, so its size says which format it is (`src/core/disk_img.h`). Each side is a CP/M disc of its own,
so the file holds all of side 0, then all of side 1. Cylinder 0 is 16 x 128-byte sectors, single density (FM), on
both sides; the other cylinders are 9 x 512-byte sectors, double density (MFM), or 16 x 128 FM on a
single-density disc. Sector IDs run from 1, with head 0 recorded on both sides, as RM's FORMAT writes them.

| Format | Cylinders | One side | Two sides |
|---|---|---|---|
| single density | 40 | 81920 | 163840 |
| double density | 40 | 181760 | 363520 |
| quad density | 80 | 366080 | 732160 |

A file of any other size isn't used (the menu says "not an RM disc's size"). The sectors are placed where RM's
FORMAT puts them, as the file keeps no positions, so protected discs with duplicate sector IDs need IMD or HFE.

For a Gotek with FlashFloppy, the same files work with this `IMG.CFG` (in its root, or `FF/`), which matches them by
size whatever they're called:

```
[::732160]            # quad density, two sides
cyls = 80
heads = 2
file-layout = sequential
h = 0
tracks = 0
  secs = 16
  bps = 128
  mode = fm
tracks = 1-79
  secs = 9
  bps = 512
  mode = mfm
```

For one side, `heads = 1` and the size for one side. For double density, `cyls = 40` and `tracks = 1-39`. For single
density, `cyls = 40` and one set of track settings, `secs = 16`, `bps = 128` and `mode = fm` for every track.

**Blank discs.** Format onto an image already laid out as RM's FORMAT lays it out, made with `(new disc)` in the
menu ("Choosing an image", above) or on a PC with `tools/imd/make_blank.py` (40 or 80 cylinders, one or two sides,
single density with `--single-density`): every track then formats in place. Every sector holds E5, as after
FORMAT, which CP/M reads as an empty directory, so files can be copied onto it without formatting it first. Measured with
drive B, MFM tracks (2026-11-21):

| Image | Format a track | Write a record, then `08` | Read a new track |
|---|---|---|---|
| blank IMD from `make_blank.py` | 0.06 s | 82 + 671 ms the first time (the one rewrite), then as below | 32 ms |
| IMD after its rewrite (uncompressed) | 0.12 s | 81 + 137 ms | 32 ms |
| HFE | 0.29 s | 173 + 188 ms | 124 ms |

An empty IMD, or one in another layout, makes the first format of each missing or different track rewrite the whole
image: a second or more each time. HFE never needs a rewrite, but every write and every track change costs more.
So formatting a disc in another density works, but slowly: RM's FORMAT turning a double-density image into a
single-density one takes about 110 s (a real unit, as MAME emulates it, about 95 s), and into a quad-density one
about 185 s (131 s). For a single- or quad-density disc, make a blank one of that density with `(new disc)`: it
can be used at once, and formatting it goes in place.

Don't take the card out while the 480Z is writing. The card can be taken out and put back while the unit runs. Within about two seconds both drives empty (anything
the 480Z had written that was still in the unit's cache is lost, and the console says so) and the display says "No
SD card"; when a card goes back in, its settings, the ROM and the images are read again as at start-up.

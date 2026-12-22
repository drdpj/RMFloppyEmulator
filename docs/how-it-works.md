# How the software works

An overview for anyone curious about what goes on inside the unit, with no need to read the code. The other
documents have the detail: [quickstart.md](quickstart.md) and [sd-card.md](sd-card.md) for using the unit,
[protocol.md](protocol.md) for the link, [hardware.md](hardware.md) for the wiring, and [coding.md](coding.md) and
[testing.md](testing.md) for how the code is written and checked.

## The idea

The RML 480Z had no disc controller of its own. Its MD1 disk unit was a small computer in its own right: a Z80, a
floppy controller chip, two drives, and a program in ROM (the "IDC" firmware). The 480Z talked to it over a serial
cable. It never saw a floppy disc directly; it sent commands such as "read record 5 of track 12 on drive A" and got
back 128 bytes.

That makes the unit easy to replace. Nothing about spinning discs, heads or magnetic signals crosses the cable,
only a conversation in bytes. RMFloppyEmulator joins in that conversation. A Raspberry Pi Pico 2 sits at the end of
the cable, understands the same commands, and answers them from disc image files on an SD card instead of real
floppies. As far as the 480Z can tell, it is talking to an MD1.

It doesn't emulate the MD1's hardware or run its ROM. It is a new program, written in C, that gives the same answers
the IDC firmware would. Every answer was worked out from the IDC ROM's code and from recordings of the real firmware
running in MAME, the emulator.

## A conversation on the cable

Every exchange starts with the 480Z sending one command byte. To read a record, it goes like this:

```
480Z: 02                      "read a record"
Unit: 00                      "command accepted"
480Z: drive, track, record    which one
Unit: 00                      "those make sense"
Unit: 00                      "read it fine" (or an error code, such as 80 for no disc)
Unit: 128 bytes               the record
480Z: 00                      "got it" (anything else: "send it again")
```

There are about two dozen commands: read and write a record, log in a drive, find out how a disc is formatted,
format a track, read or write a whole sector by its ID, and a few more. `docs/protocol.md` lists every one of them,
with where each fact came from.

The cable is RS-232, so a converter chip turns the 480Z's ±12 V signals into the Pico's 3.3 V. Bytes go at 9600
baud while the two sides say hello, then at 125000 baud, which is how the real unit worked. Four extra wires carry
the handshake. One says "I'm ready for a byte" in each direction, and the 480Z uses another to say "stop, start
again", which resets the unit mid-conversation. The timing of these signals matters: the 480Z can only take a byte
or two at a time, and if the unit sends faster than it can take them, bytes get lost and the 480Z reports a disc
error.

## Starting up the 480Z

When a 480Z boots from disc, its own ROM doesn't know how to run CP/M from the disk unit. The first thing it does is
ask the unit to send it a short program, the **boot block**: about a thousand bytes of Z80 code, which the real unit
kept in its ROM. The 480Z runs that program, and the program then reads CP/M off the disc a record at a time.

The boot block is RM's copyrighted code, so it isn't included in this project. Instead, you put an image of your
own unit's IDC ROM on the SD card. The firmware finds the boot block inside it and sends that, and uses nothing else
from the ROM. A replacement boot block written from scratch is planned, which would make the ROM file optional.

## From commands to disc images

The heart of the firmware is the **command layer**. It reads each command from the 480Z, works out what the IDC
firmware would have done, and answers in the same way, down to the error codes and the order of the bytes.

A few things make this more than looking up a file:

- **Records and sectors.** CP/M thinks in 128-byte records, but a disc holds larger sectors (usually 512 bytes, four
  records each). Like the real unit, the firmware keeps the sectors of a track in memory. A record written by the
  480Z goes into that copy, and the sector goes back to the disc image when all four of its records have been
  written, or when CP/M asks the unit to flush its cache, which it does after writing a file.
- **One track at a time.** When the 480Z asks for something on a track, the whole track is loaded from the image
  into a common picture: its sectors, in the order they pass under the head, each with its ID, its data and any
  error recorded on it. The commands only ever see this picture, so they work the same whatever kind of image the
  track came from.
- **Where the disc is in its turn.** A few copy-protected discs, such as the 4MATION games, have two sectors with the
  same ID on one track. On a real drive, which one you read depends on where the disc happens to be in its turn when
  you ask. The firmware keeps a notional spinning disc for each drive, five turns a second, and finds the sector a
  real drive would have found at that moment. That's what lets the protected games load.

Three kinds of image are understood:

- **IMD** (ImageDisk): a record of each track's sectors and how they were recorded. The commonest format for RM
  discs.
- **HFE**: the raw magnetic signal of each track, as a floppy emulator such as a Gotek would play it. The firmware
  decodes the signal into sectors itself, which is how it reads copy-protected discs captured as HFE.
- **IMG**: just the data, sector after sector, as FlashFloppy uses it.

**Writing safely.** If an IMD write would change the shape of the file, the firmware writes a whole new copy of the
image next to the old one, and only replaces the old one once the new one is complete. A power cut in the middle
of a write leaves the old image whole. HFE and IMG images, and IMD writes that keep the shape of the file, are
changed in place, one track or sector at a time.

## The Pico's two halves

The Pico 2 has two processor cores, and the firmware gives each its own job:

- **Core 0 serves the 480Z.** It handles the cable, the command layer and the SD card. Nothing else is allowed to
  get in its way, because the 480Z gives up if the unit takes too long to answer: about a seventh of a second.
- **Core 1 runs the front panel.** It draws on the display, reads the knob and runs the menu. Drawing a screen can
  take a while, and because it happens on the other core, it can never make the 480Z wait.

They pass messages through a small shared "mailbox". Core 0 posts what's in each drive and what it is doing (so the
display can show a drive's light and the track being read). Core 1 posts the menu's requests ("list this folder",
"put this image in drive B"). The SD card belongs to core 0 alone, so it does those jobs itself, a small step at a
time in the gaps between the 480Z's commands. A step is short enough that a command arriving meanwhile never waits
long. An image only ever changes between commands, never halfway through one. The same goes for the gaps while
the Prestel software holds the aux port (below): it calls the unit every few milliseconds but touches no disc
until it leaves, so the menu and USB storage carry on during a call.

## The front panel

The display is a 2.8" colour TFT or a small OLED, chosen in the settings. The menu itself is written so it doesn't
care which. It produces rows of text, each marked as normal, highlighted, dim or a warning, and the display code draws
them in whatever font and colours suit the screen. The menu shows what each drive holds and its activity, lets you
browse the card, choose, write-protect or make an image with the knob, and has a settings page. On the TFT each drive
also has a picture of its disc, turning while the drive is used, with the head on its track. A setting changed there
takes effect at once and is written back into `RMFE.CFG` on the card, changing only that one line, or into the Pico's
flash when the settings are kept there.

The SD card can be taken out and put back while the unit runs. Core 0 checks every few seconds that the card is
still there, empties the drives if it has gone, and puts the images back when it returns.

## Updating the firmware

The Pico 2's flash holds a partition table with two slots for the firmware. An update from the SD card is checked
whole before anything is written, then goes into the slot that isn't running, a 4 KB sector at a time between the
480Z's commands, each sector read back. Its first sector goes last, so a slot written halfway holds nothing the chip
would start. Then the unit restarts into it. The Pico's boot ROM gives the new firmware 16.7 seconds to confirm that
it started well; if it doesn't, the chip restarts the old one, still in the other slot. Once confirmed, the new one
stays. The settings in the flash are outside both slots ([firmware.md](firmware.md)).

## Lending the card to a PC

With `usb-storage` turned on, plugging the Pico's USB socket into a PC makes the SD card appear there as a drive, so
images can be copied on and off without taking the card out. A PC and the unit can't safely use the card at the
same time, as each would keep its own idea of what's on it. So while the PC has the card, the unit lets go of it
completely and the 480Z sees empty drives. Ejecting the drive on the PC, or unplugging it, gives the card back, and
the unit picks up where it left off.

## The second serial port

The real MD1 had a second serial port, its **aux port**, and the 480Z could use it through the unit: a handful of
commands set its speed, send characters out of it and pass back what comes in. RM's Prestel software is what uses
it. Telesoftware's `TERMINAL.BAS` and RM Microviewdata drive a modem on it, to reach Prestel, British Telecom's
viewdata service, at its 1200 baud in and 75 out.

They don't use the ROM's own commands, though. They send the unit a short Z80 routine of their own, about 500
bytes, and tell the unit to run it; from then on, the 480Z talks to the routine, with commands of its own: open the
line, is there a character, send one, close the line. The real unit's processor ran that code. This unit has no
Z80, so it does what that routine does instead: it recognises the routine by a fingerprint of its bytes when it is
uploaded, and when the 480Z runs it, the firmware answers the routine's commands itself, exactly as the routine
would. Code it doesn't recognise is reported on the console and not run.

**Over USB.** There is no second socket on the unit for the port. The Pico 2's USB socket, already the card reader,
is also a serial port on the PC, and that is the aux port. A program on the PC then plays whatever would have been
plugged in: a modem and the service it dialled, a terminal, or a printer. Two details make it behave like a real
line:

- **The carrier.** A modem tells the computer when a call is connected; here the unit tells the PC when the 480Z
  has opened the line, through the serial port's carrier signal (DCD), so the program on the PC can answer as a
  service would. It drops 10 seconds after the 480Z leaves the routine: the Prestel software leaves it for a moment
  to save or print a page, which isn't a hang-up.
- **Nothing is held back.** What the PC sends while the line is down is thrown away, as it would be on a line
  nobody is listening to. So a 480Z reset in the middle of a call can't leave the PC's program stuck.

**`rmfe-comms`** ([tools/comms/](../tools/comms/)) is that program, for Windows, macOS and Linux. As a viewdata
service, it answers with its own pages when the carrier rises, and connects the 480Z to viewdata services still
running on the internet today, such as Telstar, over telnet. It holds the line to Prestel's speeds, since USB
itself has none, so the 480Z sees pages arrive as fast as Prestel sent them in 1983. Line-by-line services,
such as the old Micronet game Shades, get a screen of their own, word-wrapped to the 480Z's 40 columns, with what
you type shown on the bottom row. As a printer, it hands what the 480Z prints to
[Papyrium](https://github.com/rob-smallshire/papyrium), a virtual dot-matrix printer that turns it into pages.

## Where the code lives

The code is split so that as much of it as possible can be tested on an ordinary PC:

- **`src/core/`** is everything that doesn't touch hardware: the conversation on the cable, the command layer, the
  image formats, the settings file and the menu. It never reads a clock or waits. Time is handed to it as a number,
  so the same inputs always give the same outputs, which is what makes it testable.
- **`src/flux/`** decodes the raw magnetic signal in HFE (and SCP) images into sectors. It's a self-contained library,
  shared with another project.
- **`src/pico/`** is the thin layer that connects the core to the Pico's hardware: the serial port and its handshake
  wires, the SD card, the displays, the knob, USB (the card reader and the aux port's serial port), and the start-up
  code that ties them together.
- **`tools/comms/`** is `rmfe-comms`, the PC's side of the aux port, in Python.

## How we know it's right

The project is checked in four ways (`docs/testing.md`):

1. **Unit tests**: several hundred small tests of the core code, run on a PC and again on the Pico 2 itself. The
   disc-format tests run on real discs, and on synthetic ones built in memory to the same layouts, which can run
   anywhere: GitHub builds the firmware and runs them on every change.
2. **Comparison with the real firmware**: MAME can emulate a 480Z with an MD1 running the genuine IDC ROM. We record
   every byte of real sessions there (booting CP/M, copying files, formatting discs, loading protected games), feed
   the same commands to our command layer, and check that it gives exactly the same bytes back.
3. **Hardware tests**: a PC with a USB serial adapter plays the part of the 480Z on the real cable pins, to check
   the Pico's timing and handshaking. MAME's emulated 480Z can also use the real unit as its disk unit.
4. **A real 480Z**: a checklist of everything a user would do (`docs/acceptance.md`), worked through on the real
   machine before a release.

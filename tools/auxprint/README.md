# AUXPRINT

A CP/M program for the 480Z that prints through the disc unit's aux port, using the IDC ROM's own commands (`12`
sets the rate, `13` sends a stream). With RMFloppyEmulator the aux port is its USB serial port, so with
[`rmfe-comms print`](../comms/) and [Papyrium](https://github.com/rob-smallshire/papyrium) running on the PC, what
the 480Z prints comes out as PNG and PDF pages.

```
A>AUXPRINT              prints a test page (Epson FX-80 codes: emphasised, italic, underlined, expanded, condensed)
A>AUXPRINT LETTER.TXT   prints a text file, up to its ^Z
```

It sends at 9600 baud, 8N2. The rate means nothing over USB, but a real MD1's aux port would need a printer set to
match.

Build it with [sjasmplus](https://github.com/z00m128/sjasmplus), then put `AUXPRINT.COM` on a disc image (with
[cpmtools](http://www.moria.de/~michael/cpmtools/), for example):

```
sjasmplus auxprint.z80
```

## Printing from CP/M itself

CP/M can print through the aux port without AUXPRINT: set its printer to **SERIAL 4**, which is the disc unit's aux
port (`docs/protocol.md`). Then everything that prints through CP/M goes to the PC: `PIP LST:=FILE`, ^P, and
programs such as WordStar. The setting is saved on the system disc, so do it on a copy if you'd rather keep the
original as it is.

1. On the PC, start Papyrium and `rmfe-comms print` (see [`tools/comms`](../comms/)).
2. On the 480Z, run `CONFIG` (version 6.0C on RM's CP/M 2.2F system disc) and answer:

   | On the screen | Type |
   |---|---|
   | the first screen | Return |
   | `Set features on disc in......(A,B) ?` | the drive holding the system disc to change, `A` or `B` |
   | `Select feature (P,S,R), insert (I) ?` | `P` (printer) |
   | `Select device (0 to 6) ?` | `4` (SERIAL 4) |
   | `Select speed (0 to 6) ?` | `6` (9600 baud; any speed works over USB) |
   | `Select feature (P,S,R), insert (I) ?` | `I`: "System features inserted to drive A" (or B) |
   | `Select feature (P,S,R), insert (I) ?` | `Q`, back to CP/M |

3. Boot that disc: with it in drive A, reset the 480Z and press `B`. The setting only takes effect when the system
   is loaded: answering `S` (system in memory) at the first question left the printer on the console when we tried it.
4. Print: `PIP LST:=LETTER.TXT`, or ^P to copy everything on the screen to the printer (^P again to stop).

At boot the unit's console shows "aux port: line open", and `rmfe-comms` "the 480Z has opened the line". To put the
printer back, run `CONFIG` again and choose device `0` (the console) or whichever it was before.

AUXPRINT needs none of this, and works from any disc.

Checked on a real 480Z (ROS 1.2D, IDC 3.1, CP/M 2.2F) on 2026-12-12: the test page and a text file reached
Papyrium byte for byte, and so did `PIP LST:` and ^P with the printer set to SERIAL 4.

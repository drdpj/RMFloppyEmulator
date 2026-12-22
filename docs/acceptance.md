# 480Z acceptance checklist (level 4)

Run this by hand on a real 480Z before a release, and record the result at the bottom. Use **copies** of disk images.
A failed item blocks the release until it is fixed, or the owner explicitly accepts it and records it here.

## Setup

- [x] Firmware git hash and IDC ROM revision (IDC3 or IDC5) recorded (2026-11-24: 998e1f2, IDC3.1; in the results)
- [x] 480Z ROS version (sign-on message) recorded (2026-11-24: "RML 80 Character LINK 480Z V 1.2D")
- [x] Device connected to the SIO/4 port with the production cable; the real MD1 disconnected (2026-12-12: the
      production board, [RMFloppyEmulator-Hardware](https://github.com/drdpj/RMFloppyEmulator-Hardware), on the MD1
      cable. Until 2026-11-24 the runs used a breadboard, two MAX3232 modules on 3V3, and RM's own MD1 lead, with the
      MD1 disconnected)
- [x] SD card set up as `docs/sd-card.md` says: its `RMFE.CFG`, the images in A and B, and the IDC ROM recorded
      (2026-11-24: exFAT. `RMFE.CFG` holds the defaults but `show-commands = yes`, so `fast-baud` 125000 and
      `boot-baud` 62500. `IDC.ROM` is IDC 3.1I. Drive A: RM's CP/M 2.2F system disc. Drive B: the image each test
      names, made with `tools/imd/make_blank.py` and cpmdw, or the 4MATION discs)

## Boot and basic operation

- [x] Power-on order: device first, then 480Z. `B` boots CP/M to `A>` (2026-11-23)
- [x] Power-on order: 480Z first, then device. `B` boots CP/M to `A>` (2026-11-23)
- [x] `X` (boot from another drive) boots from drive B (2026-11-23: `05` with parameter `01`, the drives swapped)
- [x] `DIR` on A:, B:, C: and D: lists the expected files (C: and D: are the second sides of the images in drives A
      and B) (2026-11-23)
- [x] `TYPE` a text file of more than 16 KB (several extents); the contents are correct (2026-11-23: a 24 KB file of
      300 numbered, checksummed lines, two extents, made with cpmdw)

## Writing

- [x] `PIP` a file from A: to B:, then compare the copy with the original using a checksum utility (2026-11-23:
      the whole system disc to a blank image, `PIP B:=A:*.*[V]`, PIP's own verify; same files in `DIR B:`)
- [x] `ERA` a file; the directory updates, and the space is reused by the next write (2026-11-24: a 24 KB file
      erased from a full disc, then a 24 KB PIP copy into its space; read back on a PC byte for byte)
- [x] Fill a disk until "disk full"; the image is still consistent afterwards (2026-11-24: PIP copies until CP/M's
      "DISK WRITE ERROR =B:BIG.TXT". On a PC the filesystem checks clean, every complete copy is identical, and PIP's
      unfinished `.$$$` file is an exact prefix of the original)
- [x] Power off the device during a write. On restart the image is either unchanged or holds the new data (never a
      half-written sector), or the failure mode is documented (2026-11-24: power removed during `PIP B:=A:*.*`.
      On a PC the filesystem checks clean, the finished files are identical, and each of the 107 sectors the 480Z
      changed holds only `E5` and whole records of the files written: no half-written sector. The image holds
      what CP/M had committed, as a real disc would)
- [x] Changes survive a device power cycle, and the image read back on a PC matches (2026-11-24: a 24 KB PIP copy,
      then the unit's power removed and restored; the 480Z read the file back, and so did a PC, byte for byte)
- [x] An image with the FAT read-only attribute (or `write-protect = yes`) gives the 480Z a write-protect error,
      and is unchanged afterwards (2026-11-24: the attribute set on a PC; "Disc write protected"; the image byte
      for byte unchanged)

## Formats and media

- [x] Every disk format we support boots or reads (SD, DD, QD; single and double sided), one image of each
      (2026-11-24, at 125000: single, double and quad density, each one- and two-sided, six images. On each side:
      `DIR`, `STAT`, `TYPE` of a 24 KB file, and a PIP copy with verify, which read back on a PC byte for byte.
      The DD and QD images were made with `tools/imd/make_blank.py` and cpmdw; the SD ones with cpmdw, whose IMDs
      were wrongly MFM and were corrected to FM by hand)
- [x] RM's FORMAT and VERIFY on an IMD and on an HFE in drive B; the formatted image reads back on a PC
      (2026-11-23, at 125000. On a PC: the IMD reads as an empty RM double-density disc in cpmdw; the HFE, decoded
      by `tools/hfedump`, has RM's layout on all 80 tracks, no CRC errors, every sector `E5` but FORMAT's boot
      sector on track 0 of each side)
- [x] A blank disc made with the menu's `(new disc)` takes a PIP copy without FORMAT, and RM's FORMAT on both
      sides (2026-12-18: a QD 80 disc, `BLANK002.IMD`, made on the unit and put in drive B; copies to it worked,
      then FORMAT of both sides)
- [x] Changing disk images while the 480Z is at `A>` behaves as a disk change does (`^C` logs in the new disk, as
      RM's documentation says) (2026-11-23; PIP also wrote to a newly chosen image without a `^C`)
- [x] No image in a drive gives the same error on the 480Z as an empty real drive (2026-11-24: `(eject)`, then
      `DIR B:` gives "Disc Err on B: Select", the usual message for an empty drive)
- [x] RM's IDC diagnostic, DOC 1.0b: its error log (command `09`) counts as the IDC's does (2026-12-14: DOC on the
      system disc in A, write-protected, and a disc in B without sector 4 of cylinder 2 side 0; B's log empty, then
      `1 1 0 0 0` after reading that sector by its ID, `2 2 0 0 0` after reading a record in it, A's `1 0 0 0 0`
      after a write to it, and B's empty again after DOC's Initialise: what the real ROM gives in MAME)

## Settings and USB storage

- [x] A firmware update from the card: the settings' Firmware row installs it, the unit restarts running it, and the
      settings saved in the flash still apply; an update that doesn't confirm itself gives way to the one before
      (2026-12-18, on the bench: `docs/testing.md`, "Firmware updates")

- [x] A long press at home opens the settings; each option's value matches `RMFE.CFG`; a change made with the knob
      is in `RMFE.CFG` afterwards, with the file's comments and other lines as they were (2026-11-26, on the bench
      through the console: `usb-storage = yes` added at the end, the rest unchanged, read back over USB)
- [x] The discs' pictures on the TFT: A's turns through a boot, and stops about a second after; the head follows the
      track (`FORMAT` of B: a sweep from the edge inwards); green reading, orange writing; one PC in their place while
      the card is on USB; gone at once with `show-discs = no` (2026-12-22: the owner reports they look right and work on
      the 480Z)
- [x] An image in A: write-protected from the list (long press, press): `SAVE` gives CP/M's write-protect error at
      once; unprotected the same way (and ^C), `SAVE` works; a file saved just before protecting is there afterwards
      (2026-12-22: the owner reports it works on the 480Z)
- [x] `write-protect` turned on in the settings: `SAVE` to A: gives CP/M's write-protect error at once; turned off,
      it works again (2026-11-26)
- [x] With `usb-storage = yes`, plugging into a PC: the card appears there as a drive, the display says "On USB",
      and `DIR` on the 480Z gives the empty-drive error (2026-11-26: mounted on Linux; on the 480Z, a boot error
      and a disc error on `DIR`)
- [x] An image copied onto the card from the PC, then the card ejected: the unit has the card back within a few
      seconds, and the new image can be chosen and read on the 480Z (2026-11-26)
- [x] The USB lead pulled out without ejecting: the unit has the card back, and it still mounts on a PC afterwards
      (2026-11-26: the display went back to both drives at once, and the card mounted cleanly on the PC again)
- [x] `usb-storage` turned off in the settings while the PC has the card: the PC loses it, the unit has it back,
      and `RMFE.CFG` says `usb-storage = no` (2026-11-26, on the bench: the drive went from the PC, the unit
      re-read the card and put both images back)
- [x] A USB charger on the socket: the unit keeps the card (2026-11-26)
- [x] The display goes dark a minute after the 480Z, the PC and the knob last did anything (TFT backlight off; an
      OLED's panel off), and lights again for a disc access, a PC's access or the knob; the turn that lights it
      changes nothing. `display-off-secs = 255` keeps it lit (2026-12-12, the TFT on the production board, as
      required; from the console, the first key after it went dark only lit it, "UI: display lit")
- [ ] Settings in flash: Save, then "Settings: flash"; a card with a different `RMFE.CFG` (say `fast-baud = 62500`,
      `rotary = full,reverse`) put in: the unit keeps the flash's settings, and the images and IDC ROM come from
      the new card. A knob change is kept in the flash, not that card's `RMFE.CFG`. "Settings: card" takes the
      card's again at once; Clear, then a restart, has the card's
- [ ] The saved settings survive a power cycle and putting a new firmware on (probe or UF2), and a start with no
      card in uses them
- [ ] Save or Clear while the 480Z is busy (a `PIP` copy, say): nothing is lost or reported on the 480Z

## The aux port (USB serial)

- [x] With `usb-serial = yes` and the unit on a PC, the PC has a serial port named "RMFloppyEmulator aux port",
      with `usb-storage` on or off; ejecting the card leaves it (2026-12-11, on the bench: the port came up with
      `usb-storage` off; with it on, the card mounted, then `udisksctl power-off`, Linux's eject: the port was back
      in 2 s and the card wasn't lent again)
- [x] Telesoftware 3.00's `TERMINAL.BAS` (under `BASICSV.COM`, renamed from `BASICSV4.COM`) against
      `tools/comms/rmfe_comms.py --pace 1200/75 viewdata`: the frames show, keys reach the PC, and the console shows
      "aux port: receive 1200 baud, send 75 baud, 7E1". Disc access between frames (saving a frame) still works
      (2026-12-11, first try: frames and keys both ways, ^C leaves TERMINAL; the index page didn't come at the start,
      as the service sent it before the 480Z was there: since then it waits for DCD. 2026-12-12, firmware 1.1.2,
      rmfe-comms (0.2.0's code, run from the repo): the console showed "aux port: receive 1200 baud, send 75 baud, 7E1"
      as TERMINAL started; Ctrl+S saved `99.A` on drive A, the line open throughout, as the save took less than the
      10 s carrier hold; `DIR 99.*` listed it. Microviewdata's jotter also saved a frame, `JOTTER00.FRM`, read
      back on a PC. On a disc with too little room TERMINAL says ">> NO SPACE ON DISC", as it should)
- [x] The index page arrives when TERMINAL starts (DCD up), and again only when TERMINAL is run anew after leaving
      (2026-12-12: DCD up as TERMINAL started, the index page sent; the line closed for over 10 s and opened again,
      and the index page came again)
- [x] Page 6, an online service: its frames show and keys reach it; `*90#` comes back (2026-12-12: Night Owl and
      Telstar, both logged off with `*90#`; the link read 403003 bytes with no parity errors or overruns. Night Owl
      reset the first connection; the next worked)
- [x] RM Microviewdata's Prestel terminal (`DISPLAY.COM`, option 3 of `VIEWDATA.COM`, from drive A) the same way
      (2026-12-12: the index page on opening, then Telstar through the online directory. It needs its database,
      `C:DEMO`, on the second side of the disc in drive A, where RM's disc has it: testing.md section 5)
- [x] A 480Z reset while the Prestel software has the port: the next disc command works (2026-12-12: reset during
      a Telstar call through Microviewdata; the unit ended the link session cleanly and the 480Z booted at once. The
      unit dropped DCD as it should, but rmfe-comms 0.1.0 had blocked writing to the port, which nothing read any
      more, and never saw it: 0.1.1 writes without blocking, and the unit now discards what the PC sends while the
      line is down)

- [x] With the Prestel software holding the port, the knob opens a drive's list at once and changes its image, and
      the call carries on (2026-12-12, the fix for 1.1.3: during a TERMINAL call, drive A's list came within the
      second, A went to another image and back, and the line stayed open. In 1.1.2 the list waited until TERMINAL
      was left)
- [x] Printing: with `rmfe-comms print` and Papyrium on the PC, `tools/auxprint/` (commands `12` and `13`) prints
      its test page and a text file, byte for byte; CP/M's printer set to SERIAL 4 with `CONFIG`, then that disc
      booted: `PIP LST:` and ^P print, and the unit stays on USB with the stream left open (2026-12-12: 824 and 107
      bytes from AUXPRINT, rendered by Papyrium; `PIP LST:=B:HELLO.TXT` and ^P `DIR` with the stream open over a
      minute. Before the fix for that, the unit served no USB in the middle of a command, and the PC dropped it)

## Robustness

- [x] 480Z reset in the middle of a transfer: the next command works, with no device reset needed (2026-11-24: RESET
      during a PIP copy; `B` booted and `DIR` worked at once)
- [x] A long session (copy a whole disk three times) completes without errors or retries (2026-11-24: three
      `PIP B:=A:*.*[V]` copies, `ERA` between, at 125000: no errors, no parity errors on the link, about 500 KB
      written and 1.2 MB read; the last copy read back on a PC, all 25 files identical)
- [x] Software that talks to the drive directly (list any found, for example FORMAT and disk utilities) works
      (2026-11-23: RM's FORMAT and VERIFY; the 4MATION loaders, `0E` sector reads at 125000: Flowers of Crystal
      from the repaired IMD with both sector 08s, Dragon World from its IMD and from the HFE rebuilt from its flux
      capture)

## Results

| Date | Firmware | IDC ROM | ROS | Tester | Result / notes |
|---|---|---|---|---|---|
| 2026-11-22 | 7f6f741 | IDC3.1 | 1.2 | owner | First run, not a full pass. Breadboard: two MAX3232 modules and RM's own lead. At 125000 the ROS's boot block fails ("Disc Error"). With `fast-baud = 62500`: `B` boots CP/M 2.2F to `A>`, and 4MATION's Flowers of Crystal boots |
| 2026-11-23 | 998e1f2 (defaults: `boot-baud` 62500, `fast-baud` 125000) | IDC3.1 | 1.2 | owner | The ROS's boot block at 62500 and everything after it at 125000: `B` boots CP/M 2.2F to `A>`, and `DIR` and `TYPE` run at 125000 (with a test build of the same rule). Modules on 3V3: `PIP B:=A:*.*[V]` to a blank image, no errors; swapping images from the knob at `A>`; FORMAT and VERIFY of drive B (an IMD); 4MATION's Flowers of Crystal and Dragon World boot, Dragon World also from its rebuilt HFE; FORMAT and VERIFY of an HFE in B, and both formatted images read back on a PC; a 24 KB PIP copy read back on a PC byte for byte; `X` boots from B; both power-on orders boot; `TYPE` of a 24 KB file; single, double and quad density, one- and two-sided, read and written (2026-11-24); `DIR` on A:, B:, C: and D:; all at 125000 with no parity errors on the link. The rest of the checklist is still to do |
| 2026-11-24 | 998e1f2 (later commits are docs only; defaults: `boot-baud` 62500, `fast-baud` 125000) | IDC3.1 | 1.2 | owner | Every format (SD, DD, QD; one and two sides), `ERA` and a full disc, write protection, an empty drive, a power cycle and power off during a write, a 480Z reset in mid-transfer, and a long session: all pass, checked on a PC where the card can show it. ROS sign-on "V 1.2D". Every item passes but the production cable, still to come (the breadboard and RM's own lead were used) |
| 2026-11-24 | 30b331c: the boot block paced (defaults: `boot-baud` and `fast-baud` 125000) | IDC3.1 | 1.2D | owner | The ROS's boot block at 125000, two bytes per DTR pulse (1049 bytes, 525 pulses, 0.93 s), then `B` boots CP/M 2.2F to `A>`, all at 125000 with no parity errors (`docs/protocol.md`, "Framing and baud rate"). Unpaced, the same firmware lost a byte at 125000 ("Disc Error") |
| 2026-12-12 | 1.1.2 (v1.1.2) | IDC3.1 | 1.2D | owner | The production board on the MD1 cable. The aux port with the Prestel software: TERMINAL.BAS and Microviewdata against rmfe-comms, frames saved to disc mid-call, the online services, a 480Z reset in a call; the display going dark and lighting again. Every item passes. Found: choosing an image from the knob waited until the Prestel software left its routine; fixed in 1.1.3 (the routine's waits count as idle) and checked here with that build. A slow knob turned out to be its encoder's B contact, cured with contact cleaner |
| 2026-12-12 | 1.1.3 with the stalled-link fix (released as 1.2.0) | IDC3.1 | 1.2D | owner | Printing through the aux port to Papyrium with `rmfe-comms print`: AUXPRINT's test page and a text file, byte for byte; then CP/M's printer set to SERIAL 4 with `CONFIG`: `PIP LST:` and ^P printed, the stream left open over a minute with the unit still on USB. Found: with the stream open, the unit served no USB in the middle of a command, and the PC dropped it; fixed here |
| 2026-12-14 | 1.2.0 with command `09` (released as 1.3.0) | IDC3.1 | 1.2D | owner | RM's IDC diagnostic DOC 1.0b: its error log after a missing sector read by ID and by record, a write to a write-protected disc, and a log-in, the same counts at every step as the real ROM in MAME |
| 2026-12-22 | 1.7.0's code, before the version changed | as before | as before | owner | The two new items, not the whole checklist: the discs' pictures, and write-protecting an image from the list. "Looks good and works on the 480Z" |

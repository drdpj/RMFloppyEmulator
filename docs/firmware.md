# Installing and updating the firmware

Each [release](https://github.com/drdpj/RMFloppyEmulator/releases) has the firmware twice:
`rmfloppyemulator-<version>.uf2`, to copy onto the Pico 2 over USB or onto the SD card, and
`rmfloppyemulator-<version>.elf`, the same for a debugger. It also has `rmfloppyemulator-partitions.uf2`, the
partition table that lets the unit update itself from the SD card (below). `SHA256SUMS` lists their checksums.
Settings are kept on the SD card or in the Pico's flash, and carry over from one version to the next.

## The flash's two slots

The firmware lives in one of two slots in the Pico 2's flash, A and B, set out by a partition table
([`src/pico/partitions.json`](../src/pico/partitions.json)). An update goes into the slot that isn't running, and the
unit then starts it. The new firmware has to confirm that it started well: if it doesn't within 16.7 seconds, the
Pico's boot ROM restarts the old one, which is still in its slot. Once it has confirmed, the old one is gone. The
settings kept in the flash are outside both slots, and stay.

A unit installed before 1.5.0, or flashed through a debugger at the flash's start, has no partition table. It runs
as before, but can't update from the SD card (the console says `FW: no partition table` when it starts) until the
table is installed once, over USB.

## Over USB (BOOTSEL)

Open the case, hold the Pico 2's **BOOTSEL** button while plugging it into a PC, and an `RP2350` drive appears.

- **The first time** (a unit without the partition table): copy `rmfloppyemulator-partitions.uf2` onto the drive.
  The Pico restarts, and the drive appears again; then copy the firmware's `.uf2` onto it. This erases the
  firmware that was there. Settings saved in the flash by 1.4.x may be erased too (see below); `RMFE.CFG` isn't
  touched.
- **After that**, copy only the firmware's `.uf2`. It goes into a free slot.

The unit restarts running the new firmware. The version shows at the right of the display's title bar, and on the
debug console when it starts.

Every UF2 the Pico SDK makes starts with a block for the chip's erratum E10 (RP2350 datasheet, appendix D.2.1),
aimed at the end of the flash. Pico 2s with the original chip (RP2350 A2) write it into the flash's last 4 KB,
erasing them; later chips skip it. 1.4.x kept the settings saved in the flash there, so a BOOTSEL install onto an
A2 loses them. From 1.5.0 they're kept in the 4 KB before, which nothing but the unit itself writes; on a later
chip, 1.5.0 still finds settings 1.4.x saved, until they are next saved.

## From the SD card

With the partition table installed, copy the release's `rmfloppyemulator-<version>.uf2` onto the SD card, in its
root or in `RMFE/`, under the release's name (any name starting `rmfloppyemulator-` and ending `.uf2`). Then, in the
settings menu (a long press), the last row, **Firmware**, shows the version found. Press it, and it asks
`<Install 1.5.0?>`; press again to install it, or long-press to leave it. The unit checks the whole file first, so
a file that is damaged, cut short, or not this unit's firmware is refused, and nothing is changed. Then it writes
it into the other slot (a few seconds) and restarts, as if switched off and on: do it with nothing running on the
480Z, and press ^C there afterwards, as after changing a disc.

If the card has several, the newest is offered. Installing the version already running is refused; an older one
can be installed (to go back), but it is offered only if no newer file is on the card. The row says `none` when
the card has no firmware file, and the menu says `Needs the partition table` on a unit without the slots.

## The debug header

The board's 6-pin `DEBUG` header takes a Raspberry Pi Pico running
[debugprobe](https://github.com/raspberrypi/debugprobe) (`debugprobe_on_pico.uf2`), for flashing and debugging over
SWD, and for the debug console. Wire it pin for pin from the header's labels (the probe's GP numbers, with its
physical pins):

| Header | Probe (Pico) | |
|---|---|---|
| `GND` | GND (pin 3) | |
| `SWDIO` | GP3 (pin 5) | SWD data |
| `SWCLK` | GP2 (pin 4) | SWD clock |
| `RX` | GP4 (pin 6) | console: the probe's UART TX into the Pico 2's GP1 |
| `TX` | GP5 (pin 7) | console: the Pico 2's GP0 into the probe's UART RX |
| `+5V` | VBUS (pin 40) | powers the unit from the probe's USB; the board has its own diode, so wire it straight |

On a unit wired from modules, the same signals are the Pico 2's SWD pins and GP0/GP1 ([hardware.md](hardware.md)).

### The console

The console is 115200 8N1 on the probe's USB serial port. It reports what the unit is doing with the card, the
images and the link. A few keys work it: `k` prints the link's last exchanges, `t` its last 512 bytes with their
times, `s` the unit's statistics, and `+`, `-`, `p` and `l` turn the knob, press it and long-press it. For a
knob that misbehaves, `s` also counts its contact changes and steps, `g` shows its pins, and `G` lists its last 128
contact changes with their timings: a good detent goes `11 10 00 01 11` (or the reverse), and one contact changing
alone means the other isn't making contact.

`i` puts an image in a drive without the menu: it answers `INSERT:`, and takes a line with the drive's letter and the
image's path from the card's root, such as `A games/Dragon World.IMD`, or the letter alone to empty the drive. What you
type isn't shown. `UI: done ok`, or `UI: done failed:` and why, answers it. Escape leaves it. `d` prints the display's
text, and after it what each drive holds, with its folder.

`f` lists a folder of the card the same way: it answers `FOLDER:`, and takes the folder's path, or an empty line for the
card's root. Each line of the answer is `LIST`, then `dir` for a folder, `img` for an image or `pro` for a
write-protected one, then the name. The list is what the menu would show.

### Flashing through the probe

With OpenOCD (the Raspberry Pi fork):

```
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" -c init -c halt \
        -c "program rmfloppyemulator-<version>.elf verify" \
        -c "catch {mww 0x40018008 0x01fffff3; mww 0x400d801c 0; mww 0x400d8000 0x80000000}" -c exit
```

The last line restarts the whole chip through its watchdog. The `.elf` isn't marked try-before-you-buy (only the
`.uf2` is, for BOOTSEL and the card), so it starts at once. Never use OpenOCD's own `reset` on a running Pico 2: it
resets the two cores one at a time and can leave the flash controller stuck ([testing.md](testing.md), "Resetting
the Pico 2"). Programming the `.elf` this way puts the firmware at the flash's start, over the partition table: the unit then
runs without the slots, as before 1.5.0, until the table is installed again (above). The test bench does it with
`tests/pico/install_slots.py` ([testing.md](testing.md), "Firmware updates"). If the Pico 2 is stuck in its boot ROM and programming fails, `openocd -f interface/cmsis-dap.cfg -f
target/rp2350-rescue.cfg -c exit` recovers it; then flash again.

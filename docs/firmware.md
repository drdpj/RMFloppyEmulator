# Installing and updating the firmware

Each [release](https://github.com/drdpj/RMFloppyEmulator/releases) has the firmware twice:
`rmfloppyemulator-<version>.uf2`, to copy onto the Pico 2 over USB, and `rmfloppyemulator-<version>.elf`, the same
for a debugger. `SHA256SUMS` lists their checksums. Settings are kept on the SD card, so they carry over from one
version to the next.

## Over USB (BOOTSEL)

Hold the Pico 2's **BOOTSEL** button while plugging it into a PC, and copy the `.uf2` onto the `RP2350` drive that
appears. It restarts running the new firmware. The version shows at the right of the display's title bar, and on
the debug console when it starts.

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

### Flashing through the probe

With OpenOCD (the Raspberry Pi fork):

```
openocd -f interface/cmsis-dap.cfg -f target/rp2350.cfg -c "adapter speed 5000" -c init -c halt \
        -c "program rmfloppyemulator-<version>.elf verify" \
        -c "catch {mww 0x40018008 0x01fffff3; mww 0x400d801c 0; mww 0x400d8000 0x80000000}" -c exit
```

The last line restarts the whole chip through its watchdog. Never use OpenOCD's own `reset` on a running Pico 2: it
resets the two cores one at a time and can leave the flash controller stuck ([testing.md](testing.md), "Resetting
the Pico 2"). If the Pico 2 is stuck in its boot ROM and programming fails, `openocd -f interface/cmsis-dap.cfg -f
target/rp2350-rescue.cfg -c exit` recovers it; then flash again.

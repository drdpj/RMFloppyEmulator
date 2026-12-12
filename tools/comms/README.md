# rmfloppyemulator-comms

The PC side of the aux port of [RMFloppyEmulator](https://github.com/drdpj/RMFloppyEmulator), a Raspberry Pi
Pico 2 that stands in for the disc unit of a Research Machines 480Z.

The real disc unit has a second serial port, which the 480Z drives through the unit: RM's Prestel software
(Telesoftware 3.00's `TERMINAL.BAS`, RM Microviewdata) uses it for the modem. RMFloppyEmulator carries that port
over its USB socket as a serial port, and `rmfe-comms` plays whatever would be plugged in.

```
uv tool install rmfloppyemulator-comms      # or: pipx install rmfloppyemulator-comms

rmfe-comms --pace 1200/75 viewdata          # a small Prestel-like host, and a gateway to viewdata on the internet
rmfe-comms --pace 1200/75 tcp HOST:PORT     # a modem that has dialled one service
rmfe-comms term                             # your terminal is the device
rmfe-comms print                            # a printer: Papyrium, the virtual printer (below)
rmfe-comms print printout.txt               # a printer that writes a file
```

It runs on Windows, macOS and Linux, with Python 3.9 or later. The port is found by its USB name
("RMFloppyEmulator aux port"); `--port` names another (`COM5`, `/dev/cu.usbmodem1101`, `/dev/ttyACM0`, or any
pyserial URL, such as `socket://host:port`). `--pace 1200/75` holds the line to Prestel's speeds (the 480Z
receives at 1200 baud and sends at 75). In `term`, Ctrl-] quits.

## viewdata

`viewdata` answers when the 480Z opens the line (the Prestel software starting), with its index page. On the 480Z,
as on Prestel: a number on an index page goes to that choice, `*page#` to a page, `#` to the next one and `*#`
back.

Page 6 lists viewdata services on the internet; keying a number connects to it, and `*90#` (Prestel's log-off) or
the service hanging up comes back. From the 480Z, `*7#` connects to an address you key (`host` or `host:port`),
`*8#` adds a service to the list and `*9#` removes one you added.

Added services are kept in `rmfe-comms/services.json` in your config folder (`~/.config` on Linux and macOS,
`%APPDATA%` on Windows), or the file `--services` or `$RMFE_COMMS_SERVICES` names: a JSON list of
`{"name", "host", "port", "about", "kind"}`, where `kind` is `viewdata` or `text`.

A service is viewdata (its frames go straight to the 480Z) or text: a line-by-line service such as Shades, the
Micronet game. A text service gets a screen of its own on the 480Z: a title bar, its text wrapped to 40 columns
and started again from the top when the screen is full, and a line at the bottom where what you key shows as you
key it (with backspace), sent on Return or `_` (the viewdata `#`). `*90` and Return leaves it.

## print

`print` makes the PC the printer, through [Papyrium](https://github.com/rob-smallshire/papyrium), a virtual
dot-matrix printer (an Epson FX-80, by default, among others) that turns what it is sent into PNG and PDF pages.
Start it, then `rmfe-comms print`:

```
uvx papyrium serve                          # on this computer: found at localhost:9100
uvx papyrium serve --advertise              # or anywhere on the network: found by its advertisement (mDNS)
rmfe-comms print                            # prints on it
rmfe-comms print --to HOST[:PORT]           # prints on the one at HOST (port 9100 by default)
```

On the 480Z, CP/M prints through the disc unit once the system disc's printer is set to SERIAL 4 with `CONFIG`
(then boot it): `PIP LST:=FILE`, ^P, and any program that prints through CP/M. The steps are in
[`tools/auxprint`](https://github.com/drdpj/RMFloppyEmulator/tree/main/tools/auxprint#printing-from-cpm-itself),
whose AUXPRINT prints without them.

Papyrium is found by its advertisement, else on this computer; `--to` names one, or any printer that takes raw
bytes on TCP, as a port-9100 network printer does. What the 480Z prints goes as it was sent, every byte. The
connection is made when there is something to print and let go once printing has stopped for 10 seconds, since
Papyrium reads one connection at a time; Papyrium ends a job after 5 seconds without bytes. If the printer can't
be reached, what is printed waits, and goes when it can be (it is lost if `rmfe-comms` is stopped first; it says
how much).

Papyrium can also read a serial port itself (`papyrium serve -t serial -T device=...`), but it then shows the
sender it is busy by dropping DTR, and the unit takes a dropped DTR as the port being closed, and throws away what
the 480Z prints. `-T busy=none` should avoid that (not tried); `rmfe-comms` also finds the port by its name and waits for it when
the unit is unplugged or reset.

## Licence

GPL-3.0-or-later. Copyright (C) 2026 Daniel Jameson.

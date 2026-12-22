# 480Z ↔ disk unit serial protocol

Working notes on the link between the RML 480Z and its serial disk unit. The unit's controller is an "IDC" board; MAME
calls the unit **MQ2**. Status (2026-11-21): every command the 480Z's software has been seen to use is decoded and
implemented, and matches MAME byte for byte; what is still open is at the end.

Each fact is tagged with its source:

- **[trace]**: observed in a MAME run (see [Tracing with MAME](#tracing-with-mame)).
- **[IDC3 xxxx]**: read from the IDC3 ROM disassembly at that address.
- **[MAME]**: stated in MAME's `src/mame/rm/rm_mq2.cpp`.
- **[sch]**: from the 480Z main board schematic, D10829 sheet 6 (`background-docs/10829-6.png`).
- **[IDC sch]**: from the IDC's circuit diagram, D12794 sheet 2 ("CPU, serial interface & clocks"), page 95 of the
  480Z service manual (`background-docs/RM_480Z_Service_Manual-PN13821B_text.pdf`). The IDC is the MD1's board.
  Sheet 3 ("Memory, wait state & internal decode") is page 97, sheet 4 ("Disk drive interface") page 99.
- **[MOTOR xxxx]**, **[IDC4FT xxxx]**: RM's test programs, at that address as CP/M loads them (from 0100);
  **[routine Exxx]**: in the code they upload to the unit ("RM's test programs").

Anything without a tag is inference and should be confirmed.

## Hardware in the disk unit

| Item | Detail |
|---|---|
| CPU | Z80 @ 4 MHz (8 MHz crystal ÷ 2) [MAME] |
| ROM | 8 KB at 0000–1FFF: `IDC3-1I.ROM` (IDC 3.1, CRC 39e2cdf0: the double-drive units' ROM, and the one MAME's MQ2 uses) or `IDC5-1J.ROM` (IDC 5.1, CRC d2ac27e2: the single-drive units', owner 2026-11-21) |
| RAM | 2 KB at E000, mirrored up to FFFF; the firmware addresses it as FExx/FFxx [MAME]. Link LK10 takes a 2 KB 6116 or an 8 KB 6264 [IDC sch sheet 3, "LK10 link pins 1 & 2 for 2K, pins 2 & 3 for 8K"]; with 8 KB, E000–FFFF would all be distinct. Which units had which isn't known; we mirror 2 KB |
| SIO | Z80 SIO, ports E4–E7: E4/E5 = channel A data/control, E6/E7 = channel B data/control. **Channel B is the 480Z link.** [IDC3 0a1f, 0a56] |
| CTC | Ports E0–E3. Channel 0 is clocked at 2 MHz and generates the channel B baud clock [MAME, IDC3 0116] |
| FDC | WD1793 at ports 00–03, for 5.25" SD/DD/QD and 8" SD/DD drives [MAME; "8-inch drives"] |
| Drive control | Port 0E = drive select / side / motor; port 0D = 8" select (bit 0), density (bit 1), write precompensation (bit 2) [IDC sch sheet 3, IC34]; port 04 = drive status; port 07 = FDC sync (WAIT until DRQ/INTRQ) [MAME] |

Channel A is a second serial port. The ROM contains a monitor/debugger ("Start", "End", "Baud code (0-7)", "Trace to",
and a register dump) which probably runs on it. Command `15` passes channel A bytes through to the 480Z [IDC3 0e5f].

## Physical layer

On the 480Z this is the **SIO/4 port**, Z80 SIO channel B, which uses true RS-232 levels through 75188 drivers and
75189 receivers [sch]. Its DIN connector J5:

| J5 pin | Signal (480Z side) | Direction | Disk-unit signal [MAME, IDC sch] | IDC J1 pin [IDC sch] | MD1 socket pin |
|---|---|---|---|---|---|
| 1 | RTS | out | → DCD (also triggers the unit's **NMI**) | 6 | 5 |
| 2 | DTR | out | → CTS | 5 | 7 |
| 3 | TxD | out | → RxD | 3 | 8 |
| 4 | Signal earth | | GND | 2 or 10 (frame ground; not shown which) | 4 |
| 5 | CTS | in | ← DTR | 7 | 1 |
| 6 | n/c | | | | 6 |
| 7 | DCD | in | ← RTS | 8 | 2 |
| 8 | RxD | in | ← TxD | 1 | 3 |

**The unit's side** [IDC sch]: the IDC's SIO channel B goes through 75188 drivers and 75189 receivers to J1, a header
on the IDC board: TxDB on 1, RTSB on 8 and DTRB on 7 out; RxDB on 3, CTSB on 5, DCDB on 6 and SYNCB (labelled DSRB)
on 4 in. The inputs have 4K7 pull-ups on the line side, so an unconnected one reads asserted. DCDB also drives
`IRESET-`, the Z80's NMI (pin 17), through an open-collector inverter (IC8) and link LK3: the NMI on the 480Z's RTS
is in the hardware, as MAME has it. J1 also carries channel A (9, 11–16) and frame ground (2 and 10, each through
0.47 Ω). The firmware doesn't use DSRB.

**The MD1's socket** is reached from J1 by a loom inside the unit, which isn't on the drawing. RM's lead is a
symmetric null modem (1–5, 2–7, 3–8, 4–4; `docs/hardware.md`), so the socket's pin numbers have the 480Z's
directions (outputs on 1–3, inputs on 5, 7 and 8) but **not its signal names**: socket pin 1 is the IDC's DTR and
pin 5 its DCD, not RTS and CTS. The socket column is inferred from the lead and the real 480Z runs (the 480Z's RTS,
on socket pin 5, resets the unit; its DTR, on pin 7, paces the boot block, 525 pulses counted, 2026-11-24), not
measured inside an MD1. MAME's pairing (RTS ↔ DCD, DTR ↔ CTS) looks odd beside a standard null modem, but it is
right.

**For the Pico:** these are ±12 V RS-232 levels: the 480Z's 75188s would drive about ±12 V into the Pico's 3.3 V
pins. So the unit needs transceivers of its own, as the MD1 had. All four handshake lines are used: the unit drives
TxD, DTR(→CTS) and RTS(→DCD), and receives RxD, CTS(←DTR) and DCD(←RTS), 3 out and 3 in. That is two MAX3232
modules powered at 3.3 V (or one MAX3243); the wiring is in `docs/hardware.md`.

## Framing and baud rate

- **8 data bits, even parity, 1 stop bit**, ×16 clock (SIO WR4 = `47`) [IDC3 0123].
- **9600 baud** is the rest state. CTC0 runs in counter mode with time constant `0D`: 2 MHz / 13 / 16 = 9615 baud,
  which is +0.16% fast [IDC3 0116, trace].
- **125000 baud** is the fast state, with CTC0 time constant `01`: 2 MHz / 16 = 125000 exactly [IDC3 0b1d, trace].
- **The 480Z takes the fast rate from the unit.** The third byte of the reply to `00` (`5A 00 01`) is the time
  constant the 480Z loads into its own CTC0. The ROS reads `5A`, then `00`, then puts the third byte in H and `47`
  (CTC control: counter mode, time constant follows) in L, and writes both to port 20 [480Z ROS 1.2 1f04-1f17 ->
  3cae; ROS 2.2 3f04-3f17 -> 7cae]. Any other first or second byte is "Disc Error". So `02` gives 2 MHz / 16 / 2 =
  62500, and so on; nothing between 62500 and 125000 can be had. The boot code and the CP/M BIOS honour it too, and
  so do the 4MATION loaders, which talk to the drive themselves (on the real 480Z, ROS 1.2: Flowers of Crystal at
  62500 on 2026-11-22; Flowers of Crystal and Dragon World, from IMD and from Dragon World's rebuilt HFE, at 125000
  on 2026-11-23). The unit offers 62500 as `fast-baud` (`docs/sd-card.md`); it isn't the IDC's behaviour.
- **The ROS's SIO runs at 8N2 while it loads the boot block.** Its channel B set-up is `18 14 4C 13 E1 15 EA 12 10
  11 1E`: WR4 `4C` is ×16, no parity, 2 stop bits [480Z ROS 1.2 1cb5, ROS 2.2 3cb5]. So the ROS's `00` and `FF`
  reach an 8E1 receiver with a stop bit where the parity bit should be, and both have even parity: the unit sees a
  parity error on each, every time (seen in MAME and on the real 480Z). The boot code then sets the SIO to 8E1, and
  the `00`s of the boot code and the CP/M BIOS arrive clean. The ROS's receive interrupt stores every byte into an
  8-byte ring without looking at errors, dropping DTR at each; its byte routine raises DTR again when the ring is
  empty [ROS 1.2 157e-159e, 07b5-07dd].
- **On a real 480Z the ROS lost a byte of the boot block at 125000 until the unit paced it** (ROS 1.2D; found
  2026-11-24). Unpaced, the unit started a byte whenever DTR was up. Just after `FF`, the ROS's receive interrupt,
  which drops DTR, ran 388 us late, so five bytes went before DTR dropped. The SIO holds three plus the one it is
  assembling, so the fourth overran and was lost. The ROS waited for it with DTR up, then timed out ("Disc Error").
  The rest of the block went two bytes per pulse. Delaying the first byte 73 us, as the IDC does, booted, but the fourth
  byte only just made it, and later in that block the interrupt ran 227 us late (three bytes); at 62500 a byte takes
  twice as long, so the same delays fit. So the unit now sends the boot block **paced**, at most two bytes per DTR
  pulse, and boots at 125000 (`core/link.h`, `link_set_paced`; "Flow control"). Everything after the boot block always
  worked at 125000: the boot code and the CP/M BIOS hold DTR up through a record. Measured with a trace of the
  480Z's DTR edges and the unit's byte starts, taken by the unit itself. Ruled out before: the transceivers (V−,
  3V3 and 5 V), the edges at the 480Z's socket (rise 0.76 us, fall 1.2 us, a lone bit within 0.5 us of its 8 us),
  10 us of idle between bytes, and an 8N2 boot block. `boot-baud` (`docs/sd-card.md`) is now 125000 by default;
  62500 is kept as a fallback.
- **The boot block is checked.** The ROS adds every byte after `FF` (load addresses, counts and data) into a 16-bit
  sum and compares it with the two bytes at the end; a mismatch, or no byte for about 144 ms (256 polls), is
  "Disc Error" [480Z ROS 1.2 1f1e-1f4c, 078e; "Open questions", "The 480Z side"].
- The framing stays 8E1 at both speeds. Only the CTC divider changes [IDC3; the no-parity 2-stop table at 012D is used
  only by command `12`, for channel A].
- Parity is checked. When receiving a 128-byte block, a parity error makes the unit ask for a resend
  [IDC3 0f67–0f6f].

## Flow control

- **Unit → 480Z (unit DTR, read by the 480Z as CTS):** the unit raises DTR only while it is polling for a received
  byte. Each time it finds the receive buffer empty, it pulses DTR on and then off again (WR5 `EA` → `6A`) [IDC3 0a36].
  It works as "clear to send one byte". The 480Z must not send unless the unit is asking.
- **480Z → unit (480Z RTS, read by the unit as DCD and NMI):** the 480Z raises RTS before starting a new exchange.
  This NMIs the unit, which jumps to 0066, resets the stack, sets the SIO and CTC back to **9600 baud**, and re-enters
  the command loop [IDC3 0066, MAME, IDC sch]. Every exchange therefore starts at 9600 and renegotiates to 125000.
  - MAME suppresses this NMI for roughly the first 50 ms after power-up.
- **Auto enables:** the IDC sets channel B's WR3 to `E1`: receive 8 bits, receiver on, **auto enables** on. Its SIO
  set-up table is `18 18 14 47 15 EA 11 00 13 E1` [IDC3 0123–012c]. So the SIO transmits only while its CTS (the
  480Z's DTR) is asserted, and receives only while its DCD (the 480Z's RTS) is asserted (Z80 SIO manual, WR3 D5).
  WR5 `EA` also holds the IDC's RTS (the 480Z's DCD) asserted.
- **What the 480Z does with its lines** [MAME, the 480Z's ROS and CP/M with the real unit through `rmfe_link`,
  2026-11-21; `docs/testing.md` section 4, "MAME in the loop"]:
  - **RTS** rests asserted. The reset is a deassert pulse of 10–11 us; the unit resets as it is asserted again
    (the Pico on that edge; MAME's `rm_mq2` NMIs on the first edge). The ROS sends its `00` about 1.7 ms later.
  - **DTR** paces the unit. During the boot block (`FF`), the ROS takes two bytes, then drops DTR for about 1.3 ms
    (the IDC's own trace shows the same gaps); during records it stays up. The IDC's auto enables stop it
    within the character it is sending. In MAME, the 480Z still boots if the unit sends up to two more bytes
    after DTR drops, and fails with three: its SIO's 3-byte receive FIFO overruns and the ROS reports
    "Disc Error". The Pico now sends no more than the IDC (2026-11-22): it starts a byte only with its transmitter
    idle and DTR asserted (`src/pico/link_uart.c`); before, it could send one more, the byte waiting in its FIFO.
    The real ROS's receive interrupt drops DTR at each byte and reads into an 8-byte ring, and its byte routine
    raises DTR again only when the ring is empty [480Z ROS 2.2 357e-359e, 07b5-07dd]. A unit that sees DTR only a millisecond late (through
    USB) sends about 11, and fails.
  - **The ROS's interrupt can be late** (real 480Z, ROS 1.2D, 125000, 2026-11-24. Its channel B vectors, copied
    from ROM 0756 to FC00 with I = FC, send a received byte and a special receive condition (FC14 and FC16) both
    to 1582, so errors aren't looked at). DTR normally drops 114 us after
    the start of the pulse's first byte, during the second. Just after `FF` it dropped 386-388 us after it, in every
    run; once, at byte 92, 227 us. A unit that starts a byte whenever DTR is up sends five after `FF`, and the
    fourth overruns the SIO ("Framing and baud rate"). So the unit paces the boot block: after two bytes it waits
    for DTR to drop (counted by an edge interrupt, as a drop can last only 37 us) and rise again, or for 2 ms if
    it never drops, for a 480Z that holds DTR up [`src/pico/link_uart.c`]. Each DTR pulse then gets two bytes,
    and the boot block takes 0.92 s, as the ROS's pace sets it. The IDC isn't paced. It gets by because it starts
    its first byte about 73 us after `FF` and leaves 2-9 us between bytes.
  - **Timeouts:** only the ROS has one, while it loads the boot block: about 144 ms for each byte (144.2 ms on
    ROS 1.2D, 144–145 ms on ROS 2.2B, in MAME), after which it pulses RTS and shows "Disc Error". Once the boot
    block is in, its disc driver waits for each byte without limit, so the 480Z tolerates any delay in a command's
    answer ("Open questions", "The 480Z side"). The real unit through USB answers in 0.9 ms median, 5.8 ms at
    worst (MAME's time), well inside the boot's 144 ms.
  - **A slow unit** (`run_mame_linked.py --save-delay`, every save on the card made slower, 2026-11-21): the 480Z
    waited 4.15 s for FORMAT's `0C` and 2 s for CP/M's writes, with no reset beyond the ones MAME's own unit gets.
    That fits the boot block's driver having no timeout (above), so a card that takes a few seconds to rewrite an
    image is tolerated.
  - Through the link the 480Z sent two bytes with bad parity: its first `00` after power-up and its first `FF`
    after going fast, each the first byte after it reprograms its baud rate (it may be MAME's emulation; the
    IDC takes a command byte whatever its parity, so either way it does no harm).
- **The unit receives through the UART's 32-byte FIFO only** (`src/pico/link_uart.c`), 2.6 ms at 125000. Its CTS
  is down while it works on the card, but **the real 480Z doesn't wait for it**: it sends a write's 128-byte record
  straight after the unit accepts the parameters (real 480Z, ROS 1.2D, through the bench's lead and transceivers,
  2026-11-28, issue #1). The unit once loaded the next track there, for 12.6 ms with CTS down, and the 480Z sent
  the record meanwhile; 32 bytes reached the FIFO, the other 96 were lost, and both sides hung. So the unit never
  works on the card between an answer and data the 480Z sends without waiting for another byte: a write takes its
  record first (`idc_cmd_write`). Elsewhere the 480Z waits for a byte from the unit before it sends, and that byte
  comes after the card work. Why CTS doesn't hold it off is open: the boot block's driver sets the 480Z's SIO to
  auto enables (WR3 `E1`, from its table at FB66), which should ("Open questions", "The 480Z side"). A test script
  playing the 480Z still waits for CTS (`tests/hil/run_mame_linked.py`, `send_paced`), as MAME's 480Z does.

## Command layer

The unit idles in a loop at 0A7C. It reads one command byte `c` and dispatches on `c − FE` (mod 256), so the valid
commands are **`FE`, `FF`, and `00`–`17`**. The jump table is at 0AC2, with 26 entries [IDC3 0a93–0ab9]. Before
dispatching, the unit calls a RAM hook at FE80, which defaults to `RET`. Code downloaded later can use the hook to
intercept commands [IDC3 0055, 0a97].

- For commands **`01` and above**, the unit immediately sends one **command-accept byte**: the sticky error at FEA3,
  normally `00` [IDC3 0aa6, trace].
- An unknown command makes the unit send `40` and return to idle [IDC3 0a77].

### Status / error bytes

| Byte | Meaning | Source |
|---|---|---|
| `00` | OK | trace |
| `20` | Bad parameter (address < E000, track or sector out of range, …) | IDC3 0ecb, 0edd |
| `40` | Unknown command | IDC3 0a77 |
| `80` | Drive not ready / no disk (seen on a read with no disk inserted) | trace, IDC3 0ec7 |
| `02` | Verify failed: read-back after a write differed (`04`, `10`) | IDC3 11a1, 02f0 |
| `10` | Checksum error on an upload (`0A`) | IDC3 0ce5 |
| other | Raw WD1793 status bits (masked with `9C` on reads, `FC` on writes): `80` not ready, `40` write protect, `10` record not found, `08` CRC error, `04` lost data | IDC3 02c3, 0314; WD1793 data sheet |
| `Fn` | OK after `n` retries (n capped at 15) | IDC3 0eb0 |
| `+01` | Bit 0 is added to an error **writing the cache back**: on `08`, or when a read or write has to free a buffer. The IDC marks the buffer clean even so, and the change is lost. A write-protected disc answers `41` to `08` | IDC3 109f, 1088, 1198; trace (write_protect scenario) |

### Command table

| Cmd | Handler | Meaning | Used by CP/M? | Confidence |
|---|---|---|---|---|
| `FE` | 1393 | Enters the IDC's built-in debug monitor (register save area at FF42–FF59, prints a screen-control string, then a command loop; strings at 17FB–1A6C: "Start", "End", "Baud code (0-7)", "Trace to"). Probably on the aux port. Not needed by the 480Z | no | IDC3 |
| `FF` | 0AF6 | **Send boot block.** The unit streams 0x419 (1049) bytes from ROM 1B2A–1F42 (length word at 1B28). No accept byte | boot | trace + IDC3 |
| `00` | 0B07 | **Go fast.** Reply `5A 00 01`, wait for the transmitter to empty, switch to 125000 baud | every exchange | trace + IDC3 |
| `01` | 0B22 | **Log in a drive.** Parameter: drive byte. The unit recalibrates (steps in ×6, then restores) and detects the drive type. Replies: parameter status, then result | boot | trace + IDC3 |
| `02` | 0B2F | **Read 128-byte record** (below) | yes | trace + IDC3 |
| `03` | 0B3D | **Write 128-byte record** into the 512-byte sector cache. No verify. The record that completes a buffer's four sends the sector to the disc at once, and that write's status is this command's result (plain, no bit 0) [IDC3 10a6–10b2 → 1170] | SYSGEN, FASTCOPY | trace + IDC3 |
| `04` | 0B56 | **Write 128-byte record with verify.** As `03`, but the buffer is flagged (IX+6 = FF): when it is written to disk, the sector is read back and compared, giving status `02` on a mismatch [IDC3 10a2, 1178–11a1]. Completing a buffer writes it at once, as for `03`: a SAVE to a sector missing from the disc answers `00` to three records and `10` to the fourth [trace] | yes, all writes | trace + IDC3 |
| `05` | 0B6F | **Reset/configure.** Parameter byte `p` (drive-swapped by 0F77). High nibble ≠ F: retry count = nibble + 1 (FE9D). Low nibble bit 3 clear: reset the drive-mapping table FEA4–FEAB to identity, then swap logical drives 0/1 with `n`/`n+1` (n = low nibble; this is how `X` boots another drive). Bit 3 set: keep the mapping. Re-initialises the drive tables (0F86). Replies `00` | boot (`00`, `08`, `AF`) | trace + IDC3 |
| `06` | 0BB5 | **Probe disk format.** Parameter: drive byte. Reads address marks on track max(IY+7 & FE, 4), trying both densities. Replies: parameter status; then, once an ID has been read, the status again [IDC3 0c52] and a **format byte**: bits 0–1 = (IY+1)&3 (bit 0 8-inch, bit 1 MFM), bit 2 = side flag (FE91 bit 6), bit 3 = (IY+1) bit 4; an 8-inch drive gets bits 0–1 only ("8-inch drives"). Seen: `00 00 0A`. If no ID can be read, one byte instead: the error status \| type bits [IDC3 0bf9] | boot | trace + IDC3 |
| `07` | 0C7C | Set the retry count: parameter `n` < 10h (else `20`), FE9D = n + 1 | not seen | IDC3 |
| `08` | 0C8C | **Flush the write cache.** Parameter: drive byte. Bit 3 set: flush the dirty buffers of **all** drives (FE9E = FF skips the per-drive check at 1067). Clear: flush only this drive's. Replies: parameter status, then the result once the physical writes (and verifies) are done; an error has bit 0 added (`41` for a write-protected disc) | yes, after writes (`20`) | trace + IDC3 |
| `09` | 0CA3 | **Read the error log.** Parameter: drive byte; after the parity swap, `AND 1F` must be below 8 (else `20`). Replies: status, then 7 bytes, the counters of that logical drive (through the drive map) [IDC3 0ca3, 0527]: total errors (2 bytes, low first), seek/record-not-found errors (WD1793 status bit 4), CRC errors (bit 3), verify errors (bit 1), then retries used on operations that succeeded (2 bytes) [IDC3 0814–0832, 07f5–0811]. A failed physical operation (after its retries, where it has them) adds 1 to the total and to the counter for each of those bits; `80` or `40` add to the total only. They are counted by record I/O and cache write-back (07aa), `0E`, `0F`/`10`, `0C`/`0D`, and a failed `06`. `01` clears both sides of the drive it logs in [IDC3 0210], `05` with bit 3 clear clears every drive [IDC3 0b8d, FEAD–FF2C]. DOC 1.0b's "Error log" shows them as Total, Seek, CRC, Verify, Retries [DOC 0b6a, MAME 2026-12-14: `<09 >00 <00 >00 00 00 00 00 00 00 00`]. Implemented (`src/core/idc.c`; what we count: "Implementation status") | DOC | IDC3, trace |
| `0A` | 0CC0 | **Upload to unit RAM.** Address and length (2 bytes each, low byte first), then status `00` or `20`. On `20` (address below E000, or address + length past FFFF) one more byte follows, from `A`: `20` on overflow, otherwise the length's high byte, and the command ends. On `00`: the data, then a 16-bit check, where the data's byte sum plus the check must be 0 mod 65536; reply `00`, or `10` if not [IDC3 0cc0, 0ef6, 0ee3, 0e78]. The 2 KB RAM is mirrored through E000–FFFF. Implemented exactly (`src/core/idc.c`) | not seen | IDC3 |
| `0B` | 0CF0 | **Execute code in unit RAM.** Address (2 bytes, low byte first). Below E000 the IDC returns to its idle loop with no reply. Otherwise it replies `00`, `CALL`s the address, and sends whatever the code leaves in `A` [IDC3 0cf0, 0ce7]. **Our device can't run Z80 code** (see "Implementation decision"): it replies `00`; RM's Prestel modem routine and the code of RM's test programs MOTOR and IDC4FT ("RM's test programs"), recognised by their fingerprints, are then done in C; anything else is reported on the console (address only; saving the 2 KB RAM to the card is still to do) and gets `40` as the result | Prestel software, MOTOR, IDC4FT | IDC3 |
| `0C` | 0D01 | **Format track.** Drive, track, `n` (must equal the format's sector count, else `20`), then `n` bytes into E400: the sector numbers in the order they are laid on the track (the interleave). Builds the track and writes it with FDC Write Track (`F4`) [IDC3 0317, 0363–03b7]; then re-initialises the drive tables | FORMAT, FASTCOPY | IDC3 |
| `0D` | 0D35 | **Verify track.** The same parameters as `0C` (drive, track, `n`, `n` sector numbers). Reads each listed sector in turn and stops at the first error [IDC3 04e8–0507] | FORMAT | IDC3 |
| `0E` | 0D6B | **Read a physical sector by its ID.** Drive/flags, track, **sector ID** (the ID as recorded, any value, not a record number). Reads that one sector (FDC Read Sector `80`) [IDC3 02a1], then sends the result, `n` (= 128-byte blocks in the sector: `04` for 512 bytes) and `n` × (128 bytes + ack). Seen: `<0E >00 <20 01 05 >00 >00 04 [4 × (128 <00)]`. This is how software reaches non-standard sector IDs | 4MATION games, VERIFY, FASTCOPY, SYSGEN | trace + IDC3 |
| `0F` | 0D9D | **Write a physical sector by its ID.** Drive/flags, track, sector ID. The unit sends `n` (blocks), receives `n` × 128 (with parity ack/retry), writes the sector (FDC Write Sector `A0`) [IDC3 02f2], then sends the result | FORMAT, FASTCOPY | IDC3 |
| `10` | 0D99 | **Write a physical sector by its ID, with verify.** As `0F`, then reads the sector back and compares it byte for byte [IDC3 02c6–02f1]; a mismatch sets bit 1 of the result | not seen | IDC3 |
| `11` | 0D66 | Version: replies `31` (`'1'`) | not seen | IDC3 |
| `12` | 0DCF | Aux port: set the baud rate. Parameter: code 0–7 (else `20` and nothing set [IDC3 0edd]); otherwise `00` [0ea4]. CTC1/CTC2 from the table at 0DF6, both the same: 110, 300, 600, 1200, 2400, 4800, 9600, 75 baud. SIO A set to 8N2 (WR4 `4C`, WR3 `E1`, WR5 `EA` [IDC3 012d]) | not seen | IDC3 |
| `13` | 0E06 | Aux port: transmit stream. Every byte the 480Z sends goes out on channel A, except that `10 xx` sends `xx` as it is (so `10` and `16` can be sent) and `16` finishes (reply `00`). While it waits for the 480Z, a character arriving on channel A makes it drop channel A's DTR, to hold the sender off [IDC3 0e0e, 0e6f] | not seen | IDC3 |
| `14` | 0E42 | Aux port: receive status. Replies `00`, or `FF` if a character is waiting; with none, raises channel A's DTR [IDC3 0e51] | not seen | IDC3 |
| `15` | 0E5F | Aux port: wait for a received character (DTR raised while it waits, dropped when one comes) and pass it to the 480Z. Only an NMI ends the wait | not seen | IDC3 |
| `16` | 0A7C | No-op; back to idle | not seen | IDC3 |
| `17` | 0E37 | Aux port: transmitter status. Replies `00`, or `FF` if ready | not seen | IDC3 |

**Commands seen so far:** CP/M uses `00`, `FF`, `01`, `02`, `04`, `05`, `06` and `08`. The 4MATION games add `0E`
and `0D`. RM's FORMAT 4.0E (formatting drive B double-sided, double density, in MAME, 2026-11-20) uses `06` to probe
the disc (it replied `0E` for a quad-density disc and `0A` for double density), then `0C` and `0D` once per track and
side (80 each), and `0F` to write cylinder 0 sector 01 on each side:

```
<0C >00 <01 00 10 >00 <01 02 03 … 10 …     format: drive 01 (side 0; 03 = side 1), track 00, 16 sectors, then their IDs
<0D >00 <01 00 10 >00 <01 02 03 … 10 …     verify the same track against the same ID list
<0F >00 <01 00 01 >00 01 <[128 bytes] …    write sector ID 01: n = 01 block of 128 (FM track 0)
```

RM's VERIFY 4.0D (drive A, both sides, in MAME) uses `01`, `05`, `06`, `0E` (32 times) and `02` (2855 records), and
finishes with "Disc verification completed".

RM's utilities, traced in MAME (2026-11-21; each is a MAME comparison scenario): **FASTCOPY 4.0E** (A to B, both
sides, reformatting) uses `06`, `0E`/`0F` and `0C` for the FM track 0, then `0C` and `03` for every other track,
with `08` after each side. **SYSGEN 4.0D** uses `0E` (track 0) and `03`. **COPYFILE 4.0C** uses `02`, `04` and `08`.
FORMAT 4.0E in quad density formats 80 tracks on each side (`0C`/`0D` for tracks up to `4F`; scenario
`format_qd`).

**DOC 1.0b** ("Intelligent Disc Controller DOC", 12/7/83: RM's IDC diagnostic, traced in MAME 2026-12-14) reaches
the unit through the boot block's driver, ROS calls `40`–`4A` [IDC3 boot block E053, the table copied to FECD]: `40`
→ `05` (with its parameter byte; `05 0F` at start-up, `05 n8` to set the retries), `41` → `0E`, `42` → `0F`, `43` →
`10`, `44` → `02`, `45` → `03`, `46` → `04`, `47` → `08`, `48` → `06`, `49` → `0C`, `4A` → `0D`. Its "Error log"
sends `09` itself, through `FA`/`FB` [DOC 0b6a]. Its "Set jitter" (wobble 0–15) writes the 480Z's own port 1D and
never reaches the link [DOC 12a6]. If its start-up check of the ROS (call `33`) sets a flag, it reads `09`'s bytes
from port EC instead, presumably another machine's interface; on MAME's 480Z it uses the link. Replayed into our
command layer, its reads, physical writes, check-readable and flush match MAME byte for byte; so does `09`, read
after a missing sector by `0E` and by `02`, after a write-protected `0F`, and after `01` clears it (MAME comparison
scenario `doc`). **On a real 480Z** (2026-12-14, our unit, the same discs and keys as the scenario): DOC showed the
same counts at every step.

**`0A`/`0B` (code run inside the unit)** are not used by CP/M, the 4MATION loaders, FORMAT, VERIFY, FASTCOPY,
COPYFILE or SYSGEN; the Prestel software and RM's test programs, MOTOR and IDC4FT, do use them ("Implementation
decision", "RM's test programs"). They can't be ruled out by reading the boot block either: it sends command bytes passed
in by its callers (no `ld a,04` exists in it, yet CP/M sends `04`). Other software could still use them.

**Commands needed for ordinary CP/M use** (boot, `DIR`, `TYPE`, `SAVE`, `ERA`, loading programs):
`00`, `FF`, `01`, `02`, `04`, `05`, `06` and `08` [trace, 2026-11-20]. The rest are probably used by RM's utilities
(`FORMAT`, `VERIFY`, `FASTCOPY`, `COPYFILE` and `SYSGEN` are all on the system disk). `0A`/`0B` would let 480Z software
run Z80 code inside the unit, which a C reimplementation can't do: we do the known routines in C instead.

**The aux port:** commands `12`–`15` and `17` make SIO channel A a second serial port, presumably for a printer.
Channel A isn't set up at reset: only `12` (or the Prestel routine) does it. Our device carries it over USB, as a
CDC serial port beside the card's mass storage (`src/core/idc_aux.c`, `src/pico/usb_serial.c`; `docs/sd-card.md`,
"USB serial"). Its DTR flow control isn't reproduced: USB has its own, and nothing is lost. A modem's carrier has
no counterpart in the real unit (nothing reports it to the 480Z), but the PC is told one: the USB port's DCD is up
while the 480Z has the line open (the Prestel routine from its `17`, or after `12`), dropping 10 s after the routine
is left, so a program on the PC knows when a call starts and ends.

**Printing through it.** A 480Z program reaches the unit through two ROS services: `RST 30h` then `FA` sends `A` on
the link, then `FB` receives into `A` [BASICSV4 4560]. The ROS dispatches them through RAM vectors (FED0 and FED3
[ROS 1.2D table at F707]), which the boot block's stub points at its disc driver [IDC3 boot block E046], to F828
(wait until the SIO's last byte has gone, then send; no timeout) and F816 (wait for the receive ring). So CP/M
programs can use the aux port between disc calls, though nothing in RM's own software is known to except the
Prestel packages. `tools/auxprint/` does it (`12`, then `13` with the text and `16`, the stream ended before each
disc read). **On a real 480Z** (2026-12-12, our unit, `rmfe-comms print` to Papyrium): a test page of 824 bytes
and a 107-byte text file with `10` and `16` in it arrived byte for byte. CP/M 2.2F's `CONFIG` offers the printer
on SERIAL 1-6 or the user port, at the rate codes 0-6 (the same table as `12`'s), kept in two bytes of the system
disc's boot track (track 0, sector 2, offsets 24 and 25: device, then rate). **SERIAL 4 is the IDC's aux port**:
booted with it, the BIOS sends `12` with the rate (`12 06`, 9600) at cold boot, and `LST:` output goes in a `13`
stream, held open between characters (MAME, 2026-12-12, the 2.2F system disc and a viewdata disc each set to every
device in turn: only 4 sends `12` or `13`; on a real 480Z the same day, our unit, `PIP LST:` and ^P reached
Papyrium whole). SERIAL 1, 2, 5 and 6 never touch the link. The setting takes effect only from a disc booted with it
(`CONFIG`'s "system in memory" left `LST:` on the console). A stream held open means the unit sits in the middle of a
command for as long as the 480Z likes, so it keeps USB served while a byte is overdue (`src/pico/link_uart.c`,
`LINK_UART_STALL_US`).

**The unit's cache:** the unit keeps 512-byte physical sectors (four records each) in a write-back cache
[IDC3 108f–10b9]. CP/M flushes it with `08` after writes. A delay between a write's reply and the physical write is
invisible to the 480Z, apart from the result of `08`.

### Implementation status (2026-11-21)

`src/core/idc.c`, `src/core/idc_disk.c` and `src/core/idc_aux.c` implement every command. `0B` runs the Prestel routine and the test programs' code (`src/core/idc_routine.c`), recognised by their fingerprints, and reports anything else, unrun. Choices made where the ROM leaves the device free, or where the image stands in for hardware:

- **Drive type is a setting** (`idc_set_drive_type`), standing in for what the IDC finds out about its drives:
  40-track, 80-track, or (the default) following the image, where more than 42 cylinders makes an 80-track drive.
  The track limit is the drive's, 80 or 40 [IDC3 028b sets IY+5 = 50h for an 80-track drive; checked at 0f14, 0d07,
  0d3b], so an 80-track drive can format and read tracks past the end of a 40-track image (MAME: FORMAT in quad
  density). `06` answers bit 1 MFM,
  bit 2 "80-track disc", bit 3 "80-track drive": `0A` for a 40-track disc and `0E` for an 80-track one in an
  80-track drive, as in MAME, whose MQ2 has 80-track drives (`525qd`); a 40-track image in a 40-track drive
  probes as `02`. The MAME comparison sets 80-track.
- **8-inch drives** (2026-12-21, from the ROM; matches MAME, `eight_inch_sd` and `eight_inch_dd`): a fourth drive type,
  `8in`, which `auto` takes for an IMD with a track at 500 kbit/s (modes 0 and 3). It has 77 tracks, 26 FM or 52 MFM
  records, the 8-inch record-to-sector and buffer maps, `0C`/`0D` with 26 sectors laid out as the IDC's 8-inch
  templates, and the probe's bit 0 ("8-inch drives"). The cache now has 13 buffers a track, for 52 records. IMD
  tracks at 8-inch rates are laid out at 360 rpm. HFE and IMG images are taken as 5¼-inch for now, and the menu
  makes no 8-inch blank disc.
- **Sector IDs in `0E`/`0F`/`10` are range-checked like records** (1 to the track's record count), as the IDC's shared
  parameter routine does [IDC3 0f2b]. IDs above that (such as the 4MATION `A6`) are only reachable through `0D`,
  which is how the 4MATION loader uses them.
- **Writes:** records (`03`/`04`) go into a one-track cache per drive, which also notes, for each of the IDC's
  4-record buffers, which records have been written and whether the buffer's sector is missing [IDC3 IX+7, 1221–126e].
  The record completing a buffer writes it at once; its error is that command's result, plain (`10` for a missing
  sector, `40` write-protected). The rest reach the image on `08` or a track change, where an error has bit 0 added:
  as the result of `08`, or as the result (after a `00` status) of the read or write that changed track. A track
  whose write failed is dropped, as the IDC marks its buffer clean. `0C`, `0F` and `10` write at once, so their
  result carries a plain write-protect error (`40`) [IDC3 02f2–0316: masked with `FC`].
- **The IDC has two 512-byte buffers, freed least recently used; we keep the whole track.** The two can differ in
  *when* a part-written buffer's error shows (which later command reports it), and a failed write-through drops
  our whole track, where the IDC keeps its other part-written buffer for `08`. After every `08`, as CP/M sends it,
  and for writes of whole sectors in turn, as SAVE, PIP, FASTCOPY and SYSGEN make them, they agree.
- **`0C`** lays the sectors down in the order given, with E5 data and the ID's H byte 0, where the IDC's Write
  Track puts them. The IDC sends a template per format, run-length coded in the ROM [IDC3 04d4] and sent by
  0363–04aa; WD's `F5`/`F6`/`F7` become A1/C2 sync bytes and the two CRC bytes:
  - **FM 16 × 128** [036d, 085b]: 40 × FF, 6 × 00, index mark, 26 × FF (73 bytes); then each sector 6 × 00, ID
    mark, C H R N, CRC, 11 × FF, 6 × 00, data mark, 128 × E5, CRC, 27 × FF (188 bytes); FF to the index.
  - **MFM 9 × 512** [0409, 08a1]: 80 × 4E, 12 × 00, 3 × C2, index mark, 50 × 4E (146 bytes); then each sector
    12 × 00, 3 × A1, ID mark, ID, CRC, 22 × 4E, 12 × 00, 3 × A1, data mark, 512 × E5, CRC, 80 × 4E (654 bytes),
    the IBM layout; 4E to the index.
  - The ID's C is the track, H is 0, N is 0 (FM) or 2 (MFM). The table also has FM 26 × 128 (gap 3 29 × FF) and
    MFM 26 × 256 (gap 3 60 × 4E) [03c0, 0457]: 8-inch layouts, too long for a 5¼-inch track.
  - We always format the cylinder asked for. The IDC can miss it after a drive switches from double to quad
    density (an IDC bug we don't reproduce: "Switching a drive from double to quad density", below).
- **The error log (`09`)** counts one failure for each physical read or write the IDC would have made and
  failed: a sector by its ID (`0E`, `0F`, `10`), a record's buffer filled (`02`) or written back (each part-written
  buffer in an `08`, a completed buffer at once), a track formatted or verified, a probe finding no ID. An image
  gives the same answer on every try, so a read that fails fails all its retries, and the retries count stays 0.
  Where our track cache and the IDC's two buffers write at different moments (above), the count lands with the
  same command as the error does. A card that fails to load a track counts as not ready.
- **Changing a disc** (the menu, `docs/sd-card.md`; owner, 2026-11-21: instant). The protocol has no disc-change
  signal: the 480Z learns of a new disc only from what it reads (CP/M from its directory checksum, which makes a
  changed disc read-only until a warm boot). So the image changes between two commands, never during one, and the
  next command finds the new disc; an empty drive answers `80`, as `no_disc` does in MAME. The drive's cached track
  is first written back to the image it came from, as `08` would (`idc_change_disc`): a real IDC with a written
  buffer would write it to whatever disc was then in the drive, which is never what was meant. If that write-back
  fails, the change is lost, as with a failed `08`, and the console says so.
- **IMD tracks are laid out with standard IBM gaps** (`disk_imd.c`, `imd_lay_out`), as MAME lays them out:
  gap 4a, IAM and gap 1 (146 bytes MFM, 73 FM), then 62 (MFM) or 33 (FM) bytes plus the data and gap 3 per
  sector, gap 3 being 80 for 512-byte sectors and 50 for smaller ones, shrunk to fit. So the 4MATION loaders meet
  the two sectors 08 at the same moments as in MAME (the MAME comparison boots both games byte for byte).

### Parameter bytes

Read and write take three bytes: **`drive`, `track`, `record`** (`0E`/`0F`/`10`: a sector ID instead of a record).

**The drive byte** [IDC3 0f77, 0e83, 053b, 0b6f; traces of CP/M, FORMAT and VERIFY, 2026-11-20]. After the IDC's
parity swap (low two bits `01` ↔ `10`; `idc_param_byte()`):

| Bit | Meaning | Evidence |
|---|---|---|
| 0 | **side** | VERIFY sends `22` for side 1 (drive select port shows the side bit, `BE`); FORMAT sends `03` for drive B side 1 |
| 1–2 | **physical drive**, 0–3 = A–D | FORMAT of drive B sends `01`, which becomes `02` |
| 0–2 together | a "logical drive", one side of one drive; the 8 entries of the drive map (FEA4–FEAB) are these, which is why `05` swaps them in pairs | IDC3 0527, 0b8d |
| 5 | **MFM** (double density). Clear for FM | CP/M sends `00` for track 0 (FM) and `20` elsewhere; it sets the drive's density flag (IY+1 bit 1) [IDC3 0e94] |
| 6 | probably "double-step": a 48 tpi (40-track) disc in a 96 tpi drive. Set by the probe (`06`) on QD drives [IDC3 0c35] | inferred; seen once during boot (`40 00 02`) |

**Track** is the disc's own cylinder, checked against the drive's track count (IY+5) [IDC3 0f14]. In MAME's 80-track
drives, the IDC double-steps a 40-track disc: for logical track 3 it sets the WD1793 track register to 4, seeks to 6,
and sets it back to 3 [trace]. An image-based drive just uses the track as the cylinder, and can ignore bit 6.

**Record** is 1-based, in 128-byte CP/M records, and checked against the format's count, whatever the track holds
[IDC3 032c, table 084b, check at 0f2b]: FM has 16 records (16 × 128), MFM 36 (9 × 512). The IDC doesn't reject
record 0; what it then does is not known (we answer `20`).

- **FM:** record n is sector ID n. On track 0 the IDC reads IDs in sequence; elsewhere it applies two tables (0957,
  then 099b) whose composition is the identity [IDC3 0717, 0746].
- **MFM:** record r is in logical sector k = (r − 1) / 4, at offset ((r − 1) mod 4) × 128, and logical sectors are
  laid down with a **2:1 skew**: k = 0…8 is sector ID `1 6 2 7 3 8 4 9 5`, i.e. ID = 5k mod 9 + 1 [IDC3 table 09c7;
  trace: track 01 record 05 is ID 6]. MFM on track 0 is not traced or worked out (the IDC's cache fill reads IDs in
  sequence there [IDC3 0746]); we leave it unskewed.

**Each side of a disc is a CP/M drive of its own** [Link 480Z Disc System User Guide, ch. 5 "Disc Drives" (pp. 5.5–5.7); traces]. The low two bits of the drive byte, *as the
480Z sends them*, are the CP/M drive: A: `x0`, B: `x1`, C: `x2`, D: `x3`. After the IDC's parity swap that is
A: = drive 0 side 0, B: = drive 1 side 0, C: = drive 0 side 1, D: = drive 1 side 1. In the guide's words, A: and C:
are the left drive's label side and other side, B: and D: the right drive's. Each side is formatted as a whole disc:
track 0 FM 16 × 128 (the system track), then 1–39 MFM 9 × 512. On the system disc both sides are laid out that
way. CP/M's A: is `00` (track 0) and `20` (tracks 1–39), and never touches side 1. In the traces, only the
utilities told to do both sides (VERIFY, FASTCOPY) send `02`/`22` (C:) [traces of boot, read, write, verify,
fastcopy, 2026-11-20/21].

The guide's ROS command `X` loads CP/M from the right-hand drive and exchanges the names, so that it holds A: and
C:, and the left-hand drive B: and D:. That is presumably the drive map (`05`, and the 8-entry table at FEA4)
swapped in pairs, but `X` hasn't been traced. A one-drive 480Z uses A: and B: for the same side of whichever disc is in, and C: and D: for the other: its
firmware asks for the disc to be changed and swaps the names [same pages].
The drive types themselves (40 or 80 tracks) the IDC finds by stepping the head at login ("Open questions").

### 8-inch drives [IDC3, IDC5]

The IDC drives 8-inch drives as well as 5¼-inch ones. The tables below are byte for byte the same, at the same
addresses, in IDC 3.1 and 5.1 (0833–0A21, 08F5–0956). **Seen working in MAME** (2026-12-21), with 8-inch drives added
to its MQ2 (`tools/mame/rm_mq2_8inch.patch`) and the FDC clocked at 2 MHz while `0D` bit 0 is set with an 8-inch drive
selected, as the IDC's circuit does (below): IDC 3.1 found the drive 8-inch, its probe answered `01` and `03`, and
`480ZSYS`'s CP/M read and wrote 8-inch SD and DD discs, the files coming back byte for byte (MAME comparison scenarios
`eight_inch_sd`, `eight_inch_dd`). A real 480Z has read 8-inch FM images through our unit (below). Not yet seen on a
real MD1 or with a real 8-inch disc.

**Finding the size.** The first time a logical drive is used (its block at FEAD + 16 × drive still zero), the IDC
tries the drive as 8-inch first [IDC3 054b–05a0]. It selects it with the 8-inch table's port `0E` value, writes
the table's port `0D` value (bit 0 set: 8-inch select), and polls the WD1793's index bit up to 200 times. With
`0D` bit 0 set, the FDC's index input comes from pin 4 of the drive connector, which 5¼-inch drives leave unused
(MAME, `rm_mq2.cpp`, `fdc_read`). If no index pulse comes, it tries the 5¼-inch table, polling 1024 times; if
that fails too, the drive is not ready (`80`). Either way it then copies six bytes for each side of the drive
into the drive blocks (IY+0…5 for side 0, IY+10h…15h for side 1).

**The drive tables**, 12 bytes per physical drive (6 for side 0, 6 for side 1), 4 drives: 5¼-inch at 08F7,
8-inch at 0927 (at 08F5, before them, is `0F`, which reset writes to ports `0E` and `0D`: nothing selected).

| Byte | Meaning | 5¼-inch | 8-inch |
|---|---|---|---|
| IY+0 | port `0E` value: drive select (low nibble, active low), bit 4, side (bit 5 on 5¼-inch); see below | sides 0, 1: `9E`, `BE` (drive 0) | sides 0, 1: `BE`, `1E` (drive 0) |
| IY+1 | flags, written to port `0D`: bit 0 8-inch, bit 1 MFM, bit 2 see below, bit 4 80-track | `0A` | `09` |
| IY+2 | delay loop after writing an FDC command [IDC3 050b] | `0E` | `07` |
| IY+3 | step rate, ORed into WD1793 seek/step commands | `00` | `00` |
| IY+4 | head-settle delay after a seek [IDC3 06e8] | `32` | `23` |
| IY+5 | number of tracks | `28` (40; `50` once found to be 80-track) | `4D` (77) |

**Port `0D` bit 0 doubles the FDC's clock**, as 8-inch data rates need, which the halved delays for 8-inch had
suggested. It is latched as 8INCH by IC34, a 74LS379 written by `CTLWR-` with A1 low (D0 8INCH, D1 DDEN, D2
ENCOMP) [IDC sch sheet 3]. 8INCH selects IC31, a 74LS157 whose select pin it drives and whose strobe is grounded:
it gives the WD1793 2 MHz instead of 1 MHz (FCLK, from 2B/2A), and its index pulse from `BSECT` instead of `BINDX`
(the 8-inch drive's line, connector pin 4); `8INCH-` also sets IC26, the MB14323 data separator, to the 8-inch rate
[IDC sch sheet 4]. On every select [IDC3 05fd–0638] the IDC clears IY+1 bit 2, then: on 5¼-inch, sets it for MFM; on
8-inch, clears port `0E` bit 4, and at track 43 or above (FE92 ≥ 2Bh) sets bit 4 again, and bit 2 if MFM. So on
8-inch, `0E` bit 4 looks like the drive's TG43 line (inference; MAME treats `0E` bit 4 as the motor, for 5¼-inch),
and `0D` bit 2 is ENCOMP, write precompensation on [IDC sch sheet 3, IC34]. The 8-inch table's side bits are the other way round from the
5¼-inch one's, and bit 7 differs too: what the 8-inch interface makes of them isn't known. None of this reaches the
480Z.

**The format number** is IY+1 & 3, so bit 0 is 8-inch and bit 1 MFM [IDC3 0355]. It indexes five four-entry word
tables at 0833–085A, in the order 5¼ FM, 8 FM, 5¼ MFM, 8 MFM:

| Table | Use | 5¼" FM | 8" FM | 5¼" MFM | 8" MFM |
|---|---|---|---|---|---|
| 0833 [0323] | sectors per track, records per sector | 16, 1 | 26, 1 | 9, 4 | 26, 2 |
| 083B [0338] | records per track, sector size code N | 16, 0 | 26, 0 | 36, 2 | 52, 1 |
| 0843 [0341] | format template | 036D | 03C0 | 0409 | 0457 |
| 084B [032c] | records per track + 1 (the range check at 0f2b) | 17 | 27 | 37 | 53 |
| 0853 [034b] | sector order for filling a buffer | 099B | 09AB | 09C7 | 09EB |

So 8-inch FM is 26 × 128 (the IBM 3740 layout) and 8-inch MFM 26 × 256. The format templates for both are
under "Implementation status" (`0C`): FM gap 3 29 × FF, MFM gap 3 60 × 4E.

**Records to sectors.**
- **8-inch FM:** record n is sector ID n, as for 5¼-inch FM. Off track 0 the IDC goes through two tables, 0967
  (records to buffer slots; 5¼-inch uses 0957) and 09AB, whose composition is the identity [IDC3 0717, 0746].
- **8-inch MFM:** a 512-byte buffer holds two 256-byte sectors, so four records (two to a sector). The 13 buffers
  hold the sector pairs 1-2, 7-8, 13-14, 19-20, 25-26, 5-6, 11-12, 17-18, 23-24, 3-4, 9-10, 15-16, 21-22
  [IDC3 table 09EB, 4 bytes per buffer, the last two 00]. For 256-byte logical sector s = (r − 1) / 2, the ID is
  (6 × ⌊s / 2⌋ mod 26) + 1 + (s mod 2): a 3:1 skew in pairs, as 5¼-inch MFM's 2:1 (ID = 5k mod 9 + 1).
- Track 0 in MFM isn't worked out, as for 5¼-inch ("Parameter bytes").

**What else is different for an 8-inch drive:** no 40/80-track stepping test at login (024d returns at once), no
double-stepping (06c1), and `06` (the probe) answers just IY+1 & 3, with neither the side flag nor the 80-track
bit [IDC3 0c5a–0c71]. So the probe's bit 0 means 8-inch: `01` FM, `03` MFM.

**The 480Z side.** The disc formats CP/M knows are in its BIOS, on the system disc, not in the IDC (whose ROM
holds no disc parameter blocks). Found by searching the images for them (2026-12-21):

| BIOS | Parameter blocks |
|---|---|
| CP/M 2.2F (`480Z_RML_system-cpm2.2f…`, `480ZSYSD`, `480ZSYSQ`) | 5¼" SD (16 records, 74K), DD (36, 166K), QD (36, 2K blocks, 344K), and a fourth, blank |
| `480ZSYS`, `480Z_RML_56K_CPM_2.2_Pre-Release` | 8" SD, 8" DD, 5¼" SD, 5¼" DD (no QD) |
| `480Z-MQ-22f-130B-8Dr` (a QD system disc, CP/M 2.2F with `IDC4FT.COM` and `MOTOR.COM` on it) | 8" SD, 8" DD, 5¼" SD, DD, QD: `480ZSYS`'s 8-inch blocks and 2.2F's three |
| 380Z network server and utility discs (MP/M II) | 5¼" SD, DD, QD and 8" SD, DD |
| 380Z CP/M 2.2C and 56K CP/M discs | 5¼" SD only |

The 8-inch blocks are the standard ones: **SD** 26 records per track, 1K blocks, 243 blocks (243K), 64 directory
entries, 2 reserved tracks; **DD** 52 records per track, 2K blocks, 243 blocks (486K), 128 directory entries, 2
reserved tracks. So a 480Z BIOS has used 8-inch discs through the IDC, and the MQ-22f system disc shows a 2.2F
BIOS doing so alongside QD. The SD block is IBM 3740's, and an IBM 3740 disc (FM 26 × 128, IDs 1–26 in order, as
the IDC lays 8-inch FM) reads and writes through it: DRI's MP/M II 2.1 discs, in MAME (`eight_inch_ibm`), and **on a
real 480Z** (2026-12-21, our unit, the MQ-22f system disc in A and MP/M II disc 2 in B: the owner reports 8-inch FM
images read fine; `TYPE B:Z80.DOC` read all 8960 bytes, every record acknowledged, to its end-of-file). That file has
stray control bytes in its text: its `0F` turns the 480Z's screen output off, and only `04` (Ctrl-D, then Return at
the blank prompt) turns it on again [FV2.0 ROS 31b9-31bd, 3312: `0F` sets bit 1 of FF0C, `04` clears it, and output
is dropped while it is set], so the screen goes blank after "DSBC", as in MAME with its own unit. 8-inch double
density was never one standard, so a DD disc reads only in RM's layout (below).

**The discs** [notes from an owner of 8-inch discs, 2026-12-21, which agree with all of the above]:
- **Track 0 is always FM, 26 × 128**, on SD and DD discs alike. SD discs are FM 26 × 128 on tracks 1–76 too; DD discs
  are MFM 26 × 256 there. Both are single-sided: 75 data tracks fill the blocks above exactly (75 × 26 × 128 bytes
  is 243 1K blocks; 75 × 52 × 128, 243 2K blocks).
- **SD: the BIOS skews**, 6:1, the standard 8-inch table 1 7 13 19 25 5 11 17 23 3 9 15 21 2 8 14 20 26 6 12 18
  24 4 10 16 22, so it sends the IDC the sector ID itself as the record (which the IDC takes as it is: "Records to
  sectors"). The table follows the 8-inch parameter blocks in the BIOS (found in `480ZSYS` at 18E1 and the
  pre-release at 18A1 of the image's sector data).
- **DD: the BIOS doesn't skew** (its translation table is null). The IDC does, with its pairs: records 1–4 are
  sectors 1–2, 5–8 sectors 7–8, … 49–52 sectors 21–22, as the ROM's table at 09EB says.

### Disk geometry: the CP/M 2.2F system disk [image, trace]

`480Z_RML_system-cpm2.2f-basic5.3g-basic6.3b.imd`, "40-19954 double density":

| Cylinders | Encoding | Per side | Sides |
|---|---|---|---|
| 0 | FM (IMD mode 2, 250 kbps) | 16 × 128 bytes | 2 |
| 1–39 | MFM (IMD mode 5, 250 kbps) | 9 × 512 bytes | 2 |

The 480Z addresses track 0 as records 01–10 (drive byte `00`) and the other tracks as records 01–24 (`20`):
36 × 128 = 4608 bytes, one side of a data track. The track byte is the cylinder (hex in the traces: the SAVE in the
write trace went to track `21`, cylinder 33), and the side comes from the drive byte, each side being a CP/M drive
of its own ("The drive byte").

### Copy-protected discs: 4MATION, 1985 [HFE + IMD, decoded by src/flux]

`480Z_4MATION_Dragon_World_1985` and `480Z_4MATION_Flowers_of_Crystal_1985` have the same protected layout. The HFE
(flux-level) and IMD images of each agree sector for sector: 730 sectors, with the same IDs, order, status and data
(the `hfe_vs_imd_*` tests).

| Where | Layout | Normal RM layout |
|---|---|---|
| Cylinder 0, both sides | FM 16 × 128, IDs `0D 0E 0F 10 09 0A 0B 0C D3 5C 57 72 01 02 03 04`: IDs 5–8 are replaced by `D3 5C 57 72` | IDs 1–16 |
| Cylinder 2, both sides | MFM **8** × 512, IDs `05 08 04 03 07 02 06 01`, then about 1.6 KB of empty gap (no 9th sector) | 9 × 512, IDs 1–9 |
| Cylinder 3, both sides | MFM 8 × 512 with arbitrary IDs `A6 67 32 09 41 29 1D 2A`: **the protection** (owner, 2026-11-20) | 9 × 512, IDs 1–9 |
| Cylinders 4–39 | normal | |

A full scan of every track (each A1 sync run and mark, checked independently of `src/flux`) finds no hidden or
malformed sectors. Every sync run is 3 × A1, every mark is FE or FB, and every ID CRC is good. The protection is in
the sector numbers alone, plus cylinder 2's missing ninth sector. **Every side-1 sector records head `00` in its ID**
(all 349 of them), so the emulator must match sectors on R (and C), never on the ID's H byte.

**Confirmed on the original discs (SCP captures, 2026-11-20).** Both discs have the same mastering:

| Where | Real layout (rotational order) | What the old IMD/HFE kept |
|---|---|---|
| Cylinder 2, both sides | 9 × 512, evenly spaced: `05 08 04 08 03 07 02 06 01`. The two 08s are 2nd and 4th. On side 0 the 2nd is the copy in the old Dragon World image (byte 2 `BB`) and the 4th is the one in the old Flowers image (`3B`); on side 1 they are the other way round | one 08 (different in each), no 9th sector |
| Cylinder 3, both sides | 9 × 512: `A6 67 32 09 41 29 29 1D 2A`, **two sectors numbered 29**, all `E5` | 8 sectors, one 29 |
| Cylinder 0 | FM 16 × 128, IDs as in the table above | the same |
| Cylinders 40–41 | blank | (not imaged) |

The "1.6 KB gap" in the old images was where the lost sector belonged. The 2026-11-20 images built from the captures
(`tools/scpdump/rebuild.py`) keep this layout and boot in MAME.

**The check that matters is two sectors numbered 08 on cylinder 2** (found 2026-11-20 by tracing the loader in MAME;
the owner had pointed at an odd sector number).

- After loading cylinder 1, the loader reads cylinder 2 sector 08 with `0E` into 0300. It decrypts it in place with
  self-modifying code at D791: per byte `a = (hl); rlc a; xor b`, with `b` counting down from 80h in each 128-byte
  block (the opcodes `CB 07 A8 00` are patched in from D7F0). It then checks byte 2: Dragon World's loader does
  `cp 08` at 0127, Flowers of Crystal's does `cp 09`. On failure it waits (ROS `RST 30h` delay, with a counter
  stepping by 15h so the wait changes each time) and reads again, for ever.
- **Each loader wants the copy its own image doesn't have.** Dragon World's sector 08 has byte 2 = `BB`, which
  decrypts to `09`; Flowers of Crystal's has `3B`, which decrypts to `08`. The two sectors differ in 7 bytes per
  256-byte half (each sector is two identical halves): offsets 02, 28, 46, 48, 4D, 4E, 4F. Both have good CRCs, so
  this is not a weak bit. **Each original disc carried both copies**, one where the imaged sector 08 is and the other
  presumably in the 1.6 KB gap at the end of the track. The loader's changing delay makes the drive meet the other
  copy first sooner or later. Both surviving images (IMD, and the HFEs made from them: their sector positions are
  identical on every track, so they are synthesised, not flux captures) kept only one copy each, a different one in
  each case. **The images are incomplete, not corrupt.**
- **Repaired images**, made with `tools/imd/add_duplicate_sector.py` (each game's missing copy taken from the other
  game's image, appended as a ninth sector 08 at the end of cylinder 2, both heads), boot in MAME. Dragon World
  reaches its title screen ("Press SPACE BAR to continue") and Flowers of Crystal its menu. They are kept in
  `background-docs/repaired/` and `testdata/images/` as `*_both-sector-08.IMD`.
- **The retry wait** (Dragon World's decrypted sector 08, 0111–013B; ROS FV20 `RST 30h` service 10h at F5F7):
  after a failed check the loader adds 15h to a counter at 0080 (it starts at ECh, so the counts run 01h, 16h,
  2Bh, ...), then calls service 10h with B = 0Fh that many times. Service 10h is a busy loop of B × about 2660
  T-states, about 10 ms at 4 MHz. So retry k waits about 10 ms × the k-th count, and each try lands about 1/20 of a
  turn later in the rotation than the last, while the waits grow towards 2.5 s before the count wraps. On a drive
  whose reply follows the sector, each failure starts the next wait from the wrong copy's position, so how many
  tries it takes depends only on fixed times (the link, the Z80's decryption), not on chance. Ours replies at once,
  so the phase also carries over from try to try. A simulation with both 08s at their measured positions (2nd and
  4th of 9) finds that ours passes within a second half the time, within about 6 s nine times in ten, and at worst after
  about 20 s.
  A drive replying after the sector would take 10–35 s on every boot, depending on the fixed times. Not yet
  timed on a real MD1.
- After the check, both games also use `0D` (verify track against a list of sector IDs), presumably the cylinder 3 IDs.
- **Why one copy can never pass:** the loader is itself the decrypted sector 08 (it runs from 0100/0300), and offset
  28 of the sector is the operand of its own `cp` (`FE xx` at offset 27, executed at 0127). Offsets 02 and 28 are two
  of the 7 that differ between the copies. Each copy's byte 2 decrypts to the value the *other* copy's code compares
  against, so the first read loads a loader that insists on getting the second copy.
- **The HFEs don't have the second copy either** (checked 2026-11-20). Their cylinder 2 tracks are bit-identical to each
  other apart from sector 08's data and CRC, and the end gap is plain `4E` filler.
- There is a report of the Dragon World HFE loading on real hardware from a FlashFloppy Gotek, and Flowers of
  Crystal's not. That contradicts the above for *these* files. The working Gotek HFE may be a different file (for example a
  flux capture with both copies). Compare it with the HFE here (md5 `5ce28980f7c8446971e7ae183459cea0`), and test the repaired IMDs on the Gotek
  (FlashFloppy reads IMD directly).

**What this means for the emulator:** a track can hold several sectors with the same ID, and *which one a read
returns must depend on where the disc is in its rotation when the command arrives*, as on a real drive. The device
therefore has to model rotation: time since the index, the bit rate, and each sector's position on the track (from
an HFE, or laid out with standard gaps from an IMD). It must not always return the first match. Otherwise this protection
loops for ever, exactly as it does with a single-copy image.

The loader reads by physical sector ID with `0E`, which is how a protected title reaches sectors that CP/M's
record-based `02` can't address. **The emulator must therefore keep each track's real sector IDs, in rotational order,
and probably their positions.** An IMD keeps the IDs and order but not the positions or gap sizes. An HFE keeps all
of them.

### Read record (`02`) [trace, IDC3 0b2f, 0f3d]

```
480Z: 02                     unit: 00            command accepted
480Z: <drv> <trk> <rec>      unit: 00            parameters OK  (else 20 and abort)
                             unit: <result>      00 / Fn = OK, 80 = not ready, …
                             unit: 128 data bytes      (only if result OK)
480Z: <ack>                                      00 = good; anything else = send the 128 bytes again
```

### Write record (`04`; `03` the same) [trace, IDC3 0b3d, 0b56, 0f58]

```
480Z: 04                     unit: 00
480Z: <drv> <trk> <rec>      unit: 00
480Z: 128 data bytes         unit: 00 = good  /  FF = parity error, send the 128 bytes again
                             unit: <result>      00 (into the cache)
```

Seen during `SAVE 2 T.COM`: `<04 >00 <20 21 19 >00 <[128 × FF] >00 00`, then `<08 >00 <20 >00 … >00`.

## Observed boot (CP/M 2.2F, IDC3, MAME)

This is the summarised output of `tools/mame/summarise.py`. `<` is 480Z → unit and `>` is unit → 480Z.

```
<00  >5A 00 01  [125k]                      go fast
<FF  >00 E0 95 00 F3 ED .. [1049 bytes]     download boot code into the 480Z
[9600]  <00  >5A 00 01  [125k]              (RTS/NMI) new exchange
<05  >00  <00  >00                          set option 00
<01  >00  <00  >00 >00                      log in drive 0
<02  >00  <00 00 01  >00 >[128]  <00        read T0 R1 (boot sector)
<06  >00  <00  >00 >00 0A                   format query
<02  >00  <00 00 02  >00 >[128]  <00        read T0 R2
... T0 R3–R10, then T1–T2 R1–R24 (CP/M system tracks), then T3 directory ...
→ "56k CP/M vers 2.2F … For 480Z Disc Systems / Quad and Double Density"  A>
```

## Implementation decision (2026-11-20)

We **reimplement the unit's command set in C** (high-level emulation) and serve disk images directly. We don't run the
IDC ROM. This keeps the firmware free of RM code.

The one piece of RM code the 480Z needs from the unit is the **boot block** sent by `FF`: 1049 bytes of Z80 code that
run on the 480Z. We handle it in two stages:

1. **First:** the firmware reads just that block from an IDC ROM file the user puts on the SD card (`docs/hardware.md`).
   `idc_find_boot_block()` finds it by locating the `FF` handler's code (`ld bc,(len) / ld hl,block`), so any
   revision laid out that way works: IDC3 gives 1049 bytes at 1B2A, IDC5 1181 bytes at 1B2A. Everything else is our own code.
2. **Then:** a clean-room GPL Z80 replacement, written from a specification of what the block must do (the ROS hooks it
   installs, the entry points and RAM it provides to the CP/M BIOS), never from its code. Once it boots CP/M in MAME
   and on a real 480Z, it becomes the default, and the ROM file becomes optional.

**`0A`/`0B` (2026-11-20):** `0A` is implemented exactly, because it only stores bytes. Running what `0B` points at
would need a Z80 plus the IDC ROM (the uploaded code would call its routines, such as `RST 30h` services) plus the
WD1793, SIO and CTC it drives: in effect running the real ROM, for this one path. Nothing traced uses either command
(CP/M, the 4MATION loaders, FORMAT, VERIFY). So `0B` is reported, not run: the console shows its address (saving the uploaded RAM to the SD card is still to
do), and the 480Z gets `40` as the result so it doesn't hang. If real software turns out to use it,
the saved code shows what it does. Then either reimplement that routine in C (recognised by a checksum) or add a Z80
core with the ROM from the SD card and a WD1793 model on `src/core/disk`.

**Something does use them (2026-12-11): the Prestel software.** CET/RM's Telesoftware package (version 3.00:
`BASICSV4.COM`, the BASIC that `TERMINAL.BAS` runs under) and RM Microviewdata Release 2.0 (`DISPLAY.COM`) both
drive the modem through the **IDC's SIO channel A** when the 480Z has a disc unit. Both carry the same 510-byte Z80
routine for the unit [BASICSV4 4e00; DISPLAY 4881]:

- **Upload:** `0A` to E200, length 01FE, then the data and check (correct: the sum is 0 mod 65536)
  [BASICSV4 4b68–4b96].
- **Run:** `0B` E200. The routine doesn't use the FE80 hook. It takes over the link with its own command loop, and the
  ROM's commands are unavailable until it ends. The 480Z runs it around each of BASIC's comms calls and ends it before
  anything else, so disc access in between is normal [BASICSV4 469b, 46d7, 3bc6–3dda].
- **Its commands:** each command byte is acknowledged with `00` (as in the ROM), except where noted.

  | Cmd | Meaning |
  |---|---|
  | `17` *t r x* | Must come first. *t* is the interface type (8 = IDC), *r* and *x* the receive and transmit rate codes; then `00`. Sets up channel A, 7E1 (WR4 `47`, WR3 `41`, WR5 `AA`), from the port table ROM service 8 returns (CTC E0, SIO E4) |
  | `18` | Then a status byte, the SIO's RR0 and RR1 rearranged to 8251 order: bit 0 Tx ready, bit 1 Rx ready, bit 2 Tx empty |
  | `19` | Then the received character |
  | `1A` *c* | Transmits *c* (waits for the transmitter). No reply after *c* |
  | `1B` | Ends: ROM service 9, back to the idle loop with the stack reset |
  | `1C` | Ends: returns `00`, which the ROM sends as `0B`'s result |
  | other | Returns `40`, sent as `0B`'s result |

- **Rates:** separate CTC channels for receive (E1) and transmit (E2), so the split **1200/75** that Prestel uses is
  real. The codes are 0–8 = 110, 300, 600, 1200, 2400, 4800, 9600, 75, 150 baud. The defaults, receive 3 (1200) and
  transmit 7 (75), are fixed bytes in the program [BASICSV4 3b05–3b06].
- **The ROM's services** it calls (`RST 30h` then a number) [IDC3 01b6, table at 01e0]: 1 sends `A` on the link, 2
  receives into `A`, 8 returns IX → the aux port table (E0, E4) [IDC3 01f8], 9 goes back to the idle loop [IDC3 0077].

Which port the software picks is decided at start-up, unless the type byte [BASICSV4 3b07] is patched: on a 480Z, type 8
(the IDC's channel A, as above) when the ROS shows a disc unit, otherwise type 9: the 480Z's own SIO channel B (the
SIO/4 socket, which the disc unit would otherwise use) driven directly. Types 4, 6, 7 and 10 are other ports in the same table, apparently for the 380Z (the code is shared with `BASICSV3.COM`).
Neither package uses the 480Z's other serial socket (SIO/2, a bit-banged port for a printer). With our device as
things stand, the reply to `17` is `0B`'s result `40`, and the program stops with "Sorry - fatal error using IDC."
and warm-boots. **Checked against the real ROM in MAME** (2026-12-11, `tests/mame/scenarios/prestel.scn`): the upload,
`0B E200 → 00`, `17 08 03 07 → 00 00`, `18 → 00 05` with nothing on channel A, and `1B → 00`, byte for byte. MAME's
unit wires only CTC channel 0 to its SIO (channel B's clock), so channel A never sends there: a `1A` waits for ever
for the character to go. A real IDC clocks channel A from CTC channels 1 and 2. **Supported (2026-12-11):** `0B`
E200 with this routine in RAM (recognised by an FNV-1a fingerprint of its 01FE bytes, `src/core/idc_aux.c`) runs
the table above in C, with channel A on USB. Its `19` doesn't wait:
with nothing received it gives the last character again, as reading the SIO's data register would. A 7-bit
character is sent as 7 bits, and read with its eighth bit clear. **On a real 480Z** (2026-12-12, our unit, the
PC playing the modem through `rmfe-comms`): TERMINAL ran through it at 1200/75, frames both ways, including online
services, with no parity errors or overruns on the link. There ^C left TERMINAL for BASIC; in MAME the same key
gave `1B` and then TERMINAL ran the routine again, so the difference is the 480Z's side, not the unit's (not looked
into).

The Pico UART needs: 8E1, live switching between 9600 and 125000 baud, DTR gating done in software (a GPIO, not
hardware flow control), and an edge interrupt on DCD (the 480Z's RTS) in place of the NMI.

**How the Pico does it** (`src/pico/link_uart.c`, 2026-11-21): UART1 at 8E1. Its divisors give exactly 9600 and
125000 baud from the 150 MHz peripheral clock; the IDC's 9600 is really 9615. The 480Z's CTS is asserted while
`recv()` waits, rather than pulsed at each poll; either way, the 480Z may send only while the unit is waiting.
The 480Z's RTS going asserted interrupts: CTS drops at once, and the next link call returns a reset with both FIFOs
emptied. The PL011 can't abort the character it is shifting out, so that one byte can still reach the 480Z after
its RTS. The unit is back at 9600 and receiving within 50 us of RTS; the SDK's own UART calls would leave the
receiver off for 1.6 ms. A byte is started only while the 480Z's DTR is asserted and the transmitter is idle, which is the transmit half
of auto enables: the SIO checks CTS as each character starts. The receive half (ignoring bytes while the 480Z's RTS is down) is **not**
reproduced: dropping a byte wrongly would hang the exchange. The real 480Z doesn't wait for CTS before a write's
record ("Flow control"), so CTS can't be relied on to hold it off.
Whether the 480Z ever sends with RTS down is an open question.

## RM's test programs: MOTOR and IDC4FT

Two programs on the MQ-22f system disc (`480Z-MQ-22f-130B-8Dr`) test the unit itself, by running code in it
(`0A`/`0B`). Read from their code (`unidasm -arch z80`) and traced in MAME, 2026-12-21. Both reach the link through
the boot block's driver, ROS calls `FA` (send) and `FB` (receive); on a 380Z (ROS call `33` below 70h) they use
ports EC and E8 instead [MOTOR 05c7-065e, IDC4FT 1542]. **Our unit runs neither program's code**: it recognises each
piece by a fingerprint of its bytes (`src/core/idc_routine.c`, as for the Prestel routine) and gives what a healthy
unit gives, which is what the program passes. Where a real unit's answer comes from its hardware (a motor's speed,
the CTC's clocks), we give the design's value and say so below.

**MOTOR 1.0a** ("Motor speed test for 5" drives (380Z/Server/480Z)", 21.9.83, 2048 bytes). A menu: `T` tests
drives A and B, `A`/`B`/`E`/`F` set one up (a bar with brackets, updated continuously, until a key), `Q` quits. It
uploads 196 bytes to E200 (`0A E200 00C4`) and runs them (`0B E200`); one byte, E2C2, names the drive, active low
(`0E` A, `0D` B, `0B` E, `07` F) [MOTOR 01df-0213, 0227, 0251]. The routine [routine E200-E2C2]:

- selects the drive (port 0E: the bits, plus 90h) and the density register (0D `FF`, `FB`, then `0A`), waits for an
  index pulse to end and the next to begin (FDC status bit 1, with `D0` written in each pass to keep type I status),
  then counts passes of a loop of 400 T states until the next index;
- **the count is the revolution in units of 100 us**: the loop runs from RAM, which has no wait state (below), so
  each pass is 100 us at 4 MHz, and the delay before counting (about 10 ms) is made up by adding 100. It sends the
  count + 100 − 1900 (076C): `64` for 200.0 ms; `FF` if the count + 100 is 1899 or less ("TOO FAST"), `FE` above
  2153 ("TOO SLOW") [routine E24F-E294]. MOTOR shows (1900 + the byte) / 10 ms and passes `5A`-`6E`, 199.0-200.9 ms
  ("ACCEPTABLE LIMITS ARE 199 - 201 ms") [MOTOR 0308-0322, 0432-0446];
- then polls the 480Z (ROM service 3, which pulses DTR and reports a waiting byte [IDC3 0a46]): `AA` ends the
  routine with `AA` in A (the 380Z's way out [MOTOR 05ce]); any other byte restarts it; with none it measures again;
- with no index pulse (no disc), the wait gives up after 65536 polls of 55 T states, 0.9 s, and it sends `00`
  [routine E21C-E229].

Each measurement starts at the index that ended the last, so the drive goes round twice per byte: **one byte every
400 ms** [trace: `64` every 0.4000 s for both drives]. The 480Z never sends `AA`: it reads five bytes per drive for
`T` (keeping the fifth) or one per update for setting up, then **ends the routine with a reset**: it resets its SIO
(which drops RTS), sends `00` at 9600 and reads `5A 00 01` [MOTOR 05e1-0623]. Seen in MAME (`T`, then A and B set up):
`0A`, `0B E200` → `00`, then `64` every 400 ms, five, then the reset; a byte sent just before the reset is simply
lost. MAME's drives turn at exactly 300 rpm, and its IDC gives `64`: **we give `64`**, at the same pace (the next
index from the drive's rotational position, then one revolution, on `link_pause`), and `00` after 0.9 s for an empty
drive or one we don't have (E, F).

**IDC4FT 1.0a** ("480Z Disc Unit Final Test", 21.10.83, 7296 bytes): RM's factory test of the unit, run with "the
IDC SIO4 shorting plug connected" (a loopback on the aux port). Twelve tests in turn; a key at its checklist starts
at test 1, or Line Feed then a number starts at that test [IDC4FT 019e-021b]. A test that passes may repeat (passes
counted at 1C65); a failure prints its message, marks the test `*` and goes on; the summary names the failed ones.
Each piece of code is uploaded to E000 and run (`0B E000`), and what it leaves in A judged [IDC4FT 153f, 154d]; a
480Z-side watchdog (its CTC channel 1, about 4 s) reports "DISC EMT TIMED OUT" if the unit doesn't answer
[IDC4FT 199e-19eb]:

| Test | What the code does | A healthy unit | MAME's IDC |
|---|---|---|---|
| 1 Self test | the 480Z only: ROS 1.2 or later, 64K | — | OK |
| 2 Downloading & RAM, 10 passes | `LD A,02`; 8 to E400 then 2 to EC00, read E400 (the RAM's size); a pseudo-random pattern over E048-E568, read back three times; RAM filled with NOPs from E0BF and run through, checking every register survives (the 480Z first puts the count 0521, for 2K, into the last two [IDC4FT 033f-034a]) | `02` each ("Size = 2k") | `02`, OK |
| 3 CTC, 200 passes | CTC channels 1 and 2 against each other and the 4 MHz clock | `00`; `10`-`12` name a fault [IDC4FT 057b-059e] | `12`, FAILED |
| 4 SIO/RS232, 6 passes | the aux port through the shorting plug: bytes at 300-125000 baud, then the handshake lines | `55`, then `AA` [IDC4FT 0692-06ec] | `20` "RS232 DEAD", FAILED |
| 5 IDC firmware/waits, 10 passes | sums ROM 0000-1FFD against the word at 1FFE, timing the loop with CTC1; then ROM service 0's L; then `11` | `65` [IDC4FT 0910]; L = `4D` | `31` "NO/TOO FEW WAITS", FAILED |
| 6 Motor-on monostable | sets and clears it 20 times through port 0E bit 4, checking port 04 bit 0; then times it with CTC1 (16 ms a count) and sends `40`, the count's low byte, and returns the high | `40 FB 02` after 12.2 s | `42` "MOTOR MONO CLEAR FAULTY", FAILED |
| 7 Init & index pulse | `05`, `01` per drive, `06` per drive (bit 0 must be clear: no 8-inch index; bit 2 gives "TPI = 96" or "48") | ROM commands | OK |
| 8 5" read, 6 passes | `0E` of SD and DD sectors on both sides of both drives, then `09` must show no errors | ROM commands | OK on 48 tpi discs |
| 9 5" write, 10 passes | `10` of random data and `0E` to read it back, on tracks 0 and 38 of all four sides | ROM commands | OK on 48 tpi discs |
| 10 Format and verify | `0C`/`0D` of track 39 on all four sides, then `0D` of track 38 ("singularity") | ROM commands | OK on 48 tpi discs |
| 11 LED/reset | the LED's code (port 0E bit 6 toggled every 106 ms, for ever); the 480Z resets the unit after about 2 ms and wants `5A 00 01` for its `00` | never returns | OK |
| 12 Single drive test | `02` of drive B track 39 | ROM commands | OK |

- **The ROM has a wait state, the RAM none**: inferred from both programs' timings (the schematic's sheet 3 is titled
  "Memory, wait state & internal decode", but its detail isn't legible). Test 5's code [routine E00E-E03D] runs CTC1
  as a timer (prescale 256: a tick every 64 us at 4 MHz, counting down from 256), sums the ROM in a loop of 86 T
  states from RAM with one read from the ROM, 8190 passes, and then wants CTC1 at 1F-22. With no wait state the loop
  takes 704,340 T states, 2751.6 ticks, which leaves CTC1 at about 40: "too few waits" (`31`, as MAME's IDC gives).
  To leave 1F-22 the pass must be 0.93-1.05 T states longer: one wait state, on the ROM read alone. MOTOR's loop,
  all in RAM, is exactly 100 us (400 T states) only with no wait state there.
- **The motor-on monostable** is a 74LS123 (IC21) with R11 220K and C25 150 uF, cleared by SMOTOR (port 0E bit 4)
  [IDC sch sheet 3]: about 0.37 R C = 12.2 s by the LS123's data sheet for a large capacitor (others give 0.45,
  14.9 s); IDC4FT passes 8.0-15.0 s [IDC4FT 0ad2-0ae1]. We give 12.2 s, `40 FB 02` after that long.
- **Service 0** returns HL = `314D` in IDC 3.1 and `5157` in IDC 5.1 [IDC3, IDC5 01f4]. IDC4FT takes L's bit 1 as one
  drive (IDC 5.1, the single-drive units' ROM) and L shifted right three plus `@` as the revision letter, which must
  be `C` or later; it shows "Vers.=" with `11`'s answer [IDC4FT 093b-0986]. We answer `11` as IDC 3.1 (`31`), so
  `4D`: revision I, two drives.
- **On a quad-density disc** tests 8-10 fail on the real IDC too, as MAME's did on the MQ-22f disc (`0E 20 14 04` →
  `10`): IDC4FT never sets the drive byte's bit 6, so an 80-track drive double-steps, for a 48 tpi disc. It wants
  48 tpi discs (it reports the drives' TPI). Our drives don't model the head, so they'd read a QD disc there anyway.
- **What these answers can't show**: everything in the table's "healthy" column for tests 3-6 is what the hardware
  should do, not a measurement: our unit has no CTC, no SIO on the aux port (it is USB), no ROM wait state and no
  monostable. The LED test's LED isn't shown (this version of IDC4FT never asks about it: its "Check LED is
  flashing" strings are unused). The code's side effects on the unit's RAM (patterns, NOPs) aren't kept, as nothing
  reads them back except more uploaded code.

- **Starting at a later test crashes the 480Z** (a bug in IDC4FT 1.0a): test 1 copies the handler for its
  watchdog's interrupt (19C2, 2C bytes) to C000 and points the vector (FC02) at it [IDC4FT 0299-02b5]; Line Feed and
  a number jump past that [IDC4FT 0207-021b, 01ef-0204]. The watchdog (CTC1 interrupting every 16 ms [IDC4FT 199e])
  then runs whatever is at C000: in MAME, `FF` (`RST 38`), and the 480Z stops in its monitor with BREAK (2026-12-21,
  started at test 7). It works only if C000 still holds the handler from an earlier run.

In MAME with two 48 tpi discs (the CP/M system disc with both programs added in A, a blank DD disc in B), run from
test 1: tests 1, 2 and 7-12 pass and 3-6 fail, as in the table (2026-12-21). The MAME comparison covers tests 1-2
(`idc4ft_ram`, cut during test 2) and MOTOR (`motor`). Tests 3-6 can't be compared, as MAME's MQ2 has none of that
hardware, and a run can't reach test 7 without them (above); tests 7-12 send only the ROM's disc commands, which
other scenarios compare (`docs/testing.md`, section 3). The unit tests check our answers against IDC4FT's pass
tests, and the LED code's wait for the reset (`tests/test_idc_routine.c`).

## Open questions

- [x] Which IDC revision: **3.1 (`IDC3-1I`) was in the double-drive units, 5.1 (`IDC5-1J`) in the single-drive
      ones** (owner, 2026-11-21). This is a double-drive unit, so 3.1, which is also MAME's. The ROMs differ in about
      3900 of 8192 bytes; the differences found so far are the version byte (`51`), the drive-type test stepping
      up to 49 times instead of 44, and a drive-byte mask in 0f77 (below). Both give a boot block the firmware
      finds.
- [x] Why the ROS (1.2, on a real 480Z) couldn't load the boot block from the unit at 125000: its receive interrupt
      runs up to 388 us late just after `FF`, and the unit's fourth byte overran its SIO. Fixed by pacing the block,
      two bytes per DTR pulse (2026-11-24; "Framing and baud rate", "Flow control").
- [ ] The drive byte's bits 3, 4 and 7, and bit 6 (inferred as double-step; "The drive byte"). Bits 0–2 and 5 are
      decoded.
- [x] Trace the utilities (`FORMAT`, `VERIFY`, `FASTCOPY`, `COPYFILE`, `SYSGEN`): done, 2026-11-21 ("Commands seen
      so far"). `03` is used (SYSGEN, FASTCOPY); `07`, `09` and `10` are not (DOC sends both, below).
- [x] **Does anything use `0A`/`0B` (code executed inside the unit)?** Not CP/M, the 4MATION loaders, or any of RM's
      utilities above. **Yes, the Prestel software** (2026-12-11): the Telesoftware 3.00 BASIC and Microviewdata 2.0
      load a modem driver for channel A ("Implementation decision"). **And RM's test programs** (2026-12-21), MOTOR and
      IDC4FT ("RM's test programs"), done in C. Still to check: other protected titles.
- [x] **Support the Prestel software's channel-A routine** (the command table under "Implementation decision"):
      2026-12-11, over USB. Not yet tried on a real 480Z.
- [ ] **What the IDC's SIO gives as a 7-bit character's eighth bit** (channel A at 7E1, for the Prestel routine).
      We clear it. If it carries the parity bit, Prestel software that doesn't mask it would see it.
- [x] **How the IDC finds each drive's type** (40 or 80 tracks): **by stepping the head**, each time a disc is
      logged in. It steps in 45 times, then out 44; if the drive's track-0 sensor isn't on at the end (WD1793
      status bit 2), the drive has more than 44 tracks, and it is marked 80-track: IY+1 bit 4, IY+5 = 50h
      [IDC3 0255–0297; IDC5 the same, stepping out 49]. The ROM reads no links for it: port 04 is read once, its
      bit 0, before a drive is selected [IDC3 05ef], which is not a type. (The owner's recollection of links on the
      board isn't borne out by IDC 3.1's ROM, 2026-11-24.) Our device has no head to step, so the type is a setting
      that stands in for the test's result (`drive-a`, `drive-b`): by default it follows the image, 43 cylinders or
      more making an 80-track drive. The 480Z sees the type only in `06`'s answer and the track limit, so it gets
      the same answer as from a real IDC with that drive. Command `09` returns the drive's error counters, not
      its type ("Command table").
- [x] **Switching a drive from double to quad density sends the next seek to the wrong track (an IDC bug; we
      don't reproduce it).** Decided by the owner, 2026-11-21. It leaves stale data; it doesn't break discs.
      - *What happens:* in MAME's quad-density FORMAT (2026-11-21), drive B had last been used in double density
        at cylinder 2, with the head on physical track 4. `0C 41 00` then seeks to cylinder 0 in single steps
        (`TRK 02`, `FDC 18`), so the FM track for cylinder 0 side 0 goes to **physical track 2** (logged in
        MAME's `floppy_image_device::write_flux`). The `0D` verify that follows reads physical track 0. On a used
        disc it finds the old sectors 01–10 and passes, so the disc keeps its old cylinder 0 side 0 (valid FM
        16 × 128, stale data in the system area) except sector 01, which `0F` rewrites. If the track has no good
        sectors, the verify fails (`10`) and FORMAT 4.0E formats it again, now correctly; the disc comes out
        fully formatted (MAME, 2026-11-21: cylinder 0 side 0 emptied first; `0D` gave `10`, then `0C` again, `0D`
        `00`). Physical track 2 is reformatted later, so nothing else is affected. Our link bytes match MAME's
        in the used-disc case; in the blank-track case MAME sends the retry and we don't need one.
      - *Why:* the seek [IDC3 0667–06df] loads the track register with the drive's remembered cylinder (IY+7). It
        doubles both registers only for a 48 tpi disc in an 80-track drive (06bb–06d5: IY+1 bit 4 set, bit 0
        clear, drive byte bit 6 clear). IY+7 doesn't record which way the head got there, and the seek re-homes
        only a drive whose remembered cylinder is 0 [067c–068d]. `0C` re-initialises the drive tables *after*
        its Write Track [031e → 0f86], so the `0D` that follows runs the stepping test and restore, and every
        later seek is right. FORMAT 4.0E's own `06` probe leaves the head at cylinder 2, so quad-density FORMAT
        over a used double-density disc should always hit it.
      - *IDC5 is the same:* its seek routine is byte-for-byte IDC3's. Its other changes are the version byte
        (51), the drive-type test stepping up to 49 times instead of 44 [IDC5 0255, 0261], and a drive-byte mask
        (`AND F9`) in 0f77, which `0C` doesn't use.
      - *What we do:* what was meant to happen. We don't model head position, so `0C` formats the cylinder it
        is asked for, and the disc comes out properly formatted. Nothing relies on the bug, it's an edge case,
        and its only lasting effect is stale data where FORMAT should leave E5, so it's unlikely anyone ever
        noticed. This is a known difference from MAME (and, presumably, from the real unit): the used-disc case
        differs only in those sectors' contents; the blank-track case also differs on the link (MAME's verify
        fails once and FORMAT retries). The MAME comparison `format_qd` (the used-disc case) declares it
        (`differs B 0 0 02-10`). The link bytes and the rest of the disc match MAME's, so our quad-density disc
        is otherwise exactly what MAME's FORMAT leaves. Still worth a check on the real unit: format
        a used DD disc as QD, then read cylinder 0 side 0.
- [x] Dragon World / Flowers of Crystal looping in MAME: solved. The images lack the second sector 08 on cylinder 2
      (see "Copy-protected discs"); the repaired images boot.
- [x] Where on the original track the second sector 08 sits, and the exact interleave. It only mattered if a real
      480Z's loader, against our emulated rotation, failed to reach both copies. It doesn't: on the real 480Z
      (2026-11-23) Flowers of Crystal booted from the repaired IMD, and Dragon World from its IMD and from the HFE
      rebuilt from its flux capture (`docs/acceptance.md`). The exact position on the original disc is still
      unknown, and no longer needed.
- [x] Why the Dragon World HFE is reported to load from a Gotek. Dropped (owner, 2026-11-24): the HFEs rebuilt
      from the flux captures hold both sector 08s and both 29s, match the rebuilt IMDs in all 734 sectors
      (`tests/check_hfe_vs_imd.py`), and load and run, in MAME and on the real 480Z
      (`gw convert --tracks c=0-39:h=0-1 …_rebuilt_300rpm.scp …_rebuilt.hfe::bitrate=250`, Greaseweazle). The old
      HFEs here, synthesised from the incomplete IMDs, lack the second 08 and don't load.
- [x] How logical track numbers map to cylinder and side: the track byte is the cylinder, and the side is bit 0 of the
      drive byte, each side being a CP/M drive of its own (A:/C:, B:/D:; "The drive byte" above, from the user guide
      and the traces, 2026-11-21).
- [x] **The structure of the boot block** (2026-11-24, from IDC 3.1 and 5.1): records of a load address and a
      count (two bytes each, low byte first) and that many bytes, ended by a count of 0, then the 16-bit sum the
      ROS checks ("Framing and baud rate"). IDC 3.1's block is two records: 149 bytes at E000, a start-up stub,
      and 886 at F800, the 480Z's disc driver (IDC 5.1: 149 and 1018). The ROS jumps to E000. The stub hooks the
      driver into the ROS: its jump table over the ROS's vectors at FF6B and FECD–FEFF (so ROS service 48, the
      disc call that the CP/M BIOS makes with IX at a parameter block, goes to the driver), its own receive
      interrupt in the SIO's vectors (FC14, FC16), and a hook for the ROS's `B` and `X` commands (FF39). The driver
      takes received bytes into a 256-byte ring at E000, over the stub.
- [ ] **Why the real 480Z sends with the unit's CTS down** (2026-11-28, issue #1). Its disc driver sets channel B's
      WR3 to `E1`, auto enables, so its transmitter should wait for CTS. Yet it sent a whole record while the Pico
      held CTS (GP6, through the transceiver to socket pin 5) deasserted for 12.6 ms. Possibilities: socket pin 5
      doesn't reach the 480Z's CTS on this lead, the level there doesn't follow GP6, or the SIO sends anyway. To check
      with a meter: socket pin 5 while the unit works on the card. The unit no longer depends on it.
- [x] **The 480Z side: its timeouts** (2026-11-24, from ROS 1.2D, its CP/M BIOS and IDC 3.1's boot block). Only
      the ROS has one, and only while it loads the boot block: each byte, from the go-fast reply to the checksum,
      gets 256 calls of its "is a byte waiting?" service (2F) [ROS 1.2D 3eea–3ef2 for the first, 078e for the
      rest]. That is **144.2 ms** on ROS 1.2D, measured in MAME's `rm480za` with no unit (`00` sent, then
      "Disc Error" 144.2 ms later, with no retry); 144–145 ms on ROS 2.2B (`rm480z`). After that the 480Z's disc
      driver is the boot block's, and it has **no timeout**: it waits for each byte (f816) and for its transmitter
      (f828) for as long as it takes [IDC3 boot block]. So a slow or silent unit makes CP/M wait, not fail, until
      the 480Z is reset; MAME's 480Z waited 4.15 s for a slow FORMAT and 2 s for slow writes. Its one timed wait
      is after a parity error in a record it receives: it discards bytes until 256 polls in a row find none, then
      sends `FF` for the record again (f8d8). The CP/M BIOS doesn't time the link itself: it goes through
      service 48. RTS and DTR: "Flow control". Not checked on the real 480Z, whose ROS is the same 1.2D.
- [x] Image formats and geometries: IMD and HFE (v1 writable, v3 read-only), FM track 0 with DD or QD data tracks,
      40 or 80 cylinders, one or two sides (`docs/sd-card.md`; blank ones from `tools/imd/make_blank.py`).
- [x] A record written (`03`/`04`) to a sector that isn't on the disc (MAME, 2026-11-21): the IDC takes it into its
      buffer; the fourth record of the sector writes it and answers `10`. A part-written buffer fails on `08` with
      `11` [IDC3 112a, 109f]. Implemented; the `missing_sector` scenario matches.
- [ ] Record mapping for MFM on track 0, and what the IDC does with record 0 (see "Parameter bytes").
- [ ] **8-inch drives** (2026-12-21; "8-inch drives"): read from the ROM, and seen working in MAME with 8-inch
      drives added to its MQ2: `480ZSYS`'s CP/M reads and writes our 8-inch SD and DD discs, through the real IDC
      ROM and through our core alike (`eight_inch_sd`, `eight_inch_dd`), and so do the MQ-22f system disc's
      (`eight_inch_mq22f_dd`) and an IBM 3740 disc, DRI's MP/M II (`eight_inch_ibm`). The same with the Pico in the
      loop. **On a real 480Z** (2026-12-21): 8-inch FM images read fine (MP/M II disc 2, "8-inch drives"). Still to
      check: RM's own 8-inch discs, when we have them, and an 8-inch DD image on a real 480Z. `0D` bit 0 does clock
      the FDC at 2 MHz (2026-12-21, from the IDC's circuit diagram, sheets 3 and 4: "8-inch drives").
- [ ] **A record that lies past the end of its sector** (2026-12-20): an image whose sectors are shorter than RM's,
      such as MFM with 256-byte sectors, where records 3 and 4 of each 512-byte buffer have no bytes on the disc.
      What the IDC does then isn't known: the WD1793 would read or write only the sector's own length. We answer
      such a record as a missing sector (`10`: a read at once, a write when its buffer completes or is written
      back), and leave the rest of the track alone (`src/core/idc_disk.c`, `sector_status`). Commands `0E`, `0F`
      and `10` take a sector whole, by its own length, and are unchanged. RM's 5¼-inch formats never have such sectors;
      8-inch MFM's 256-byte sectors go two to a buffer ("8-inch drives"), so they don't either, once supported.

## Tracing with MAME

`tools/mame/mq2trace.lua` taps the MQ2 CPU's I/O space in MAME's `rm480z` driver. It logs link bytes, baud changes and
FDC activity, and can type keys on the 480Z. It runs without opening a window:

```
cp image.imd /tmp/work.imd     # MAME may write to the image, so use a copy
MQ2_KEYS="2.0:b B" MQ2_SNAP=29 SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  $RMFE_MAME rm480z -rompath background-docs/mame-romsets -flop1 /tmp/work.imd \
  -autoboot_script tools/mame/mq2trace.lua -video none -sound none -nothrottle \
  -seconds_to_run 30 -skip_gameinfo > trace.txt
tools/mame/summarise.py trace.txt          # add --hw for FDC/drive-select detail, --full for every byte
```

With `rmfe_link` in the port instead (`-rs232 rmfe_link`, a real unit through `tools/mame/link_bridge.py`), there
is no MQ2 to tap: the script only types keys and takes snapshots, and the device logs the link itself to
`RMFE_LINK_LOG`, from the 480Z's side, with the same `RX`/`TX` names (`docs/testing.md` section 4).

`tools/mame/keys.py` types shifted symbols (`=`, `*`, …) as `Shift+<key>`, which `mq2trace.lua` turns into Shift
pressed 50 ms before the key (pressed together, the 480Z sees the unshifted key). `MQ2_SNAP` snapshots work
headless (`snap/rm480z/*.png` under MAME's working directory). An image file MAME can't write is mounted
write-protected. **MAME saves a 40-track image in its 80-track drives' geometry**: disc cylinder c is written at
cylinder 2c, the odd cylinders blank.

**MAME's rotation** (needed to compare the 4MATION loaders): a drive's index passes when the IDC first selects it
(`rm_mq2.cpp` port0_w → `floppy.cpp` mon_w starts the revolution clock) and every 0.2 s after; MAME lays an IMD track
out with standard IBM gaps (`flopimg.cpp` build_pc_track_mfm/fm). Measured in a trace: every read of the k-th
sector of a 9 × 512 track returns at the same phase, 0.0503 + 0.10464k of a turn after the first select time, plus
about 80 µs of IDC work.

`$RMFE_MAME` is a single-driver build of MAME, made in MAME's source tree with
`make SUBTARGET=rm480z SOURCES=src/mame/rm/rm480z.cpp -j$(nproc)`. Keys are pressed by ioport field name (for example
`b B` or `Carriage Return`), because this driver doesn't support MAME's natural keyboard.

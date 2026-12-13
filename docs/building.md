# Building and testing

For changing the firmware, or building it yourself. To install a release instead, see [firmware.md](firmware.md).

## Building the firmware

You need the [Pico SDK](https://github.com/raspberrypi/pico-sdk) 2.x (`PICO_SDK_PATH` set, or
`-DPICO_SDK_PATH=…`), `arm-none-eabi-gcc`, CMake and Ninja. The board is the Pico 2 (`PICO_BOARD=pico2`, the
default here). Releases are built with pico-sdk 2.3.1 and Ubuntu's `arm-none-eabi-gcc` 14.2.rel1, as GitHub's CI
does ([`.github/workflows/firmware.yml`](../.github/workflows/firmware.yml)); with the same two, a build gives the
release's files byte for byte.

```
cmake -S . -B build -G Ninja
ninja -C build                    # build/rmfloppyemulator.uf2 and .elf
```

The version is set in one place, `src/core/version.h`. Warnings are errors.

## Testing

Four levels, all described in [testing.md](testing.md):

1. **Unit tests** of the hardware-independent code (`src/core`, `src/flux`), on the PC with the address and
   undefined-behaviour sanitizers, and again on the Pico 2 itself.
2. **A comparison with MAME** running the real IDC firmware: the same commands must give the same bytes back.
3. **Hardware-in-the-loop tests:** a USB serial adapter plays the 480Z on the link's pins, and MAME's 480Z can use
   the real unit as its disc unit.
4. **A checklist on a real 480Z** before each release ([acceptance.md](acceptance.md)).

The unit tests on the PC:

```
cmake -S tests -B build-tests -G Ninja
ninja -C build-tests && ctest --test-dir build-tests --output-on-failure
```

Some tests need RM material that can't be in the repository (ROM images, real disc images, MAME traces), in a
`testdata/` folder of your own ([testing.md](testing.md), section 5). They fail without it, rather than pass
silently: run `ctest -LE realdata` to leave out the ones labelled `realdata`. Disc-format tests also run on
synthetic discs built in memory, which need nothing. GitHub's CI, which has no `testdata/`, builds the tests with
`-DRMFE_WITHOUT_TESTDATA=ON`, so the unit tests that need it report IGNORE by name.

On the Pico 2, flash and restart it as `tests/pico/run_on_target.py` does, never with OpenOCD's own `reset`
([testing.md](testing.md), "Resetting the Pico 2").

## How the code is written

[coding.md](coding.md) has the rules: the hardware-independent core never touches the Pico SDK and is
deterministic, so it can be tested on a PC; `src/flux` is a self-contained library; `src/pico` is kept thin.
[how-it-works.md](how-it-works.md) explains the design in plain terms.

## The manual

The PDF manual is made from the documents for using the unit and how it works (`tools/manual/build.py`, which
lists them, and `tools/manual/template.typ`, its layout). It needs [pandoc](https://pandoc.org) 3.1.2 or later and
[Typst](https://typst.app):

```
tools/manual/build.py rmfloppyemulator-manual.pdf
```

Links between the documents become links inside the PDF, and links to anything else go to GitHub; a link into the
manual that lands on no heading stops the build. GitHub's CI builds it (`.github/workflows/manual.yml`) whenever a
document changes, and a release attaches that PDF.

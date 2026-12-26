# bluepill-tests

Test firmware for "Blue Pill" boards with an STM32F103C8T6, or with whatever chip is
really on them.

> **Status:** preliminary. Everything here was measured on a few boards at room
> temperature. No guarantees.

| Firmware | Question it answers |
|---|---|
| [bluepill-id](bluepill-id/) | Is this a genuine ST chip? Readable from the LED alone. |
| [bluepill-speed](bluepill-speed/) | How fast does the chip run before it fails? |
| bluepill-longrun, in [bluepill-speed](bluepill-speed/) | Does it run at one clock for days without errors? |
| bluepill-flash, in [bluepill-speed](bluepill-speed/) | Does it read, erase and write its flash correctly at high clocks? |

They were written to find out which chips and clocks are suitable for
[zqclock](https://github.com/ksjh/zqclock), but do not depend on it.

**Clocks above 72 MHz are outside ST's specification.** Use test boards only. Flashing
replaces the program on the board, so [read it first](notes/read-original-flash.md) if
you want to keep it.

## Use

Download the binaries of the
[latest build](https://github.com/ksjh/bluepill-tests/releases/tag/latest). They are
built by GitHub from the current source code, after all tests on simulated chips have
passed. Then, with an ST-LINK:

```
st-flash --reset write bluepill-id.bin 0x08000000
```

Then unplug the ST-LINK and power the board over USB. bluepill-id: 2 s on, 0.25 s off
means that all checks passed, fast flicker means fake. The report comes out of PA9 at
115200 baud, 8N1.

There are no version numbers. The first line of each report shows the git commit of the
firmware, for example `== bluepill-id == c8d12b0`. Please include it when you report a
result. `-dirty` means that the firmware was built from changed files.

To build it yourself: `make -C bluepill-id` or `make -C bluepill-speed`. This needs
`arm-none-eabi-gcc`. The measurements were made with version 13.2; another version gives
slightly different CoreMark results.

## Findings so far

| Board | bluepill-id | Flash, 2 wait states | Flash, 3 wait states |
|---|---|---|---|
| Older Blue Pill, STM32F103C8T6 | genuine | 104 MHz (CoreMark only) | 120 MHz (CoreMark only) |
| Eastardyn, new | genuine | 96 MHz, wrong reads at 104 | 120 MHz |
| HZWDONE, PCB marking V218/936 | fake, probably a 2514F062 | wait states have no effect | 256 MHz (CoreMark only) |

- **3 flash wait states work on both genuine chips.** ST lists the setting as reserved.
- **CoreMark misses flash errors.** At 104 MHz with 2 wait states, erased flash was read
  wrongly on the Eastardyn, although CoreMark passed.
- **The boot ROM checksum does not prove a genuine chip.** Three chips that appear
  genuine have three different ones.
- **The HZWDONE board ran at 256 MHz for 20 h** without errors in the flash and RAM tests.

Details are in the README of each directory. Open questions: [notes/status.md](notes/status.md).

## Credits and licences

The code was written by Claude (Anthropic) for ksjh, who ran all measurements. It is
licensed under GPL-3.0-or-later, see [LICENSE](LICENSE). Exceptions and sources:

- `bluepill-speed/coremark/`: CoreMark by EEMBC, unmodified, Apache 2.0. The use of the
  name is subject to `bluepill-speed/coremark/LICENSE.md`.
- Clock set-up and RAM unlocking of the 2514F062 follow
  [Saco-de-patatas/2514F062-Template](https://github.com/Saco-de-patatas/2514F062-Template)
  (Apache 2.0). The PLL bit was found by André of blaatschaap.be.

The text of the Apache licence is in [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt).

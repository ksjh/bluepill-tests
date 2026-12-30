# bluepill-tests

Test firmware for "Blue Pill" boards with an STM32F103C8T6, or with whatever chip is
really on them.

> **Status:** preliminary. Everything here was measured on a few boards at room
> temperature. No guarantees.

| Firmware | Question it answers |
|---|---|
| [bluepill-id](bluepill-id/) | Is this a genuine ST chip? Readable from the LED alone. |
| bluepill-id-hil, in [bluepill-id](bluepill-id/) | The same for an automated test bench. Also checks an external 10 MHz clock, if the board has one instead of its 8 MHz crystal, and uses it to test the flash at 100 and 110 MHz. |
| [bluepill-speed](bluepill-speed/) | How fast does the chip run before it fails? |
| bluepill-longrun, in [bluepill-speed](bluepill-speed/) | Does it run at one clock for days without errors? |
| bluepill-flash, in [bluepill-speed](bluepill-speed/) | Does it read, erase and write its flash correctly at high clocks? |

They were written to find out which chips and clocks are suitable for
[zqclock](https://github.com/ksjh/zqclock), but do not depend on it.

The code and the documentation were written with an AI (Claude by Anthropic), which is why
it appears as the author of the commits. The measurements were made by ksjh on real boards.

**Clocks above 72 MHz are outside ST's specification.** Use test boards only. Flashing
replaces the program on the board, so [read it first](notes/read-original-flash.md) if
you want to keep it.

## Use

Download the binaries of the
[latest build](https://github.com/ksjh/bluepill-tests/releases/tag/latest). They are
built by GitHub from the current source code, after all tests on simulated chips have
passed. The release is only replaced when the firmware changes, so it can be older than the
last commit here. Then, with an ST-LINK:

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
| First EstarDyn | passes all checks | 96 MHz, wrong reads at 104 MHz | 120 MHz |
| Second EstarDyn | passes all checks | 100 MHz, wrong reads at 110 MHz | 110 MHz, with CoreMark 120 MHz |
| Third EstarDyn | passes all checks | 96 MHz, wrong reads at 104 MHz | 112 MHz, crash at 120 MHz |
| Old Blue Pill, seller unknown | passes all checks | 104 MHz, not tested higher | 120 MHz |
| MAKERSHOP board (eBay), listed with a CKS32F103C8T6 | passes all checks | 104 MHz, not tested higher | 120 MHz |
| First HZWDONE, PCB marking V218/936 | not an ST chip according to these checks, probably from the MH2103A family | 256 MHz with CoreMark, stricter test not done | not tested, wait states have no effect |
| Second HZWDONE, PCB marking V218/936 | the same result as the first | 256 MHz | not tested, wait states have no effect |

All EstarDyn boards come from the AliExpress shop of that name. There is also a shop called
Eastardyn with the same logo and similar products. Whether its boards are the same is not
known.

These are the highest clocks without errors. The next boards of the same name may carry
other chips, so check your own.

- **3 flash wait states work on the five boards tested with an apparently genuine chip.**
  ST lists the setting as reserved.
- **100 MHz with 2 wait states has little margin.** The first and third EstarDyn had wrong
  reads at 104 MHz, the second one at 110 MHz. Two boards with chips from
  other lots, the old Blue Pill and the MAKERSHOP board, had none at 104 MHz. With 3 wait states,
  there were none up to 110 MHz on all five.
- **The chip can differ from the listing.** The MAKERSHOP board was listed with a CKS32F103C8T6.
  The chip on this one board is marked STM32F103C8T6 and passes all checks. Details:
  [bluepill-id](bluepill-id/#measured-chips).
- **Too few wait states can go unnoticed.** At 104 MHz, the third EstarDyn did not crash, but
  read almost everything wrongly, and in one of two runs it also wrote wrong data.
- **CoreMark misses flash errors.** At 104 MHz with 2 wait states, erased flash was read
  wrongly on the first EstarDyn, although CoreMark passed.
- **The three EstarDyn boards have the same boot loader.** Behind it, each chip has its own
  values, which look like an undocumented factory calibration of the temperature sensor.
- **The HZWDONE boards have twice the RAM they show.** After unlocking, 64 KiB instead of 32
  worked on the board tested, plus 1 KiB elsewhere.
- **The first HZWDONE board ran at 256 MHz for 122 h** without errors in the flash, RAM and timer
  tests. The flash test there was CoreMark. The second board passed the stricter one, which
  takes only a few seconds, also at 256 MHz. This is overclocking: the AIR32F103,
  which belongs to the same family, is
  [advertised](https://www.cnx-software.com/2022/11/21/air32f103-is-a-clone-of-stm32f103-clocked-at-up-to-216-mhz/)
  for up to 216 MHz.

Details are in the README of each directory. Open questions: [notes/status.md](notes/status.md).

## Report your board

Results from other boards are welcome, also if everything passes. Please use the
[form for board reports](https://github.com/ksjh/bluepill-tests/issues/new?template=board-report.yml).

## Credits and licences

The code was written by Claude (Anthropic) for ksjh, who ran all measurements. It is
licensed under GPL-3.0-or-later, see [LICENSE](LICENSE). Exceptions and sources:

- `bluepill-speed/coremark/`: CoreMark by EEMBC, unmodified, Apache 2.0. The use of the
  name is subject to `bluepill-speed/coremark/LICENSE.md`. CoreMark is a registered
  trademark of EEMBC. The scores shown here are not official CoreMark results.
- Clock set-up and RAM unlocking of the MH2103A family follow
  [Saco-de-patatas/2514F062-Template](https://github.com/Saco-de-patatas/2514F062-Template)
  (Apache 2.0). The PLL bit was found by André of blaatschaap.be.

The text of the Apache licence is in [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt).

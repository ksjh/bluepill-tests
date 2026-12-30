# bluepill-id

Test firmware that checks whether a Blue Pill carries a genuine ST
STM32F103C8/CB. The result is shown on the LED (PC13).

| LED | Meaning |
|---|---|
| 2 s on, 0.25 s off | **Genuine**: all checks passed |
| Fast flicker, 10 Hz | **Fake**, or not a C8/CB: at least one check failed |
| Three short flashes, 1 s pause | **Unsure**: unplug the debug probe, power-cycle |
| Constantly on or off, or slow 1 Hz blinking | The test is not running: no verdict |

If "unsure" remains after a power cycle without a debug probe, do not treat the
chip as genuine.

## Use

1. Set BOOT0 to 0 and flash: `make flash`. This accepts every debug ID, also
   those of clones.
2. Disconnect the ST-LINK completely and power the board over USB.
3. Read the LED.

Flashing replaces the firmware on the board.

For the report, connect a 3.3 V USB serial adapter: PA9 to RX, GND to GND,
115200 8N1. The report repeats every 5 s and ends with `VERDICT: GENUINE`,
`VERDICT: FAKE` or `VERDICT: UNSURE`.

## Checks

| Check | Genuine | If different |
|---|---|---|
| CPUID | `0x411FC231` (Cortex-M3 r1p1) | Fake |
| CoreSight ROM table | ST (JEP106 0x20), part 0x410 | Fake |
| Flash size register | 64 or 128 KiB | Fake |
| RAM size | 20 KiB | Fake |
| Cortex-M4 instructions (DSP, FPU) | Not supported | Fake |
| DBGMCU_IDCODE read by software | 0 (ST erratum) | Unsure |

UID, two checksums of the boot ROM, and whether flash above
64 KiB is readable are reported but do not affect the verdict. The clone name in
the report is only a guess.

The report also shows:

- **boot code:** a CRC-32 of ST's boot loader, the first `0x7C8` bytes from `0x1FFFF000`. The
  same number means the same boot loader.
- **factory:** the four 16-bit values behind it, which differ from chip to chip. 65535 means
  blank. See [Measured chips](#measured-chips).
- **boot ROM:** a CRC-32 of both together, `0x7D0` bytes. It is only useful to recognise a
  known chip of the MH2103A family, which has `0xF95C9F8B`. On genuine chips, it differs from chip to chip.
- **priorities:** how many interrupt priority bits the chip has. ST has 4. With 3
  bits, priorities 0 and 1 are the same level, so use 0, 2, 4 ... for code that
  must run on both.
- **flash wait:** how much longer reading the flash takes with 2 wait states than with none.
  Measured: +33 % on the third EstarDyn and the MAKERSHOP board, +0 % on the second
  HZWDONE, which ignores this setting. According to published measurements, GD32, HK32 and CH32 ignore it too, but CS32,
  APM32 and MM32 do not. So a higher value does not prove that the chip is genuine.
- **hidden RAM:** only on a chip with this known boot ROM. The
  hidden RAM is unlocked through undocumented registers, and every word of it is
  tested. The RAM size check above uses the size before unlocking.

## For an automated test bench (HIL)

`bluepill-id-hil.bin` runs the same checks. It also measures the external clock and tests
whether the flash is fast enough for 100 MHz. It is made for a test bench for [zqclock](https://github.com/ksjh/zqclock), whose host port and
10 MHz clock it uses. It never erases or writes flash itself. Flashing it replaces only
the first pages, so settings at the end of the flash stay as they are.

- **Port:** PA2 (USART2 TX), 9600 baud, 8N1. PA3 is not used.
- **Timing:** the first report starts about 2 s after the reset, or 6 s without a clock.
  Reports repeat after a pause of 5 s plus the time for the measurement. The clock is measured anew
  each time, so a loose contact shows up. A time limit of 30 s for one complete report is
  enough.
- **Watchdog:** it resets the chip after about 2 s if a test hangs. Once started, it runs
  until the next reset. A debugger that stops the CPU must stop the watchdog as well, as
  OpenOCD does.

```
BEGIN;bluepill-id;801ce15
CHECK;cpuid;PASS;0x411FC231
CHECK;rom_table;PASS;0x00000A0410
CHECK;flash_kib;PASS;128
CHECK;ram_kib;PASS;20
CHECK;no_cortex_m4;PASS;dsp=no,fpu=no
CHECK;idcode;PASS;0x00000000
CHECK;hse;PASS;bypass
INFO;hse_bypass;start_us=146,min_khz=9975,max_khz=9977
INFO;hse_crystal;start_us=146,min_khz=9974,max_khz=9977
INFO;flash_ws;ws2=10240,ws3=11264,third=yes
INFO;flash_blank;9890
INFO;flash_100mhz_ws2;passes=10,bad=0
INFO;flash_100mhz_ws3;passes=10,bad=0
INFO;flash_110mhz_ws2;passes=10,bad=10
INFO;flash_110mhz_ws3;passes=10,bad=0
INFO;debugger;off
INFO;uid;0123456789ABCDEF01234567
INFO;boot_rom_crc;0x7B399735
INFO;boot_code_crc;0x46A2ED83
INFO;factory_values;1712,1486,65535,1284
INFO;priority_bits;4
INFO;verdict;GENUINE
STATUS: OK
```

(A real report of the second EstarDyn board, 2026-12-28. The uid is made up. `boot_code_crc` and
`factory_values` were added to the firmware later, and are calculated here.)

- **`CHECK;<name>;<result>;<value>`**: the result is `PASS`, `FAIL` or `UNCLEAR`.
- **`INFO;<name>;<value>`**: measured, but not judged. New names may be added.
- **`STATUS: ERRORS`** if at least one check is `FAIL`, otherwise `STATUS: OK`. A
  report is complete only if it has both `BEGIN` and `STATUS`.
- **`idcode` is `UNCLEAR`** if a debugger is active or was active since the last
  power-on. This does not count as an error in `STATUS`. A reset does not clear it.

Recommended order for a test bench, so that the ST-LINK has no influence:

1. Flash without starting the firmware.
2. Switch the unit off and on. The ST-LINK must have no power at that moment, for example
   through a switched USB port. It may come back afterwards, because `idcode` is only read
   once, right after the start.
3. Wait for the next `BEGIN` and read up to `STATUS`. The first report may be lost if the
   serial adapter was off as well.
4. Require `PASS` for every check. `idcode` still `UNCLEAR` means that the ST-LINK was not
   isolated, or that the chip is a good clone.

`hse` shows the mode in which 10 MHz arrive. The limits are 9 and 11 MHz, for each of ten
measurements of 50 ms:

| hse_bypass | hse_crystal | Result | Meaning |
|---|---|---|---|
| 10 MHz | any | `PASS;bypass` | The signal at OSC_IN is strong enough |
| not started | 10 MHz | `UNCLEAR;crystal` | The signal is weak, but the crystal oscillator follows it |
| not started | 8 MHz | `FAIL;none` | The board's own crystal runs, the 10 MHz do not get through |
| not started | not started | `FAIL;none` | Nothing arrives, or the crystal is not connected |
| min and max differ clearly, or 0 | the same | `FAIL;none` | The clock drops out: loose contact or too little signal |

If only crystal mode works, the result is `UNCLEAR`, because a steady frequency there does
not prove a good clock: the measurement does not notice single lost cycles.

The reference is the internal oscillator, which is only accurate to about 1 %. The
expected frequency is `EXPECTED_HSE_KHZ` in `clock.h`.

### Flash at 100 and 110 MHz

These lines are only measurements and do not change `STATUS`. They only read the flash,
always the first 64 KiB.

| Line | Meaning |
|---|---|
| `flash_ws` | CPU cycles for the same 1024 reads at 8 MHz with 2 and with 3 wait states. `third=yes` if the third one costs at least 3 % more time |
| `flash_blank` | How many of the 32768 16-bit values are `0xFFFF`. Erased flash is the first to be read wrongly, so with 0 here, "no errors" would mean little |
| `flash_100mhz_ws2`, `_ws3` | The flash is read 10 times at 100 MHz, made from the external 10 MHz. `bad` is the number of passes whose CRC-32 differs from the one at 8 MHz |
| `flash_110mhz_ws2` | The same at 110 MHz. Errors are expected here. If there are none, the test may not be sensitive enough |
| `flash_110mhz_ws3` | Shows whether 3 wait states still have 10 % margin |

Instead of the numbers, a line can say:

- **`skipped`**: `hse` is not `PASS`, a third wait state has no effect (only the `ws3` lines),
  the chip has the known boot ROM of the MH2103A family and needs its own clock routine, or it
  has less than 64 KiB of flash.
- **`no_clock`**: the PLL did not start.
- **`crashed`**: the chip hung in this test, or the external clock stopped, and the watchdog
  reset the chip. The test is left out until the next power-on or press of the reset
  button. If every line says `crashed`, it is not known which test it was.

After a crash, all checks are repeated, including `idcode`. If a debugger was connected
in the meantime, `idcode` may be `UNCLEAR`.

During a test, everything runs from RAM with the interrupts off, because the flash may be
too slow for the program itself. The test runs at the temperature the chip has just then
and says nothing about a warm case.

In the report above, 2 wait states were enough at 100 MHz, but not at 110 MHz, where every
pass had errors. With 3 wait states there were none at either clock.

## Measured chips

Other boards of the same name may carry other chips.

| Board | CPUID | ROM table | Flash / RAM | IDCODE | UID | Priority bits | Boot ROM CRC-32 |
|---|---|---|---|---|---|---|---|
| First EstarDyn, passes all checks | `0x411FC231` | `0x00000A0410` | 128 / 20 KiB | 0 | unique, lot code as text | 4 | `0xBA7221E9` |
| Second EstarDyn, same lot code, marked `MYS 877`, passes all checks | `0x411FC231` | `0x00000A0410` | 128 / 20 KiB | 0 | unique, lot code as text | 4 | `0x7B399735` |
| Third EstarDyn, same lot code, marked `992KA 95`, `MYS 877`, passes all checks | `0x411FC231` | `0x00000A0410` | 128 / 20 KiB | 0 | unique, lot code as text | 4 | `0x7E0886A7` |
| Old Blue Pill, seller unknown, marked `GH21N 93`, `CHN 701`, passes all checks | `0x411FC231` | `0x00000A0410` | 128 / 20 KiB | 0 | unique, no lot code as text | 4 | `0x99DBAEA3` |
| MAKERSHOP board (eBay), listed with a CKS32F103C8T6, marked `STM32 F103C8T6`, `GQ23P 1693`, `CHN GQ325`, passes all checks | `0x411FC231` | `0x00000A0410` | 64 / 20 KiB | 0 | unique | 4 | `0x99DBAEA3` |
| First HZWDONE, PCB marking V218/936 | `0x412FC230` | `0x00000A0410` (copies ST) | 128 / 32 KiB | `0x20030410` | zero | not measured yet | `0xF95C9F8B` |
| Second HZWDONE, PCB marking V218/936 again, marked `STM32 F103C8T6`, `992KA 95`, `MYS 507` and with the ST logo | `0x412FC230` | `0x00000A0410` (copies ST) | 128 / 32 KiB, 64 + 1 KiB after unlocking | `0x20030410` | zero | 4 | `0xF95C9F8B` |

The marking `MYS 877` on the second and third EstarDyn is odd: ST's date codes consist of the
last digit of the year and the week, and there is no week 77. The chips may have been
relabelled. The checks cannot detect that, they only show what is inside. The code `701` of the
old Blue Pill is a normal one: week 1, probably of 2017. So is the code `325` of the MAKERSHOP
board: week 25, probably of 2023.

**The MAKERSHOP board** was bought on eBay from the seller MAKERSHOP and came in a bag with the
label "MAKERSHOP.DE". The listing said "Board Cortex-M3 3,3V CKS32F103C8T6 kompatibel mit
STM32F103C8T6" (compatible with). The chip on this board matches an ST chip, not the published
descriptions of a CKS32F103:

| | This board | CKS32F103, published |
|---|---|---|
| CPUID | `0x411FC231` | [`0x412FC231`](https://www.usenix.org/system/files/woot20-paper-obermaier.pdf) |
| Debug port, read with OpenOCD | `0x1BA01477` | [`0x2BA01477`](https://www.usenix.org/system/files/woot20-paper-obermaier.pdf) |
| ROM table | ID of ST | [no company code](https://www.blaatschaap.be/identifying-32f103-clones/) |

Only one board was tested. Others from the same listing may carry another chip.

**The marking does not show whether a chip is genuine.** The second HZWDONE board is not an ST
chip according to these checks, but it carries the ST logo and the same line `992KA 95` as the
third EstarDyn. Its date code is even a possible one (week 7), while that of the EstarDyn is not.

Neither checksum shows whether a chip is genuine. They only tell boot loaders apart:

| Board | boot code | factory |
|---|---|---|
| First EstarDyn | `0x46A2ED83` | 1740 1487 65535 1312 |
| Second EstarDyn | `0x46A2ED83` (calculated) | 1712 1486 65535 1284 (calculated) |
| Third EstarDyn | `0x46A2ED83` | 1732 1487 65535 1304 |
| Old Blue Pill | `0x29D45BB7` | 65535 65535 65535 65535 |
| MAKERSHOP board | `0x29D45BB7` | 65535 65535 65535 65535 |
| Second HZWDONE | `0x21237B6D` | 65535 65535 65535 65535 |

The values of the first and third EstarDyn, the old Blue Pill, the MAKERSHOP board
and the second HZWDONE come from their reports. Those of the second EstarDyn were
calculated from its boot ROM
checksum: with the same boot loader and these values, exactly that checksum comes out. The
same calculation gave the right values for the third board before they were read.

The factory values look like calibration data, as ST documents them for newer series:

1. temperature sensor at room temperature
2. internal reference voltage: 1487 means 1.2 V with a 3.3 V supply
3. blank
4. temperature sensor about 80 degrees warmer. The difference to the first value is 428 on
   all three boards, so it was probably calculated and not measured.

This is a guess from their size. ST describes no such values for the STM32F1 series.

The HZWDONE boards probably carry a chip of the **MH2103A family** (Megahunt). On Blue Pills,
these chips are marked STM32F103C8T6. Public sources:

- [A fake STM32F103C8T6](https://www.richis-lab.de/STM32_12.htm) contained the same dies as a
  [MH2103ACBT6](https://www.richis-lab.de/STM32_11.htm), which has 128 KiB flash and 32 KiB
  RAM.
- [A chip marked 2514F062](https://www.richis-lab.de/STM32_13.htm) works very similarly. It has
  a smaller die, and its maker is not known. This marking is known from
  [cheap debug probes](https://github.com/Saco-de-patatas/2514F062-Template), not from
  Blue Pills.

Which of the two dies is on the HZWDONE boards is not known. The firmware recognises only one
boot ROM, not every chip of the family.

## Limits

- All checks have run on five chips that pass and two that do not.
- "Genuine" means that all checks passed. "Fake" means that the chip is not a C8/CB made
  by ST, whatever its marking says.
- It detects known clones. A chip that copies all these values would pass.
- It cannot detect used or relabelled genuine ST chips.
- Genuine low-density parts (C4/C6) also give the verdict `FAKE`, because they
  are not a C8/CB. The report then names them as a likely ST low-density part.
- The hidden RAM test has run on one board. Every word was right, but nobody knows why the
  vendor locked this RAM.
- "flash wait" has only run on three boards so far. It does not affect the verdict.
- The HIL version has run on one test bench, its flash test on one board. The watchdog that
  ends a test that hangs has only been needed on simulated chips so far.

## Build

`make` needs `arm-none-eabi-gcc`. `make test` needs only a host C compiler.
`make test-firmware` runs the firmware on simulated chips and needs the Python
package `unicorn`.

RAM unlock sequence: github.com/Saco-de-patatas/2514F062-Template (Apache 2.0). Which
clones ignore wait states: [measurements](https://www.blaatschaap.be/wait-a-microsecond-part-2/)
by André of blaatschaap.be, who also found how to
[recognise an APM32 or a CH32](https://www.blaatschaap.be/identifying-32f103-clones/).

The code was written by Claude (Anthropic). License: GPL-3.0-or-later.

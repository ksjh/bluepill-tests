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

UID, a CRC-32 of the boot ROM (first 0x7D0 bytes), and whether flash above
64 KiB is readable are reported but do not affect the verdict. The clone name in
the report is only a guess.

The report also shows:

- **priorities:** how many interrupt priority bits the chip has. ST has 4. With 3
  bits, priorities 0 and 1 are the same level, so use 0, 2, 4 ... for code that
  must run on both.
- **hidden RAM:** only on a 2514F062, recognised by its boot ROM checksum. The
  hidden RAM is unlocked through undocumented registers, and every word of it is
  tested. The RAM size check above uses the size before unlocking.

## Measured chips

| Board | CPUID | ROM table | Flash / RAM | IDCODE | UID | Priority bits | Boot ROM CRC-32 |
|---|---|---|---|---|---|---|---|
| Older Blue Pill, marked STM32F103C8T6, date code probably 827 (week 27, 2018), passes all checks | `0x411FC231` | `0x00000A0410` | 128 / 20 KiB | 0 | unique | 4 | `0x7B399735` |
| Eastardyn, new board, passes all checks | `0x411FC231` | `0x00000A0410` | 128 / 20 KiB | 0 | unique, lot code as text | 4 | `0xBA7221E9` |
| HZWDONE, PCB marking V218/936 | `0x412FC230` | `0x00000A0410` (copies ST) | 128 / 32 KiB | `0x20030410` | zero | not measured yet | `0xF95C9F8B` |

The boot ROM checksum does not show whether a chip is genuine: genuine chips have
different versions. A third board, with a chip ID that looks like ST's, has
`0x99DBAEA3`.

The HZWDONE board probably carries the Megahunt variant known as 2514F062: published reports
describe 128 KiB flash, 32 KiB RAM and a zero UID. The chip type is not
confirmed.

## Limits

- All checks have run on two chips that appear genuine and one clone.
- It detects known clones. A chip that copies all these values would pass.
- It cannot detect used or relabelled genuine ST chips.
- Genuine low-density parts (C4/C6) also give the verdict `FAKE`, because they
  are not a C8/CB. The report then names them as a likely ST low-density part.
- The hidden RAM test has only run on simulated chips so far.

## Build

`make` needs `arm-none-eabi-gcc`. `make test` needs only a host C compiler.
`make test-firmware` runs the firmware on a simulated 2514F062 and needs the Python
package `unicorn`.

RAM unlock sequence: github.com/Saco-de-patatas/2514F062-Template (Apache 2.0).

The code was written by Claude (Anthropic). License: GPL-3.0-or-later.

# bluepill-speed

Three test firmwares for Blue Pill boards:

- **bluepill-speed** raises the CPU clock step by step to find the limit.
- **bluepill-longrun** stays at one frequency for as long as you like.
- **bluepill-flash** erases and writes flash at several frequencies.

The first two use the same three tests. bluepill-longrun also reads the whole flash, see
[Long run](#long-run).

| Test | What it does |
|---|---|
| flash | CoreMark running from flash |
| RAM | The same code running from RAM |
| timers | TIM1 and TIM2 must stay in step with the CPU cycle counter (code in RAM in the sweep) |

**Everything above 72 MHz is outside ST's specification.** Use test boards only.

## Frequency sweep

1. Flash: `make flash`.
2. Connect a 3.3 V USB serial adapter: PA9 to RX, GND to GND, 115200 8N1.
3. Disconnect the ST-LINK and power-cycle the board. The sweep starts by itself.

The LED is on while a test is running. When the sweep is finished, it blinks
with 2 s on and 0.25 s off, and the report repeats. The reset button starts a new
sweep. A sweep takes about 3 min on a standard chip and 6 min on the
MH2103A family.

## Long run

Flash with `make flash-longrun`, then proceed as above. The run starts at once:
256 MHz on the MH2103A family (overclocked), 72 MHz on other chips. Another frequency:
`make clean all LONGRUN_HZ=200000000` (rounded down to a multiple of the input
clock).

Each round runs the three tests and "flash read" for 10 s each and then prints a complete
report, about every 40 s. After a crash, the run continues. The report shows the counts
of all tests, the time of the first error and the latest eight errors. The last
line is `STATUS: NO ERRORS` or `STATUS: ERRORS`.

**flash read** is the strict test of the flash, because CoreMark can miss errors. It reads the
whole flash (up to 128 KiB) again and again and compares it with what was read at 8 MHz when
the run started: a checksum of everything, and the number of erased values. Nothing is erased
or written, so the test can run for any time. It needs erased flash to be strict: if the report
says `TOO LITTLE ERASED FLASH`, erase the whole chip (`st-flash erase`) and flash the program
again.

For an external 10 MHz clock at OSC_IN, at 200 or 250 MHz:

```sh
make clean all HSE_HZ=10000000 EXTERNAL=1 LONGRUN_HZ=200000000
make clean all HSE_HZ=10000000 EXTERNAL=1 LONGRUN_HZ=250000000
```

The chip temperature is measured right after each test. The value at the start,
before any load, roughly equals the temperature of the room where the board was
before, so its error can be subtracted from the others. "supply" is measured against
the internal reference voltage, with an error of a few percent. On chips without a
working sensor, the line says "not available".

LED: on during the tests = no errors so far, off = there were errors.

The log is kept in RAM: without power it is lost. Reset button or power-on start a
new run. After the button, the report still
shows the length and error count of the last run. "started by" shows if the
board restarted on its own, for example after a power failure.

## Flash test

Flash with `make flash-flashtest`, or `st-flash --reset write bluepill-flash.bin
0x08000000`. The test takes a few seconds, then the report repeats.

Genuine chips are tested at 72, 96 and 104 MHz with 2 wait states (2WS) and at 104,
112 and 120 MHz with 3. The MH2103A family is tested at 72, 104, 200 and 256 MHz. With a
10 MHz input, the clocks are rounded down to multiples of 10 MHz. Each time:

| Column | Check: number of errors |
|---|---|
| erase | 4 pages of 1 KiB, then one of them again: all blank? |
| write | 4 KiB of data, read back |
| neigh | Do the neighbours keep their data when one page is erased? |
| read | 1 s of reading all other flash: checksum passes that differ |
| reset | Is the data still right after a reset? |
| ctrl | Errors reported by the flash controller |

Errors in most columns but 0 in "reset" mean that the data is right and only reading it
at this speed fails. The line "test area" then shows how many of the repeated reads
were wrong, and the first wrong value.

About 1536 errors in "neigh" mean that the chip erases 4 KiB at once instead of
1 KiB.

**Then switch the power off and on again.** The line "old data" now shows if the data
survived. This proves that it was in the flash and not only in a RAM copy. If the last run
ended in a crash while writing, some wrong values are normal here.

Only 0x0800F000 to 0x0800FFFF is written, and each page is erased 4 to 18 times per
run. The code runs from flash, as in most programs.

LED: on = testing, 2 s on and 0.25 s off = passed, fast blinking = errors.

## Frequencies

With an 8 MHz crystal, the steps are 64, 72, 80 ... MHz.

- **All chips:** up to 16 x 8 = 128 MHz.
- **MH2103A family:** up to 32 x 8 = 256 MHz, using the chip's own clock routine in
  ROM. The AIR32F103, which belongs to this family, is
  [advertised](https://www.cnx-software.com/2022/11/21/air32f103-is-a-clone-of-stm32f103-clocked-at-up-to-216-mhz/)
  for up to 216 MHz, so 200 MHz is within its range, 250 and 256 MHz are overclocking. The
  routine is only used if the boot ROM checksum is `0xF95C9F8B`. On genuine chips, this
  checksum differs from chip to chip, see [bluepill-id](../bluepill-id/).

For a 10 MHz OCXO at OSC_IN: `make clean all HSE_HZ=10000000 EXTERNAL=1`.
The steps are then 70, 80 ... 160 MHz, or up to 320 MHz on the MH2103A family.

## Results

| Result | Meaning |
|---|---|
| OK | Passed |
| WRONG RESULT | CoreMark finished, but its checksum is wrong: calculation errors |
| TIMER ERROR | A timer lost or gained counts |
| WRONG CLOCK | The measured frequency is more than 2 % off |
| NO CLOCK | The crystal or the PLL did not start |
| FAULT | The CPU reported an error |
| HANG | The watchdog had to reset the chip |

A test is dropped after its first crash (NO CLOCK, FAULT, HANG). The others
continue.

Timer lines look like `TIM1 x1.000 (-2..+3)`: timer counts per CPU cycle, and how
far the count strayed from a perfect one. A few counts come from reading the
registers. Lost counts add up to large numbers.

"CPU pauses" counts timer reads that took unusually long, probably because the
chip had to load code from its slow flash. Such a read is repeated: it is not a
timer error. The count covers only pauses that hit a timer read.

The frequency is measured against the internal RC oscillator, which is calibrated
with the crystal at the start. The 32.768 kHz crystal is not used, because it does
not run reliably on many Blue Pills. The scores are not official
CoreMark results, because those need at least 10 s per run.

Before the sweep, the firmware measures the flash with 0 to 7 wait states at the
input clock. A clear difference between 0 and 2 is expected on genuine ST chips,
little or none on chips that copy their flash to RAM.

ST documents only 0, 1 and 2 wait states. 3 to 7 are reserved: a chip may ignore
them. If 3 is really slower than 2, the sweep adds the test "flash 3WS", which gives
the flash one more clock cycle per access. This is undocumented behaviour.

If a crash destroys the log, the report says `LOG LOST in a crash at ... MHz`, and
the sweep stops until the next reset.

No output at all? First check the serial adapter: 115200 8N1, no flow control, PA9
to RX, common GND. The sweep prints
something at least every 25 s, the long run about every 40 s.

## How it works

`board.c` holds what the firmwares share. Every test starts
from a reset. Two copies of the log are kept in RAM, which survives a reset, so the
firmware knows after a crash which test failed, and continues with the next one. The clock is only raised during a test: log and serial port are always
used at 8 MHz.

`bench.c` and CoreMark are linked twice, one copy for flash and one for RAM.

## Measured chips

Highest clock at which the sweep passed, two boards that pass all checks of bluepill-id,
8 MHz crystal, room temperature, steps of 8 MHz:

| Board | flash, 2 wait states | flash, 3 wait states | RAM | timers |
|---|---|---|---|---|
| Second EstarDyn | 104 MHz | 120 MHz | 120 MHz | 120 MHz |
| First EstarDyn | 104 MHz | 120 MHz | 112 MHz | 120 MHz |

The wait states cost the same time on both boards. The CoreMark results differ by
less than 1 %.

**CoreMark is not strict enough for the flash.** Result of bluepill-flash on the
first EstarDyn, four runs with a power cycle in between:

| Clock | Wait states | Result |
|---|---|---|
| 72 MHz | 2 | no errors |
| 96 MHz | 2 | no errors |
| 104 MHz | 2 | wrong reads in every pass over the whole flash |
| 104, 112 and 120 MHz | 3 | no errors |

The old Blue Pill, with a chip from another lot, passed the same test at every step, also at
104 MHz with 2 wait states. The data written at 120 MHz was still right after the power had
been off. Erasing a page took 21.9 ms, writing 16 bits 53 us.

The MAKERSHOP board, with an apparently genuine chip from a third lot (see
[bluepill-id](../bluepill-id/#measured-chips)), passed every step too, with almost the same times: 22.0 ms and 53 us. The data
written at 120 MHz in the run before was still right.

The third EstarDyn did worse than the first. Two runs gave almost the same numbers:

- **96 MHz with 2 wait states:** no errors.
- **104 MHz with 2 wait states:** almost every value was read wrongly, written data as well as
  erased flash (0xF7FF instead of 0xFFFF). In one run, the data in the flash was wrong too,
  in the other it was right. The program did not crash. Probably the chip also read
  constants in its own program wrongly.
- **104 and 112 MHz with 3 wait states:** no errors.
- **120 MHz with 3 wait states:** a crash while writing, in both runs. Whether the flash, the
  RAM or the CPU is the limit there is not known.

On the first EstarDyn, at 104 MHz with 2 wait states, almost only erased flash was read
wrongly: 16 to 19 of 2560 values that should be 0xFFFF, but at most 15 of 670000 values of written data.
The first wrong value was always 0xFEFF. This explains why CoreMark passes: its code
is written data. Erasing, writing and the stored data were right at every clock. The
2 wait state column above is therefore too optimistic. The second EstarDyn
has not been checked with this test, but with the similar one of bluepill-id-hil: no errors
at 100 MHz, wrong reads in every pass at 110 MHz.

Details of the second EstarDyn (marked STM32F103C8T6):

| Clock | CoreMark flash | per MHz | CoreMark RAM | per MHz |
|---|---|---|---|---|
| 72 MHz | 126.3 | 1.76 | 127.6 | 1.77 |
| 104 MHz | 182.4 | 1.76 | 184.2 | 1.77 |

The sweep passes up to 104 MHz with 2 wait states; bluepill-flash has not run on this
board yet. At 112 MHz, everything that runs from flash crashes.
From RAM, the chip still works at 120 MHz and hangs at 128 MHz. Two flash wait
states cost about 40 %. The reserved settings 3 to 7 work: every further wait state
makes the flash slower (3: +73 %, 7: +226 %). With 3 wait states, code runs from
flash up to 120 MHz (CoreMark 146.6 at 104 MHz, 169.2 at 120 MHz). A long run of
15 min at 104 MHz with 2 wait states had no errors, but it does not read erased flash. The 32.768 kHz crystal of this board loses pulses.

First HZWDONE board (PCB marking V218/936), probably from the MH2103A family (see
[bluepill-id](../bluepill-id/#measured-chips)), 8 MHz crystal:

| Clock | CoreMark flash | per MHz | CoreMark RAM | per MHz |
|---|---|---|---|---|
| 112 MHz | 277.2 | 2.47 | 204.1 | 1.82 |
| 200 MHz | 495.0 | 2.47 | 364.5 | 1.82 |
| 256 MHz | 634.0 | 2.47 | 466.9 | 1.82 |

No errors up to 256 MHz, the highest step. Both timers count at the CPU clock and
lose no counts (TIM1 +0..+4, TIM2 -2..+0 at every step). Two flash wait states
cost 0.0 %. The 32.768 kHz crystal did not start.

Long run at 256 MHz, 122 h (5 days), started by power-on. This version had no "flash
read" test yet:

| | Result |
|---|---|
| Rounds | 13353, no errors in the flash, RAM and timer tests |
| Timers | TIM1 +0..+0, TIM2 +0..+1 counts, no CPU pauses |
| Room temperature | 29.1 to 31.0 °C, mean 30.4 °C (SwitchBot Indoor/Outdoor Thermo-Hygrometer) |
| Chip temperature | 23.7 °C at the start, then 22.1 to 40.2 °C (uncalibrated) |
| Supply | 3280 to 3366 mV |

The room was warm, and the thermometer was at most 12 cm away from the board. The board came
from a cooler room just before the start, so the lowest chip temperatures are from the time
when it was still warming up.

No error in 122 h does not mean that errors never happen. If they came at random and at a
constant rate, there would be fewer than about one per 40 h (95 % confidence).

An earlier long run of 20 h had no errors in the flash and RAM tests either, but its timer
test failed in every round, with up to +206 counts on TIM1 only. That did not happen again
with the current version, which repeats timer reads that take too long. It did not have to
repeat a single one, so the cause of the old deviation is not known.

Second HZWDONE board, bluepill-flash, 8 MHz crystal, without wait states:

| Clock | Errors | Erasing 1 KiB | Writing 16 bits | Passes over the flash in 1 s |
|---|---|---|---|---|
| 72 MHz | 0 | 12.9 ms | 35.7 us | 101 |
| 104 MHz | 0 | 13.5 ms | 35.1 us | 146 |
| 200 MHz | 0 | 12.7 ms | 35.0 us | 185 |
| 256 MHz | 0 | 13.5 ms | 34.7 us | 237 |

The data written at 256 MHz was still right after the power had been off. The chip erases
1 KiB at once, like a genuine STM32F103C8: the neighbouring pages in the same 4 KiB kept
their data. From 200 MHz on, reading the flash as data takes about 1.5 times as many clock
cycles as at 72 and 104 MHz.

## Limits

- bluepill-flash has run on five boards so far: the first and third EstarDyn, the old Blue
  Pill, the MAKERSHOP board and the second HZWDONE.
- bluepill-speed has run on three boards, bluepill-longrun on two.
- "flash read" of bluepill-longrun has only run on simulated chips so far.
- The detection of CPU pauses has only been confirmed on simulated chips.
- A sweep takes only a few seconds per step and does not prove stability.
- The timer test covers counting, not capturing an external signal.
- Not every single wrong bit changes the CoreMark checksum.
- The temperature uses ST's typical sensor values. The absolute error may exceed
  20 degrees, and clones may use another sensor.

## Credits

- CoreMark by EEMBC, unmodified, see `coremark/LICENSE.md`.
- Clock setup of the MH2103A family: github.com/Saco-de-patatas/2514F062-Template
  (Apache 2.0). The PLL bit was found by André of blaatschaap.be.

The remaining code was written by Claude (Anthropic). License: GPL-3.0-or-later.

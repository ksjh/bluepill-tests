# Open questions

As of 2026-12-30.

**MH2103A family (HZWDONE boards)**

- Does its flash also pass a strict test for hours, at 200 MHz and overclocked to 250 MHz? So
  far it has passed bluepill-flash at 256 MHz for a few seconds. The long run of 122 h used
  CoreMark, which can miss errors. The test "flash read" of bluepill-longrun can answer this,
  but has not run on a board yet.
- Why did the timer test of an older version report up to +206 counts on TIM1? The current
  version found nothing in 122 h.

**Chips that pass all checks**

- Where is the limit with 2 wait states? The first and third EstarDyn had wrong reads at
  104 MHz, but not at 96 MHz. The second one had them at 110 MHz, but not at 100 MHz. The
  old Blue Pill and the MAKERSHOP board had none at 104 MHz, the highest step with
  this setting.
- Why does the third EstarDyn crash at 120 MHz with 3 wait states? bluepill-speed would show
  whether code from RAM fails there too.
- How much lower are the limits when the chip is warm?
- The first EstarDyn reported NO CLOCK in one run: the crystal or the PLL did not start. It
  did not happen again. The current version of bluepill-flash says which one it was.
- The second EstarDyn loses pulses of its 32.768 kHz crystal.

**All chips**

- Do the limits change with an external 10 MHz clock instead of the crystal? No board has been
  tested with both.

## The original program of an HZWDONE board

The flash of the second HZWDONE board was read before anything else was written to it. It
contains 28 KiB of code, but the first 2 KiB, where every program has to start, are blank. So
the board does nothing when it is switched on. The dump is not published here, because the
program belongs to somebody else. What a look at the machine code shows:

- **It looks like a production test.** A table lists 58 single tests in 11 groups. They are called by
  number and send back a result.
- **Its author knew the chip well.** It uses the same undocumented registers and the same
  three keys as the clock routine of the 2514F062 template project. So the chip is at least
  closely related to the one that project was written for.
- **It tests the flash** by erasing, writing and reading 1 KiB each at 64, 68, 72 and 76 KiB,
  15 times. The last test patterns are still there.
- **It can write 12 bytes into a hidden area** and read them back, through a function in the
  chip's ROM. That is the size of a unique ID. If it is one, the chip could have a UID, but on
  these boards it was left at zero. This is a guess.

## Other sources on the MH2103A family

- **Die pictures** on richis-lab.de. All three have the flash on a second die:
  - [MH2103ACBT6](https://www.richis-lab.de/STM32_11.htm), the original by Megahunt.
  - [A fake STM32F103C8T6](https://www.richis-lab.de/STM32_12.htm) with the same dies. This is
    the case most similar to the HZWDONE boards, which carry STM32 markings too.
  - [A chip marked 2514F062](https://www.richis-lab.de/STM32_13.htm), which works very
    similarly but has a smaller die. Its maker is not known. This marking is known from cheap
    debug probes, not from Blue Pills.

  Which of these dies is on the HZWDONE boards is not known. "MH2103A family" means both.
- **W55MH32 reference manual** by WIZnet, linked in the 2514F062 template project. It
  describes a related chip with 3 priority bits, a maximum of 216 MHz (APB1 108 MHz) and
  4 KiB flash pages. Its PLL bit and unlock key differ from those that work on the
  HZWDONE boards, so it is only a hint.
- **Unlock registers:** 0x40016C00 is SYSCFG_LOCK and 0x400210F0 is RCC_SYSCFG_CONFIG in
  that manual. 0x4002228C is not described there.

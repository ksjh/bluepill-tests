# Open questions

As of 2026-12-29.

**2514F062 (HZWDONE boards)**

- Does it erase 1 KiB or 4 KiB of flash at once? bluepill-flash will show it.
- Does its flash pass the strict test of bluepill-flash at 256 MHz? The long run of 95 h
  used CoreMark, which can miss errors.
- Why did the timer test of an older version report up to +206 counts on TIM1? The current
  version found nothing in 95 h.

**Chips that pass all checks**

- Where is the limit with 2 wait states? The first EstarDyn had wrong reads at 104 MHz, but
  not at 96 MHz. The second one had them at 110 MHz, but not at 100 MHz.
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

- **It looks like a production test.** About 45 single tests are called by number, and each
  one sends back a result.
- **Its author knew the chip well.** It uses the same undocumented registers and the same
  three keys as the clock routine of the 2514F062 template. This makes it even more likely
  that the chip is a 2514F062.
- **It tests the flash** by erasing, writing and reading 1 KiB each at 64, 68, 72 and 76 KiB,
  15 times. The last test patterns are still there. The distance of 4 KiB fits a chip that
  erases 4 KiB at once, but does not prove it.
- **It can write 12 bytes into a hidden area** and read them back, through a function in the
  chip's ROM. That is the size of a unique ID. If it is one, the chip could have a UID, but on
  these boards it was left at zero. This is a guess.

## Other sources on the 2514F062

- **Die pictures:** [richis-lab.de](https://www.richis-lab.de/STM32_13.htm). The die is
  smaller than that of the
  [MH2103A](https://www.richis-lab.de/STM32_11.htm), so it is a different chip. The flash
  is a second die on top.
- **W55MH32 reference manual** by WIZnet, linked in the 2514F062 template project. It
  describes a related chip with 3 priority bits, a maximum of 216 MHz (APB1 108 MHz) and
  4 KiB flash pages. Its PLL bit and unlock key differ from the 2514F062, so it is only
  a hint.
- **Unlock registers:** 0x40016C00 is SYSCFG_LOCK and 0x400210F0 is RCC_SYSCFG_CONFIG in
  that manual. 0x4002228C is not described there.

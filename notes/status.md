# Status and open questions

As of 2026-12-26.

## To do

- [ ] HZWDONE: result of the long run at 256 MHz with the current version.
- [ ] HZWDONE: read the original flash and ROM **before** running bluepill-flash, see
      [read-original-flash.md](read-original-flash.md).
- [ ] HZWDONE: bluepill-flash. Main question: does it erase 1 KiB or 4 KiB at once?
- [ ] HZWDONE: bluepill-id again, for the priority bits and the hidden RAM.
- [ ] Older genuine board: bluepill-flash. Does it also fail at 104 MHz with 2 wait
      states?
- [ ] Any genuine board: bluepill-flash in a warm box.
- [ ] New boards: note the markings, read the flash, then bluepill-id, bluepill-speed
      and bluepill-flash.
- [ ] All tests with a 10 MHz clock at OSC_IN.

## Not explained yet

- The Eastardyn reported NO CLOCK in one run: the crystal or the PLL did not start. It
  did not happen again. The current version of bluepill-flash says which one it was.
- The older genuine board loses pulses of its 32.768 kHz crystal.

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

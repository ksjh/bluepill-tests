// SPDX-License-Identifier: GPL-3.0-or-later
//
// Is the flash fast enough for 100 MHz? Reads only, never erases or writes.
// Only used in the HIL build.
#ifndef FLASH_CHECK_H
#define FLASH_CHECK_H

#include <stdbool.h>
#include <stdint.h>

// Size of the flash that is read, from its start.
#define FLASH_CHECK_KIB 64u
// How often it is read in each test.
#define FLASH_CHECK_PASSES 10u
#define FLASH_TEST_COUNT 4u

struct flash_test {
  // The clock is 10 MHz times this value.
  uint32_t multiplier;
  uint32_t wait_states;
};

extern const struct flash_test flash_tests[FLASH_TEST_COUNT];

enum flash_state {
  FLASH_SKIPPED,
  FLASH_MEASURED,
  // The PLL did not start.
  FLASH_NO_CLOCK,
  // The chip hung in this test, and the watchdog restarted it. The test is not
  // repeated before the next power-on.
  FLASH_CRASHED
};

struct flash_reading {
  // The measurements at 8 MHz: cycles and blank count.
  enum flash_state base_state;
  // CPU cycles for the same reads with 2 and with 3 wait states.
  uint32_t cycles_2ws;
  uint32_t cycles_3ws;
  bool has_third_wait_state;
  // Number of 16-bit values that are 0xFFFF.
  uint32_t blank;
  // One per entry of flash_tests: passes that differ from the one at 8 MHz.
  enum flash_state states[FLASH_TEST_COUNT];
  uint32_t bad_passes[FLASH_TEST_COUNT];
};

// Call once, at the start. Finds out if the last run ended in a crash.
void init_flash_check(void);

// Call at least once per second. Has no effect before the first check_flash().
void feed_watchdog(void);

// Starts the watchdog, which only a reset can stop. With `is_fast_allowed`, a
// good 10 MHz clock must arrive at OSC_IN.
void check_flash(uint32_t flash_kib, bool is_fast_allowed,
                 struct flash_reading *reading);

#endif

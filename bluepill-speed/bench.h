// SPDX-License-Identifier: GPL-3.0-or-later
//
// One measurement at one clock frequency. bench.c and CoreMark are linked into
// the firmware twice: one copy runs from flash, the other one from RAM.
#ifndef BENCH_H
#define BENCH_H

#include <stdbool.h>
#include <stdint.h>

// Iterations per CoreMark call. The expected CRC depends on this number.
#define COREMARK_ITERATIONS 50
#define COREMARK_CRC_LIST 0xE714u
#define COREMARK_CRC_MATRIX 0x1FD7u
#define COREMARK_CRC_STATE 0x8E3Au
#define COREMARK_CRC_FINAL 0x0158u

enum status {
  NOT_RUN,
  OK,
  WRONG_RESULT,
  TIMER_ERROR,
  NO_CLOCK,
  WRONG_CLOCK,
  FAULT,
  HANG,
  STATUS_COUNT
};

struct setup {
  // 1 runs directly from the crystal, without PLL.
  uint32_t multiplier;
  uint32_t hz;
  uint32_t flash_wait_states;
  uint32_t duration_ticks;
  bool is_mh2103a;
  // Counts with TIM1 and TIM2 at full speed instead of running CoreMark.
  bool test_timers;
};

#define TIMER_COUNT 2

// How one timer counts compared to the CPU cycle counter.
struct timer_check {
  // Timer counts per CPU cycle, times 1000. Expected: 1000.
  uint16_t speed_x1000;
  // Range of the deviation, in half timer counts. Reading the registers alone
  // causes a few counts. Lost counts add up over time.
  int16_t min_deviation;
  int16_t max_deviation;
  // Reads that were interrupted by a pause of the CPU, and the longest one.
  // They say nothing about the timer and are repeated.
  uint16_t pauses;
  uint16_t longest_pause_cycles;
};

struct measurement {
  uint32_t cycles;
  uint32_t ticks;
  uint32_t coremark_cycles;
  uint32_t coremark_calls;
  // The setting as read back from the chip.
  uint32_t wait_states;
  // TIM1 and TIM2.
  struct timer_check timers[TIMER_COUNT];
};

enum status flash_bench_run(const struct setup *s, struct measurement *m);
enum status ram_bench_run(const struct setup *s, struct measurement *m);
uint32_t flash_rtc_ticks(void);
// The clock change alone, for the flash test.
bool flash_clock_up(const struct setup *s);
void flash_clock_down(void);

#endif

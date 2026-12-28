// SPDX-License-Identifier: GPL-3.0-or-later
//
// Measures the external clock at OSC_IN (HSE). Only used in the HIL build.
#ifndef CLOCK_H
#define CLOCK_H

#include <stdbool.h>
#include <stdint.h>

// The CPU runs from the internal oscillator, which is also the reference. It is
// only accurate to about 1 %.
#define CORE_CLOCK_HZ 8000000u

// The clock expected at OSC_IN, and how far it may be off.
#ifndef EXPECTED_HSE_KHZ
#define EXPECTED_HSE_KHZ 10000u
#endif
#define HSE_TOLERANCE_PERCENT 10u

enum hse_mode {
  // OSC_IN is driven by a logic signal.
  HSE_BYPASS,
  // The crystal oscillator of the chip is on. A signal that is too weak for
  // bypass may still work, but the board's own crystal may also take over.
  HSE_CRYSTAL,
  HSE_MODE_COUNT
};

struct hse_reading {
  // The chip reported a running clock after start_us.
  bool is_ready;
  uint32_t start_us;
  // Lowest and highest frequency of several short measurements. Both are 0 if
  // the clock stopped or could not be measured.
  uint32_t min_khz;
  uint32_t max_khz;
};

// CPU cycles since the start, provided by main.c. Wraps around after 9 minutes.
uint32_t get_cycles(void);

// Returns false if the clock does not start. It must be off before.
bool start_hse(enum hse_mode mode);
void stop_hse(void);

void measure_hse(enum hse_mode mode, struct hse_reading *reading);
bool is_hse_ok(const struct hse_reading *reading);

#endif

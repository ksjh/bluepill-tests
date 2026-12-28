// SPDX-License-Identifier: GPL-3.0-or-later
#include "clock.h"

#define REG32(address) (*(volatile uint32_t *)(address))

#define RCC_CR REG32(0x40021000u)
#define RCC_CR_HSEON (1u << 16)
#define RCC_CR_HSERDY (1u << 17)
#define RCC_CR_HSEBYP (1u << 18)
#define RCC_APB1ENR REG32(0x4002101Cu)
#define RCC_APB1ENR_BKPEN (1u << 27)
#define RCC_APB1ENR_PWREN (1u << 28)
#define RCC_BDCR REG32(0x40021020u)
#define RCC_BDCR_RTCSEL_HSE (3u << 8)
#define RCC_BDCR_RTCEN (1u << 15)
#define RCC_BDCR_BDRST (1u << 16)
#define PWR_CR REG32(0x40007000u)
#define PWR_CR_DBP (1u << 8)
#define RTC_CRL REG32(0x40002804u)
#define RTC_CRL_RSF (1u << 3)
#define RTC_DIVH REG32(0x40002810u)
#define RTC_DIVL REG32(0x40002814u)

#define CYCLES_PER_US (CORE_CLOCK_HZ / 1000000u)
#define CYCLES_PER_MS (CORE_CLOCK_HZ / 1000u)

// A cold crystal oscillator can take seconds with a weak signal.
#define BYPASS_TIMEOUT_CYCLES (500u * CYCLES_PER_MS)
#define CRYSTAL_TIMEOUT_CYCLES (5000u * CYCLES_PER_MS)
#define HSE_OFF_TIMEOUT_CYCLES (10u * CYCLES_PER_MS)
#define SETTLE_CYCLES (10u * CYCLES_PER_MS)
#define RTC_TIMEOUT_CYCLES (20u * CYCLES_PER_MS)

// The RTC counts HSE / 128. Its divider counts down and starts again after
// 0x8001 steps, the value after a reset.
#define RTC_HSE_DIVIDER 128u
#define RTC_DIVIDER_PERIOD 0x8001u
#define WINDOW_CYCLES (50u * CYCLES_PER_MS)
#define WINDOW_COUNT 10u

static bool wait_for(volatile uint32_t *reg, uint32_t mask, uint32_t wanted,
                     uint32_t timeout_cycles) {
  const uint32_t start = get_cycles();
  while ((*reg & mask) != wanted) {
    if (get_cycles() - start > timeout_cycles) {
      return false;
    }
  }
  return true;
}

void stop_hse(void) {
  RCC_CR &= ~RCC_CR_HSEON;
  wait_for(&RCC_CR, RCC_CR_HSERDY, 0, HSE_OFF_TIMEOUT_CYCLES);
  // May only change while the HSE is off.
  RCC_CR &= ~RCC_CR_HSEBYP;
}

bool start_hse(enum hse_mode mode) {
  if (mode == HSE_BYPASS) {
    RCC_CR |= RCC_CR_HSEBYP;
  }
  RCC_CR |= RCC_CR_HSEON;
  return wait_for(&RCC_CR, RCC_CR_HSERDY, RCC_CR_HSERDY,
                  mode == HSE_BYPASS ? BYPASS_TIMEOUT_CYCLES
                                     : CRYSTAL_TIMEOUT_CYCLES);
}

static uint32_t read_rtc_divider(void) {
  uint32_t low;
  uint32_t high;
  do {
    low = RTC_DIVL & 0xFFFFu;
    high = RTC_DIVH & 0xFu;
  } while (low != (RTC_DIVL & 0xFFFFu));
  return high << 16 | low;
}

struct moment {
  uint32_t divider;
  uint32_t cycles;
};

// Waits until the RTC divider changes, to know its time exactly.
static bool wait_for_rtc_step(struct moment *m) {
  const uint32_t start = get_cycles();
  const uint32_t old = read_rtc_divider();
  do {
    m->divider = read_rtc_divider();
    m->cycles = get_cycles();
    if (m->divider != old) {
      return true;
    }
  } while (m->cycles - start < RTC_TIMEOUT_CYCLES);
  return false;
}

// Connects the RTC to HSE / 128. This needs a reset of the backup domain, which
// also clears the backup registers.
static bool start_rtc(void) {
  RCC_APB1ENR |= RCC_APB1ENR_PWREN | RCC_APB1ENR_BKPEN;
  // Reading back gives the clocks time to start.
  (void)RCC_APB1ENR;
  PWR_CR |= PWR_CR_DBP;
  wait_for(&PWR_CR, PWR_CR_DBP, PWR_CR_DBP, RTC_TIMEOUT_CYCLES);
  RCC_BDCR = RCC_BDCR_BDRST;
  RCC_BDCR = 0;
  RCC_BDCR = RCC_BDCR_RTCSEL_HSE;
  RCC_BDCR |= RCC_BDCR_RTCEN;
  RTC_CRL &= ~RTC_CRL_RSF;
  return wait_for(&RTC_CRL, RTC_CRL_RSF, RTC_CRL_RSF, RTC_TIMEOUT_CYCLES);
}

static void stop_rtc(void) {
  RCC_BDCR = RCC_BDCR_BDRST;
  RCC_BDCR = 0;
  PWR_CR &= ~PWR_CR_DBP;
}

static uint32_t get_khz(const struct moment *from, const struct moment *to) {
  const uint32_t steps =
      (from->divider + RTC_DIVIDER_PERIOD - to->divider) % RTC_DIVIDER_PERIOD;
  const uint32_t cycles = to->cycles - from->cycles;
  return (uint32_t)((uint64_t)steps * RTC_HSE_DIVIDER *
                    (CORE_CLOCK_HZ / 1000u) / cycles);
}

// False if the clock stops on the way.
static bool measure_windows(struct hse_reading *r) {
  struct moment from;
  struct moment to;
  if (!wait_for_rtc_step(&from)) {
    return false;
  }
  for (uint32_t i = 0; i < WINDOW_COUNT; i++) {
    while (get_cycles() - from.cycles < WINDOW_CYCLES) {
    }
    if (!wait_for_rtc_step(&to)) {
      return false;
    }
    const uint32_t khz = get_khz(&from, &to);
    if (i == 0 || khz < r->min_khz) {
      r->min_khz = khz;
    }
    if (i == 0 || khz > r->max_khz) {
      r->max_khz = khz;
    }
    from = to;
  }
  return true;
}

void measure_hse(enum hse_mode mode, struct hse_reading *r) {
  r->start_us = 0;
  r->min_khz = 0;
  r->max_khz = 0;
  stop_hse();
  const uint32_t start = get_cycles();
  r->is_ready = start_hse(mode);
  if (r->is_ready) {
    r->start_us = (get_cycles() - start) / CYCLES_PER_US;
    const uint32_t ready = get_cycles();
    while (get_cycles() - ready < SETTLE_CYCLES) {
    }
    if (!start_rtc() || !measure_windows(r)) {
      r->min_khz = 0;
      r->max_khz = 0;
    }
    stop_rtc();
  }
  stop_hse();
}

bool is_hse_ok(const struct hse_reading *r) {
  const uint32_t tolerance = EXPECTED_HSE_KHZ / 100u * HSE_TOLERANCE_PERCENT;
  return r->is_ready && r->min_khz >= EXPECTED_HSE_KHZ - tolerance &&
         r->max_khz <= EXPECTED_HSE_KHZ + tolerance;
}

// SPDX-License-Identifier: GPL-3.0-or-later
//
// Raises the clock, runs CoreMark or the timer test, returns to 8 MHz.
// Must not call anything outside this module: see bench.h.
#include "bench.h"
#include "coremark.h"
#include "hw.h"
#include <stddef.h>

#define CLOCK_TIMEOUT_LOOPS 1000000u
#define APB1_MAX_HZ 36000000u
#define APB2_MAX_HZ 72000000u
// In half counts. The bus delays between two register reads vary a little.
#define TIMER_TOLERANCE 64
// A normal read of a timer takes much less. Must stay below the tolerance.
#define MAX_READ_CYCLES 32u
#define MAX_READ_ATTEMPTS 20u
// Short enough that a timer at four times the CPU clock does not overflow.
#define TIMER_CALIBRATION_CYCLES 10000u

// ---------------------------------------------------------------------- clock

static bool wait_for(volatile uint32_t *reg, uint32_t mask, uint32_t value) {
  for (uint32_t i = 0; i < CLOCK_TIMEOUT_LOOPS; i++) {
    if ((*reg & mask) == value) {
      return true;
    }
  }
  return false;
}

// Register value for the smallest bus divider (1, 2, 4, 8, 16) within max_hz.
static uint32_t bus_prescaler(uint32_t hz, uint32_t max_hz) {
  uint32_t shift = 0;
  while (shift < 4 && (hz >> shift) > max_hz) {
    shift++;
  }
  return shift == 0 ? 0 : 3 + shift;
}

static uint32_t bus_prescalers(const struct setup *s) {
  // For the timer test, both timers must run at the full CPU clock: TIM1 with
  // APB2 / 1, and TIM2 with APB1 / 2 because its clock is doubled then.
  const uint32_t apb1 = s->test_timers ? 4 : bus_prescaler(s->hz, APB1_MAX_HZ);
  const uint32_t apb2 = s->test_timers ? 0 : bus_prescaler(s->hz, APB2_MAX_HZ);
  return apb1 << RCC_CFGR_PPRE1_SHIFT | apb2 << RCC_CFGR_PPRE2_SHIFT;
}

static void set_pll_f103(uint32_t multiplier) {
  RCC_CFGR = (RCC_CFGR & ~(RCC_CFGR_PLLMUL_MASK | RCC_CFGR_PLLXTPRE)) |
             RCC_CFGR_PLLSRC_HSE | (multiplier - 2) << RCC_CFGR_PLLMUL_SHIFT;
}

// Same steps as _2514_RCC_PLLConfig() in the 2514F062 template project.
static void set_pll_mh2103a(uint32_t multiplier, uint32_t hz) {
  typedef void (*set_clock)(uint32_t source, uint32_t pll, uint32_t flash_div);
  const uint32_t pll =
      multiplier <= 16
          ? (multiplier - 2) << RCC_CFGR_PLLMUL_SHIFT
          : MH2103A_CFGR_PLL_HIGH | (multiplier - 17) << RCC_CFGR_PLLMUL_SHIFT;
  const uint32_t flash_div =
      hz <= MH2103A_FLASH_DIV1_MAX_HZ ? MH2103A_FLASH_DIV1 : MH2103A_FLASH_DIV2;

  MH2103A_RCC_SYSCFG = 1;
  MH2103A_SYSCFG_LOCK = MH2103A_KEY1;
  MH2103A_SYSCFG_LOCK = MH2103A_KEY2;
  MH2103A_SYSCFG_LOCK = MH2103A_KEY3;
  MH2103A_FLASH_LOCK = MH2103A_FLASH_KEY;

  ((set_clock)MH2103A_SET_CLOCK_POINTER)(RCC_CFGR_PLLSRC_HSE, pll, flash_div);
  RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_PLLXTPRE) | RCC_CFGR_PLLSRC_HSE;

  // Writing the inverted keys locks the registers again.
  MH2103A_RCC_SYSCFG = 0;
  MH2103A_SYSCFG_LOCK = ~MH2103A_KEY1;
  MH2103A_SYSCFG_LOCK = ~MH2103A_KEY2;
  MH2103A_SYSCFG_LOCK = ~MH2103A_KEY3;
  MH2103A_FLASH_LOCK = ~MH2103A_FLASH_KEY;
}

static bool select_clock(uint32_t source) {
  RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_SW_MASK) | source;
  return wait_for(&RCC_CFGR, RCC_CFGR_SW_MASK << RCC_CFGR_SWS_SHIFT,
                  source << RCC_CFGR_SWS_SHIFT);
}

bool clock_up(const struct setup *s) {
  // The bypass bit may only be changed while the oscillator is off.
  RCC_CR |= HSE_IS_EXTERNAL_CLOCK ? RCC_CR_HSEBYP : 0;
  RCC_CR |= RCC_CR_HSEON;
  if (!wait_for(&RCC_CR, RCC_CR_HSERDY, RCC_CR_HSERDY)) {
    return false;
  }
  FLASH_ACR = FLASH_ACR_PRFTBE | s->flash_wait_states;

  if (s->multiplier > 1) {
    if (s->is_mh2103a) {
      set_pll_mh2103a(s->multiplier, s->hz);
    } else {
      set_pll_f103(s->multiplier);
    }
  }
  RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_PRESCALERS_MASK) | bus_prescalers(s);
  if (s->multiplier == 1) {
    return select_clock(RCC_CFGR_SW_HSE);
  }
  RCC_CR |= RCC_CR_PLLON;
  return wait_for(&RCC_CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY) &&
         select_clock(RCC_CFGR_SW_PLL);
}

void clock_down(void) {
  select_clock(RCC_CFGR_SW_HSI);
  RCC_CFGR &= ~RCC_CFGR_PRESCALERS_MASK;
  RCC_CR &= ~RCC_CR_PLLON;
}

// The RTC has its own oscillator, so it also exposes a wrong PLL frequency.
uint32_t rtc_ticks(void) {
  uint32_t high;
  uint32_t low;
  do {
    high = RTC_CNTH;
    low = RTC_CNTL;
  } while (high != RTC_CNTH);
  return high << 16 | low;
}

// ------------------------------------------------------------------- CoreMark
// Functions that CoreMark expects from the platform.

volatile ee_s32 seed1_volatile = 0;
volatile ee_s32 seed2_volatile = 0;
volatile ee_s32 seed3_volatile = 0x66;
volatile ee_s32 seed4_volatile = COREMARK_ITERATIONS;
volatile ee_s32 seed5_volatile = 0;
ee_u32 default_num_contexts = 1;

static uint32_t start_cycles;
static uint32_t used_cycles;
static bool coremark_ok;

void start_time(void) { start_cycles = DWT_CYCCNT; }
void stop_time(void) { used_cycles = DWT_CYCCNT - start_cycles; }
CORE_TICKS get_time(void) { return used_cycles; }

// Only used for CoreMark's own text output, which is switched off.
secs_ret time_in_secs(CORE_TICKS ticks) { return ticks; }

int ee_printf(const char *format, ...) {
  (void)format;
  return 0;
}

void portable_init(core_portable *p, int *argc, char *argv[]) {
  (void)argc;
  (void)argv;
  p->portable_id = 1;
}

// CoreMark calls this last. Its results surround the structure passed to us.
void portable_fini(core_portable *p) {
  const core_results *r =
      (const core_results *)((const char *)p - offsetof(core_results, port));
  coremark_ok =
      r->crclist == COREMARK_CRC_LIST && r->crcmatrix == COREMARK_CRC_MATRIX &&
      r->crcstate == COREMARK_CRC_STATE && r->crc == COREMARK_CRC_FINAL;
}

int coremark_main(void);

static enum status run_coremark(struct measurement *m) {
  coremark_ok = false;
  coremark_main();
  m->coremark_cycles += used_cycles;
  m->coremark_calls++;
  return coremark_ok ? OK : WRONG_RESULT;
}

// ----------------------------------------------------------------- timer test

static void start_timer(uint32_t base) {
  TIM_PSC(base) = 0;
  TIM_ARR(base) = 0xFFFF;
  TIM_EGR(base) = TIM_EGR_UG;
  TIM_CR1(base) = TIM_CR1_CEN;
}

static const uint32_t timer_bases[TIMER_COUNT] = {TIM1_BASE, TIM2_BASE};

// Per timer: counts per CPU cycle, times two, so that half speed also works.
static uint32_t double_speeds[TIMER_COUNT];
static uint32_t references[TIMER_COUNT];

// Compares a timer with the cycle counter. If the chip has to load code from its
// slow flash between the two reads, the timer seems to be ahead. Reading the
// cycle counter again afterwards shows this, and the read is repeated.
__attribute__((noinline)) static bool
get_deviation(uint32_t timer, struct timer_check *check, uint32_t *deviation) {
  for (uint32_t attempt = 0; attempt < MAX_READ_ATTEMPTS; attempt++) {
    const uint32_t before = DWT_CYCCNT;
    const uint32_t count = TIM_CNT(timer_bases[timer]);
    const uint32_t duration = DWT_CYCCNT - before;
    if (duration <= MAX_READ_CYCLES) {
      // Timers have 16 bits, so only the low half of the result counts.
      *deviation = 2 * count - double_speeds[timer] * before;
      return true;
    }
    // Both stop at the largest 16-bit value.
    check->pauses += check->pauses < UINT16_MAX;
    if (duration > check->longest_pause_cycles) {
      check->longest_pause_cycles =
          duration < UINT16_MAX ? (uint16_t)duration : UINT16_MAX;
    }
  }
  return false;
}

static void calibrate_timer(uint32_t timer, struct timer_check *check) {
  const uint32_t base = timer_bases[timer];
  uint32_t cycles;
  uint32_t first_cycle;
  uint32_t first_count;
  start_timer(base);
  // The first pass only loads the code into the flash buffer.
  for (int pass = 0; pass < 2; pass++) {
    first_cycle = DWT_CYCCNT;
    first_count = TIM_CNT(base);
    do {
      cycles = DWT_CYCCNT - first_cycle;
    } while (cycles < TIMER_CALIBRATION_CYCLES);
    cycles = DWT_CYCCNT - first_cycle;
    first_count = (TIM_CNT(base) - first_count) & 0xFFFFu;
  }
  check->speed_x1000 = (uint16_t)((first_count * 1000u + cycles / 2) / cycles);
  double_speeds[timer] = (2 * first_count + cycles / 2) / cycles;
  check->min_deviation = 0;
  check->max_deviation = 0;
  check->pauses = 0;
  check->longest_pause_cycles = 0;
  if (!get_deviation(timer, check, &references[timer])) {
    // Reported as an error, because no comparison is possible.
    double_speeds[timer] = 0;
  }
}

static void check_timer(uint32_t timer, struct timer_check *check) {
  uint32_t deviation;
  if (!get_deviation(timer, check, &deviation)) {
    double_speeds[timer] = 0;
    return;
  }
  const int16_t difference = (int16_t)(deviation - references[timer]);
  if (difference < check->min_deviation) {
    check->min_deviation = difference;
  }
  if (difference > check->max_deviation) {
    check->max_deviation = difference;
  }
}

static bool is_timer_ok(uint32_t timer, const struct timer_check *check) {
  return double_speeds[timer] != 0 &&
         check->min_deviation >= -TIMER_TOLERANCE &&
         check->max_deviation <= TIMER_TOLERANCE;
}

// ------------------------------------------------------------------------ run

enum status bench_run(const struct setup *s, struct measurement *m) {
  enum status status = OK;
  m->coremark_cycles = 0;
  m->coremark_calls = 0;

  if (!clock_up(s)) {
    clock_down();
    return NO_CLOCK;
  }
  m->wait_states = FLASH_ACR & FLASH_ACR_LATENCY_MASK;
  if (s->test_timers) {
    calibrate_timer(0, &m->timers[0]);
    calibrate_timer(1, &m->timers[1]);
  }

  // Start on a fresh RTC tick.
  const uint32_t before = rtc_ticks();
  uint32_t start_ticks;
  do {
    start_ticks = rtc_ticks();
  } while (start_ticks == before);
  const uint32_t first_cycle = DWT_CYCCNT;

  do {
    if (s->test_timers) {
      check_timer(0, &m->timers[0]);
      check_timer(1, &m->timers[1]);
    } else {
      status = run_coremark(m);
    }
    IWDG_KR = IWDG_KR_FEED;
    m->ticks = rtc_ticks() - start_ticks;
    m->cycles = DWT_CYCCNT - first_cycle;
  } while (status == OK && m->ticks < s->duration_ticks);

  clock_down();
  if (s->test_timers &&
      !(is_timer_ok(0, &m->timers[0]) && is_timer_ok(1, &m->timers[1]))) {
    status = TIMER_ERROR;
  }
  return status;
}

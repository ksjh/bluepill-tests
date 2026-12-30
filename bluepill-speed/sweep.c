// SPDX-License-Identifier: GPL-3.0-or-later
//
// Blue Pill frequency test: raises the CPU clock step by step. At each step it
// runs CoreMark from flash, CoreMark from RAM, and a timer test.
//
// Every test starts from a reset. The log is kept in RAM, which survives a
// reset, so a crashed test is recorded and the sweep goes on.
//
// UART (PA9, 115200 8N1): results. LED (PC13): on while a test is running,
// long on / short gap when the sweep is finished.
#include "board.h"
#include "hw.h"
#include <stddef.h>

#define FIRST_HZ 64000000u
// Enough for the MH2103A family with 8 or 10 MHz input.
#define MAX_STEPS 28u
// A test is dropped after this many crashes. One is enough: a crash may destroy
// the log, and higher clocks will hardly work better.
#define MAX_CRASHES 1u
#define TEST_SECONDS 3u
#define REFERENCE_SECONDS 1u
#define REPORT_PERIOD_MS 5000u

// FLASH_3WS runs from flash with 3 wait states, which ST does not document. It
// is only used if this setting really slows the flash down.
enum test { FLASH, RAM, TIMERS, FLASH_3WS, TEST_COUNT };

#define WAIT_STATE_SETTINGS 8u
// A wait state counts as real if it costs at least this much time.
#define MIN_WAIT_STATE_COST_PERCENT 3u

// Speed of the flash with one setting, measured at the input clock.
struct wait_state_result {
  uint8_t status;
  uint8_t read_back;
  // Cycles per CoreMark call.
  uint32_t cycles;
};

struct result {
  uint8_t status;
  uint32_t khz;
  // CoreMark iterations per second, times 10.
  uint32_t score_x10;
};

enum phase { REFERENCE, SWEEP, FINISHED };

struct log {
  uint32_t magic;
  uint32_t phase;
  uint32_t step;
  uint32_t test;
  uint32_t started_by;
  uint32_t tick_hz;
  // The next setting to be measured in the reference phase.
  uint32_t wait_states;
  struct wait_state_result wait_state_results[WAIT_STATE_SETTINGS];
  uint32_t crashes[TEST_COUNT];
  struct result results[MAX_STEPS][TEST_COUNT];
  struct timer_check timers[MAX_STEPS][TIMER_COUNT];
  uint32_t checksum;
};

#define LOG_MAGIC 0x5BEED107u
// Marks a wait state measurement in the backup register.
#define BKP_REFERENCE 0x8000u

// Not cleared by the startup code.
__attribute__((section(".noinit"))) static struct log log;
// A crashing program may overwrite RAM. Hopefully not both copies.
__attribute__((section(".noinit"))) static struct log log_copy;

// ------------------------------------------------------------------------ log

static void save_log(void) {
  log.checksum = get_checksum(&log, offsetof(struct log, checksum));
  copy_words(&log_copy, &log, sizeof log);
}

static bool is_valid(const struct log *l) {
  return l->magic == LOG_MAGIC &&
         l->checksum == get_checksum(l, offsetof(struct log, checksum));
}

// Returns false if neither copy is valid.
static bool load_log(void) {
  if (is_valid(&log)) {
    return true;
  }
  if (is_valid(&log_copy)) {
    copy_words(&log, &log_copy, sizeof log);
    return true;
  }
  return false;
}

static void clear_log(void) {
  clear_words(&log, sizeof log);
  log.magic = LOG_MAGIC;
  save_log();
}

// ---------------------------------------------------------------------- tests

static uint32_t first_multiplier(void) {
  return (FIRST_HZ + HSE_HZ - 1) / HSE_HZ;
}

static uint32_t max_multiplier(void) {
  return is_mh2103a() ? MH2103A_MAX_MULTIPLIER : F103_MAX_MULTIPLIER;
}

static uint32_t step_hz(uint32_t step) {
  return (first_multiplier() + step) * HSE_HZ;
}

static uint32_t step_count(void) {
  const uint32_t count = max_multiplier() - first_multiplier() + 1;
  return count < MAX_STEPS ? count : MAX_STEPS;
}

static enum status run_test(const struct setup *s, enum test test,
                            struct measurement *m) {
  save_log();
  // Tells after a crash which test it was, even if the RAM is destroyed.
  BKP_DR1 = log.phase == REFERENCE ? BKP_REFERENCE | log.wait_states
                                   : log.step << 4 | test;
  // The timers are tested from RAM, so that a slow flash does not matter.
  const bool from_ram = test == RAM || test == TIMERS;
  led_set(true);
  const enum status status = run_guarded(s, from_ram, m);
  led_set(false);
  return status;
}

static bool has_third_wait_state(void) {
  const struct wait_state_result *two = &log.wait_state_results[2];
  const struct wait_state_result *three = &log.wait_state_results[3];
  return two->status == OK && three->status == OK &&
         three->cycles >
             two->cycles + two->cycles / 100u * MIN_WAIT_STATE_COST_PERCENT;
}

// Moves on to the next wait state setting, or to the sweep after the last one.
static void finish_reference(enum status status) {
  log.wait_state_results[log.wait_states].status = (uint8_t)status;
  if (log.wait_states == 0 && status != OK) {
    // Without this result there is no time reference.
    log.phase = FINISHED;
    return;
  }
  log.wait_states++;
  if (log.wait_states == WAIT_STATE_SETTINGS) {
    log.phase = SWEEP;
    if (is_mh2103a() || !has_third_wait_state()) {
      log.crashes[FLASH_3WS] = MAX_CRASHES;
    }
  }
}

// Runs directly from the crystal, where every setting is slow enough for the
// flash. The first run also calibrates the RTC.
static void run_reference(void) {
  struct measurement m;
  clear_words(&m, sizeof m);
  const struct setup s = {
      .multiplier = 1,
      .hz = HSE_HZ,
      .flash_wait_states = log.wait_states,
      .duration_ticks = REFERENCE_SECONDS * NOMINAL_TICK_HZ,
  };
  const enum status status = run_test(&s, FLASH, &m);
  if (status == OK) {
    struct wait_state_result *result = &log.wait_state_results[log.wait_states];
    result->read_back = (uint8_t)m.wait_states;
    result->cycles = m.coremark_cycles / m.coremark_calls;
    if (log.wait_states == 0) {
      log.tick_hz = divide_64((uint64_t)HSE_HZ * m.ticks, m.cycles);
    }
  }
  finish_reference(status);
}

static void run_step(void) {
  const bool is_mh2103a_chip = is_mh2103a();
  struct result *result = &log.results[log.step][log.test];
  struct measurement m;
  clear_words(&m, sizeof m);
  const struct setup s = {
      .multiplier = first_multiplier() + log.step,
      .hz = step_hz(log.step),
      // The MH2103A family sets its flash timing in its own clock routine.
      .flash_wait_states = is_mh2103a_chip             ? 0
                           : log.test == FLASH_3WS ? 3
                                                   : 2,
      .duration_ticks = TEST_SECONDS * log.tick_hz,
      .is_mh2103a = is_mh2103a_chip,
      .test_timers = log.test == TIMERS,
  };
  result->status = run_test(&s, log.test, &m);
  if (log.test == TIMERS) {
    log.timers[log.step][0] = m.timers[0];
    log.timers[log.step][1] = m.timers[1];
  }

  result->khz = get_khz(&m, log.tick_hz);
  if (result->status == OK && !is_clock_right(result->khz, s.hz)) {
    result->status = WRONG_CLOCK;
  }
  result->score_x10 = get_score_x10(&m, result->khz);
}

// -------------------------------------------------------------------- reports

static const char *const test_names[TEST_COUNT] = {
    [FLASH] = "flash", [RAM] = "RAM", [TIMERS] = "timers", [FLASH_3WS] = "flash 3WS"};

static void put_result(uint32_t step, uint32_t test) {
  const struct result *r = &log.results[step][test];
  put_dec(step_hz(step) / 1000000u, 4);
  put_text(" MHz  ");
  put_padded(test_names[test], 11);
  put_padded(status_names[r->status], 13);
  if (r->khz > 0) {
    put_text("measured ");
    put_tenths(r->khz / 100u, 5);
    put_text(" MHz");
  }
  if (r->status == OK && test != TIMERS) {
    put_text("  CoreMark ");
    put_tenths(r->score_x10, 6);
  }
  if (test == TIMERS && r->khz > 0) {
    put_timer("  TIM1 x", &log.timers[step][0]);
    put_timer("  TIM2 x", &log.timers[step][1]);
    put_text("  ");
    const struct timer_check *timers = log.timers[step];
    const uint32_t longest1 = timers[0].longest_pause_cycles;
    const uint32_t longest2 = timers[1].longest_pause_cycles;
    put_pauses((uint32_t)timers[0].pauses + timers[1].pauses,
               longest1 > longest2 ? longest1 : longest2);
  }
  put_text("\r\n");
}

static void put_header(void) {
  put_text("\r\n== bluepill-speed == " COMMIT "\r\n");
  put_chip();
  put_text("input       ");
  put_input();
  put_text("\r\nstarted by  ");
  put_text(boot_reason_names[log.started_by]);
  put_text("\r\n");
}

// One line per wait state setting: extra time compared with 0 wait states.
static void put_wait_states(uint32_t setting) {
  const struct wait_state_result *r = &log.wait_state_results[setting];
  const uint32_t fast = log.wait_state_results[0].cycles;
  put_dec(setting, 0);
  put_text(" wait states  ");
  if (r->status != OK) {
    put_text(status_names[r->status]);
    put_text("\r\n");
    return;
  }
  put_char('+');
  put_tenths(r->cycles > fast
                 ? divide_64((uint64_t)(r->cycles - fast) * 1000u, fast)
                 : 0,
             0);
  put_text(" % time, reads back as ");
  put_dec(r->read_back, 0);
  put_text(setting > 2 ? " (reserved)\r\n" : "\r\n");
}

static void put_reference(void) {
  put_text("reference   ");
  put_text(status_names[log.wait_state_results[0].status]);
  if (log.tick_hz > 0) {
    put_text(", internal RC oscillator: 1 s = ");
    put_dec(log.tick_hz, 0);
    put_text(" ticks");
  }
  put_text("\r\n");
}

static void put_summary(void) {
  put_header();
  put_reference();
  for (uint32_t i = 0; i < WAIT_STATE_SETTINGS; i++) {
    if (log.wait_state_results[i].status != NOT_RUN) {
      put_wait_states(i);
    }
  }
  for (uint32_t test = 0; test < TEST_COUNT; test++) {
    if (log.results[0][test].status == NOT_RUN) {
      continue;
    }
    uint32_t best = 0;
    // Highest frequency below which every step passed.
    for (uint32_t step = 0; step < step_count(); step++) {
      if (log.results[step][test].status != OK) {
        break;
      }
      best = step_hz(step) / 1000000u;
    }
    put_text("all OK up to ");
    put_dec(best, 3);
    put_text(" MHz: ");
    put_text(test_names[test]);
    put_text("\r\n");
  }
  for (uint32_t step = 0; step < step_count(); step++) {
    for (uint32_t test = 0; test < TEST_COUNT; test++) {
      if (log.results[step][test].status != NOT_RUN) {
        put_result(step, test);
      }
    }
  }
  put_text("SWEEP FINISHED\r\n");
}

// ---------------------------------------------------------------------- sweep

static bool is_dropped(uint32_t test) {
  return log.crashes[test] >= MAX_CRASHES;
}

static bool are_all_dropped(void) {
  for (uint32_t test = 0; test < TEST_COUNT; test++) {
    if (!is_dropped(test)) {
      return false;
    }
  }
  return true;
}

// Counts the result and moves on to the next test that is still active.
static void finish_test(void) {
  const enum status status = log.results[log.step][log.test].status;
  const bool is_crash = status == FAULT || status == HANG || status == NO_CLOCK;
  log.crashes[log.test] = is_crash ? log.crashes[log.test] + 1 : 0;
  put_result(log.step, log.test);

  do {
    if (++log.test == TEST_COUNT) {
      log.test = 0;
      log.step++;
    }
  } while (log.step < step_count() && is_dropped(log.test) &&
           !are_all_dropped());

  if (log.step >= step_count() || are_all_dropped()) {
    log.phase = FINISHED;
  }
}

static void handle_crash(enum status status) {
  if (log.phase == REFERENCE) {
    const uint32_t setting = log.wait_states;
    finish_reference(status);
    put_wait_states(setting);
  } else {
    log.results[log.step][log.test].status = status;
    finish_test();
  }
}

__attribute__((noreturn)) static void show_summary(void) {
  for (;;) {
    put_summary();
    for (uint32_t ms = 0; ms < REPORT_PERIOD_MS; ms += 2250) {
      led_set(true);
      delay_ms(2000);
      led_set(false);
      delay_ms(250);
    }
  }
}

__attribute__((noreturn)) static void show_log_lost(uint32_t last_test) {
  for (;;) {
    put_text("\r\n== bluepill-speed == " COMMIT "\r\nLOG LOST in a crash ");
    if (last_test & BKP_REFERENCE) {
      put_text("with ");
      put_dec(last_test & 0xFu, 0);
      put_text(" wait states");
    } else {
      put_text("at ");
      put_dec(step_hz(last_test >> 4) / 1000000u, 0);
      put_text(" MHz, ");
      put_text(test_names[(last_test & 0xFu) % TEST_COUNT]);
    }
    put_text(". Press reset for a new sweep.\r\n");
    delay_ms(REPORT_PERIOD_MS);
  }
}

int main(void) {
  const enum boot_reason reason = get_boot_reason();
  const bool has_log = load_log();
  init_board();

  const bool was_crash =
      reason == BOOT_AFTER_HANG || reason == BOOT_AFTER_FAULT;
  if (reason == BOOT_LOG_LOST || (was_crash && !has_log)) {
    // Do not start again, or a chip could crash in an endless loop.
    show_log_lost(BKP_DR1);
  }
  if (reason == BOOT_AFTER_HANG) {
    handle_crash(HANG);
  } else if (reason == BOOT_AFTER_FAULT) {
    handle_crash(FAULT);
  } else if (!has_log || reason != BOOT_PLANNED) {
    clear_log();
    log.started_by = reason;
    put_header();
    init_rtc();
  }
  save_log();

  if (log.phase == FINISHED) {
    show_summary();
  }
  sync_rtc();
  if (log.phase == REFERENCE) {
    const uint32_t setting = log.wait_states;
    run_reference();
    if (setting == 0) {
      put_reference();
    }
    put_wait_states(setting);
  } else {
    run_step();
    finish_test();
  }
  save_log();
  // Also stops the watchdog.
  planned_reset();
}

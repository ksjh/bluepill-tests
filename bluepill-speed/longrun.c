// SPDX-License-Identifier: GPL-3.0-or-later
//
// Blue Pill long run: stays at one clock frequency until the power goes off.
// Each round runs CoreMark from flash, reads the whole flash again and again,
// runs CoreMark from RAM and the timer test, then prints a complete report.
// Crashes and errors are counted, and the run goes on. Never erases or writes
// the flash.
//
// UART (PA9, 115200 8N1): report after every round, about every 40 s.
// LED (PC13): on = no errors so far. Off = there were errors.
#include "board.h"
#include "hw.h"
#include <stddef.h>

#define TEST_SECONDS 10u
#define REFERENCE_SECONDS 1u
#define DEFAULT_MH2103A_HZ 256000000u
#define DEFAULT_F103_HZ 72000000u
#define MAX_EVENTS 8u
#define BLANK_VALUE 0xFFFFu
// 4 KiB. With less erased flash, the read test misses its most frequent error.
#define MIN_BLANK_VALUES 2048u

// The reference runs directly from the crystal. It calibrates the RTC anew in
// every round, because the internal RC oscillator drifts with temperature.
enum test { REFERENCE, FLASH, FLASH_READ, RAM, TIMERS, TEST_COUNT };

static const char *const test_names[TEST_COUNT] = {[REFERENCE] = "reference",
                                                   [FLASH] = "flash",
                                                   [FLASH_READ] = "flash read",
                                                   [RAM] = "RAM",
                                                   [TIMERS] = "timers"};

struct event {
  uint32_t seconds;
  uint16_t test;
  uint16_t status;
  // Last value before the error.
  int32_t celsius_x10;
};

struct log {
  uint32_t magic;
  uint32_t started_by;
  uint32_t tick_hz;
  uint32_t last_ticks;
  uint32_t test;
  uint32_t rounds;
  uint64_t elapsed_ms;
  uint32_t passes[TEST_COUNT];
  uint32_t errors[TEST_COUNT];
  uint32_t scores_x10[TEST_COUNT];
  struct timer_check timers[TIMER_COUNT];
  // What the whole flash contains, read at 8 MHz when the run started.
  uint32_t flash_checksum;
  uint32_t blank_values;
  // Passes over the whole flash at full speed, and those that differed.
  uint32_t read_passes;
  uint32_t wrong_checksums;
  uint32_t wrong_blank_counts;
  uint32_t pauses;
  uint32_t longest_pause_cycles;
  uint32_t min_khz;
  uint32_t max_khz;
  uint32_t has_temperature;
  int32_t start_celsius_x10;
  int32_t min_celsius_x10;
  int32_t max_celsius_x10;
  struct temperature temperature;
  uint32_t min_supply_mv;
  uint32_t max_supply_mv;
  // The latest errors. Event number n is at n % MAX_EVENTS.
  uint32_t event_count;
  uint32_t first_event_seconds;
  struct event events[MAX_EVENTS];
  // Kept when a new run starts, as long as the RAM keeps its content.
  uint32_t has_previous;
  uint32_t previous_seconds;
  uint32_t previous_errors;
  uint32_t checksum;
};

#define LOG_MAGIC 0x10264297u

// Not cleared by the startup code.
__attribute__((section(".noinit"))) static struct log log;

// ------------------------------------------------------------------------ log

static uint32_t log_checksum(void) {
  return get_checksum(&log, offsetof(struct log, checksum));
}

static void save_log(void) { log.checksum = log_checksum(); }

static bool is_log_valid(void) {
  return log.magic == LOG_MAGIC && log.checksum == log_checksum();
}

static uint32_t get_seconds(void) {
  return divide_64(log.elapsed_ms, 1000);
}

static void start_log(enum boot_reason reason) {
  const bool has_previous = is_log_valid();
  const uint32_t seconds = has_previous ? get_seconds() : 0;
  const uint32_t errors = has_previous ? log.event_count : 0;
  clear_words(&log, sizeof log);
  log.magic = LOG_MAGIC;
  log.started_by = reason;
  log.has_previous = has_previous;
  log.previous_seconds = seconds;
  log.previous_errors = errors;
}

static bool has_errors(void) {
  return log.event_count > 0 || log.started_by == BOOT_LOG_LOST;
}

// The RTC keeps running during resets and crashes.
static void update_time(void) {
  const uint32_t now = flash_rtc_ticks();
  if (log.tick_hz > 0) {
    log.elapsed_ms +=
        divide_64((uint64_t)(now - log.last_ticks) * 1000u, log.tick_hz);
  }
  log.last_ticks = now;
}

static void add_event(enum status status) {
  struct event *event = &log.events[log.event_count % MAX_EVENTS];
  event->seconds = get_seconds();
  event->test = (uint16_t)log.test;
  event->status = (uint16_t)status;
  event->celsius_x10 = log.temperature.celsius_x10;
  if (log.event_count == 0) {
    log.first_event_seconds = event->seconds;
  }
  log.event_count++;
  log.errors[log.test]++;
}

// Called right after a test, while the chip is still warm from it.
static void update_temperature(void) {
  struct temperature t;
  if (!read_temperature(&t)) {
    return;
  }
  if (!log.has_temperature) {
    log.has_temperature = 1;
    log.start_celsius_x10 = t.celsius_x10;
    log.min_celsius_x10 = t.celsius_x10;
    log.max_celsius_x10 = t.celsius_x10;
    log.min_supply_mv = t.supply_mv;
    log.max_supply_mv = t.supply_mv;
  }
  if (t.supply_mv < log.min_supply_mv) {
    log.min_supply_mv = t.supply_mv;
  }
  if (t.supply_mv > log.max_supply_mv) {
    log.max_supply_mv = t.supply_mv;
  }
  if (t.celsius_x10 < log.min_celsius_x10) {
    log.min_celsius_x10 = t.celsius_x10;
  }
  if (t.celsius_x10 > log.max_celsius_x10) {
    log.max_celsius_x10 = t.celsius_x10;
  }
  log.temperature = t;
}

// ---------------------------------------------------------------------- tests

static uint32_t get_flash_checksum(void) {
  return get_checksum((const void *)FLASH_START, get_flash_kb() * 1024u);
}

// Erased 16-bit values. They are the first to be read wrongly at high clocks. If
// all of them change in the same way, the changes cancel out in the checksum, but
// not here.
static uint32_t count_blank(void) {
  uint32_t count = 0;
  const uint32_t end = FLASH_START + get_flash_kb() * 1024u;
  for (uint32_t address = FLASH_START; address < end; address += 2) {
    count += REG16(address) == BLANK_VALUE;
  }
  return count;
}

static uint32_t get_multiplier(void) {
  const bool is_mh2103a_chip = is_mh2103a();
  const uint32_t max = is_mh2103a_chip ? MH2103A_MAX_MULTIPLIER : F103_MAX_MULTIPLIER;
#ifdef LONGRUN_HZ
  const uint32_t hz = LONGRUN_HZ;
#else
  const uint32_t hz = is_mh2103a_chip ? DEFAULT_MH2103A_HZ : DEFAULT_F103_HZ;
#endif
  const uint32_t multiplier = hz / HSE_HZ;
  return multiplier < 2 ? 2 : multiplier > max ? max : multiplier;
}

static void merge_timer(struct timer_check *all, const struct timer_check *new) {
  all->speed_x1000 = new->speed_x1000;
  if (new->min_deviation < all->min_deviation) {
    all->min_deviation = new->min_deviation;
  }
  if (new->max_deviation > all->max_deviation) {
    all->max_deviation = new->max_deviation;
  }
  log.pauses += new->pauses;
  if (new->longest_pause_cycles > log.longest_pause_cycles) {
    log.longest_pause_cycles = new->longest_pause_cycles;
  }
}

static enum status run_reference(void) {
  struct measurement m;
  clear_words(&m, sizeof m);
  const struct setup s = {
      .multiplier = 1,
      .hz = HSE_HZ,
      .duration_ticks = REFERENCE_SECONDS * NOMINAL_TICK_HZ,
  };
  const enum status status = run_guarded(&s, false, &m);
  if (status == OK) {
    log.tick_hz = divide_64((uint64_t)HSE_HZ * m.ticks, m.cycles);
  }
  return status;
}

// The clock is the same in all tests except the reference.
static struct setup get_setup(void) {
  const bool is_mh2103a_chip = is_mh2103a();
  const uint32_t multiplier = get_multiplier();
  return (struct setup){
      .multiplier = multiplier,
      .hz = multiplier * HSE_HZ,
      // The MH2103A family sets its flash timing in its own clock routine.
      .flash_wait_states = is_mh2103a_chip ? 0 : 2,
      .duration_ticks = TEST_SECONDS * log.tick_hz,
      .is_mh2103a = is_mh2103a_chip,
      .test_timers = log.test == TIMERS,
  };
}

static enum status check_clock(const struct measurement *m, uint32_t hz) {
  const uint32_t khz = get_khz(m, log.tick_hz);
  log.min_khz = log.min_khz == 0 || khz < log.min_khz ? khz : log.min_khz;
  log.max_khz = khz > log.max_khz ? khz : log.max_khz;
  return is_clock_right(khz, hz) ? OK : WRONG_CLOCK;
}

// Reads the flash as data. The code runs from flash too, as in most programs.
// The log only changes at the end, because its checksum must fit after a crash.
static enum status run_flash_read(void) {
  const struct setup s = get_setup();
  struct measurement m;
  uint32_t passes = 0;
  uint32_t wrong_checksums = 0;
  uint32_t wrong_blank_counts = 0;
  start_guard();
  if (!flash_clock_up(&s)) {
    flash_clock_down();
    stop_guard();
    return NO_CLOCK;
  }
  const uint32_t start_ticks = flash_rtc_ticks();
  const uint32_t start_cycles = DWT_CYCCNT;
  do {
    wrong_checksums += get_flash_checksum() != log.flash_checksum;
    wrong_blank_counts += count_blank() != log.blank_values;
    passes++;
    IWDG_KR = IWDG_KR_FEED;
    m.ticks = flash_rtc_ticks() - start_ticks;
    m.cycles = DWT_CYCCNT - start_cycles;
  } while (m.ticks < s.duration_ticks);
  flash_clock_down();
  stop_guard();

  log.read_passes += passes;
  log.wrong_checksums += wrong_checksums;
  log.wrong_blank_counts += wrong_blank_counts;
  const enum status status = check_clock(&m, s.hz);
  return wrong_checksums + wrong_blank_counts > 0 ? WRONG_RESULT : status;
}

static enum status run_at_speed(void) {
  struct measurement m;
  clear_words(&m, sizeof m);
  const struct setup s = get_setup();
  const enum status status = run_guarded(&s, log.test == RAM, &m);
  if (status == NO_CLOCK) {
    return status;
  }

  if (log.test == TIMERS) {
    merge_timer(&log.timers[0], &m.timers[0]);
    merge_timer(&log.timers[1], &m.timers[1]);
  }
  if (status != OK) {
    return status;
  }
  log.scores_x10[log.test] = get_score_x10(&m, get_khz(&m, log.tick_hz));
  return check_clock(&m, s.hz);
}

// --------------------------------------------------------------------- report

static void put_two_digits(uint32_t value) {
  put_char((char)('0' + value / 10 % 10));
  put_char((char)('0' + value % 10));
}

// Days and hh:mm:ss.
static void put_time(uint32_t seconds) {
  put_dec(seconds / 86400u, 3);
  put_text(" d ");
  put_two_digits(seconds / 3600u % 24u);
  put_char(':');
  put_two_digits(seconds / 60u % 60u);
  put_char(':');
  put_two_digits(seconds % 60u);
}

static void put_celsius(int32_t celsius_x10) {
  if (celsius_x10 < 0) {
    put_char('-');
    celsius_x10 = -celsius_x10;
  }
  put_tenths((uint32_t)celsius_x10, 0);
}

static void put_temperature(void) {
  put_text("chip temp   ");
  if (!log.has_temperature) {
    put_text("not available\r\n");
    return;
  }
  put_text("now ");
  put_celsius(log.temperature.celsius_x10);
  put_text("   min ");
  put_celsius(log.min_celsius_x10);
  put_text("   max ");
  put_celsius(log.max_celsius_x10);
  put_text("   at start ");
  put_celsius(log.start_celsius_x10);
  put_text(" C, uncalibrated (sensor ");
  put_dec(log.temperature.sensor_mv, 0);
  put_text(" mV)\r\nsupply      now ");
  put_dec(log.temperature.supply_mv, 0);
  put_text("   min ");
  put_dec(log.min_supply_mv, 0);
  put_text("   max ");
  put_dec(log.max_supply_mv, 0);
  put_text(" mV\r\n");
}

static void put_read_details(void) {
  put_text("            ");
  put_dec(log.read_passes, 0);
  put_text(" x ");
  put_dec(get_flash_kb(), 0);
  put_text(" KiB, wrong: ");
  put_dec(log.wrong_checksums, 0);
  put_text(" checksums, ");
  put_dec(log.wrong_blank_counts, 0);
  put_text(" counts of ");
  put_dec(log.blank_values, 0);
  put_text(" erased values\r\n");
  if (log.blank_values < MIN_BLANK_VALUES) {
    put_text("            TOO LITTLE ERASED FLASH for a strict test, see README\r\n");
  }
}

static void put_test(enum test test) {
  put_padded(test_names[test], 12);
  put_text("passed ");
  put_dec(log.passes[test], 7);
  put_text("   errors ");
  put_dec(log.errors[test], 5);
  if (log.scores_x10[test] > 0 && test != TIMERS) {
    put_text("   CoreMark ");
    put_tenths(log.scores_x10[test], 0);
  }
  if (test == TIMERS && log.passes[test] + log.errors[test] > 0) {
    put_timer("   TIM1 x", &log.timers[0]);
    put_timer("  TIM2 x", &log.timers[1]);
    put_text("\r\n            ");
    put_pauses(log.pauses, log.longest_pause_cycles);
  }
  put_text("\r\n");
}

static void put_events(void) {
  if (log.event_count == 0) {
    return;
  }
  put_text("first error ");
  put_time(log.first_event_seconds);
  put_text("\r\nlatest errors:\r\n");
  const uint32_t first =
      log.event_count > MAX_EVENTS ? log.event_count - MAX_EVENTS : 0;
  for (uint32_t n = first; n < log.event_count; n++) {
    const struct event *event = &log.events[n % MAX_EVENTS];
    put_text("            ");
    put_time(event->seconds);
    put_text("  ");
    put_padded(test_names[event->test], 11);
    put_padded(status_names[event->status], 13);
    if (log.has_temperature) {
      put_text("at ");
      put_celsius(event->celsius_x10);
      put_text(" C");
    }
    put_text("\r\n");
  }
}

static void put_report(void) {
  put_text("\r\n== bluepill-longrun == " COMMIT "\r\n");
  put_chip();
  put_text("clock       ");
  put_dec(get_multiplier() * (HSE_HZ / 1000000u), 0);
  put_text(" MHz, from ");
  put_input();
  if (log.max_khz > 0) {
    put_text(", measured ");
    put_tenths(log.min_khz / 100u, 0);
    put_text(" to ");
    put_tenths(log.max_khz / 100u, 0);
    put_text(" MHz");
  }
  put_text("\r\nrunning     ");
  put_time(get_seconds());
  put_text("   rounds ");
  put_dec(log.rounds, 0);
  put_text("   started by ");
  put_text(boot_reason_names[log.started_by]);
  put_text("\r\n");
  put_temperature();
  put_test(FLASH);
  put_test(FLASH_READ);
  put_read_details();
  put_test(RAM);
  put_test(TIMERS);
  if (log.errors[REFERENCE] > 0) {
    put_test(REFERENCE);
  }
  put_events();
  if (log.has_previous) {
    put_text("last run    ");
    put_time(log.previous_seconds);
    put_text("   errors ");
    put_dec(log.previous_errors, 0);
    put_text("\r\n");
  }
  put_text(has_errors() ? "STATUS: ERRORS\r\n" : "STATUS: NO ERRORS\r\n");
}

// ----------------------------------------------------------------------- main

static void finish_test(enum status status) {
  if (status == OK) {
    log.passes[log.test]++;
  } else {
    add_event(status);
  }
  if (log.tick_hz == 0) {
    // Without a reference there is nothing else to do: report and try again.
    put_report();
    delay_ms(1000);
    return;
  }
  if (++log.test == TEST_COUNT) {
    log.test = REFERENCE;
    log.rounds++;
    put_report();
  }
}

int main(void) {
  const enum boot_reason reason = get_boot_reason();
  init_board();

  const bool was_crash =
      reason == BOOT_AFTER_FAULT || reason == BOOT_AFTER_HANG;
  if (is_log_valid() && (was_crash || reason == BOOT_PLANNED)) {
    sync_rtc();
    update_time();
    if (was_crash) {
      finish_test(reason == BOOT_AFTER_FAULT ? FAULT : HANG);
    }
  } else {
    start_log(was_crash ? BOOT_LOG_LOST : reason);
    init_rtc();
    sync_rtc();
    log.last_ticks = flash_rtc_ticks();
    log.flash_checksum = get_flash_checksum();
    log.blank_values = count_blank();
    update_temperature();
    put_report();
  }
  save_log();

  led_set(!has_errors());
  const enum status status =
      log.test == REFERENCE    ? run_reference()
      : log.test == FLASH_READ ? run_flash_read()
                               : run_at_speed();
  update_temperature();
  led_set(false);
  update_time();
  finish_test(status);
  save_log();
  // Every test starts from a reset, which also stops the watchdog.
  planned_reset();
}

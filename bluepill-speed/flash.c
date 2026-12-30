// SPDX-License-Identifier: GPL-3.0-or-later
//
// Blue Pill flash test: erases, writes and reads the flash at several clock
// frequencies, the way a program does that stores its settings there.
//
// Uses the last 4 KiB of the first 64 KiB (0x0800F000 to 0x0800FFFF). One run
// erases a page 4 to 18 times.
//
// UART (PA9, 115200 8N1): the report repeats when the test is finished.
// LED (PC13): on = testing. Then 2 s on, 0.25 s off = passed. Fast blinking =
// there were errors.
#include "board.h"
#include "hw.h"
#include <stddef.h>

#define AREA_ADDRESS 0x0800F000u
#define AREA_SIZE 4096u
#define PAGE_SIZE 1024u
// The page that is erased alone. It has neighbours on both sides.
#define SINGLE_PAGE (AREA_ADDRESS + PAGE_SIZE)
#define FLASH_START 0x08000000u
#define MIN_FLASH_KB 64u
#define MAX_FLASH_KB 128u

#define READ_SECONDS 1u
#define RTC_CALIBRATION_MS 200u
// The reference is the internal oscillator, which is not very accurate.
#define MAX_CLOCK_ERROR_PERCENT 5u
#define REPORT_PAUSE_MS 5000u

struct config {
  // Rounded down to a multiple of the input clock.
  uint32_t hz;
  uint32_t wait_states;
};

#define MAX_CONFIGS 6u

// ST defines 2 wait states up to 72 MHz. 3 is a reserved setting.
static const struct config f103_configs[] = {
    {72000000u, 2},  {96000000u, 2},  {104000000u, 2},
    {104000000u, 3}, {112000000u, 3}, {120000000u, 3},
};
// With an input of 10 MHz: 70, 100, 200 and 250 MHz. This chip sets its flash
// timing in its own clock routine.
static const struct config mh2103a_configs[] = {
    {72000000u, 0}, {104000000u, 0}, {200000000u, 0}, {256000000u, 0}};
#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

enum step { ERASE, WRITE, NEIGHBOURS, READ, AFTER_RESET, STEP_COUNT };

static const char *const step_names[STEP_COUNT] = {
    [ERASE] = "erase",
    [WRITE] = "write",
    [NEIGHBOURS] = "neighbours",
    [READ] = "read",
    [AFTER_RESET] = "after reset"};

struct result {
  uint32_t status;
  // The step that was running, to know where a crash happened.
  uint32_t step;
  // Wrong 16-bit values. READ: number of passes with a wrong checksum.
  uint32_t errors[STEP_COUNT];
  // Errors reported by the flash controller itself.
  uint32_t controller_errors;
  // Repeated reads of the test area, where every value is known.
  uint32_t area_reads;
  uint32_t area_errors;
  // The first wrong value.
  uint32_t wrong_address;
  uint32_t wrong_value;
  uint32_t right_value;
  // RCC_CR when the clock did not start.
  uint32_t clock_state;
  uint32_t khz;
  uint32_t read_passes;
  uint32_t page_erase_us;
  uint32_t write_ns;
};

struct log {
  uint32_t magic;
  uint32_t clock;
  uint32_t tick_hz;
  // Everything outside the test area: below and above it.
  uint32_t checksum_below;
  uint32_t checksum_above;
  // What was in the test area before this run.
  uint32_t old_pattern;
  uint32_t old_errors;
  struct result results[MAX_CONFIGS];
  uint32_t checksum;
};

#define LOG_MAGIC 0xF1A54E57u

// Not cleared by the startup code.
__attribute__((section(".noinit"))) static struct log log;

static void save_log(void) {
  log.checksum = get_checksum(&log, offsetof(struct log, checksum));
}

static bool is_log_valid(void) {
  return log.magic == LOG_MAGIC &&
         log.checksum == get_checksum(&log, offsetof(struct log, checksum));
}

static struct result *current(void) { return &log.results[log.clock]; }

// Saved at once, so that it is still known after a crash.
static void start_step(enum step step) {
  current()->step = step;
  save_log();
  IWDG_KR = IWDG_KR_FEED;
}

// ----------------------------------------------------------- flash controller

static void unlock_flash(void) {
  if (FLASH_CR & FLASH_CR_LOCK) {
    FLASH_KEYR = FLASH_KEY1;
    FLASH_KEYR = FLASH_KEY2;
  }
}

// If the controller never finishes, the watchdog ends the test: HANG.
static void wait_for_flash(void) {
  while (FLASH_SR & FLASH_SR_BSY) {
  }
  if (FLASH_SR & FLASH_SR_ERRORS) {
    current()->controller_errors++;
  }
  // Writing ones clears the flags.
  FLASH_SR = FLASH_SR_ERRORS | FLASH_SR_EOP;
}

static void erase_page(uint32_t address) {
  FLASH_CR |= FLASH_CR_PER;
  FLASH_AR = address;
  FLASH_CR |= FLASH_CR_STRT;
  wait_for_flash();
  FLASH_CR &= ~FLASH_CR_PER;
  IWDG_KR = IWDG_KR_FEED;
}

// ------------------------------------------------------------------- patterns

// Every address and every setting (pattern 1 to 6) gets different data.
static uint16_t get_pattern(uint32_t address, uint32_t pattern) {
  const uint32_t mixed = (address / 2 + pattern * 0x10000u) * 0x85EBCA77u;
  return (uint16_t)(mixed >> 16);
}

static void write_pattern(uint32_t address, uint32_t size, uint32_t pattern) {
  FLASH_CR |= FLASH_CR_PG;
  for (uint32_t end = address + size; address < end; address += 2) {
    REG16(address) = get_pattern(address, pattern);
    wait_for_flash();
    IWDG_KR = IWDG_KR_FEED;
  }
  FLASH_CR &= ~FLASH_CR_PG;
}

static uint32_t compare(uint32_t address, uint32_t expected) {
  const uint32_t value = REG16(address);
  struct result *r = current();
  if (value == expected) {
    return 0;
  }
  if (r->wrong_address == 0) {
    r->wrong_address = address;
    r->wrong_value = value;
    r->right_value = expected;
  }
  return 1;
}

static uint32_t count_not_blank(uint32_t address, uint32_t size) {
  uint32_t errors = 0;
  for (uint32_t end = address + size; address < end; address += 2) {
    errors += compare(address, 0xFFFFu);
  }
  return errors;
}

static uint32_t count_wrong(uint32_t address, uint32_t size, uint32_t pattern) {
  uint32_t errors = 0;
  for (uint32_t end = address + size; address < end; address += 2) {
    errors += compare(address, get_pattern(address, pattern));
  }
  return errors;
}

// ----------------------------------------------------------------------- test

static uint32_t get_flash_kb(void) {
  const uint32_t kb = FLASH_SIZE_KB;
  return kb < MIN_FLASH_KB ? MIN_FLASH_KB : kb > MAX_FLASH_KB ? MAX_FLASH_KB : kb;
}

static uint32_t get_checksum_below(void) {
  return get_checksum((const void *)FLASH_START, AREA_ADDRESS - FLASH_START);
}

static uint32_t get_checksum_above(void) {
  const uint32_t start = AREA_ADDRESS + AREA_SIZE;
  const uint32_t end = FLASH_START + get_flash_kb() * 1024u;
  return get_checksum((const void *)start, end - start);
}

static void write_area(uint32_t pattern) {
  start_step(ERASE);
  for (uint32_t offset = 0; offset < AREA_SIZE; offset += PAGE_SIZE) {
    erase_page(AREA_ADDRESS + offset);
  }
  current()->errors[ERASE] += count_not_blank(AREA_ADDRESS, AREA_SIZE);

  start_step(WRITE);
  write_pattern(AREA_ADDRESS, AREA_SIZE, pattern);
  current()->errors[WRITE] += count_wrong(AREA_ADDRESS, AREA_SIZE, pattern);
}

// Erases and rewrites one page. The other three must keep their data.
static void rewrite_single_page(uint32_t pattern, uint32_t mhz) {
  struct result *r = current();
  start_step(ERASE);
  uint32_t start = DWT_CYCCNT;
  erase_page(SINGLE_PAGE);
  r->page_erase_us = (DWT_CYCCNT - start) / mhz;
  r->errors[ERASE] += count_not_blank(SINGLE_PAGE, PAGE_SIZE);

  start_step(NEIGHBOURS);
  const uint32_t next_page = SINGLE_PAGE + PAGE_SIZE;
  r->errors[NEIGHBOURS] +=
      count_wrong(AREA_ADDRESS, SINGLE_PAGE - AREA_ADDRESS, pattern) +
      count_wrong(next_page, AREA_ADDRESS + AREA_SIZE - next_page, pattern);

  start_step(WRITE);
  start = DWT_CYCCNT;
  write_pattern(SINGLE_PAGE, PAGE_SIZE, pattern);
  r->write_ns = (DWT_CYCCNT - start) / (PAGE_SIZE / 2) * 1000u / mhz;
  r->errors[WRITE] += count_wrong(SINGLE_PAGE, PAGE_SIZE, pattern);
}

// Reads all other flash again and again. This also shows if erasing has
// destroyed anything outside the test area. Measures the clock on the side.
static void read_everything(uint32_t pattern) {
  struct result *r = current();
  start_step(READ);
  struct measurement m;
  const uint32_t start_ticks = flash_rtc_ticks();
  const uint32_t start_cycles = DWT_CYCCNT;
  do {
    r->errors[READ] += get_checksum_below() != log.checksum_below ||
                       get_checksum_above() != log.checksum_above;
    r->read_passes++;
    r->area_errors += count_wrong(AREA_ADDRESS, AREA_SIZE, pattern);
    r->area_reads += AREA_SIZE / 2;
    // Otherwise a crash here would look like a lost log and start a new run.
    save_log();
    IWDG_KR = IWDG_KR_FEED;
    m.ticks = flash_rtc_ticks() - start_ticks;
    m.cycles = DWT_CYCCNT - start_cycles;
  } while (m.ticks < READ_SECONDS * log.tick_hz);
  r->khz = get_khz(&m, log.tick_hz);
}

static const struct config *get_config(uint32_t clock) {
  return is_mh2103a() ? &mh2103a_configs[clock] : &f103_configs[clock];
}

static uint32_t get_multiplier(uint32_t clock) {
  return get_config(clock)->hz / HSE_HZ;
}

static uint32_t get_mhz(uint32_t clock) {
  return get_multiplier(clock) * (HSE_HZ / 1000000u);
}

static uint32_t get_clock_count(void) {
  return is_mh2103a() ? COUNT(mh2103a_configs) : COUNT(f103_configs);
}

static uint32_t count_errors(const struct result *r) {
  uint32_t errors = r->controller_errors + r->area_errors;
  for (uint32_t step = 0; step < STEP_COUNT; step++) {
    errors += r->errors[step];
  }
  return errors;
}

static bool is_clock_wrong(const struct result *r, uint32_t mhz) {
  const uint32_t expected = mhz * 1000u;
  const uint32_t error = r->khz > expected ? r->khz - expected : expected - r->khz;
  return error > expected / 100u * MAX_CLOCK_ERROR_PERCENT;
}

static void run_test(void) {
  const uint32_t mhz = get_mhz(log.clock);
  const uint32_t pattern = log.clock + 1;
  struct result *r = current();
  const struct setup s = {
      .multiplier = get_multiplier(log.clock),
      .hz = mhz * 1000000u,
      .flash_wait_states = get_config(log.clock)->wait_states,
      .is_mh2103a = is_mh2103a(),
  };
  start_guard();
  if (!flash_clock_up(&s)) {
    r->clock_state = RCC_CR;
    flash_clock_down();
    stop_guard();
    r->status = NO_CLOCK;
    return;
  }
  unlock_flash();
  write_area(pattern);
  rewrite_single_page(pattern, mhz);
  if (r->errors[NEIGHBOURS] > 0) {
    // Restore them, so that the check after the reset starts from good data.
    write_area(pattern);
  }
  read_everything(pattern);
  FLASH_CR |= FLASH_CR_LOCK;
  flash_clock_down();
  stop_guard();
  r->status = is_clock_wrong(r, mhz) ? WRONG_CLOCK : OK;
}

// After the reset, at 8 MHz: did the data really reach the flash?
static void check_after_reset(void) {
  struct result *r = current();
  if (r->status == OK) {
    r->step = AFTER_RESET;
    r->errors[AFTER_RESET] = count_wrong(AREA_ADDRESS, AREA_SIZE, log.clock + 1);
    if (count_errors(r) > 0) {
      r->status = WRONG_RESULT;
    }
  }
}

// --------------------------------------------------------------------- report

static bool has_crashed(const struct result *r) {
  return r->status == FAULT || r->status == HANG;
}

static void put_result(uint32_t clock) {
  const struct result *r = &log.results[clock];
  put_dec(get_mhz(clock), 4);
  put_text(" MHz ");
  put_dec(get_config(clock)->wait_states, 0);
  put_text("WS  ");
  put_padded(status_names[r->status], 14);
  if (r->status == NO_CLOCK) {
    put_text(!(r->clock_state & RCC_CR_HSERDY)   ? "the crystal did not start"
             : !(r->clock_state & RCC_CR_PLLRDY) ? "the PLL did not lock"
                                                 : "the clock did not switch");
    put_text("\r\n");
    return;
  }
  for (uint32_t step = 0; step < STEP_COUNT; step++) {
    put_dec(r->errors[step], 5);
    put_text("  ");
  }
  put_dec(r->controller_errors, 5);
  if (has_crashed(r)) {
    put_text("   during: ");
    put_text(step_names[r->step]);
  } else {
    put_text("   ");
    put_tenths(r->page_erase_us / 100u, 6);
    put_text(" ms ");
    put_tenths(r->write_ns / 100u, 6);
    put_text(" us ");
    put_dec(r->read_passes, 5);
    put_text(" x  ");
    put_tenths(r->khz / 100u, 5);
    put_text(" MHz");
  }
  put_text("\r\n");
  if (r->wrong_address != 0) {
    put_text("               test area: ");
    put_dec(r->area_errors, 0);
    put_text(" of ");
    put_dec(r->area_reads, 0);
    put_text(" reads wrong, first at 0x");
    put_hex(r->wrong_address);
    put_text(": ");
    put_hex(r->wrong_value);
    put_text(" instead of ");
    put_hex(r->right_value);
    put_text("\r\n");
  }
}

static void put_old_data(void) {
  put_text("old data    ");
  if (log.old_errors == 0) {
    put_text("intact, written at ");
    put_dec(get_mhz(log.old_pattern - 1), 0);
    put_text(" MHz ");
    put_dec(get_config(log.old_pattern - 1)->wait_states, 0);
    put_text("WS in the last run\r\n");
  } else if (log.old_errors > AREA_SIZE / 4) {
    put_text("none (normal in the first run)\r\n");
  } else {
    put_dec(log.old_errors, 0);
    put_text(" WRONG VALUES in the data of the last run\r\n");
  }
}

static bool has_passed(void) {
  // More than half wrong is not a damaged pattern, but no pattern at all.
  bool passed = log.old_errors == 0 || log.old_errors > AREA_SIZE / 4;
  for (uint32_t clock = 0; clock < get_clock_count(); clock++) {
    passed = passed && log.results[clock].status == OK;
  }
  return passed;
}

static void put_report(void) {
  put_text("\r\n== bluepill-flash == " COMMIT "\r\n");
  put_chip();
  put_text("input       ");
  put_input();
  put_text("\r\nflash       ");
  put_dec(get_flash_kb(), 0);
  put_text(" KiB, test area 0x0800F000 to 0x0800FFFF\r\n");
  put_old_data();
  put_text("                             number of errors in\r\n"
           "   clock      result        erase  write  neigh   read  reset   ctrl"
           "   1 page    1 write    read     measured\r\n");
  for (uint32_t clock = 0; clock < log.clock; clock++) {
    put_result(clock);
  }
}

__attribute__((noreturn)) static void show_result(void) {
  const bool passed = has_passed();
  for (;;) {
    put_report();
    put_text(passed ? "PASSED" : "FAILED");
    put_text(". Power off and on: checks the old data, then tests again.\r\n");
    for (uint32_t ms = 0; ms < REPORT_PAUSE_MS;) {
      const uint32_t on_ms = passed ? 2000 : 100;
      const uint32_t off_ms = passed ? 250 : 100;
      led_set(true);
      delay_ms(on_ms);
      led_set(false);
      delay_ms(off_ms);
      ms += on_ms + off_ms;
    }
  }
}

// ----------------------------------------------------------------------- main

// Finds the pattern that fits best. After a power cycle this proves that the
// data was in the flash and not only in a RAM copy.
static void check_old_data(void) {
  log.old_errors = AREA_SIZE / 2;
  for (uint32_t pattern = 1; pattern <= get_clock_count(); pattern++) {
    const uint32_t errors = count_wrong(AREA_ADDRESS, AREA_SIZE, pattern);
    if (errors < log.old_errors) {
      log.old_errors = errors;
      log.old_pattern = pattern;
    }
  }
}

// RTC ticks per second, measured with the CPU clock of nominally 8 MHz.
static uint32_t measure_tick_hz(void) {
  const uint32_t start_ticks = flash_rtc_ticks();
  const uint32_t start_cycles = DWT_CYCCNT;
  delay_ms(RTC_CALIBRATION_MS);
  const uint32_t ticks = flash_rtc_ticks() - start_ticks;
  return divide_64((uint64_t)ticks * HSI_HZ, DWT_CYCCNT - start_cycles);
}

static void start_run(void) {
  clear_words(&log, sizeof log);
  log.magic = LOG_MAGIC;
  check_old_data();
  // Differences found here are not errors of the first test.
  clear_words(log.results, sizeof log.results);
  log.checksum_below = get_checksum_below();
  log.checksum_above = get_checksum_above();
  init_rtc();
  sync_rtc();
  log.tick_hz = measure_tick_hz();
}

int main(void) {
  const enum boot_reason reason = get_boot_reason();
  init_board();

  const bool was_crash =
      reason == BOOT_AFTER_FAULT || reason == BOOT_AFTER_HANG;
  if (is_log_valid() && (was_crash || reason == BOOT_PLANNED)) {
    if (was_crash) {
      current()->status = reason == BOOT_AFTER_FAULT ? FAULT : HANG;
    } else {
      check_after_reset();
    }
    log.clock++;
    sync_rtc();
  } else {
    if (was_crash || reason == BOOT_LOG_LOST) {
      put_text("\r\nLOG LOST in a crash. New run.\r\n");
    }
    start_run();
  }
  if (log.clock >= get_clock_count()) {
    // Not saved: the reset button starts a new run.
    show_result();
  }

  save_log();
  put_report();
  put_text("testing at ");
  put_dec(get_mhz(log.clock), 0);
  put_text(" MHz ");
  put_dec(get_config(log.clock)->wait_states, 0);
  put_text("WS ...\r\n");
  led_set(true);
  run_test();
  save_log();
  planned_reset();
}

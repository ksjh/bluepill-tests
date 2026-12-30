// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the sweep and the long run have in common: resets, serial port, RTC,
// watchdog and the start of a test.
#ifndef BOARD_H
#define BOARD_H

#include "bench.h"

#define HSI_HZ 8000000u
#define FLASH_START 0x08000000u
// Roughly: the RC oscillator has a wide tolerance.
#define NOMINAL_TICK_HZ 20000u
#define F103_MAX_MULTIPLIER 16u
#define MH2103A_MAX_MULTIPLIER 32u

enum boot_reason {
  BOOT_POWER_ON,
  BOOT_RESET,
  BOOT_PLANNED,
  BOOT_AFTER_FAULT,
  BOOT_AFTER_HANG,
  // The watchdog fired, and the RAM content did not survive.
  BOOT_LOG_LOST
};

extern const char *const status_names[STATUS_COUNT];
extern const char *const boot_reason_names[];

void init_board(void);
// Call once per start: it also clears the reset flags.
enum boot_reason get_boot_reason(void);
__attribute__((noreturn)) void planned_reset(void);
uint32_t get_checksum(const void *data, uint32_t size);
void clear_words(void *data, uint32_t size);
void copy_words(void *to, const void *from, uint32_t size);

void put_char(char ch);
void put_text(const char *text);
void put_padded(const char *text, uint32_t width);
void put_hex(uint32_t value);
void put_dec(uint32_t value, uint32_t width);
void put_tenths(uint32_t value_x10, uint32_t width);
void put_chip(void);
void put_input(void);
void put_timer(const char *name, const struct timer_check *check);
void put_pauses(uint32_t count, uint32_t longest_cycles);
void led_set(bool on);
void delay_ms(uint32_t ms);

void init_rtc(void);
void sync_rtc(void);

bool is_mh2103a(void);
// Between 64 and 128, whatever the chip says.
uint32_t get_flash_kb(void);

struct temperature {
  // Typical ST values are used, so the absolute error may exceed 20 degrees.
  // Differences are much more accurate.
  int32_t celsius_x10;
  uint32_t sensor_mv;
  uint32_t supply_mv;
};

// Uses the chip's internal sensor. Returns false if there is no plausible value.
bool read_temperature(struct temperature *t);
uint32_t divide_64(uint64_t dividend, uint32_t divisor);
// Between these two, a crash is noticed and reported after the reset.
void start_guard(void);
void stop_guard(void);
// Runs one test with watchdog and crash marker. May end in a reset.
enum status run_guarded(const struct setup *s, bool from_ram,
                        struct measurement *m);
uint32_t get_khz(const struct measurement *m, uint32_t tick_hz);
uint32_t get_score_x10(const struct measurement *m, uint32_t khz);
bool is_clock_right(uint32_t khz, uint32_t hz);

#endif

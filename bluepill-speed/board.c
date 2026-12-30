// SPDX-License-Identifier: GPL-3.0-or-later
#include "board.h"
#include "hw.h"

#define BAUD_RATE 115200u
// The RTC divides its input of about 40 kHz by two.
#define RTC_PRESCALER 1u
#define RTC_TIMEOUT_MS 100u
#define CLOCK_TOLERANCE_PERCENT 2u
#define LED_PIN 13
#define MIN_FLASH_KB 64u
#define MAX_FLASH_KB 128u

int main(void);

// --------------------------------------------------------------------- resets
// A marker in RAM, which survives a reset, tells the next start what happened.

#define MARKER_PLANNED 0x91A00ED1u
#define MARKER_RUNNING 0x20221166u
#define MARKER_FAULT 0xFA170FA1u

// Not cleared by the startup code.
__attribute__((section(".noinit"))) static volatile uint32_t marker;

static void wait_for_uart(void) {
  while (!(USART1_SR & USART_SR_TC)) {
  }
}

__attribute__((noreturn)) static void reset_chip(void) {
  __asm volatile("dsb");
  SCB_AIRCR = SCB_AIRCR_RESET;
  for (;;) {
  }
}

__attribute__((noreturn)) void planned_reset(void) {
  wait_for_uart();
  marker = MARKER_PLANNED;
  reset_chip();
}

static void Fault_Handler(void) {
  marker = MARKER_FAULT;
  reset_chip();
}

enum boot_reason get_boot_reason(void) {
  const uint32_t flags = RCC_CSR;
  const uint32_t last_marker = marker;
  RCC_CSR |= RCC_CSR_RMVF;
  marker = 0;

  if (last_marker == MARKER_PLANNED) {
    return BOOT_PLANNED;
  }
  if (last_marker == MARKER_FAULT) {
    return BOOT_AFTER_FAULT;
  }
  if (flags & RCC_CSR_IWDGRSTF) {
    return last_marker == MARKER_RUNNING ? BOOT_AFTER_HANG : BOOT_LOG_LOST;
  }
  return flags & RCC_CSR_PORRSTF ? BOOT_POWER_ON : BOOT_RESET;
}

uint32_t get_checksum(const void *data, uint32_t size) {
  const uint32_t *words = data;
  uint32_t sum = 0;
  for (uint32_t i = 0; i < size / 4; i++) {
    sum = (sum << 1 | sum >> 31) ^ words[i];
  }
  return ~sum;
}

void clear_words(void *data, uint32_t size) {
  uint32_t *words = data;
  for (uint32_t i = 0; i < size / 4; i++) {
    words[i] = 0;
  }
}

void copy_words(void *to, const void *from, uint32_t size) {
  uint32_t *target = to;
  const uint32_t *source = from;
  for (uint32_t i = 0; i < size / 4; i++) {
    target[i] = source[i];
  }
}

// ----------------------------------------------------------- UART, LED, delay

void put_char(char ch) {
  while (!(USART1_SR & USART_SR_TXE)) {
  }
  USART1_DR = (uint8_t)ch;
}

void put_text(const char *text) {
  while (*text) {
    put_char(*text++);
  }
}

void put_padded(const char *text, uint32_t width) {
  for (; *text; width -= width > 0) {
    put_char(*text++);
  }
  for (; width > 0; width--) {
    put_char(' ');
  }
}

void put_hex(uint32_t value) {
  for (int shift = 28; shift >= 0; shift -= 4) {
    put_char("0123456789ABCDEF"[(value >> shift) & 0xFu]);
  }
}

// Right-aligned.
void put_dec(uint32_t value, uint32_t width) {
  char digits[10];
  uint32_t count = 0;
  do {
    digits[count++] = (char)('0' + value % 10);
    value /= 10;
  } while (value > 0);
  for (; width > count; width--) {
    put_char(' ');
  }
  while (count > 0) {
    put_char(digits[--count]);
  }
}

void put_tenths(uint32_t value_x10, uint32_t width) {
  // The point and the last digit take two places.
  put_dec(value_x10 / 10, width > 2 ? width - 2 : 0);
  put_char('.');
  put_char((char)('0' + value_x10 % 10));
}

void delay_ms(uint32_t ms) {
  for (; ms > 0; ms--) {
    const uint32_t start = DWT_CYCCNT;
    while (DWT_CYCCNT - start < HSI_HZ / 1000u) {
    }
  }
}

// The Blue Pill LED is active low. BSRR: low half sets, high half resets.
void led_set(bool on) {
  GPIOC_BSRR = on ? (1u << (LED_PIN + 16)) : (1u << LED_PIN);
}

void init_board(void) {
  // A debug probe may have left the setting to stop the CPU at every reset.
  DEMCR = (DEMCR & ~DEMCR_VC_CORERESET) | DEMCR_TRCENA;
  DWT_CTRL |= DWT_CTRL_CYCCNTENA;

  RCC_APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPCEN |
                 RCC_APB2ENR_USART1EN | RCC_APB2ENR_TIM1EN;
  RCC_APB1ENR |= RCC_APB1ENR_TIM2EN | RCC_APB1ENR_BKPEN | RCC_APB1ENR_PWREN;
  // Reading back gives the clocks time to start.
  (void)RCC_APB1ENR;

  // PC13: push-pull output, 2 MHz (0b0010).
  led_set(false);
  GPIOC_CRH = (GPIOC_CRH & ~(0xFu << 20)) | (0x2u << 20);
  // PA9: alternate-function push-pull, 2 MHz (0b1010).
  GPIOA_CRH = (GPIOA_CRH & ~(0xFu << 4)) | (0xAu << 4);
  USART1_BRR = (HSI_HZ + BAUD_RATE / 2u) / BAUD_RATE;
  USART1_CR1 = USART_CR1_UE | USART_CR1_TE;
}

// ------------------------------------------------------------------------ RTC

// The RTC runs from the internal RC oscillator. The 32.768 kHz crystal would be
// more accurate, but on many Blue Pills it does not run reliably.

static bool wait_for_rtc(volatile uint32_t *reg, uint32_t mask) {
  for (uint32_t ms = 0; ms < RTC_TIMEOUT_MS; ms++) {
    if (*reg & mask) {
      return true;
    }
    delay_ms(1);
  }
  return false;
}

static void start_rc_oscillator(void) {
  PWR_CR |= PWR_CR_DBP;
  RCC_CSR |= RCC_CSR_LSION;
  wait_for_rtc(&RCC_CSR, RCC_CSR_LSIRDY);
}

// If the RTC does not work, the tests end with the result HANG.
void init_rtc(void) {
  start_rc_oscillator();
  RCC_BDCR = RCC_BDCR_BDRST;
  RCC_BDCR = 0;
  RCC_BDCR = RCC_BDCR_RTCSEL_LSI;
  RCC_BDCR |= RCC_BDCR_RTCEN;

  wait_for_rtc(&RTC_CRL, RTC_CRL_RTOFF);
  RTC_CRL |= RTC_CRL_CNF;
  RTC_PRLH = 0;
  RTC_PRLL = RTC_PRESCALER;
  RTC_CRL &= ~RTC_CRL_CNF;
  wait_for_rtc(&RTC_CRL, RTC_CRL_RTOFF);
}

// After a reset, the RTC registers are valid only after a synchronisation.
void sync_rtc(void) {
  start_rc_oscillator();
  RTC_CRL &= ~RTC_CRL_RSF;
  wait_for_rtc(&RTC_CRL, RTC_CRL_RSF);
}

static void start_watchdog(void) {
  // Between 8 and 22 s, because the watchdog oscillator is inaccurate. One
  // CoreMark call takes up to about 7 s at 8 MHz with many wait states.
  IWDG_KR = IWDG_KR_START;
  IWDG_KR = IWDG_KR_UNLOCK;
  IWDG_PR = IWDG_PR_DIV128;
  IWDG_RLR = IWDG_RLR_MAX;
  while (IWDG_SR != 0) {
  }
  IWDG_KR = IWDG_KR_FEED;
}

// ---------------------------------------------------------------- temperature

#define ADC_TIMEOUT_LOOPS 10000u
#define ADC_SAMPLES 64u
// The sensor and the reference need time to settle, clones perhaps longer.
#define ADC_START_DELAY_MS 10u
#define ADC_MAX_VALUE 4095u
// Typical values from ST's data sheet.
#define REFERENCE_MV 1200u
#define SENSOR_25C_MV_X10 14300
#define SENSOR_MV_X10_PER_DEGREE 43
#define MIN_PLAUSIBLE_CELSIUS_X10 (-400)
#define MAX_PLAUSIBLE_CELSIUS_X10 1500

// Clones may lack parts of the ADC, so no wait may last forever.
static bool wait_for_adc(volatile uint32_t *reg, uint32_t mask,
                         uint32_t value) {
  for (uint32_t i = 0; i < ADC_TIMEOUT_LOOPS; i++) {
    if ((*reg & mask) == value) {
      return true;
    }
  }
  return false;
}

// Sum of several conversions.
static bool read_adc(uint32_t channel, uint32_t *sum) {
  *sum = 0;
  ADC1_SQR3 = channel;
  for (uint32_t i = 0; i < ADC_SAMPLES; i++) {
    ADC1_CR2 |= ADC_CR2_SWSTART;
    if (!wait_for_adc(&ADC1_SR, ADC_SR_EOC, ADC_SR_EOC)) {
      return false;
    }
    // Reading the result also clears the EOC flag.
    *sum += ADC1_DR & 0xFFFu;
  }
  return true;
}

bool read_temperature(struct temperature *t) {
  RCC_APB2ENR |= RCC_APB2ENR_ADC1EN;
  (void)RCC_APB2ENR;
  ADC1_SMPR1 = ADC_SMPR1_SLOW_INTERNAL;
  ADC1_CR2 = ADC_CR2_ADON | ADC_CR2_TSVREFE | ADC_CR2_SOFTWARE_TRIGGER;
  delay_ms(ADC_START_DELAY_MS);
  ADC1_CR2 |= ADC_CR2_RSTCAL;
  bool is_ok = wait_for_adc(&ADC1_CR2, ADC_CR2_RSTCAL, 0);
  ADC1_CR2 |= ADC_CR2_CAL;
  is_ok = is_ok && wait_for_adc(&ADC1_CR2, ADC_CR2_CAL, 0);

  uint32_t sensor = 0;
  uint32_t reference = 0;
  is_ok = is_ok && read_adc(ADC_CHANNEL_TEMPERATURE, &sensor) &&
          read_adc(ADC_CHANNEL_REFERENCE, &reference) && reference > 0;
  ADC1_CR2 = 0;
  if (!is_ok) {
    return false;
  }

  // Relative to the internal reference, the supply voltage cancels out.
  const uint32_t mv_x10 = sensor * REFERENCE_MV * 10u / reference;
  t->sensor_mv = mv_x10 / 10u;
  t->supply_mv = REFERENCE_MV * ADC_MAX_VALUE * ADC_SAMPLES / reference;
  t->celsius_x10 =
      250 + (SENSOR_25C_MV_X10 - (int32_t)mv_x10) * 10 / SENSOR_MV_X10_PER_DEGREE;
  return t->celsius_x10 >= MIN_PLAUSIBLE_CELSIUS_X10 &&
         t->celsius_x10 <= MAX_PLAUSIBLE_CELSIUS_X10;
}

// ---------------------------------------------------------------------- tests

uint32_t divide_64(uint64_t dividend, uint32_t divisor) {
  return divisor == 0 ? 0 : (uint32_t)(dividend / divisor);
}

void start_guard(void) {
  wait_for_uart();
  marker = MARKER_RUNNING;
  start_watchdog();
}

void stop_guard(void) { marker = 0; }

enum status run_guarded(const struct setup *s, bool from_ram,
                        struct measurement *m) {
  start_guard();
  const enum status status =
      from_ram ? ram_bench_run(s, m) : flash_bench_run(s, m);
  stop_guard();
  return status;
}

uint32_t get_khz(const struct measurement *m, uint32_t tick_hz) {
  return divide_64((uint64_t)m->cycles * tick_hz, m->ticks) / 1000u;
}

// iterations / (cycles / f), with f in kHz and the result times 10
uint32_t get_score_x10(const struct measurement *m, uint32_t khz) {
  return divide_64(
      (uint64_t)m->coremark_calls * COREMARK_ITERATIONS * 10000u * khz,
      m->coremark_cycles);
}

bool is_clock_right(uint32_t khz, uint32_t hz) {
  const uint32_t expected = hz / 1000u;
  const uint32_t tolerance = expected * CLOCK_TOLERANCE_PERCENT / 100u;
  return khz >= expected - tolerance && khz <= expected + tolerance;
}

// -------------------------------------------------------------------- reports

const char *const status_names[STATUS_COUNT] = {
    [NOT_RUN] = "-",
    [OK] = "OK",
    [WRONG_RESULT] = "WRONG RESULT",
    [TIMER_ERROR] = "TIMER ERROR",
    [NO_CLOCK] = "NO CLOCK",
    [WRONG_CLOCK] = "WRONG CLOCK",
    [FAULT] = "FAULT",
    [HANG] = "HANG",
};

static uint32_t system_rom_crc(void) {
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t offset = 0; offset < SYSTEM_ROM_CRC_BYTES; offset += 4) {
    crc ^= REG32(SYSTEM_ROM_ADDRESS + offset);
    for (int bit = 0; bit < 32; bit++) {
      crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
    }
  }
  return ~crc;
}

const char *const boot_reason_names[] = {
    [BOOT_POWER_ON] = "power-on",
    [BOOT_RESET] = "reset",
    [BOOT_PLANNED] = "reset",
    [BOOT_AFTER_FAULT] = "FAULT, LOG LOST",
    [BOOT_AFTER_HANG] = "HANG, LOG LOST",
    [BOOT_LOG_LOST] = "CRASH, LOG LOST",
};

bool is_mh2103a(void) { return system_rom_crc() == MH2103A_ROM_CRC; }

uint32_t get_flash_kb(void) {
  const uint32_t kb = FLASH_SIZE_KB;
  return kb < MIN_FLASH_KB ? MIN_FLASH_KB : kb > MAX_FLASH_KB ? MAX_FLASH_KB : kb;
}

void put_chip(void) {
  put_text("boot ROM    CRC-32 0x");
  put_hex(system_rom_crc());
  put_text(is_mh2103a() ? " (MH2103A family, up to x32)\r\n"
                     : " (standard F103 PLL, up to x16)\r\n");
}

void put_input(void) {
  put_dec(HSE_HZ / 1000000u, 0);
  put_text(HSE_IS_EXTERNAL_CLOCK ? " MHz external clock" : " MHz crystal");
}

static void put_signed_half(int32_t half_counts) {
  put_char(half_counts < 0 ? '-' : '+');
  put_dec((uint32_t)(half_counts < 0 ? -half_counts : half_counts) / 2, 0);
}

void put_pauses(uint32_t count, uint32_t longest_cycles) {
  put_text("CPU pauses ");
  put_dec(count, 0);
  put_text(", longest ");
  put_dec(longest_cycles, 0);
  put_text(" cycles");
}

// Counts per CPU cycle, then the range of the deviation in timer counts.
void put_timer(const char *name, const struct timer_check *check) {
  put_text(name);
  put_dec(check->speed_x1000 / 1000u, 0);
  put_char('.');
  put_char((char)('0' + check->speed_x1000 / 100u % 10u));
  put_char((char)('0' + check->speed_x1000 / 10u % 10u));
  put_char((char)('0' + check->speed_x1000 % 10u));
  put_text(" (");
  put_signed_half(check->min_deviation);
  put_text("..");
  put_signed_half(check->max_deviation);
  put_char(')');
}

// -------------------------------------------------------------------- startup

// Provided by the linker script.
extern uint32_t _stack_top;
extern uint32_t _data_load;
extern uint32_t _data_start;
extern uint32_t _data_end;
extern uint32_t _bss_start;
extern uint32_t _bss_end;

__attribute__((used, noreturn)) void Reset_Handler(void) {
  // Also copies the RAM version of the benchmark.
  const uint32_t *source = &_data_load;
  for (uint32_t *p = &_data_start; p < &_data_end; p++) {
    *p = *source++;
  }
  for (uint32_t *p = &_bss_start; p < &_bss_end; p++) {
    *p = 0;
  }
  main();
  for (;;) {
  }
}

typedef void (*vector)(void);

// Only the 16 core vectors: no interrupts are used.
__attribute__((section(".vectors"), used)) static const vector vectors[16] = {
    [0] = (vector)&_stack_top, [1] = Reset_Handler, [2] = Fault_Handler,
    [3] = Fault_Handler,       [4] = Fault_Handler, [5] = Fault_Handler,
    [6] = Fault_Handler,
};

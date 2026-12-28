// SPDX-License-Identifier: GPL-3.0-or-later
#include "flash_check.h"
#include "clock.h"

#define REG32(address) (*(volatile uint32_t *)(address))

#define FLASH_ACR REG32(0x40022000u)
#define FLASH_ACR_PRFTBE (1u << 4)

#define RCC_CR REG32(0x40021000u)
#define RCC_CR_PLLON (1u << 24)
#define RCC_CR_PLLRDY (1u << 25)
#define RCC_CFGR REG32(0x40021004u)
#define RCC_CFGR_SW_MASK (3u << 0)
#define RCC_CFGR_SW_HSI 0u
#define RCC_CFGR_SW_PLL 2u
#define RCC_CFGR_SWS_SHIFT 2
// APB1 may run at up to 36 MHz, APB2 at up to 72 MHz.
#define RCC_CFGR_PPRE1_DIV4 (5u << 8)
#define RCC_CFGR_PPRE2_DIV2 (4u << 11)
#define RCC_CFGR_PLLSRC_HSE (1u << 16)
#define RCC_CFGR_PLLMUL_SHIFT 18
#define RCC_CSR REG32(0x40021024u)
#define RCC_CSR_RMVF (1u << 24)
#define RCC_CSR_IWDGRSTF (1u << 29)

#define IWDG_KR REG32(0x40003000u)
#define IWDG_KR_UNLOCK 0x5555u
#define IWDG_KR_FEED 0xAAAAu
#define IWDG_KR_START 0xCCCCu
#define IWDG_PR REG32(0x40003004u)
#define IWDG_PR_DIV64 4u
#define IWDG_RLR REG32(0x40003008u)
// 2 s at 40 kHz. The oscillator has 30 to 60 kHz, so it is 1.3 to 2.7 s.
#define IWDG_RLR_2S 1249u
#define IWDG_SR REG32(0x4000300Cu)

#define DEMCR REG32(0xE000EDFCu)
#define DEMCR_TRCENA (1u << 24)
#define DWT_CTRL REG32(0xE0001000u)
#define DWT_CTRL_CYCCNTENA 1u
#define DWT_CYCCNT REG32(0xE0001004u)

#define FLASH_ADDRESS 0x08000000u
#define FLASH_BYTES (FLASH_CHECK_KIB * 1024u)

// Loops, not time: the clock may have any speed here.
#define WAIT_LOOPS 100000u

// 1024 reads, each from another part of the flash than the one before.
#define TIMED_BYTES 16384u
#define TIMED_STEP_BYTES 16u
// A wait state counts as real if it costs at least this much time.
#define MIN_WAIT_STATE_COST_PERCENT 3u

// ST lists 3 wait states as reserved.
const struct flash_test flash_tests[FLASH_TEST_COUNT] = {
    {.multiplier = 10, .wait_states = 2},
    {.multiplier = 10, .wait_states = 3},
    {.multiplier = 11, .wait_states = 2},
    {.multiplier = 11, .wait_states = 3},
};

// Runs from RAM, because the flash may be too slow. Such a function must not
// use anything in the flash: no constants, no functions without RAM_CODE.
#define RAM_CODE __attribute__((section(".ramcode"), noinline, long_call))

// ----------------------------------------------------------------- crash note
// Survives a reset by the watchdog. Tells the next start which step crashed.

// Bits 0 to 4: steps that crashed. Bits 8 to 12: the step that is running.
#define NOTE_MAGIC 0xF1A50000u
#define NOTE_MAGIC_MASK 0xFFFF0000u
#define NOTE_RUNNING_SHIFT 8
// Step 0 is everything at 8 MHz, step 1 is flash_tests[0], and so on.
#define BASE_STEP 0u
#define FIRST_TEST_STEP 1u
#define ALL_STEPS ((1u << (FIRST_TEST_STEP + FLASH_TEST_COUNT)) - 1u)

// Not cleared by the startup code.
__attribute__((section(".noinit"))) static volatile uint32_t note;

static bool has_crashed(uint32_t step) { return note & 1u << step; }

static void start_step(uint32_t step) {
  note |= 1u << (step + NOTE_RUNNING_SHIFT);
}

static void end_step(void) { note &= ~(ALL_STEPS << NOTE_RUNNING_SHIFT); }

void init_flash_check(void) {
  const bool is_watchdog_reset = RCC_CSR & RCC_CSR_IWDGRSTF;
  RCC_CSR |= RCC_CSR_RMVF;

  if (!is_watchdog_reset) {
    note = NOTE_MAGIC;
    return;
  }
  const uint32_t running = note >> NOTE_RUNNING_SHIFT & ALL_STEPS;
  if ((note & NOTE_MAGIC_MASK) != NOTE_MAGIC || running == 0) {
    // It is not known what crashed. Leave out everything, or the chip could
    // crash again and again and never send a report.
    note = NOTE_MAGIC | ALL_STEPS;
    return;
  }
  note = NOTE_MAGIC | (note & ALL_STEPS) | running;
}

// ------------------------------------------------------------------- watchdog

void feed_watchdog(void) { IWDG_KR = IWDG_KR_FEED; }

static void start_watchdog(void) {
  IWDG_KR = IWDG_KR_START;
  IWDG_KR = IWDG_KR_UNLOCK;
  IWDG_PR = IWDG_PR_DIV64;
  IWDG_RLR = IWDG_RLR_2S;
  // The new values need some time to arrive.
  for (uint32_t i = 0; IWDG_SR != 0 && i < WAIT_LOOPS; i++) {
  }
  feed_watchdog();
}

// ------------------------------------------------------------------- RAM code

// A read error depends on the flash being read without pauses. So a block is
// first copied and only then added to the checksum.
#define BLOCK_WORDS 64u
static uint32_t block[BLOCK_WORDS];
// For CRC-32, 4 bits at a time. In RAM, because the flash is what is tested.
static uint32_t crc_table[16];

static void fill_crc_table(void) {
  for (uint32_t i = 0; i < 16; i++) {
    uint32_t crc = i;
    for (int bit = 0; bit < 4; bit++) {
      crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
    }
    crc_table[i] = crc;
  }
}

RAM_CODE static uint32_t get_flash_crc(void) {
  const volatile uint32_t *flash = (const volatile uint32_t *)FLASH_ADDRESS;
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t done = 0; done < FLASH_BYTES / 4; done += BLOCK_WORDS) {
    for (uint32_t i = 0; i < BLOCK_WORDS; i++) {
      block[i] = *flash++;
    }
    for (uint32_t i = 0; i < BLOCK_WORDS; i++) {
      crc ^= block[i];
      for (int step = 0; step < 8; step++) {
        crc = crc >> 4 ^ crc_table[crc & 0xFu];
      }
    }
  }
  return ~crc;
}

// Cycles for a fixed number of reads. Without prefetch, so that every read has
// to wait for the flash.
RAM_CODE static uint32_t time_flash_reads(uint32_t wait_states) {
  __asm volatile("cpsid i" ::: "memory");
  const uint32_t original_acr = FLASH_ACR;
  FLASH_ACR = wait_states;
  // Reading back makes sure that the setting has arrived.
  (void)FLASH_ACR;

  const uint32_t start = DWT_CYCCNT;
  for (uint32_t offset = 0; offset < TIMED_BYTES; offset += TIMED_STEP_BYTES) {
    (void)REG32(FLASH_ADDRESS + offset);
  }
  const uint32_t cycles = DWT_CYCCNT - start;

  FLASH_ACR = original_acr;
  __asm volatile("cpsie i" ::: "memory");
  return cycles;
}

RAM_CODE static bool wait_for(volatile uint32_t *reg, uint32_t mask,
                              uint32_t wanted) {
  for (uint32_t i = 0; i < WAIT_LOOPS; i++) {
    if ((*reg & mask) == wanted) {
      return true;
    }
  }
  return false;
}

RAM_CODE static bool select_clock(uint32_t source) {
  RCC_CFGR = (RCC_CFGR & ~RCC_CFGR_SW_MASK) | source;
  return wait_for(&RCC_CFGR, RCC_CFGR_SW_MASK << RCC_CFGR_SWS_SHIFT,
                  source << RCC_CFGR_SWS_SHIFT);
}

// Reads the flash several times at a high clock and compares the checksums.
// Returns false if the clock did not start. Before and after, the chip runs from
// its internal oscillator with the same settings.
RAM_CODE static bool read_fast(uint32_t multiplier, uint32_t wait_states,
                               uint32_t expected_crc, uint32_t *bad_passes) {
  // The interrupt handlers are in the flash.
  __asm volatile("cpsid i" ::: "memory");
  const uint32_t original_acr = FLASH_ACR;
  const uint32_t original_cfgr = RCC_CFGR;

  // Everything that a high clock needs is set before it starts.
  FLASH_ACR = FLASH_ACR_PRFTBE | wait_states;
  RCC_CFGR = RCC_CFGR_SW_HSI | RCC_CFGR_PPRE1_DIV4 | RCC_CFGR_PPRE2_DIV2 |
             RCC_CFGR_PLLSRC_HSE | (multiplier - 2) << RCC_CFGR_PLLMUL_SHIFT;
  RCC_CR |= RCC_CR_PLLON;
  const bool is_running = wait_for(&RCC_CR, RCC_CR_PLLRDY, RCC_CR_PLLRDY) &&
                          select_clock(RCC_CFGR_SW_PLL);

  uint32_t bad = 0;
  for (uint32_t pass = 0; is_running && pass < FLASH_CHECK_PASSES; pass++) {
    // Not feed_watchdog(), which is in the flash.
    IWDG_KR = IWDG_KR_FEED;
    if (get_flash_crc() != expected_crc) {
      bad++;
    }
  }

  select_clock(RCC_CFGR_SW_HSI);
  RCC_CR &= ~RCC_CR_PLLON;
  // The PLL settings may only change while it is off.
  wait_for(&RCC_CR, RCC_CR_PLLRDY, 0);
  RCC_CFGR = original_cfgr;
  FLASH_ACR = original_acr;
  __asm volatile("cpsie i" ::: "memory");

  *bad_passes = bad;
  return is_running;
}

// ---------------------------------------------------------------------- check

static uint32_t count_blank(void) {
  const volatile uint16_t *flash = (const volatile uint16_t *)FLASH_ADDRESS;
  uint32_t blank = 0;
  for (uint32_t i = 0; i < FLASH_BYTES / 2; i++) {
    blank += flash[i] == 0xFFFFu;
  }
  return blank;
}

static enum flash_state run_test(uint32_t test, uint32_t expected_crc,
                                 uint32_t *bad_passes) {
  const struct flash_test *t = &flash_tests[test];
  start_step(FIRST_TEST_STEP + test);
  const bool is_running =
      start_hse(HSE_BYPASS) &&
      read_fast(t->multiplier, t->wait_states, expected_crc, bad_passes);
  stop_hse();
  end_step();
  return is_running ? FLASH_MEASURED : FLASH_NO_CLOCK;
}

void check_flash(uint32_t flash_kib, bool is_fast_allowed,
                 struct flash_reading *r) {
  r->base_state = FLASH_SKIPPED;
  for (uint32_t test = 0; test < FLASH_TEST_COUNT; test++) {
    r->states[test] =
        has_crashed(FIRST_TEST_STEP + test) ? FLASH_CRASHED : FLASH_SKIPPED;
  }
  if (flash_kib < FLASH_CHECK_KIB) {
    return;
  }
  start_watchdog();
  if (has_crashed(BASE_STEP)) {
    r->base_state = FLASH_CRASHED;
    return;
  }

  start_step(BASE_STEP);
  DEMCR |= DEMCR_TRCENA;
  DWT_CTRL |= DWT_CTRL_CYCCNTENA;
  fill_crc_table();
  r->cycles_2ws = time_flash_reads(2);
  r->cycles_3ws = time_flash_reads(3);
  r->has_third_wait_state =
      r->cycles_3ws >
      r->cycles_2ws + r->cycles_2ws * MIN_WAIT_STATE_COST_PERCENT / 100u;
  r->blank = count_blank();
  const uint32_t expected_crc = get_flash_crc();
  r->base_state = FLASH_MEASURED;
  end_step();

  for (uint32_t test = 0; test < FLASH_TEST_COUNT; test++) {
    const bool is_useful =
        flash_tests[test].wait_states < 3 || r->has_third_wait_state;
    if (is_fast_allowed && is_useful && r->states[test] != FLASH_CRASHED) {
      r->states[test] = run_test(test, expected_crc, &r->bad_passes[test]);
    }
  }
}

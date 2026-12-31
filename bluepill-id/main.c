// SPDX-License-Identifier: GPL-3.0-or-later
//
// Blue Pill MCU check: is this a genuine ST STM32F103C8/CB?
//
// LED (PC13):  long on, short gap       genuine
//              fast flicker             fake
//              three flashes, pause     unsure, see README
//              anything else            test did not run
// UART (PA9):  report, 115200 8N1, repeated every REPORT_PERIOD_MS
//
// Runs from the internal 8 MHz RC oscillator, so no crystal is needed.
//
// Built with -DHIL for an automated test bench: the report goes to PA2 at 9600
// baud, is easy to parse, and also checks the external clock and whether the
// flash is fast enough for 100 MHz. See README.
#include "clock.h"
#include "flash_check.h"
#include "flash_timing.h"
#include "identify.h"

#define REG32(address) (*(volatile uint32_t *)(address))

// STM32F103 registers, reference manual RM0008.
#define RCC_AHBENR REG32(0x40021014u)
#define RCC_APB2ENR REG32(0x40021018u)
#define RCC_APB2ENR_IOPAEN (1u << 2)
#define RCC_APB2ENR_IOPCEN (1u << 4)
#define RCC_APB2ENR_USART1EN (1u << 14)
#define RCC_APB1ENR REG32(0x4002101Cu)
#define RCC_APB1ENR_USART2EN (1u << 17)
#define GPIOA_CRL REG32(0x40010800u)
#define GPIOA_CRH REG32(0x40010804u)
#define GPIOC_CRH REG32(0x40011004u)
#define GPIOC_BSRR REG32(0x40011010u)
#ifdef HIL
// USART2, used by the HIL version for its report.
#define USART_ADDRESS 0x40004400u
#define BAUD_RATE 9600u
#else
// USART1
#define USART_ADDRESS 0x40013800u
#define BAUD_RATE 115200u
#endif
#define USART_SR REG32(USART_ADDRESS + 0x00u)
#define USART_DR REG32(USART_ADDRESS + 0x04u)
#define USART_BRR REG32(USART_ADDRESS + 0x08u)
#define USART_CR1 REG32(USART_ADDRESS + 0x0Cu)
#define USART_SR_TXE (1u << 7)
#define USART_CR1_TE (1u << 3)
#define USART_CR1_UE (1u << 13)

#define DBGMCU_IDCODE_ADDRESS 0xE0042000u
#define FLASH_SIZE_ADDRESS 0x1FFFF7E0u
#define UID_ADDRESS 0x1FFFF7E8u
#define HIDDEN_FLASH_ADDRESS 0x08010000u
#define RAM_ADDRESS 0x20000000u

// ST's boot loader, followed by values that differ from chip to chip. ST does
// not document them. They look like calibration values, see README.
#define SYSTEM_ROM_ADDRESS 0x1FFFF000u
#define BOOT_CODE_BYTES 0x7C8u
#define FACTORY_VALUES_ADDRESS (SYSTEM_ROM_ADDRESS + BOOT_CODE_BYTES)
// Includes the first four of these values. Kept, because the known
// chip of the MH2103A family is recognised by the CRC of this range.
#define SYSTEM_ROM_CRC_BYTES 0x7D0u

// Cortex-M3 registers, Armv7-M architecture manual.
#define SYST_CSR REG32(0xE000E010u)
#define SYST_RVR REG32(0xE000E014u)
#define SYST_CVR REG32(0xE000E018u)
#define SYST_CSR_RUN_FROM_CORE_CLOCK 7u
#define SCB_CPUID REG32(0xE000ED00u)
#define SCB_CFSR REG32(0xE000ED28u)
#define SCB_CFSR_PRECISERR (1u << 9)
#define SCB_CFSR_UNDEFINSTR (1u << 16)
#define SCB_CFSR_NOCP (1u << 19)
#define SCB_HFSR REG32(0xE000ED2Cu)
#define SCB_CPACR REG32(0xE000ED88u)
#define SCB_CPACR_FPU_ENABLE (0xFu << 20)
#define DCB_DHCSR REG32(0xE000EDF0u)
#define DCB_DHCSR_C_DEBUGEN 1u
#define ROMTABLE_PID4_ADDRESS 0xE00FFFD0u
#define ROMTABLE_PID0_ADDRESS 0xE00FFFE0u

// One byte per interrupt. Bits that do not exist read as zero.
#define NVIC_IPR0 REG32(0xE000E400u)

// Known chip of the MH2103A family only, from
// github.com/Saco-de-patatas/2514F062-Template.
#define MH2103A_RCC_SYSCFG REG32(0x400210F0u)
#define MH2103A_SYSCFG_LOCK REG32(0x40016C00u)
#define MH2103A_KEY1 0xA8561D89u
#define MH2103A_KEY2 0x308684D1u
#define MH2103A_KEY3 0xD9A25E3Au
#define MH2103A_RAM_END REG32(0x40016C18u)
#define MH2103A_RAM_END_UNLOCKED 0x200183FFu
// A separate block of 1 KiB, apart from the other RAM.
#define MH2103A_EXTRA_RAM_ADDRESS 0x20018000u

#define UART_TIMEOUT_LOOPS 10000u
#define REPORT_PERIOD_MS 5000u
// The firmware itself runs in the first 4 KiB, see bluepill.ld.
#define OWN_RAM_KIB 4u
#define MAX_RAM_KIB 128u
#define LED_PIN 13

// ---------------------------------------------------------------- fault probe
// Reading an address that does not exist, or executing an instruction that the
// core does not know, raises a HardFault. While a probe is active, the handler
// notes the fault and skips the offending instruction.

static volatile bool probe_active;
static volatile bool probe_faulted;

// Stacked registers: r0, r1, r2, r3, r12, lr, pc, xpsr.
#define FRAME_PC 6

__attribute__((used)) void hard_fault(uint32_t *frame) {
  const uint32_t cfsr = SCB_CFSR;
  SCB_CFSR = cfsr;
  SCB_HFSR = 0xFFFFFFFFu;

  if (!probe_active) {
    // Unexpected crash: stop. The LED stays constant, which is no verdict.
    for (;;) {
    }
  }
  probe_faulted = true;

  // After an imprecise fault (buffered write) the PC has already moved on.
  if (cfsr & (SCB_CFSR_PRECISERR | SCB_CFSR_UNDEFINSTR | SCB_CFSR_NOCP)) {
    const uint16_t opcode = *(const uint16_t *)frame[FRAME_PC];
    const bool is_32bit_instruction = (opcode >> 11) >= 0x1Du;
    frame[FRAME_PC] += is_32bit_instruction ? 4 : 2;
  }
}

__attribute__((naked)) static void HardFault_Handler(void) {
  // Only the main stack is used, so the frame is at MSP.
  __asm volatile("mrs r0, msp\n"
                 "b hard_fault\n");
}

static void data_barrier(void) { __asm volatile("dsb" ::: "memory"); }

static bool probe_read(uint32_t address, uint32_t *value) {
  probe_faulted = false;
  probe_active = true;
  data_barrier();
  const uint32_t raw = REG32(address);
  data_barrier();
  probe_active = false;
  *value = probe_faulted ? 0 : raw;
  return !probe_faulted;
}

static bool probe_write(uint32_t address, uint32_t value) {
  probe_faulted = false;
  probe_active = true;
  data_barrier();
  REG32(address) = value;
  data_barrier();
  probe_active = false;
  return !probe_faulted;
}

// --------------------------------------------------------- Cortex-M4 features
// The code is compiled for the Cortex-M3, so the assembler must be told to
// accept the M4 instructions. The results are compared as well, in case a chip
// ignores unknown instructions instead of raising a fault.

static bool find_dsp(void) {
  // UADD8 adds four bytes separately, without carry between them.
  const uint32_t a = 0x01FF7F80u;
  const uint32_t b = 0x01020304u;
  const uint32_t expected = 0x02018284u;
  uint32_t sum = 0;

  probe_faulted = false;
  probe_active = true;
  __asm volatile(".cpu cortex-m4\n"
                 "uadd8 %0, %1, %2\n"
                 ".cpu cortex-m3\n"
                 : "+r"(sum)
                 : "r"(a), "r"(b)
                 : "cc", "memory");
  probe_active = false;
  return !probe_faulted && sum == expected;
}

static bool find_fpu(void) {
  // 1.5 + 2.25 = 3.75 as single-precision bit patterns.
  const uint32_t a = 0x3FC00000u;
  const uint32_t b = 0x40100000u;
  const uint32_t expected = 0x40700000u;
  const uint32_t original_cpacr = SCB_CPACR;
  uint32_t sum = 0;

  // The FPU is off after reset.
  SCB_CPACR = original_cpacr | SCB_CPACR_FPU_ENABLE;
  probe_faulted = false;
  probe_active = true;
  __asm volatile("dsb\n"
                 "isb\n"
                 ".cpu cortex-m4\n"
                 ".fpu fpv4-sp-d16\n"
                 "vmov s0, %1\n"
                 "vmov s1, %2\n"
                 "vadd.f32 s0, s0, s1\n"
                 "vmov %0, s0\n"
                 ".fpu softvfp\n"
                 ".cpu cortex-m3\n"
                 : "+r"(sum)
                 : "r"(a), "r"(b)
                 : "memory");
  probe_active = false;

  // Using the FPU makes every later interrupt save its registers as well.
  // Clearing CONTROL ends that. This must happen before the FPU is turned off.
  __asm volatile("msr control, %0\n"
                 "isb\n"
                 :
                 : "r"(0)
                 : "memory");
  SCB_CPACR = original_cpacr;
  data_barrier();
  return !probe_faulted && sum == expected;
}

// ------------------------------------------------------------------- readings

static bool is_ram(uint32_t address) {
  const uint32_t pattern = 0xA55A1234u;
  uint32_t original;
  uint32_t first;
  uint32_t second;
  if (!probe_read(address, &original)) {
    return false;
  }
  bool works = probe_write(address, pattern) && probe_read(address, &first) &&
               probe_write(address, ~pattern) && probe_read(address, &second);
  works = works && first == pattern && second == ~pattern;
  probe_write(address, original);
  return works;
}

static uint32_t find_ram_kib(void) {
  uint32_t kib = OWN_RAM_KIB;
  while (kib < MAX_RAM_KIB && is_ram(RAM_ADDRESS + kib * 1024u)) {
    kib++;
  }
  return kib;
}

static uint32_t find_sticky_ahbenr_bits(void) {
  const uint32_t candidates = AHBENR_APM32_FPU | AHBENR_CH32_USB;
  const uint32_t original = RCC_AHBENR;
  RCC_AHBENR = original | candidates;
  const uint32_t sticky = RCC_AHBENR & candidates;
  RCC_AHBENR = original;
  return sticky;
}

static bool system_rom_crc(uint32_t *result);

static void take_readings(struct readings *r) {
  uint32_t word;

  r->cpuid = SCB_CPUID;

  r->romtable_ok = probe_read(ROMTABLE_PID4_ADDRESS, &word);
  r->pid4 = (uint8_t)word;
  r->pidr = 0;
  for (uint32_t i = 0; i < 4; i++) {
    r->romtable_ok &= probe_read(ROMTABLE_PID0_ADDRESS + 4 * i, &word);
    r->pidr |= (word & 0xFFu) << (8 * i);
  }

  r->idcode_ok = probe_read(DBGMCU_IDCODE_ADDRESS, &r->idcode);

  probe_read(FLASH_SIZE_ADDRESS, &word);
  r->flash_kib = (uint16_t)word;

  r->uid_ok = true;
  for (uint32_t i = 0; i < UID_WORDS; i++) {
    r->uid_ok &= probe_read(UID_ADDRESS + 4 * i, &r->uid[i]);
  }

  r->ram_kib = find_ram_kib();
  r->ahbenr_sticky = find_sticky_ahbenr_bits();
  r->boot_rom_crc = system_rom_crc(&word) ? word : 0;
  r->has_dsp = find_dsp();
  r->has_fpu = find_fpu();
}

// Standard CRC-32 (zlib, crc32 command), to compare with a dump of the ROM.
static bool get_rom_crc(uint32_t bytes, uint32_t *result) {
  uint32_t crc = 0xFFFFFFFFu;
  for (uint32_t offset = 0; offset < bytes; offset += 4) {
    uint32_t word;
    if (!probe_read(SYSTEM_ROM_ADDRESS + offset, &word)) {
      return false;
    }
    crc ^= word;
    for (int bit = 0; bit < 32; bit++) {
      crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
    }
  }
  *result = ~crc;
  return true;
}

static bool system_rom_crc(uint32_t *result) {
  return get_rom_crc(SYSTEM_ROM_CRC_BYTES, result);
}

static bool boot_code_crc(uint32_t *result) {
  return get_rom_crc(BOOT_CODE_BYTES, result);
}

#ifndef HIL
// ----------------------------------------------------------------- hidden RAM

struct hidden_ram {
  // False on all chips without the known boot ROM: nothing was tried there.
  bool is_tested;
  // End of the contiguous RAM after unlocking.
  uint32_t total_kib;
  bool has_extra_block;
  // Every word above the visible RAM kept its own value.
  bool is_ok;
};

// True if writing to one address also changes the other one. Both keep their
// original content.
static bool is_mirrored(uint32_t address, uint32_t other) {
  uint32_t original;
  uint32_t before;
  uint32_t after;
  if (!probe_read(address, &original) || !probe_read(other, &before)) {
    return false;
  }
  probe_write(address, ~before);
  probe_read(other, &after);
  probe_write(address, original);
  return after != before;
}

// Writes a different value to every word before reading any of them back, so
// that memory which appears twice is noticed as well.
static bool test_ram(uint32_t start, uint32_t end, uint32_t pattern) {
  uint32_t value;
  for (uint32_t address = start; address < end; address += 4) {
    if (!probe_write(address, address ^ pattern)) {
      return false;
    }
  }
  for (uint32_t address = start; address < end; address += 4) {
    if (!probe_read(address, &value) || value != (address ^ pattern)) {
      return false;
    }
  }
  return true;
}

static bool test_ram_twice(uint32_t start, uint32_t end) {
  return test_ram(start, end, 0) && test_ram(start, end, 0xFFFFFFFFu);
}

static void test_hidden_ram(uint32_t visible_kib, struct hidden_ram *h) {
  uint32_t crc;
  h->is_tested = system_rom_crc(&crc) && crc == MH2103A_ROM_CRC;
  h->total_kib = visible_kib;
  h->has_extra_block = false;
  h->is_ok = false;
  if (!h->is_tested) {
    return;
  }

  MH2103A_RCC_SYSCFG = 1;
  MH2103A_SYSCFG_LOCK = MH2103A_KEY1;
  MH2103A_SYSCFG_LOCK = MH2103A_KEY2;
  MH2103A_SYSCFG_LOCK = MH2103A_KEY3;
  MH2103A_RAM_END = MH2103A_RAM_END_UNLOCKED;
  data_barrier();

  h->total_kib = find_ram_kib();
  const uint32_t start = RAM_ADDRESS + visible_kib * 1024u;
  const uint32_t end = RAM_ADDRESS + h->total_kib * 1024u;
  h->has_extra_block = end <= MH2103A_EXTRA_RAM_ADDRESS &&
                       is_ram(MH2103A_EXTRA_RAM_ADDRESS) &&
                       !is_mirrored(MH2103A_EXTRA_RAM_ADDRESS, RAM_ADDRESS) &&
                       !is_mirrored(MH2103A_EXTRA_RAM_ADDRESS, start);
  // The full test would destroy this program if the RAM only repeated.
  if (start < end && !is_mirrored(start, RAM_ADDRESS)) {
    h->is_ok = test_ram_twice(start, end);
  }
  if (h->has_extra_block) {
    h->is_ok = h->is_ok && test_ram_twice(MH2103A_EXTRA_RAM_ADDRESS,
                                          MH2103A_EXTRA_RAM_ADDRESS + 1024u);
  }
}

#endif

static uint32_t count_priority_bits(void) {
  const uint32_t original = NVIC_IPR0;
  NVIC_IPR0 = original | 0xFFu;
  uint32_t implemented = NVIC_IPR0 & 0xFFu;
  NVIC_IPR0 = original;
  uint32_t count = 0;
  for (; implemented != 0; implemented >>= 1) {
    count += implemented & 1u;
  }
  return count;
}

// ------------------------------------------------------------------------ LED

struct blink {
  uint16_t on_ms;
  uint16_t off_ms;
  uint16_t flashes;
  uint16_t pause_ms;
};

// Indexed by enum verdict. Chosen to differ from the 1 Hz blink program that
// many boards are shipped with.
static const struct blink blinks[] = {
    [GENUINE] = {.on_ms = 2000, .off_ms = 250, .flashes = 1, .pause_ms = 0},
    [FAKE] = {.on_ms = 50, .off_ms = 50, .flashes = 1, .pause_ms = 0},
    [UNSURE] = {.on_ms = 150, .off_ms = 150, .flashes = 3, .pause_ms = 1000},
};

static const struct blink *led_blink;
static volatile uint32_t uptime_ms;

// The Blue Pill LED is active low. BSRR: low half sets, high half resets.
static void led_set(bool on) {
  GPIOC_BSRR = on ? (1u << (LED_PIN + 16)) : (1u << LED_PIN);
}

static void SysTick_Handler(void) {
#ifdef HIL
  feed_watchdog();
#endif
  static uint32_t phase_ms;
  const uint32_t flash_ms = led_blink->on_ms + led_blink->off_ms;
  const uint32_t flashing_ms = flash_ms * led_blink->flashes;

  led_set(phase_ms < flashing_ms && phase_ms % flash_ms < led_blink->on_ms);

  uptime_ms++;
  phase_ms++;
  if (phase_ms >= flashing_ms + led_blink->pause_ms) {
    phase_ms = 0;
  }
}

static void led_start(enum verdict verdict) {
  led_blink = &blinks[verdict];
  SYST_RVR = CORE_CLOCK_HZ / 1000u - 1u;
  SYST_CVR = 0;
  SYST_CSR = SYST_CSR_RUN_FROM_CORE_CLOCK;
}

// ----------------------------------------------------------------------- UART

static void put_char(char ch) {
  // Never wait forever: a clone with a broken UART must still blink.
  for (uint32_t i = 0; i < UART_TIMEOUT_LOOPS; i++) {
    if (USART_SR & USART_SR_TXE) {
      break;
    }
  }
  USART_DR = (uint8_t)ch;
}

static void put_text(const char *text) {
  while (*text) {
    put_char(*text++);
  }
}

static void put_hex(uint32_t value, int digits) {
  while (digits-- > 0) {
    put_char("0123456789ABCDEF"[(value >> (4 * digits)) & 0xFu]);
  }
}

static void put_dec(uint32_t value) {
  if (value >= 10) {
    put_dec(value / 10);
  }
  put_char((char)('0' + value % 10));
}

// Four 16-bit values in decimal. A blank one is 65535.
static void put_factory_values(char separator) {
  uint32_t words[2];
  if (!probe_read(FACTORY_VALUES_ADDRESS, &words[0]) ||
      !probe_read(FACTORY_VALUES_ADDRESS + 4, &words[1])) {
    put_text("not readable");
    return;
  }
  for (uint32_t i = 0; i < 4; i++) {
    if (i > 0) {
      put_char(separator);
    }
    put_dec(words[i / 2] >> (16 * (i % 2)) & 0xFFFFu);
  }
}

#ifndef HIL
// How much longer the same reads take with 2 wait states than with none.
static void put_wait_state_cost(void) {
  const uint32_t fast = time_flash_reads(0);
  const uint32_t slow = time_flash_reads(2);
  if (fast == 0) {
    put_text("not measured, no cycle counter\r\n");
    return;
  }
  put_char('+');
  put_dec(slow > fast ? (slow - fast) * 100u / fast : 0);
  put_text(" % time with 2 wait states (ST: slower)\r\n");
}

static void put_result(enum result result) {
  static const char *const names[] = {
      [PASS] = "PASS    ", [FAIL] = "FAIL    ", [UNCLEAR] = "UNCLEAR "};
  put_text(names[result]);
}

static void report(const struct readings *r, const struct checks *c,
                   const struct hidden_ram *h, enum verdict verdict) {
  static const char *const verdicts[] = {
      [GENUINE] = "GENUINE", [FAKE] = "FAKE", [UNSURE] = "UNSURE"};
  uint32_t word;

  put_text("\r\n== bluepill-id == " COMMIT "\r\n");

  put_result(c->core);
  put_text("CPUID      0x");
  put_hex(r->cpuid, 8);
  put_text(" (ST: 0x411FC231)\r\n");

  put_result(c->romtable);
  put_text("ROM table  0x");
  put_hex(r->pid4, 2);
  put_hex(r->pidr, 8);
  put_text(" (ST: 0x00000A0410)\r\n");

  put_result(c->flash);
  put_text("flash size ");
  put_dec(r->flash_kib);
  put_text(" KiB (ST: 64 or 128)\r\n");

  put_result(c->ram);
  put_text("RAM size   ");
  put_dec(r->ram_kib);
  put_text(" KiB (ST: 20)\r\n");

  put_result(c->no_m4);
  put_text("Cortex-M4  DSP ");
  put_text(r->has_dsp ? "yes" : "no");
  put_text(", FPU ");
  put_text(r->has_fpu ? "yes" : "no");
  put_text(" (ST: no, no)\r\n");

  put_result(c->idcode);
  put_text("IDCODE     0x");
  put_hex(r->idcode, 8);
  put_text(" (ST: 0 without debugger)\r\n");

  put_text("info    debugger   ");
  put_text((DCB_DHCSR & DCB_DHCSR_C_DEBUGEN) ? "enabled\r\n" : "off\r\n");

  put_text("info    UID        ");
  if (r->uid_ok) {
    put_hex(r->uid[0], 8);
    put_char('-');
    put_hex(r->uid[1], 8);
    put_char('-');
    put_hex(r->uid[2], 8);
  } else {
    put_text("not readable");
  }

  put_text("\r\ninfo    boot ROM   ");
  if (system_rom_crc(&word)) {
    put_text("CRC-32 0x");
    put_hex(word, 8);
  } else {
    put_text("not readable");
  }

  put_text("\r\ninfo    boot code  ");
  if (boot_code_crc(&word)) {
    put_text("CRC-32 0x");
    put_hex(word, 8);
  } else {
    put_text("not readable");
  }

  put_text("\r\ninfo    factory    ");
  put_factory_values(' ');

  put_text("\r\ninfo    flash >64K ");
  put_text(probe_read(HIDDEN_FLASH_ADDRESS, &word) ? "readable\r\n"
                                                    : "not present\r\n");

  put_text("info    flash wait ");
  put_wait_state_cost();

  put_text("info    priorities ");
  put_dec(count_priority_bits());
  put_text(" bits (ST: 4)\r\n");

  if (h->is_tested) {
    put_text("info    hidden RAM ");
    if (h->total_kib > r->ram_kib) {
      put_text("unlocked, total ");
      put_dec(h->total_kib);
      put_text(h->has_extra_block ? " + 1 KiB" : " KiB");
      put_text(h->is_ok ? ", all words OK\r\n" : ", TEST FAILED\r\n");
    } else {
      put_text("not found\r\n");
    }
  }

  if (verdict == FAKE) {
    put_text("info    guess      ");
    put_text(clone_hint(r));
    put_text("\r\n");
  }

  put_text("VERDICT: ");
  put_text(verdicts[verdict]);
  put_text("\r\n");
}
#endif

// ----------------------------------------------------------------- HIL report
// One line per item, fields separated by semicolons:
//   BEGIN;bluepill-id;<git commit>
//   CHECK;<name>;<PASS, FAIL or UNCLEAR>;<measured value>
//   INFO;<name>;<value>
//   STATUS: <OK or ERRORS>

#ifdef HIL

uint32_t get_cycles(void) {
  uint32_t ms;
  uint32_t left;
  do {
    ms = uptime_ms;
    left = SYST_CVR;
  } while (ms != uptime_ms);
  return (ms + 1u) * (CORE_CLOCK_HZ / 1000u) - 1u - left;
}

static void put_check(const char *name, enum result result) {
  static const char *const names[] = {
      [PASS] = ";PASS;", [FAIL] = ";FAIL;", [UNCLEAR] = ";UNCLEAR;"};
  put_text("CHECK;");
  put_text(name);
  put_text(names[result]);
}

static void put_info(const char *name) {
  put_text("INFO;");
  put_text(name);
  put_char(';');
}

static void put_line_end(void) { put_text("\r\n"); }

static void put_hex_value(uint32_t value) {
  put_text("0x");
  put_hex(value, 8);
}

static void put_hse(const char *name, const struct hse_reading *hse) {
  put_info(name);
  if (!hse->is_ready) {
    put_text("not started");
  } else {
    put_text("start_us=");
    put_dec(hse->start_us);
    put_text(",min_khz=");
    put_dec(hse->min_khz);
    put_text(",max_khz=");
    put_dec(hse->max_khz);
  }
  put_line_end();
}

// The common part of all results that are not a measurement.
static void put_flash_state(enum flash_state state) {
  static const char *const names[] = {[FLASH_SKIPPED] = "skipped",
                                      [FLASH_NO_CLOCK] = "no_clock",
                                      [FLASH_CRASHED] = "crashed"};
  put_text(names[state]);
}

static void put_flash_check(const struct flash_reading *f) {
  put_info("flash_ws");
  if (f->base_state == FLASH_MEASURED) {
    put_text("ws2=");
    put_dec(f->cycles_2ws);
    put_text(",ws3=");
    put_dec(f->cycles_3ws);
    put_text(f->has_third_wait_state ? ",third=yes" : ",third=no");
  } else {
    put_flash_state(f->base_state);
  }
  put_line_end();

  put_info("flash_blank");
  if (f->base_state == FLASH_MEASURED) {
    put_dec(f->blank);
  } else {
    put_flash_state(f->base_state);
  }
  put_line_end();

  for (uint32_t i = 0; i < FLASH_TEST_COUNT; i++) {
    put_text("INFO;flash_");
    put_dec(flash_tests[i].multiplier * EXPECTED_HSE_KHZ / 1000u);
    put_text("mhz_ws");
    put_dec(flash_tests[i].wait_states);
    put_char(';');
    if (f->states[i] == FLASH_MEASURED) {
      put_text("passes=");
      put_dec(FLASH_CHECK_PASSES);
      put_text(",bad=");
      put_dec(f->bad_passes[i]);
    } else {
      put_flash_state(f->states[i]);
    }
    put_line_end();
  }
}

static void report_hil(const struct readings *r, const struct checks *c,
                       enum verdict verdict) {
  static const char *const verdicts[] = {
      [GENUINE] = "GENUINE", [FAKE] = "FAKE", [UNSURE] = "UNSURE"};
  uint32_t word;

  // Measured anew for every report, so that a loose contact shows up.
  struct hse_reading bypass;
  struct hse_reading crystal;
  measure_hse(HSE_BYPASS, &bypass);
  measure_hse(HSE_CRYSTAL, &crystal);
  // Crystal mode alone is no proof of a good clock: the signal is too weak for
  // bypass, and this measurement does not notice single lost cycles.
  const enum result clock_result = is_hse_ok(&bypass)    ? PASS
                                   : is_hse_ok(&crystal) ? UNCLEAR
                                                         : FAIL;
  // The MH2103A family needs its own clock routine for high clocks.
  const bool is_fast_allowed = clock_result == PASS && system_rom_crc(&word) &&
                               word != MH2103A_ROM_CRC;
  struct flash_reading flash;
  check_flash(r->flash_kib, is_fast_allowed, &flash);

  put_text("\r\nBEGIN;bluepill-id;" COMMIT "\r\n");
  put_check("cpuid", c->core);
  put_hex_value(r->cpuid);
  put_line_end();
  put_check("rom_table", c->romtable);
  put_text("0x");
  put_hex(r->pid4, 2);
  put_hex(r->pidr, 8);
  put_line_end();
  put_check("flash_kib", c->flash);
  put_dec(r->flash_kib);
  put_line_end();
  put_check("ram_kib", c->ram);
  put_dec(r->ram_kib);
  put_line_end();
  put_check("no_cortex_m4", c->no_m4);
  put_text(r->has_dsp ? "dsp=yes," : "dsp=no,");
  put_text(r->has_fpu ? "fpu=yes" : "fpu=no");
  put_line_end();
  put_check("idcode", c->idcode);
  put_hex_value(r->idcode);
  put_line_end();
  put_check("hse", clock_result);
  put_text(is_hse_ok(&bypass)    ? "bypass"
           : is_hse_ok(&crystal) ? "crystal"
                                 : "none");
  put_line_end();

  put_hse("hse_bypass", &bypass);
  put_hse("hse_crystal", &crystal);
  put_flash_check(&flash);
  put_info("debugger");
  put_text((DCB_DHCSR & DCB_DHCSR_C_DEBUGEN) ? "enabled" : "off");
  put_line_end();
  put_info("uid");
  for (uint32_t i = 0; i < UID_WORDS; i++) {
    put_hex(r->uid[i], 8);
  }
  put_line_end();
  put_info("boot_rom_crc");
  put_hex_value(system_rom_crc(&word) ? word : 0);
  put_line_end();
  put_info("boot_code_crc");
  put_hex_value(boot_code_crc(&word) ? word : 0);
  put_line_end();
  put_info("factory_values");
  put_factory_values(',');
  put_line_end();
  put_info("priority_bits");
  put_dec(count_priority_bits());
  put_line_end();
  put_info("verdict");
  put_text(verdicts[verdict]);
  put_line_end();
  if (verdict == FAKE) {
    put_info("guess");
    put_text(clone_hint(r));
    put_line_end();
  }
  put_text(verdict != FAKE && clock_result != FAIL ? "STATUS: OK\r\n"
                                                   : "STATUS: ERRORS\r\n");
}

#endif

// ----------------------------------------------------------------------- main

static void init_pins_and_uart(void) {
  RCC_APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPCEN;
#ifdef HIL
  RCC_APB1ENR |= RCC_APB1ENR_USART2EN;
  (void)RCC_APB1ENR;
#else
  RCC_APB2ENR |= RCC_APB2ENR_USART1EN;
#endif
  // Reading back gives the clocks time to start.
  (void)RCC_APB2ENR;

  // PC13: push-pull output, 2 MHz (0b0010).
  led_set(false);
  GPIOC_CRH = (GPIOC_CRH & ~(0xFu << 20)) | (0x2u << 20);

  // PA2 or PA9: alternate-function push-pull, 2 MHz (0b1010).
#ifdef HIL
  GPIOA_CRL = (GPIOA_CRL & ~(0xFu << 8)) | (0xAu << 8);
#else
  GPIOA_CRH = (GPIOA_CRH & ~(0xFu << 4)) | (0xAu << 4);
#endif

  USART_BRR = (CORE_CLOCK_HZ + BAUD_RATE / 2u) / BAUD_RATE;
  USART_CR1 = USART_CR1_UE | USART_CR1_TE;
}

int main(void) {
  struct readings readings;
  struct checks checks;

  init_pins_and_uart();
  take_readings(&readings);
  const enum verdict verdict = identify(&readings, &checks);
#ifdef HIL
  init_flash_check();
#endif
#ifndef HIL
  struct hidden_ram hidden_ram;
  test_hidden_ram(readings.ram_kib, &hidden_ram);
#endif
  led_start(verdict);

  for (;;) {
    const uint32_t start_ms = uptime_ms;
#ifdef HIL
    report_hil(&readings, &checks, verdict);
#else
    report(&readings, &checks, &hidden_ram, verdict);
#endif
    while (uptime_ms - start_ms < REPORT_PERIOD_MS) {
    }
  }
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

// Only the 16 core vectors: no peripheral interrupts are used.
__attribute__((section(".vectors"), used)) static const vector vectors[16] = {
    [0] = (vector)&_stack_top,
    [1] = Reset_Handler,
    [2] = HardFault_Handler,
    [3] = HardFault_Handler,
    [15] = SysTick_Handler,
};

// SPDX-License-Identifier: GPL-3.0-or-later
#include "flash_timing.h"

#define REG32(address) (*(volatile uint32_t *)(address))

#define FLASH_ADDRESS 0x08000000u
#define FLASH_ACR REG32(0x40022000u)

// The cycle counter of the Cortex-M3.
#define DEMCR REG32(0xE000EDFCu)
#define DEMCR_TRCENA (1u << 24)
#define DWT_CTRL REG32(0xE0001000u)
#define DWT_CTRL_CYCCNTENA 1u
#define DWT_CYCCNT REG32(0xE0001004u)

// 1024 reads, each from another part of the flash than the one before.
#define TIMED_BYTES 16384u
#define TIMED_STEP_BYTES 16u

// Runs from RAM, so that only the timed reads use the flash. Without prefetch, so
// that every read has to wait for the flash.
__attribute__((section(".ramcode"), noinline)) uint32_t
time_flash_reads(uint32_t wait_states) {
  __asm volatile("cpsid i" ::: "memory");
  DEMCR |= DEMCR_TRCENA;
  DWT_CTRL |= DWT_CTRL_CYCCNTENA;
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

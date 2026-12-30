// SPDX-License-Identifier: GPL-3.0-or-later
//
// Decision logic: raw readings in, verdict out. No hardware access here, so the
// same code runs in the firmware and in the host test (test_identify.c).
#ifndef IDENTIFY_H
#define IDENTIFY_H

#include <stdbool.h>
#include <stdint.h>

// Cortex-M3 r1p1. All documented F103 clones use a newer core (r2p0 or r2p1).
#define GENUINE_CPUID 0x411FC231u

// CoreSight ROM table ID: JEP106 bank 0, ID 0x20 (STMicroelectronics),
// part 0x410 (medium density). The revision fields are masked out.
#define GENUINE_PIDR 0x000A0410u
#define PIDR_MASK 0x000FFFFFu
#define GENUINE_PID4 0x00u
#define PID4_BANK_MASK 0x0Fu

#define FLASH_C8_KIB 64u
#define FLASH_CB_KIB 128u
#define GENUINE_RAM_KIB 20u

// JEP106 code of STMicroelectronics (bank 0).
#define ST_DESIGNER 0x20u
// Largest flash of the low-density parts C4 and C6.
#define LOW_DENSITY_MAX_FLASH_KIB 32u

#define UID_WORDS 3

// CRC-32 of the boot ROM of one chip of the MH2103A family, measured on two
// boards. Other chips of the family may have another one.
#define MH2103A_ROM_CRC 0xF95C9F8Bu

struct readings {
  uint32_t cpuid;
  // PID3..PID0 packed into one word, PID3 in the top byte.
  uint32_t pidr;
  uint8_t pid4;
  bool romtable_ok;
  uint32_t idcode;
  bool idcode_ok;
  // Size of the contiguous working RAM.
  uint32_t ram_kib;
  uint16_t flash_kib;
  // Cortex-M4 features. A Cortex-M3 has neither.
  bool has_dsp;
  bool has_fpu;
  // Unique device ID. Only shown.
  uint32_t uid[UID_WORDS];
  bool uid_ok;
  // Reserved RCC_AHBENR bits that can be set. Only used to name a clone.
  uint32_t ahbenr_sticky;
  // CRC-32 of the boot ROM, 0 if not readable. Only used to name a clone.
  uint32_t boot_rom_crc;
};

enum result { PASS, FAIL, UNCLEAR };

enum verdict { GENUINE, FAKE, UNSURE };

struct checks {
  enum result core;
  enum result romtable;
  enum result idcode;
  enum result flash;
  enum result ram;
  enum result no_m4;
};

#define AHBENR_APM32_FPU (1u << 3)
#define AHBENR_CH32_USB (1u << 12)

enum verdict identify(const struct readings *r, struct checks *c);
const char *clone_hint(const struct readings *r);

#endif

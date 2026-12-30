// SPDX-License-Identifier: GPL-3.0-or-later
#include "identify.h"

static enum result pass_if(bool condition) { return condition ? PASS : FAIL; }

enum verdict identify(const struct readings *r, struct checks *c) {
  c->core = pass_if(r->cpuid == GENUINE_CPUID);

  c->romtable = pass_if(r->romtable_ok &&
                        (r->pidr & PIDR_MASK) == GENUINE_PIDR &&
                        (r->pid4 & PID4_BANK_MASK) == GENUINE_PID4);

  c->flash =
      pass_if(r->flash_kib == FLASH_C8_KIB || r->flash_kib == FLASH_CB_KIB);

  c->ram = pass_if(r->ram_kib == GENUINE_RAM_KIB);

  // Catches a Cortex-M4 even if its CPUID claims to be a Cortex-M3.
  c->no_m4 = pass_if(!r->has_dsp && !r->has_fpu);

  // ST erratum: software reads DBGMCU_IDCODE as 0 unless a debugger is active.
  // A non-zero value therefore means "clone" or "debug probe still active", and
  // software cannot reliably tell the two apart. So this check never says FAIL.
  c->idcode = (r->idcode_ok && r->idcode == 0) ? PASS : UNCLEAR;

  if (c->core == FAIL || c->romtable == FAIL || c->flash == FAIL ||
      c->ram == FAIL || c->no_m4 == FAIL) {
    return FAKE;
  }
  return c->idcode == PASS ? GENUINE : UNSURE;
}

static bool uid_is_zero(const struct readings *r) {
  return r->uid_ok && (r->uid[0] | r->uid[1] | r->uid[2]) == 0;
}

// A best guess for the serial report. It has no influence on the verdict.
const char *clone_hint(const struct readings *r) {
  const uint32_t designer = (r->pidr >> 12) & 0x7Fu;
  const uint32_t bank = r->pid4 & PID4_BANK_MASK;

  if (r->cpuid == GENUINE_CPUID && r->romtable_ok && bank == 0 &&
      designer == ST_DESIGNER && r->flash_kib <= LOW_DENSITY_MAX_FLASH_KIB) {
    return "ST low-density part (C4/C6), not a C8/CB?";
  }
  if (r->boot_rom_crc == X2514_ROM_CRC) {
    return "Megahunt 2514F062, same boot ROM";
  }
  if (r->ram_kib > GENUINE_RAM_KIB && uid_is_zero(r)) {
    return "extra RAM, UID zero: Megahunt 2514F062 variant?";
  }
  if (r->ram_kib > GENUINE_RAM_KIB) {
    return "extra RAM: MH32F103 / MH2103A / AIR32F103 family?";
  }
  if (bank == 7 && (designer == 0x51 || designer == 0x48)) {
    return "GigaDevice GD32F103?";
  }
  if (bank == 5 && designer == 0x55) {
    return "HK32F103?";
  }
  if (r->ahbenr_sticky & AHBENR_CH32_USB) {
    return "CH32F103?";
  }
  if (r->ahbenr_sticky & AHBENR_APM32_FPU) {
    return "APM32F103?";
  }
  if (bank == 4 && designer == 0x3B) {
    return "generic Arm ID: CS32/CKS32, APM32 or CH32?";
  }
  return "unknown";
}

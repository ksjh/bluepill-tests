// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host test of the decision logic. Clone values are from published reports.
#include "identify.h"
#include <stdio.h>
#include <string.h>

struct test {
  const char *name;
  struct readings r;
  enum verdict expected;
  const char *hint;
};

#define ST .pidr = 0x000A0410, .pid4 = 0, .romtable_ok = true, .idcode_ok = true
#define ARM                                                                    \
  .pidr = 0x000BB4C3, .pid4 = 4, .romtable_ok = true, .idcode_ok = true
#define R2P1 .cpuid = 0x412FC231

static const struct test tests[] = {
    {"C8", {.cpuid = GENUINE_CPUID, ST, .ram_kib = 20, .flash_kib = 64},
     GENUINE, 0},
    {"CB", {.cpuid = GENUINE_CPUID, ST, .ram_kib = 20, .flash_kib = 128},
     GENUINE, 0},
    {"C8 with debugger",
     {.cpuid = GENUINE_CPUID, ST, .idcode = 0x20036410, .ram_kib = 20,
      .flash_kib = 64},
     UNSURE, 0},
    {"CS32", {R2P1, ARM, .idcode = 0x20036410, .ram_kib = 20, .flash_kib = 64},
     FAKE, "generic"},
    {"APM32", {R2P1, ARM, .ram_kib = 20, .flash_kib = 64, .ahbenr_sticky = 8},
     FAKE, "APM32"},
    {"CH32",
     {R2P1, ARM, .ram_kib = 20, .flash_kib = 64, .ahbenr_sticky = 0x1000},
     FAKE, "CH32"},
    {"GD32",
     {R2P1, .pidr = 0x000D176F, .pid4 = 7, .romtable_ok = true,
      .idcode_ok = true, .ram_kib = 20, .flash_kib = 64},
     FAKE, "GD32"},
    {"HK32",
     {R2P1, .pidr = 0x0005529B, .pid4 = 5, .romtable_ok = true,
      .idcode_ok = true, .ram_kib = 20, .flash_kib = 64},
     FAKE, "HK32"},
    {"64K RAM, 256K flash",
     {R2P1, ARM, .ram_kib = 64, .flash_kib = 256, .uid = {1, 2, 3},
      .uid_ok = true},
     FAKE, "MH2103A"},
    {"extra RAM, UID not readable",
     {R2P1, ARM, .ram_kib = 32, .flash_kib = 128, .uid_ok = false},
     FAKE, "MH2103A"},
    {"HZWDONE board, measured 2026-12-24",
     {.cpuid = 0x412FC230, ST, .idcode = 0x20030410, .ram_kib = 32,
      .flash_kib = 128, .uid_ok = true, .boot_rom_crc = MH2103A_ROM_CRC},
     FAKE, "known boot ROM"},
    {"the same with another boot ROM",
     {.cpuid = 0x412FC230, ST, .idcode = 0x20030410, .ram_kib = 32,
      .flash_kib = 128, .uid_ok = true, .boot_rom_crc = 0x12345678},
     FAKE, "extra RAM: MH2103A family"},
    {"only core differs", {R2P1, ST, .ram_kib = 20, .flash_kib = 64}, FAKE, 0},
    {"only RAM differs",
     {.cpuid = GENUINE_CPUID, ST, .ram_kib = 21, .flash_kib = 64}, FAKE, 0},
    {"M4 core with ST IDs",
     {.cpuid = GENUINE_CPUID, ST, .ram_kib = 20, .flash_kib = 64,
      .has_dsp = true},
     FAKE, 0},
    {"FPU with ST IDs",
     {.cpuid = GENUINE_CPUID, ST, .ram_kib = 20, .flash_kib = 64,
      .has_fpu = true},
     FAKE, 0},
    {"only RAM too small",
     {.cpuid = GENUINE_CPUID, ST, .ram_kib = 10, .flash_kib = 64}, FAKE, 0},
    {"genuine C6",
     {.cpuid = GENUINE_CPUID, .pidr = 0x000A0412, .romtable_ok = true,
      .idcode_ok = true, .ram_kib = 10, .flash_kib = 32},
     FAKE, "low-density"},
};

int main(void) {
  int failures = 0;
  for (unsigned i = 0; i < sizeof tests / sizeof tests[0]; i++) {
    struct checks c;
    const struct test *t = &tests[i];
    bool ok = identify(&t->r, &c) == t->expected;
    ok = ok && (!t->hint || strstr(clone_hint(&t->r), t->hint));
    printf("%s  %s\n", ok ? "ok  " : "FAIL", t->name);
    failures += !ok;
  }
  return failures != 0;
}

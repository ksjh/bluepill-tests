#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the real firmware on simulated chips. Needs: pip install unicorn"""
import re
import struct
import subprocess
import sys
import zlib
from unicorn import (UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE,
                     UC_MODE_MCLASS, UC_MODE_THUMB, Uc)
from unicorn.arm_const import (UC_ARM_REG_PC, UC_ARM_REG_SP,
                               UC_CPU_ARM_CORTEX_M3)

FLASH, RAM, ROM = 0x08000000, 0x20000000, 0x1FFFF000
KEYS = [0xA8561D89, 0x308684D1, 0xD9A25E3A]


def rom_with_crc(target):
    """Any data, with the last four bytes chosen to give the wanted CRC."""
    body = bytes(i * 7 & 0xFF for i in range(0x7CC))
    table = []
    for i in range(256):
        for _ in range(8):
            i = i >> 1 ^ (0xEDB88320 if i & 1 else 0)
        table.append(i)
    state = target ^ 0xFFFFFFFF
    for _ in range(4):
        i = next(k for k in range(256) if table[k] >> 24 == state >> 24)
        state = ((state ^ table[i]) << 8 | i) & 0xFFFFFFFF
    rom = body + struct.pack("<I", state ^ zlib.crc32(body) ^ 0xFFFFFFFF)
    assert zlib.crc32(rom) == target
    return rom.ljust(0x7E0, b"\0") + struct.pack("<IIIII", 128, 0, 0, 0, 0)


def run(crc=0xF95C9F8B, unlocked=((0, 64), (96, 97)), mirror=False, bad=None):
    """Returns the report. `unlocked` lists the RAM blocks in KiB."""
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
    for base, size in ((FLASH, 0x20000), (0x1FFFF000, 0x1000), (RAM, 0x20000),
                       (0x40000000, 0x40000), (0xE0000000, 0x100000)):
        uc.mem_map(base, size)
    image = open("bluepill-id.bin", "rb").read()
    uc.mem_write(FLASH, image)
    uc.mem_write(ROM, rom_with_crc(crc))
    state = {"uart": "", "keys": [], "blocks": ((0, 32),), "hidden": False}

    def exists(address):
        return any(a <= (address - RAM) / 1024 < b for a, b in state["blocks"])

    def write(uc, access, address, size, value, _):
        value &= 0xFFFFFFFF
        if address == 0x40013804:
            state["uart"] += chr(value & 0xFF)
            if "VERDICT: " in state["uart"] and value == 10:
                uc.emu_stop()
        elif address == 0x40016C00:
            state["keys"].append(value)
        elif address == 0x40016C18:
            state["hidden"] = True
            if state["keys"] == KEYS and value == 0x200183FF:
                state["blocks"] = unlocked
        elif mirror and RAM + 0x8000 <= address < RAM + 0x10000:
            uc.mem_write(address - 0x8000, struct.pack("<I", value))

    def read(uc, access, address, size, value, _):
        fixed = {0x40013800: 0x80, 0xE000ED00: 0x412FC230, 0xE0042000: 0x20030410}
        if address in fixed:
            uc.mem_write(address, struct.pack("<I", fixed[address]))
        elif address == 0xE000E400:
            word = struct.unpack("<I", uc.mem_read(address, 4))[0]
            uc.mem_write(address, struct.pack("<I", word & 0xE0E0E0E0))
        elif RAM <= address < RAM + 0x20000 and size == 4:
            if not exists(address):
                uc.mem_write(address, b"\0\0\0\0")
            elif address == bad:
                byte = uc.mem_read(address, 1)[0]
                uc.mem_write(address, bytes([byte & 0xFE]))

    uc.hook_add(UC_HOOK_MEM_WRITE, write)
    uc.hook_add(UC_HOOK_MEM_READ, read)
    sp, pc = struct.unpack("<II", image[:8])
    uc.reg_write(UC_ARM_REG_SP, sp)
    uc.emu_start(pc, 0)
    return state["uart"], state["hidden"]


def find_symbol(elf, name):
    symbols = subprocess.check_output(["arm-none-eabi-nm", elf], text=True)
    return next(int(line.split()[0], 16) for line in symbols.splitlines()
                if line.endswith(" " + name))


def run_hil(bypass=None, crystal=None, genuine=True, debugger=False, reports=1):
    """Runs the HIL build. `bypass` and `crystal` describe the external clock in
    each mode: a function that returns the frequency in Hz at a given time after
    switching on (0: stopped), or None if it never starts."""
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
    for base, size in ((FLASH, 0x20000), (0x1FFFF000, 0x1000), (RAM, 0x20000),
                       (0x40000000, 0x40000), (0xE0000000, 0x100000)):
        uc.mem_map(base, size)
    image = open("bluepill-id-hil.bin", "rb").read()
    uc.mem_write(FLASH, image)
    uc.mem_write(ROM, rom_with_crc(0x7B399735))
    uptime = find_symbol("bluepill-id-hil.elf", "uptime_ms")
    ram_kib = 20 if genuine else 32
    # ticks: periods of the external clock since it was switched on.
    s = {"uart": "", "time": 0.0, "cr": 0, "on_at": 0.0, "ticks": 0.0, "count": 0}

    def source():
        return bypass if s["cr"] & 1 << 18 else crystal

    def is_ready():
        return bool(s["cr"] & 1 << 16) and source() is not None

    def advance(seconds):
        s["time"] += seconds
        if is_ready():
            s["ticks"] += seconds * source()(s["time"] - s["on_at"])
        cycles = round(s["time"] * 8e6)
        uc.mem_write(uptime, struct.pack("<I", cycles // 8000))
        return 7999 - cycles % 8000

    def write(uc, access, address, size, value, _):
        value &= 0xFFFFFFFF
        if address == 0x40004404:
            s["uart"] += chr(value & 0xFF)
            if value == 10 and re.search(r"STATUS: \w+\r\n$", s["uart"]):
                s["count"] += 1
                advance(5)
                if s["count"] == reports:
                    uc.emu_stop()
        elif address == 0x40021000:
            if value & ~s["cr"] & 1 << 16:
                s["on_at"], s["ticks"] = s["time"], 0.0
            s["cr"] = value
        elif FLASH <= address < FLASH + 0x20000 or address == 0x40022004:
            raise AssertionError("the firmware must not touch the flash")

    def read(uc, access, address, size, value, _):
        divider = (0x8000 - int(s["ticks"] / 128)) % 0x8001
        fixed = {0x40004400: 0x80, 0x40002804: 8, 0x40002810: divider >> 16,
                 0x40002814: divider & 0xFFFF,
                 0x40021000: s["cr"] & ~(1 << 17) | is_ready() << 17,
                 0xE000ED00: 0x411FC231 if genuine else 0x412FC230,
                 0xE000EDF0: int(debugger),
                 0xE0042000: 0x20036410 if debugger or not genuine else 0}
        if address == 0xE000E018:
            uc.mem_write(address, struct.pack("<I", advance(20e-6)))
        elif address in fixed:
            uc.mem_write(address, struct.pack("<I", fixed[address]))
        elif 0xE00FFFD0 <= address < 0xE00FFFF0:
            ids = {0xE00FFFE0: 0x10, 0xE00FFFE4: 0x04, 0xE00FFFE8: 0x0A}
            uc.mem_write(address, struct.pack("<I", ids.get(address, 0)))
        elif RAM + ram_kib * 1024 <= address < RAM + 0x20000:
            uc.mem_write(address, b"\0\0\0\0")

    def skip(uc, address, size, _):
        uc.reg_write(UC_ARM_REG_PC, address + size | 1)

    # The simulator knows the Cortex-M4 instructions even as a Cortex-M3. Skip
    # UADD8 and VADD.F32, like a chip that ignores unknown instructions.
    m4_code = re.compile(rb"[\x80-\x8F]\xFA[\x40-\x4F][\xF0-\xFF]|\x30\xEE\x20\x0A")
    found = [m.start() for m in m4_code.finditer(image) if m.start() % 2 == 0]
    assert len(found) == 2, found
    for offset in found:
        uc.hook_add(UC_HOOK_CODE, skip, begin=FLASH + offset, end=FLASH + offset)
    uc.hook_add(UC_HOOK_MEM_WRITE, write)
    uc.hook_add(UC_HOOK_MEM_READ, read)
    sp, pc = struct.unpack("<II", image[:8])
    uc.reg_write(UC_ARM_REG_SP, sp)
    uc.emu_start(pc, 0)
    return s["uart"]


def test_hil():
    def steady(hz):
        return lambda seconds: hz

    text = run_hil(steady(10e6), steady(10e6))
    check("HIL: good board", text, "CHECK;cpuid;PASS;0x411FC231",
          "CHECK;rom_table;PASS;0x00000A0410", "CHECK;flash_kib;PASS;128",
          "CHECK;ram_kib;PASS;20", "CHECK;no_cortex_m4;PASS;dsp=no,fpu=no",
          "CHECK;idcode;PASS;0x00000000", "CHECK;hse;PASS;bypass",
          "INFO;boot_rom_crc;0x7B399735", "INFO;verdict;GENUINE",
          "STATUS: OK\r\n")
    khz = [int(x) for x in re.findall(r"_khz=(\d+)", text)]
    assert len(khz) == 4 and all(9970 <= x <= 10030 for x in khz), khz
    lines = text.strip().split("\r\n")
    assert re.fullmatch(r"BEGIN;bluepill-id;[0-9a-z-]+", lines[0]), lines[0]
    for line in lines[1:-1]:
        assert re.fullmatch(r"CHECK;\w+;(PASS|FAIL|UNCLEAR);.+|INFO;\w+;.+",
                            line), line

    check("HIL: only crystal mode works", run_hil(None, steady(10e6)),
          "CHECK;hse;UNCLEAR;crystal", "INFO;hse_bypass;not started", "STATUS: OK")
    check("HIL: the board's own crystal wins", run_hil(None, steady(8e6)),
          "CHECK;hse;FAIL;none", "min_khz=79", "STATUS: ERRORS")
    check("HIL: no clock at all", run_hil(None, None), "CHECK;hse;FAIL;none",
          "INFO;hse_crystal;not started", "STATUS: ERRORS")
    check("HIL: clock stops again",
          run_hil(lambda t: 10e6 if t < 0.2 else 0, None),
          "CHECK;hse;FAIL;none", "min_khz=0,max_khz=0", "STATUS: ERRORS")
    text = run_hil(lambda t: 7e6 if 0.2 < t < 0.25 else 10e6, None)
    check("HIL: clock with dropouts", text, "CHECK;hse;FAIL;none", "max_khz=100")
    check("HIL: debugger connected", run_hil(steady(10e6), None, debugger=True),
          "CHECK;idcode;UNCLEAR;0x20036410", "INFO;debugger;enabled",
          "INFO;verdict;UNSURE", "STATUS: OK")
    check("HIL: clone", run_hil(steady(10e6), None, genuine=False),
          "CHECK;cpuid;FAIL;0x412FC230", "CHECK;ram_kib;FAIL;32",
          "CHECK;hse;PASS;bypass", "INFO;guess;", "STATUS: ERRORS")
    repeated = run_hil(steady(10e6), None, reports=2)
    assert repeated.count("BEGIN;") == repeated.count("STATUS: OK") == 2


def check(name, report, *expected):
    missing = [e for e in expected if e not in report]
    print("FAIL" if missing else "ok  ", name)
    if missing or "-v" in sys.argv:
        print(report)
    if missing:
        sys.exit(f"missing: {missing}")


if __name__ == "__main__":
    check("64 + 1 KiB", run()[0], "RAM size   32 KiB", "priorities 3 bits",
          "unlocked, total 64 + 1 KiB, all words OK", "2514F062 variant?")
    check("no extra block", run(unlocked=((0, 64),))[0], "total 64 KiB, all words OK")
    check("nothing to unlock", run(unlocked=((0, 32),))[0], "hidden RAM not found")
    check("one bad bit", run(bad=RAM + 0xC004)[0], "TEST FAILED")
    check("mirrored RAM", run(mirror=True)[0], "TEST FAILED", "VERDICT: FAKE")
    text, touched = run(crc=0x12345678)
    check("other chip", text, "VERDICT: FAKE")
    assert "hidden RAM" not in text and not touched, "must not be unlocked"
    test_hil()

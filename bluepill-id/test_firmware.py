#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the real firmware on a simulated 2514F062. Needs: pip install unicorn"""
import struct
import sys
import zlib
from unicorn import (UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE,
                     UC_MODE_MCLASS, UC_MODE_THUMB, Uc)
from unicorn.arm_const import UC_ARM_REG_SP, UC_CPU_ARM_CORTEX_M3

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

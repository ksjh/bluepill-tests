#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the real firmware on simulated chips. Needs: pip install unicorn"""
import re
import struct
import subprocess
import sys
import zlib
from unicorn import (UC_ARCH_ARM, UC_HOOK_BLOCK, UC_HOOK_CODE, UC_HOOK_MEM_READ,
                     UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc)
from unicorn.arm_const import (UC_ARM_REG_PC, UC_ARM_REG_PRIMASK, UC_ARM_REG_SP,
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


def run(crc=0xF95C9F8B, unlocked=((0, 64), (96, 97)), mirror=False, bad=None,
        waits=False):
    """Returns the report. `unlocked` lists the RAM blocks in KiB. With `waits`, the
    wait states of the flash have an effect."""
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
    for base, size in ((FLASH, 0x20000), (0x1FFFF000, 0x1000), (RAM, 0x20000),
                       (0x40000000, 0x40000), (0xE0000000, 0x100000)):
        uc.mem_map(base, size)
    image = open("bluepill-id.bin", "rb").read()
    uc.mem_write(FLASH, image)
    uc.mem_write(ROM, rom_with_crc(crc))
    state = {"uart": "", "keys": [], "blocks": ((0, 32),), "hidden": False,
             "cycles": 0}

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
        elif address == 0xE0001004:
            # Read before and after 1024 reads. The first value does not matter.
            acr = struct.unpack("<I", uc.mem_read(0x40022000, 4))[0]
            state["cycles"] += 1024 * (8 + (acr & 7 if waits else 0))
            uc.mem_write(address, struct.pack("<I", state["cycles"]))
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


# A flash error as it was measured at 104 MHz: 0xFEFF instead of 0xFFFF.
BLANK_ADDRESS = FLASH + 0xC000
# What RCC_CFGR, FLASH_ACR and RCC_CR contain after a reset.
RESET_CFGR, RESET_ACR, RESET_CR = 0, 0x30, 0x83


def run_hil(bypass=None, crystal=None, genuine=True, debugger=False, reports=1,
            crc=0x7B399735, third=True, wrong=(), hangs=(), pll=True, flash_kib=128,
            reset_flags=1 << 27, trace_reads=False):
    """Runs the HIL build. `bypass` and `crystal` describe the external clock in
    each mode: a function that returns the frequency in Hz at a given time after
    switching on (0: stopped), or None if it never starts.
    `wrong` lists the passes with a read error as (MHz, wait states, pass), `hangs`
    the settings (MHz, wait states) at which the chip hangs."""
    uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
    for base, size in ((FLASH, 0x20000), (0x1FFFF000, 0x1000), (RAM, 0x20000),
                       (0x40000000, 0x40000), (0xE0000000, 0x100000)):
        uc.mem_map(base, size)
    image = open("bluepill-id-hil.bin", "rb").read()
    # Data everywhere, but blank from 48 KiB on.
    content = image.ljust(0xC000, b"\x5A").ljust(0x20000, b"\xFF")
    uc.mem_write(FLASH, content)
    uc.mem_write(ROM, rom_with_crc(crc))
    uc.mem_write(0x1FFFF7E0, struct.pack("<H", flash_kib))
    uptime = find_symbol("bluepill-id-hil.elf", "uptime_ms")
    ram_kib = 20 if genuine else 32
    # ticks: periods of the external clock since it was switched on.
    s = {"uart": "", "time": 0.0, "cr": RESET_CR, "on_at": 0.0, "ticks": 0.0,
         "count": 0, "cfgr": RESET_CFGR, "acr": RESET_ACR, "cycles": 0,
         "watchdog": False, "resets": 0, "flags": reset_flags, "is_hung": False,
         "passes": {}, "reads": {}}

    def source():
        return bypass if s["cr"] & 1 << 18 else crystal

    def is_ready():
        return bool(s["cr"] & 1 << 16) and source() is not None

    def setting():
        """(MHz, wait states) while the CPU runs from the PLL, otherwise None."""
        if s["cfgr"] & 3 != 2:
            return None
        return 10 * ((s["cfgr"] >> 18 & 15) + 2), s["acr"] & 7

    def write_flash_clock(address, value):
        """RCC_CFGR and FLASH_ACR, with everything that must hold for them."""
        if address == 0x40022000:
            assert s["cfgr"] & 3 == 0, "wait states changed at a high clock"
            s["acr"] = value
            return
        if value & 3 == 2:
            mhz = 10 * ((value >> 18 & 15) + 2)
            assert s["cr"] & 1 << 24 and value & 1 << 16, "PLL is off or uses HSI"
            assert value >> 4 & 0xF == 0 and value >> 8 & 7 == 5, "wrong AHB or APB1"
            assert value >> 11 & 7 == 4, "APB2 is too fast"
            assert s["acr"] >> 4 & 1 and s["acr"] & 7 >= 2, "flash is not prepared"
            assert mhz in (100, 110) and s["watchdog"]
            assert uc.reg_read(UC_ARM_REG_PRIMASK) == 1, "interrupts are on"
        elif s["cr"] & 1 << 24:
            assert value >> 18 == s["cfgr"] >> 18, "PLL changed while it is on"
        s["cfgr"] = value
        uc.mem_write(BLANK_ADDRESS, b"\xFF\xFF")

    def feed():
        """The firmware feeds the watchdog before each pass over the flash."""
        now = setting()
        if now is None:
            return
        s["passes"][now] = s["passes"].get(now, 0) + 1
        is_wrong = (*now, s["passes"][now]) in wrong
        uc.mem_write(BLANK_ADDRESS, b"\xFF\xFE" if is_wrong else b"\xFF\xFF")
        if now in hangs:
            s["is_hung"] = True
            uc.emu_stop()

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
            assert (s["cfgr"], s["acr"]) == (RESET_CFGR, RESET_ACR), "not restored"
            assert not s["cr"] & (1 << 24 | 1 << 16), "PLL or HSE still on"
            assert uc.reg_read(UC_ARM_REG_PRIMASK) == 0, "interrupts still off"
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
        elif address in (0x40021004, 0x40022000):
            write_flash_clock(address, value)
        elif address == 0x40021024 and value & 1 << 24:
            s["flags"] = 0
        elif address == 0x40003000:
            s["watchdog"] |= value == 0xCCCC
            if value == 0xAAAA:
                feed()
        elif FLASH <= address < FLASH + 0x20000 or 0x40022000 < address < 0x40022100:
            raise AssertionError("the firmware must not touch the flash")

    def read(uc, access, address, size, value, _):
        divider = (0x8000 - int(s["ticks"] / 128)) % 0x8001
        fixed = {0x40004400: 0x80, 0x40002804: 8, 0x40002810: divider >> 16,
                 0x40002814: divider & 0xFFFF,
                 0x40021000: s["cr"] & ~(1 << 17 | 1 << 25) | is_ready() << 17
                             | (pll and s["cr"] >> 24 & 1) << 25,
                 0x40021004: s["cfgr"] & ~0xC | (s["cfgr"] & 3) << 2,
                 0x40021024: s["flags"], 0x40022000: s["acr"], 0x4000300C: 0,
                 0xE000ED00: 0x411FC231 if genuine else 0x412FC230,
                 0xE000EDF0: int(debugger),
                 0xE0042000: 0x20036410 if debugger or not genuine else 0}
        if address == 0xE000E018:
            uc.mem_write(address, struct.pack("<I", advance(20e-6)))
        elif address == 0xE0001004:
            # Read before and after 1024 reads. The first value does not matter.
            wait_states = min(s["acr"] & 7, 7 if third else 2)
            s["cycles"] += 1024 * (8 + wait_states)
            uc.mem_write(address, struct.pack("<I", s["cycles"]))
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

    def run_from_flash(uc, address, size, _):
        assert setting() is None, "code runs from the flash at a high clock"

    def trace_flash_read(uc, access, address, size, value, _):
        if setting() is not None:
            s["reads"].setdefault(uc.reg_read(UC_ARM_REG_PC), []).append(address)

    # Not for the RAM that the firmware uses itself: that would be very slow.
    uc.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x40000000, end=0xE00FFFFF)
    uc.hook_add(UC_HOOK_MEM_WRITE, write, begin=FLASH, end=FLASH + 0x1FFFF)
    uc.hook_add(UC_HOOK_MEM_READ, read, begin=0x40000000, end=0xE00FFFFF)
    uc.hook_add(UC_HOOK_MEM_READ, read, begin=RAM + 0x1000, end=RAM + 0x1FFFF)
    uc.hook_add(UC_HOOK_BLOCK, run_from_flash, begin=FLASH, end=FLASH + 0x1FFFF)
    if trace_reads:
        uc.hook_add(UC_HOOK_MEM_READ, trace_flash_read, begin=FLASH,
                    end=FLASH + 0x1FFFF)
    sp, pc = struct.unpack("<II", image[:8])
    while True:
        s["is_hung"] = False
        uc.reg_write(UC_ARM_REG_SP, sp)
        uc.reg_write(UC_ARM_REG_PRIMASK, 0)
        uc.emu_start(pc, 0)
        if not s["is_hung"]:
            break
        # The watchdog resets the chip. The RAM keeps its content.
        s["resets"] += 1
        assert s["resets"] < 10, "endless loop of resets"
        s.update(cr=RESET_CR, cfgr=RESET_CFGR, acr=RESET_ACR, flags=1 << 29 | 1 << 26)
        uc.mem_write(BLANK_ADDRESS, b"\xFF\xFF")
    if trace_reads:
        return s["uart"], s["reads"]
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


def test_flash_check():
    def good(seconds):
        return 10e6

    def run_good(**options):
        return run_hil(good, good, **options)

    names = ["100mhz_ws2", "100mhz_ws3", "110mhz_ws2", "110mhz_ws3"]
    fine = [f"INFO;flash_{name};passes=10,bad=0\r\n" for name in names]
    skipped = [f"INFO;flash_{name};skipped\r\n" for name in names]
    crashed = [f"INFO;flash_{name};crashed\r\n" for name in names]

    text, reads = run_good(trace_reads=True)
    check("flash: no errors", text, "INFO;flash_ws;ws2=10240,ws3=11264,third=yes",
          f"INFO;flash_blank;{0x4000 // 2}\r\n", *fine, "STATUS: OK")
    assert "flash_" not in "".join(re.findall("CHECK;flash_(?!kib).*", text))
    # At the high clocks, a single instruction in the RAM reads the flash, all of
    # it, and nothing else does.
    assert len(reads) == 1 and RAM <= next(iter(reads)) < RAM + 0x1000, reads.keys()
    addresses = list(range(FLASH, FLASH + 0x10000, 4))
    assert next(iter(reads.values())) == addresses * 10 * 4

    wrong = [(100, 2, 3)] + [(110, 2, i + 1) for i in range(10)]
    check("flash: wrong reads", run_good(wrong=wrong),
          "flash_100mhz_ws2;passes=10,bad=1\r\n", fine[1],
          "flash_110mhz_ws2;passes=10,bad=10\r\n", fine[3], "STATUS: OK")
    check("flash: no third wait state", run_good(third=False), "third=no",
          fine[0], skipped[1], fine[2], skipped[3])
    check("flash: hang at 110 MHz", run_good(hangs=[(110, 2)], reports=2),
          *fine[:2], crashed[2], fine[3], "STATUS: OK")
    check("flash: hang in every test",
          run_good(hangs=[(100, 2), (100, 3), (110, 2), (110, 3)]),
          "third=yes", *crashed, "STATUS: OK")
    check("flash: crash without a note", run_good(reset_flags=1 << 29),
          "INFO;flash_ws;crashed", "INFO;flash_blank;crashed", *crashed, "STATUS: OK")
    check("flash: PLL does not start", run_good(pll=False), "third=yes",
          *[f"INFO;flash_{name};no_clock\r\n" for name in names])
    check("flash: only crystal mode works", run_hil(None, good), "third=yes", *skipped)
    check("flash: MH2103A family", run_good(crc=0xF95C9F8B, genuine=False, third=False),
          "third=no", "INFO;flash_blank;8192", *skipped)
    check("flash: only 32 KiB", run_good(flash_kib=32), "INFO;flash_ws;skipped",
          "INFO;flash_blank;skipped", *skipped)
    text = run_good(reports=2)
    assert all(text.count(line) == 2 for line in fine)


def test_boot_code():
    """The second checksum must not depend on the values behind the code."""
    for crc in (0x7B399735, 0xBA7221E9):
        rom = rom_with_crc(crc)
        code = f"0x{zlib.crc32(rom[:0x7C8]):08X}"
        values = [str(v) for v in struct.unpack("<4H", rom[0x7C8:0x7D0])]
        text = run_hil(lambda seconds: 10e6, crc=crc)
        check("boot code, HIL", text, f"INFO;boot_rom_crc;0x{crc:08X}\r\n",
              f"INFO;boot_code_crc;{code}\r\n",
              f"INFO;factory_values;{','.join(values)}\r\n")
        text, *_ = run(crc=crc)
        check("boot code", text, f"boot ROM   CRC-32 0x{crc:08X}\r\n",
              f"boot code  CRC-32 {code}\r\n",
              f"factory    {' '.join(values)}\r\n")


def check(name, report, *expected):
    missing = [e for e in expected if e not in report]
    print("FAIL" if missing else "ok  ", name)
    if missing or "-v" in sys.argv:
        print(report)
    if missing:
        sys.exit(f"missing: {missing}")


if __name__ == "__main__":
    check("64 + 1 KiB", run()[0], "RAM size   32 KiB", "priorities 3 bits",
          "unlocked, total 64 + 1 KiB, all words OK", "known boot ROM",
          "flash wait +0 % time")
    check("no extra block", run(unlocked=((0, 64),))[0], "total 64 KiB, all words OK")
    check("nothing to unlock", run(unlocked=((0, 32),))[0], "hidden RAM not found")
    check("one bad bit", run(bad=RAM + 0xC004)[0], "TEST FAILED")
    check("mirrored RAM", run(mirror=True)[0], "TEST FAILED", "VERDICT: FAKE")
    text, touched = run(crc=0x12345678, waits=True)
    check("other chip", text, "VERDICT: FAKE", "extra RAM: MH2103A family",
          "flash wait +25 % time")
    assert "hidden RAM" not in text and not touched, "must not be unlocked"
    test_hil()
    test_boot_code()
    test_flash_check()

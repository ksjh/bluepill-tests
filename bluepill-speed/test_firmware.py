#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the real firmware on simulated chips, with crashes and resets.

The simulated clock does not follow the executed instructions: every read of the
cycle counter lets some time pass. So the logic is tested, not the performance.
"""
import struct
import subprocess
import sys
import zlib
from unicorn import (UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ,
                     UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc, UcError)
from unicorn.arm_const import (UC_ARM_REG_PC, UC_ARM_REG_SP, UC_CPU_ARM_CORTEX_M3)

SWEEP = open("bluepill-speed.bin", "rb").read()
LONGRUN = open("bluepill-longrun.bin", "rb").read()
FLASHTEST = open("bluepill-flash.bin", "rb").read()


def find_seeds(elf):
    """Addresses of an input value of both CoreMark copies."""
    symbols = subprocess.check_output(["arm-none-eabi-nm", elf], text=True)
    return [int(line.split()[0], 16) for line in symbols.splitlines()
            if line.endswith("_seed3_volatile")]


SEEDS = {SWEEP: find_seeds("bluepill-speed.elf"),
         LONGRUN: find_seeds("bluepill-longrun.elf")}
FLASH, RAM, ROM, X_ROM = 0x08000000, 0x20000000, 0x1FFFF000, 0x1FFFD000
CLOCK_ROUTINE = X_ROM + 0x100
MARK = 0x40030000
LSI_HZ, HSE_HZ = 41000, 8_000_000


def rom_with_crc(target):
    """Any data, with the last four bytes chosen to give the wanted CRC."""
    body = bytes(i * 7 & 0xFF for i in range(0x7CC))
    raw = [0] * 256
    for i in range(256):
        c = i
        for _ in range(8):
            c = c >> 1 ^ (0xEDB88320 if c & 1 else 0)
        raw[i] = c
    state = target ^ 0xFFFFFFFF
    for _ in range(4):
        i = next(k for k in range(256) if raw[k] >> 24 == state >> 24)
        state = ((state ^ raw[i]) << 8 | i) & 0xFFFFFFFF
    start = zlib.crc32(body) ^ 0xFFFFFFFF
    rom = body + struct.pack("<I", state ^ start)
    assert zlib.crc32(rom) == target
    return rom.ljust(0x800, b"\0")


class Reset(Exception):
    pass


class Chip:
    """behave(mhz, test) returns None, 'hang', 'fault', 'corrupt', 'timer' or
    'misread' (one erased value is read wrongly at the high clock)."""

    def __init__(self, behave, is_mh2103a=False, pll_factor=None, real_wait_states=2,
                 image=SWEEP, has_adc=True):
        self.has_adc, self.image = has_adc, image
        self.behave, self.pll_factor = behave, pll_factor
        self.is_mh2103a = is_mh2103a
        self.real_wait_states = 0 if is_mh2103a else real_wait_states
        self.uart, self.seconds, self.cycles, self.flags = "", 0.0, 0, 1 << 27
        self.bdcr, self.regs, self.rom_calls = 0, {}, 0
        uc = self.uc = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        uc.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M3)
        for base, size in ((FLASH, 0x10000), (RAM, 0x5000), (X_ROM, 0x3000),
                           (0x40000000, 0x40000), (0xE0000000, 0x10000)):
            uc.mem_map(base, size)
        uc.mem_write(FLASH, image.ljust(0x10000, b"\xFF"))
        uc.mem_write(RAM, b"\xA5" * 0x5000)
        uc.mem_write(ROM, rom_with_crc(0xF95C9F8B if is_mh2103a else 0x12345678))
        # The clock routine: store its three arguments, then return.
        uc.mem_write(X_ROM + 0x14, struct.pack("<I", CLOCK_ROUTINE | 1))
        uc.mem_write(CLOCK_ROUTINE, struct.pack(
            "<HHHHHHH", 0x4B02, 0x6018, 0x6059, 0x609A, 0x4770, 0xBF00, 0) +
            struct.pack("<I", MARK)[0:0])
        uc.mem_write(CLOCK_ROUTINE + 12, struct.pack("<I", MARK))
        uc.hook_add(UC_HOOK_MEM_READ, self.read, begin=0x40000000, end=0xE000FFFF)
        uc.hook_add(UC_HOOK_MEM_WRITE, self.write, begin=0x40000000, end=0xE000FFFF)

    def hz(self):
        cfgr = self.regs.get(0x40021004, 0)
        if cfgr & 3 == 0:
            return 8_000_000
        if cfgr & 3 == 1:
            return HSE_HZ
        field = cfgr >> 18 & 15
        n = field + 17 if self.is_mh2103a and cfgr >> 27 & 1 else min(field + 2, 16)
        return HSE_HZ * (self.pll_factor(n) if self.pll_factor else n)

    def tick(self, seconds):
        self.seconds += seconds
        self.cycles += round(seconds * self.hz())

    def fail_if_due(self):
        """Called while a test is running at PLL speed."""
        if self.regs.get(0x40021004, 0) & 3 != 2:
            return
        pc = self.uc.reg_read(UC_ARM_REG_PC)
        test = "timers" if self.is_timer_test() else (
            "ram" if pc >= RAM else
            "flash3" if self.wait_states() == 3 else "flash")
        self.problem = self.behave(self.hz() / 1e6, test)
        if self.problem in ("hang", "fault"):
            raise Reset(self.problem)
        if self.problem == "corrupt":
            # One wrong bit in the input data of CoreMark: 0x67 instead of 0x66.
            for address in SEEDS[self.image]:
                self.uc.mem_write(address, struct.pack("<I", 0x67))
        if self.problem == "misread":
            self.uc.mem_write(FLASH + 0xF000, b"\xFF\xFE")

    def read(self, uc, access, address, size, value, _):
        value = self.regs.get(address, 0)
        if address == 0x40021000:
            value |= value << 1 & 0x02020002
        elif address == 0x40021004:
            value = value & ~0xC | (value & 3) << 2
        elif address == 0x40021020:
            value = self.bdcr
        elif address == 0x40021024:
            value = value & 0xFFFFFF | self.flags | (value & 1) << 1
        elif address == 0x40013800:
            value = 0xC0
        elif address == 0x40012400:
            value = 2 if self.has_adc else 0
        elif address == 0x40012408:
            value &= ~0xC
        elif address == 0x4001244C:
            # At 3.3 V: 1.2 V reference, and a sensor that gets 1 degree
            # warmer every 10 s, starting at 25 degrees.
            volts = 1.2 if self.regs[0x40012434] == 17 else \
                1.43 - 0.0043 * self.seconds / 10
            value = round(volts / 3.3 * 4095)
        elif address == 0x40002804:
            value |= 0x28
        elif address in (0x40002818, 0x4000281C):
            self.tick(2e-3 if self.is_timer_test() else 20e-6)
            count = int(self.seconds * LSI_HZ / 2)
            value = count >> 16 if address == 0x40002818 else count & 0xFFFF
        elif address == 0xE0001004:
            self.tick(self.step)
            self.fail_if_due()
            value = self.cycles & 0xFFFFFFFF
        elif address in (0x40012C24, 0x40000024):
            problem = getattr(self, "problem", None)
            self.timer_reads = getattr(self, "timer_reads", 0) + 1
            if problem == "pause" and self.timer_reads % 500 == 0:
                # Code is loaded from slow flash just before the timer is read.
                self.tick(206 / self.hz())
            count = self.cycles
            if problem == "timer":
                count -= self.cycles // 1000
            if problem == "half" and address == 0x40000024:
                count //= 2
            value = count & 0xFFFF
        uc.mem_write(address, struct.pack("<I", value & 0xFFFFFFFF))

    # Fast delays while idling, longer steps while CoreMark is running.
    @property
    def step(self):
        cfgr = self.regs.get(0x40021004, 0)
        if cfgr & 3 == 0:
            return 1e-3
        if self.is_timer_test():
            return 10 / self.hz()
        return 0.4 * (1 + 0.2 * self.wait_states())

    def wait_states(self):
        """The wait states in effect. Reserved settings may be ignored."""
        return min(self.regs.get(0x40022000, 0) & 7, self.real_wait_states)

    def is_timer_test(self):
        """Only the timer test starts TIM1."""
        return self.regs.get(0x40012C00, 0) & 1 == 1

    def write(self, uc, access, address, size, value, _):
        value &= 0xFFFFFFFF
        self.regs[address] = value
        if address == 0x40013804:
            self.uart += chr(value & 0xFF)
        elif address == 0x40021020:
            self.bdcr = 0 if value >> 16 & 1 else value
        elif address == 0x40021024 and value >> 24 & 1:
            self.flags = 0
        elif address == MARK + 4:
            assert self.is_mh2103a, "clock routine called on another chip"
            keys = self.regs.get(0x400210F0), self.regs.get(0x40016C00)
            assert keys == (1, 0xD9A25E3A), "clock routine called while locked"
            self.rom_calls += 1
            self.regs[0x40021004] = self.regs.get(0x40021004, 0) & ~0x083C0000 | value
        elif address == 0xE000ED0C and value == 0x05FA0004:
            assert not self.regs.get(0xE000EDFC, 0) & 1, "CPU stops at reset"
            self.request = "software"
            uc.emu_stop()

    def reset(self, reason):
        # The backup register and the debug settings survive a reset.
        kept = (0x40006C04, 0xE000EDFC)
        self.regs = {a: v for a, v in self.regs.items() if a in kept}
        if getattr(self, "problem", None) == "misread":
            self.uc.mem_write(FLASH + 0xF000, b"\xFF\xFF")
        self.problem, self.request = None, None
        self.flags |= {"software": 1 << 28, "hang": 1 << 29,
                       "pin": 1 << 26, "power": 1 << 27}[reason]

    def boot(self):
        """Runs until the next reset and returns its reason, or 'finished'."""
        self.request, self.failure = None, None
        uc = self.uc
        sp, pc = struct.unpack("<II", uc.mem_read(FLASH, 8))
        fault = struct.unpack("<I", uc.mem_read(FLASH + 12, 4))[0]
        uc.reg_write(UC_ARM_REG_SP, sp)
        while True:
            try:
                while True:
                    uc.emu_start(pc | 1, 0, count=20_000_000)
                    pc = uc.reg_read(UC_ARM_REG_PC)
                    if self.request or "SWEEP FINISHED" in self.uart or \
                            "Press reset" in self.uart or \
                            "Power off and on" in self.uart:
                        return self.request or "finished"
            except Reset as reset:
                uc.emu_stop()
                if str(reset) == "hang":
                    return "hang"
                pc = fault

    def run(self, max_boots=400):
        for _ in range(max_boots):
            reason = self.boot()
            if reason == "finished":
                return self.uart
            self.reset(reason)
        raise AssertionError("sweep did not end")


def limits(flash, ram, timers, kind="hang", flash3=0):
    limit = {"flash": flash, "ram": ram, "timers": timers, "flash3": flash3}
    return lambda mhz, test: kind if mhz > limit[test] else None


def summary(uart):
    """The last complete report."""
    text = uart[:uart.rindex("SWEEP FINISHED")]
    return text[text.rindex("== bluepill-speed =="):]


def check(name, text, *expected):
    """Compares, and prints the report with -v."""
    missing = [e for e in expected if e not in text]
    print("FAIL" if missing else "ok  ", name, flush=True)
    if missing:
        print("missing:", missing, "\n" + text)
        sys.exit(1)
    if "-v" in sys.argv:
        print(text)


def long_run(chip, reports):
    """Runs until this many further reports are complete; returns the last."""
    end = "STATUS: "
    target = chip.uart.count(end) + reports
    while chip.uart.count(end) < target:
        chip.reset(chip.boot())
    text = chip.uart
    return text[text.rindex("== bluepill-longrun =="):]


class FlashChip(Chip):
    """Adds a flash controller. problem(mhz, event) may return a fault:
    'hang', 'bit' (one wrong bit written), 'lost' (nothing is written)."""

    AREA = FLASH + 0xF000

    def __init__(self, problem=lambda mhz, event: None, erase_size=1024, read_limit=999,
                 **kwargs):
        super().__init__(lambda mhz, test: None, image=FLASHTEST, **kwargs)
        self.trouble, self.erase_size = problem, erase_size
        self.locked, self.erases, self.flip = 2, {}, None
        # Above this clock in MHz, some reads fail with 2 wait states.
        self.read_limit, self.reads, self.no_crystal = read_limit, 0, False
        self.uc.mem_map(FLASH + 0x10000, 0x10000)
        self.uc.mem_write(FLASH + len(FLASHTEST), b"\xFF" * (0x20000 - len(FLASHTEST)))
        self.uc.mem_write(0x1FFFF7E0, struct.pack("<H", 128))
        self.regs[0x40022010] = 0x80
        if read_limit < 999:
            self.uc.hook_add(UC_HOOK_MEM_READ, self.read_data, begin=self.AREA,
                             end=self.AREA + 0xFFF)
        self.uc.hook_add(UC_HOOK_MEM_WRITE, self.program, begin=FLASH,
                         end=FLASH + 0x1FFFF)

    def fail_if_due(self):
        pass

    @property
    def step(self):
        return 1e-3 if self.hz() == HSE_HZ else 1e-6

    def due(self, event):
        found = self.trouble(self.hz() / 1e6, event)
        if found == "hang":
            raise Reset("hang")
        return found

    def read_data(self, uc, access, address, size, value, _):
        """Every 500th read returns one wrong bit; the flash stays right."""
        if self.flip:
            uc.mem_write(*self.flip)
            self.flip = None
        self.reads += 1
        if self.reads % 500 == 0 and self.hz() > self.read_limit * 1e6 and \
                self.regs[0x40022000] & 7 == 2:
            right = bytes(uc.mem_read(address, 2))
            self.flip = address, right
            uc.mem_write(address, bytes([right[0] ^ 1, right[1]]))

    def program(self, uc, access, address, size, value, _):
        assert self.regs[0x40022010] & 0x81 == 1, "write while locked"
        assert size == 2 and address >= self.AREA, hex(address)
        assert uc.mem_read(address, 2) == b"\xFF\xFF", "not erased"
        self.tick(52e-6)
        found = self.due("write")
        if found:
            # Applied when the firmware reads the status register.
            wrong = 0xFFFF if found == "lost" else value ^ 0x10
            self.flip = address, struct.pack("<H", wrong & 0xFFFF)

    def read(self, uc, access, address, size, value, _):
        if address == 0x4002200C and self.flip:
            uc.mem_write(*self.flip)
            self.flip = None
        if address == 0x4000281C and self.hz() > HSE_HZ:
            self.tick(20e-3)
        super().read(uc, access, address, size, value, _)
        if address == 0x40021000 and self.no_crystal:
            uc.mem_write(address, struct.pack("<I", self.regs.get(address, 0) & ~0x2020000))

    def write(self, uc, access, address, size, value, _):
        old = self.regs.get(0x40022010, 0)
        super().write(uc, access, address, size, value, _)
        if address == 0x4002200C:
            self.regs[address] = 0
        if address == 0x40022004:
            self.locked -= value & 0xFFFFFFFF == (0x45670123, 0xCDEF89AB)[2 - self.locked]
            if not self.locked:
                self.regs[0x40022010] = 0
        elif address == 0x40022010 and value & 0x40:
            assert not old & 0x80, "erase while locked"
            self.regs[address] = value & ~0x40
            page = self.regs[0x40022014] & -1024
            assert self.AREA <= page < FLASH + 0x10000, hex(page)
            self.erases[page] = self.erases.get(page, 0) + 1
            self.tick(20e-3)
            self.due("erase")
            start = page & -self.erase_size
            uc.mem_write(start, b"\xFF" * self.erase_size)

    def reset(self, reason):
        super().reset(reason)
        self.locked, self.regs[0x40022010] = 2, 0x80

    def run(self):
        """Runs until the result is shown; returns the last report."""
        first = len(self.uart)
        while True:
            reason = self.boot()
            if reason == "finished":
                # The report repeats: the last copy may be incomplete.
                text = self.uart[first:self.uart.rindex("Power off and on")]
                return text[text.rindex("== bluepill-flash"):]
            self.reset(reason)

    def boot(self):
        self.uart = self.uart.replace("Power off and on", "Power off/on")
        return super().boot()


def test_flash():
    chip = FlashChip(is_mh2103a=True)
    check("flash test, everything passes", chip.run(), "PASSED",
          "none (normal in the first run)", "  72 MHz 0WS  OK", " 256 MHz 0WS  OK",
          "flash       128 KiB", "20.0 ms", "52.0 us")
    assert set(chip.erases.values()) == {4, 8}, chip.erases
    chip.uc.mem_write(RAM, b"\x5A" * 0x5000)
    chip.reset("power")
    check("flash test, data after a power cycle", chip.run(), "PASSED",
          "intact, written at 256 MHz 0WS")
    chip.uc.mem_write(RAM, b"\x5A" * 0x5000)
    chip.uc.mem_write(chip.AREA + 100, b"\0\0\0\0")
    chip.reset("power")
    check("flash test, old data damaged", chip.run(), "FAILED",
          "2 WRONG VALUES")

    chip = FlashChip()
    text = chip.run()
    check("flash test, standard chip", text, "PASSED", " 104 MHz 2WS  OK",
          " 120 MHz 3WS  OK")
    assert "200 MHz" not in text and chip.rom_calls == 0
    check("flash test, erases 4 KiB at once", FlashChip(
        is_mh2103a=True, erase_size=4096).run(), "FAILED",
        " 256 MHz 0WS  WRONG RESULT      0      0   1536      0      0")
    check("flash test, hang while erasing", FlashChip(
        lambda mhz, event: "hang" if mhz > 220 and event == "erase" else None,
        is_mh2103a=True).run(), "FAILED", " 200 MHz 0WS  OK", " 256 MHz 0WS  HANG",
        "during: erase")
    chip = FlashChip(is_mh2103a=True)
    reads = [0]

    def hang_while_reading(uc, access, address, *rest):
        reads[0] += address == 0x4000281C and chip.hz() > 250e6
        if reads[0] == 5:
            reads[0] += 1
            raise Reset("hang")

    chip.uc.hook_add(UC_HOOK_MEM_READ, hang_while_reading, begin=0x4000281C,
                     end=0x4000281C)
    check("flash test, hang while reading", chip.run(), "FAILED",
          " 200 MHz 0WS  OK", " 256 MHz 0WS  HANG", "during: read")
    assert "LOG LOST" not in chip.uart
    count = [0]

    def one_bit(mhz, event):
        count[0] += mhz == 200 and event == "write"
        return "bit" if count[0] == 700 and mhz == 200 else None

    check("flash test, one wrong bit", FlashChip(one_bit, is_mh2103a=True).run(),
          "FAILED", " 200 MHz 0WS  WRONG RESULT      0      1", " 256 MHz 0WS  OK")
    check("flash test, wrong clock", FlashChip(
        is_mh2103a=True, pll_factor=lambda n: min(n, 16)).run(), "FAILED",
        " 104 MHz 0WS  OK", " 256 MHz 0WS  WRONG CLOCK")

    text = FlashChip(read_limit=100).run()
    check("flash test, reads fail with 2 wait states", text, "FAILED",
          "  96 MHz 2WS  OK", " 104 MHz 2WS  WRONG RESULT", " 104 MHz 3WS  OK",
          " 120 MHz 3WS  OK", "reads wrong, first at 0x0800F")
    chip = FlashChip()
    chip.no_crystal = True
    check("flash test, no crystal", chip.run(), "FAILED",
          "NO CLOCK      the crystal did not start")

    chip = FlashChip(is_mh2103a=True)
    changed = []

    def damage(mhz, event):
        """Destroys a byte far away from the test area."""
        if mhz > 250 and not changed:
            changed.append(1)
            chip.uc.mem_write(FLASH + 0x18000, b"\0")

    chip.trouble = damage
    check("flash test, damage outside the area", chip.run(), "FAILED",
          " 200 MHz 0WS  OK", " 256 MHz 0WS  WRONG RESULT")


def test_long_run():
    chip = Chip(lambda mhz, test: None, is_mh2103a=True,
                image=LONGRUN)
    check("long run, no errors", long_run(chip, 12), "clock       256 MHz",
          "started by power-on", "rounds 11", "STATUS: NO ERRORS",
          "at start 25.", "max 7", "min 25.",
          "flash       passed      11   errors     0")

    chip = Chip(lambda mhz, test: "misread", is_mh2103a=True, image=LONGRUN)
    check("long run, erased flash read wrongly", long_run(chip, 3),
          "flash       passed       2   errors     0",
          "flash read  passed       0   errors     2",
          "50 x 64 KiB, wrong: 50 checksums, 50 counts of", "STATUS: ERRORS")
    assert "TOO LITTLE" not in chip.uart

    chip = Chip(lambda mhz, test: None, is_mh2103a=True, image=LONGRUN)
    chip.uc.mem_write(FLASH + len(LONGRUN), b"\0" * (0x10000 - len(LONGRUN)))
    # The third start is the first read test, after the reference and CoreMark.
    clean_boot, boots = chip.boot, [0]

    def hang_once():
        boots[0] += 1
        chip.behave = lambda mhz, test: "hang" if boots[0] == 3 else None
        return clean_boot()

    chip.boot = hang_once
    check("long run, hang while reading, no erased flash", long_run(chip, 4),
          "flash read  passed       2   errors     1", "flash read HANG",
          "TOO LITTLE ERASED FLASH", "started by power-on", "STATUS: ERRORS")

    chip = Chip(lambda mhz, test: "pause" if test == "timers" else None,
                is_mh2103a=True, image=LONGRUN)
    check("long run, CPU pauses are no timer errors", long_run(chip, 4),
          "TIM1 x1.000 (+0..+0)  TIM2 x1.000 (+0..+0)", "longest 216 cycles",
          "supply      now 33", "STATUS: NO ERRORS")

    # Trouble at certain times.
    done = set()

    def trouble(mhz, test):
        for start, wanted, kind in ((100, "flash", "hang"), (200, "ram", "fault"),
                                    (300, "timers", "hang")):
            if chip.seconds > start and test == wanted and start not in done:
                done.add(start)
                return kind
        return "corrupt" if test == "ram" and chip.seconds > 550 else None

    chip = Chip(trouble, is_mh2103a=True, image=LONGRUN)
    text = long_run(chip, 17)
    check("long run with errors", text, "flash      HANG", "RAM        FAULT",
          "timers     HANG", "RAM        WRONG RESULT at 8", "first error",
          "STATUS: ERRORS", "flash       passed      15   errors     1")
    # The button is pressed during a test: put the marker into that state.
    chip.uc.mem_write(RAM, struct.pack("<I", 0x20221166))
    chip.reset("pin")
    chip.boot()
    check("long run, reset button", chip.uart[-700:], "last run      0 d 00:11:",
          "started by reset", "STATUS: NO ERRORS")
    long_run(chip, 1)
    # A crash that also destroys the log must not look like a clean run.
    chip.uc.mem_write(RAM, b"\x5A" * 0x5000)
    chip.reset("hang")
    check("long run, log lost in a crash", long_run(chip, 2),
          "started by CRASH, LOG LOST", "STATUS: ERRORS")

    chip = Chip(lambda mhz, test: None, image=LONGRUN, has_adc=False)
    check("long run on a standard chip", long_run(chip, 2),
          "clock       72 MHz", "chip temp   not available", "STATUS: NO ERRORS")


if __name__ == "__main__":
    test_flash()
    if "--flash" in sys.argv:
        sys.exit()
    test_long_run()
    chip = Chip(limits(96, 112, 80))
    check("standard chip, hangs", summary(chip.run()), "up to x16",
          "up to  96 MHz: flash", "up to 112 MHz: RAM", "up to  80 MHz: timers",
          " 104 MHz  flash      HANG", " 120 MHz  RAM        HANG",
          "2 wait states  +40.0 % time", "3 wait states  +40.0 % time")
    assert "3WS" not in chip.uart, "no test with an ignored setting"
    chip = Chip(limits(104, 120, 120, flash3=120), real_wait_states=7)
    check("standard chip with 3 wait states", summary(chip.run()),
          "3 wait states  +60.0 % time, reads back as 3 (reserved)",
          "7 wait states  +140.0 % time", "up to 104 MHz: flash",
          "up to 120 MHz: flash 3WS", " 128 MHz  flash 3WS  HANG",
          " 112 MHz  timers     OK")
    chip = Chip(limits(96, 96, 96, "fault"))
    check("standard chip, faults", summary(chip.run()), " 104 MHz  RAM        FAULT",
          " 104 MHz  timers     FAULT")
    chip = Chip(limits(256, 256, 256), is_mh2103a=True)
    check("MH2103A family, everything passes", summary(chip.run()), "up to x32",
          "up to 256 MHz: flash", "up to 256 MHz: RAM", "up to 256 MHz: timers",
          " 256 MHz  RAM        OK           measured 25")
    assert chip.rom_calls == 75, chip.rom_calls
    chip = Chip(limits(200, 248, 256, "corrupt"), is_mh2103a=True)
    check("MH2103A family, calculation errors", summary(chip.run()),
          "up to 200 MHz: flash", "up to 248 MHz: RAM",
          " 208 MHz  flash      WRONG RESULT")
    chip = Chip(limits(256, 256, 144, "timer"), is_mh2103a=True)
    check("MH2103A family, timers lose counts", summary(chip.run()),
          "up to 144 MHz: timers", " 152 MHz  timers     TIMER ERROR",
          " 256 MHz  timers     TIMER ERROR")
    chip = Chip(limits(256, 256, 0, "half"), is_mh2103a=True)
    check("MH2103A family, TIM2 at half speed", summary(chip.run()),
          "up to 256 MHz: timers", "TIM1 x1.000 (+0..+0)  TIM2 x0.500 (+0..+0)")
    chip = Chip(limits(96, 96, 96))
    # A debug probe has left its "stop at reset" setting.
    chip.regs[0xE000EDFC] = 1
    chip.uc.mem_write(0xE000EDFC, struct.pack("<I", 1))
    destroyed = []

    def destroy(first, length):
        """Crashes once at 104 MHz and overwrites part of the RAM."""
        def behave(mhz, test):
            if mhz > 100 and not destroyed:
                destroyed.append(test)
                chip.uc.mem_write(RAM + first, b"\x5A" * length)
                return "hang"
            return None
        return behave

    chip.behave = destroy(4, 64)
    check("one copy of the log destroyed", summary(chip.run()),
          "started by  power-on", " 104 MHz  flash      HANG", " 128 MHz  timers     OK")
    destroyed.clear()
    chip = Chip(None)
    chip.behave = destroy(4, 0x1000)
    check("both copies of the log destroyed", chip.run(),
          "LOG LOST in a crash at 104 MHz, flash")
    chip = Chip(limits(999, 999, 999), pll_factor=lambda n: min(n, 12))
    check("PLL ignores high multipliers", summary(chip.run()),
          "up to  96 MHz: flash", " 104 MHz  flash      WRONG CLOCK  measured  9")

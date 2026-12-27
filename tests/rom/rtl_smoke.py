"""RTL8710C UART smoke tests with RTL8720CF ROM and synthetic peripherals.

python3 tests/rom/rtl_smoke.py build/all /path/to/roms

The optional --rom-only checks isolate SPIC startup from the packaged stubs.
ROM functions are executed directly. Timer, loader state, MMIO and mapped flash
are synthetic. No product eFuse, OTP, or flash write requests.
"""
import argparse
from collections import deque
import gzip
import hashlib
from pathlib import Path
import zlib

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_HOOK_MEM_INVALID
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_LR

from legacy_smoke import FLASH, ID, LENGTH, OFFSET, frame, pack

UART = 0x40040400
SPIC = 0x40020000
LOAD = 0x10001000
ROM_HASH = '7df77783775c8cff69fb608b89f5110032b4f5ecf15cb8602f30f5ce02f9545e'


def run(image, rom, absent):
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)

    def put(a, x):
        cpu.mem_write(a, pack(x))

    def get(a):
        return int.from_bytes(cpu.mem_read(a, 4), 'little')

    cpu.mem_map(0, len(rom), UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(0, rom)
    cpu.mem_map(0x10000000, 0x40000)
    cpu.mem_map(0xe000e000, 0x1000)
    cpu.mem_map(0x50070000, 0x1000)
    cpu.mem_map(0x40000000, 0x100000)
    if not absent:
        cpu.mem_map(0x98000000, len(FLASH), UC_PROT_READ)
        cpu.mem_write(0x98000000, FLASH)
    put(0xe000ed08, 0x10000c00)  # Relocated VTOR.
    put(0x100000cc, 0x10000a00)  # UART adapter table storage.
    cpu.reg_write(UC_ARM_REG_SP, 0x1003fa00)
    put(SPIC + 0x28, 6)
    # Timer descriptor consumed by ROM delay_us, with virtual counter MMIO.
    put(0x1003fd08, 0x10000800)
    put(0x10000804, 0x40090000)
    put(0x10000808, 0x10000900)
    put(0x1000080c, 1)
    put(UART + 0x50, 1)

    incoming = deque()
    expected = bytearray()
    output = bytearray()
    commands = []

    def send(op, body=b'', reply=b'', status=0):
        incoming.extend(frame(op, body))
        expected.extend(frame(op, reply, status))

    send(0)
    send(0x90, reply=pack(0) if absent else ID + b'\0')
    region = pack(OFFSET) + pack(LENGTH)
    if absent:
        send(3, region, status=2)
    else:
        data = FLASH[OFFSET:OFFSET + LENGTH]
        send(3, region, data[:1024])
        expected.extend(frame(3, data[1024:], 0))
        send(0x8f, region, pack(zlib.crc32(data)))
    send(0)

    def read(m, access, addr, n, value, ctx):
        if addr == 0x40090008:
            put(addr, 0)
            put(addr + 4, get(addr + 4) + 500)
        elif addr == SPIC + 0x60:
            assert commands[-1] == 0x9f and get(SPIC + 4) & 0xfff == 3
            put(addr, 0xffffffff if absent else int.from_bytes(ID, 'little'))
        elif addr == UART and not get(UART + 12) & 128:
            put(addr, incoming.popleft())

    def write(m, access, addr, n, value, ctx):
        if addr == SPIC + 0x60:
            commands.append(value & 255)
        elif addr == UART and not get(UART + 12) & 128:
            assert value & 255 == expected[len(output)], (len(output), value, expected[len(output)])
            output.append(value & 255)
            if output == expected:
                cpu.emu_stop()

    def invalid(m, access, addr, n, value, ctx):
        print(f"PC {m.reg_read(UC_ARM_REG_PC):#x} invalid memory access at {addr:#x}")
        return False

    cpu.hook_add(UC_HOOK_MEM_INVALID, invalid)
    for event, fn in ((UC_HOOK_MEM_READ, read), (UC_HOOK_MEM_WRITE, write)):
        cpu.hook_add(event, fn, begin=0x40000000, end=0x400fffff)

    if image is None:
        adapter = 0x10028000
        cpu.reg_write(UC_ARM_REG_R0, adapter)
        cpu.reg_write(UC_ARM_REG_LR, LOAD | 1)
        cpu.emu_start(get(0x5f1a0 + 16), LOAD, count=1000000)
        assert cpu.reg_read(UC_ARM_REG_PC) == LOAD
        assert cpu.reg_read(UC_ARM_REG_R0) == (5 if absent else 0)
        if not absent:
            assert get(adapter + 12) == SPIC and get(adapter + 0x58)
            assert cpu.mem_read(adapter + 0x95, 3) == ID
    else:
        cpu.mem_write(LOAD, image)
        cpu.emu_start(LOAD | 1, 0xffffffff, count=10000000)
        assert output == expected and not incoming, (hex(cpu.reg_read(UC_ARM_REG_PC)), len(output))
    assert commands.count(0x9f) == (6 if absent else 1), commands


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifacts', type=Path)
    parser.add_argument('roms', type=Path)
    parser.add_argument('--rom-only', action='store_true')
    args = parser.parse_args()
    rom = (args.roms / 'RTL8720CF.bin').read_bytes()
    assert hashlib.sha256(rom).hexdigest() == ROM_HASH
    for variant in ([None] if args.rom_only else ['', 'minimal']):
        image = None
        if variant is not None:
            image = gzip.decompress((args.artifacts / variant / 'RTL8710C_Stub.bin').read_bytes())
        for absent in (False, True):
            run(image, rom, absent)
        print('RTL8710C', 'ROM only' if image is None else variant or 'full', 'present and absent passed')

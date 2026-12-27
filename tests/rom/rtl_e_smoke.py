"""Boot RTL8720E and RTL8721DA CI images with synthetic ROM calls and UART.

    python3 tests/rom/rtl_e_smoke.py build/all

This checks the start table, stack, clock setup path, ID, upload, CRC and
digest dispatch. PLL readiness, ROM and peripheral timing are modeled.
"""
import argparse
from collections import deque
import gzip
import hashlib
from pathlib import Path
import re
import struct
import zlib

from unicorn import UC_ERR_INSN_INVALID, UcError, Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0
from legacy_smoke import ID, FLASH, OFFSET, LENGTH, frame, pack

LOAD, TOP, ARRAY = 0x3000a020, 0x3007ff00, 0x08000000


def run(chip, image):
    is_e = chip == 'RTL8720E'
    uart = 0x41014000 if is_e else 0x4100f000
    rd_id = 81 if is_e else 65
    table = struct.unpack_from('<6I', image)
    entry = table[0]
    assert entry & 1 and LOAD < entry < LOAD + len(image) and len(set(table)) == 1
    linker = (Path(__file__).resolve().parents[2] / 'platforms' / chip / 'stub.ld').read_text()
    rom = {int(v, 16) & ~1: k for k, v in re.findall(r'\b(\w+)\s*=\s*(0x[12]\w{4});', linker)}
    cpu = Uc(UC_ARCH_ARM, UC_MODE_MCLASS | UC_MODE_THUMB)
    cpu.mem_map(0x3000a000, 0x76000)
    cpu.mem_write(LOAD, b'\xa5' * (TOP - LOAD))
    cpu.mem_write(LOAD, image)
    cpu.mem_map(0x20000000, 0x10000)
    cpu.mem_map(0x41000000, 0x20000)
    cpu.mem_map(0xe000e000, 0x1000)
    cpu.mem_write(0x41008474, pack(1))
    cpu.mem_map(ARRAY, len(FLASH), UC_PROT_READ)
    cpu.mem_write(ARRAY, FLASH)
    cpu.mem_map(0x10000, 0x20000, UC_PROT_READ | UC_PROT_EXEC)
    for target in rom:
        cpu.mem_write(target, b'\x70\x47')  # bx lr
    received, expected, output = deque(), bytearray(), bytearray()
    message = bytearray()
    calls = []
    baud = []

    def send(op, arg=b'', payload=b'', status=0):
        received.extend(frame(op, arg))
        expected.extend(frame(op, payload, status))

    send(0)
    send(0x90, payload=ID + b'\0')
    buf = FLASH[OFFSET:OFFSET + LENGTH]
    region = pack(OFFSET) + pack(LENGTH)
    send(3, region, buf[:1024])
    expected.extend(frame(3, buf[1024:], 0))
    send(0x8f, region, pack(zlib.crc32(buf)))
    send(9, region, hashlib.sha256(buf).digest())
    for _ in range(3):
        send(9, region, status=1)
    send(9, region, hashlib.sha256(buf).digest())
    send(7, pack(921600))
    send(0)

    def stub(m, addr, n, ctx):
        name = rom[addr]
        calls.append(name)
        a, b, c = (m.reg_read(UC_ARM_REG_R0 + i) for i in range(3))
        ret = 0
        if name == 'memset':
            assert LOAD <= a <= TOP - c
            m.mem_write(a, bytes([b & 255]) * c)
            ret = a
        elif name == 'memcpy':
            assert LOAD <= a <= TOP - c
            m.mem_write(a, bytes(m.mem_read(b, c)))
            ret = a
        elif name in ('CPU_ClkGet', 'XTAL_ClkGet', 'PLL_ClkGet'):
            ret = {'CPU_ClkGet': 310000000, 'XTAL_ClkGet': 40000000, 'PLL_ClkGet': 620000000}[name]
        elif name == 'FLASH_StructInit':
            assert a == 0x20004014
            m.mem_write(a + rd_id, b'\x9f')
        elif name == 'FLASH_RxCmd':
            assert (a, b) == (0x9f, 3), (a, b)
            m.mem_write(c, ID)
        elif name == 'LOGUART_SetBaud':
            assert a == uart
            baud.append(b)
        elif name == 'rtl_crypto_sha2_init':
            message.clear()
        elif name == 'rtl_crypto_sha2_update':
            assert ARRAY <= a <= ARRAY + len(FLASH) - b
            message.extend(m.mem_read(a, b))
        elif name == 'rtl_crypto_sha2_final':
            m.mem_write(a, hashlib.sha256(message).digest())
        else:
            assert name in ('RCC_PeriphClockSource_PSRAM', 'RCC_PeriphClockCmd', 'RCC_PeriphClockSource_SPIC', 'CRYPTO_SHA_Init',
                            'DelayUs', 'DelayClkUpdate', 'DiagPrintf', 'FLASH_DeepPowerDown', 'SYSCFG_OTP_SPICAddr4ByteEn'), name
        if name.startswith('rtl_crypto_sha2_'):
            failure = {'rtl_crypto_sha2_init': 2, 'rtl_crypto_sha2_update': 3,
                       'rtl_crypto_sha2_final': 4}
            if calls.count('rtl_crypto_sha2_init') == failure[name]:
                ret = 0xffffffff
        m.reg_write(UC_ARM_REG_R0, ret)

    def read(m, access, addr, width, value, ctx):
        if addr == uart + 0x14:
            m.mem_write(addr, pack(0x40 | bool(received)))
        elif addr == uart + 0x24:
            m.mem_write(addr, pack(received.popleft()))

    def write(m, access, addr, width, value, ctx):
        assert (value & 255) == expected[len(output)], (len(output), value, expected[len(output)])
        output.append(value & 255)
        if output == expected:
            m.emu_stop()

    cpu.hook_add(UC_HOOK_CODE, stub, begin=0x10000, end=0x2ffff)
    cpu.hook_add(UC_HOOK_MEM_READ, read, begin=uart, end=uart + 0xff)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write, begin=uart + 0x5c, end=uart + 0x5c)
    # Do not inherit a usable stack. The stub must establish its own.
    cpu.reg_write(UC_ARM_REG_SP, 0)
    # Unicorn 2.1.4 lacks Arm v8.1-M low overhead loops. Interpret only
    # the two encodings emitted here. No register flags change on DLS or LE.
    for _ in range(20000):
        try:
            cpu.emu_start(entry, 0xffffffff, count=20000000)
            break
        except UcError as exc:
            if exc.errno != UC_ERR_INSN_INVALID:
                raise
            pc = cpu.reg_read(UC_ARM_REG_PC)
            first, last = struct.unpack('<HH', cpu.mem_read(pc, 4))
            entry = pc + 5
            if first & 0xfff0 == 0xf040 and last == 0xe001:  # DLS LR, Rn
                n = first & 15
                assert n <= 12 or n == 14
                value = cpu.reg_read(UC_ARM_REG_R0 + n if n != 14 else UC_ARM_REG_LR)
                cpu.reg_write(UC_ARM_REG_LR, value)
            elif first == 0xf00f and last & 0xf001 == 0xc001:  # LE LR, label
                value = cpu.reg_read(UC_ARM_REG_LR)
                if value > 1:
                    cpu.reg_write(UC_ARM_REG_LR, value - 1)
                    entry -= ((last & 0x7fe) << 1) | ((last >> 10) & 2)
            else:
                raise RuntimeError(f'Unhandled instruction at {pc:#x}: {first:04x} {last:04x}') from exc
    assert expected == output and not received, (hex(cpu.reg_read(UC_ARM_REG_PC)), calls[-5:])
    assert TOP - 16384 <= cpu.reg_read(UC_ARM_REG_SP) < TOP
    assert baud == [115200, 921600] and 'FLASH_RxCmd' in calls


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifacts', type=Path)
    args = parser.parse_args()
    for chip in ('RTL8720E', 'RTL8721DA'):
        for variant in ('', 'minimal'):
            path = args.artifacts / variant / (chip + '_Stub.bin')
            run(chip, gzip.decompress(path.read_bytes()))
            print(chip, variant or 'full', 'boot, upload, CRC and simulated SHA passed')

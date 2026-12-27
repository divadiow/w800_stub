"""Boot packaged RTL8710B and RTL8720D Thumb code with synthetic ROM services.

python3 tests/rom/rtl_bd_smoke.py build/all

The linker script defines a modeled ABI. No physical ROM is executed or
validated. Clock, cache and pin setup have no effects. Calibration succeeds
on the first mode or after four misses, or fails on absent flash. Product data and
UART are synthetic. RTL8710B CRC tests its call arguments and UART result only.
"""
import argparse
import binascii
from collections import deque
import gzip
from pathlib import Path
import re
import struct
import zlib

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_SP, UC_ARM_REG_PC

from legacy_smoke import FLASH, ID, LENGTH, OFFSET, frame, pack

PATTERN = bytes.fromhex('999996963fcc66fc')
ARRAY = 0x08000000
MODES = [(2, 0xeb), (2, 0x6b), (1, 0xbb), (1, 0x3b), (0, 0x03)]
NOOP = {'Cache_Enable', 'Cache_Flush', 'PINMUX_Ctrl', 'CPU_ClkSet', 'DelayUs',
        'RCC_PeriphClockCmd', 'FLASH_CalibrationNewCmd', 'FLASH_ClockDiv'}


def run(chip, image, ld, profile):
    symbols = {k: int(v, 16) for k, v in re.findall(r'(\w+)\s*=\s*(0x[\da-fA-F]+)\s*;', ld)}
    absent = profile == 'absent'
    jedec = b'\xff' * 3 if absent else ID
    b = chip == 'RTL8710B'
    load, top, uart = (0x10002000, 0x1003e000, 0x40003000) if b else (0x82000, 0x8f000, 0x48012000)
    param = symbols['flash_init_para']
    vectors = struct.unpack_from('<5I' if b else '<6I', image)
    entry = vectors[0]
    assert entry & 1 and load < entry < load + len(image) and len(set(vectors)) == 1
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    cpu.mem_map(load - 0x2000, top - load + 0x2000)
    cpu.mem_write(load, b'\xa5' * (top - load))
    cpu.mem_write(load, image)
    cpu.reg_write(UC_ARM_REG_SP, top)
    cpu.mem_map(ARRAY, len(FLASH), UC_PROT_READ)
    cpu.mem_write(ARRAY, b'\xff' * len(FLASH) if absent else FLASH)
    cpu.mem_map(0xe000e000, 0x1000)
    if not b:
        cpu.mem_map(0x48000000, 4096)
        cpu.mem_write(0x480003f0, pack(0x12))
        cpu.mem_map(0x20000, 4096, UC_PROT_READ)
        cpu.mem_write(symbols['SPIC_CALIB_PATTERN'], PATTERN)

    incoming, output, expected = deque(), bytearray(), bytearray()
    modes, bauds = [], []
    ready = {'UART_Readable': False, 'UART_Writable': False}
    called = set()

    def send(op, body=b'', reply=b'', status=0):
        incoming.extend(frame(op, body))
        expected.extend(frame(op, reply, status))

    send(0)
    # Bad checksum then successful resynchronization and baud switch.
    incoming.extend(frame(0)[:-1] + b'\0')
    expected.extend(frame(0, status=5))
    send(0)
    send(7, pack(1), status=1)
    send(7, pack(230400))
    send(0x20, reply=pack(0x43b186d6) if b else pack(0xa8949dba) + pack(3) + pack(2) + pack(7))
    send(0x90, reply=jedec + b'\0')
    region = pack(OFFSET) + pack(LENGTH)
    data = FLASH[OFFSET:OFFSET + LENGTH]
    if absent:
        send(3, region, status=2)
        send(0x8f, region, status=2)
        send(0x92, region, status=2)
    else:
        send(3, region, data[:1024])
        expected.extend(frame(3, data[1024:], 0))
        send(0x8f, region, pack(zlib.crc32(data)))
        # Independent XMODEM receiver. Exercise 1K CRC on direct reads and
        # 128-byte checksum after fallback. Retry first packet and EOT.
        send(0x92, region)
        use_crc = profile == 'direct'
        incoming.append(0x43 if use_crc else 0x15)
        block = 1024 if use_crc else 128
        for number, start in enumerate(range(0, len(data), block), 1):
            payload = data[start:start + block].ljust(block, b'\xff')
            check = (struct.pack('>H', binascii.crc_hqx(payload, 0))
                     if use_crc else bytes([sum(payload) & 255]))
            packet = bytes([2 if use_crc else 1, number, 255 - number]) + payload + check
            if number == 1:
                expected.extend(packet)
                incoming.append(0x15)
            expected.extend(packet)
            incoming.append(6)
        expected.extend([4, 4])
        incoming.extend([0x15, 6])
    send(3, pack(0x200000) + pack(1), status=2)
    send(0)

    def rom(m, addr, size, name):
        called.add(name)
        x, y, z = (m.reg_read(UC_ARM_REG_R0 + i) for i in range(3))
        if name.startswith('UART_'):
            assert x == uart
        if name == 'UART_SetBaud':
            bauds.append(y)
        elif name in ('UART_Writable', 'UART_Readable'):
            # One poll without progress before each ready indication.
            available = name == 'UART_Writable' or bool(incoming)
            m.reg_write(UC_ARM_REG_R0, int(ready[name] and available))
            ready[name] = not ready[name]
        elif name == 'UART_CharGet':
            assert load <= y < top
            m.mem_write(y, bytes([incoming.popleft()]))
        elif name == 'UART_CharPut':
            assert y == expected[len(output)], (chip, len(output), y, expected[len(output)])
            output.append(y)
            if output == expected:
                m.emu_stop()
        elif name in ('memset', 'memcpy'):
            assert load <= x <= top - z
            buf = bytes(m.mem_read(y, z)) if name == 'memcpy' else bytes([y & 255]) * z
            m.mem_write(x, buf)
        elif name == 'memcmp':
            assert z <= len(FLASH)
            lhs, rhs = m.mem_read(x, z), m.mem_read(y, z)
            m.reg_write(UC_ARM_REG_R0, int(lhs != rhs))
        elif name == 'FLASH_StructInit':
            assert x == param
            # FLASH_InitTypeDef read dummy cycles and FLASH_cmd_rd_id.
            m.mem_write(x + (29 if b else 30), bytes([8, 8, 8]))
            m.mem_write(x + (73 if b else 77), b'\x9f')
        elif name == 'FLASH_Init':
            cmd = int.from_bytes(m.mem_read(param + 8, 4), 'little')
            modes.append((x, cmd))
            if profile == 'direct' or (profile == 'fallback' and x == 0):
                m.mem_write(ARRAY, PATTERN)
        elif name == 'FLASH_RxCmd':
            assert x == 0x9f and y == 3 and load <= z <= top - 3
            m.mem_write(z, jedec)
        elif name == 'crc32_get':
            assert (x, y) == (ARRAY + OFFSET, LENGTH)
            m.reg_write(UC_ARM_REG_R0, zlib.crc32(m.mem_read(x, y)))
        elif name == 'SYSCFG_GetChipInfo':
            m.reg_write(UC_ARM_REG_R0, 3)
        elif name == 'SYSCFG_ROMINFO_Get':
            m.reg_write(UC_ARM_REG_R0, 7)
        elif name not in NOOP:
            raise AssertionError(name)

    pages = set()
    for name, ptr in symbols.items():
        if ptr & 1 and ptr < 0x80000:
            page = ptr & ~4095
            if page not in pages:
                cpu.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC)
                cpu.mem_write(page, b'\x00\xde' * 2048)  # UDF unless explicitly mapped.
                pages.add(page)
            cpu.mem_write(ptr - 1, b'\x70\x47')  # bx lr
            cpu.hook_add(UC_HOOK_CODE, rom, name, begin=ptr - 1, end=ptr - 1)
    cpu.emu_start(entry, 0xffffffff, count=25000000)
    assert output == expected and not incoming, (hex(cpu.reg_read(UC_ARM_REG_PC)), len(output))
    assert modes == (MODES[:1] if profile == 'direct' else MODES), modes
    assert bauds == [115200, 230400], bauds
    assert ('crc32_get' in called) == (b and not absent)
    assert {'UART_SetBaud', 'FLASH_RxCmd', 'FLASH_StructInit'} <= called
    return len(output)


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifacts', type=Path)
    parser.add_argument('--platforms', type=Path, default=Path(__file__).resolve().parents[2] / 'platforms')
    parser.add_argument('--chips', nargs='+', choices=['RTL8710B', 'RTL8720D'], default=['RTL8710B', 'RTL8720D'])
    args = parser.parse_args()
    for chip in args.chips:
        ld = (args.platforms / chip / 'stub.ld').read_text()
        for variant in ['', 'minimal']:
            image = gzip.decompress((args.artifacts / variant / (chip + '_Stub.bin')).read_bytes())
            for profile in ('direct', 'fallback', 'absent'):
                count = run(chip, image, ld, profile)
                print(f'{chip} {variant or "full"} {profile} passed, {count} UART bytes (mock ROM)')

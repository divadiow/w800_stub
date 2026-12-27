"""Boot RTL8720E and RTL8721DA CI images with synthetic ROM calls and UART.

    python3 tests/rom/rtl_e_smoke.py build/all

This checks the start table, stack, clock source and divider changes,
ID, upload, CRC and digest dispatch. PLL readiness, ROM and timing are modeled.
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


def run(chip, image, minimal=False, xtal=40_000_000):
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
    sys = 0x4100c000 if is_e else 0x41008000
    pll = sys + 0x440
    select = sys + 0x218
    source = 4 if is_e else 15
    # Exercise a warm handoff too, starting with the PLL already selected.
    warm = xtal == 26_000_000
    if warm:
        cpu.mem_write(select, pack(source))
        cpu.mem_write(pll, pack(0x1000 if is_e else 0xa0001000))
        cpu.mem_write(pll + (16 if is_e else 20), pack(0x1000 if is_e else 0x4018))
    cpu.mem_map(ARRAY, len(FLASH), UC_PROT_READ)
    cpu.mem_write(ARRAY, FLASH)
    cpu.mem_map(0x10000, 0x20000, UC_PROT_READ | UC_PROT_EXEC)
    for target in rom:
        cpu.mem_write(target, b'\x70\x47')  # bx lr
    received, expected, output = deque(), bytearray(), bytearray()
    message = bytearray()
    calls = []
    baud = []
    writes = {}
    delays, recalibrations = [], []
    polls = 0

    def clock_write(m, access, addr, width, value, ctx):
        assert width == 4
        writes.setdefault(addr, []).append(value & 0xffffffff)

    def ready(m, access, addr, width, value, ctx):
        nonlocal polls
        polls += 1
        if polls == 3:
            m.mem_write(addr, pack(1))

    def check_pll(base, target):
        # Independent fixed-point ratio, including the 13-bit fractional field.
        ratio = target * 65536 // xtal
        div = ((ratio >> 16) - 2) << 5
        frac = ((ratio & 8191) << 19) | (((ratio >> 13) & 7) << 16)
        assert writes[base + 4] == [div, div | 0x8000, div]
        assert writes[base + 12] == [frac]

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
        elif name == 'XTAL_ClkGet':
            ret = xtal
        elif name == 'CPU_ClkGet':
            ret = 310_000_000 if writes.get(select, [0])[-1] == source else xtal
        elif name == 'PLL_ClkGet':
            if is_e:
                assert a == calls.count(name) + 1
            ret = 500_000_000 if is_e and a == 3 else 620_000_000
        elif name == 'DelayUs':
            delays.append(a)
        elif name == 'DelayClkUpdate':
            recalibrations.append(a)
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
                            'DiagPrintf', 'FLASH_DeepPowerDown', 'SYSCFG_OTP_SPICAddr4ByteEn'), name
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
    cpu.hook_add(UC_HOOK_MEM_WRITE, clock_write, begin=sys + 0x210, end=sys + 0x224)
    cpu.hook_add(UC_HOOK_MEM_WRITE, clock_write, begin=pll, end=pll + 0x34)
    if is_e:
        cpu.hook_add(UC_HOOK_MEM_WRITE, clock_write, begin=0x20001038, end=0x20001038)
    else:
        cpu.hook_add(UC_HOOK_MEM_READ, ready, begin=pll + 0x34, end=pll + 0x34)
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
    if minimal:
        # Either NO_MINIZ flag removes the entire clock setup from stub_start.
        assert not writes and not polls and not delays and not recalibrations
        assert not {'CPU_ClkGet', 'XTAL_ClkGet', 'PLL_ClkGet'}.intersection(calls)
        return
    assert calls.count('CPU_ClkGet') == 2
    assert calls.count('XTAL_ClkGet') == calls.count('PLL_ClkGet') == (2 if is_e else 1)
    assert writes[select] == ([0, source] if warm or not is_e else [source])
    check_pll(pll, 620_000_000)
    if is_e:
        check_pll(pll + 16, 500_000_000)
        assert writes[pll] == writes[pll + 16] == [0, 0x1000]
        assert writes[0x20001038] == [xtal // 1_000_000, 310]
        assert delays == [1, 30, 1, 30]
        # CPU /2, SRAM /4, HBUS and DMA /7, PSRAM /2.
        assert writes[sys + 0x220] == [0x61630011]
    else:
        assert polls == 3 and delays == [1, 1, 60]
        assert recalibrations == [xtal, 310_000_000]
        assert writes[pll + 20][-3:] == [0, 0x18, 0x4018]
        assert writes[pll][-3:] == [0xa0051000, 0xa0050000, 0xa0051000]
        # HP /2, LP /6, SRAM /2 from HP, peripheral and QSPI /7.
        assert writes[sys + 0x220] == [0x60010651]


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('artifacts', type=Path)
    args = parser.parse_args()
    for chip in ('RTL8720E', 'RTL8721DA'):
        for variant in ('', 'minimal'):
            path = args.artifacts / variant / (chip + '_Stub.bin')
            image = gzip.decompress(path.read_bytes())
            run(chip, image, minimal=bool(variant))
            if not variant:
                run(chip, image, xtal=26_000_000)
            clocks = 'inherited clocks' if variant else '40/26 MHz PLL setup'
            print(chip, variant or 'full', clocks, 'boot, upload, CRC and simulated SHA passed')

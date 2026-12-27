"""Offline checks of selected vendor ROM entry points, using Unicorn 2.x.

    python3 tests/rom/legacy_rom.py /path/to/roms/*.bin

Inputs are identified by SHA-256, independent of filename. Only matching
captures are accepted. The SPI, SFC and flash controller responses are
synthetic. No physical device, real peripheral timing or boot state is tested.
"""
import argparse
import binascii
from collections import deque
import hashlib
from pathlib import Path
import re
import struct
import zlib

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_SP

ROM_HASHES = {
    'LN882H': '56af46f602a6435490de02b066e15824a0eefabe530631a441e55b294083f88d',
    'OPL1000': '9558283ac5d1a794183e4be94e8e8ce9bd5f7b5398eaf02704f955ed0878007f',
    'RDA5981': 'ca9b97c2a80a66ec70caabdc425c8bccc12696f64248860ee6309d11ee3a28d7',
    'MT7697': '8053984ec8120f71139b9f400fc93d75703f0f0f13ba31414e00be945dd4fa8c',
    'RTL8720CF': '7df77783775c8cff69fb608b89f5110032b4f5ecf15cb8602f30f5ce02f9545e',
    'TR6260': 'ce2576c674c284756d893c77c6776c713c1ba028e53eec69461e4a55599a5e7e',
    'XR806': 'da4cb535c26870342d484c8ce4dd10c75f4b1635bc6dc44d2035570bd414d366',
}
PLATFORM = {'OPL1000': 'OPL1000A2', 'RTL8720CF': 'RTL8710C'}
CTX, DATA, OUT, STACK, RETURN = 0x20000100, 0x20001000, 0x20010000, 0x2001e000, 0x2001f000
GUARD = b'\x5a' * 8
SIZES = (0, 1, 3, 4, 5, 15, 16, 17, 255, 256, 257, 1024, 4099)
PATTERN = bytes((i * 73 + i // 19) & 255 for i in range(32769))
CRC_TABLE = struct.pack('<256I', *(zlib.crc32(bytes([n]), 0xffffffff) ^ 0xffffffff for n in range(256)))


def check(ok, message):
    if not ok:
        raise AssertionError(message)


def word(buf, off=0):
    return struct.unpack_from('<I', buf, off)[0]


def pack(x):
    return struct.pack('<I', x)


class Thumb:
    def __init__(self, rom):
        m = self.m = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        m.mem_map(0, len(rom), UC_PROT_READ | UC_PROT_EXEC)
        m.mem_write(0, rom)
        m.mem_map(0x20000000, 0x20000)

    def call(self, address, *args):
        m = self.m
        check(address & 1, f'not a Thumb pointer {address:#x}')
        m.reg_write(UC_ARM_REG_SP, STACK)
        m.reg_write(UC_ARM_REG_LR, RETURN | 1)
        for i, arg in enumerate(args[:4]):
            m.reg_write(UC_ARM_REG_R0 + i, arg)
        if len(args) > 4:
            m.mem_write(STACK, b''.join(map(pack, args[4:])))
        for i in range(4, 12):
            m.reg_write(UC_ARM_REG_R0 + i, 0x98760000 + i)
        m.emu_start(address, RETURN, count=10_000_000)
        check(m.reg_read(UC_ARM_REG_PC) == RETURN and m.reg_read(UC_ARM_REG_SP) == STACK,
              f'bad return from {address:#x}')
        for i in range(4, 12):
            check(m.reg_read(UC_ARM_REG_R0 + i) == 0x98760000 + i, f'r{i} changed at {address:#x}')
        return m.reg_read(UC_ARM_REG_R0)


def crc_checks(cpu, symbols):
    for data in [b'123456789'] + [PATTERN[:n] for n in SIZES]:
        cpu.m.mem_write(DATA, b'!' + data)
        args = DATA + 1, len(data)
        check(cpu.call(symbols['crc16_ccitt'], *args) == binascii.crc_hqx(data, 0), f'CRC16 {len(data)}')
        check(cpu.call(symbols['ln_crc32_signle_cal'], *args) == zlib.crc32(data), f'CRC32 {len(data)}')
    print(f'  CRC16/XMODEM and CRC32 matched for {len(SIZES) + 1} inputs each')


def libc_checks(cpu, copy, fill):
    m = cpu.m
    for n in SIZES:
        for delta in (0, 1):
            src, dst = DATA + delta, OUT + delta
            m.mem_write(src, PATTERN[:n] + GUARD)
            m.mem_write(dst - 8, GUARD + bytes(n) + GUARD)
            check(cpu.call(copy, dst, src, n) == dst, 'memcpy return')
            check(m.mem_read(dst - 8, n + 16) == GUARD + PATTERN[:n] + GUARD, 'memcpy/guards')
            check(cpu.call(fill, dst, 0xa5, n) == dst, 'memset return')
            check(m.mem_read(dst - 8, n + 16) == GUARD + b'\xa5' * n + GUARD, 'memset/guards')
    print(f'  memcpy/memset passed {len(SIZES) * 2} cases each')


def digest_checks(cpu, sym, tinycrypt):
    m = cpu.m
    messages = [b'', b'abc'] + [PATTERN[:n] for n in (55, 56, 63, 64, 65, 4099, 32769)]
    for message in messages:
        for step in (37, 32768):
            m.mem_write(CTX - 8, GUARD + bytes(112) + GUARD)
            m.mem_write(OUT - 8, GUARD + bytes(32) + GUARD)
            if tinycrypt:
                check(cpu.call(sym['tc_sha256_init'], CTX) == 1, 'TinyCrypt init')
            else:
                cpu.call(sym['sha256_init'], CTX)
            for pos in range(0, len(message), step):
                block = message[pos:pos + step]
                m.mem_write(DATA, block)
                update = sym['tc_sha256_update' if tinycrypt else 'sha256_process']
                check(cpu.call(update, CTX, DATA, len(block)) == int(tinycrypt), 'SHA256 update')
            if tinycrypt:
                check(cpu.call(sym['tc_sha256_final'], OUT, CTX) == 1, 'TinyCrypt final')
            else:
                check(cpu.call(sym['sha256_done'], CTX, OUT) == 0, 'SHA256 final')
            check(m.mem_read(OUT - 8, 48) == GUARD + hashlib.sha256(message).digest() + GUARD,
                  f'digest/guards, length={len(message)}, step={step}')
            check(m.mem_read(CTX - 8, 8) == GUARD and m.mem_read(CTX + 112, 8) == GUARD,
                  '112-byte context overrun')
    print(f'  ROM SHA256 matched hashlib in {len(messages) * 2} streaming cases')


def opl_flash(cpu, sym):
    # Run the ROM's own SPI and flash dispatch-table initializers. The SPI0
    # manufacturer byte is normally populated separately by earlier boot code.
    m = cpu.m
    spi = 0x30007000
    m.mem_map(0x400000, 0x1000)
    m.mem_map(spi, 0x1000)
    cpu.call(0x6c19)
    cpu.call(0x3f21)
    identify, erase, program, read = (
        word(m.mem_read(sym[name], 4)) for name in (
            '_Hal_Flash_ManufDeviceId', 'Hal_Flash_4KSectorAddrErase_Internal',
            'Hal_Flash_AddrProgram_Internal', 'Hal_Flash_AddrRead_Internal'))
    check((identify, erase, program, read) == (0x3b2d9, 0x3569, 0x366d, 0x38e5), 'flash dispatch')
    off = 0x123400
    args = (0, off, 0, 256, DATA)
    check(cpu.call(erase, 0, off) == cpu.call(read, *args) == cpu.call(program, *args) == 1,
          'uninitialized flash should fail')

    # Queue one synthetic RX word per SPI TX word. Bit 19 ends the transaction.
    frames, rx, frame = [], deque(), bytearray()
    def tx(m, access, addr, size, value, ctx):
        frame.append(value & 255)
        pos = len(frame) - 1
        response = 0
        if frame[0] == 0x9f:
            response = (0, 0xef, 0x40, 0x15)[pos]
        elif frame[0] == 0x0b and pos >= 5:
            response = PATTERN[pos - 5]
        rx.append(response)
        if value & 0x80000:
            frames.append(bytes(frame))
            frame.clear()

    def receive(m, access, addr, size, value, ctx):
        m.mem_write(addr, pack(rx.popleft()))

    m.hook_add(UC_HOOK_MEM_WRITE, tx, begin=spi + 0x60, end=spi + 0x60)
    m.hook_add(UC_HOOK_MEM_READ, receive, begin=spi + 0x60, end=spi + 0x60)
    m.mem_write(spi + 0x28, pack(0x0a))
    check(cpu.call(identify, 0, OUT, OUT + 4, OUT + 8) == 0, 'identify')
    check(struct.unpack('<3I', m.mem_read(OUT, 12)) == (0xef, 0x40, 0x15), 'JEDEC ABI')
    check(m.mem_read(0x4007ec, 1) == b'\x00', 'ID read alone should not seed driver state')
    m.mem_write(0x4007ec, b'\xef')
    check(cpu.call(read, *args) == 0 and m.mem_read(DATA, 256) == PATTERN[:256], 'read ABI')
    check(cpu.call(program, *args) == 0, 'program ABI')
    check(cpu.call(erase, 0, off) == 0, 'erase ABI')
    check(not rx and not frame, 'unbalanced SPI')
    check(frames == [bytes.fromhex('9f000000'), bytes.fromhex('0b12340000') + bytes(256),
                     b'\x06', bytes.fromhex('02123400') + PATTERN[:256], b'\x05\x00',
                     b'\x06', bytes.fromhex('20123000'), b'\x05\x00'], 'unexpected SPI requests')
    m.mem_write(spi + 0x28, pack(2))  # TX ready but RX never ready
    check(cpu.call(read, *args) == 1, 'read timeout')
    print('  RAM dispatch, ID, 256-byte read/program, sector erase and failure returns passed (mock SPI)')


def rda_flash(cpu, header):
    # These routines provide an independent reference for direct-register HALs.
    m = cpu.m
    base = constant(header, 'FLASH_CTL_REG_BASE')
    m.mem_map(base, 0x1000)
    events, fifo, lengths = [], bytearray(), []
    def tx(m, access, addr, size, value, ctx):
        if addr == base:
            events.append(value)
        elif addr == base + 4:
            lengths.append(value)
        elif addr == base + 8 and size == 1:
            fifo.append(value)
        else:
            raise AssertionError(f'unexpected flash write to {addr:#x}')
    m.hook_add(UC_HOOK_MEM_WRITE, tx, begin=base, end=base + 0xfff)
    m.mem_write(base + 16, pack(2))  # WEL set, WIP clear
    m.mem_write(DATA, PATTERN[:256])
    off = 0x123000
    for entry, args, op in [(0x1f1f, (off, DATA, 256), 'CMD_PAGE_PROGRAM'),
                            (0x23d3, (off,), 'CMD_4KB_SECTOR_ERASE')]:
        events.clear()
        cpu.call(entry, *args)
        check(events == [5, 6, 5, (off << 8) | constant(header, op), 5], f'{op} trace')
    check(fifo == PATTERN[:256] and lengths == [256 << 8], 'RDA FIFO or length')
    print('  ROM page/sector requests matched flash base, commands, FIFO and block size (mock MMIO)')


def mt_flash(cpu, header):
    m = cpu.m
    base = constant(header, 'CM4_SFC_BASE')
    limit = constant(header, 'MAX_SFC_GPRAM_SIZE')
    m.mem_map(base, 0x1000)
    def status(m, access, addr, size, value, ctx):
        control = word(m.mem_read(base, 4))
        if control & 4:
            control |= 2  # READY after trigger
        else:
            control &= ~2
        m.mem_write(base, pack(control))
    m.hook_add(UC_HOOK_MEM_READ, status, begin=base, end=base)
    m.mem_write(DATA, b'\x9f')
    m.mem_write(base + 0x804, PATTERN[:limit - 4])
    check(cpu.call(0xcc1, DATA, 1, OUT, 3, 0) == 3, 'SFC response length')
    check(m.mem_read(base + 0x800, 4) == pack(0x9f), 'SFC transmit')
    check(m.mem_read(base + 16, 8) == pack(1) + pack(3), 'SFC lengths')
    check(cpu.call(0xcc1, DATA, 1, OUT, limit - 1, 0) == limit - 1, 'SFC boundary')
    check(m.mem_read(OUT + 3, limit - 4) == PATTERN[:limit - 4], 'SFC receive')
    check(cpu.call(0xcc1, DATA, 1, OUT, limit, 0) == 0xffffff9c, 'SFC oversized request')
    print('  ROM SFC command, FIFO offsets and 160-byte limit passed (mock MMIO)')


def constant(header, name):
    return int(re.search(r'^#define\s+' + name + r'\s+\(?(0x[\da-fA-F]+|\d+)', header, re.M)[1], 0)


def run(path, root):
    rom = path.read_bytes()
    digest = hashlib.sha256(rom).hexdigest()
    chip = next((k for k, v in ROM_HASHES.items() if digest == v), None)
    if not chip:
        raise ValueError(f'{path}: unrecognized ROM SHA-256 {digest}')
    plat = PLATFORM.get(chip, chip)
    directory = root / 'platforms' / plat
    sym = {s: int(v, 16) for s, v in re.findall(r'^\s*(\w+)\s*=\s*0x([\da-fA-F]+)\s*;',
                                                 (directory / 'stub.ld').read_text(), re.M)}
    print(f'{chip} capture, checking {plat}')
    if chip == 'TR6260':
        entries = list(sym.values())
        check(len(set(entries)) == len(entries) == 11 and all(
            a % 2 == 0 and 0 < a < len(rom) - 8 and len(set(rom[a:a+8])) > 1 for a in entries),
            'NDS32 ROM addresses')
        check(rom.find(CRC_TABLE) == 0x388c, 'TR6260 CRC table')
        print('  Static only: 11 distinct populated offsets, CRC32 table at 0x388c. No NDS32 execution.')
        return
    cpu = Thumb(rom)
    if chip == 'LN882H':
        crc_checks(cpu, sym)
    elif chip == 'RTL8720CF':
        # Offsets follow utility_func_stubs_t and hal_flash_func_stubs_t.
        table = sym['utility_stubs']
        libc_checks(cpu, word(rom, table + 4 * 4), word(rom, table + 6 * 4))
        table = sym['hal_flash_stubs']
        check([word(rom, table + i * 4) for i in (1, 12, 13, 15, 29, 33)] ==
              [0x207e5, 0x20e31, 0x20e4d, 0x20ee5, 0x20735, 0x21321], 'flash slots')
        print('  Six RTL8710C flash table slots matched statically. No flash or chip compatibility claim.')
    elif chip in ('OPL1000', 'XR806'):
        libc_checks(cpu, sym['memcpy'], sym['memset'])
        digest_checks(cpu, sym, chip == 'OPL1000')
        if chip == 'OPL1000':
            addr = sym['Crc32Table']
            check(rom[addr:addr + len(CRC_TABLE)] == CRC_TABLE, 'OPL1000 CRC32 table')
            print('  All 256 linked CRC32 table entries matched')
            opl_flash(cpu, sym)
    elif chip == 'RDA5981':
        rda_flash(cpu, (directory / 'rda5981_hal.h').read_text())
    elif chip == 'MT7697':
        mt_flash(cpu, (directory / 'mt7697_hal.h').read_text())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('rom', type=Path, nargs='+')
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    for path in args.rom:
        run(path, args.root)

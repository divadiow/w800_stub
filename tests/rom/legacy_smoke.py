"""Boot packaged LN, OPL, MT and RDA images offline using Unicorn 2.x.

    python3 tests/rom/legacy_smoke.py build/all /path/to/roms

The ROM folder should contain LN882H.bin and OPL1000.bin. The model supplies
UART, SPI, clocks, cache flags, mapped array and initial loader state. OPL uses
stand-ins for the three board/clock callbacks, with real SPI and flash ROM
routines. LN8825 uses modeled memcpy/memset. RDA5981 CRC uses simulated DMA
with deferred completion. MT7697 models accelerator transfers with hashlib
for the final digest and synthetic intermediate state. The delay counts
emulated basic blocks. It has no calibrated relation to hardware time.
Only synthetic data and read commands are used.
"""
import argparse
from collections import deque
import gzip
import hashlib
from pathlib import Path
import struct
import zlib

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_MCLASS, UC_MODE_THUMB, UC_PROT_READ, UC_PROT_EXEC
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_HOOK_CODE, UC_HOOK_BLOCK
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_R0

ROMS = {
    'LN882H': '56af46f602a6435490de02b066e15824a0eefabe530631a441e55b294083f88d',
    'OPL1000': '9558283ac5d1a794183e4be94e8e8ce9bd5f7b5398eaf02704f955ed0878007f',
}
ID = bytes.fromhex('ef4015')
OFFSET, LENGTH = 0xfff, 1153
FLASH = bytes((i * 31 + i // 257) & 255 for i in range(65536))


def frame(op, data=b'', status=None):
    result = struct.pack('<BBH', 0xa5 if status is None else 0x5a, op, len(data)) + data
    if status is not None:
        result += bytes([status])
    return result + bytes([sum(result) & 255])


def pack(n):
    return struct.pack('<I', n)


MT_BASE = 0x20000000
MT_UART = 0x83030000
MT_ENGINE = 0x830f0000
MT_LENGTHS = (1, 55, 56, 63, 64, 65, 127, 128, 129, LENGTH)


def mt_exception(image):
    """Enter the HardFault vector directly, stopping at the first ERR record."""
    cpu = Uc(UC_ARCH_ARM, UC_MODE_MCLASS | UC_MODE_THUMB)
    sp, reset, nmi, handler = struct.unpack_from('<4I', image)
    assert sp == MT_BASE + 0x38000 and nmi == handler != reset
    assert handler & 1 and MT_BASE < handler < MT_BASE + len(image)
    cpu.mem_map(MT_BASE, sp - MT_BASE)
    cpu.mem_write(MT_BASE, image)
    cpu.mem_map(MT_UART, 0x1000)
    cpu.mem_write(MT_UART + 0x14, pack(0x20))
    cpu.reg_write(UC_ARM_REG_SP, sp)
    output = bytearray()

    def putc(m, access, addr, size, value, ctx):
        output.append(value & 255)
        if len(output) == 4:
            m.emu_stop()

    cpu.hook_add(UC_HOOK_MEM_WRITE, putc, begin=MT_UART, end=MT_UART)
    cpu.emu_start(handler, 0xffffffff, count=10000)
    assert output == b'ERR\0', (hex(handler), output)
    return len(output)


class MtDigest:
    """Validate the driver/accelerator interface using synthetic transfers."""
    def __init__(self, cpu, image_size, delay):
        self.lengths = deque(MT_LENGTHS)
        self.delay = delay
        self.busy = 0
        self.dest = None
        self.payload = bytearray()
        self.state = None
        cpu.mem_map(MT_ENGINE, 0x4000)
        cpu.hook_add(UC_HOOK_MEM_WRITE, self.start, begin=MT_ENGINE + 4, end=MT_ENGINE + 4)
        cpu.hook_add(UC_HOOK_BLOCK, self.advance, begin=MT_BASE, end=MT_BASE + image_size - 1)

    def start(self, m, access, addr, size, value, ctx):
        def reg(offset):
            return int.from_bytes(m.mem_read(MT_ENGINE + offset, 4), 'little')

        assert not self.busy, 'accelerator control changed before completion'
        if not value & 0x10:
            return
        assert value == 0x116 and reg(0x3200) == 0x10 and reg(12) == 16
        src, dst = reg(16), reg(32)
        assert not (src | dst) & 15 and abs(src - dst) >= 64
        assert MT_BASE <= src <= MT_BASE + 0x38000 - 64
        assert MT_BASE <= dst <= MT_BASE + 0x38000 - 32
        if self.dest is None:
            self.dest = dst
            m.hook_add(UC_HOOK_MEM_READ, self.check_ready, begin=dst, end=dst + 31)
        assert self.dest == dst
        if self.state is not None:
            words = tuple(reg(0x3000 + i * 16) for i in range(8))
            assert words == struct.unpack('>8I', self.state)
        self.payload.extend(m.mem_read(src, 64))
        length = self.lengths[0]
        if len(self.payload) >= length + 9:
            data = self.payload[:length]
            assert data == FLASH[OFFSET:OFFSET + length]
            assert self.payload[length:] == b'\x80' + bytes((-length - 9) % 64) + struct.pack('>Q', length * 8)
            self.result = hashlib.sha256(data).digest()
            self.lengths.popleft()
            self.payload.clear()
            self.state = None
        else:
            # Opaque per-transfer token to check the byte order of driver
            # state handoff. No hardware compression function is emulated.
            self.state = bytes((i + len(self.payload) // 64) & 255 for i in range(32))
            self.result = self.state
        self.busy = self.delay

    def advance(self, m, addr, size, ctx):
        if self.busy:
            self.busy -= 1
            if not self.busy:
                m.mem_write(self.dest, self.result)

    def check_ready(self, m, access, addr, size, value, ctx):
        assert not self.busy, 'accelerator output read before completion'


def run(chip, image, rom_dir, opl_fault=False, mt_delay=3):
    cpu = Uc(UC_ARCH_ARM, UC_MODE_MCLASS | UC_MODE_THUMB)
    ln = chip in ('LN882H', 'LN8825')
    ln_h = chip == 'LN882H'
    opl = chip == 'OPL1000A2'
    mt = chip == 'MT7697'
    rda = chip == 'RDA5981'
    rom_name = 'OPL1000' if opl else chip
    if rom_name in ROMS:
        rom = (rom_dir / (rom_name + '.bin')).read_bytes()
        assert hashlib.sha256(rom).hexdigest() == ROMS[rom_name]
        cpu.mem_map(0, len(rom), UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(0, rom)

    def get(addr):
        return int.from_bytes(cpu.mem_read(addr, 4), 'little')

    def put(addr, n):
        cpu.mem_write(addr, pack(n))

    cpu.mem_map(0xe000e000, 0x1000)
    if chip == 'LN8825':
        # This target links memcpy and memset to fixed ROM offsets. No
        # matching capture is required to simulate these standard functions.
        cpu.mem_map(0, 0x1000, UC_PROT_READ | UC_PROT_EXEC)

        def libc(m, addr, size, ctx):
            dst, src, n = (m.reg_read(UC_ARM_REG_R0 + i) for i in range(3))
            assert n <= 0x48000 and 0x1ffe0000 <= dst <= 0x20028000 - n
            buf = bytes(m.mem_read(src, n)) if addr == 0x114 else bytes([src & 255]) * n
            m.mem_write(dst, buf)

        for func in (0x114, 0x14a):
            cpu.mem_write(func, b'\x70\x47')  # bx lr
            cpu.hook_add(UC_HOOK_CODE, libc, begin=func, end=func)
    if ln:
        base = 0x20000000 if ln_h else 0x1ffe0000
        assert struct.unpack_from('<I', image)[0] == base
        vector = struct.unpack_from('<I', image, 12)[0] - base
        sp, entry = struct.unpack_from('<II', image, vector)
        assert sp == base + 0x47f00 and base < entry < base + len(image) and entry & 1
        cpu.mem_map(base, 0x48000)
        cpu.mem_write(base, bytes([0xa5]) * 0x48000)
        cpu.mem_map(0x40000000, 0x210000)
        cpu.mem_map(0x20200000, 4096)
        cpu.mem_map(0x10000000, len(FLASH), UC_PROT_READ)
        cpu.mem_write(0x10000000, FLASH)
        uart, spi = 0x40002000, 0x40200000
        put(uart + (0x1c if ln_h else 0x14), 0xa0 if ln_h else 0x41)
        put(spi + 0x28, 14)
    elif opl:
        base, sp, entry = 0x440400, 0x450000, 0x440401
        uart, spi = 0x30001000, 0x30007000
        cpu.mem_map(0x400000, 0x50000)
        cpu.mem_map(0x30000000, 0x8000)
        cpu.mem_write(base, bytes([0xa5]) * (sp - base))
        # Execute captured SPI and flash dispatch initializers.
        for helper in (0x6c19, 0x3f21):
            cpu.reg_write(UC_ARM_REG_SP, sp)
            cpu.reg_write(UC_ARM_REG_LR, base | 1)
            cpu.emu_start(helper, base, count=100000)
            assert cpu.reg_read(UC_ARM_REG_PC) == base
        assert get(0x4007fc) == 0x3b2d9 and get(0x40082c) == 0x38e5
        if not opl_fault:
            cpu.mem_write(0x4007ec, ID[:1])  # Loader's synthetic manufacturer state.
        cpu.mem_write(0x401000, bytes.fromhex('00207047'))  # Return zero.
        for slot in (0x400708, 0x400720, 0x40096c):
            put(slot, 0x401001)
        put(spi + 0x28, 10)
        put(uart + 4, 2)
    elif mt:
        base = MT_BASE
        sp, entry = struct.unpack_from('<II', image)
        assert sp == base + 0x38000 and base < entry < base + len(image) and entry & 1
        uart, spi = MT_UART, 0x83070000
        cpu.mem_map(base, 0x38000)  # Match the linker boundary, including the stack.
        cpu.mem_write(base, bytes([0xa5]) * 0x38000)
        cpu.mem_map(0x100000, 0x10000)
        cpu.mem_map(0x1530000, 0x11000)
        cpu.mem_map(0x83000000, 0x80000)
        cpu.mem_map(0x10000000, len(FLASH), UC_PROT_READ)
        cpu.mem_write(0x10000000, FLASH)
        put(uart + 0x14, 0x21)
        put(0x830081c0, 2 << 13)
        put(0x830081b8, 3 << 28)
        digest = MtDigest(cpu, len(image), mt_delay)
    else:
        assert rda
        base, sp, entry = 0x100000, 0x120000, 0x100001
        uart, spi = 0x40012000, 0x17fff000
        cpu.mem_map(base, 0x20000)
        cpu.mem_write(base, bytes([0xa5]) * 0x20000)
        cpu.mem_map(0x180000, 0x18000)
        cpu.mem_map(0x40000000, 0x120000)
        cpu.mem_map(0x40181000, 0x1000)
        cpu.mem_map(spi, 0x1000)
        cpu.mem_map(0x18000000, len(FLASH), UC_PROT_READ)
        cpu.mem_write(0x18000000, FLASH)
        put(uart + 0x14, 1)
        put(0x40001028, 42)

    cpu.mem_write(base, image)
    cpu.reg_write(UC_ARM_REG_SP, sp)
    incoming, expected = deque(), bytearray(b'\x06' if ln else b'')
    output, tx, rx = bytearray(), bytearray(), deque()
    data = FLASH[OFFSET:OFFSET + LENGTH]
    region = pack(OFFSET) + pack(LENGTH)

    def send(op, body=b'', reply=b'', status=0):
        incoming.extend(frame(op, body))
        expected.extend(frame(op, reply, status))

    send(0)
    if mt:
        send(0x20, reply=pack(0xddd6ded1) + pack(2 << 13))
    else:
        send(0x20, reply=pack(zlib.crc32(chip.encode())) + (pack(42) if rda else b''))
    send(0x90, reply=ID + b'\0')
    if opl_fault:
        send(3, region, status=1)
        send(0x8f, region, status=1)
        send(9, region, status=1)
    else:
        send(3, region, data[:1024])
        expected.extend(frame(3, data[1024:], 0))
    send(3, pack(0x200000) + pack(1), status=2)
    if (ln_h or opl or rda or mt) and not opl_fault:
        for count in (1, LENGTH, 12289, 24578, 36867, 40963):
            send(0x8f, pack(OFFSET) + pack(count), pack(zlib.crc32(FLASH[OFFSET:OFFSET+count])))
    if opl and not opl_fault:
        send(9, region, hashlib.sha256(data).digest())
    if mt:
        send(9, pack(OFFSET) + pack(0), status=2)
        for length in MT_LENGTHS:
            send(9, pack(OFFSET) + pack(length), hashlib.sha256(FLASH[OFFSET:OFFSET+length]).digest())
    send(0)

    dma = 0x40181000
    pending = None
    running_crc = 0

    def read(m, access, addr, size, value, ctx):
        nonlocal pending, running_crc
        if mt and addr == spi and get(spi) & 4:
            assert get(spi + 0x10) == 1 and get(spi + 0x14) == 3
            assert get(spi + 0x800) == 0x9f
            m.mem_write(spi + 0x801, ID)
            put(spi, 2)
        if rda and addr == dma + 0x80 and pending:
            src, count = pending
            running_crc = zlib.crc32(m.mem_read(src, count), running_crc)
            put(dma + 0x4c, running_crc ^ 0xffffffff)
            put(addr, 1)
            pending = None
        if addr == uart + (0x24 if ln_h else 0):
            put(addr, incoming.popleft())
        elif ln and addr == 0x2020001c:
            put(addr, 0)
        elif ln and addr == spi + 0x60:
            if tx:
                assert not rx and get(spi + 0x10) == 1
                n = get(spi + 4) + 1
                if tx[0] == 0x0b:
                    assert len(tx) == 5 and tx[4] == 0
                    off = int.from_bytes(tx[1:4], 'big')
                    rx.extend(FLASH[off:off+n])
                else:
                    rx.extend({b'\x9f': ID, b'\x05': b'\x1c', b'\x35': b'\x02'}[bytes(tx)])
                assert len(rx) == n
                tx.clear()
            put(addr, rx.popleft())
        elif (opl and addr == spi + 0x60) or (rda and addr == spi + 0x10):
            put(addr, rx.popleft())

    def write(m, access, addr, size, value, ctx):
        nonlocal pending, running_crc
        if rda and addr == dma + 0x44:
            assert value == 0xffffffff and pending is None
            running_crc = 0
        elif rda and addr == dma:
            assert value == 0x20000008 and pending is None
            assert get(dma + 0x10) == 0x04c11db7 and get(dma + 0x48) == 0
            pending = get(dma + 4), get(dma + 12) * 4
        if addr == uart + (0x28 if ln_h else 0):
            if (rda or mt or chip == 'LN8825') and get(uart + 12) & 128:
                return
            pos = len(output)
            assert value & 255 == expected[pos], (chip, pos, value, expected[pos])
            output.append(value & 255)
            if output == expected:
                cpu.emu_stop()
        elif ln and addr == spi + 0x60:
            assert get(spi) == 0x70300 and get(spi + 8) == 1
            assert get(spi + 0x10) == int(ln_h)
            tx.append(value)
        elif opl and addr == spi + 0x60:
            tx.append(value & 255)
            assert tx[0] in (0x9f, 0x0b)
            if tx[0] == 0x9f:
                response = (b'\0' + ID)[len(tx)-1]
            elif len(tx) <= 5:
                response = 0
            else:
                response = FLASH[int.from_bytes(tx[1:4], 'big') + len(tx) - 6]
            rx.append(response)
            if value & 0x80000:
                tx.clear()
        elif rda and addr == spi:
            assert not rx and value in (0x9f, 5)
            rx.extend(ID if value == 0x9f else b'\0')

    lo, hi = (0x30000000, 0x30007fff) if opl else (0x40000000, 0x4020ffff)
    if mt:
        lo, hi = 0x83000000, 0x8307ffff
    for event, fn in ((UC_HOOK_MEM_WRITE, write), (UC_HOOK_MEM_READ, read)):
        cpu.hook_add(event, fn, begin=lo, end=hi)
        if rda:
            cpu.hook_add(event, fn, begin=spi, end=spi + 0xfff)
    if ln:
        cpu.hook_add(UC_HOOK_MEM_READ, read, begin=0x2020001c, end=0x2020001c)
    cpu.emu_start(entry, 0xffffffff, count=30000000)
    assert output == expected and not (incoming or tx or rx or pending), (chip, hex(cpu.reg_read(UC_ARM_REG_PC)), len(output))
    if mt:
        assert not (digest.lengths or digest.busy or digest.payload)
    return len(output)


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('roms', type=Path)
    parser.add_argument('--chips', nargs='+', default=['LN882H', 'LN8825', 'OPL1000A2', 'RDA5981', 'MT7697'])
    parser.add_argument('--opl-fault', action='store_true', help='also require OPL read errors to propagate')
    parser.add_argument('--mt-delay', type=int, default=3,
                        help='emulated basic blocks before MT digest completion (100 probes early reads)')
    args = parser.parse_args()
    if args.mt_delay < 1:
        parser.error('--mt-delay must be positive')
    for chip in args.chips:
        for variant in ('', 'minimal'):
            path = args.build / variant / (chip + '_Stub.bin')
            image = gzip.decompress(path.read_bytes())
            count = run(chip, image, args.roms, mt_delay=args.mt_delay)
            if chip == 'OPL1000A2' and args.opl_fault:
                count += run(chip, image, args.roms, opl_fault=True)
            if chip == 'MT7697':
                count += mt_exception(image)
            print(f'{chip} {variant or "full"} passed, {count} UART bytes')

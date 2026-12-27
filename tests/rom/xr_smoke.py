"""Run a built XR stub in Unicorn with scripted UART, SPI flash and SHA-256.

Use the gzip artifact made by the repository Makefile. Supply the reference
ROM for XR806 or XR809. No ROM is required for XR872. The CE model checks
the padded input and supplies hashlib results through the SDK registers.
This tests the driver and protocol, not silicon timing or real pads.

    python3 tests/rom/xr_smoke.py XR809 build/XR809/XR809_Stub.bin --rom XR809.bin
    python3 tests/rom/xr_smoke.py XR872 build/XR872/XR872_Stub.bin --xmodem
"""
import argparse
import binascii
import gzip
import hashlib
import struct
import zlib
from collections import deque
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_SP, UC_ARM_REG_R0

ROM_HASH = {
    'XR806': 'da4cb535c26870342d484c8ce4dd10c75f4b1635bc6dc44d2035570bd414d366',
    'XR809': '646ce060e9192af5cefdc1bf8672194602ea2fce1b7890a0c748325e9ea2b22a',
}
SPI, UART, PACKAGE = 0x40005000, 0x40040C00, 0x40040214
MODE, PULL, MAP = 0x40050024, 0x40050040, 0x4000A044
CE, CCM = 0x40004000, 0x40040400
ID = bytes.fromhex('ef4015')


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def wire(op, data=b'', status=None):
    magic = 0xA5 if status is None else 0x5A
    msg = struct.pack('<BBH', magic, op, len(data)) + data
    if status is not None:
        msg += bytes([status])
    return msg + bytes([sum(msg) & 255])


def fake_flash(off, size):
    return bytes((i ^ (i >> 8) ^ (i >> 16)) & 255 for i in range(off, off + size))


def xr809_set_pc(cpu, base, top, entry):
    # Follow a decoded SetPC command from the captured v1 dispatcher to
    # mov pc,r0 at 0x130. There must be no vector reads from the image.
    command, sp = 0x70000, 0x7e000
    cpu.mem_map(top, sp - top)
    cpu.reg_write(UC_ARM_REG_SP, sp)
    cpu.reg_write(UC_ARM_REG_R0, command)
    # The receive path has already decoded the payload length to host order.
    # SetPC's address field is still big endian on entry to the dispatcher.
    cpu.mem_write(command, b'BROM' + bytes(4) + struct.pack('<I', 5) + b'\x13' + struct.pack('>I', entry))
    cpu.mem_write(UART + 0x14, struct.pack('<I', 0x60))
    output, image_reads = bytearray(), []

    def transmit(m, access, addr, size, value, ctx):
        output.append(value & 255)

    def observe(m, access, addr, size, value, ctx):
        image_reads.append(addr)

    tx = cpu.hook_add(UC_HOOK_MEM_WRITE, transmit, begin=UART, end=UART)
    reads = cpu.hook_add(UC_HOOK_MEM_READ, observe, begin=base, end=top-1)
    try:
        cpu.emu_start(0x2de5, entry & ~1, count=2000)
    finally:
        cpu.hook_del(tx)
        cpu.hook_del(reads)
    check(output == b'BROM\x02\x01' + bytes(6), 'SetPC acknowledgement')
    check(not image_reads, 'ROM read data from the loaded image')
    check(cpu.reg_read(UC_ARM_REG_SP) == sp, 'unexpected stack handoff')
    check(cpu.reg_read(UC_ARM_REG_PC) == entry & ~1, 'wrong SetPC destination')


class HashEngine:
    # XR806/809/872 hal_crypto.h places MD5..7 away from MD0..4.
    MD = (0x4C, 0x50, 0x54, 0x58, 0x5C, 0xA0, 0xA4, 0xA8)

    def __init__(self, chip):
        self.chip = chip
        self.cases = deque()
        self.reset = self.active = self.stopping = False

    def expect(self, data, fault):
        size = len(data)
        padded = data + b'\x80' + bytes((-size - 9) % 64) + struct.pack('>Q', size * 8)
        digest = hashlib.sha256(data).digest()
        self.cases.append((padded, digest, fault))
        return b'' if fault else digest

    def read(self, reg):
        check(self.active, 'CE read outside a hash request')
        if reg == 0x44:  # FCSR, delay ready and optionally stall after the first word
            check(not self.finishing, 'FIFO polled after CE end')
            self.polls += 1
            self.ready = self.polls > 1 and not (self.fault == 'fifo' and self.pos)
            return int(self.ready) << 30
        if reg == 0x48:  # ICSR, signal completion only after an end request
            check(self.finishing, 'CE completion polled before end')
            self.polls += 1
            self.done = self.polls > 1 and self.fault != 'end'
            return int(self.done) << 11
        check(self.done and reg in self.MD, f'premature or unknown CE read {reg:#x}')
        check(reg == self.MD[7 - len(self.reads)], 'expected SDK MD7..MD0 order')
        self.reads.append(reg)
        if self.fault == 'zero':
            return 0
        return struct.unpack_from('<I', self.digest, 4 * self.MD.index(reg))[0]

    def write(self, reg, value, rd):
        if reg == 0 and not value and not self.active:
            check(self.reset and self.cases, 'unexpected CE start or missing reset')
            check(rd(CCM + 4) & rd(CCM + 8) & 4, 'CE clock gated or in reset')
            clock = 0x80000000
            if self.chip == 'XR806' and rd(0x40040020) & (1 << 31):
                dev = rd(0x40040034)
                hz = 960000000 // (4 + ((dev >> 8) & 7)) // (1 + (dev & 15))
                clock |= 1 << 24
                clock |= 2 if hz > 160000000 else (1 << 16 if hz > 80000000 else 0)
            check(rd(CCM + 0x2C) == clock, 'wrong CE clock')
            self.padded, self.digest, self.fault = self.cases.popleft()
            self.reset = False
            self.active = True
            self.pos = self.polls = self.starts = 0
            self.ready = self.finishing = self.done = False
            self.reads = []
            return
        check(self.active, 'CE write outside a hash request')
        if reg == 0 and value == 0x61:
            check(not self.pos and self.starts < 2, 'unexpected CE control write')
            self.starts += 1
        elif reg == 0x200:
            check(self.starts == 2, 'missing CE enable or FIPS IV selection')
            check(self.ready and not self.finishing, 'CE FIFO write while full or finished')
            check(struct.pack('<I', value) == self.padded[self.pos:self.pos + 4],
                  f'wrong CE input at offset {self.pos}')
            self.pos += 4
            self.ready = False
        elif reg == 0 and value == 0x65:
            check(not self.finishing and self.pos == len(self.padded), 'wrong CE message length')
            self.finishing = True
            self.polls = 0
        elif reg == 0 and value == 0:
            if self.fault in ('fifo', 'end'):
                check(self.polls > 2 and not self.reads and
                      (self.finishing if self.fault == 'end' else self.pos == 4), 'CE timeout path')
            else:
                check(self.reads == list(reversed(self.MD)), 'missing CE digest registers')
            self.active = False
            self.stopping = True
        else:
            raise AssertionError(f'unexpected CE write {reg:#x} = {value:#x}')


def run(chip, image, rom, package, minimal, xmodem, supplement=False):
    # The second boot uses a 512 KiB synthetic NOR with no OTP descriptor.
    # It also varies one handoff assumption on each supported SOC.
    flash_id = bytes.fromhex('ef4013') if supplement else ID
    fast_clock = supplement and chip == 'XR872'
    xr806_supplement = supplement and chip == 'XR806'
    if supplement and chip == 'XR809':
        rom = bytes(65536)
    v1 = chip == 'XR809'
    base = 0x10000 if v1 else 0x201000
    top = 0x50000 if v1 else 0x240000
    entry = base + 1
    check(image[:2] == b'\x72\xb6', 'expected cpsid i at the load address')
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    if rom:
        cpu.mem_map(0, len(rom), UC_PROT_READ | UC_PROT_EXEC)
        cpu.mem_write(0, rom)
    cpu.mem_map(base, top - base)
    cpu.mem_write(base, b'\xA5' * (top - base))
    cpu.mem_write(base, image)
    cpu.mem_map(0x40000000, 0x51000)
    cpu.mem_map(0xE000E000, 4096)

    def rd(addr):
        return int.from_bytes(cpu.mem_read(addr, 4), 'little')

    def wr(addr, value):
        cpu.mem_write(addr, struct.pack('<I', value))

    if v1:
        cpu.mem_map(0x7E000, 4096)
        wr(0x7E090, 24000000)
    if chip == 'XR806':
        cpu.mem_map(0x252000, 4096)
        wr(0x252008, 24000000 if package else 0)
    wr(PACKAGE, package)
    wr(0x4004000C, 3 if v1 else 2)
    wr(0x40040020, 1 << 31)
    # XR806 supplemental boot uses 192 MHz DEVCLK for the 6 Mbaud transfer.
    wr(0x40040034, 0x100 if xr806_supplement else (1 if fast_clock else 9))
    wr(UART + 0x0C, 3)
    wr(MODE, 0x22)  # UART0 PB0/1
    wr(MAP, 3 if xr806_supplement else (1 if package & 2 else 0))
    inbound, expected = deque(), bytearray()
    offset, length = 0x12FAD, 1153
    span = struct.pack('<II', offset, length)
    data = fake_flash(offset, length)
    product = struct.pack('<II', zlib.crc32(chip.encode()), package)

    exercised = set()

    def request(op, args=b'', reply=b'', status=0):
        exercised.add(op)
        inbound.extend(wire(op, args))
        expected.extend(wire(op, reply, status))

    request(0)
    if xr806_supplement:
        request(7, struct.pack('<I', 6000000))
    cmds = [0, 1, 2, 3, 4, 5, 7, 9]
    cmds += [0x20, 0x21, 0x22, 0x8F, 0x90, 0x91, 0x92]
    if not minimal:
        cmds += [0x96, 0x97]
    cmds += [0x98] + ([0x99] if chip == 'XR806' else []) + [0x9A, 0x9F, 0xFF]
    request(0xFF, reply=bytes(cmds))
    request(0x20, reply=product)
    request(0x90, reply=flash_id + b'\0')
    # Only synthetic values. Exercise dispatch and the real register offsets
    # without reading a physical chip or a device-specific data dump.
    otp = {n << 12: bytes((n * 9 + i) & 255 for i in range(256)) for n in (1, 2, 3)}
    if supplement:
        request(0x9A, status=16)
    else:
        request(0x9A, reply=b''.join(otp.values()))
    if chip == 'XR806':
        values = bytes(range(128))
        cpu.mem_write(0x40043D00, values)
        request(0x99, reply=values)
    else:
        request(0x99, status=16)
    request(0x06, status=16)
    request(4, struct.pack('<II', 1, 4096), status=2)
    request(0x03, span, data[:1024])
    expected.extend(wire(0x03, data[1024:], 0))
    request(0x8F, span, struct.pack('<I', zlib.crc32(data)))
    engine = HashEngine(chip)

    def digest(size, fault=None):
        reply = engine.expect(fake_flash(offset, size), fault)
        request(0x09, struct.pack('<II', offset, size), reply, status=int(fault is not None))

    if supplement:
        digest(63, 'fifo')
        digest(64, 'end')
        digest(55, 'zero')  # completion signalled but every MD register reads zero
        digest(65)  # recovery without rebooting
    elif package == 0:
        request(0x09, span[:-1], status=4)
        request(0x09, struct.pack('<II', offset, 0), status=2)
        request(0x09, struct.pack('<II', (1 << flash_id[2]) - 1, 2), status=2)
        for size in (1, 55, 56, 63, 64, 65, length, 4096, 4097):
            digest(size)
    else:
        digest(length)
    # A partial-sector update crossing one page boundary. Compare all
    # modified and preserved bytes, including the untouched sector suffix.
    sector = 0x4000
    flash = bytearray(fake_flash(0, 1 << flash_id[2]))
    wanted = flash.copy()
    change = bytes(b ^ 0xA7 for b in flash[sector:sector + 257])
    wanted[sector:sector + len(change)] = change
    request(2, struct.pack('<II', sector, len(change)))
    request(2, bytes(1) + change)
    request(3, struct.pack('<II', sector, 300), wanted[sector:sector + 300])
    erases = deque([(0x20, sector)])
    pages = 16
    compressed_at = None
    if xmodem:
        # Raw download and independent upload with a NAK on the first block.
        target = 0x1000
        erases.append((0x20, target))
        pages += 16
        raw = bytes(b ^ 0x51 for b in flash[target:target + 1153])
        wanted[target:target + len(raw)] = raw
        region = struct.pack('<II', target, len(raw))
        request(0x91, region)
        expected.append(0x43)
        packets = []
        for i in (0, 1024):
            part = raw[i:i + 1024].ljust(1024, b'\xff')
            n = 1 + i // 1024
            packet = bytes([2, n, n ^ 255]) + part + struct.pack('>H', binascii.crc_hqx(part, 0))
            packets.append(packet)
            inbound.extend(packet)
            expected.append(6)
        inbound.append(4)
        expected.append(6)
        request(9, region, engine.expect(raw, None))
        request(0x92, region)
        inbound.extend([0x43, 0x15, 6, 6, 6])
        expected.extend(packets[0] * 2 + packets[1] + bytes([4]))
        # Exercise a raw DEFLATE stream across the dictionary boundary,
        # including a retransmitted first block and a partial final sector.
        target, nbytes = (0x20000, 65537) if package == 0 else (0x6000, 32769)
        pattern = bytes(b ^ 0x6B for b in flash[target:target + nbytes])
        args = struct.pack('<II', target, len(pattern))
        request(0x97, args, status=0x10 if minimal else 0)
        if not minimal:
            if nbytes == 65537:
                erases.extend([(0xd8, target), (0x20, target + 65536)])
            else:
                erases.extend((0x20, addr) for addr in range(target, target + nbytes, 4096))
            pages += 16 * ((nbytes + 4095) // 4096)
            wanted[target:target + len(pattern)] = pattern
            compressor = zlib.compressobj(6, wbits=-15)
            stream = compressor.compress(pattern) + compressor.flush()
            expected.append(0x43)
            for i in range(0, len(stream), 1024):
                part = stream[i:i + 1024].ljust(1024, bytes([0x1A]))
                n = 1 + i // 1024
                frame = bytes([2, n, 255 ^ n]) + part
                frame += struct.pack('>H', binascii.crc_hqx(part, 0))
                for _ in range(2 if i == 0 else 1):
                    inbound.extend(frame)
                    expected.append(6)
            inbound.append(4)
            expected.append(6)
            request(9, args, engine.expect(pattern, None))
            request(3, struct.pack('<II', target + 32704, 160), wanted[target + 32704:target + 32864])
        # Decode the returned raw DEFLATE stream independently of miniz.
        request(0x96, struct.pack('<II', sector, 300), status=16 if minimal else 0)
        if not minimal:
            inbound.extend([0x43, 6, 6])
            compressed_at = len(expected)
            expected.extend(bytes(1029) + bytes([4]))
        # Use a synthetic scratch word outside the linked image and stack.
        slot = struct.pack('<I', top - 0x4800)
        sample = bytes.fromhex('11223344')
        request(0x22, slot + sample)
        request(0x21, slot, sample)
        request(1, slot + struct.pack('<I', 4))
        request(1, bytes(1) + sample[::-1])
        request(0x98, slot + struct.pack('<I', 4))
        inbound.extend([0x15, 6, 6])
        body = sample[::-1].ljust(128, bytes([255]))
        expected.extend(bytes([1, 1, 254]) + body + bytes([sum(body) & 255, 4]))
        # Both builds must issue one block command then a single sector.
        request(4, struct.pack('<II', 0x30000, 0x11000))
        erases.extend([(0xd8, 0x30000), (0x20, 0x40000)])
        wanted[0x30000:0x41000] = bytes([255]) * 0x11000
        request(3, struct.pack('<II', 0x40fff, 4), wanted[0x40fff:0x41003])
        request(3, struct.pack('<II', 0x2ffff, 4), wanted[0x2ffff:0x30003])
    if supplement:
        request(5)
        request(3, struct.pack('<II', len(flash)-1, 1), bytes([255]))
    request(0x07, struct.pack('<I', 0xFFFFFFFF), status=1)
    if not (fast_clock or xr806_supplement):
        request(0x07, struct.pack('<I', 1200000), status=1)
    request(0x07, struct.pack('<I', 921600 if fast_clock else 1500000))
    request(0)
    # Stop on arrival at a sentinel. No downloaded code is executed.
    stop = top - 0x4900
    request(0x9f, struct.pack('<I', stop | 1))
    if xmodem:
        missing = set(cmds) - exercised
        check(missing == (set() if supplement else {5}), f'unexercised commands {missing}')

    spi_tx, spi_rx, outbound, divisor = bytearray(), deque(), bytearray(), bytearray()
    commands = []

    pending = complete = wel = busy = False

    def finish_exchange():
        nonlocal pending, complete, wel, busy
        if not pending or len(spi_tx) < rd(SPI + 0x34):
            return
        check(not spi_rx, 'undrained response')
        tx, rx = rd(SPI + 0x34), rd(SPI + 0x30) - rd(SPI + 0x34)
        check(len(spi_tx) == tx == rd(SPI + 0x38), 'wrong TX count')
        op = spi_tx[0]
        addr = int.from_bytes(spi_tx[1:4], 'big')
        commands.append(op)
        check(not busy or op == 5, 'command while flash is busy')
        if op == 5:
            spi_rx.append((2 if wel else 0) | busy)
            busy = False
        elif op == 0x9F:
            spi_rx.extend(flash_id)
        elif op == 0x48:
            check(tx == 5 and not spi_tx[4] and rx == 256, 'bad OTP read')
            spi_rx.extend(otp[addr])
        elif op == 0x0B:
            check(tx == 5 and spi_tx[4] == 0, 'bad fast read header')
            spi_rx.extend(flash[addr:addr + rx])
        elif op == 6:
            check(not wel and tx == 1, 'unexpected write enable')
            wel = True
        elif op == 0xc7:
            check(supplement and wel and tx == 1 and flash == wanted, 'incorrect state before bulk erase')
            wel, busy = False, True
            flash[:] = bytes([255]) * len(flash)
        elif op in (2, 0x20, 0xd8):
            check(wel, 'missing write enable')
            wel, busy = False, True
            if op != 2:
                size = 65536 if op == 0xd8 else 4096
                check(tx == 4 and erases and erases.popleft() == (op, addr), f'wrong erase {op:#x} at {addr:#x}')
                flash[addr:addr + size] = bytes([255]) * size
            else:
                check(tx == 260 and addr % 256 == 0, 'invalid page')
                for i, b in enumerate(spi_tx[4:]):
                    flash[addr + i] &= b
        else:
            raise AssertionError(f'unexpected SPI command {spi_tx.hex()}')
        check(len(spi_rx) == rx, 'wrong RX count')
        spi_tx.clear()
        pending, complete = False, True

    def read(m, access, addr, size, value, ctx):
        if CE < addr < CE + 0x1000:
            check(size == 4, 'CE read width')
            wr(addr, engine.read(addr - CE))
        elif addr == UART + 0x14:
            wr(addr, 0x60 | bool(inbound))
        elif addr == UART:
            wr(addr, inbound.popleft())
        elif addr == UART + 0xA4:
            wr(addr, rd(addr) & ~4)
        elif addr in (SPI + 4, SPI + 8, SPI + 0x18):
            mask = 0x80008000 if addr == SPI + 0x18 else 0x80000000
            wr(addr, rd(addr) & ~mask)
        elif addr == SPI + 0x1C:
            wr(addr, min(64, len(spi_rx)))
        elif addr == SPI + 0x14:
            wr(addr, 1 << 12 if complete and len(spi_rx) <= 64 else 0)
        elif addr == SPI + 0x300:
            check(size == 1, 'RX width')
            wr(addr, spi_rx.popleft())

    def write(m, access, addr, size, value, ctx):
        nonlocal pending, complete
        if CE <= addr < CE + 0x1000:
            check(size == 4, 'CE write width')
            engine.write(addr - CE, value, rd)
        elif addr == CCM + 8 and not value & 4:
            check(not engine.active, 'CE reset mid-request')
            engine.reset = True
        elif addr == SPI + 0x18 and value & 0x80008000:
            check(not pending and not spi_tx and not spi_rx, 'premature FIFO reset')
            complete = False
        elif addr == SPI + 0x200:
            check(size == 1, 'TX width')
            spi_tx.append(value)
            finish_exchange()
        elif addr == SPI + 8 and value & (1 << 31):
            check(value & 0x1F0 == 0x140, f'CS0 not asserted 0x{value:x}')
            check(not pending and not complete, 'premature exchange')
            pending = True
            finish_exchange()
        elif addr in (UART, UART + 4) and rd(UART + 0x0C) & 0x80:
            divisor.append(value)
        elif addr == UART:
            if engine.stopping:
                check(not rd(CCM + 0x2C) and not rd(CCM + 4) & 4, 'CE clocks left on')
                engine.stopping = False
            pos = len(outbound)
            if compressed_at is None or not compressed_at <= pos < compressed_at + 1029:
                check(value == expected[pos], f'UART byte {pos} expected {expected[pos]:02x}, got {value:02x}')
            outbound.append(value)

    if v1 and not supplement:
        xr809_set_pc(cpu, base, top, entry)
    cpu.hook_add(UC_HOOK_MEM_READ, read, begin=0x40000000, end=0x40050FFF)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x40000000, end=0x40050FFF)
    cpu.emu_start(entry, stop, count=100_000_000)
    check(cpu.reg_read(UC_ARM_REG_PC) == stop, 'missing jump to sentinel')
    check(not (engine.active or engine.cases or engine.stopping), 'incomplete CE requests')
    if v1:
        check(not rd(0xe000ed08), 'unexpected VTOR relocation')
    if compressed_at is not None:
        packet = outbound[compressed_at:compressed_at + 1029]
        check(packet[:3] == bytes([2, 1, 254]), 'compressed upload frame')
        body = packet[3:-2]
        check(binascii.crc_hqx(body, 0) == int.from_bytes(packet[-2:], 'big'), 'frame CRC')
        decoder = zlib.decompressobj(-15)
        check(decoder.decompress(body) == wanted[sector:sector+300] and decoder.eof, 'compressed read')
        check(all(v == 255 for v in decoder.unused_data), 'XMODEM padding')
        expected[compressed_at:compressed_at+1029] = packet
    check(not inbound and outbound == expected, f'stalled at {cpu.reg_read(UC_ARM_REG_PC):#x}')
    check(cpu.reg_read(UC_ARM_REG_SP) in range(top - 16384, top + 1), 'stack location')
    check(commands[:5] == [5, 5, 5, 5, 0x9F] and
          not erases and commands.count(2) == pages
          and commands.count(0xc7) == int(supplement),
          f'unexpected SPI counts, {len(erases)} pending erases, {commands.count(2)} of {pages} pages')
    if fast_clock:
        check(rd(0x4004045c) == 0x100000c, 'APBS divide by 13')
    if supplement:
        wanted[:] = bytes([255]) * len(wanted)
    check(flash == wanted and not (wel or busy or pending), 'sector suffix or flash state')
    divisors = bytes([13, 0, 1, 0]) if chip == 'XR806' else bytes([1, 0])
    if chip == 'XR806':
        if supplement:
            divisors = bytes([104, 0, 2, 0, 8, 0])  # 115200, 6M, 1.5M
        check(rd(CCM + 0x5C) == 1 << 24, 'expected undivided DEVCLK')
    check(divisor == divisors and rd(UART + 0x0C) == 3 and not rd(UART + 0xA4),
          f'bad UART divisor or latch state {divisor.hex()}')
    check(rd(MODE) & 255 == 0x22, 'UART pins disturbed')
    if package & 2:
        check((rd(MODE + 4) >> 8) & 0xFFFF == 0x3333, 'SiP pinmux')
        check(v1 or rd(MAP) == (0x429D0002 if xr806_supplement else 0x429D0000), 'SiP routing')
        wp, cs = (14 if v1 and package & 4 else 8), 12
    else:
        check(rd(MODE) >> 16 == 0x2222, 'external pinmux')
        wp, cs = 2, 6
    for pin in (wp, wp + 1, cs):
        check((rd(PULL) >> (2 * pin)) & 3 == 1, f'missing pull-up PB{pin}')
    variant = 'minimal' if minimal else 'full'
    if supplement:
        variant += ' supplemental'
    print(f'{chip} {variant} package {package} OK, {len(outbound)} UART bytes, {len(commands)} SPI transactions')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('chip', choices=('XR809', 'XR806', 'XR872'))
    p.add_argument('image', type=Path)
    p.add_argument('--rom', type=Path)
    p.add_argument('--xmodem', action='store_true', help='also test raw transfers, block erase and compressed downloads')
    p.add_argument('--supplement', action='store_true', help='test synthetic chip erase and alternative handoff')
    p.add_argument('--minimal', action='store_true', help='expect no compression commands')
    args = p.parse_args()
    rom = args.rom.read_bytes() if args.rom else b''
    if args.chip in ROM_HASH:
        check(hashlib.sha256(rom).hexdigest() == ROM_HASH[args.chip], 'matching --rom required')
    elif rom:
        p.error('XR872 uses no ROM helpers')
    image = gzip.decompress(args.image.read_bytes())
    packages = (0, 2, 6) if args.chip == 'XR809' else (0, 2)
    for package in packages[-1:] if args.supplement else packages:
        run(args.chip, image, rom, package, args.minimal or args.image.parent.name == "minimal", args.xmodem, args.supplement)

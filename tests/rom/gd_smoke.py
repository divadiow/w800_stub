"""Exercise the packaged GD32VW553 reset and three UART paths on Unicorn RV32.
Synthetic MMIO supplies PLL lock, UART ready indications, PID and hash registers.
Cycle counting and instruction-cache maintenance are modeled as complete.
"""
import argparse
from collections import deque
import gzip
import hashlib
from pathlib import Path
import struct
import zlib
from unicorn import UC_ERR_EXCEPTION, UcError, Uc, UC_ARCH_RISCV, UC_MODE_RISCV32, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
from unicorn.riscv_const import UC_RISCV_REG_PC, UC_RISCV_REG_SP, UC_RISCV_REG_X0
from xr_smoke import check, wire

BASE, TOP, RCU = 0x20002000, 0x20048000, 0x40023800
PORTS = (0x40004800, 0x40004400, 0x40011000)
PID, HAU, FLASH = 0x40022100, 0x4c060400, 0x08000000
U32 = struct.Struct('<I')


def run(image, port, version):
    cpu = Uc(UC_ARCH_RISCV, UC_MODE_RISCV32)
    for addr, size in [(BASE, TOP-BASE), (0x40000000, 0x24000),
                       (0x4c060000, 0x1000), (FLASH, 0x400000)]:
        cpu.mem_map(addr, size)
    cpu.mem_write(BASE, b'\xa5' * (TOP-BASE))
    cpu.mem_write(BASE, image)

    def get(addr):
        return U32.unpack(cpu.mem_read(addr, 4))[0]

    def put(addr, n):
        cpu.mem_write(addr, U32.pack(n & 0xffffffff))

    size = {b'I': 0x200000, b'M': 0x400000}.get(version, 0)
    pid = b'GD' + version + b'xxxxx'
    cpu.mem_write(PID, pid)
    put(RCU+0x8c, 2 << 30)  # A loader left USART0 using a 32 kHz clock.
    cpu.mem_write(PID+0x100, bytes([5, 24, 75, 255]) + bytes(60))
    source = bytes((i*17+7) & 255 for i in range(4099))
    cpu.mem_write(FLASH+size-len(source) if size else FLASH, source)
    span = struct.pack('<II', size-len(source) if size else 0, len(source))
    inbound, expected, outbound = deque(), bytearray(), bytearray()

    def request(op, args=b'', payload=b'', status=0):
        inbound.extend(wire(op,args))
        expected.extend(wire(op,payload,status))

    request(0)
    request(0x20, payload=U32.pack(0xffdc26b5)+pid)
    request(0x90, status=16)
    request(0x99, payload=bytes([24, 0, 75]) + bytes(61))
    request(7, U32.pack(2), status=1)
    request(7, U32.pack(0xffffffff), status=1)
    request(3, struct.pack('<II',size,1), status=2)
    if size:
        request(3, struct.pack('<II',size-5,5), source[-5:])
        request(0x8f,span,U32.pack(zlib.crc32(source)))
        for n in (1, 2, 3, 4, 55, 56, 64, len(source)):
            request(9,struct.pack('<II',size-len(source),n),hashlib.sha256(source[:n]).digest())
        # A stuck digest engine must give a transient error, leaving UART usable.
        request(9, span, status=1)
    request(7,U32.pack(1000000))
    request(0)
    message = bytearray()

    def read(m, access, addr, width, value, ctx):
        if addr == RCU:
            put(addr, get(addr) | (1 << 23))
        elif addr == RCU+8:
            put(addr, (get(addr) & ~12) | ((get(addr) & 3) << 2))
        elif addr-0x1c in PORTS:
            put(addr, 128 | (32 if inbound and addr-0x1c == port else 0))
        elif addr == port+0x24:
            put(addr,inbound.popleft())

    hashes = 0

    def write(m, access, addr, width, value, ctx):
        nonlocal hashes
        if addr-0x28 in PORTS:
            check(addr == port+0x28, 'wrong UART')
            outbound.append(value & 255)
            check(outbound[-1] == expected[len(outbound)-1], f'UART byte {len(outbound)} got {outbound[-1]} expected {expected[len(outbound)-1]}')
            if len(outbound) == len(expected):
                m.emu_stop()
        elif addr == HAU+4:
            message.extend(U32.pack(value))
        elif addr == HAU+8 and value & 0x100:
            hashes += 1
            if hashes == 9:
                put(HAU + 0x24, 8)
                return
            tail = (value & 31)//8
            if tail:
                check(not any(message[-4+tail:]), 'nonzero padding')
                del message[-4+tail:]
            words = struct.unpack('>8I',hashlib.sha256(message).digest())
            message.clear()
            for i, word in enumerate(words):
                put(HAU+(12+4*i if i<5 else 0x324+4*(i-5)),word)

    cpu.hook_add(UC_HOOK_MEM_READ, read, begin=0x40000000,end=0x40023fff)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write, begin=0x40000000,end=0x4c060fff)
    start = BASE
    # Unicorn's base RV32 CPU lacks GD32's cycle-counter and cache CSRs.
    # Interpret those two writes and unsupported RV32 bit-manipulation
    # instructions on illegal-instruction traps. The image is never modified.
    for step in range(50000):
        try:
            cpu.emu_start(start,0xffffffff,count=9000000)
            break
        except UcError as exc:
            if exc.errno != UC_ERR_EXCEPTION:
                raise
            pc = cpu.reg_read(UC_RISCV_REG_PC) - 4
            op = get(pc)
            rs1 = cpu.reg_read(UC_RISCV_REG_X0 + ((op >> 15) & 31))
            rs2 = cpu.reg_read(UC_RISCV_REG_X0 + ((op >> 20) & 31))
            rd = UC_RISCV_REG_X0 + ((op >> 7) & 31)
            bit = (op >> 20) & 31
            func = op & 0xfe00707f
            if func == 0x28001033:  # bset
                cpu.reg_write(rd, rs1 | (1 << (rs2 & 31)))
            elif func == 0x48001033:  # bclr
                cpu.reg_write(rd, rs1 & ~(1 << (rs2 & 31)))
            elif func == 0x08004033 and bit == 0:  # zext.h
                cpu.reg_write(rd, rs1 & 0xffff)
            elif func == 0x0a007033:  # maxu
                cpu.reg_write(rd, max(rs1, rs2))
            elif func in (0x0a004033, 0x0a005033, 0x0a006033):  # min, minu, max
                conv = lambda x: x - (1 << 32) if x >= (1 << 31) and func != 0x0a005033 else x
                result = (max if func == 0x0a006033 else min)(conv(rs1), conv(rs2))
                cpu.reg_write(rd, result & 0xffffffff)
            elif op & 0xfff0707f in (0x60401013, 0x60501013):  # sext.b, sext.h
                sign = 0x8000 if bit == 5 else 0x80
                cpu.reg_write(rd, ((rs1 & (sign-1)) - (rs1 & sign)) & 0xffffffff)
            elif func == 0x48001013:  # bclri
                cpu.reg_write(rd, rs1 & ~(1 << bit))
            elif func == 0x28001013:  # bseti
                cpu.reg_write(rd, rs1 | (1 << bit))
            elif func == 0x48005033:  # bext
                cpu.reg_write(rd, (rs1 >> (rs2 & 31)) & 1)
            elif func == 0x48005013:  # bexti
                cpu.reg_write(rd, (rs1 >> bit) & 1)
            elif func in (0x20002033, 0x20004033, 0x20006033):  # shNadd
                cpu.reg_write(rd, ((rs1 << ((op >> 13) & 3)) + rs2) & 0xffffffff)
            elif func == 0x40007033:  # andn
                cpu.reg_write(rd, rs1 & ~rs2)
            elif op == 0x3202f073:
                pass
            elif op & 0xfff07fff == 0x7cc01073:
                check(cpu.reg_read(UC_RISCV_REG_X0 + ((op >> 15) & 31)) == 13, 'cache control')
            else:
                raise RuntimeError(f'RV32 at {pc:#x}, instruction {op:#x}') from exc
            start=pc+4
    check(outbound == expected and not inbound, f'incomplete at {cpu.reg_read(UC_RISCV_REG_PC):#x}')
    check(TOP - 0x4000 <= cpu.reg_read(UC_RISCV_REG_SP) < TOP, 'stack')
    for p,hz in zip(PORTS,(80000000,80000000,160000000)):
        baud = 1000000 if p == port else 115200
        check(get(p+12) == (hz + baud//2)//baud, 'baud')
    print(f'GD32 PID {version.decode()}, port {port:#x}, {len(outbound)} UART bytes passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image',type=Path)
    img = gzip.decompress(parser.parse_args().image.read_bytes())
    for port in PORTS:
        for ver in (b'I', b'M', b'?'):
            run(img,port,ver)

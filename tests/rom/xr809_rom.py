"""Optional, offline XR809 v1 digest ABI check. Requires unicorn and the matching local ROM."""
import argparse
import hashlib
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_SP

ROM_SHA256 = '646ce060e9192af5cefdc1bf8672194602ea2fce1b7890a0c748325e9ea2b22a'
CTX, DATA, OUT, STACK, RETURN = 0x11008, 0x12000, 0x11108, 0x50000, 0x10000


def check(rom):
    if hashlib.sha256(rom).hexdigest() != ROM_SHA256:
        raise ValueError("Expected the reference XR809 v1 ROM capture")
    m = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    m.mem_map(0, 0x10000, UC_PROT_READ | UC_PROT_EXEC)
    m.mem_write(0, rom)
    m.mem_map(0x10000, STACK - 0x10000)
    m.reg_write(UC_ARM_REG_SP, STACK)

    def call(addr, *args):
        for i, value in enumerate(args):
            m.reg_write(UC_ARM_REG_R0 + i, value)
        m.reg_write(UC_ARM_REG_LR, RETURN | 1)
        m.emu_start(addr, RETURN, count=10_000_000)
        if m.reg_read(UC_ARM_REG_PC) != RETURN or m.reg_read(UC_ARM_REG_SP) != STACK:
            raise RuntimeError(f'bad return at {addr:#x}')

    guard = b'\x5a' * 8
    cases = [b'', b'abc'] + [bytes(i & 255 for i in range(n))
                               for n in (55, 56, 63, 64, 65, 255, 4096, 0x6001)]
    for message in cases:
        for step in (37, 0x6000):
            m.mem_write(CTX - 8, guard + b'\xa5' * 168 + guard)
            m.mem_write(OUT - 8, guard + bytes(32) + guard)
            call(0x0897, CTX, 0)
            for off in range(0, len(message), step):
                chunk = message[off:off + step]
                m.mem_write(DATA, chunk)
                call(0x08D1, CTX, DATA, len(chunk))
            call(0x093D, CTX, OUT)
            if m.mem_read(OUT - 8, 48) != guard + hashlib.sha256(message).digest() + guard:
                raise RuntimeError(f'bad digest or output overrun at length {len(message)} step {step}')
            if m.mem_read(CTX - 8, 8) != guard or m.mem_read(CTX + 168, 8) != guard:
                raise RuntimeError('168-byte context overrun')
    print(f'XR809 v1 ROM SHA256 passed {len(cases) * 2} streaming cases')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('rom', type=Path)
    check(parser.parse_args().rom.read_bytes())

"""Model the small loader-to-C startup sequences in the six non-Unicorn images.

The instruction forms are those emitted by the pinned cross toolchains.
This stops at the call into C. Unexpected instruction forms fail explicitly.
It is neither a general CPU emulator nor an execution of the C program.
"""
import gzip
from pathlib import Path
from struct import unpack_from
import sys


def nds32(code, chip):
    """Andes instruction words are big endian even with little-endian data."""
    if chip == 'TR6260':
        start, size, stack = 0x1c000, 0x8000, 0x223ff8
    else:
        assert chip == 'ECR6600'
        start, size, stack = 0x10000, 0x30000, 0x7f9f0
    assert 32 <= len(code) <= size
    # J +4, three SETHI/ORI pairs for gp, sp and the call destination,
    # then JRAL lp,r15. Model the register writes up to that call.
    jump, *pairs, call = unpack_from('>8I', code)
    assert jump == 0x48000002 and call == 0x4be03c01
    regs = {}
    for slot, reg in enumerate((29, 31, 15)):
        hi, lo = pairs[2*slot:2*slot+2]
        assert hi >> 20 == 0x460 | reg
        assert lo >> 15 == (0x58 << 9) | (reg << 5) | reg
        regs[reg] = ((hi & 0xfffff) << 12) | (lo & 0x7fff)
    regs[30] = start + 32
    dest = regs[call >> 10 & 31]
    assert start <= regs[29] < start + size
    assert regs[31] == stack and not stack % 8
    assert regs[30] <= dest < start + len(code) and not dest % 2
    return f'sp={stack:#x} gp={regs[29]:#x} C entry={dest:#x}'


def csky(code):
    """Check the CK804 vector table, decode LRW literals and simulate BSS clear."""
    base = 0x20004000
    entry, *defaults = unpack_from('<64I', code)
    assert entry == base + 256 and set(defaults) == {entry + 32}
    pc = entry - base
    ins = unpack_from('<17H', code, pc)

    def lrw(slot, reg):
        op = ins[slot]
        assert op & 0xfce0 == 0x1000 | (reg << 5)
        displacement = ((op >> 3 & 0x60) | (op & 31)) * 4
        literal = (pc + 2*slot + displacement) & ~3
        return unpack_from('<I', code, literal)[0]

    assert ins[1:3] == (0xc000, 0x6420) and lrw(0, 0) == 0xe0000200  # mtcr psr
    sp = lrw(3, 0)
    assert ins[4] == 0x6f83 and sp == 0x20047ff0  # mov sp,r0
    first, end = lrw(5, 1), lrw(6, 2)
    assert base + len(code) <= first < end <= 0x20048000 - 8192 and not (first | end) & 3
    # movi, cmpne, bf, st.w, addi and br. Require exactly the loop at start.S.
    assert ins[7:13] == (0x3000, 0x6486, 0x0c04, 0xb100, 0x2103, 0x07fc)
    buf = bytearray([0xa5]) * (end - first + 8)
    r1 = first
    while r1 != end:
        index = r1 - first + 4
        buf[index:index+4] = bytes(4)
        r1 += 1 + (ins[11] & 31)
    assert not any(buf[4:-4]) and buf[:4] == buf[-4:] == bytes([0xa5]) * 4
    # BSR is encoded as two little-endian halfwords with the high one first.
    op = (ins[13] << 16) | ins[14]
    assert op >> 26 == 0x38 and ins[15:] == (0x0400, 0x0400)
    dest = entry + 26 + ((op & 0x3ffffff) << 1)
    assert entry + 52 <= dest < base + len(code)
    return f'sp={sp:#x} BSS={end-first} bytes C entry={dest:#x}'


def verify(root):
    for name in ('W800', 'TR6260', 'ECR6600'):
        for variant in ('', 'minimal'):
            file = root / variant / (name + '_Stub.bin')
            image = gzip.decompress(file.read_bytes())
            if name == 'W800':
                result = csky(image[64:])
            else:
                result = nds32(image[64:] if name == 'TR6260' else image, name)
            print(name, variant or 'full', 'startup model passed', result)


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run with assertions enabled')
    verify(Path(sys.argv[1]))

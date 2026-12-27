"""Execute the pin-routing helpers from known XR ROMs with synthetic registers."""
import argparse
from hashlib import sha256
from pathlib import Path
from struct import pack, unpack
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_THUMB, UC_MODE_MCLASS, UC_PROT_READ, UC_PROT_EXEC
from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_SP

# SHA256, family, SIP_TEST_MAP routine (if present), SPI0 pin helper
ROMS = {
    '646ce060e9192af5cefdc1bf8672194602ea2fce1b7890a0c748325e9ea2b22a': ('XR809', None, 0x2770),
    'e1d8a092f541d03fa4f870c5644cf07ca4fdbcf45dbc622da0a41d300deb01ab': ('XR872', 0x3f10, 0x2e26),
    'f8a4faf594463d24d1847026cd846748da249e2f93b082f12fd636782bafc9c8': ('XR872AT', 0x3ebc, 0x2e12),
    'da4cb535c26870342d484c8ce4dd10c75f4b1635bc6dc44d2035570bd414d366': ('XR806', 0x32bc, 0x287a),
}
PB, DRIVE, PULL = 0x40050024, 0x40050038, 0x40050040
PACKAGE, TEST, APBS, DEV = 0x40040214, 0x4000a044, 0x4004045c, 0x40040034
STACK, STOP = 0x230000, 0x210000


def check(rom):
    name, routing, pins = ROMS[sha256(rom).hexdigest()]
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    cpu.mem_map(0, len(rom), UC_PROT_READ | UC_PROT_EXEC)
    cpu.mem_write(0, rom)
    cpu.mem_map(0x200000, 0x60000)
    cpu.mem_map(0x40000000, 0x51000)
    cpu.reg_write(UC_ARM_REG_SP, STACK)

    def call(address, arg):
        cpu.reg_write(UC_ARM_REG_LR, STOP | 1)
        cpu.reg_write(UC_ARM_REG_R0, arg)
        cpu.emu_start(address | 1, STOP, count=10000)
        assert cpu.reg_read(UC_ARM_REG_PC) == STOP and cpu.reg_read(UC_ARM_REG_SP) == STACK
        return cpu.reg_read(UC_ARM_REG_R0)

    def put(addr, value):
        cpu.mem_write(addr, pack('<I', value))

    def get(addr):
        return unpack('<I', cpu.mem_read(addr, 4))[0]

    for sip in (0, 2):
        put(PACKAGE, sip)
        put(TEST, 0)
        put(PB, 0x22)
        put(PB+4, 0)
        put(DRIVE, 0)
        put(PULL, 0)
        if routing is not None:
            call(routing, 1)
            if sip:
                assert get(TEST) == 0x429d0001
                assert get(PB) == 0x55555522 and get(PB+4) == 0x222222
            call(routing, 0)
            if sip:
                assert get(TEST) == 0x429d0000
                assert get(PB) == 0x77777722 and get(PB+4) == 0x777777
            else:
                assert get(TEST) == 0 and get(PB) == 0x22 and get(PB+4) == 0
        call(pins, 0)
        first = 10 if sip else 4
        assert get(PB) & 0xff == 0x22
        mux = get(PB) | (get(PB+4) << 32)
        assert (mux >> (4*first)) & 0xffff == (0x3333 if sip else 0x2222)
        assert (get(DRIVE) >> (2*first)) & 0xff == (0x55 if name == 'XR809' else 0xaa)
        for i in [first-2, first-1, first+2] + ([14, 15] if sip and name == 'XR809' else []):
            assert (get(PULL) >> (2*i)) & 3 == 1
    if name == 'XR806':
        for m in range(8):
            for n in range(16):
                put(DEV, (m << 8) | n)
                put(APBS, 1 << 24)
                assert call(0x3316, 0) == 960000000 // ((m + 4) * (n + 1))
    print(f'{name} ROM GPIO, pull-up, drive and routing checks passed')


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Assertions required')
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('roms', nargs='+', type=Path)
    for path in parser.parse_args().roms:
        check(path.read_bytes())

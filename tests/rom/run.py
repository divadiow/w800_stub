"""Run offline CPU tests against a complete artifact and local reference ROMs.

Example: python3 tests/rom/run.py build/all /path/to/roms/*.bin
Names do not matter. Supply all ten reference captures for the combined run.
Individual scripts can also run on subsets. No serial access or downloads.
"""
import argparse
from hashlib import sha256
from pathlib import Path
import subprocess
import sys
import tempfile

import legacy_rom
import xr_pins

HERE = Path(__file__).resolve().parent


def run(script, *args):
    subprocess.run([sys.executable, HERE / (script + '.py'), *args], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('images', type=Path)
    parser.add_argument('roms', nargs='+', type=Path)
    args = parser.parse_args()
    required = dict(legacy_rom.ROM_HASHES)
    required.update({v[0]: k for k, v in xr_pins.ROMS.items()})
    files = {sha256(p.read_bytes()).hexdigest(): p.resolve() for p in args.roms}
    missing = [name for name, digest in required.items() if digest not in files]
    if missing:
        parser.error('Missing matching ROMs for ' + ', '.join(missing))
    with tempfile.TemporaryDirectory() as tmp:
        roms = Path(tmp)
        for name, digest in required.items():
            (roms / (name + '.bin')).symlink_to(files[digest])
        run('startup', args.images)
        run('legacy_rom', *(files[h] for h in legacy_rom.ROM_HASHES.values()))
        run('xr_pins', *(files[h] for h in xr_pins.ROMS))
        run('xr809_rom', roms / 'XR809.bin')
        run('legacy_smoke', args.images, roms, '--opl-fault')
        run('rtl_smoke', args.images, roms, '--rom-only')
        run('rtl_smoke', args.images, roms)
        run('rtl_bd_smoke', args.images)
        run('rtl_e_smoke', args.images)
        for variant in ('', 'minimal'):
            folder = args.images / variant
            run('gd_smoke', folder / 'GD32VW553_Stub.bin')
            for chip in ('XR806', 'XR809', 'XR872'):
                capture = ['--rom', roms / (chip + '.bin')] if chip != 'XR872' else []
                run('xr_smoke', chip, folder / (chip + '_Stub.bin'), '--xmodem', *capture)
                run('xr_smoke', chip, folder / (chip + '_Stub.bin'), '--xmodem', '--supplement', *capture)
    print('Completed 28 packaged images and checks of ten ROM captures')


if __name__ == '__main__':
    main()

"""Trace C function entries under tests/run.sh using an isolated source copy.

Run from the project root as python3 tests/native_coverage.py > coverage.csv.
The traced files are production C files in src and platforms, plus rtl_kv.
Duplicate conditional definitions are separate rows. A missing hit can mean
an inactive definition, a substitution, inlining in a separate implementation,
or an unexercised function. This counts neither headers, assembly, vendor ROM
nor execution in external emulators, and does not imply branch coverage.
"""
from pathlib import Path
import csv
import os
import re
import shutil
import subprocess
import sys
import tempfile

# Match definitions in this project's C style, excluding declarations and
# variables. Keep the function signature intact so sed fixtures still work.
DEF = re.compile(r'^(?:__attribute__\(\(used\)\) )?(?:(?:static|inline|const|extern|__inline__)\s+)*(?:[A-Za-z_]\w*\s*\**\s+\**)(\w+)\s*\([^;{}]*?\)\s*\{', re.M)

def trace(path, rel, entries):
    src = path.read_text(encoding='latin1')
    def stamp(match):
        name = match[1]
        line = 1 + src.count('\n', 0, match.start())
        idx = len(entries)
        entries.append((rel, line, name))
        code = f'do {{ static int _seen; if(!_seen) {{ extern int dprintf(int, const char*, ...); _seen = 1; dprintf(2, "NATIVE_ENTRY {idx}\\n"); }} }} while(0);'
        return match[0] + ' ' + code
    path.write_text(DEF.sub(stamp, src), encoding='latin1')

def main():
    source = Path.cwd()
    if not (source / 'tests/run.sh').exists():
        raise SystemExit('Run from the root of the stub repository')
    if os.getenv('FILTER'):
        raise SystemExit('Unset FILTER to include all target profiles')
    entries = []
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp) / 'stub'
        shutil.copytree(source, work, ignore=shutil.ignore_patterns('.git', 'build', 'nds32le-elf', 'csky', '*.tar.*', '__pycache__'))
        for folder in ['platforms', 'src', 'third_party/rtl_kv']:
            for path in sorted((work / folder).rglob('*.c')):
                trace(path, path.relative_to(work), entries)
        print(f'Instrumented {len(entries)} definitions', file=sys.stderr)
        proc = subprocess.Popen(['bash', 'tests/run.sh'], stdout=sys.stderr,
                                stderr=subprocess.PIPE, text=True, cwd=work)
        hits = set()
        for line in proc.stderr:
            match = re.fullmatch(r'NATIVE_ENTRY (\d+)\n',line)
            if match:
                hits.add(int(match[1]))
            else:
                print(line, end='', file=sys.stderr)
        if proc.wait():
            raise SystemExit('Native suite failed')
    writer = csv.writer(sys.stdout, lineterminator='\n')
    writer.writerow(['source','line','function','native_entry_observed'])
    for i, row in enumerate(entries):
        writer.writerow([*row, 'yes' if i in hits else 'no'])
    print(f'Observed {len(hits)}/{len(entries)} definitions in the native suite',file=sys.stderr)

if __name__ == '__main__':
    main()

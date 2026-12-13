#!/usr/bin/env python3
"""Exercise translated memory bounds/lifetime and exact source adaptations."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
from adapt_gc_memory_reads import adapt

ROOT = Path(__file__).resolve().parents[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--decomp-dir', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    sites = []
    for rel, count in (('main_loop/memcard_mkb2', 3), ('main_loop/perf', 1), ('main_loop/render', 1), ('sel_ngc/sel_ngc_option', 1)):
        source = args.decomp_dir / f'src/{rel}.c'
        data = source.read_bytes()
        output = adapt(data, count)
        assert b'0x800000F8' not in output
        assert output.count(b'smbita_gc_bus_clock()') == count
        assert output.removeprefix(b'#include "gc_memory.h"\n').replace(b'smbita_gc_bus_clock()', b'*(u32 *)0x800000F8') == data
        try:
            adapt(data, count + 1)
        except ValueError:
            pass
        else:
            raise AssertionError('Source-drift guard accepted wrong call count')
        sites.append({'source': str(source), 'clock_reads': count, 'unrelated_bytes_exact': True})
    with tempfile.TemporaryDirectory(prefix='smbita-memory-') as folder:
        binary = Path(folder) / 'check'
        subprocess.run(['cc', '-std=c11', '-O1', '-g', '-fsanitize=address,undefined',
            '-I', str(ROOT / 'src'), str(ROOT / 'tools/memory_test.c'), str(ROOT / 'src/gc_memory.c'),
            '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    result = {'scope': 'Host sanitized memory/byte-transform checks; native allocation still needs emulator/hardware execution',
        'memory_bounds_lifetime': 'passed', 'sites': sites}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()

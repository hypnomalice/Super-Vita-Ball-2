#!/usr/bin/env python3
"""Host-check reused C math/stick/disc code against an independent disc read.

Reads the player's disc without extracting assets or modifying the game folder.
This is a host test; it does not execute the ARM binary or prove Vita speed.
"""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[1]


def disc_reference(path):
    with path.open('rb') as disc:
        header = disc.read(0x440)
        if header[:8] != b'GM2E8P\0\0' or struct.unpack_from('>I', header, 0x1c)[0] != 0xc2339f3d:
            raise ValueError('Expected USA disc0 revision0')
        offset, size = struct.unpack_from('>II', header, 0x424)
        disc.seek(offset)
        fst = disc.read(size)
        count = struct.unpack_from('>I', fst, 8)[0]
        if len(fst) != size or count * 12 > size:
            raise ValueError('Truncated FST')
        parents = []
        for index in range(1, count):
            while parents and index >= parents[-1][0]:
                parents.pop()
            raw, at, length = struct.unpack_from('>III', fst, index * 12)
            name_at = count * 12 + (raw & 0xffffff)
            name = fst[name_at:fst.index(b'\0', name_at)].decode('ascii')
            if raw >> 24:
                parents.append((length, name))
            elif 0 < length <= 1048576:
                disc.seek(at)
                data = disc.read(length)
                if len(data) != length:
                    raise ValueError('Truncated sample file')
                return '/'.join([p[1] for p in parents] + [name]), length, zlib.crc32(data), count
    raise ValueError('No bounded disc sample found')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--pc-dir', type=Path, required=True)
    ap.add_argument('--iso', type=Path, required=True)
    ap.add_argument('--out', type=Path, required=True)
    args = ap.parse_args()
    cc = shutil.which('cc')
    if not cc:
        raise ValueError('Host C compiler required')
    pc = args.pc_dir.resolve()
    sample, size, crc, count = disc_reference(args.iso)
    detmath = sorted((pc / 'src/detmath').glob('*.c')) + sorted((pc / 'src/detmath/fdlibm').glob('*.c'))
    assets = [pc / f'src/assets/{name}.c' for name in ('iso', 'gamedata', 'disc_icon')]
    common = ['-std=c11', '-O2', '-ffp-contract=off', '-D_GNU_SOURCE=1', '-I', str(pc / 'include'), '-I', str(ROOT / 'src')]
    with tempfile.TemporaryDirectory(prefix='smbita-core-') as folder:
        tmp = Path(folder)
        objects = []
        native=[ROOT/f'src/{name}.c' for name in ('core_probe','gc_memory','runtime_probe','vita_input','gx_hfr_60','gc_clock')]
        common+=['-D_POSIX_C_SOURCE=200809L','-I',str(pc/'src/render')]
        for source in detmath + assets + [pc / 'src/input/gc_stick.c'] + native:
            obj = tmp / f'{len(objects)}.o'
            extra = ['-fno-builtin', '-fno-math-errno'] if source in detmath else []
            subprocess.run([cc, *common, *extra, '-c', str(source), '-o', str(obj)], check=True)
            objects.append(str(obj))
        probe = tmp / 'core-probe'
        subprocess.run([cc, *common, str(ROOT / 'tools/core_host_probe.c'), *objects, '-lm', '-o', str(probe)], check=True)
        output = subprocess.check_output([str(probe), str(args.iso), sample, str(size), f'{crc:x}', str(count)], text=True)
        stick = tmp / 'stick-test'
        subprocess.run([cc, *common, str(pc / 'tools/stick_test/stick_test.c'), str(pc / 'src/input/gc_stick.c'), '-lm', '-o', str(stick)], check=True)
        stick_output = subprocess.check_output([str(stick)], text=True)
    result = {'scope': 'Host execution only; not ARM runtime, visual or performance approval',
        'disc_id': 'GM2E8P', 'fst_entries': count, 'sample': sample, 'sample_size': size,
        'sample_crc32': f'{crc:08x}', 'core_output': output, 'upstream_stick_output': stick_output}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result))


if __name__ == '__main__':
    main()

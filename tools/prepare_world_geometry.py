#!/usr/bin/env python3
"""Prepare rigid GMA vertex streams from a local game disc for offline renderer development.

Version 1 stores direct position, normal, colour and UV attributes in GX attribute
order. Numbers are little-endian floats and colours are RGBA bytes. Rows retain
model, shape, face and primitive order; consumers supply live transforms and materials.
Each archive is independent and identified by its original SHA-256.
"""
import argparse
import hashlib
import math
import struct
from pathlib import Path
from tempfile import NamedTemporaryFile

from build_texture_cache import fst


HEADER = struct.Struct("<4sI32sII")
ROW = struct.Struct("<8I")  # model, shape, face, original DL offset, primitive, attrs, vertex count, payload offset


def word(data, offset):
    return struct.unpack_from(">I", data, offset)[0]


def decode_list(data, start, size, attrs):
    """Return complete primitive streams or None when the reference path owns this list."""
    if attrs & 0x1ff or not attrs & (1 << 9) or attrs >> 21:
        return None
    fields = [bit for bit in range(9, 21) if attrs & (1 << bit)]
    end = start + size
    commands = []
    pos = start
    while pos < end:
        command = pos
        op = data[pos]
        pos += 1
        if op == 0:
            continue
        prim, fmt = op & 0xf8, op & 7
        if prim not in (0x80, 0x90, 0x98, 0xa0) or fmt > 1:
            return None
        if pos + 2 > end:
            raise ValueError("Truncated GX primitive header")
        count, = struct.unpack_from(">H", data, pos)
        pos += 2
        layout = []
        for bit in fields:
            if bit in (11, 12):
                layout.append(("4B", 1))
            else:
                components = 3 if bit < 11 else 2
                fixed = fmt == 1 and bit <= 15
                layout.append((str(components) + ("h" if fixed else "f"),
                               (16384 if bit == 10 else 8192) if fixed else 1))
        src = struct.Struct(">" + "".join(code for code, _ in layout))
        dest = struct.Struct("<" + "".join(code.replace("h", "f") for code, _ in layout))
        stop = pos + count * src.size
        if stop > end:
            raise ValueError("GX primitive exceeds its display list")
        divisors = [scale for code, scale in layout for _ in range(int(code[:-1]))]
        output = bytearray(count * dest.size)
        for i, values in enumerate(src.iter_unpack(memoryview(data)[pos:stop])):
            values = [v / scale if scale != 1 else v for v, scale in zip(values, divisors)]
            if not all(map(math.isfinite, values)):
                return None
            dest.pack_into(output, i * dest.size, *values)
        if count:
            commands.append((command, prim, count, output))
        pos = stop
    return commands


def prepare(data):
    rows, payload = [], bytearray()
    models, base = struct.unpack_from(">II", data)
    if not 8 + models * 8 <= base <= len(data):
        raise ValueError("Invalid GMA directory")
    for model in range(models):
        rel = word(data, 8 + model * 8)
        if rel == 0xffffffff:
            continue
        m = base + rel
        if data[m:m+4] != b"GCMF":
            raise ValueError("Invalid GMA model")
        if word(data, m+4) & 0x1c:
            continue
        opaque, = struct.unpack_from(">H", data, m+26)
        shape = m + word(data, m+32)
        for index in range(opaque):
            attrs, flags = word(data, shape+28), data[shape+19]
            cursor = shape + 96
            lists = []
            for face in (0, 1):
                if flags & (1 << face):
                    size = word(data, shape+40+4*face)
                    lists.append((face, cursor, size))
                    cursor += size
            if flags & 12:
                cursor += 32 + word(data, cursor+8) + word(data, cursor+12)
            if cursor > len(data):
                raise ValueError("GMA shape exceeds archive")
            shape = cursor
            if flags not in (1, 2, 3):
                continue
            faces = [(face, decode_list(data, off, size, attrs)) for face, off, size in lists]
            if any(commands is None for _, commands in faces):
                continue
            for face, commands in faces:
                for off, prim, count, stream in commands:
                    rows.append(ROW.pack(model, index, face, off, prim, attrs, count, len(payload)))
                    payload.extend(stream)
    header = HEADER.pack(b"GWG1", 1, hashlib.sha256(data).digest(), len(rows), len(payload))
    return header + b"".join(rows) + payload, len(rows)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("out", type=Path)
    cli.add_argument("archives", nargs="+", help="Disc paths, e.g. stage/st228.gma bg/bg_wha2.gma")
    args = cli.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    with args.iso.open("rb") as image:
        files = fst(image)
        for name in args.archives:
            if name not in files or not name.endswith(".gma"):
                cli.error(f"Unknown GMA archive {name}")
            offset, size = files[name]
            image.seek(offset)
            data = image.read(size)
            if len(data) != size:
                raise ValueError("Incomplete disc read")
            packed, count = prepare(data)
            target = args.out / (name.replace("/", "_") + ".gwg")
            with NamedTemporaryFile(dir=args.out, delete=False) as tmp:
                temporary = Path(tmp.name)
            try:
                temporary.write_bytes(packed)
                temporary.replace(target)
            finally:
                temporary.unlink(missing_ok=True)
            print(f"{name}: {count} primitives, {len(packed)} bytes")


if __name__ == "__main__":
    main()

"""Verify every prepared vertex by recreating its original GameCube attribute bytes."""
import argparse
import hashlib
import struct
from pathlib import Path

from build_texture_cache import fst
from prepare_world_geometry import HEADER, ROW


def check(packed, original):
    magic, version, digest, count, size = HEADER.unpack_from(packed)
    start = HEADER.size + count * ROW.size
    assert (magic, version, digest) == (b"GWG1", 1, hashlib.sha256(original).digest())
    assert start + size == len(packed)
    end = start
    previous = None
    vertices = 0
    for model, shape, face, offset, prim, attrs, n, payload in ROW.iter_unpack(packed[HEADER.size:start]):
        assert start + payload == end and n > 0
        key = (model, shape, face, offset)
        assert previous is None or previous < key
        previous = key
        opcode, orig_count = struct.unpack_from(">BH", original, offset)
        assert (opcode & 0xf8, orig_count) == (prim, n)
        pos = offset + 3
        for _ in range(n):
            for bit in range(9, 21):
                if not attrs & (1 << bit):
                    continue
                if bit in (11,12):
                    assert packed[end:end+4] == original[pos:pos+4]
                    end += 4
                    pos += 4
                    continue
                components = 3 if bit in (9,10) else 2
                values = struct.unpack_from(f"<{components}f", packed, end)
                end += 4 * components
                if opcode & 7 and bit <= 15:
                    scale = 16384 if bit == 10 else 8192
                    data = struct.pack(f">{components}h", *(round(x * scale) for x in values))
                else:
                    data = struct.pack(f">{components}f", *values)
                assert original[pos:pos+len(data)] == data
                pos += len(data)
        vertices += n
    assert end == len(packed)
    return vertices


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("prepared", type=Path)
    cli.add_argument("archives", nargs="+")
    args = cli.parse_args()
    with args.iso.open("rb") as image:
        directory = fst(image)
        for name in args.archives:
            offset, size = directory[name]
            image.seek(offset)
            packed = (args.prepared / (name.replace("/", "_") + ".gwg")).read_bytes()
            print(name, check(packed, image.read(size)), "vertices verified")

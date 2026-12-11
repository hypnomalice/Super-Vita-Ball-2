"""Prepare optional native geometry caches for a player's local disc."""
import argparse
import struct
import zlib
from pathlib import Path
from build_texture_cache import fst, write_cache
from prepare_world_geometry import decode_list, word


def triangles(primitive, count):
    if primitive == 0x90:
        for i in range(0, count - 2, 3):
            yield i, i+1, i+2
    elif primitive == 0x98:
        for i in range(count - 2):
            yield (i+1, i, i+2) if i & 1 else (i, i+1, i+2)
    elif primitive == 0xa0:
        for i in range(1, count - 1):
            yield 0, i, i+1
    elif primitive == 0x80:
        for i in range(0, count - 3, 4):
            yield i, i+1, i+2
            yield i, i+2, i+3


def pack_shape(data, double, faces, attrs):
    # First ABI admits explicit position/normal and at most one explicit UV.
    # Leave other layouts, per-vertex colours and callbacks on the live GX path.
    if attrs not in (0x600, 0x2600):
        return b""
    out = bytearray()
    for face, offset, size in faces:
        commands = decode_list(data, offset, size, attrs)
        if commands is None:
            return b""
        for _, primitive, count, stream in commands:
            if primitive == 0x80 and not double:
                return b""  # GX quads override face culling.
            verts = []
            for vertex in struct.iter_unpack("<8f" if attrs == 0x2600 else "<6f", stream):
                uv = vertex[6:] or (-1., -1.)
                verts.append(struct.pack("<16f", *vertex[:6], 1., 1., 1., 1., *uv, 0., 0., 0., 0.))
            for a, b, c in triangles(primitive, count):
                if face and not double:
                    a, b = b, a
                out.extend(verts[a] + verts[b] + verts[c])
    return out


def build(data, stage, vertex_limit=None):
    count, base = struct.unpack_from(">II", data)
    models, shapes, raw, vertices = [], [], bytearray(), bytearray()
    for model in range(count):
        first = len(shapes)
        rel = word(data, 8 + model * 8)
        m = base + rel
        if rel != 0xffffffff and data[m:m+4] == b"GCMF" and not word(data, m+4) & 28:
            p = m + word(data, m+32)
            for _ in range(struct.unpack_from(">H", data, m+26)[0]):
                bits, attrs = data[p+19], word(data, p+28)
                double = int(bool(word(data, p) & 2))
                cursor = p + 96
                faces = []
                for face in (0, 1):
                    if bits & (1 << face):
                        size = word(data, p+40+4*face)
                        faces.append((face, cursor, size))
                        cursor += size
                if bits & 12:
                    cursor += 32 + word(data, cursor+8) + word(data, cursor+12)
                if cursor > len(data):
                    raise ValueError("GMA display list exceeds archive")
                stream = pack_shape(data, double, faces, attrs) if bits in (1,2,3) else b""
                if vertex_limit is not None and len(vertices)+len(stream)>vertex_limit*64:
                    stream=b""
                source = data[p+96:cursor] if stream else b""
                a, b = (word(data, p+40+4*i) if bits & (1<<i) else 0 for i in range(2))
                shapes.append((attrs, bits, double, a, b, len(raw), len(vertices)//64, len(stream)//64))
                raw.extend(source)
                vertices.extend(stream)
                p = cursor
        models.append((first,len(shapes)-first))
    raw.extend(bytes(-len(raw) % 4))
    body = (b"".join(struct.pack("<2I", *row) for row in models)
            + b"".join(struct.pack("<8I", *row) for row in shapes) + raw + vertices)
    header = struct.pack("<4s5I", b"NWP1", stage, count, len(shapes), len(raw), len(vertices)//64)
    return header + struct.pack("<I", zlib.crc32(body)) + body, sum(bool(s[-1]) for s in shapes), len(shapes)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("iso", type=Path)
    cli.add_argument("stage", type=int)
    cli.add_argument("out", type=Path, help="Output file, or output directory with --also")
    cli.add_argument("--also", type=int, nargs="+", metavar="STAGE",
                     help="Prepare multiple stages in one operation")
    args = cli.parse_args()
    stages = list(dict.fromkeys([args.stage, *(args.also or [])]))
    if any(not 1 <= stage <= 999 for stage in stages):
        cli.error("Stage IDs must be between 1 and 999")
    with args.iso.open("rb") as image:
        files = fst(image)
        for stage in stages:
            key = f"stage/st{stage:03}.gma"
            if key not in files:
                print(f"{stage:03}: no stage GMA in this disc")
                continue
            offset, size = files[key]
            image.seek(offset)
            result, accepted, shapes = build(image.read(size), stage)
            models, _, raw, verts = struct.unpack_from("<4I", result, 8)
            if not (0 < models <= 4096 and 0 < shapes <= 8192 and raw <= 0x400000 and
                    0 < verts <= 65536):
                print(f"{stage:03}: no cache within the Vita loader limits")
                continue
            path = args.out
            if args.also:
                path.mkdir(parents=True, exist_ok=True)
                path = path / f"world-{stage:03}.nwp"
            write_cache(path, result)
            print(f"{stage:03}: {accepted}/{shapes} rigid opaque shapes, {len(result)} bytes")

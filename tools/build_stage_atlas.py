#!/usr/bin/env python3
"""Build an optional, opaque native stage atlas from a locally supplied disc.

The atlas packs each texture with gutters for its authored addressing mode.
Cutouts, special materials and models whose complete opaque pass cannot be
represented remain on the original renderer.
"""

import argparse
import math
import struct
import zlib
from pathlib import Path
from tempfile import TemporaryDirectory

from build_texture_cache import fst, raw_bytes, write_cache
from build_world_packets import build
from prepare_world_geometry import word
from texture_cache_codec import compile_codec


HEADER = struct.Struct("<4s7I")
SPAN = struct.Struct("<3I")
VERTEX = struct.Struct("<16f")
LIMIT = 2048
GUTTER = 2
MIP_LEVELS = 4
MIP_GUTTER = 1 << (MIP_LEVELS - 1)


def texels(x, size, wrap):
    if wrap == 0:
        return min(max(x, 0), size - 1)
    if wrap == 1:
        return x % size
    x %= 2 * size
    return min(x, 2 * size - x - 1)


def texture_from_tpl(tpl, index, decode):
    if index >= word(tpl, 0) or 4 + (index + 1) * 16 > len(tpl):
        return None
    fmt, offset, width, height = struct.unpack_from(">IIHH", tpl, 4 + 16 * index)
    size = raw_bytes(width, height, fmt)
    if not size or offset + size > len(tpl):
        return None
    rgba = decode(tpl[offset:offset + size], width, height, fmt)
    if any(alpha != 255 for alpha in rgba[3::4]):
        return None
    return width, height, rgba


def source_material(gma, model, shape, attrs, textures, tpl, decode):
    flags = word(gma, shape)
    if (attrs != 0x2600 or gma[shape + 17] != 255 or gma[shape + 18] != 1
            or flags & 0x1e0):
        return None
    layer = struct.unpack_from(">H", gma, shape + 22)[0]
    if layer >= struct.unpack_from(">H", gma, model + 24)[0]:
        return None
    entry = model + 64 + 32 * layer
    state, index = struct.unpack_from(">IH", gma, entry)
    if state & 0x12a003 or gma[entry + 19] not in (0, 0x30, 0x40, 0x50):
        return None
    if index not in textures:
        textures[index] = texture_from_tpl(tpl, index, decode)
    wrap = (state >> 2) & 3, (state >> 4) & 3
    if textures[index] is None or 3 in wrap:
        return None
    color = tuple(gma[shape + 4:shape + 7]) if flags & 8 else (255, 255, 255)
    return index, wrap, color, bool(flags & 1)


def footprint(vertices, width, height):
    axes = []
    for offset, dim in zip((10, 11), (width, height)):
        coords = [v[offset] for v in vertices]
        lo = math.floor(min(coords) * dim)
        hi = math.ceil(max(coords) * dim)
        # Clamped triangles still interpolate across the input domain.
        # Retain its full footprint so they reach the same clamp boundary.
        if hi - lo + 2 * GUTTER + 1 > LIMIT:
            return None
        axes.append((lo - GUTTER, hi - lo + 2 * GUTTER + 1))
    return axes[0], axes[1]


def place_tiles(tiles, alignment):
    # Deterministic shelf packing. Sorting tall tiles first keeps wasted
    # space small without changing the authored draw order.
    x = y = shelf = right = 0
    placed = {}
    for key in sorted(tiles, key=lambda key: (-key[3][1], -key[2][1], key)):
        width, height = key[2][1], key[3][1]
        width = (width + alignment - 1) & ~(alignment - 1)
        height = (height + alignment - 1) & ~(alignment - 1)
        if x + width > LIMIT:
            y += shelf
            x = shelf = 0
        if y + height > LIMIT:
            return None
        placed[key] = (x, y)
        x += width
        right = max(right, x)
        shelf = max(shelf, height)
    pot = lambda size: 1 << (max(1, size) - 1).bit_length()
    return placed, pot(right), pot(y + shelf)


def compile_atlas(gma, tpl, stage, decode, bake_wrap=False, encode_mips=None):
    packet, _, _ = build(gma, stage)
    models, shapes, raw_size = struct.unpack_from("<3I", packet, 8)
    model_rows = []
    ranges = list(struct.iter_unpack("<2I", packet[28:28 + 8 * models]))
    shape_start = 28 + 8 * models
    shape_rows = list(struct.iter_unpack("<8I", packet[shape_start:shape_start + 32 * shapes]))
    geo = memoryview(packet)[shape_start + 32 * shapes + raw_size:]
    source_base = word(gma, 4)
    textures, encoded = {}, []
    mipmapped = encode_mips is not None and not bake_wrap
    gutter = MIP_GUTTER if mipmapped else GUTTER
    alignment = MIP_GUTTER if mipmapped else 1
    for model_id, (start, count) in enumerate(ranges):
        relative = word(gma, 8 + 8 * model_id)
        batch = []
        if count >= 2 and relative != 0xffffffff:
            model = source_base + relative
            shape = model + word(gma, model + 32)
            for row in shape_rows[start:start + count]:
                attrs, flags, two_sided, a, b, raw, first, size = row
                material = source_material(gma, model, shape, attrs, textures, tpl, decode)
                if not size or material is None:
                    batch.clear()
                    break
                index, wrap, color, unlit = material
                width, height, _ = textures[index]
                vertices = list(VERTEX.iter_unpack(geo[first * VERTEX.size:(first + size) * VERTEX.size]))
                extent = footprint(vertices, width, height) if bake_wrap else (
                    (-gutter, width + 2 * gutter), (-gutter, height + 2 * gutter))
                if extent is None or (batch and batch[0][4] != two_sided):
                    batch.clear()
                    break
                tile = (index, wrap, *extent)
                batch.append((tile, vertices, color, unlit, two_sided))
                shape += 96 + a + b
        encoded.append(batch)
    tiles = set()
    for model_id in sorted(range(len(encoded)), key=lambda index: -len(encoded[index])):
        batch = encoded[model_id]
        new_tiles = tiles | {record[0] for record in batch}
        if new_tiles != tiles and not place_tiles(new_tiles, alignment):
            encoded[model_id] = []
        else:
            tiles = new_tiles
    if not tiles:
        return None, 0, 0
    positions, width, height = place_tiles(tiles, alignment)
    pixels = bytearray(b"\xff" * width * height * 4)
    for tile, (x, y) in positions.items():
        index, wrap, (lo_x, w), (lo_y, h) = tile
        source_w, source_h, tex = textures[index]
        columns = [texels(lo_x + i, source_w, wrap[0]) * 4 for i in range(w)]
        for top in range(h):
            row = texels(lo_y + top, source_h, wrap[1]) * source_w * 4
            line = b"".join(tex[row + col:row + col + 4] for col in columns)
            dest = ((y + top) * width + x) * 4
            pixels[dest:dest + len(line)] = line
    output = bytearray()
    sources = merged = 0
    for batch in encoded:
        first = len(output) // VERTEX.size
        for tile, vertices, color, unlit, two_sided in batch:
            index, wrap, (lo_x, _), (lo_y, _) = tile
            tex_w, tex_h, _ = textures[index]
            x, y = positions[tile]
            for a, b, c, nx, ny, nz, _, _, _, _, u, v, *_ in vertices:
                light = 1.0 if unlit else 0.72 + 0.28 * min(1.0, max(0.0, ny))
                rgb = (value * light / 255.0 for value in color)
                if bake_wrap:
                    out_u = (x + u * tex_w - lo_x) / width
                    out_v = (y + v * tex_h - lo_y) / height
                    coords = (out_u, out_v, 0, 0, 0, 0)
                else:
                    origin_u = (x - lo_x) / width
                    origin_v = (y - lo_y) / height
                    # The sign of the origin selects repeat. A negative
                    # scale selects mirror. Gutters keep origins nonzero.
                    coords = (u, v,
                              -origin_u if wrap[0] == 1 else origin_u,
                              -origin_v if wrap[1] == 1 else origin_v,
                              (-tex_w if wrap[0] == 2 else tex_w) / width,
                              (-tex_h if wrap[1] == 2 else tex_h) / height)
                output.extend(VERTEX.pack(a, b, c, nx, ny, nz, *rgb, 1.0, *coords))
        count = len(output) // VERTEX.size - first
        model_rows.append(SPAN.pack(first, count, batch[0][4] if batch else 0))
        if batch:
            sources += len(batch)
            merged += 1
    vertex_count = len(output) // VERTEX.size
    if vertex_count > 65536:
        raise ValueError("Atlas geometry exceeds the native index range")
    texture_data = encode_mips(bytes(pixels), width, height, MIP_LEVELS) if mipmapped else pixels
    body = b"".join(model_rows) + output + texture_data
    checksum = struct.unpack_from("<I", packet, 24)[0]
    format_tag = b"NWA1" if bake_wrap else b"NWA3" if mipmapped else b"NWA2"
    header = HEADER.pack(format_tag, stage, models, vertex_count,
                         width, height, checksum, zlib.crc32(body))
    return header + body, sources, merged


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pc", type=Path)
    parser.add_argument("iso", type=Path)
    parser.add_argument("stage", type=int)
    parser.add_argument("out", type=Path, help="Output file, or output directory with --also")
    parser.add_argument("--bake-wrap", action="store_true", help="Use the first prototype's expanded atlas format")
    parser.add_argument("--also", type=int, nargs="+", metavar="STAGE", help="Prepare several stage atlases")
    args = parser.parse_args()
    stages = list(dict.fromkeys([args.stage, *(args.also or [])]))
    if any(not 1 <= stage <= 999 for stage in stages):
        parser.error("Stage IDs must be between 1 and 999")
    written = 0
    with args.iso.open("rb") as image, TemporaryDirectory(prefix="smbita-atlas-") as folder:
        files = fst(image)
        codec = compile_codec(args.pc, Path(folder))
        for stage in stages:
            names = [f"stage/st{stage:03}.{ext}" for ext in ("gma", "tpl")]
            if any(name not in files for name in names):
                print(f"Stage {stage:03}: missing stage GMA or TPL")
                continue
            assets = []
            for name in names:
                offset, size = files[name]
                image.seek(offset)
                asset = image.read(size)
                if len(asset) != size:
                    raise ValueError(f"Truncated stage archive {name}")
                assets.append(asset)
            asset, shapes, draws = compile_atlas(*assets, stage, codec.decode_rgba,
                                                 args.bake_wrap, codec.encode_mips)
            if asset is None:
                print(f"Stage {stage:03}: no complete models fit the atlas")
                continue
            path = args.out
            if args.also:
                path.mkdir(parents=True, exist_ok=True)
                path = path / f"world-{stage:03}.nwa"
            write_cache(path, asset)
            written += 1
            print(f"Stage {stage:03}: {shapes} opaque shapes in {draws} model draws, {len(asset)} bytes")
    if not written:
        raise SystemExit(1)


if __name__ == "__main__":
    main()

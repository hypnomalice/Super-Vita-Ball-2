"""Prepare optional distant scenery from the player's local GM2E8P disc."""
import argparse
import math
import struct
import zlib
from pathlib import Path
from tempfile import TemporaryDirectory

from build_stage_atlas import MIP_GUTTER, MIP_LEVELS, VERTEX, place_tiles, texels, texture_from_tpl
from build_texture_cache import fst, write_cache
from build_world_packets import triangles
from prepare_world_geometry import decode_list, word
from texture_cache_codec import compile_codec

HEADER = struct.Struct("<4s9I")
MODEL = struct.Struct("<2I")
SHAPE = struct.Struct("<7I")


def iter_shapes(gma, model, count):
    shape = model + word(gma, model + 32)
    for _ in range(count):
        start = shape + 96
        cursor = start
        faces = []
        bits = gma[shape + 19]
        for face in range(2):
            if bits & (1 << face):
                size = word(gma, shape + 40 + 4 * face)
                faces.append((face, cursor, size))
                cursor += size
        if bits & 12:
            cursor += 32 + word(gma, cursor + 8) + word(gma, cursor + 12)
        if cursor > len(gma):
            raise ValueError("Truncated backdrop shape")
        yield shape, faces, gma[start:cursor]
        shape = cursor


def triangles_for(gma, faces, attrs, two_sided):
    if not attrs & 0x2000 or attrs & ~0x6e00:
        return []
    # Position, optional normal and colour, and the first explicit UV.
    uv = 12 + (12 if attrs & 0x400 else 0) + (4 if attrs & 0x800 else 0)
    verts = []
    for face, offset, size in faces:
        commands = decode_list(gma, offset, size, attrs)
        if commands is None:
            return []
        for _, primitive, count, data in commands:
            stride = len(data) // count
            if stride < uv + 8 or (primitive == 0x80 and not two_sided):
                return []
            mesh = []
            for i in range(count):
                start = i * stride
                vertex = struct.unpack_from("<3f", data, start)
                normal = struct.unpack_from("<3f", data, start + 12) if attrs & 0x400 else (0, 1, 0)
                if attrs & 0x800 and data[start + uv - 1] != 255:
                    return []
                rgb = tuple(c / 255 for c in data[start + uv - 4:start + uv - 1]) if attrs & 0x800 else (1, 1, 1)
                mesh.append((vertex, normal, rgb, struct.unpack_from("<2f", data, start + uv)))
            for a, b, c in triangles(primitive, count):
                if face and not two_sided:
                    a, b = b, a
                verts.extend((mesh[a], mesh[b], mesh[c]))
    return verts


def material(gma, shape, model, tpl, cache, codec):
    flags = word(gma, shape)
    layers = gma[shape + 18]
    if not 1 <= layers <= 3 or gma[shape + 17] != 255 or flags & 0xe0:
        return None
    indices = struct.unpack_from(">3H", gma, shape + 22)[:layers]
    if max(indices) >= struct.unpack_from(">H", gma, model + 24)[0]:
        return None
    offsets = [model + 64 + 32 * index for index in indices]
    texture_flags, index = struct.unpack_from(">IH", gma, offsets[0])
    # Retain live scrolling, generated primary coordinates and alpha passes.
    if texture_flags & 0x12a003 or gma[offsets[0] + 19] != 0:
        return None
    if any(word(gma, offset) & 0x2a002 for offset in offsets[1:]):
        return None
    wrap = ((texture_flags >> 2) & 3, (texture_flags >> 4) & 3)
    if 3 in wrap:
        return None
    if index not in cache:
        cache[index] = texture_from_tpl(tpl, index, codec.decode_rgba)
    if not cache[index]:
        return None
    for offset in offsets[1:]:
        layer_flags, secondary = struct.unpack_from(">IH", gma, offset)
        if layer_flags & 0x100001:  # View and world specular preserve the previous alpha.
            continue
        alpha = gma[offset + 19] >> 4
        if alpha in (1, 3, 5):  # Add with clamp, preserve, or set opaque.
            continue
        if alpha not in (0, 4):
            return None
        if secondary not in cache:
            cache[secondary] = texture_from_tpl(tpl, secondary, codec.decode_rgba)
        if not cache[secondary]:
            return None
    w, h, _ = cache[index]
    tile = index, wrap, (-MIP_GUTTER, w + MIP_GUTTER * 2), (-MIP_GUTTER, h + MIP_GUTTER * 2)
    tint = tuple(c / 255 for c in gma[shape + 4:shape + 7]) if flags & 9 else (1, 1, 1)
    return tile, tint, bool(flags & 1), bool(flags & 2), bool(flags & 4)


def depth_proxy(vertices, axis, origin, step):
    """Keep a few depth layers and omit collapsed or duplicate far triangles."""
    if step <= 0:
        return vertices
    result = []
    seen = set()
    for first in range(0, len(vertices), 3):
        source = vertices[first:first + 3]
        triangle = []
        for pos, *attributes in source:
            point = list(pos)
            point[axis] = origin + step * round((point[axis] - origin) / step)
            triangle.append((tuple(point), *attributes))
        a, b, c = (v[0] for v in triangle)
        ab, ac = (tuple(x - y for x, y in zip(p, a)) for p in (b, c))
        cross = tuple(ab[i-2] * ac[i-1] - ab[i-1] * ac[i-2] for i in range(3))
        signature = tuple(triangle)
        if any(abs(x) > 1e-8 for x in cross) and signature not in seen:
            result.extend(triangle)
            seen.add(signature)
    return result or vertices


def build(gma, tpl, key, codec, selected_models=None):
    models, base = struct.unpack_from(">2I", gma)
    textures, tiles = {}, set()
    rows, model_rows = [], []
    total = 0
    for index in range(models):
        first = len(rows)
        offset, name_offset = struct.unpack_from(">II", gma, 8 + index * 8)
        if selected_models is not None and offset != 0xffffffff and name_offset != 0xffffffff:
            start = 8 + 8 * models + name_offset
            name = gma[start:gma.index(0, start)]
            if name not in selected_models:
                model_rows.append((first, 0))
                continue
        model = base + offset
        if offset != 0xffffffff and gma[model:model+4] == b"GCMF" and not (word(gma, model + 4) & 28):
            count = struct.unpack_from(">H", gma, model + 26)[0]
            for shape, faces, raw in iter_shapes(gma, model, count):
                mm = material(gma, shape, model, tpl, textures, codec) if gma[shape+19] in (1, 2, 3) else None
                vertices = triangles_for(gma, faces, word(gma, shape + 28), mm[3]) if mm else []
                if vertices and total + len(vertices) <= 65535:
                    tile = mm[0]
                    if tile in tiles or place_tiles(tiles | {tile}, MIP_GUTTER):
                        tiles.add(tile)
                        rows.append((shape, raw, mm, vertices))
                        total += len(vertices)
                        continue
                rows.append(None)
        model_rows.append((first, len(rows) - first))
    if not total:
        raise ValueError("No eligible opaque backdrop surfaces")
    coords, width, height = place_tiles(tiles, MIP_GUTTER)
    pixels = bytearray(b"\xff" * width * height * 4)
    for tile, (x, y) in coords.items():
        tex, wrap, (left, tw), (top, th) = tile
        w, h, rgba = textures[tex]
        cols = [texels(left + i, w, wrap[0]) * 4 for i in range(tw)]
        for row in range(th):
            src = texels(top + row, h, wrap[1]) * w * 4
            line = b"".join(rgba[src + col:src + col + 4] for col in cols)
            dest = ((y + row) * width + x) * 4
            pixels[dest:dest + len(line)] = line

    spans, far_spans = bytearray(), bytearray()
    full, layered = bytearray(), bytearray()
    for first, count in model_rows:
        model_vertices = [v[0] for row in rows[first:first+count] if row for v in row[3]]
        if model_vertices:
            lo = tuple(min(p[i] for p in model_vertices) for i in range(3))
            extent = tuple(max(p[i] for p in model_vertices) - lo[i] for i in range(3))
            axis = max((0, 2), key=lambda i: extent[i])
            step = extent[axis] / 4
        for row in rows[first:first + count]:
            if not row:
                spans += SHAPE.pack(0, 0, 0, 0, 0, 0, 0)
                far_spans += MODEL.pack(0, 0)
                continue
            shape, raw, (tile, tint, unlit, two_sided, fog_off), vertices = row
            tex, wrap, (left, _), (top, _) = tile
            w, h, _ = textures[tex]
            x, y = coords[tile]
            uv = ((x - left) / width, (y - top) / height, w / width, h / height)
            uv = tuple(-a if negative else a for a, negative in zip(
                uv, (wrap[0] == 1, wrap[1] == 1, wrap[0] == 2, wrap[1] == 2)))
            spans += SHAPE.pack(len(full) // 64, len(vertices), zlib.crc32(raw),
                                len(raw), word(gma, shape + 28) | (gma[shape+19] << 24),
                                int(two_sided) | 2 * fog_off, word(gma, shape))
            proxy = depth_proxy(vertices, axis, lo[axis], step)
            far_spans += MODEL.pack(len(layered) // 64, len(proxy))
            for blob, stream in ((full, vertices), (layered, proxy)):
                for pos, normal, color, (s, t) in stream:
                    light = 1.0 if unlit else 0.72 + 0.28 * min(1.0, max(0.0, normal[1]))
                    rgb = tuple(a * b * light for a, b in zip(tint, color))
                    blob += VERTEX.pack(*pos, *normal, *rgb, 1.0, s, t, *uv)
    body = b"".join(MODEL.pack(*row) for row in model_rows) + spans + far_spans + full + layered
    body += codec.encode_mips(bytes(pixels), width, height, MIP_LEVELS)
    return HEADER.pack(b"BDA2", key, models, len(rows), total, width, height,
                       zlib.crc32(body), MIP_LEVELS, len(layered) // 64) + body, sum(row is not None for row in rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pc", type=Path)
    parser.add_argument("iso", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("themes", nargs="+")
    parser.add_argument("--models-file", type=Path, help="One referenced original model name per line")
    args = parser.parse_args()
    selected_models = set(args.models_file.read_bytes().splitlines()) if args.models_file else None
    if selected_models is not None and not selected_models:
        parser.error("The model list must contain at least one name")
    args.output.mkdir(parents=True, exist_ok=True)
    with args.iso.open("rb") as image, TemporaryDirectory(prefix="smbita-backdrops-") as directory:
        if image.read(6) != b"GM2E8P":
            parser.error("Expected a GM2E8P disc")
        files, codec = fst(image), compile_codec(args.pc, Path(directory))
        for theme in args.themes:
            if not theme.startswith("bg_") or not theme.replace("_", "").isalnum():
                parser.error("Expected background archive stems")
            sources = []
            for extension in ("gma", "tpl"):
                offset, size = files[f"bg/{theme}.{extension}"]
                image.seek(offset)
                sources.append(image.read(size))
            result, shapes = build(*sources, zlib.crc32(theme.encode("ascii")), codec, selected_models)
            write_cache(args.output / f"{theme}.bda2", result)
            print(f"{theme}: {shapes} eligible shapes, {len(result)} bytes", flush=True)


if __name__ == "__main__":
    main()

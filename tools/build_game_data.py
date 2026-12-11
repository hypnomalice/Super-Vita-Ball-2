"""Pack Main Game stage files and shared backdrops from the user's GM2E8P disc."""
import argparse
import os
import re
import struct
from pathlib import Path
from tempfile import NamedTemporaryFile
import zlib

from build_texture_cache import fst
from build_texture_cache import write_cache
from build_world_packets import build as build_geometry


MAIN_STAGES = (*range(1, 69), *range(201, 351))
HEADER = struct.Struct("<4sIIII")
ROW = struct.Struct("<IIII")


def geometry_archive(output, records):
    """Write the matching stage/theme caches as one transferable local file."""
    directory = bytearray()
    with NamedTemporaryFile(dir=output.parent,delete=False) as stream:
        temporary=Path(stream.name)
    try:
        with temporary.open("w+b") as stream:
            stream.seek(12+48*len(records))
            for path in sorted(records):
                payload=path.read_bytes()
                directory.extend(struct.pack("<40sII",path.name.encode("ascii"),stream.tell(),len(payload)))
                stream.write(payload)
            stream.seek(0)
            stream.write(struct.pack("<4sII",b"SGP1",len(records),zlib.crc32(directory)))
            stream.write(directory)
        os.replace(temporary,output)
    finally:
        temporary.unlink(missing_ok=True)


def build(image, output, stages, backgrounds, geometry=None):
    image.seek(0)
    if image.read(6) != b"GM2E8P":
        raise ValueError("Expected a USA Super Monkey Ball 2 disc (GM2E8P)")
    entries = fst(image)
    image.seek(0x424)
    start, size = struct.unpack(">II", image.read(8))
    image.seek(start)
    fst_crc = zlib.crc32(image.read(size))
    groups = {}
    for path, (offset, size) in entries.items():
        stage = re.fullmatch(r"stage/(?:st|stage)(\d{3})\.(?:gma|tpl|lz)", path.lower())
        theme = re.fullmatch(r"bg/(bg_\w+)\.(?:tpl|gma)", path.lower())
        if stage and int(stage[1]) in stages:
            group = "stage-" + stage[1]
        elif theme and (backgrounds is None or theme[1] in backgrounds):
            group = theme[1]
        else:
            continue
        groups.setdefault(group, []).append((offset, size, path))
    if len([g for g in groups if g.startswith("stage-")]) != len(stages):
        raise ValueError("A selected stage is missing from the source disc")
    if backgrounds and not backgrounds.issubset(groups):
        raise ValueError("A selected background is missing from the source disc")
    for name, entries_in_group in groups.items():
        expected = [".gma", ".lz", ".tpl"] if name.startswith("stage-") else [".gma", ".tpl"]
        extensions = sorted(Path(path).suffix.lower() for _, _, path in entries_in_group)
        if extensions != expected:
            raise ValueError(f"Incomplete or ambiguous source assets for {name}: {extensions}")
    files = [entry for group in sorted(groups) for entry in sorted(groups[group])]
    records = []
    output.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(dir=output.parent, delete=False) as stream:
        temporary = Path(stream.name)
    try:
        with temporary.open("w+b") as stream:
            stream.seek(HEADER.size + ROW.size * len(files))
            rows = []
            for offset, size, path in files:
                image.seek(offset)
                payload = image.read(size)
                if len(payload) != size:
                    raise ValueError(f"Short ISO read for {path}")
                if geometry and path.lower().endswith(".gma"):
                    stem = Path(path).stem.lower()
                    is_stage = path.startswith("stage/")
                    key = int(stem[2:]) if is_stage else zlib.crc32(stem.encode("ascii"))
                    cooked, accepted, total = build_geometry(payload,key,65535 if is_stage else 32766)
                    models = struct.unpack_from("<I",cooked,8)[0]
                    if accepted and models<=4096 and total<=8192 and struct.unpack_from("<I",cooked,16)[0]<=0x400000:
                        geometry.mkdir(parents=True,exist_ok=True)
                        name = f"world-{key:03}.nwp" if is_stage else f"{stem}.nwp"
                        write_cache(geometry/name,cooked)
                        records.append(geometry/name)
                rows.append((offset, size, stream.tell(), zlib.crc32(payload)))
                stream.write(payload)
            length = stream.tell()
            index = b"".join(ROW.pack(*row) for row in sorted(rows))
            stream.seek(0)
            stream.write(HEADER.pack(b"SDP1", fst_crc, len(rows), length, zlib.crc32(index)))
            stream.write(index)
            for offset, size, at, crc in rows:
                stream.seek(at)
                image.seek(offset)
                data = stream.read(size)
                if data != image.read(size) or zlib.crc32(data) != crc:
                    raise ValueError("Pack readback differs from the disc")
        os.replace(temporary, output)
    finally:
        temporary.unlink(missing_ok=True)
    print(f"{output}: {len(files)} files in {len(groups)} groups, {length:,} bytes verified")
    if geometry:
        geometry_archive(geometry.parent/"native-geometry.sgp",records)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("output", type=Path, help="Destination main-game.sdp")
    parser.add_argument("--stages", type=int, nargs="+", choices=MAIN_STAGES, metavar="ID")
    parser.add_argument("--backgrounds", nargs="*", help="Archive stems, e.g. bg_gea2")
    parser.add_argument("--geometry", type=Path, help="Also emit native geometry using the original materials")
    args = parser.parse_args()
    reserved = {args.iso.resolve(), args.output.resolve()}
    if len(reserved) != 2:
        parser.error("The output must be a separate file from the input disc")
    if args.geometry and (args.geometry.parent / "native-geometry.sgp").resolve() in reserved:
        parser.error("Use separate files for the disc, data pack and native geometry archive")
    with args.iso.open("rb") as disc:
        build(disc, args.output, set(args.stages or MAIN_STAGES),
              None if args.backgrounds is None else set(args.backgrounds),args.geometry)

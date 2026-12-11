#!/usr/bin/env python3
"""Pack the local Vita GXP bank for one read at renderer startup."""

import argparse
import re
import struct
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("programs", nargs="+", type=Path)
    args = parser.parse_args()

    programs = {}
    for path in args.programs:
        match = re.fullmatch(r"([vf])5_([0-9a-f]{16})\.gxp", path.name)
        data = path.read_bytes()
        if not match or not data.startswith(b"GXP\0") or not 16 <= len(data) <= 512 * 1024:
            raise SystemExit(f"Invalid compiled program: {path}")
        key = (int(match[2], 16), int(match[1] == "f"))
        if key in programs:
            raise SystemExit(f"Duplicate compiled shader key: {path}")
        programs[key] = data

    index = bytearray(struct.pack("<4sI", b"GXB5", len(programs)))
    offset = len(index) + len(programs) * struct.calcsize("<QIII")
    payload = bytearray()
    for (key, fragment), data in sorted(programs.items()):
        index += struct.pack("<QIII", key, fragment, offset + len(payload), len(data))
        payload += data
    if len(index) + len(payload) > 8 * 1024 * 1024:
        raise SystemExit("Shader bank exceeds the runtime's 8 MiB limit")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(index + payload)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Redirect audited GameCube low-memory reads in generated build copies only."""
import argparse
from pathlib import Path


def adapt(data, expected):
    needle = b'*(u32 *)0x800000F8'
    if data.count(needle) != expected:
        raise ValueError('Upstream clock-read sites changed; inspect before adapting')
    return b'#include "gc_memory.h"\n' + data.replace(needle, b'smbita_gc_bus_clock()')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('output', type=Path)
    ap.add_argument('--expected', type=int, required=True)
    args = ap.parse_args()
    result = adapt(args.source.read_bytes(), args.expected)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(result)


if __name__ == '__main__':
    main()

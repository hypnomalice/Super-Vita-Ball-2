#!/usr/bin/env python3
"""Keep the upstream arena/heap implementation; replace host-specific clock/base."""
import argparse
from pathlib import Path
import re


def adapt(data):
    pattern=rb'/\* -+ time -+ \*/.*?(?=/\* -+ misc -+ \*/)'
    result,count=re.subn(pattern,b'/* Time/calendar functions are provided by gc_clock.c. */\n\n',data,flags=re.S)
    if count!=1 or result.count(b'extern char __ImageBase[];')!=1 or result.count(b'(uintptr_t)__ImageBase')!=1:
        raise ValueError('Upstream OS shim boundaries changed; inspect before adapting')
    # _init is the SDK-linked module text base, not a Windows image symbol.
    return result.replace(b'extern char __ImageBase[];',b'extern char _init[];').replace(b'(uintptr_t)__ImageBase',b'(uintptr_t)_init')


if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source',type=Path);ap.add_argument('output',type=Path)
    args=ap.parse_args();out=adapt(args.source.read_bytes())
    args.output.parent.mkdir(parents=True,exist_ok=True);args.output.write_bytes(out)

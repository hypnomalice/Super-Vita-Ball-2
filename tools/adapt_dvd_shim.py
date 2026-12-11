#!/usr/bin/env python3
"""Give the platform's disc-ID service independent ownership from module loading,
and scope s_linked_rels to Main Game only (Story, Challenge, Practice — no Party
Games or desktop pcLauncher)."""
import argparse, re
from pathlib import Path


MAIN_GAME_RELS = b'''extern void mainGamePrologue(void);
extern void mainGameEpilogue(void);
extern void selStagePrologue(void);
extern void selStageEpilogue(void);
extern void exOptionPrologue(void);
extern void exOptionEpilogue(void);
extern void selNgcPrologue(void);
extern void selNgcEpilogue(void);
static void pc_test_dip_apply(void) {}

static const struct { const char *name; void (*pro)(void); void (*epi)(void); }
s_linked_rels[] = {
    { "mkb2.main_game.rel",        mainGamePrologue,   mainGameEpilogue },
    { "mkb2.sel_stage.rel",        selStagePrologue,   selStageEpilogue },
    { "mkb2.exoption.rel",         exOptionPrologue,   exOptionEpilogue },
    { "mkb2.sel_ngc.rel",          selNgcPrologue,     selNgcEpilogue },
};'''


def adapt(data):
    pattern = rb'void \*DVDGetCurrentDiskID\(void\)\s*\{\s*return gc_mem_ptr\(0x80000000u\);[^\n]*\n\}'
    result, count = re.subn(
        pattern,
        b'/* Provided by native vita_services.c without pulling in REL loading. */\nextern void *DVDGetCurrentDiskID(void);',
        data,
    )
    if count != 1:
        raise ValueError('Upstream disc-ID definition changed; inspect before adapting')

    rel_pattern = rb'extern void mainGamePrologue\(void\);.*?s_linked_rels\[\] = \{.*?\};'
    result, rel_count = re.subn(rel_pattern, MAIN_GAME_RELS, result, flags=re.S)
    if rel_count != 1:
        raise ValueError('Upstream s_linked_rels block changed; inspect before adapting')

    result = result.replace(b'#include "file.h"', b'#ifdef SMBITA_ASYNC_DISC_QUEUE\n'
                            b'#include "vita_disc_preload.h"\n#endif\n#include "file.h"', 1)
    read_site = b'    ok = iso_file_read_at(arc(), entry, (unsigned)offset, (unsigned)length, addr);'
    if result.count(read_site) != 1:
        raise ValueError('Upstream DVD preload read changed; inspect before adapting')
    result = result.replace(read_site,
        b'#ifdef SMBITA_ASYNC_DISC_QUEUE\n'
        b'    extern void fn_1_D33BC(s32, struct DiscFileInfo *);\n'
        b'    if (callback == fn_1_D33BC && offset >= 0 && length >= 0 &&\n'
        b'        smbita_disc_preload_submit(arc(), entry, offset, length, addr, fi, callback))\n'
        b'        return 1;\n'
        b'#endif\n' + read_site, 1)
    return result


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('output', type=Path)
    args = ap.parse_args()
    out = adapt(args.source.read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(out)

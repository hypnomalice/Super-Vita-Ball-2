#!/usr/bin/env python3
"""Inspect actual ARM objects and the code-only bring-up VPK, not playability."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import struct
import zipfile


def arm_object(path):
    header = path.read_bytes()[:52]
    if len(header) != 52 or header[:7] != b'\x7fELF\x01\x01\x01':
        raise ValueError(f'Expected a little-endian ELF32 object: {path}')
    if struct.unpack_from('<HH', header, 16) != (1, 40):
        raise ValueError(f'Expected a relocatable ARM object: {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    build = args.build.resolve()
    commands = json.loads((build / 'compile_commands.json').read_text())
    cache={}
    for line in (build/'CMakeCache.txt').read_text().splitlines():
        if ':BOOL=' in line:
            key,value=line.split(':BOOL=',1);cache[key]=value.upper() in {'ON','TRUE','1','YES'}
    counts = {}
    target_sources = {}
    sources = []
    allowed = {'main_loop', 'main_game', 'sel_stage', 'sel_ngc', 'exoption'}
    for entry in commands:
        argv = entry.get('arguments') or shlex.split(entry['command'])
        output = Path(argv[argv.index('-o') + 1])
        if not output.is_absolute():
            output = Path(entry['directory']) / output
        arm_object(output)
        if '-ffp-contract=off' not in argv or '-fno-short-enums' not in argv or '-ffast-math' in argv:
            raise ValueError(f'Game ABI/math flags missing or unsafe: {entry["file"]}')
        target = next(p for p in output.parts if p.endswith('.dir')).removesuffix('.dir')
        counts[target] = counts.get(target, 0) + 1
        source = Path(entry['file'])
        target_sources.setdefault(target,set()).add(source.name)
        if target == 'smbita_game' and source.parent.name not in allowed:
            raise ValueError(f'Unexpected game module: {source}')
        if source.name in {'gx_hfr.c', 'render_opengl.c', 'render_d3d12.c', 'pc_update.c',
                           'stubs_gen.c','stubs_manual.c','platform_sdl2.c','input_sdl2.c','audio_miniaudio.c'}:
            raise ValueError(f'Desktop/HFR source included in Vita checkpoint: {source}')
        sources.append({'path': str(source), 'sha256': hashlib.sha256(source.read_bytes()).hexdigest()})
    for target in ('smbita', 'smbita_detmath', 'smbita_stick', 'smbita_assets', 'smbita_asset_manager', 'smbita_gx_core', 'smbita_game'):
        if not counts.get(target):
            raise ValueError(f'Expected compiled target missing: {target}')
    for option,target in [('SMBITA_BUILD_CORE','smbita_runtime'),
                          ('SMBITA_COMPILE_GAME','smbita_input_fixture'),
                          ('SMBITA_COMPILE_SDK','smbita_sdk'),
                          ('SMBITA_COMPILE_AUDIO','smbita_audio'),
                          ('SMBITA_PROBE_BACKEND','smbita_gx_vitagl'),
                          ('SMBITA_PROBE_STAGE','smbita_stage_sdk')]:
        if cache.get(option) and not counts.get(target):
            raise ValueError(f'Enabled component missing: {target}')
    if cache.get('SMBITA_PROBE_BACKEND'):
        required={'gx_vitagl.c','vita_render_services.c','pace_log.c'}
        if not required.issubset(target_sources['smbita_gx_vitagl']):
            raise ValueError('Native GX backend is missing real implementation/services')
        generated=build/'vita-render/gx_core.c'
        if not any(Path(e['file']).resolve()==generated for e in commands):
            raise ValueError('Native GX core must use the generated lifecycle adapter')
    if cache.get('SMBITA_PROBE_STAGE'):
        required={'stage_asset.c','endian_gma.c','endian_fix.c','avdisp_shim.c'}
        if not required.issubset(target_sources['smbita_stage_sdk']):
            raise ValueError('Original stage preview must compile real endian and avdisp implementations')
    package = build / 'SMBITA.vpk'
    with zipfile.ZipFile(package) as archive:
        if sorted(archive.namelist()) != ['eboot.bin', 'sce_sys/param.sfo']:
            raise ValueError('Bring-up VPK must contain executable and metadata only')
        sfo = archive.read('sce_sys/param.sfo')
        if sfo[:4] != b'\x00PSF' or b'SMBITA001' not in sfo:
            raise ValueError('Wrong Vita title metadata')
        executable_hash = hashlib.sha256(archive.read('eboot.bin')).hexdigest()
    result = {'scope': 'ARM compile/ABI and bring-up packaging; Main Game archive is NOT linked or runtime-tested',
        'compiled_objects': len(commands), 'targets': counts,
        'enabled_components':{k:v for k,v in cache.items() if k.startswith('SMBITA_')},
        'main_game_modules': sorted(allowed), 'eboot_sha256': executable_hash,
        'vpk_sha256': hashlib.sha256(package.read_bytes()).hexdigest(),
        'legacy_declarations': 'Strict declaration validation is not satisfied; inspect build.log before linking',
        'sources': sources}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({k: v for k, v in result.items() if k != 'sources'}))


if __name__ == '__main__':
    main()

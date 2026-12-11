#!/usr/bin/env bash
set -euo pipefail
: "${VITASDK:?Set VITASDK}"
source_dir="${1:?cached VitaGL source root}"
build_dir="${2:?isolated build directory}"
dependency_prefix="${3:?cached include/lib prefix}"
output_prefix="${4:?SMBITA-owned output prefix}"
export PATH="$VITASDK/bin:$PATH"
mkdir -p "$build_dir" "$output_prefix/lib" "$output_prefix/include"
python3 - "$source_dir" "$build_dir" "$dependency_prefix" "$output_prefix" <<'PY'
import hashlib,json,shutil,sys
from pathlib import Path
source,build,deps,out=map(Path,sys.argv[1:])
shutil.copytree(source/'source',build/'source',dirs_exist_ok=True,
    ignore=shutil.ignore_patterns('*.o','*.a','*.d'))
shutil.copyfile(source/'Makefile',build/'Makefile')
# Cached draw.c/implementation use the native index enum, while shared.h still
# declares the pre-32-bit-index Boolean argument. Fix only the build copy.
shared=build/'source/shared.h';text=shared.read_text()
old='GLboolean _glDrawElements_CustomShadersIMPL(uint16_t *idx_buf, GLsizei count, uint32_t top_idx, uint32_t base_idx, GLboolean is_short);'
new=old.replace('GLboolean is_short','SceGxmIndexSource index_type')
if text.count(old)!=1:raise ValueError('Review cached VitaGL draw prototype before adapting')
shared.write_text(text.replace(old,new))
text=shared.read_text()
for declaration in (
    'void _glDrawElements_FixedFunctionIMPL(uint16_t *idx_buf, GLsizei count, uint32_t top_idx, uint32_t base_idx, GLboolean is_short);',
    'uint8_t reload_ffp_shaders(SceGxmVertexAttribute *attrs, SceGxmVertexStream *streams, GLboolean is_short);'):
    if text.count(declaration)!=1:raise ValueError('Review cached fixed-function index prototype')
    text=text.replace(declaration,declaration.replace('GLboolean is_short','SceGxmIndexSource index_type'))
shared.write_text(text)
shutil.copytree(deps/'include',out/'include',dirs_exist_ok=True)
for name in ('libvitashark.a','libSceShaccCgExt.a','libmathneon.a'):
    shutil.copyfile(deps/'lib'/name,out/'lib'/name)
(build/'provenance.h').write_text('#define VGL_GIT_HASH "offline-cached"\n')
files=sorted((build/'source').rglob('*'))
manifest={str(p.relative_to(build)):hashlib.sha256(p.read_bytes()).hexdigest() for p in files if p.is_file()}
(build/'source-manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
PY
flags="-g -O3 -ffast-math -ffp-contract=off -fno-short-enums -ffunction-sections -fdata-sections -mcpu=cortex-a9 -mfpu=neon -mfp16-format=ieee -Wno-incompatible-pointer-types -Wno-stringop-overflow -Isource -I$output_prefix/include -include $build_dir/provenance.h -DSKIP_SPLASHSCREEN -DSKIP_ERROR_HANDLING -DHAVE_SHARK_LOG -DHAVE_VERTEX_LAYOUT_CACHE -DDISABLE_TEXTURE_COMBINER"
printf '%s\n' "$flags" > "$build_dir/build-flags.txt"
if ! nice -n 19 ionice -c 3 make -C "$build_dir" -j2 "CFLAGS=$flags" > "$build_dir/build.log" 2>&1; then
    tail -n 35 "$build_dir/build.log";exit 1
fi
cp "$build_dir/libvitaGL.a" "$output_prefix/lib/"
cp "$build_dir/source/vitaGL.h" "$output_prefix/include/"
sha256sum "$output_prefix/lib/libvitaGL.a"

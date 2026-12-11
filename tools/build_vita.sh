#!/usr/bin/env bash
set -euo pipefail
: "${VITASDK:?Set VITASDK to the installed SDK root}"
project_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:?Usage: build_vita.sh <build-directory> [cmake-options...]}"
shift
export PATH="$VITASDK/bin:$PATH"
nice -n 19 ionice -c 3 cmake -S "$project_dir" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release "$@"
if ! nice -n 19 ionice -c 3 cmake --build "$build_dir" --parallel 2 >"$build_dir/build.log" 2>&1; then
    tail -n 70 "$build_dir/build.log"
    exit 1
fi
tail -n 12 "$build_dir/build.log"

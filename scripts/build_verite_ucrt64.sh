#!/usr/bin/env bash
# Build, verify and profile the experimental Rendition V2x00 core and 86Box UI.
set -euo pipefail
if [[ ${MSYSTEM:-} != UCRT64 || $(command -v gcc) != /ucrt64/bin/gcc ]]; then
    echo 'Run from MSYS2 UCRT64 with /ucrt64/bin/gcc.' >&2
    exit 2
fi

source_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_root=${RDV_BUILD_ROOT:-"$source_root/build-verite-ucrt64"}
jobs=${RDV_BUILD_JOBS:-4}
mkdir -p "$build_root/tmp"
export TMPDIR="$build_root/tmp"
export TMP="$(cygpath -aw "$TMPDIR")"
export TEMP="$TMP"

verite_options=(-DRDV2X_THREADED_PIXELS=ON -DRDV2X_ALLOW_UNALIGNED_DMA=ON)

cmake -S "$source_root/src/video/rendition/v2x00" -B "$build_root/core" -G Ninja \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON -DRDV2X_BUILD_JIT_PROFILE=ON \
    "${verite_options[@]}"
cmake --build "$build_root/core" --parallel "$jobs"
ctest --test-dir "$build_root/core" --output-on-failure
"$build_root/core/rdv2x_jit_profile.exe"

cmake -S "$source_root" -B "$build_root/86box" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DQT=ON -DOPENAL=ON -DAUTOMATION=ON \
    -DRDV2X_FOUNDATION=ON -DRDV2X_REGISTER_RESEARCH_CARDS=ON \
    -DRDV2X_DEBUG_MENU="${RDV2X_DEBUG_MENU:-OFF}" "${verite_options[@]}"
cmake --build "$build_root/86box" --parallel "$jobs"
printf 'Executable: %s\n' "$build_root/86box/src/86Box.exe"

#!/usr/bin/env bash
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
PREFIX="$ROOT/build-d3d"
JOBS=${JOBS:-${LSW_BUILD_JOBS:-$(nproc)}}

command -v meson >/dev/null || { echo "meson not found (uv tool install meson)" >&2; exit 1; }
git -C "$ROOT" submodule update --init --recursive third_party/dxvk third_party/vkd3d-proton

build() {
    local name=$1 source=$2
    shift 2
    local dir="$PREFIX/$name"
    if [ ! -f "$dir/build.ninja" ]; then
        meson setup "$dir" "$source" --buildtype=release --prefix="$PREFIX" --libdir=lib "$@"
    fi
    local copies
    mapfile -t copies < <(ninja -C "$dir" -t targets all | sed -n 's|^\(include/[A-Za-z0-9_]*\.h\): CUSTOM_COMMAND$|\1|p')
    if [ ${#copies[@]} -ne 0 ]; then ninja -C "$dir" -j"$JOBS" "${copies[@]}"; fi
    ninja -C "$dir" -j"$JOBS"
    meson install -C "$dir" --quiet
}

"$ROOT/tools/apply_patch_series.sh" "$ROOT/third_party/dxvk/include/native/directx" "$ROOT"/tools/directx-headers-patches/*.patch
"$ROOT/tools/apply_patch_series.sh" "$ROOT/third_party/dxvk/subprojects/dxbc-spirv" "$ROOT"/tools/dxbc-spirv-patches/*.patch
"$ROOT/tools/apply_patch_series.sh" "$ROOT/third_party/vkd3d-proton/subprojects/dxil-spirv" "$ROOT"/tools/dxil-spirv-patches/*.patch

build dxvk "$ROOT/third_party/dxvk" -Denable_d3d8=false -Denable_d3d9=true -Denable_d3d10=false
build vkd3d-proton "$ROOT/third_party/vkd3d-proton"
ls -1 "$PREFIX/lib"/*.so

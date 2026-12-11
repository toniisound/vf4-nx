#!/usr/bin/env bash
# The shader compiler for vf4-nx: uam with the Maxwell scheduling fixes of renut_nx_ultimate_base
# (devkitPro's uam pairs instructions for dual issue, and on the console an attribute interpolation
# or texture fetch issued second in a pair can hand its users a stale register: scene_fsh's
# v_state, the index of its storage-buffer loads, came from such a pair), plus dFdy without the
# window-system y flip (tools/uam_dfdy.patch: deko3d's targets need none). Built natively into
# build/uam/b/uam; the Makefile takes it from there.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/uam"
REPO="https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base"
COMMIT="5c8a41305a4adbde2fd84a0dcbcc178952f00871"

if [ ! -d "$OUT/repo/.git" ]; then
  mkdir -p "$OUT"
  git clone -q --filter=blob:none --no-checkout --sparse "$REPO" "$OUT/repo"
  git -C "$OUT/repo" sparse-checkout set app/thirdparty/uam
fi
git -C "$OUT/repo" checkout -q -f "$COMMIT"
git -C "$OUT/repo" apply "$ROOT/tools/uam_dfdy.patch"
cmake -S "$OUT/repo/app/thirdparty/uam" -B "$OUT/b" -G Ninja -DCMAKE_BUILD_TYPE=Release >/dev/null
ninja -C "$OUT/b" uam_tool >/dev/null
ls "$OUT/b/uam"

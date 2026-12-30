#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
# Linux stand-in for tools/Build-Web.ps1 -LocalPreview: same compiler flags
# and inputs, then the same HTML assembly (tools/assemble-web.py).
# Usage: FM1_WASI_SDK=/path/to/wasi-sdk-27.0-<arch>-<os> tools/build-web-linux.sh  (Linux or macOS; bash 3.2 is fine)
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
sdk="${FM1_WASI_SDK:-$HOME/opt/wasi-sdk-27.0-x86_64-linux}"
cc="$sdk/bin/clang"
[[ -x "$cc" && -d "$sdk/share/wasi-sysroot" ]] || { echo "Set FM1_WASI_SDK to an extracted WASI SDK 27 (Linux or macOS build)" >&2; exit 1; }
out="$root/build/web"; mkdir -p "$out"
cd "$root"
# Build-Web.ps1 compiles every .c under app/ (except app/board/), web/ and
# third_party/synth/, sorted by ordinal name.
sources=(); while IFS= read -r f; do sources+=("$f"); done < <(find app web third_party/synth -type f -name '*.c' ! -path 'app/board/*' | LC_ALL=C sort)
flags=(--sysroot="$sdk/share/wasi-sysroot" -std=c11 -O2 -fwrapv -fno-fast-math -ffp-contract=off
  -DFM1_HOST_TEST -DFM1_OPEN_WEB -Wall -Wextra -Werror -Wno-unused-function -Wno-array-parameter
  -mexec-model=reactor)
for d in web/engine web/synth third_party/synth sdk/include app/synth app; do flags+=(-I"$root/$d"); done
echo "Compile the browser application (${#sources[@]} C files)"
"$cc" "${flags[@]}" "${sources[@]}" -Wl,--strip-all -Wl,-z,stack-size=131072 \
  -Wl,--initial-memory=4194304 -Wl,--max-memory=33554432 -o "$out/simulator.wasm"
ls -l "$out/simulator.wasm"
python3 "$root/tools/assemble-web.py" "$root" "$out/simulator.wasm" "$root/build/preview/index.html"

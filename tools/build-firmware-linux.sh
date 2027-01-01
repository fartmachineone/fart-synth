#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
# Linux stand-in for `sdk/Build.ps1 -FirmwareOnly`: the same manifest and
# toolchain checks, compile flags, link, Test-Firmware checks and packaging,
# with the JieLi Windows toolchain run under Wine and sdk/Package.cs run
# under Linux .NET. sdk/ is not modified. See docs/DEVICE-BUILD.md.
#
# Environment:
#   FM1_PI32_TOOLCHAIN  pi32 dir of JieLi Windows toolchain 2.5.3
#                       (default $WINEPREFIX/drive_c/JL/pi32)
#   WINEPREFIX          default ~/.wine-jieli
#   FM1_DOTNET          dotnet executable (default ~/opt/dotnet/dotnet, then PATH)
#   FM1_ROOT            source tree to build (default: this repo). Lets the
#                       script build another FM1 Open tree, such as the
#                       official V14 kit, to compare against M-VAVE's package.
#   FM1_BASELINE        optional build/dx7 dir of a stock build; ram-report.json
#                       then also lists what this build adds.
#   FM1_EXTRA_OPTS_FILES, FM1_EXTRA_OPTS
#                       experiments only: extra clang options for the listed
#                       sources. The default build uses Build.ps1's flags
#                       plus the size changes in docs/DEVICE-BUILD.md.
# Output: build/dx7/generated/FM1_OFFICIAL_OPEN.fwsc (same name as Build.ps1), and
# build/official-web/FM1-Fart-Workbench-local.html, a workbench page that
# carries it (needs build/web/simulator.wasm from tools/build-web-linux.sh).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "${FM1_ROOT:-$here/..}" && pwd)"
export WINEPREFIX="${WINEPREFIX:-$HOME/.wine-jieli}" WINEDEBUG="${WINEDEBUG:--all}"
[[ -n "${XDG_RUNTIME_DIR:-}" || ! -d "/run/user/$(id -u)" ]] || export XDG_RUNTIME_DIR="/run/user/$(id -u)"
toolchain="${FM1_PI32_TOOLCHAIN:-$WINEPREFIX/drive_c/JL/pi32}"
dotnet="${FM1_DOTNET:-$HOME/opt/dotnet/dotnet}"
[[ -x "$dotnet" ]] || dotnet="$(command -v dotnet || true)"
[[ -n "$dotnet" ]] || { echo "Need the .NET 8 SDK for sdk/Package.cs (set FM1_DOTNET)" >&2; exit 1; }
command -v wine >/dev/null || { echo "Need wine" >&2; exit 1; }
export DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1 DOTNET_ROOT="$(dirname "$(readlink -f "$dotnet")")"
bin="$toolchain/bin"
py() { python3 -I "$here/fm1fw.py" "$@"; }
# Windows path for an absolute Linux path (wine maps Z: to /).
w() { local p; p="$(readlink -m "$1")"; printf 'Z:%s' "${p//\//\\}"; }
run() { local tool="$1"; shift; wine "$bin/$tool" "$@" || { echo "$tool failed ($?)" >&2; exit 1; }; }

build="$root/build/dx7"
mkdir -p "$build/obj" "$build/generated"
# Invalidate stale output first, as Build.ps1 does.
echo '{"passed":false}' > "$build/firmware-report.json"
echo '{"board_access":false,"fits":false}' > "$build/package-report.json"
rm -f "$build/sdk.elf" "$build/sdk.map" "$build/build-identity.json" "$build/generated/FM1_OFFICIAL_OPEN.fwsc" "$build"/obj/*

# Version, toolchain hashes (all 22 files), synth.json, DSP ABI, portable
# coefficient tables, every sdk/ payload hash, and no unexpected sdk/ files.
read -r rel prod < <(py preflight "$root" "$toolchain" | sed 's/release=//; s/product=//')
echo "Build FM1 Official Open $rel ($prod) from $root"

user_bytes=536576; update_family=7
include=(sdk/include sdk/include/libc app/synth sdk/config app app/board)
flags=(-target pi32v2 -integrated-as -mcpu=r3 -mfprev1 -Wuninitialized
  -Wno-invalid-noreturn -fno-common -flto -fallow-pointer-null -fprefer-gnu-section
  -femulated-tls -Wno-shift-negative-value -Wframe-larger-than=2560 -fms-extensions
  -fno-unwind-tables -ffunction-sections -fdata-sections -fmessage-length=0
  -cl-single-precision-constant -mllvm -pi32v2-large-program=true -D__GCC_PI32V2__ -O2)
for d in "${include[@]}"; do flags+=("-I$(w "$root/$d")"); done

# The size changes apply to this tree only: check-kit-faithful.sh builds
# M-VAVE's own kit with this script and expects their bytes.
fart=; merge=--plugin-opt=-global-merge-on-const
[[ -f "$root/app/fart_core.c" ]] && { fart=1; merge=--plugin-opt=-tail-merge-size=1; }
cd "$build"
mapfile -t sources < <(py sources "$root")
objects=()
i=0
for src in "${sources[@]}"; do
  out="obj/${i}_$(printf '%s' "$src" | sed 's/[^a-zA-Z0-9._-]/_/g').obj"; i=$((i+1))
  opts=("${flags[@]}")
  # Same per-file exceptions as Build.ps1 (LTO weak-default workaround, Oz for control code).
  case "$src" in app/transfer.c|app/midi_router.c) opts+=(-fno-lto);; esac
  [[ "$src" == app/screen.c && -z "$fart" ]] && opts+=(-fno-lto)
  # In this tree app/screen.c goes through LTO as well: that is 860 bytes
  # smaller, and fm1fw.py check fails the build if any of our functions
  # loses to a weak default, which is what that exception guards against.
  [[ "$src" == app/board/panel.c ]] && opts+=(-fno-lto -fno-pic)
  opts+=(-fwrapv -fno-fast-math -ffp-contract=off)
  case "$src" in app/project.c|app/transfer.c|app/samples.c|app/screen.c|app/presets.c|app/midi_router.c|app/fm_factory.c|app/fm_library.c) opts+=(-Oz);; esac
  [[ "$src" == app/screen.c ]] && opts+=(-fno-inline-functions)
  # Fart synth (a deliberate difference from Build.ps1, which sdk/ locks):
  # size-optimise the fart voice and glue and the panel set-up, or the image
  # does not fit the fixed flash layout. A Windows Build.ps1 build of this tree is
  # therefore too big; use this script. See docs/DEVICE-BUILD.md.
  case "$src" in app/fart_core.c|app/fart.c) opts+=(-Oz);; app/board/panel.c) [[ -z "$fart" ]] || opts+=(-Oz);; esac
  [[ " ${FM1_EXTRA_OPTS_FILES:-} " == *" $src "* ]] && opts+=(${FM1_EXTRA_OPTS:-})
  echo "Compile $src"
  run clang.exe "${opts[@]}" -MMD -MF "$out.d" -c "$(w "$root/$src")" -o "$out"
  objects+=("$out")
done

# Build identity (reported by the device after an update) and fixed layout.
id="$(py identity "$root")"
idbytes="$(printf '%s' "$id" | sed 's/../0x&,/g; s/,$//')"
printf '#include "layout.h"\nconst struct fm1_firmware_layout fm1_layout = {%sU,%sU};\nconst unsigned char fm1_build_id[32] = {%s};\nconst unsigned char fm1_update_identity[27] = "%s";\n' \
  "$user_bytes" "$update_family" "$idbytes" "$prod" > generated/build_identity.c
run clang.exe "${flags[@]}" -c generated/build_identity.c -o obj/build_identity.obj
objects+=(obj/build_identity.obj)
printf '{"profile":"dx7","family":"release","release_version":"%s","build_id":"%s"}\n' "$rel" "$id" > build-identity.json

# Linker script: same three substitutions.
python3 -I - "$root/sdk/config/linker.ld.in" generated/linker <<'EOF'
import sys
s = open(sys.argv[1], 'rb').read().decode('utf-8')
s = s.replace('@SBC_DECODER@', 'sbc_decoder\n').replace('@ACL_TX_EXTRA@', ' + 1024').replace('@ACL_RX_EXTRA@', ' + 4096')
open(sys.argv[2], 'wb').write(s.encode('utf-8'))
EOF
# Relative archive paths as in Build.ps1, so the map names them the same way
# and the "fixed native SDK archive" check can find them.
if [[ "$build" != "$root/build/dx7" ]]; then echo "build dir must be root/build/dx7" >&2; exit 1; fi
link=(--plugin "$(w "$bin/LLVMgold.dll")" -o sdk.elf "${objects[@]}"
  -flto --plugin-opt=-pi32v2-always-use-itblock=false --plugin-opt=-enable-ipra=true
  --plugin-opt=-pi32v2-merge-max-offset=4096 --plugin-opt=-pi32v2-enable-simd=true --plugin-opt=mcpu=r3
  "$merge" --plugin-opt=-inline-threshold=5 --plugin-opt=-inline-max-allocated-size=32
  --plugin-opt=-inline-normal-into-special-section=true --plugin-opt=-dont-used-symbol-list=malloc,free,sprintf,printf,puts,putchar
  --plugin-opt=-pi32v2-enable-rep-memop --plugin-opt=-emulated-tls --sort-common
  --plugin-opt=-pi32v2-large-program=true --plugin-opt=-pi32v2-csync-before-rti=true --start-group
  --whole-archive ../../sdk/lib/libfm1_engine.a --no-whole-archive
  ../../sdk/lib/libc.a ../../sdk/lib/libcompiler_rt.a
  --end-group --gc-sections -Tgenerated/linker -M=sdk.map --undefined=connectivity_wl82_bluetooth_start
  --undefined=audio_app_bluetooth_open --undefined=bt_get_local_name --undefined=bt_get_mac_addr)
printf '%s\n' "${link[@]}" > link-arguments.txt
echo "Link dx7 using prebuilt FM1 SDK"
run pi32v2-ld.exe "${link[@]}"
# The linker writes the map with CRLF under wine; the checks don't care.

# Test-Firmware. Our own audio-path symbols are added to the SRAM check when present.
run llvm-nm.exe --print-size sdk.elf > sdk.nm
ours=()
for s in fart_mix fart_tap_sequenced fart_render fart_note fart_release fart_set fart_place_set fart_busy; do grep -q " $s\r\?$" sdk.nm && ours+=("$s"); done
py check "$root" "$build" sdk.nm "${ours[@]}"

# Package-Firmware. Report an image that cannot fit before Package.cs refuses it.
py ram "$build" sdk.nm ${FM1_BASELINE:+"$FM1_BASELINE"} > ram-report.json
py fits "$build" || exit 1
[[ "$(od -An -tx4 -j24 -N4 sdk.elf | tr -d ' ')" == 02000120 ]] || { echo "Package entry must match the verified FM1 firmware entry." >&2; exit 1; }
before="$(sha256sum sdk.elf | cut -c1-64)"
rm -f generated/app.bin
for s in text data ram0_data cache_ram_data; do
  run llvm-objcopy.exe -O binary -j ".$s" sdk.elf "generated/$s.bin"
  cat "generated/$s.bin" >> generated/app.bin; rm -f "generated/$s.bin"
done
packtool="$build/packtool"
"$dotnet" build "$here/fm1pack/fm1pack.csproj" -c Release -nologo -v q -p:FM1_SDK_DIR="$root/sdk" \
  -o "$packtool" --artifacts-path "$build/packobj" >/dev/null
"$dotnet" "$packtool/fm1pack.dll" generated/app.bin "$root/sdk/tools/pack" generated/FM1_OFFICIAL_OPEN.fwsc "$user_bytes" "$prod" > package-report.json
[[ -f generated/FM1_OFFICIAL_OPEN.fwsc && "$(sha256sum sdk.elf | cut -c1-64)" == "$before" ]] || { echo "Firmware packaging did not produce a matching image." >&2; exit 1; }
python3 -I -c 'import json,sys; l=json.load(open(sys.argv[1])); print("Offline package fits 1 MiB: image %d, VM %d, user %d bytes" % (l["FLASH_BIN_SIZE"], l["VM_REAL_SIZE"], l["user_bytes"]))' package-report.json
ls -l generated/FM1_OFFICIAL_OPEN.fwsc
sha256sum generated/FM1_OFFICIAL_OPEN.fwsc
# The flashing page: Build.ps1 -Package hands the package to Build-Web.ps1;
# here assemble-web.py embeds it next to the simulator from build-web-linux.sh.
if [[ -f "$root/build/web/simulator.wasm" ]]; then
  python3 -I "$here/assemble-web.py" "$root" "$root/build/web/simulator.wasm" \
    "$root/build/official-web/FM1-Fart-Workbench-local.html" \
    --package generated/FM1_OFFICIAL_OPEN.fwsc build-identity.json ${FM1_SOURCE_URL:+"$FM1_SOURCE_URL"}
else
  echo "No build/web/simulator.wasm: run tools/build-web-linux.sh, then rerun for the flashing page"
fi
echo "Firmware: $build/sdk.elf"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
# Faithfulness proof for tools/build-firmware-linux.sh: build M-VAVE's
# official V14 development kit with it (toolchain 2.5.2, as the kit pins)
# and compare the package byte for byte with the one the hosted workbench
# flashes. See docs/DEVICE-BUILD.md.
#
# Environment (defaults are the durable copies on this machine):
#   FM1_KIT_ZIP        FM1-Open-V14-Development-Kit-workbench-uk.zip
#                      (default ~/opt/fm1-reference/kit.zip, sha256 43814e10...)
#   FM1_OFFICIAL_FWSC  the hosted workbench's V14 package
#                      (default ~/opt/fm1-reference/FM1_OFFICIAL_OPEN_V14.fwsc, sha256 7e7b6d26...)
#   FM1_PI32_TOOLCHAIN JieLi 2.5.2 pi32 dir (default ~/opt/jieli-2.5.2/pi32,
#                      innoextract of 2.5.2.exe, sha256 1ec78e33...)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
kit="${FM1_KIT_ZIP:-$HOME/opt/fm1-reference/kit.zip}"
official="${FM1_OFFICIAL_FWSC:-$HOME/opt/fm1-reference/FM1_OFFICIAL_OPEN_V14.fwsc}"
export FM1_PI32_TOOLCHAIN="${FM1_PI32_TOOLCHAIN:-$HOME/opt/jieli-2.5.2/pi32}"
work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
unzip -q "$kit" -d "$work"
FM1_ROOT="$work" "$here/build-firmware-linux.sh" >"$work/build.log" 2>&1 || { tail -20 "$work/build.log"; exit 1; }
out="$work/build/dx7/generated/FM1_OFFICIAL_OPEN.fwsc"
sha256sum "$out" "$official"
cmp "$out" "$official" && echo "kit build is byte-identical to the official V14 package"

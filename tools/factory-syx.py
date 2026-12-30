#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
"""Write M-VAVE's V15 factory DX7 bank (app/fm_factory.inc) as four 32-voice
DX7 bulk dumps, one per library group A-D. The device build leaves this bank
out (docs/DEVICE-BUILD.md); write these back with the workbench's voice
library to restore it. The decoder is the same as fm_factory.c's, and the
expanded VMEM is checked against the SHA-256 in the .inc header.

usage: factory-syx.py [OUTDIR]   (default build/release)
"""
import hashlib, pathlib, re, sys

root = pathlib.Path(__file__).resolve().parent.parent
inc = (root / "app/fm_factory.inc").read_text()
want = re.search(r"VMEM SHA-256: ([0-9a-f]{64})", inc).group(1)
packed = [int(x) for x in re.findall(r"\d+", inc[inc.index("{"):inc.rindex("}")])]
raw = bytearray()
at = 0
while at < len(packed):
    token = packed[at]; at += 1
    if token < 128:
        raw.append(token)
        continue
    low = packed[at]; at += 1
    distance = low & 127
    if low & 128:
        distance |= packed[at] << 7; at += 1
    for _ in range(token - 128 + 3):
        raw.append(raw[-distance])
if len(raw) != 128 * 128 or hashlib.sha256(raw).hexdigest() != want:
    sys.exit(f"decoded bank does not match the .inc header ({len(raw)} bytes)")
out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else root / "build/release"
out.mkdir(parents=True, exist_ok=True)
for group in range(4):
    vmem = bytes(raw[group * 4096:(group + 1) * 4096])
    syx = bytes([0xF0, 0x43, 0x00, 0x09, 0x20, 0x00]) + vmem + bytes([(-sum(vmem)) & 127, 0xF7])
    path = out / f"V15-factory-{'ABCD'[group]}.syx"
    path.write_bytes(syx)
    names = [vmem[i * 128 + 118:i * 128 + 128].decode("ascii", "replace").rstrip() for i in (0, 31)]
    print(f"{path} {len(syx)} bytes {hashlib.sha256(syx).hexdigest()[:16]} ({names[0]} .. {names[1]})")

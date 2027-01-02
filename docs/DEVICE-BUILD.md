# Device firmware: building on Linux, flashing, storage (2026-12-30)

**Status (2026-12-31):** the device build has everything the browser has:
TRAIL OFF, all five knob pages, nine places, the bowl's water. It fits
M-VAVE's flash layout unchanged, with 45 bytes to spare (2027-01-01); see
[Fitting the full set](#fitting-the-full-set-2026-12-31) for how. The table
and the memory figures below it are the first package's (2026-12-30, 16
types, 8 places, 3 pages). To make room, the device build leaves out the compiled-in V15
DX7 factory bank. The DX7 library groups are
written back from `.syx` after flashing (see [Migration](#migration-from-stock)).
Nothing has been flashed or run on hardware.

| | |
|---|---|
| Package | `build/release/FM1-fart-synth-924aa22b.fwsc`, 492,084 bytes |
| sha256 | `5e28fdac16a1676693fd2aba7304e0e8d5637c11cff999782630fb301c7e3ca5` |
| Build id | `924aa22b4286560f778ca27a4f6b7dab194fdfd8a530725419543600886b83ac` |
| Flashing page | `build/release/FM1-Fart-Workbench-local.html` (carries this package) |
| V15 DX7 groups | `build/release/V15-factory-{A,B,C,D}.syx` (`tools/factory-syx.py`) |
| App image | 453,616 of 453,921 bytes, **305 spare** |
| Free heap | 232,940 bytes (needs ≥ 49,152) |

`build/` is gitignored. These files are rebuilt by the commands below, and
the build is deterministic: two runs give the same sha256.

## Build

Prerequisites, all user-local:

| What | Where | Notes |
|---|---|---|
| Wine 10.0 | system | `WINEDEBUG=-all` is set by the script |
| JieLi Windows toolchain 2.5.3 | `WINEPREFIX=~/.wine-jieli`, `C:\JL\pi32` | Unpacked from `2.5.3.exe` with `innoextract`; the installer never ran. The script checks all 22 files against `sdk/manifest.json`. |
| .NET 8 SDK | `~/opt/dotnet` | `dotnet-install.sh --channel 8.0 --install-dir ~/opt/dotnet`; runs `sdk/Package.cs` unchanged |
| WASI SDK 27 | `~/opt/wasi-sdk-27.0-x86_64-linux` | only for the simulator and the flashing page |
| JieLi toolchain 2.5.2 | `~/opt/jieli-2.5.2/pi32` | only for the faithfulness check; `innoextract` of https://jl-update.oss-cn-shenzhen.aliyuncs.com/2.5.2.exe (sha256 `1ec78e3315a5…`, not kept: disk) |
| M-VAVE references | `~/opt/fm1-reference/` | V14 kit zip (`43814e10…`), the hosted workbench's V14 package (`7e7b6d26…`), V15 (`db1642b2…`), and a stock b108106 build for RAM deltas |

```sh
tools/build-web-linux.sh            # simulator; needed for the flashing page
tools/build-firmware-linux.sh       # firmware: build/dx7/, then the page
tools/check-kit-faithful.sh         # optional: M-VAVE's kit -> official package, byte for byte
tools/factory-syx.py                # V15 DX7 groups as .syx into build/release/
```

`build-firmware-linux.sh` is `sdk/Build.ps1 -FirmwareOnly` in bash, with:

- the same preflight checks: version.h, the 22 toolchain hashes, `synth.json`
  (schema/API/ABI, `fm1_block.h` and `libfm1_engine.a` hashes, portable
  coefficient tables), every `sdk/` payload hash, no unexpected `sdk/` file;
- the same compile flags and per-file exceptions (`-fno-lto` on screen,
  transfer and midi_router; `-Oz` on the control-only files), the same
  source order and build identity, the same link line and linker script;
- **deliberate differences** (see also [Fitting the full
  set](#fitting-the-full-set-2026-12-31)): `-Oz` on `app/fart_core.c` and
  `app/fart.c`. Without it the image does not fit. `sdk/` is locked, so
  Build.ps1 itself can't carry this, and a Windows Build.ps1 build of this
  tree comes out too big. Use this script;
- `Test-Firmware` ported to Python (`tools/fm1fw.py check`): registration
  tables, required and forbidden symbols, link inputs, ACL pools, heap
  ≥ 49,152 bytes, every audio callback in internal SRAM, ELF sections. It
  also requires our own audio-path functions (`fart_mix`, `fart_render`,
  ...) to be in SRAM;
- a size check against the layout before packaging (it stops and says by
  how much if the image is too big);
- packaging through `sdk/Package.cs` itself, compiled by `tools/fm1pack`.

Not ported: `Build.ps1 -Package` (it also needs `FM1_SOURCE_URL`). The
equivalent page step is `assemble-web.py --package`, run automatically
when there is a package and a simulator wasm. It writes
`build/official-web/FM1-Fart-Workbench-local.html`, marked "local build,
not for distribution" unless `FM1_SOURCE_URL` is set.

Outputs in `build/dx7/`: `sdk.elf`, `sdk.map`, `sdk.nm`,
`firmware-report.json`, `ram-report.json`, `build-identity.json`,
`generated/FM1_OFFICIAL_OPEN.fwsc` and `package-report.json`.
`FM1_BASELINE=~/opt/fm1-reference/stock-b108106-build` adds a delta against
stock to `ram-report.json`. `FM1_EXTRA_OPTS_FILES` and `FM1_EXTRA_OPTS`
exist for size experiments only. Copy a build you want to keep into
`build/release/` under its build id, as was done for `924aa22b`.

### Proof that the pipeline is faithful

- `tools/check-kit-faithful.sh` builds M-VAVE's development kit
  (`open.m-vave.com/releases/V14/43814e10…/FM1-Open-V14-Development-Kit-workbench-uk.zip`,
  which pins toolchain 2.5.2) with this script. The resulting
  `FM1_OFFICIAL_OPEN.fwsc` is **identical** to the package the hosted
  workbench flashes: 492,084 bytes, sha256 `7e7b6d26…fd0c6`, build id
  `de48badc…`. This covers compile, LTO link, objcopy, packaging and
  identity. Re-run after the toolchain moved to `~/opt`: still identical.
- Repacking the app image unpacked from the official package
  (`tools/fm1fw.py unpack`) with our .NET Package.cs reproduces it byte for
  byte too. Unpacking our own package gives back exactly
  `build/dx7/generated/app.bin` (CRC ok).
- This repo's base, upstream b108106, is **not** that release. It is a
  later commit with a different `libfm1_engine.a`, pinned to 2.5.3. Stock
  b108106 built here (with no fart code) gives a 492,084-byte package
  (sha256 `45871b63…`, deterministic). Nothing official exists to compare
  it against.

## Memory

App image limit (Package.cs: 0xff000 − 524 KiB user − 4 KiB BTIF − 32 KiB VM
− header): **453,921 bytes**. All numbers are from link maps, toolchain 2.5.3.

| Build | App image | Spare | Free heap (needs ≥ 49,152) |
|---|---|---|---|
| Official V14 kit (2.5.2) | 453,736 | 185 | 247,372 |
| Stock b108106 | 453,640 | 281 | 247,340 |
| Ours before option 2, Build.ps1 flags | 470,776 | −16,855 | 211,084 |
| **Ours, shipped (no factory bank, `-Oz`, trims)** | **453,616** | **305** | **232,940** |

The shipped build against stock b108106 (input sections from `app/`):

| Section | Change |
|---|---|
| `.volatile_ram_code` (audio code in SRAM, also in the image) | +5,886 |
| `.volatile_ram.fm1` (audio tables in SRAM, also in the image) | +904 |
| `.text` (flash) | +3,014 |
| `.rodata` (flash; the factory bank was 10,517) | −9,804 |
| `.bss` (SRAM, not in the image) | +7,591 |
| App image | −24 |
| Heap | −14,400 |

`.bss` grows by the fart voice state (`sizeof(fart_t)` = 21,208), the 1 KiB
render block, rings, types, kit maps and the 656-byte save record. It
shrinks by the 16 KiB buffer the factory bank was expanded into at boot.
Biggest items: `fart_mix` 3,118 bytes, `fart_place_set` 738, room
`recipes` 592, `fart_page_draw` 604, `fart_save` 236.

### How it fits

M-VAVE filled the image to within 281 bytes (stock b108106), and the engine
(385 KB) is sealed. What paid for the fart synth:

1. **No V15 DX7 factory bank on the device** (`app/fm_factory.c`, outside
   `FM1_HOST_TEST`). That frees 10,517 bytes of flash and 16 KiB of RAM.
   The browser simulator keeps the bank, so it still has its 128 voices.
2. **`-Oz` on `fart_core.c` and `fart.c`** (about 5.6 KB).
3. **Small trims, with no change to the sound.** Room recipes are stored as
   int16 (Hz, tenths of a ms, thousandths). They decode to bit-identical
   floats: this was checked against the old float table, and all 57
   harness WAVs are byte-identical before and after. The two wet-burst
   tuning sites now share a function. The fart page has one help line
   instead of four and shorter notices. The two MIDI taps share one body.
   Loading a saved record clamps fields instead of checking each one.

305 bytes is not much. A feature added later will likely need a trim
somewhere else.

### Fitting the full set (2026-12-31)

With every browser feature switched on, the image was 3,559 bytes over. It is
now 453,908 bytes: 13 spare, free heap 227,564. No feature, place or type
was dropped, and nothing changed in the sound: 85 harness WAVs (every type,
place, echo, tail, knob and water setting) are byte-identical before and
after in the browser build. What paid for it, in bytes:

| Change | Saved |
|---|---|
| `app/board/panel.c` with `-Oz` (start-up and control reads, no audio) | 960 |
| `app/screen.c` through LTO, which Build.ps1 avoids | 896 |
| Room recipes: only what differs from a plain place, read in place | 600 |
| The loader for old browser saves is browser-only | 350 |
| Checks that could never trigger, repeated formulas, start-up defaults, factory types without padding | 660 |
| Allpass lines moved to the end of `fart_t` (shorter addressing) | 190 |

The size options apply only when the tree has `app/fart_core.c`, so
`check-kit-faithful.sh` still tests M-VAVE's own flags.

**The LTO risk.** Build.ps1 keeps three files out of LTO because the plugin
can drop our function in favour of an empty weak default in the engine.
That is real: with `midi_router.c` in LTO the image is 350 bytes smaller,
passes M-VAVE's checks, and has no MIDI input at all. `fm1fw.py check` now
fails on any function in `app/` that loses to a weak default. `screen.c`
loses none.

### DX7 voices on the device

- Library groups A–D that were never written play **EMPTY BANK**: a DX7
  INIT VOICE (algorithm 1, one sine carrier at level 99) with that name.
  So a program from an empty group sounds and reads as unset. It does not
  crash or play silence. Exporting an empty group gives 32 of them.
- Written groups work as on stock. *Replace this group with the selected
  32-voice file* (workbench, Independent voice library) is stock code and
  unchanged.
- Projects keep their own DX7 patches, and the factory demo projects
  (`presets.c`) have their own recipes, so neither depends on the bank.

## Migration from stock

Before flashing, on the firmware you are on now:

1. **Back up**, with M-VAVE's workbench (https://open.m-vave.com/fm1-workbench),
   Projects & sounds:
   - every project slot you care about (load each one, export `.fm1`);
   - the sample bank: *Read device sample bank*, then back it up as `.fm1s`;
   - PLAY-mode timbre edits as `.fm1t`.
2. **Export the DX7 groups:** for each group A–D, *Read this group*, then
   *Export this group as .syx*.
   - On stock Open V14 with an empty library, this exports the built-in V15
     factory voices. With groups you wrote yourself, it exports yours.
   - Original V15 firmware has no project-library functions, so nothing
     can be exported there. Its voices are the V15 factory bank, which
     `tools/factory-syx.py` reproduces (`build/release/V15-factory-A…D.syx`,
     checked against the bank's VMEM SHA-256).
   - Keep the four `V15-factory-*.syx` files as a fallback either way.

Then flash (next section), and afterwards:

3. In Projects & sounds → Independent voice library, for each group A–D
   pick the group, choose its `.syx` file, and *Replace this group with the
   selected 32-voice file*.
4. If the sample check says the bank is not ready, write the `.fm1s` backup.
   A bank bigger than 442,368 bytes is refused (see below), so reduce it
   first.

## Flashing

1. Open `build/release/FM1-Fart-Workbench-local.html` in Chrome or Edge
   (it opens in English; the picker top right switches language)
   (Web MIDI with SysEx) from `file://` or HTTPS. The hosted workbench can
   only flash its own built-in V14 or V15 and has no way to load a local
   file. The local page's own firmware entry is this build.
2. Device update → connect over USB → check the version and build id → *Start
   update*. Keep USB and power connected until the device restarts and the
   page confirms build id `924aa22b…`. The device reports the same V14
   product id (`FM-1_8000014`), so it may say "different firmware
   detected": follow its *Enable force flash* steps.
3. Do the migration steps 3–4 above.

**Back to stock Open V14:** hosted workbench → Device update → *Switch to
Official Open firmware* (use force flash, since the build id differs).
Projects, samples and the DX7 groups you wrote are in the same layout, so
they are kept. Stock V14 also has the factory bank built in again for any
group left empty. The fart sector is ignored, and the next large sample
bank overwrites it.

**Back to original V15:** hosted workbench → *Restore original V15*. It
installs `FM-1_015.fwsc` (sha256 `db1642b2…`, the same file as
`sdk/firmware/` and `~/opt/fm1-reference/V15.bin`) and rewrites all four
voice banks with the 128 factory voices. Open projects and samples are not
compatible with V15 and may be erased, so export them first. M-VAVE also
publishes V15 at https://www.m-vave.com/download (PC Firmware / FM-1 V15).

## Saved types and kit maps in flash

The sector is `GROOVE_FART_OFFSET` = user offset 512,000: the 4 KiB directly
below the DX7 library, taken off the top of the sample bank. It is the same
carve M-VAVE made for the library (`app/instrument.h`).

- **Contents:** 17 types (20 params + place + 11-char name, 32 bytes each)
  and a 16-pad kit map for each of the 16 project slots, in an 816-byte
  record: magic `FMF1`, version 1, length, sequence, CRC-32.
- **Wear:** five records per sector are appended in turn, and the newest
  valid one wins. A torn write falls back to the previous record. The sector
  is erased once per five saves.
- **Power safety on compaction:** when the sector is full, the new record
  commits in the shared staging sector first (journal `FMFJ`), as the DX7
  library does. Then the sector is erased and rewritten. `recover_staging()`
  in project.c and the next fart save finish an interrupted copy, and boot
  only reads.
- **SAVE on the fart page** writes it ("SAVED"; "SAVE FAILED" on
  a flash error). Elsewhere, SAVE still opens the project page. Unsaved
  edits are lost at power-off, the same as stock project edits.
- **Kit maps follow the project slot,** not the project file. Saving a
  project to another slot starts that slot with its own map. Project files
  and records are unchanged, so they stay stock-compatible.
- **Sample bank:** the device refuses new banks over 442,368 bytes (was
  446,464), which is about 0.17 s less. The workbench's capability check
  accepts only 446,464, so the device keeps reporting that value. The hosted
  workbench will therefore offer the old size, and the device refuses a
  bank in the last 4 KiB (cleanly, before anything is erased). Our own page
  caps at 442,368.
- **Legacy banks** larger than that (written by stock V14) stay readable,
  as the README promises. The fart sector is then left alone, factory types
  are used, and SAVE says "REDUCE SAMPLE BANK". The DX7
  library keeps its V14 boundary, so such a bank does not block it.
- **Simulator:** it keeps its whole flash image in localStorage, so the
  sector persists with no new code. `node tests/fart-harness.mjs store`
  tests save, power cycle, reload, per-project maps, compaction, journal
  recovery and the legacy-bank guard.

## Not verified on hardware

Everything in this file. In particular:

- that this package boots and runs. The kit proof shows the pipeline gives
  M-VAVE's bytes, not that the device runs ours;
- the EMPTY BANK init voice and writing groups back on the device. The
  simulator still has the factory bank, so it never exercises the
  device-side empty-group path. The `.syx` files pass the workbench's own
  parser (32 voices each), but nobody has written them to a device;
- CPU: the fart voice runs after `fm1_engine_render`, outside the engine's
  overload guard. `peak_ticks` is unmeasured, and `-Oz` makes the DSP
  slower by an unknown amount. `fart_place_set` now decodes its recipe
  into a 148-byte stack copy, possibly from the audio interrupt (on a
  type or place change), so a bit more ISR stack is used;
- the audio ISR calls `memset` in flash once per block (render buffer
  clear). Stock pluck, PSG, 303 and sampler renders do the same, so this
  looks tolerated, but it is not proven safe during flash writes;
- flash erase and write timing while audio runs, and whether the 5-record
  log and staging journal behave on real NOR flash (only the simulator's
  emulation was tested);
- the hosted workbench's reaction to a refused 442,369–446,464-byte bank,
  and the force-flash flow with our build id from the local page.

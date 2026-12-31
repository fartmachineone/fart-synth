# MVP status (2026-12-30)

Built against a reviewed design document
(not included here). Every check below is
machine-made. **Nobody has listened to it yet**, and the page has not been
opened in a real browser.

## Build and open

```sh
tools/build-web-linux.sh          # needs WASI SDK 27; FM1_WASI_SDK=/path overrides the default
node tests/page-check.mjs         # page sanity in Node
node tests/browser-lang.mjs       # headless Chromium: English, no console errors, wasm boots
node tests/fart-harness.mjs       # all sections; or name some: types trail tails echo water places pitch knobs seq store cpu
tools/build-firmware-linux.sh       # device firmware under Wine; see docs/DEVICE-BUILD.md
```

Output: `build/preview/index.html`, one self-contained file (~1.05 MB, wasm
~317 KB, 34 C files, about 4 s). It uses `crypto.subtle` to check the
embedded wasm, so open it from `file://` or over HTTPS (for example behind
`tailscale serve`). Plain `http://` from another host will not start.

In the simulator: select a track, open ACTIONS (SEQ+EDIT), pick
**FART TRACK ON / OFF**, press SAVE. EDIT on that track opens the fart page:
PRESETS = type, ALGORITHM = place, SELECT = knob page 1-3 (1-5 in the browser), K1-K4 = the
parameters. On the 808 track the fart track runs in kit mode: each pad
plays a type (pad n -> type n+1), and pressing a key on the fart page picks
that pad so PRESETS sets its type. SAVE on the fart page stores the 16
types and every project slot's kit map in flash (docs/DEVICE-BUILD.md).

## What works (verified by the harness)

All harness checks pass (`node tests/fart-harness.mjs`, 11 s). WAVs and
`report.json` are in `renders/` (gitignored).

- **16 types**, key C4 held 1 s: no NaN/Inf, no clipped samples, peaks
  -6.2 to -13.6 dBFS (SILENT -32), RMS -19 to -32 dB (SILENT -45.5, hiss
  only, centroid 1.95 kHz), sound length 0.24 s (QUICKIE) to 3.98 s
  (CHURCH PEW), centroids 270-1037 Hz, dominant octave band 250 Hz for 12
  of 16.
- **Type 17, TRAIL OFF (browser build only)**: a long note that climbs in
  pitch and fades as the gas runs out. Held at C4 it lasts about 5.5 s, rises
  about 10 semitones and drops about 20 dB; higher keys are shorter. Guarded by
  `FART_TRAIL` (set from `FM1_OPEN_WEB`), because the device image has no
  flash to spare; the device build keeps 16 types.
- **Knob page 4 (browser build only), every type**: HOLD (share of the gas
  before the tail starts, up to 90%), CLIMB (0 to 3 octaves up), FADE (0 none,
  64 fades to nothing at the end, 127 sooner), ECHO (x1/4 to x4 on the place's
  reverb time and the stadium's repeats, 64 = as designed; above 64 the places
  without a room gain one). HOLD does nothing without CLIMB or FADE. The first
  16 types default to 0, 0, 0, 64 and render byte-identical to before. Browser
  saves use 816-byte records; the three older layouts still load.
- **TOILET BOWL place (browser build only)**: a bowl with someone sat on it,
  heard from the room. Ninth place, after STADIUM PA. Modelled on the geometry
  (about 8 litres of air over the water, hard walls, a soft lid, a 10-15 mm
  slot under the seat as the only way out), not on recordings:
  - the slot and the air behind it resonate at 225 Hz (Helmholtz): a boom of
    about +10 dB, then 12 dB per octave down;
  - above that, four standing waves of the bowl (560, 770, 1100, 1420 Hz,
    ringing about 30 ms) with dips between them: the hollow sound;
  - the body soaks up the rest: a broad leak near 2 kHz about 10 dB down, a
    low-pass at 3.5 kHz, a small tiled room behind.

  Measured against open air, all 16 audible types: 125 Hz +2 to +5 dB, 250 Hz
  0 to +6, 500 Hz and 1 kHz -5 to -9, 2 kHz -9 to -13, 4 kHz -19 to -21; level
  within 2 dB for most, the high and squeaky ones lose 3 to 7 dB. Before this the
  bowl was within 3 dB of open air in every octave. In the bowl the dry share
  of PLACE MIX is squared, so the default mix lets almost no open-air sound past.
- **Knob page 5 (browser build only), the water in the bowl**: PLOPS (how
  often things land while the note sounds, and once more just after; 0 = none,
  the default, so the bowl is dry until it is turned up), PLOP SIZE (small and
  high to big and low; 64 as before), SPLASH (how many plops splash; 0 = none),
  WATER (level; 64 as recorded). A plop is an impact click, a short gap, a low
  bubble at 185-425 Hz and stragglers; a splash adds a noise burst and
  droplets. The water sounds inside the same cavity as the note, so it booms
  and is muffled with it. WET no longer affects it. Does nothing in other places.
- **8 places**, same short QUICKIE in each. RT60 estimate (Schroeder T20):
  open air 0.15, jeans 0.06, under covers 0.06, hard chair 0.12,
  bathroom 0.72, stairwell 3.81, church pew 5.34, stadium PA 2.67 s
  (design: 0.7 / 4 / 5.5 / 2.5). Rooms decorrelate stereo (corr 0.64-0.76
  vs ~1.0 dry). Every pair of places differs by > 0.1 s of tail or > 2 dB
  of third-octave spectrum.
- **Pitch follows keys, body stays put**: pulse-rate intervals from C2 are
  11.8, 16.7, 23.5, 28.4, 35.2, 42.1 st for keyed 12, 17, 24, 29, 36, 43.
  Body resonance peak moves 1.2 st while the pulse moves 23.5 st (measured
  where the pulse is below 160 Hz; above that the peak picker lands on
  harmonics and says nothing about the body).
- **Every knob changes the output**: 4 takes at 8 and 4 at 120, a feature
  counts only if the means differ by more than 3x the take-to-take spread.
  Strongest: PRESSURE (26 dB, centroid 1735 -> 484 Hz), LEVEL, WET
  (centroid 525 -> 1021 Hz), BRIGHT, SIZE (pulse strength, spectrum),
  TENSION (centroid, RT, flutter). Weakest: STRAIN (only envelope flutter,
  0.7 -> 0.3) and SPUTTER (RMS and flutter). The knob labels on each page
  match the control map.
- **Sequencer**: 808 track in kit mode, loop length 16, 8 steps
  programmed with 8 different pads (types 1,2,3,4,5,7,9,10), 120 BPM.
  Over 4.5 s the voice received 18 note-ons (expected ~18), each with the
  right type, worst timing error 2.72 ms against the step grid (one audio
  block is 2.90 ms), and all 18 are audible as an energy jump or a
  spectral change. The steps were entered with step-edit on the STEPS
  page, not live REC.
- **CPU (host proxy only)**: wasm in Node on this x86 box, best of 5 runs
  of 1500 blocks. Fart voice cost per 128-frame block, minus a muted-source
  baseline: open air 5.25 us, stairwell 7.0 us, stadium 8.2 us; stock pluck
  track with 8 keys 2.98 us. **Ratio fart/pluck8: 1.8x open air, 2.3-2.8x
  with a room.** This says nothing reliable about the Cortex-M target; the
  fart voice is float-heavy and the pluck may not be. Measure `peak_ticks`
  on the device.
- **Storage** (`store`): SAVE, power cycle (new instance from the old
  flash image), the edited type and the 808 kit map come back; per-project
  maps; compaction after six saves; recovery from an interrupted
  compaction; a legacy sample bank over the new limit blocks the sector
  without touching it; stock project bytes unchanged.
- **Page**: `tests/page-check.mjs` compiles all 3 inline scripts, checks the
  embedded wasm SHA-256, instantiates it with no imports (as Simulator.js
  does), opens the fart page, sees the right knob labels, renders audio
  (peak 0.37) and finds a lit LCD.

## Against the definition of done

"The user opens one HTML page, picks the fart track, plays keys, turns K1-K4
across three pages and hears each change, steps through 16 types and 8
places, records a 16-step pattern with different types on different steps,
and plays it back."

| Part | State |
|---|---|
| One HTML page | built; loads in Node; **not opened in a browser** |
| Pick the fart track, play keys | works in the sim through the real panel controls |
| K1-K4 x 3 pages change the sound | measured; **not heard** |
| 16 types, 8 places | all render cleanly; **not heard** |
| Record a 16-step pattern with different types, play back | step-entry on the 808 track works and plays back on time; live REC not exercised |

So: mechanically done, aurally unverified. Realism tuning (step 3 of the
build order: against CompuFart and real recordings) has not started; the
CompuFart reference model was not ported into the harness.

## Deviations from the review

- The knob page is drawn by `app/fart_page.inc` (included from `screen.c`)
  using screen.c's own knob drawing, not an `fm1_param_t` table: the
  parameters live in the app, not an engine, and the table would only add
  an indirection.
- The SVFs and math are local to `fart_core.c` rather than `dsp_math.h`,
  to keep fart_core free of FM1 headers as the task asked.
- The valve keeps a fixed flap frequency and sets the cavity charge time
  to (period - 1.6 x measured open time), so the pulse shape (and with it
  the spectral envelope) stays fixed and only the rate follows the key.
  A plain relaxation oscillator made the whole spectrum slide with the
  key, like a kazoo. Pitch still sags as gas runs out because the charge
  rate scales with reservoir pressure (not measured).
- Kit hits play a fixed note (60) as one-shots; the key sets the type only.
- `tools/assemble-web.py` patches `Simulator.js` at assembly time so page
  19 (the fart page) counts as a playable page; `sdk/` is untouched.
- Sputter and rough are rolled once per cycle; the leak square root is
  refreshed every 16 samples, as suggested.
- Room RT60 settings sit about 1.3x over the targets because the in-loop
  damping shortens the broadband decay.

## Known problems and open items

- Not listened to. The numbers say "pulsed, low-mid, decaying"; they
  cannot say "sounds like a fart".
- Above ~C5 the pulse rate tops out around 450-500 Hz (cavity inflow cap).
- STRAIN is subtle; SPUTTER at default CLASSIC settings changes little.
- Fart track volume: turning it on sets the stock source's volume to 0 and
  restores it on off, but a project saved while on keeps volume 0.
- Changing place mid-tail swaps the room without clearing it.
- Types and kit maps persist only through SAVE on the fart page; which
  track is the fart track is still RAM-only (resets on boot).
- Hold-EDIT on the fart track opens the stock editor of the muted source.
- **Device firmware: built, not flashed.** `tools/build-firmware-linux.sh`
  (proven byte-identical on M-VAVE's V14 kit) gives
  `build/release/FM1-fart-synth-924aa22b.fwsc` and a flashing page. It fits
  the stock layout with 305 bytes spare (heap 233 KB free) because the
  device build drops the V15 DX7 factory bank: write groups A-D back from
  `.syx` after flashing. Details, migration and the unverified list:
  docs/DEVICE-BUILD.md.
- Harness-only exports (`fart_test_*`) exist only in the wasm build.

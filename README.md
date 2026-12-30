# FM-1 fart synth

A custom firmware for the M-VAVE FM-1 that plays realistic farts: pressure, tension, wetness and cheek dials, places (pants, chair, shower, stairwell, PA and more), pitch from the keys, and saved types you can sequence or map across the keyboard.

Built on M-VAVE's FM1 Open (GPLv3 with the FM1 SDK linking exception). Work starts in the browser simulator, then moves to device firmware.

**Try it in your browser:** https://fartmachineone.github.io/fart-synth/ (desktop Chrome or Edge). In the simulator, Shift-click SEQ to hold it, click EDIT to open the actions menu, turn SELECT to **FART TRACK ON**, press SAVE, then EDIT opens the fart page: PRESETS picks the type, ALGORITHM the place, SELECT the knob page, K1-K4 the knobs.

Nothing here has run on real hardware yet. Device builds are described in `docs/DEVICE-BUILD.md`; back up your FM-1 before flashing anything.

## Upstream

The tree is FM1 Open imported at upstream commit
`b108106635303cba1303393f4bb7e387c41e5ded` (2026-12-21, "Keep unrelated FM1
edits separate in undo and redo", V14) from https://github.com/m-vave/fm1_open.
Upstream's own README is kept as `README.fm1_open.md`; `LICENSE.md` and
`THIRD_PARTY.md` are upstream's and still apply. Nothing under `sdk/` is
modified, because the firmware build hash-checks it.

## Status

MVP in the browser simulator: see `docs/MVP-STATUS.md`.

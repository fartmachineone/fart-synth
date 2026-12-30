// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Drive the FM1 Open browser simulator (build/web/simulator.wasm) from Node:
// the same exports sdk/Simulator.js uses (sim_boot, sim_control, sim_render).
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

export const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../..');
export const SR = 44100, BLOCK = 128;
export const FLASH_BYTES = 536576;
// app/instrument.h: fart sector below the DX7 library; shared staging sector.
export const FLASH = { SAMPLE: 69632, FART: 512000, STAGE: 65536, SAMPLE_LIMIT: 442368 };
export const BTN = { OCT_DOWN: 0, OCT_UP: 1, FX: 2, SCL: 3, ENV: 4, LFO: 5, EDIT: 6, GLO: 7,
  HOME: 8, SAVE: 9, ARP: 10, SEQ: 11, PLAY: 12, REC: 13 };
export const ENC = { SELECT: 0, ALGO: 1, K1: 2, K2: 3, K3: 4, K4: 5, PRESETS: 6 };
export const PAGE = { OVERVIEW: 0, STEPS: 1, PROJECT: 8, ACTIONS: 12, FART: 19 };
const WHITE = [0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26];

export function loadModule(wasmPath = path.join(ROOT, 'build/web/simulator.wasm')) {
  return new WebAssembly.Module(fs.readFileSync(wasmPath));
}

export class Sim {
  // `flash` (536576 bytes) restores a saved device image and boots without
  // clearing it, as sdk/Simulator.js does with its localStorage copy: a
  // power cycle is a new instance plus the old instance's flash().
  constructor(module, flash) {
    this.x = new WebAssembly.Instance(module, {}).exports;
    if (this.x._initialize) this.x._initialize();
    if (flash) new Uint8Array(this.mem, this.x.sim_flash(), FLASH_BYTES).set(flash);
    this.x.sim_boot(flash ? 0 : 1);
    this.frames = 0;
  }
  flash() { return new Uint8Array(this.mem, this.x.sim_flash(), FLASH_BYTES).slice(); }
  get mem() { return this.x.memory.buffer; }
  state() { return new Uint8Array(this.mem, this.x.sim_state(), 225).slice(); }
  page() { return this.state()[1]; }
  track() { return this.state()[0]; }
  knobs() {
    const b = new Uint8Array(this.mem, this.x.sim_knobs(), 128), s = i => {
      let t = ''; for (let k = i; k < i + 16 && b[k]; k++) t += String.fromCharCode(b[k]); return t; };
    return [0, 1, 2, 3].map(c => ({ label: s(c * 32), value: s(c * 32 + 16) }));
  }
  // One block of stereo float output (the simulator keeps one block of latency).
  block() { this.frames += BLOCK; return new Float32Array(this.mem, this.x.sim_render(), BLOCK * 2).slice(); }
  // Render seconds of audio; returns {left,right} Float32Arrays; onBlock(i) may poke controls.
  render(seconds, onBlock) {
    const n = Math.ceil(seconds * SR / BLOCK), L = new Float32Array(n * BLOCK), R = new Float32Array(n * BLOCK);
    for (let b = 0; b < n; b++) {
      if (onBlock) onBlock(b, b * BLOCK / SR);
      const o = this.block();
      for (let i = 0; i < BLOCK; i++) { L[b * BLOCK + i] = o[2 * i]; R[b * BLOCK + i] = o[2 * i + 1]; }
    }
    return { left: L, right: R };
  }
  idle(seconds) { const n = Math.ceil(seconds * SR / BLOCK); for (let b = 0; b < n; b++) this.x.sim_render(); this.frames += n * BLOCK; }
  button(i, down) { this.x.sim_control(0, i, down ? 1 : 0); }
  tap(i) { this.button(i, 1); this.button(i, 0); }
  key(i, down) { this.x.sim_control(1, i, down ? 1 : 0); }
  turn(enc, delta) {
    while (delta) { const d = Math.max(-127, Math.min(127, delta)); this.x.sim_control(2, enc, d); delta -= d; this.idle(0.05); }
  }
  // Exact knob edit through the browser LCD path (no encoder acceleration).
  setKnob(col, value) {
    const cur = parseInt(this.knobs()[col].value, 10);
    if (!Number.isFinite(cur)) throw Error(`knob ${col} has no numeric value`);
    const d = value - cur; if (!d) return;
    const r = this.x.sim_lcd(this.x.sim_lcd_context(), 0, col, this.track(), d);
    if (r) throw Error(`sim_lcd refused knob ${col}: ${r}`);
    const now = parseInt(this.knobs()[col].value, 10);
    if (now !== value) throw Error(`knob ${col}: wanted ${value}, got ${now}`);
  }
  selectTrack(t) { if (this.page() !== PAGE.OVERVIEW) this.tap(BTN.HOME); this.turn(ENC.SELECT, t - this.track()); }
  // ACTIONS menu (SEQ+EDIT) -> "FART TRACK ON / OFF" (action 19) -> SAVE -> HOME.
  toggleFartTrack() {
    this.button(BTN.SEQ, 1); this.button(BTN.EDIT, 1); this.button(BTN.EDIT, 0); this.button(BTN.SEQ, 0);
    if (this.page() !== PAGE.ACTIONS) throw Error('ACTIONS page did not open');
    this.turn(ENC.SELECT, 40); this.turn(ENC.SELECT, -1); // clamp to the last, then one up
    this.tap(BTN.SAVE); this.idle(0.05);
    this.tap(BTN.HOME); this.idle(0.05);
  }
  openFartPage() {
    this.tap(BTN.EDIT); this.idle(0.05);
    if (this.page() !== PAGE.FART) throw Error(`EDIT opened page ${this.page()}, not the fart page`);
  }
  whiteKey(i) { return WHITE[i]; }
}

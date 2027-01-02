// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Power-on on the fart page: first start, a saved project with the fart voice, one without it, one with every track in use.
import { Sim, loadModule, BTN, ENC, PAGE } from './lib/sim.mjs';
const mod = loadModule();
const check = (what, ok, got = '') => { console.log(`${ok ? 'ok  ' : 'FAIL'} ${what} ${ok ? '' : got}`); if (!ok) process.exitCode = 1; };
const boot = flash => { const s = new Sim(mod, flash); s.idle(2); return s; };
const where = s => `page ${s.page()} track ${s.track()} ${s.knobs().map(k => k.label + k.value)}`;
const onFart = (s, t) => s.page() === PAGE.FART && s.track() === t && s.knobs()[0].label === 'PRESSURE';
// One note on a track, in step recording.
const note = (s, t) => { s.selectTrack(t); s.tap(BTN.REC); s.idle(0.05); s.key(7, 1); s.idle(0.05); s.key(7, 0); s.idle(0.05); s.tap(BTN.REC); s.idle(0.05); };
const save = s => { s.tap(BTN.HOME); s.idle(0.05); s.tap(BTN.SAVE); s.idle(0.05); s.tap(BTN.SAVE); s.idle(3); return s.flash(); };
const sounds = s => { s.key(7, 1); const r = s.render(0.5); s.key(7, 0); return r.left.reduce((p, v) => Math.max(p, Math.abs(v)), 0) > 0.01; };

let s = boot();
check('first start: the fart page on track 1, TRAIL OFF', onFart(s, 0) && s.knobs().map(k => k.value).join() === '64,44,12,8', where(s));
check('  and it sounds', sounds(s));
// the fart voice moved to track 3, with a note there: saved, power cycled
s.selectTrack(2); s.toggleFartTrack(); note(s, 2);
s = boot(save(s));
check('saved with the fart voice on track 3: opens there', onFart(s, 2), where(s));
check('  and it sounds', sounds(s));
// turned off there: the stock sound is heard again
s.selectTrack(2); s.toggleFartTrack(); s.idle(0.2);
check('  turned off, the track is not left silent', +s.knobs()[0].value > 0, where(s));
// notes on tracks 1 and 2, no fart voice: the first track without notes
s = boot(); s.toggleFartTrack(); note(s, 0); note(s, 1);
s = boot(save(s));
check('saved without it: the first melodic track without notes', onFart(s, 2), where(s));
// every melodic track in use
s = boot(); s.toggleFartTrack(); for (let t = 0; t < 8; t++) note(s, t);
s = boot(save(s));
check('every track in use: the overview, as stock', s.page() === PAGE.OVERVIEW, where(s));

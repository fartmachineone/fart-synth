// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Fart synth harness: drives the browser simulator like a player would
// (ACTIONS -> FART TRACK, EDIT, PRESETS/ALGORITHM/SELECT/K1-K4, keys, SEQ,
// PLAY), writes WAVs to renders/ and checks what can be checked without ears.
//   node tests/fart-harness.mjs [section ...]   sections: types trail tails echo water places pitch knobs seq store cpu
import fs from 'node:fs';
import path from 'node:path';
import { Sim, loadModule, ROOT, SR, BLOCK, BTN, ENC, PAGE, FLASH } from './lib/sim.mjs';
import { stats, specDistance, mono, pulseRate, spectrum, centroid, envelope, envelopePeak, bands } from './lib/analyze.mjs';
import { writeWav } from './lib/wav.mjs';

const OUT = path.join(ROOT, 'renders');
const module = loadModule();
const only = process.argv.slice(2);
const want = s => !only.length || only.includes(s);
const failures = [], report = {};
const check = (ok, what) => { if (!ok) failures.push(what); return ok; };
const f1 = v => (Number.isFinite(v) ? v.toFixed(1) : String(v));
const pad = (s, n) => String(s).padEnd(n);

// Factory names and places straight from the C tables, so this stays in sync.
const src = fs.readFileSync(path.join(ROOT, 'app/fart.c'), 'utf8');
const TYPES = [...src.matchAll(/\}, (FART_[A-Z_]+),\s+"([^"]+)"\}/g)].map(m => ({ place: m[1], name: m[2] }));
const PLACES = ['OPEN AIR', 'JEANS', 'UNDER COVERS', 'HARD CHAIR', 'BATHROOM', 'STAIRWELL', 'CHURCH PEW', 'STADIUM PA', 'TOILET BOWL'];
const PARAMS = ['PRESSURE', 'TENSION', 'WET', 'CHEEK', 'VOLUME', 'SPUTTER', 'ROUGH', 'STRAIN', 'SIZE', 'BRIGHT', 'PLACE MIX', 'LEVEL', 'HOLD', 'CLIMB', 'FADE', 'ECHO', 'PLOPS', 'PLOP SIZE', 'SPLASH', 'WATER'];
if (TYPES.length !== 17) throw Error(`parsed ${TYPES.length} factory types from app/fart.c`);

function fartSim(track = 1) {
  const sim = new Sim(module);
  sim.selectTrack(track);
  sim.toggleFartTrack();
  sim.openFartPage();
  sim.turn(ENC.PRESETS, 1); // the page opens on the last type; the checks count from the first
  return sim;
}
// SELECT moves one knob page per detent, like the other page selectors.
function knobPage(sim, page) { for (let i = 0; i < 4; i++) sim.turn(ENC.SELECT, -1); for (let i = 0; i < page; i++) sim.turn(ENC.SELECT, 1); }
function setParam(sim, p, v) { knobPage(sim, p >> 2); sim.setKnob(p & 3, v); }
// Hold a key from 10 ms for `hold` seconds; render `total` seconds.
function play(sim, key, hold, total) {
  return sim.render(total, (b, t) => {
    if (b === 3) sim.key(key, 1);
    if (t >= 0.01 + hold && t < 0.01 + hold + BLOCK / SR) sim.key(key, 0);
  });
}
const slug = s => s.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '');
function sane(name, s) {
  check(s.nan === 0, `${name}: ${s.nan} NaN/Inf samples`);
  check(s.clip === 0, `${name}: ${s.clip} clipped samples`);
}
function row(s) {
  return { duration: +s.duration.toFixed(2), rmsDb: +s.rmsDb.toFixed(1), peakDb: +s.peakDb.toFixed(1), nan: s.nan, clip: s.clip,
    centroid: Math.round(s.centroid), band: s.band, pulseHz: +s.pulseHz.toFixed(1), formant: Math.round(s.formant), tail: +s.tail.toFixed(2), rt60: +s.rt60.toFixed(2) };
}
function table(title, rows, cols) {
  console.log(`\n## ${title}`);
  console.log(cols.map(([h, w]) => pad(h, w)).join(' '));
  for (const r of rows) console.log(cols.map(([h, w, k]) => pad(r[k ?? h] ?? '', w)).join(' '));
}

// ---------------------------------------------------------------- types
if (want('types')) {
  const rows = [];
  for (let t = 0; t < TYPES.length; t++) {
    const sim = fartSim();
    sim.turn(ENC.PRESETS, t);
    const long = /STAIRWELL|CHURCH|STADIUM|BATHROOM/.test(TYPES[t].place);
    const r = play(sim, 7, 1.0, long ? 6 : 3);
    const s = stats(r); sane(`type ${TYPES[t].name}`, s);
    const silentType = TYPES[t].name === 'SILENT';
    check(s.duration > 0.05, `type ${TYPES[t].name}: no sound`);
    if (!silentType) check(s.rmsDb > -45, `type ${TYPES[t].name}: too quiet (${f1(s.rmsDb)} dB RMS)`);
    writeWav(path.join(OUT, `type-${String(t + 1).padStart(2, '0')}-${slug(TYPES[t].name)}.wav`), r.left, r.right);
    rows.push({ n: t + 1, name: TYPES[t].name, place: TYPES[t].place.slice(5), ...row(s) });
  }
  report.types = rows;
  table(`${TYPES.length} factory types (key C4 held 1.0 s)`, rows, [['n', 3], ['name', 11], ['place', 13], ['duration', 9], ['rmsDb', 7], ['peakDb', 7],
    ['centroid', 9], ['band', 6], ['pulseHz', 8], ['formant', 8], ['tail', 6], ['nan', 4], ['clip', 4]]);
}

// ---------------------------------------------------------------- trail
// TRAIL OFF held to the end: long, climbs in pitch, fades, and ends by itself.
if (want('trail')) {
  { // The page opens by itself on TRAIL OFF, ready to play.
    const sim = new Sim(module); sim.idle(6);
    check(sim.page() === PAGE.FART, `after boot the page is ${sim.page()}, not the fart page`);
    sim.x.fart_test_reset(); sim.key(7, 1); sim.idle(0.1); sim.key(7, 0); sim.idle(0.05);
    const log = new Uint32Array(sim.mem, sim.x.fart_test_events(), 2), type = sim.x.fart_test_count() ? log[1] >> 16 : -1;
    check(TYPES[type]?.name === 'TRAIL OFF', `after boot a key plays ${TYPES[type]?.name ?? 'nothing'}, not TRAIL OFF`);
    console.log(`opens on: ${TYPES[type]?.name}`);
  }
  const type = TYPES.findIndex(t => t.name === 'TRAIL OFF'), rows = [];
  for (const key of [0, 7, 14]) {
    const sim = fartSim();
    sim.turn(ENC.PRESETS, type);
    const r = play(sim, key, 14, 15), s = stats(r), x = mono(r); sane(`trail key ${key}`, s);
    if (key === 7) writeWav(path.join(OUT, 'trail-off-held.wav'), r.left, r.right);
    // Pulse rate (median of 5 short windows) and RMS in tenths of the note.
    const n = Math.round(s.duration * SR), tenth = Math.floor(n / 10);
    const hz = [], level = [];
    for (let i = 0; i < 10; i++) {
      const a = Math.round(0.01 * SR) + i * tenth, w = Math.round(0.08 * SR), v = [];
      for (let k = 0; k < 5; k++) { const p = a + Math.floor(k * (tenth - w) / 4); v.push(pulseRate(x, p, p + w).hz); }
      hz.push(v.sort((p, q) => p - q)[2]);
      let e = 0; for (let k = a; k < a + tenth; k++) e += x[k] * x[k];
      level.push(10 * Math.log10(e / tenth + 1e-20));
    }
    const rise = 12 * Math.log2(hz[8] / hz[0]), fade = level[0] - level[9];
    check(s.duration > 3.5 && s.duration < 12, `trail key ${key}: lasts ${f1(s.duration)} s`);
    check(rise > 7, `trail key ${key}: pitch rises only ${f1(rise)} st`);
    // Smooth: no 20 ms frame far below its neighbours (a sputter dropout) before the last fifth.
    const fr = envelope(x.subarray(Math.round(0.03 * SR), Math.round(0.8 * n)), 882);
    let drops = 0; for (let i = 5; i < fr.length - 5; i++) if (fr[i] < 0.25 * [...fr.slice(i - 5, i + 6)].sort((p, q) => p - q)[7]) drops++;
    check(drops === 0, `trail key ${key}: ${drops} dropout frames, it stutters`);
    check(fade > 12, `trail key ${key}: fades only ${f1(fade)} dB`);
    rows.push({ key, duration: f1(s.duration), rise: f1(rise), fade: f1(fade), drops, hz: hz.map(v => Math.round(v)).join(' '), level: level.map(v => Math.round(v)).join(' ') });
  }
  report.trail = rows;
  table('TRAIL OFF held to the end, by tenths of the note', rows, [['key', 4], ['duration', 9], ['rise', 6], ['fade', 6], ['drops', 6], ['hz', 44], ['level', 40]]);
}

// ---------------------------------------------------------------- tails
// CLIMB, FADE and HOLD on every type, held to the end: sane output, the end
// climbs against the same type without them, and FADE quiets it.
if (want('tails')) {
  const rows = [];
  for (let t = 0; t < TYPES.length; t++) {
    if (TYPES[t].name === 'SILENT') continue; // never opens: no pulse to climb
    const run = (hold, climb, fade) => {
      const sim = fartSim(); sim.turn(ENC.PRESETS, t); sim.turn(ENC.ALGO, (PLACES.length - PLACES.indexOf(TYPES[t].place.slice(5).replace(/_/g, ' '))) % PLACES.length);
      setParam(sim, 5, 0); // no sputter: its gaps hide the pitch
      setParam(sim, 12, hold); setParam(sim, 13, climb); setParam(sim, 14, fade);
      // Valve openings per block: the true pulse rate, and the longest stall.
      const count = []; let last = sim.x.fart_test_cycles();
      const r = sim.render(14, b => { if (b === 3) sim.key(0, 1); if (b > 3) { const c = sim.x.fart_test_cycles(); count.push(c - last); last = c; } });
      sim.key(0, 0);
      const s = stats(r), x = mono(r); sane(`tail ${TYPES[t].name}`, s);
      const end = count.findLastIndex(c => c > 0) + 1, sum = (a, b) => count.slice(a, b).reduce((p, q) => p + q, 0);
      const hz = (a, b) => { const p = Math.round(a * end), q = Math.max(p + 1, Math.round(b * end)); return sum(p, q) / ((q - p) * BLOCK / SR); };
      let stall = 0, runs = 0; for (const c of count.slice(0, Math.round(0.85 * end))) { runs = c ? 0 : runs + 1; stall = Math.max(stall, runs); }
      const n = end * BLOCK, off = 4 * BLOCK, level = (a, b) => { const p = Math.round(off + a * n), q = Math.round(off + b * n); let e = 0; for (let k = p; k < q; k++) e += x[k] * x[k]; return 10 * Math.log10(e / (q - p) + 1e-20); };
      return { s, sec: n / SR, stall: stall * BLOCK / SR * 1000, hz0: hz(0, 0.3), hz1: hz(0.7, 0.95), fade: level(0.05, 0.3) - level(0.8, 0.95) };
    };
    const plain = run(0, 0, 0), climb = run(0, 85, 0), fade = run(0, 0, 80), held = run(110, 85, 80);
    check(fade.fade > plain.fade + 5, `tail ${TYPES[t].name}: FADE only adds ${f1(fade.fade - plain.fade)} dB`);
    check(climb.stall < 60 && held.stall < 60, `tail ${TYPES[t].name}: stalls ${Math.round(climb.stall)}/${Math.round(held.stall)} ms`);
    check(12 * Math.log2(climb.hz1 / plain.hz1) > 4, `tail ${TYPES[t].name}: CLIMB ends at ${f1(climb.hz1)} Hz against ${f1(plain.hz1)}`);
    rows.push({ name: TYPES[t].name, sec: [plain, climb, fade, held].map(v => f1(v.sec)).join('/'), stall: [plain, climb, fade, held].map(v => Math.round(v.stall)).join('/'), plain: `${f1(plain.hz0)}>${f1(plain.hz1)}`, climb: `${f1(climb.hz0)}>${f1(climb.hz1)}`,
      fades: [plain, climb, fade, held].map(v => f1(v.fade)).join('/'), peak: [plain, climb, fade, held].map(v => f1(v.s.peakDb)).join('/') });
  }
  report.tails = rows;
  table('tails, low key held to the end, open air (Hz = valve openings; stall = longest gap, ms): plain / CLIMB 85 / FADE 80 / all with HOLD 110', rows, [['name', 11], ['sec', 18], ['stall', 16], ['plain', 14], ['climb', 14], ['fades', 22], ['peak', 24]]);
}

// ---------------------------------------------------------------- echo
// ECHO at 0 / 64 / 127 in every place: longer each time where there is a room.
if (want('echo')) {
  const rows = [];
  for (let p = 0; p < PLACES.length; p++) {
    const run = v => { const sim = fartSim(); sim.turn(ENC.PRESETS, 8); sim.turn(ENC.ALGO, p); setParam(sim, 15, v); const r = play(sim, 7, 0.15, 12), s = stats(r); sane(`echo ${PLACES[p]} ${v}`, s);
      // The tail must die away and the voice go idle.
      const e = envelope(mono(r)); check(e[e.length - 2] < e[60] + 1e-6, `echo ${PLACES[p]} ${v}: does not decay`); return s; };
    const [lo, mid, hi] = [0, 64, 127].map(run), dry = p < 3;
    check(hi.duration > mid.duration + 0.15, `echo ${PLACES[p]}: 127 lasts ${f1(hi.duration)} s against ${f1(mid.duration)}`);
    if (!dry && p !== 3) check(lo.duration < mid.duration - 0.1, `echo ${PLACES[p]}: 0 lasts ${f1(lo.duration)} s against ${f1(mid.duration)}`);
    rows.push({ place: PLACES[p], sec: [lo, mid, hi].map(s => s.duration.toFixed(2)).join('/'), rt60: [lo, mid, hi].map(s => s.rt60.toFixed(2)).join('/'), peak: [lo, mid, hi].map(s => f1(s.peakDb)).join('/') });
  }
  report.echo = rows;
  table('ECHO at 0 / 64 / 127 (QUICKIE, 0.15 s key)', rows, [['place', 13], ['sec', 16], ['rt60', 16], ['peak', 20]]);
}

// ---------------------------------------------------------------- water
// Plops and splashes in the toilet bowl, on knob page 5: none until PLOPS comes
// up (so none by default) or in any other place, more with PLOPS, splashes only
// with SPLASH, at least one plop after the end, no clipping, and it falls silent.
if (want('water')) {
  const bowl = PLACES.indexOf('TOILET BOWL'), rows = [];
  const run = (type, place, plops, takes, save, splash = null) => {
    const sim = fartSim(), t = TYPES.findIndex(v => v.name === type);
    sim.turn(ENC.PRESETS, t); sim.turn(ENC.ALGO, bowl - PLACES.indexOf(TYPES[t].place.slice(5).replace(/_/g, ' '))); // (page 5 is the bowl's)
    if (plops !== null) setParam(sim, 16, plops);
    if (splash !== null) setParam(sim, 18, splash);
    sim.turn(ENC.ALGO, place - bowl);
    let n = 0, splashes = 0, after = 0, peak = -99, sec = 0, end = 0;
    for (let i = 0; i < takes; i++) {
      const w0 = sim.x.fart_test_water(); let c0 = sim.x.fart_test_cycles(), lastOpen = 0, atEnd = w0;
      const r = sim.render(10, (b, now) => { if (b === 3) sim.key(7, 1); if (b === Math.round(7 * SR / BLOCK)) sim.key(7, 0);
        const c = sim.x.fart_test_cycles(); if (c !== c0) { c0 = c; lastOpen = now; atEnd = sim.x.fart_test_water(); } });
      const w1 = sim.x.fart_test_water(), s = stats(r); sane(`water ${type} plops ${plops}`, s);
      n += (w1 & 65535) - (w0 & 65535); splashes += (w1 >>> 16) - (w0 >>> 16); after += (w1 & 65535) - (atEnd & 65535);
      peak = Math.max(peak, s.peakDb); sec += lastOpen; const e = envelope(mono(r)); end = Math.max(end, e[e.length - 2]);
      if (save && !i) writeWav(path.join(OUT, `water-${slug(type)}-plops${plops}${splash === null ? '' : '-splash' + splash}.wav`), r.left, r.right);
    }
    const q = { type, place: PLACES[place], plops: plops ?? 'own', splash: splash ?? 'own', note: f1(sec / takes), landed: n / takes, splashes: splashes / takes, after: after / takes, peak: f1(peak) };
    check(peak < -2, `water ${type} plops ${plops}: peaks at ${f1(peak)} dB`);
    check(end < 1e-4, `water ${type} plops ${plops}: still sounding at 10 s`);
    rows.push(q); return q;
  };
  const dry = run('WET ONE', bowl, null, 2), few = run('LONG HAUL', bowl, 20, 5, true), lots = run('LONG HAUL', bowl, 120, 5, true), other = run('WET ONE', PLACES.indexOf('BATHROOM'), 120, 2);
  const calm = run('LONG HAUL', bowl, 120, 5, true, 0), splashy = run('LONG HAUL', bowl, 120, 5, true, 127);
  check(dry.landed === 0 && other.landed === 0, `water where there should be none: ${dry.landed} with PLOPS at its default, ${other.landed} bathroom`);
  check(few.landed >= 1 && lots.landed > 2 * few.landed, `PLOPS barely changes the water: ${few.landed} against ${lots.landed} plops`);
  check(calm.splashes === 0 && splashy.splashes > lots.splashes && lots.splashes > 0, `SPLASH does not set the splashes: ${calm.splashes} / ${lots.splashes} / ${splashy.splashes} at 0 / 64 / 127`);
  for (const t of ['QUICKIE', 'WET ONE', 'TRAIL OFF']) { const q = run(t, bowl, 100, 4, true); check(q.after >= 1, `water ${t}: only ${q.after} plops after the end`); }
  report.water = rows;
  table('water in the bowl, per note (key held to the end)', rows, [['type', 11], ['place', 13], ['plops', 6], ['splash', 7], ['note', 6], ['landed', 7], ['splashes', 9], ['after', 7], ['peak', 7]]);
}

// ---------------------------------------------------------------- places
if (want('places')) {
  const rows = [];
  for (let p = 0; p < PLACES.length; p++) {
    const sim = fartSim();
    sim.turn(ENC.PRESETS, 8); // QUICKIE: short and percussive, so the room shows
    sim.turn(ENC.ALGO, p);
    const r = play(sim, 7, 0.15, 7);
    const s = stats(r); sane(`place ${PLACES[p]}`, s);
    const x = mono(r), early = spectrum(x, 0, Math.round(0.4 * SR));
    writeWav(path.join(OUT, `place-${p + 1}-${slug(PLACES[p])}.wav`), r.left, r.right);
    // Stereo decorrelation over the whole render (1 = mono).
    let lr = 0, ll = 0, rr = 0; for (let i = 0; i < r.left.length; i++) { lr += r.left[i] * r.right[i]; ll += r.left[i] ** 2; rr += r.right[i] ** 2; }
    rows.push({ n: p + 1, place: PLACES[p], ...row(s), hf: Math.round(centroid(early, 2000, 16000)), corr: +(lr / Math.sqrt(ll * rr || 1)).toFixed(2), spec: s.spec });
  }
  // Every pair of places must differ: by tail length or by spectrum.
  for (let a = 0; a < PLACES.length; a++) for (let b = a + 1; b < PLACES.length; b++) {
    const dt = Math.abs(rows[a].tail - rows[b].tail), ds = specDistance(rows[a].spec, rows[b].spec);
    check(dt > 0.1 || ds > 2, `places ${PLACES[a]} and ${PLACES[b]} barely differ (tail ${f1(dt)} s, spectrum ${f1(ds)} dB)`);
  }
  const rt = n => rows.find(r => r.place === n).rt60;
  check(rt('CHURCH PEW') > rt('BATHROOM') && rt('BATHROOM') > rt('OPEN AIR'), 'RT order church > bathroom > open air broken');
  // Design RT60s: bathroom 0.7, stairwell 4, church 5.5, stadium 2.5 s; accept within a factor of 2.
  for (const [n, want] of [['BATHROOM', 0.7], ['STAIRWELL', 4], ['CHURCH PEW', 5.5], ['STADIUM PA', 2.5], ['TOILET BOWL', 0.5]])
    check(rt(n) > want / 2 && rt(n) < want * 2, `${n}: RT60 estimate ${f1(rt(n))} s, designed ${want} s`);
  // Every type in the toilet bowl: no clipping, level near open air, and it sounds sat on:
  // against open air the 250 Hz octave (the slot resonance at 225 Hz) comes up and the top goes.
  const bowl = PLACES.indexOf('TOILET BOWL'), low = [], sat = [];
  for (let t = 0; t < TYPES.length; t++) {
    const run = p => { const sim = fartSim(); sim.turn(ENC.PRESETS, t);
      const from = PLACES.indexOf(TYPES[t].place.slice(5).replace(/_/g, ' ')); sim.turn(ENC.ALGO, p - from);
      const r = play(sim, 7, 1, 2.5), s = stats(r); sane(`${TYPES[t].name} in ${PLACES[p]}`, s); return { r, s }; };
    const a = run(0), b = run(bowl), d = b.s.rmsDb - a.s.rmsDb;
    if (TYPES[t].name === 'CLASSIC' || TYPES[t].name === 'WET ONE') writeWav(path.join(OUT, `bowl-${slug(TYPES[t].name)}.wav`), b.r.left, b.r.right);
    check(b.s.peakDb < -1, `${TYPES[t].name} in the bowl peaks at ${f1(b.s.peakDb)} dB`);
    low.push(`${TYPES[t].name} ${f1(d)}/${f1(b.s.peakDb)}`);
    if (TYPES[t].name === 'SILENT') continue; // hiss only: nothing under 1 kHz to boom
    const oa = bands(spectrum(mono(a.r))), ob = bands(spectrum(mono(b.r))), gain = oa.map((v, i) => 10 * Math.log10((ob[i] + 1e-20) / (v + 1e-20)));
    const boom = gain[2] - gain[3], top = gain[5], air = gain[6]; // 250 over 500 Hz; 2 kHz; 4 kHz
    check(boom > 3, `${TYPES[t].name} in the bowl: 250 Hz only ${f1(boom)} dB over 500 Hz, no boom`);
    check(top < -6 && air < -14, `${TYPES[t].name} in the bowl: 2 kHz ${f1(top)} dB, 4 kHz ${f1(air)} dB against open air, not muffled`);
    sat.push(`${TYPES[t].name} ${gain.slice(1, 7).map(v => v.toFixed(0)).join(' ')}`);
  }
  console.log('\ntoilet bowl, each type: RMS against open air / peak, dB\n' + low.join(', '));
  console.log('toilet bowl, each type: octaves 125..4k against open air, dB\n' + sat.join(', '));
  const oct = n => { const s = bands(rows.find(r => r.place === n).spec); return s.map(v => 10 * Math.log10(v / s.reduce((p, q) => p + q, 0) + 1e-9)); };
  console.log('octaves 63..8k, dB of total: open air ' + oct('OPEN AIR').map(f1).join(' ') + ' | bathroom ' + oct('BATHROOM').map(f1).join(' ') + ' | bowl ' + oct('TOILET BOWL').map(f1).join(' '));
  rows.forEach(r => delete r.spec);
  report.places = rows;
  table(`${PLACES.length} places (QUICKIE, 0.15 s key)`, rows, [['n', 3], ['place', 13], ['duration', 9], ['tail', 6], ['rt60', 6], ['rmsDb', 7], ['peakDb', 7],
    ['centroid', 9], ['hf', 6], ['band', 6], ['corr', 6], ['nan', 4], ['clip', 4]]);
}

// ---------------------------------------------------------------- pitch
if (want('pitch')) {
  const sim = fartSim();
  // A steady valve for measuring: no cheek, wet, sputter, rough or strain.
  for (const [p, v] of [[3, 0], [2, 0], [5, 0], [6, 0], [7, 0], [4, 110]]) setParam(sim, p, v);
  knobPage(sim, 0);
  const rows = [];
  for (const [oct, key] of [[-2, 7], [-1, 7], [0, 0], [0, 7], [0, 12], [0, 19], [0, 26]]) {
    for (let i = 0; i < 2; i++) sim.tap(BTN.OCT_DOWN); for (let i = 0; i < 2; i++) sim.tap(BTN.OCT_UP); // reset to 0
    for (let i = 0; i < -oct; i++) sim.tap(BTN.OCT_DOWN);
    const note = 53 + key + 12 * oct;
    const r = play(sim, key, 0.6, 1.2);
    const s = stats(r), x = mono(r), a = Math.round((s.onset + 0.05) * SR);
    const pr = pulseRate(x, a, a + Math.round(0.2 * SR));
    writeWav(path.join(OUT, `pitch-note-${note}.wav`), r.left, r.right);
    const expect = 220 * Math.pow(2, (note - 69) / 12) * 0.6 * Math.pow(2, 1.7369656 * 64 / 127);
    // Body peak from the spectral envelope (smoothed wider than the harmonic spacing).
    const body = envelopePeak(spectrum(x, a, a + Math.round(0.5 * SR)), Math.max(60, 1.2 * pr.hz));
    rows.push({ note, key: 220 * Math.pow(2, (note - 69) / 12), expect, pulse: pr.hz, strength: pr.strength, body, centroid: s.centroid });
    sim.idle(0.5);
  }
  for (let i = 0; i < 2; i++) sim.tap(BTN.OCT_UP);
  // Pulse rate tracks the key: each measured interval within 1.5 semitones of the keyed one.
  for (let i = 1; i < rows.length; i++) {
    const want = 12 * Math.log2(rows[i].key / rows[0].key), got = 12 * Math.log2(rows[i].pulse / rows[0].pulse);
    rows[i].interval = `${f1(got)}/${f1(want)}`;
    check(Math.abs(got - want) < 1.5, `pitch: note ${rows[i].note} interval ${f1(got)} st, keyed ${f1(want)} st`);
  }
  // The envelope is only resolvable while harmonics are denser than the
  // resonance (pulse below ~160 Hz, two or more harmonics under it); above
  // that the envelope peak picker lands on a harmonic.
  const low = rows.filter(r => r.pulse < 160), bodies = low.map(r => r.body);
  const spread = 12 * Math.log2(Math.max(...bodies) / Math.min(...bodies));
  const lp = low.map(r => r.pulse), pspread = 12 * Math.log2(Math.max(...lp) / Math.min(...lp));
  check(spread < pspread / 3, `body resonance moves with the key (${f1(spread)} st vs pulse ${f1(pspread)} st)`);
  report.pitch = { rows, formantSpreadSt: spread, pulseSpreadSt: pspread };
  table(`pitch tracking (rows with pulse < 160 Hz: pulse spread ${f1(pspread)} st, body-peak spread ${f1(spread)} st)`, rows.map(r => ({ ...r,
    key: f1(r.key), expect: f1(r.expect), pulse: f1(r.pulse), strength: r.strength.toFixed(2), body: Math.round(r.body), centroid: Math.round(r.centroid) })),
    [['note', 5], ['key', 7], ['expect', 7], ['pulse', 7], ['strength', 9], ['interval', 11], ['body', 6], ['centroid', 9]]);
}

// ---------------------------------------------------------------- knobs
if (want('knobs')) {
  // Each setting is rendered TAKES times. A feature counts as changed when
  // the low and high means differ by more than 3x their pooled spread and
  // by a minimum size; the spectrum counts when the between-group distance
  // is over twice the within-group distance plus 1 dB.
  const TAKES = 4, rows = [];
  const FEATURES = { rmsDb: [v => v, 1.5], duration: [v => Math.log(Math.max(v, 0.01)), 0.2], pulseHz: [v => Math.log(Math.max(v, 1)), 0.15],
    centroid: [v => Math.log(Math.max(v, 1)), 0.12], rt60: [v => v, 0.12], pulseStrength: [v => v, 0.08], flutter: [v => v, 0.12],
    openings: [v => Math.log(Math.max(v, 1)), 0.15], // valve openings in the take
    plops: [v => Math.log(Math.max(v, 0.5)), 0.5], splashes: [v => Math.log(Math.max(v, 0.5)), 0.5] }; // things landing in the bowl
  const mean = a => a.reduce((p, q) => p + q, 0) / a.length;
  const sd = a => { const m = mean(a); return Math.sqrt(a.reduce((p, q) => p + (q - m) ** 2, 0) / Math.max(1, a.length - 1)); };
  for (let p = 0; p < PARAMS.length; p++) {
    const sim = fartSim();
    if (PARAMS[p] === 'HOLD') { setParam(sim, 13, 100); setParam(sim, 14, 100); } // HOLD needs a climb and a fade to delay
    if (PARAMS[p] === 'PLACE MIX' || PARAMS[p] === 'ECHO') { sim.turn(ENC.PRESETS, 8); sim.turn(ENC.ALGO, 4); } // QUICKIE in the bathroom: a room to mix
    const water = p >= 16; // page 5: SILENT in the toilet bowl, so the water is all there is to hear
    if (water) { sim.turn(ENC.PRESETS, 5); sim.turn(ENC.ALGO, PLACES.indexOf('TOILET BOWL')); if (PARAMS[p] !== 'PLOPS') setParam(sim, 16, 127); }
    if (PARAMS[p] === 'ROUGH' || PARAMS[p] === 'STRAIN') for (const [q, v] of [[2, 0], [3, 0], [5, 0], [6, 0], [7, 0]]) if (q !== p) setParam(sim, q, v); // steady valve, so the modulation shows
    knobPage(sim, p >> 2);
    const label = sim.knobs()[p & 3].label;
    check(label === PARAMS[p], `knob ${p}: page shows "${label}", expected ${PARAMS[p]}`);
    const total = PARAMS[p] === 'VOLUME' || PARAMS[p] === 'STRAIN' ? 6 : water ? 7 : 3;
    const take = () => { const c = sim.x.fart_test_cycles(), w = sim.x.fart_test_water(), r = play(sim, 7, water ? 6 : 0.8, total); r.openings = sim.x.fart_test_cycles() - c;
      const w1 = sim.x.fart_test_water(); r.plops = (w1 & 65535) - (w & 65535); r.splashes = (w1 >>> 16) - (w >>> 16); sim.idle(0.3); return r; };
    const base = parseInt(sim.knobs()[p & 3].value, 10);
    const group = value => { sim.setKnob(p & 3, value); const out = []; for (let i = 0; i < TAKES; i++) { const r = take(); out.push({ r, s: { ...stats(r), openings: r.openings, plops: r.plops, splashes: r.splashes } }); } return out; };
    const lo = group(8), hi = group(120);
    writeWav(path.join(OUT, `knob-${String(p + 1).padStart(2, '0')}-${slug(PARAMS[p])}-low.wav`), lo[0].r.left, lo[0].r.right);
    writeWav(path.join(OUT, `knob-${String(p + 1).padStart(2, '0')}-${slug(PARAMS[p])}-high.wav`), hi[0].r.left, hi[0].r.right);
    [...lo, ...hi].forEach((t, i) => sane(`knob ${PARAMS[p]} take ${i}`, t.s));
    const changed = [], cells = {};
    const silent = g => g.every(t => t.s.duration === 0);
    if (silent(lo) !== silent(hi)) changed.push('audible');
    for (const [k, [map, min]] of Object.entries(FEATURES)) {
      const a = lo.map(t => map(t.s[k])), b = hi.map(t => map(t.s[k]));
      const d = Math.abs(mean(b) - mean(a)), spread = (sd(a) + sd(b)) / 2;
      cells[k] = `${f1(mean(lo.map(t => t.s[k])))}/${f1(mean(hi.map(t => t.s[k])))}`;
      if (!silent(lo) && !silent(hi) && d > 3 * spread && d > min) changed.push(k);
    }
    const within = [], between = [];
    for (let i = 0; i < TAKES; i++) for (let j = 0; j < TAKES; j++) {
      between.push(specDistance(lo[i].s.spec, hi[j].s.spec));
      if (i < j) { within.push(specDistance(lo[i].s.spec, lo[j].s.spec)); within.push(specDistance(hi[i].s.spec, hi[j].s.spec)); }
    }
    if (mean(between) > 2 * mean(within) + 1) changed.push('spectrum');
    check(changed.length > 0, `knob ${PARAMS[p]}: no measurable change between 8 and 120`);
    rows.push({ param: PARAMS[p], page: `${(p >> 2) + 1}/K${(p & 3) + 1}`, def: base, spec: `${f1(mean(within))}/${f1(mean(between))}`,
      ...cells, changed: changed.join(',') });
  }
  report.knobs = rows;
  table(`knobs: low (8) / high (120), ${TAKES} takes each, type CLASSIC (ROUGH and STRAIN with the other wet/cheek/sputter/strain/rough knobs at 0; HOLD with CLIMB and FADE at 100; PLACE MIX and ECHO on QUICKIE in BATHROOM; page 5 on SILENT in TOILET BOWL, key held 6 s, PLOPS at 127 for the other three); spec = within/between dB`, rows,
    [['param', 10], ['page', 5], ['def', 4], ['spec', 9], ['rmsDb', 12], ['duration', 10], ['pulseHz', 12], ['centroid', 11], ['rt60', 10],
     ['pulseStrength', 14, 'pulseStrength'], ['flutter', 10], ['openings', 12], ['plops', 9], ['splashes', 9], ['changed', 40]]);
}

// ---------------------------------------------------------------- sequencer, kit mode
if (want('seq')) {
  const sim = new Sim(module);
  sim.selectTrack(7); // the stock 808 track: kit mode, pads become types
  sim.toggleFartTrack();
  sim.tap(BTN.SEQ); sim.idle(0.05);
  check(sim.page() === PAGE.STEPS, 'SEQ did not open the step page');
  const plan = [[0, 0], [2, 1], [4, 2], [6, 3], [8, 4], [10, 6], [12, 8], [14, 9]]; // [step, pad]; pad n plays type n+1
  for (const [step, padIndex] of plan) {
    sim.turn(ENC.K3, padIndex - sim.state()[3]); // drum select on the step page
    check(sim.state()[3] === padIndex, `could not select pad ${padIndex}`);
    sim.key(sim.whiteKey(step), 1); sim.key(sim.whiteKey(step), 0); sim.idle(0.02);
  }
  // Loop length 64 -> 16 through the step page's LOOP LENGTH target (web action 8).
  for (let i = 0; i < 6 && sim.state()[209 + 7] > 16; i++) sim.x.sim_lcd(sim.x.sim_lcd_context(), 8, 0, 7, -1), sim.idle(0.02);
  check(sim.state()[209 + 7] === 16, `loop length is ${sim.state()[209 + 7]}, wanted 16`);
  const st = sim.state(), at = 8 + 7 * 20, steps = st.slice(at + 12, at + 14);
  const active = []; for (let i = 0; i < 16; i++) if ((steps[i >> 3] >> (i & 7)) & 1) active.push(i);
  check(JSON.stringify(active) === JSON.stringify(plan.map(p => p[0])), `pattern steps ${active} != planned`);
  const tempo = st[at + 10] | (st[at + 11] << 8); // BPM
  const stepS = 60 / tempo / 4, blockS = BLOCK / SR;
  sim.x.fart_test_reset();
  const startBlock = Math.round(sim.frames / BLOCK);
  sim.tap(BTN.PLAY);
  const r = sim.render(4.5);
  writeWav(path.join(OUT, 'sequence-kit-16-steps.wav'), r.left, r.right);
  const s = stats(r); sane('sequence', s);
  // What the voice received: note-on block, note, type (fart.c harness probe).
  const n = sim.x.fart_test_count(), log = new Uint32Array(sim.mem, sim.x.fart_test_events(), 512);
  const events = []; for (let i = 0; i < n; i++) events.push({ block: log[2 * i], note: log[2 * i + 1] & 127, vel: (log[2 * i + 1] >> 8) & 127, type: log[2 * i + 1] >> 16 });
  const t0 = events.length ? events[0].block : 0;
  const times = events.map(e => (e.block - t0) * blockS);
  const wantTypes = plan.map(([, padIndex]) => padIndex);
  let worst = 0, typeOk = 0;
  events.forEach((e, i) => {
    const want = Math.round(times[i] / (2 * stepS)) * 2 * stepS; worst = Math.max(worst, Math.abs(times[i] - want));
    if (e.type === wantTypes[i % wantTypes.length]) typeOk++;
  });
  const expected = Math.floor(4.5 / (2 * stepS)); // hits in 4.5 s
  check(events.length >= expected - 1, `sequence: voice got ${events.length} note-ons, expected about ${expected}`);
  check(worst <= blockS + 1e-6, `sequence: worst timing error ${(worst * 1000).toFixed(2)} ms (> one block)`);
  check(typeOk === events.length, `sequence: ${events.length - typeOk} hits played the wrong type`);
  // In the audio: each hit is a re-attack (energy after > 1.5x before) and the pads differ.
  const x = mono(r), e = (a, b) => { let q = 0; for (let i = Math.max(0, a); i < Math.min(x.length, b); i++) q += x[i] * x[i]; return q; };
  // Probe blocks count sim_render calls from boot; buffer block j is call startBlock + j, which
  // returns the audio computed one call earlier, so an event in call B starts at block B - startBlock.
  // A hit is audible if the energy jumps (x1.5) or the sound changes (third-octave
  // spectrum 40 ms after vs 40 ms before differs by more than 3 dB RMS).
  const W = 1764;
  const attack = events.map(ev => { const a = (ev.block - startBlock) * BLOCK; return e(a, a + W) / Math.max(1e-12, e(a - W, a)); });
  const change = events.map(ev => { const a = (ev.block - startBlock) * BLOCK; return a < W ? 99 : specDistance(spectrum(x, a - W, a, 1024), spectrum(x, a, a + W, 1024)); });
  const reattacks = events.filter((ev, i) => attack[i] > 1.5 || change[i] > 3).length;
  check(reattacks >= 0.75 * events.length, `sequence: only ${reattacks}/${events.length} hits are audible re-attacks`);
  const hits = events.slice(0, 8).map((ev, i) => {
    const a = (ev.block - startBlock) * BLOCK, b = Math.min(x.length, a + Math.round(0.2 * SR));
    return { step: plan[i][0], pad: plan[i][1], type: TYPES[ev.type].name, t: times[i].toFixed(4),
      centroid: Math.round(centroid(spectrum(x, a, b))), rms: f1(10 * Math.log10(e(a, b) / (b - a) + 1e-20)) };
  });
  const cents = hits.map(h => h.centroid);
  check(Math.max(...cents) / Math.min(...cents) > 1.3, 'sequence: hits all have the same spectrum');
  report.sequence = { tempo, stepMs: stepS * 1000, events: events.length, worstTimingErrorMs: worst * 1000, typeOk, reattacks, attackRatios: attack.map(v => +v.toFixed(2)), spectralChangeDb: change.map(v => +v.toFixed(1)), hits };
  console.log(`\n## sequencer (808 track, kit mode, 8 hits on even steps, ${tempo} BPM)\npattern steps ${active.join(',')}; ` +
    `voice got ${events.length} note-ons in 4.5 s (expected ~${expected}); worst timing error vs the 2-step grid ${(worst * 1000).toFixed(2)} ms ` +
    `(block = ${(blockS * 1000).toFixed(2)} ms); right type ${typeOk}/${events.length}; audible re-attacks ${reattacks}/${events.length}`);
  console.log('energy ratio 40 ms after / before each hit:', attack.map(v => v > 99 ? '>99' : v.toFixed(1)).join(' '));
  console.log('spectral change across each hit (dB):      ', change.map(v => v.toFixed(1)).join(' '));
  table('first bar, one row per hit', hits, [['step', 5], ['pad', 4], ['type', 11], ['t', 8], ['centroid', 9], ['rms', 7]]);
}

// ---------------------------------------------------------------- storage
// SAVE on the fart page writes the fart sector; a power cycle (new instance
// booted from the old flash image, as Simulator.js does from localStorage)
// brings back the edited type and the 808 kit map; compaction when the
// sector fills goes through staging; a legacy sample bank over the new limit
// blocks the sector without touching it; stock project bytes are unchanged.
if (want('store')) {
  const u32 = (b, at) => (b[at] | b[at + 1] << 8 | b[at + 2] << 16 | b[at + 3] << 24) >>> 0;
  const RECORD = 816, TYPE = 32, SLOTS = 5, KIT = 12 + 17 * TYPE;
  const records = flash => {
    const out = [];
    for (let i = 0; i < SLOTS; i++) {
      const at = FLASH.FART + i * RECORD;
      if (u32(flash, at) === 0x31464d46) out.push({ slot: i, seq: u32(flash, at + 8), at });
    }
    return out;
  };
  // Which type a key plays on the 808 fart track (the voice's own note-on log).
  const keyType = (sim, key) => {
    sim.x.fart_test_reset(); sim.key(key, 1); sim.idle(0.03); sim.key(key, 0); sim.idle(0.03);
    const n = sim.x.fart_test_count(), log = new Uint32Array(sim.mem, sim.x.fart_test_events(), 512);
    return n ? log[1] >> 16 : -1;
  };
  const fart808 = flash => { const sim = new Sim(module, flash); sim.selectTrack(7); sim.toggleFartTrack(); sim.openFartPage(); return sim; };
  const a = fart808();
  check(a.x.sim_factory_size() <= FLASH.SAMPLE_LIMIT, `demo sample bank ${a.x.sim_factory_size()} B reaches the fart sector`);
  const project0 = (a.x.sim_export(), new Uint8Array(a.mem, a.x.sim_file(), 4264).slice());
  const KEY = 4, pad = keyType(a, KEY); // identity map: type == pad
  check(pad >= 0, 'key on the 808 fart track played nothing');
  a.turn(ENC.PRESETS, 5);                  // that pad now plays type pad+5
  const edited = (pad + 5) % TYPES.length;
  a.setKnob(0, 9);                         // PRESSURE of that type
  check(keyType(a, KEY) === edited, 'PRESETS did not remap the pad');
  check(records(a.flash()).length === 0, 'fart sector written before SAVE');
  a.tap(BTN.SAVE); a.idle(0.05);
  check(a.page() === PAGE.FART, `SAVE left the fart page (page ${a.page()})`);
  let f = a.flash(), recs = records(f);
  check(recs.length === 1 && recs[0].seq === 1, `after one SAVE: ${JSON.stringify(recs)}`);
  if (recs.length) {
    const at = recs[0].at;
    check(f[at + KIT + pad] === edited, `slot 0 kit map pad ${pad} stored ${f[at + KIT + pad]}, wanted ${edited}`);
    check(f[at + KIT + 16 + pad] === pad, 'slot 1 kit map changed with slot 0');
    check(f[at + 12 + TYPE * edited] === 9, 'edited PRESSURE not stored');
  }
  a.x.sim_export();
  const project1 = new Uint8Array(a.mem, a.x.sim_file(), 4264).slice();
  check(Buffer.compare(Buffer.from(project0), Buffer.from(project1)) === 0, 'fart SAVE changed the stock project bytes');
  // Power cycle.
  const b = fart808(f);
  check(keyType(b, KEY) === edited, 'after power cycle the pad lost its type');
  check(b.knobs()[0].label === 'PRESSURE' && b.knobs()[0].value === '9', `after power cycle PRESSURE reads ${JSON.stringify(b.knobs()[0])}`);
  // Six more saves: the sector fills (5 records) and the 6th compacts through staging.
  for (let i = 0; i < 6; i++) { b.turn(ENC.PRESETS, 1); b.tap(BTN.SAVE); b.idle(0.05); }
  f = b.flash(); recs = records(f);
  check(recs.length === 2 && recs[0].seq === 6 && recs[1].seq === 7, `after 7 saves: ${JSON.stringify(recs)}`);
  check(f.subarray(FLASH.STAGE, FLASH.STAGE + 4096).every(v => v === 255), 'staging sector not released after compaction');
  const c = fart808(f), want7 = (edited + 6) % TYPES.length;
  check(keyType(c, KEY) === want7, `after compaction and power cycle pad plays ${keyType(c, KEY)}, wanted ${want7}`);
  // Interrupted compaction: journal committed, sector already erased. Boot reads the
  // journal; the next storage write finishes the copy.
  {
    const g = c.flash(); const rec = g.slice(FLASH.FART + RECORD, FLASH.FART + 2 * RECORD); // seq 7
    g.fill(255, FLASH.STAGE, FLASH.STAGE + 4096);
    g.set([0x46, 0x4d, 0x46, 0x4a], FLASH.STAGE); // JOURNAL_MAGIC 0x4a464d46, little endian
    g.set(rec.subarray(RECORD - 4, RECORD), FLASH.STAGE + 4); g.fill(0, FLASH.STAGE + 8, FLASH.STAGE + 12); g.set(rec, FLASH.STAGE + 12);
    g.fill(255, FLASH.FART, FLASH.FART + 4096);
    const d = fart808(g);
    check(keyType(d, KEY) === want7, 'committed journal not used after an interrupted compaction');
    d.tap(BTN.SAVE); d.idle(0.05);
    const h = d.flash(), r2 = records(h);
    check(r2.length === 2 && r2[0].seq === 7 && r2[1].seq === 8 && h.subarray(FLASH.STAGE, FLASH.STAGE + 4096).every(v => v === 255),
      `journal not finished before the next record: ${JSON.stringify(r2)}`);
    check(keyType(fart808(h), KEY) === want7, 'record after journal recovery lost the kit map');
  }
  // Saves from before knob page 5 still load: 16 or 17 types with knob pages 1-3
  // (24-byte types), or 17 with page 4 too (28 bytes). The knobs they lack start at
  // their factory values, and the next SAVE appends the new layout.
  for (const [count, knobs] of [[16, 12], [17, 12], [17, 16]]) {
    const size = knobs + 12, bytes = 272 + size * count, rec = f.slice(FLASH.FART + RECORD, FLASH.FART + 2 * RECORD), g = f.slice(), old = new Uint8Array(bytes);
    old.set(rec.subarray(0, 12)); old[6] = bytes & 255; old[7] = bytes >> 8;
    for (let t = 0; t < count; t++) { const q = 12 + TYPE * t; old.set(rec.subarray(q, q + knobs), 12 + size * t); old.set(rec.subarray(q + 20, q + 32), 12 + size * t + knobs); }
    if (knobs === 16) old[12 + size * edited + 15] = 77; // an edited ECHO, to see page 4 carried over
    old.set(rec.subarray(KIT, KIT + 256), 12 + size * count);
    let crc = ~0; for (const v of old.subarray(0, bytes - 4)) { crc ^= v; for (let k = 0; k < 8; k++) crc = crc >>> 1 ^ (crc & 1 ? 0xedb88320 : 0); }
    new DataView(old.buffer).setUint32(bytes - 4, ~crc >>> 0, true);
    g.fill(255, FLASH.FART, FLASH.FART + 4096); g.set(old, FLASH.FART);
    const m = fart808(g), what = `${count}-type, ${knobs}-knob save`;
    check(keyType(m, KEY) === want7, `${what}: kit map not loaded`);
    m.tap(BTN.SAVE); m.idle(0.05);
    const h = m.flash(), at = FLASH.FART + RECORD, q = at + 12 + TYPE * edited;
    check(u32(h, at) === 0x31464d46 && u32(h, at + 8) === 8 && h[q] === 9, `${what}: not carried into the new layout`);
    check([...h.subarray(q + 12, q + 20)].join() === `0,0,0,${knobs === 16 ? 77 : 64},0,64,64,64` && String.fromCharCode(...h.subarray(q + 21, q + 21 + TYPES[edited].name.length)) === TYPES[edited].name,
      `${what}: pages 4 and 5 or name wrong after re-saving: ${[...h.subarray(q + 12, q + 20)].join()}`);
    check(keyType(fart808(h), KEY) === want7, `${what}: lost after re-saving`);
  }
  // Legacy bank larger than the new limit: sector left alone, factory types used.
  {
    const g = c.flash();
    g.set([0x46, 0x4d, 0x31, 0x53], FLASH.SAMPLE);      // sample bank magic "FM1S"
    const big = FLASH.SAMPLE_LIMIT + 2048;
    g.set([big & 255, (big >> 8) & 255, (big >> 16) & 255, 0], FLASH.SAMPLE + 8);
    const before = g.slice(FLASH.FART, FLASH.FART + 4096);
    const e = fart808(g);
    check(keyType(e, KEY) === pad, 'blocked sector still loaded user kit map');
    e.turn(ENC.PRESETS, 3); e.tap(BTN.SAVE); e.idle(0.05);
    const after = e.flash().slice(FLASH.FART, FLASH.FART + 4096);
    check(Buffer.compare(Buffer.from(before), Buffer.from(after)) === 0, 'SAVE wrote over a legacy sample bank');
  }
  // Per-project maps: save the project to slot 3 (SAVE on HOME -> PROJECT page),
  // the fart track there starts from its own (default) map; both are stored.
  {
    const p = fart808();
    keyType(p, KEY); p.turn(ENC.PRESETS, 5); // the key picks the pad PRESETS edits
    p.tap(BTN.HOME); p.idle(0.05); p.tap(BTN.SAVE); p.idle(0.05);
    check(p.page() === PAGE.PROJECT, `SAVE on HOME opened page ${p.page()}`);
    p.turn(ENC.SELECT, 2); p.tap(BTN.SAVE); p.idle(0.3);
    p.tap(BTN.HOME); p.idle(0.05); p.openFartPage();
    check(keyType(p, KEY) === pad, 'project slot 3 inherited slot 1\'s kit map');
    p.turn(ENC.PRESETS, 2); p.tap(BTN.SAVE); p.idle(0.05);
    const g = p.flash(), r = records(g);
    check(r.length === 1 && g[r[0].at + KIT + pad] === edited && g[r[0].at + KIT + 32 + pad] === (pad + 2) % TYPES.length,
      `per-project kit maps not stored separately: ${r.length ? [g[r[0].at + KIT + pad], g[r[0].at + KIT + 32 + pad]] : 'no record'}`);
  }
  report.store = { pad, edited, saves: 7, ok: true };
  console.log(`\n## Storage: pad ${pad} -> type ${edited + 1}, PRESSURE 9, survived power cycle; 7 saves compacted; journal recovery; legacy bank guard`);
}

// ---------------------------------------------------------------- CPU (host proxy)
if (want('cpu')) {
  // Host-side proxy only: V8/wasm on this x86 box, not the FM-1's PI32v2.
  // Cost of a sound = time per sim_render block while it plays minus a
  // matching baseline, best of several runs.
  const BLOCKS = 1500, RUNS = 5;
  const timeBlocks = sim => { const t = process.hrtime.bigint(); for (let i = 0; i < BLOCKS; i++) sim.x.sim_render(); return Number(process.hrtime.bigint() - t) / 1e3 / BLOCKS; };
  const best = make => { let m = Infinity; for (let i = 0; i < RUNS; i++) { const sim = make(); m = Math.min(m, timeBlocks(sim)); } return m; };
  const held = (sim, keys) => { keys.forEach(k => sim.key(k, 1)); sim.idle(0.05); return sim; };
  const idle = best(() => new Sim(module));
  const pluck1 = best(() => { const s = new Sim(module); s.selectTrack(3); return held(s, [7]); });
  const pluck8 = best(() => { const s = new Sim(module); s.selectTrack(3); return held(s, [0, 2, 4, 5, 7, 9, 11, 12]); });
  // Baseline for the fart runs: the same 303 note playing at volume 0 (OVERVIEW K1 is track volume), fart off.
  const bass = best(() => { const s = new Sim(module); s.selectTrack(1); s.turn(ENC.K1, -127); return held(s, [7]); });
  const fart = place => best(() => { const s = fartSim(); s.turn(ENC.PRESETS, 7); if (place) s.turn(ENC.ALGO, place); return held(s, [7]); }); // LONG HAUL keeps sounding
  const fOpen = fart(0), fStair = fart(5), fStadium = fart(7);
  const res = { idleUs: idle, pluck1Us: pluck1 - idle, pluck8Us: pluck8 - idle, fartOpenAirUs: fOpen - bass, fartStairwellUs: fStair - bass, fartStadiumUs: fStadium - bass,
    bassBaselineUs: bass - idle };
  res.ratioOpenAirToPluck8 = res.fartOpenAirUs / res.pluck8Us; res.ratioStadiumToPluck8 = res.fartStadiumUs / res.pluck8Us;
  res.ratioStairwellToPluck8 = res.fartStairwellUs / res.pluck8Us;
  report.cpu = res;
  console.log('\n## CPU per 128-frame block (host proxy: wasm in Node on x86, not the device)');
  for (const [k, v] of Object.entries(res)) console.log(pad(k, 24), v.toFixed(k.startsWith('ratio') ? 2 : 2) + (k.startsWith('ratio') ? '' : ' us'));
}

fs.mkdirSync(OUT, { recursive: true });
fs.writeFileSync(path.join(OUT, 'report.json'), JSON.stringify({ failures, ...report }, null, 1));
console.log(`\n${failures.length ? 'FAILURES:\n- ' + failures.join('\n- ') : 'All checks passed.'}`);
console.log(`WAVs and report.json in ${OUT}`);
process.exitCode = failures.length ? 1 : 0;

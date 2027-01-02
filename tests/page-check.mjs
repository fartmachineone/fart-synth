// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Check the assembled single-file page without a browser: every inline
// script compiles, the embedded wasm matches its SHA-256, and it boots and
// reaches the fart page through the same exports Simulator.js calls.
import fs from 'node:fs';
import vm from 'node:vm';
import crypto from 'node:crypto';
import path from 'node:path';
import { ROOT, Sim, BTN, PAGE, ENC } from './lib/sim.mjs';

const file = process.argv[2] || path.join(ROOT, 'build/preview/index.html');
const html = fs.readFileSync(file, 'utf8');
const fail = m => { console.error('FAIL', m); process.exitCode = 1; };
console.log(`${file}: ${html.length} bytes`);
const scripts = [...html.matchAll(/<script\b[^>]*>([\s\S]*?)<\/script>/g)].map(m => m[1]);
scripts.forEach((code, i) => { try { new vm.Script(code, { filename: `inline-${i}.js` }); } catch (e) { fail(`script ${i} does not compile: ${e.message}`); } });
console.log(`${scripts.length} inline scripts compile`);
const m = html.match(/const FM1_SIMULATOR = (\{.*?\});/s);
if (!m) { fail('no FM1_SIMULATOR payload'); process.exit(); }
const sim = JSON.parse(m[1]), wasm = Buffer.from(sim.data, 'base64');
const sha = crypto.createHash('sha256').update(wasm).digest('hex');
if (sha !== sim.sha256) fail(`wasm sha256 ${sha} != ${sim.sha256}`);
console.log(`embedded wasm ${wasm.length} bytes, sha256 ok, release ${sim.release_version}`);
if (!html.includes('[0,2,3,4,5,10,15,17,19].includes(state[1])')) fail('fart page (19) not in the playable-page list');
if (!/<html lang="en">/.test(html)) fail('page is not baked to English (<html lang="en">)');
if (!html.includes("localStorage.getItem('fm1-fart-language')")) fail('page reads the shared fm1-language key; stale file:// choices would win');
if (!html.includes('crypto?.subtle')) fail('expected the crypto.subtle gate (page needs HTTPS or file://)');
for (const cap of ['message.data.length>442368', 'flash.fill(255,0,442368)', 'CAPACITY=442368', 'this.sampleCapacity=442368'])
  if (!html.includes(cap)) fail(`sample-bank cap for the fart sector missing: ${cap}`);
// A workbench page (assemble-web.py --package) embeds the firmware and V15 like Build.ps1 -Package.
const pm = html.match(/const FM1_PACKAGE = (null|\{.*?\});\n/s);
if (!pm) fail('no FM1_PACKAGE line');
else if (pm[1] !== 'null') {
  const pkg = JSON.parse(pm[1]);
  for (const p of [pkg, pkg.stock]) {
    const b = Buffer.from(p.data, 'base64'), h = crypto.createHash('sha256').update(b).digest('hex');
    if (h !== p.sha256 || b.length !== p.bytes) fail(`${p.product} package bytes/sha256 do not match`);
  }
  if (pkg.stock.sha256 !== 'db1642b2b6fa5c2cccb11ffd13878068bb28601678d3644049f99dc40e7edb8a') fail('V15 recovery image is not the original');
  console.log(`firmware package ${pkg.product} ${pkg.release_version} ${pkg.bytes} bytes (build ${pkg.build_id.slice(0, 12)}), V15 ${pkg.stock.bytes} bytes: sha256 ok`);
}
const mod = new WebAssembly.Module(wasm);
const imports = WebAssembly.Module.imports(mod);
if (imports.length) fail(`wasm has imports: ${imports.map(i => i.module + '.' + i.name)}`); // Simulator.js instantiates with {}
const s = new Sim(mod);
s.selectTrack(1); s.toggleFartTrack(); s.openFartPage();
const knobs = s.knobs().map(k => k.label).join(',');
if (knobs !== 'PRESSURE,TENSION,WET,CHEEK') fail(`fart page knobs: ${knobs}`);
// Knob page 5, the water, is there in the TOILET BOWL only (ALGORITHM one back from OPEN AIR; TRAIL OFF is in OPEN AIR).
const first = () => s.knobs()[0].label, pages = [];
s.turn(ENC.SELECT, 1); s.turn(ENC.SELECT, 1); s.turn(ENC.SELECT, 1); s.turn(ENC.SELECT, 1); s.idle(0.1); pages.push(first());
s.turn(ENC.ALGO, -1); s.turn(ENC.SELECT, 1); s.idle(0.1); pages.push(first());
s.turn(ENC.ALGO, 1); s.idle(0.1); pages.push(first());
if (pages.join() !== 'HOLD,PLOPS,HOLD') fail(`last knob page in OPEN AIR, the bowl, and OPEN AIR again: ${pages}`);
for (let i = 0; i < 4; i++) s.turn(ENC.SELECT, -1);
s.key(7, 1); const r = s.render(0.5); s.key(7, 0);
let peak = 0; for (const v of r.left) peak = Math.max(peak, Math.abs(v));
if (!(peak > 0.01)) fail(`no audio from the fart track (peak ${peak})`);
const px = new Uint16Array(s.mem, s.x.sim_pixels(), 240 * 240); let lit = 0; for (const p of px) if (p) lit++;
if (lit < 1000) fail(`LCD looks empty (${lit} lit pixels)`);
console.log(`boots; fart page ${s.page() === PAGE.FART ? 'open' : 'NOT open'}; knobs ${knobs}; audio peak ${peak.toFixed(3)}; LCD ${lit} lit pixels`);
console.log(process.exitCode ? 'page check FAILED' : 'page check passed');

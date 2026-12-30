// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Quick check: enable the fart track, open its page, play one key.
import { Sim, loadModule, BTN, PAGE } from './lib/sim.mjs';
import { stats } from './lib/analyze.mjs';
import { writeWav } from './lib/wav.mjs';
const sim = new Sim(loadModule());
sim.selectTrack(1); sim.toggleFartTrack(); sim.openFartPage();
console.log('page', sim.page(), 'knobs', JSON.stringify(sim.knobs()));
const key = +(process.argv[2] ?? 7);
const r = sim.render(2.5, (b, t) => { if (b === 2) sim.key(key, 1); if (t >= 1.2 && t < 1.21) sim.key(key, 0); });
const s = stats(r); delete s.spec; delete s.env;
console.log(JSON.stringify(s, (k, v) => typeof v === 'number' ? +v.toFixed(3) : v));
writeWav(new URL('../renders/smoke.wav', import.meta.url).pathname, r.left, r.right);

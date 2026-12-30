// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Real-browser check of the assembled page in headless Chromium over CDP:
// loads it from file:// with an empty profile and with a profile whose
// file:// localStorage already holds fm1-language=zh-CN (as another FM1 page
// would leave it), and reports console errors, the language, any CJK in
// the visible text outside the language picker, and whether the simulator
// wasm booted. Then picks zh-CN and uk in the dropdown to check the picker.
//   node tests/browser-lang.mjs [page.html]   (default build/preview/index.html)
// Needs chromium on PATH (CHROMIUM=... overrides).
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
const ROOT = path.resolve(path.dirname(new URL(import.meta.url).pathname), '..');
const page = path.resolve(process.argv[2] || path.join(ROOT, 'build/preview/index.html'));
const url = 'file://' + page;
if (typeof WebSocket === 'undefined') {
  // Node 20 keeps WebSocket behind a flag; Node 22 has it by default.
  const r = (await import('node:child_process')).spawnSync(process.execPath,
    ['--experimental-websocket', ...process.argv.slice(1)], { stdio: 'inherit' });
  process.exit(r.status ?? 1);
}
const sleep = ms => new Promise(r => setTimeout(r, ms));

async function session(profile) {
  const chrome = spawn(process.env.CHROMIUM || 'chromium', ['--headless=new', '--no-sandbox', '--disable-gpu',
    `--user-data-dir=${profile}`, '--remote-debugging-port=0', '--allow-file-access-from-files', 'about:blank'],
    { stdio: ['ignore', 'ignore', 'pipe'] });
  let err = '';
  const ws = await new Promise((resolve, reject) => {
    const t = setTimeout(() => reject(new Error('chromium did not start: ' + err)), 20000);
    chrome.stderr.on('data', d => { err += d; const m = err.match(/DevTools listening on (ws:\S+)/); if (m) { clearTimeout(t); resolve(m[1]); } });
  });
  const list = await (await fetch(ws.replace('ws:', 'http:').replace(/\/devtools\/browser\/.*/, '/json/list'))).json();
  const sock = new WebSocket(list.find(t => t.type === 'page').webSocketDebuggerUrl);
  await new Promise(r => sock.addEventListener('open', r));
  let id = 0; const pending = new Map(); const events = [];
  sock.addEventListener('message', e => {
    const msg = JSON.parse(e.data);
    if (msg.id && pending.has(msg.id)) { pending.get(msg.id)(msg); pending.delete(msg.id); } else events.push(msg);
  });
  const send = (method, params = {}) => new Promise(r => { const i = ++id; pending.set(i, r); sock.send(JSON.stringify({ id: i, method, params })); });
  const evaluate = async expr => {
    const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise: true });
    if (r.result?.exceptionDetails) throw new Error(JSON.stringify(r.result.exceptionDetails));
    return r.result?.result?.value;
  };
  await send('Runtime.enable'); await send('Log.enable'); await send('Page.enable');
  return { send, evaluate, events, close: () => { sock.close(); chrome.kill(); } };
}
function problems(events) {
  const out = [];
  for (const e of events) {
    if (e.method === 'Runtime.exceptionThrown') out.push('exception: ' + (e.params.exceptionDetails.exception?.description || e.params.exceptionDetails.text));
    if (e.method === 'Runtime.consoleAPICalled' && ['error', 'warning'].includes(e.params.type))
      out.push(`console.${e.params.type}: ` + e.params.args.map(a => a.value ?? a.description).join(' '));
    if (e.method === 'Log.entryAdded' && ['error', 'warning'].includes(e.params.entry.level)) out.push('log: ' + e.params.entry.text);
  }
  return out;
}
const STATE = `(() => {
  const picker = document.querySelector('.language-picker');
  const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT); const cjk = [];
  while (walker.nextNode()) {
    const n = walker.currentNode, p = n.parentElement;
    if (!p || p.closest('script,style') || (picker && picker.contains(n))) continue;
    if (!p.checkVisibility || !p.checkVisibility()) continue;
    if (/[\\u3400-\\u9fff]/.test(n.data)) cjk.push(n.data.trim().slice(0, 80));
  }
  const attrs = [...document.querySelectorAll('[aria-label],[title],[placeholder]')].filter(e => !(picker && picker.contains(e)))
    .flatMap(e => ['aria-label', 'title', 'placeholder'].map(a => e.getAttribute(a) || '')).filter(v => /[\\u3400-\\u9fff]/.test(v));
  return { lang: document.documentElement.lang, title: document.title, i18n: globalThis.FM1I18n?.language,
           select: document.getElementById('language')?.value, cjk, cjkAttrs: attrs.length,
           saved: { page: localStorage.getItem('fm1-fart-language'), other: localStorage.getItem('fm1-language') },
           status: document.getElementById('sim-status')?.textContent || '',
           update: (document.getElementById('mode-update')?.click(), document.getElementById('status')?.textContent || ''), body: document.body.innerText.slice(0, 160) };
})()`;
async function run(label, preset) {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'fm1-chrome-'));
  const s = await session(profile);
  try {
    if (preset) {
      // file:// pages share one origin: set the key from another file:// page.
      const other = path.join(profile, 'other.html'); fs.writeFileSync(other, '<p>other</p>');
      await s.send('Page.navigate', { url: 'file://' + other }); await sleep(800);
      await s.evaluate(`localStorage.setItem('fm1-language', ${JSON.stringify(preset)})`);
    }
    s.events.length = 0;
    await s.send('Page.navigate', { url }); await sleep(6000);
    const st = await s.evaluate(STATE);
    const wasm = await s.evaluate(`(() => { const t = document.body.innerText; return { integrity: /crypto\\.subtle|integrity|完整性|SHA-256/i.test(document.getElementById('sim-status')?.textContent || ''), lcd: (() => { const c = document.querySelector('canvas'); if (!c) return -1; const d = c.getContext('2d')?.getImageData(0, 0, c.width, c.height).data; if (!d) return -2; let lit = 0; for (let i = 0; i < d.length; i += 4) if (d[i] + d[i + 1] + d[i + 2] > 60) ++lit; return lit; })() }; })()`);
    const picks = {};
    for (const lang of ['zh-CN', 'uk', 'en']) {
      await s.evaluate(`(() => { const e = document.getElementById('language'); e.value = ${JSON.stringify(lang)}; e.dispatchEvent(new Event('change')); })()`);
      await sleep(300);
      picks[lang] = await s.evaluate(`({ lang: document.documentElement.lang, tab: document.getElementById('mode-sim')?.textContent, about: document.getElementById('about-open')?.textContent, title: document.title })`);
    }
    const after = await s.evaluate(`localStorage.getItem('fm1-fart-language')`);
    console.log(JSON.stringify({ label, ...st, wasm, picks, savedAfterPicks: after, problems: problems(s.events) }, null, 1));
    return { st, wasm, picks, problems: problems(s.events) };
  } finally { s.close(); await sleep(300); fs.rmSync(profile, { recursive: true, force: true }); }
}
let ok = true;
for (const [label, preset] of [['empty profile', null], ['profile with fm1-language=zh-CN', 'zh-CN']]) {
  const r = await run(label, preset);
  if (r.st.lang !== 'en' || r.st.cjk.length || r.st.cjkAttrs) { ok = false; console.log(`FAIL ${label}: not English`); }
  if (r.problems.length) { ok = false; console.log(`FAIL ${label}: console problems`); }
  if (/[\u3400-\u9fff]/.test(r.st.update)) { ok = false; console.log(`FAIL ${label}: Device update status not English`); }
  if (r.wasm.integrity) { ok = false; console.log(`FAIL ${label}: wasm integrity/crypto message`); }
  if (r.picks['zh-CN'].lang !== 'zh-CN' || !/[\u3400-\u9fff]/.test(r.picks['zh-CN'].tab || '')) { ok = false; console.log(`FAIL ${label}: picker did not switch to zh-CN`); }
  if (r.picks.en.tab !== r.st.body && false) {}
}
console.log(ok ? 'browser language check passed' : 'browser language check FAILED');
process.exit(ok ? 0 : 1);

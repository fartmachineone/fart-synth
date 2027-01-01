#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
# Linux stand-in for tools/Build-Web.ps1 lines 110-146 (LocalPreview only):
# embed the wasm and the sdk/ scripts into sdk/Update.html.in.
#   assemble-web.py ROOT WASM OUT.html [--package FWSC IDENTITY.json [SOURCE_URL]]
# With --package it also does what Build.ps1 -Package hands to Build-Web.ps1
# -PackageJson: the firmware package (and the V15 recovery image) is embedded
# as FM1_PACKAGE, so the page's Device update tab can flash it. Without a
# SOURCE_URL the page is marked as a local build (not for distribution).
import sys, re, json, base64, hashlib, html, pathlib
args = sys.argv[1:]
package_args = args[args.index('--package') + 1:] if '--package' in args else None
if package_args is not None: args = args[:args.index('--package')]
root = pathlib.Path(args[0]); wasm = pathlib.Path(args[1]); out = pathlib.Path(args[2])
rd = lambda p: (root / p).read_text(encoding='utf-8')
ver = re.search(r'(?m)^#define FM1_RELEASE_VERSION "(V\d+)"', rd('app/version.h')).group(1)
data = wasm.read_bytes()
sim = json.dumps({"schema": 1, "release_version": ver, "sha256": hashlib.sha256(data).hexdigest(),
                  "source_sha256": "local", "sample_bank": "synthesized-demo",
                  "data": base64.b64encode(data).decode()}, separators=(',', ':'))
sim_js = rd('sdk/Simulator.js')
# sdk/ stays byte-identical (the firmware build hash-checks it), so the one
# browser-side tweak is applied here: the fart page (screen page 19) is a
# playable page, so the first key press there starts audio like other editors.
playable = '[0,2,3,4,5,10,15,17].includes(state[1])'
if sim_js.count(playable) != 1: sys.exit('Simulator.js playable-page list not found; update assemble-web.py')
sim_js = sim_js.replace(playable, '[0,2,3,4,5,10,15,17,19].includes(state[1])')
# The fart sector takes the last 4 KiB below the DX7 library, so the browser
# caps new sample banks 4096 bytes lower (446464 -> 442368), as the device
# does. Without this, writing a bank in the simulator would wipe the sector.
def cap(text, old, new, name):
    if text.count(old) != 1: sys.exit(f'{name}: {old!r} not found once; update assemble-web.py')
    return text.replace(old, new)
sim_js = cap(sim_js, 'message.data.length>446464', 'message.data.length>442368', 'Simulator.js')
sim_js = cap(sim_js, 'flash.fill(255,0,446464)', 'flash.fill(255,0,442368)', 'Simulator.js')
# Touch: a browser lets audio start when the finger lifts, not when it lands,
# which is when the page asks. Upstream gives up after 2.5 s and throws the
# context away, so the first taps were silent. Ask again on the gestures that
# count, and wait for one; the key pressed meanwhile then sounds.
# audioSession: iPhones otherwise mute the page with the ring switch.
sim_js = cap(sim_js, "await deadline(context.resume(),2500,'浏览器未允许播放声音，面板仍可编辑。');",
             "await deadline(unlock(context),20000,'浏览器未允许播放声音，面板仍可编辑。');", 'Simulator.js')
sim_js = cap(sim_js, "await deadline(context.resume(),2500,'浏览器未开启声音，编辑仍可使用。');",
             "await deadline(unlock(context),20000,'浏览器未开启声音，编辑仍可使用。');", 'Simulator.js')
sim_js = cap(sim_js, "  async function startAudio(requested) {", """  function unlock(audio) {
    try{if(navigator.audioSession)navigator.audioSession.type='playback';}catch{}
    if(audio.state==='running')return Promise.resolve();
    return new Promise(resolve=>{
      const gestures=['pointerup','touchend','click','keydown'];
      const ask=()=>{audio.resume().catch(()=>{});};
      const check=()=>{
        if(audio.state!=='running'&&audio.state!=='closed')return;
        audio.removeEventListener('statechange',check);
        for(const type of gestures)window.removeEventListener(type,ask,true);
        resolve();
      };
      audio.addEventListener('statechange',check);
      for(const type of gestures)window.addEventListener(type,ask,true);
      ask();check();
    });
  }
  async function startAudio(requested) {""", 'Simulator.js')
samples_js = cap(rd('sdk/Samples.js'), 'CAPACITY=446464', 'CAPACITY=442368', 'Samples.js')
update_js = cap(rd('sdk/WebUpdate.js'), 'this.sampleCapacity=446464', 'this.sampleCapacity=442368', 'WebUpdate.js')
sha = lambda b: hashlib.sha256(b).hexdigest()
payload, source_url = 'null', ''
if package_args is not None:
    fw = pathlib.Path(package_args[0]).read_bytes(); ident = json.loads(pathlib.Path(package_args[1]).read_text())
    source_url = package_args[2] if len(package_args) > 2 else ''
    if source_url and not re.fullmatch(r'https://[^\s@]+', source_url): sys.exit('SOURCE_URL must be https without credentials')
    product = re.search(r'(?m)^#define FM1_UPDATE_PRODUCT "(FM-1_8[0-9]{6})"', rd('app/version.h')).group(1)
    if ident['release_version'] != ver or not re.fullmatch(r'[0-9a-f]{64}', ident['build_id']): sys.exit('package identity does not match app/version.h')
    stock = (root / 'sdk/firmware/FM-1_015.fwsc').read_bytes()
    if sha(stock) != 'db1642b2b6fa5c2cccb11ffd13878068bb28601678d3644049f99dc40e7edb8a': sys.exit('V15 recovery image invalid')
    # Same fields and order as Build.ps1's $webPackage / $stock.
    pkg = {'schema': 1, 'product': product, 'profile': 'dx7', 'family': 7, 'release_version': ver,
           'build_id': ident['build_id'], 'sha256': sha(fw), 'bytes': len(fw),
           'loader_sha256': sha((root / 'sdk/tools/pack/ota.bin').read_bytes()), 'hardware_validated': False,
           'data': base64.b64encode(fw).decode(),
           'stock': {'schema': 1, 'kind': 'stock', 'product': 'FM-1_015', 'profile': 'M-VAVE Original V15', 'family': 7,
                     'release_version': 'V15', 'build_id': sha(stock), 'sha256': sha(stock), 'bytes': len(stock),
                     'loader_sha256': 'ef1f2db89b011fa53e71df363f0122de0ea896618c53fb53e8da676322004541',
                     'data': base64.b64encode(stock).decode()}}
    payload = json.dumps(pkg, separators=(',', ':'))
# English is baked into the page at build time. Update.html.in is zh-CN and
# sdk/I18n.js translates it at runtime, so if that script never ran, or a
# saved choice said zh-CN, the page came up Chinese. Static text and the
# aria-label/title/placeholder attributes are translated here from I18n.js's
# own message table; restore_js puts the zh-CN source back just before
# I18n.js scans the page, so the language picker still switches all three.
i18n_js = rd('sdk/I18n.js')
_m0 = i18n_js.index('const messages={') + len('const messages=')
MESSAGES = json.loads(i18n_js[_m0:i18n_js.index('\n};', _m0) + 2])
CJK = re.compile(r'[\u3400-\u9fff]')
SKIP = {'script', 'style', 'pre', 'noscript', 'textarea'}
def bake_english(page):
    out, pairs, missing, at = [], {}, [], 0
    skip = None; picker = None; depth = 0
    def tr(raw):
        text = html.unescape(raw); middle = text.strip()
        if not CJK.search(middle): return raw
        if middle not in MESSAGES: missing.append(middle); return raw
        english = MESSAGES[middle]; pairs[english] = middle
        lead = text[:len(text) - len(text.lstrip())]; trail = text[len(text.rstrip()):]
        return html.escape(lead + english + trail, quote=False)
    def tr_attrs(attrs):
        def one(m):
            value = html.unescape(m.group(3))
            if not CJK.search(value) or value not in MESSAGES:
                if CJK.search(value): missing.append(value)
                return m.group(0)
            pairs[MESSAGES[value]] = value
            return f'{m.group(1)}={m.group(2)}{html.escape(MESSAGES[value])}{m.group(2)}'
        return re.sub(r'(?<![\w-])(aria-label|title|placeholder)=(["\'])(.*?)\2', one, attrs)
    for m in re.finditer(r'<(/?)([a-zA-Z][a-zA-Z0-9]*)([^>]*)>', page):
        text = page[at:m.start()]; at = m.end()
        out.append(text if skip or picker else tr(text))
        closing, name, attrs = m.group(1), m.group(2).lower(), m.group(3)
        if skip:
            if closing and name == skip: skip = None
            out.append(m.group(0)); continue
        if picker:
            if name == picker[0]: depth += -1 if closing else 1
            if depth == 0: picker = None
            out.append(m.group(0)); continue
        if not closing and re.search(r'class="[^"]*\blanguage-picker\b', attrs):
            picker = (name,); depth = 1; out.append(m.group(0)); continue
        if not closing and name in SKIP: skip = name
        out.append(f'<{closing}{m.group(2)}{tr_attrs(attrs) if not closing else attrs}>')
    out.append(page[at:])
    if missing: print(f'assemble-web: {len(missing)} static zh-CN strings have no English entry; left for I18n.js:',
                      *sorted(set(missing))[:20], sep='\n  ', file=sys.stderr)
    baked_page = re.sub(r'<html lang="zh-CN">', '<html lang="en">', ''.join(out), count=1)
    if '<html lang="en">' not in baked_page: sys.exit('Update.html.in: <html lang="zh-CN"> not found; update assemble-web.py')
    return baked_page, pairs
web = rd('sdk/Update.html.in')
if not source_url:
    label = 'local build, not for distribution' if package_args is not None else 'local preview'
    # The label goes in its own text node so "源码与 SDK" still translates.
    web = re.sub(r'<a\b[^>]*href="/\*FM1_SOURCE_URL\*/"[^>]*>(.*?)</a>', r'<span><span>\1</span> (' + label + ')</span>', web)
web, baked = bake_english(web)
# This page keeps its own language key. Every file:// page shares one
# localStorage, so a zh-CN choice saved by another FM1 page (M-VAVE's kit,
# an older build of this one) would otherwise win over the English default.
i18n_js = cap(i18n_js, "localStorage.getItem('fm1-language')", "localStorage.getItem('fm1-fart-language')", 'I18n.js')
i18n_js = cap(i18n_js, "localStorage.setItem('fm1-language',language)", "localStorage.setItem('fm1-fart-language',language)", 'I18n.js')
restore_js = ('(()=>{try{const back=' + json.dumps(baked, ensure_ascii=False, separators=(',', ':')).replace('</', '<\\/') +
    ";const w=document.createTreeWalker(document,4);while(w.nextNode()){const n=w.currentNode,p=n.parentElement;"
    "if(!p||p.closest('script,style,pre,noscript,textarea,.language-picker'))continue;const m=n.data.trim();"
    "if(m&&Object.hasOwn(back,m))n.data=n.data.replace(m,()=>back[m]);}"
    "for(const e of document.querySelectorAll('[aria-label],[title],[placeholder]')){if(e.closest('.language-picker'))continue;"
    "for(const a of ['aria-label','title','placeholder']){const v=e.getAttribute(a);if(v&&Object.hasOwn(back,v))e.setAttribute(a,back[v]);}}"
    "}catch(_){}})();\n")
notices = "APP: GPLv3 with the FM1 SDK linking exception; no warranty. Local preview build of the FM-1 fart synth.\n" + \
    "".join(f"\n===== {f} =====\n" + rd(f) for f in ('THIRD_PARTY.md', 'LICENSE.md'))
for k, v in {'/*FM1_SOURCE_URL*/': html.escape(source_url), '/*FM1_PAYLOAD*/': 'const FM1_PACKAGE = ' + payload + ';',
             '/*FM1_SIMULATOR*/': 'const FM1_SIMULATOR = ' + sim + ';', '/*FM1_I18N*/': restore_js + i18n_js,
             '/*FM1_SCRIPT*/': update_js, '/*FM1_SIM_SCRIPT*/': sim_js,
             '/*FM1_SAMPLE_SCRIPT*/': samples_js, '/*FM1_NOTICES*/': html.escape(notices)}.items():
    web = web.replace(k, v)
left = re.findall(r'/\*FM1_[A-Z_]+\*/', web)
if left: sys.exit(f'unexpanded: {left}')
out.parent.mkdir(parents=True, exist_ok=True); out.write_text(web, encoding='utf-8'); print(out, len(web))

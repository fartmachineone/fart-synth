// SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
// Offline measurements for harness renders: level, duration, spectrum,
// pulse rate (autocorrelation) and reverb tail.
export const SR = 44100;

function fft(re, im) {
  const n = re.length;
  for (let i = 1, j = 0; i < n; i++) {
    let bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit;
    if (i < j) { [re[i], re[j]] = [re[j], re[i]]; [im[i], im[j]] = [im[j], im[i]]; }
  }
  for (let len = 2; len <= n; len <<= 1) {
    const a = -2 * Math.PI / len, wr = Math.cos(a), wi = Math.sin(a);
    for (let i = 0; i < n; i += len) {
      let cr = 1, ci = 0;
      for (let k = 0; k < len / 2; k++) {
        const ur = re[i + k], ui = im[i + k], j = i + k + len / 2;
        const vr = re[j] * cr - im[j] * ci, vi = re[j] * ci + im[j] * cr;
        re[i + k] = ur + vr; im[i + k] = ui + vi; re[j] = ur - vr; im[j] = ui - vi;
        const t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
      }
    }
  }
}
export function mono(r) { const m = new Float32Array(r.left.length); for (let i = 0; i < m.length; i++) m[i] = 0.5 * (r.left[i] + r.right[i]); return m; }
export function envelope(x, win = 441) {
  const out = []; for (let i = 0; i + win <= x.length; i += win) { let s = 0; for (let k = 0; k < win; k++) s += x[i + k] * x[i + k]; out.push(Math.sqrt(s / win)); }
  return out; // 10 ms RMS frames
}
export const db = v => 20 * Math.log10(Math.max(v, 1e-12));
// Average power spectrum of [a,b) with 4096-point Hann frames.
export function spectrum(x, a = 0, b = x.length, N = 4096) {
  const p = new Float64Array(N / 2), w = new Float64Array(N); let frames = 0;
  for (let i = 0; i < N; i++) w[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * i / N);
  for (let s = a; s + N <= b || (frames === 0 && s < b); s += N / 2) {
    const re = new Float64Array(N), im = new Float64Array(N);
    for (let i = 0; i < N; i++) re[i] = (x[s + i] || 0) * w[i];
    fft(re, im); for (let k = 0; k < N / 2; k++) p[k] += re[k] * re[k] + im[k] * im[k]; frames++;
  }
  for (let k = 0; k < N / 2; k++) p[k] /= Math.max(frames, 1);
  return { p, hz: SR / N };
}
export function centroid({ p, hz }, lo = 40, hi = 16000) {
  let s = 0, w = 0; for (let k = Math.ceil(lo / hz); k < Math.min(p.length, hi / hz); k++) { s += p[k] * k * hz; w += p[k]; }
  return w ? s / w : 0;
}
export const OCT = [63, 125, 250, 500, 1000, 2000, 4000, 8000];
export function bands({ p, hz }, centers = OCT, width = Math.SQRT2) {
  return centers.map(c => { let s = 0; for (let k = Math.ceil(c / width / hz); k < Math.min(p.length, c * width / hz); k++) s += p[k]; return s; });
}
export function thirdOctaveDb(spec) {
  const c = []; for (let f = 50; f <= 12500; f *= Math.pow(2, 1 / 3)) c.push(f);
  return { centers: c, db: bands(spec, c, Math.pow(2, 1 / 6)).map(v => 10 * Math.log10(v + 1e-20)) };
}
// Body-resonance estimate: peak of the 1/3-octave spectrum between 80 Hz and 2 kHz.
export function formantPeak(spec) {
  const t = thirdOctaveDb(spec); let best = -1, bi = 0;
  t.centers.forEach((c, i) => { if (c >= 80 && c <= 2000 && (best < 0 || t.db[i] > t.db[best])) best = i; bi = best; });
  return t.centers[bi];
}
// Pulse rate by normalized autocorrelation over 15..800 Hz, with an
// octave-error guard (prefer the shortest lag whose peak is nearly as strong).
export function pulseRate(x, a, b, lo = 15, hi = 800) {
  const seg = x.subarray(a, b), n = seg.length, minL = Math.floor(SR / hi), maxL = Math.min(Math.ceil(SR / lo), n >> 1);
  const r = new Float64Array(maxL + 2);
  for (let l = minL - 1; l <= maxL + 1; l++) {
    let s = 0, e1 = 0, e2 = 0; for (let i = 0; i + l < n; i++) { s += seg[i] * seg[i + l]; e1 += seg[i] * seg[i]; e2 += seg[i + l] * seg[i + l]; }
    r[l] = e1 && e2 ? s / Math.sqrt(e1 * e2) : 0;
  }
  const peaks = []; for (let l = minL; l <= maxL; l++) if (r[l] > r[l - 1] && r[l] >= r[l + 1] && r[l] > 0) peaks.push(l);
  if (!peaks.length) return { hz: 0, strength: 0 };
  let best = peaks.reduce((m, l) => r[l] > r[m] ? l : m, peaks[0]);
  for (const l of peaks) if (l < best && r[l] >= 0.9 * r[best] && Math.abs(best / l - Math.round(best / l)) < 0.12) { best = l; break; }
  const d = (r[best - 1] - r[best + 1]) / (2 * (r[best - 1] - 2 * r[best] + r[best + 1]) || 1);
  return { hz: SR / (best + (Number.isFinite(d) ? d : 0)), strength: r[best] };
}
export function stats(render, { floorDb = -60 } = {}) {
  const L = render.left, R = render.right, x = mono(render);
  let nan = 0, clip = 0, peak = 0;
  for (const ch of [L, R]) for (const v of ch) { if (!Number.isFinite(v)) { nan++; continue; } const a = Math.abs(v); if (a > peak) peak = a; if (a >= 0.9999) clip++; }
  const env = envelope(x), thr = Math.pow(10, floorDb / 20);
  let first = env.findIndex(v => v > thr), last = -1; for (let i = env.length - 1; i >= 0; i--) if (env[i] > thr) { last = i; break; }
  const out = { nan, clip, peak, peakDb: db(peak), duration: 0, rmsDb: -Infinity, centroid: 0, band: 0, pulseHz: 0, pulseStrength: 0, formant: 0, tail: 0, rt60: 0 };
  if (first < 0) { out.spec = spectrum(x); out.env = env; out.onset = 0; return out; }
  const a = first * 441, b = (last + 1) * 441; let s = 0; for (let i = a; i < b; i++) s += x[i] * x[i];
  out.duration = (last + 1 - first) * 0.01; out.rmsDb = db(Math.sqrt(s / (b - a)));
  const spec = spectrum(x, a, b); out.centroid = centroid(spec);
  const bd = bands(spec); out.band = OCT[bd.indexOf(Math.max(...bd))]; out.formant = formantPeak(spec);
  const pr = pulseRate(x, a + Math.round(0.04 * SR), Math.min(b, a + Math.round(0.24 * SR))); out.pulseHz = pr.hz; out.pulseStrength = pr.strength;
  // Tail: from the last frame within 20 dB of the loudest to the last above the floor.
  const pe = Math.max(...env); let loud = 0; for (let i = env.length - 1; i >= 0; i--) if (env[i] > pe * 0.1) { loud = i; break; }
  out.tail = Math.max(0, last - loud) * 0.01;
  // RT60 estimate from the Schroeder energy-decay curve after the loudest
  // frame: T20 (-5 to -25 dB) x 3. Dry sounds report their own decay.
  const pk = env.indexOf(pe), edc = []; let acc = 0;
  for (let i = env.length - 1; i >= pk; i--) { acc += env[i] * env[i]; edc[i - pk] = acc; }
  const e0 = edc[0], t5 = edc.findIndex(v => 10 * Math.log10(v / e0) < -5), t25 = edc.findIndex(v => 10 * Math.log10(v / e0) < -25);
  out.rt60 = t5 >= 0 && t25 > t5 ? 3 * (t25 - t5) * 0.01 : 0;
  // Envelope flutter: coefficient of variation of 10 ms RMS over the middle of the sound.
  const mid = env.slice(first + Math.floor((last - first) * 0.2), first + Math.ceil((last - first) * 0.8) + 1);
  const mu = mid.reduce((p, q) => p + q, 0) / (mid.length || 1);
  out.flutter = mu ? Math.sqrt(mid.reduce((p, q) => p + (q - mu) ** 2, 0) / mid.length) / mu : 0;
  out.spec = spec; out.env = env; out.onset = first * 0.01;
  return out;
}
// 1/3-octave log-spectral distance in dB between two spectra.
export function specDistance(s1, s2) {
  const a = thirdOctaveDb(s1).db, b = thirdOctaveDb(s2).db, top = Math.max(...a, ...b);
  let s = 0, n = 0; for (let i = 0; i < a.length; i++) { if (a[i] < top - 60 && b[i] < top - 60) continue; s += (a[i] - b[i]) ** 2; n++; }
  return n ? Math.sqrt(s / n) : 0;
}
// Onsets: 5 ms RMS frames rising above a fraction of the running peak after a quiet gap.
export function onsets(x, { win = 220, ratio = 4, minGap = 0.06 } = {}) {
  const e = []; for (let i = 0; i + win <= x.length; i += win) { let s = 0; for (let k = 0; k < win; k++) s += x[i + k] ** 2; e.push(Math.sqrt(s / win)); }
  const out = []; let last = -1e9;
  for (let i = 4; i < e.length; i++) {
    const prev = Math.max(1e-5, Math.min(e[i - 1], e[i - 2], e[i - 3]));
    if (e[i] > prev * ratio && e[i] > 1e-3 && (i - last) * win / SR > minGap) { out.push(i * win / SR); last = i; }
  }
  return out;
}
// Spectral-envelope peak: power spectrum smoothed with a Gaussian of `width`
// Hz (wider than the harmonic spacing), peak between lo and hi.
export function envelopePeak({ p, hz }, width, lo = 100, hi = 1500) {
  const sig = width / hz, half = Math.ceil(3 * sig); let best = 0, bk = 0;
  for (let k = Math.floor(lo / hz); k <= Math.ceil(hi / hz) && k < p.length; k++) {
    let s = 0, w = 0; for (let j = -half; j <= half; j++) { const i = k + j; if (i < 0 || i >= p.length) continue; const g = Math.exp(-0.5 * (j / sig) ** 2); s += p[i] * g; w += g; }
    if (s / w > best) { best = s / w; bk = k; }
  }
  return bk * hz;
}

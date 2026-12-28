/* test_freedv.js: the FreeDV block (<script id="freedv">) of web/index.html.
 *   node web/test_freedv.js                       resampler checks
 *   node web/test_freedv.js rade.wasm modem.wav   also decode a RADE recording (16-bit mono,
 *                                                 any rate) through the page's own path:
 *                                                 resampler, then rade.wasm, as the worker does
 * Options after the files: --v2 (RADE v2), --min-speech S (fail below S seconds of speech),
 * --out speech.raw (write the speech, float32 16 kHz). */
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const html = fs.readFileSync(path.join(__dirname, 'index.html'), 'utf8');
const m = html.match(/<script id="freedv">([\s\S]*?)<\/script>/);
if (!m) { console.log('FAIL: no <script id="freedv"> in index.html'); process.exit(1); }
const sandbox = { module: { exports: {} }, console, WebAssembly, Math, Float32Array, Uint8Array, DataView, String, Error };
vm.runInNewContext(m[1], sandbox, { filename: 'index.html#freedv' });
const F = sandbox.module.exports;

let fails = 0;
const check = (ok, msg) => { if (!ok) { console.log('FAIL: ' + msg); fails++; } };

/* a tone through the resampler, fed in uneven pieces: level and frequency at the output */
function tone(fin, fout, hz, pieces) {
  const r = new F.Resampler(fin, fout, 3600);
  const n = fin * 2, x = new Float32Array(n);
  for (let i = 0; i < n; ++i) x[i] = 0.5 * Math.sin(2 * Math.PI * hz * i / fin);
  const out = [];
  for (let i = 0, k = 0; i < n; ++k) { const c = pieces[k % pieces.length]; out.push(...r.push(x.subarray(i, i + c))); i += c; }
  const y = out.slice(fout / 2);                                  /* past the start-up */
  let e = 0, re = 0, im = 0;
  for (let i = 0; i < y.length; ++i) { e += y[i] * y[i]; re += y[i] * Math.cos(2 * Math.PI * hz * i / fout); im += y[i] * Math.sin(2 * Math.PI * hz * i / fout); }
  return { n: out.length, rms: Math.sqrt(e / y.length), at: 2 * Math.hypot(re, im) / y.length };
}
for (const [fin, fout] of [[48000, 8000], [44100, 8000], [16000, 8000]]) {
  for (const pieces of [[128], [1, 2047, 300], [fin]]) {
    const t = tone(fin, fout, 1500, pieces);
    check(Math.abs(t.n - 2 * fout) <= 2, `${fin}->${fout} [${pieces}]: ${t.n} samples for 2 s`);
    check(Math.abs(t.at - 0.5) < 0.005, `${fin}->${fout}: 1500 Hz at ${t.at.toFixed(4)}, want 0.5`);
  }
  const hi = tone(fin, fout, 5000 + (fin === 16000 ? 1000 : 0), [512]);   /* above 4 kHz: must not fold back */
  check(hi.rms < 0.5 / Math.SQRT2 * 0.01, `${fin}->${fout}: tone above the band left at ${(20 * Math.log10(hi.rms / 0.354)).toFixed(1)} dB`);
}

async function decode(wasmFile, wavFile, opt) {
  const wav = fs.readFileSync(wavFile);
  let p = 12, rate = 0, data = null;
  while (p + 8 <= wav.length) {
    const id = wav.toString('ascii', p, p + 4), len = wav.readUInt32LE(p + 4);
    if (id === 'fmt ') { rate = wav.readUInt32LE(p + 12); if (wav.readUInt16LE(p + 10) !== 1 || wav.readUInt16LE(p + 22) !== 16) throw new Error('need 16-bit mono'); }
    if (id === 'data') data = wav.subarray(p + 8, p + 8 + len);
    p += 8 + len + (len & 1);
  }
  const x = new Float32Array(data.length >> 1);
  for (let i = 0; i < x.length; ++i) x[i] = data.readInt16LE(2 * i) / 32768;
  const rx = await F.RadeRx(await WebAssembly.compile(fs.readFileSync(wasmFile)));
  check(rx.open(opt.v2), 'rade_open');
  const rs = new F.Resampler(rate, 8000, 3600);
  const t0 = Date.now(); const out = []; let synced = 0, snr = [], n = 0;
  for (let i = 0; i < x.length; i += 2048) {                      /* as the page's audio tap sends it */
    const s = rx.process(rs.push(x.subarray(i, i + 2048)));
    n += s.length; if (opt.out) out.push(Buffer.from(s.buffer));
    const st = rx.state(); if (st.sync) { synced++; snr.push(st.snr); }
  }
  const secs = x.length / rate, ms = Date.now() - t0, st = rx.state();
  snr.sort((a, b) => a - b);
  console.log(`freedv: ${path.basename(wavFile)} RADE ${opt.v2 ? 'v2' : 'v1'}: ${secs.toFixed(1)} s in, ${(n / 16000).toFixed(1)} s speech, ` +
              `${(100 * synced / Math.ceil(x.length / 2048)).toFixed(0)} % in sync, median SNR ${snr.length ? snr[snr.length >> 1].toFixed(1) : '-'} dB, ` +
              `${st.eoo} end(s) of over, ${(secs * 1000 / ms).toFixed(1)}x real time`);
  if (opt.out) fs.writeFileSync(opt.out, Buffer.concat(out));
  check(n / 16000 >= opt.minSpeech, `speech ${(n / 16000).toFixed(1)} s, want at least ${opt.minSpeech} s`);
  rx.close();
}

(async () => {
  const a = process.argv.slice(2);
  if (a.length >= 2) {
    const opt = { v2: a.includes('--v2'), minSpeech: 1, out: null };
    const i = a.indexOf('--min-speech'); if (i >= 0) opt.minSpeech = +a[i + 1];
    const o = a.indexOf('--out'); if (o >= 0) opt.out = a[o + 1];
    try { await decode(a[0], a[1], opt); } catch (e) { check(false, 'decode: ' + e.message); }
  } else console.log('freedv: decode skipped (needs web/rade.wasm and a RADE recording; see the top of this file)');
  console.log(fails ? `freedv: ${fails} FAILED` : 'freedv: OK');
  process.exit(fails ? 1 : 0);
})();

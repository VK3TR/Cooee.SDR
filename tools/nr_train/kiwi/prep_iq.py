"""prep_iq.py OUTDIR OUT.f16 — complex noise bank for the AM training path.

AM noise is two-sided and as wide as the receiver filter (up to the network's 4.2 kHz), so the
SSB channel bank (real, up to 2.8 kHz) cannot stand in for it. The KiwiSDR noise sessions are
complex I/Q at 12 kHz with about +-5 kHz of passband. This takes the sessions where all 4 cut
channels were noise (a busy channel is often an SSB voice, which would teach the net to remove
voices), resamples them to 9.6 kHz, removes the mean, normalises each to unit power and writes
them interleaved (re, im) as float16. OUT.idx: start, length (complex samples), noise
channels of 4, source file.
"""
import json, os, sys, wave
import numpy as np
from scipy.signal import resample_poly

O, out = sys.argv[1], sys.argv[2]
rows = [json.loads(l) for l in open(os.path.join(O, 'manifest.jsonl'))]
use = [r for r in rows if r['kind'] == 'noise' and r.get('result') == 'ok'
       and r.get('channels', []).count('noise') == 4 and os.path.exists(os.path.join(O, r['file']))]
pos = 0
with open(out, 'wb') as f, open(out + '.idx', 'w') as ix:
    for r in use:
        w = wave.open(os.path.join(O, r['file']))
        x = np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, 2).astype(np.float64)
        z = resample_poly(x[:, 0] + 1j * x[:, 1], 4, 5)[2880:]      # 0.3 s of settling
        z -= z.mean(); z /= np.sqrt(np.mean(np.abs(z) ** 2)) + 1e-12
        f.write(np.stack([z.real, z.imag], 1).astype(np.float16).tobytes())
        ix.write(f"{pos}\t{len(z)}\t{r['channels'].count('noise')}\t{r['file']}\n"); pos += len(z)
print(f'{len(use)} sessions, {pos / 9600 / 3600:.2f} h -> {out}')

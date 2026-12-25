"""eval_clips.py OUTDIR MODEL.pt [MODEL.pt ...] — models on the KiwiSDR voice test set (accepted clips).

Each clip is the radio's own NR-off audio (nr_file, 16 kHz); it is resampled to the network's
9.6 kHz, set to a fixed level and denoised in PyTorch.
- Real clips have no clean original, so, as for the radio's recordings: the change in level of
  the loudest fifth of 50 ms frames (speech: near 0 dB is good) and of the quietest fifth (the
  gaps between words: more negative is more noise removed).
- Synthetic weak AM clips (synth_am.py) are scored against their clean original: SI-SDR of the
  output and its gain over the input.
Denoised audio goes to OUTDIR/eval/<model dir>/ for listening (local only).
"""
import json, os, sys, wave
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import numpy as np, torch
from scipy.signal import resample_poly
import model as M

O, models = sys.argv[1], sys.argv[2:]
rows = [json.loads(l) for l in open(os.path.join(O, 'manifest.jsonl'))]
clips = [r for r in rows if r.get('review') == 'accepted' and r['kind'] in ('ssb', 'am')]

def load(p):
    w = wave.open(os.path.join(O, p)); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(np.float64)
    y = resample_poly(x[16000:], 3, 5)                   # 1 s of chain settling; 16 -> 9.6 kHz
    return y[: len(y) // M.HOP * M.HOP]

def frames_db(y):
    f = y[: len(y) // 480 * 480].reshape(-1, 480)
    return 10 * np.log10((f ** 2).mean(1) + 1e-12)

def si_sdr(y, s):
    a = (y @ s) / (s @ s + 1e-12); e = y - a * s
    return 10 * np.log10(((a * s) ** 2).sum() / ((e ** 2).sum() + 1e-12))

def group(r):
    return f"{r['kind']} {'synthetic' if r.get('source') == 'synthetic' else r['tier']}"

res = {}
for m in models:
    ck = torch.load(m, map_location='cuda', weights_only=False)
    net = M.Net(**ck['cfg']).cuda().eval(); net.load_state_dict(ck['state'])
    od = os.path.join(O, 'eval', os.path.basename(os.path.dirname(os.path.abspath(m)))); os.makedirs(od, exist_ok=True)
    for r in clips:
        x = load(r['test_file']); k = 0.05 / (np.sqrt(np.mean(x ** 2)) + 1e-12); x = x * k
        with torch.no_grad():
            y = net.denoise(torch.from_numpy(x.astype(np.float32))[None].cuda())[0].cpu().numpy().astype(np.float64)
        sk = 30 * M.HOP; x, y = x[sk:], y[sk:]
        ex, ey = frames_db(x), frames_db(y)
        hi, lo = ex >= np.percentile(ex, 80), ex <= np.percentile(ex, 20)
        d = dict(speech=float(np.mean(ey[hi] - ex[hi])), gaps=float(np.mean(ey[lo] - ex[lo])))
        if r.get('source') == 'synthetic':
            c = load(r['synthetic']['clean_test'])[sk:]; n = min(len(c), len(x))
            d.update(sdr=si_sdr(y[:n], c[:n]), sdr_in=si_sdr(x[:n], c[:n]))
        res.setdefault(group(r), {}).setdefault(m, []).append(d)
        w = wave.open(os.path.join(od, os.path.basename(r['test_file'])), 'w'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(9600)
        w.writeframes(np.clip(y / k, -32767, 32767).astype('<i2').tobytes()); w.close()

names = [os.path.basename(os.path.dirname(os.path.abspath(m))) for m in models]
print(f"{'clips':18}{'n':>4}" + ''.join(f'{n[:24]:>26}' for n in names))
print(f"{'':22}" + ''.join(f"{'speech  gaps  (SI-SDR)':>26}" for _ in names))
for g in sorted(res):
    line = f'{g:18}{len(res[g][models[0]]):>4}'
    for m in models:
        v = res[g][m]; s = f"{np.mean([d['speech'] for d in v]):6.1f}{np.mean([d['gaps'] for d in v]):6.1f}"
        if 'sdr' in v[0]: s += f"  {np.mean([d['sdr'] for d in v]):4.1f} (+{np.mean([d['sdr'] - d['sdr_in'] for d in v]):3.1f})"
        else: s += ' ' * 12
        line += f'{s:>26}'
    print(line)

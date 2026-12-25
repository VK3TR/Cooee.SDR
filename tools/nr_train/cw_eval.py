"""CW noise reduction scores: SI-SDR against the clean CW, and what the radio's two CW decoders
can read (character error rate, CER) from the audio, by SNR.

  cw_eval.py OUT_DIR --speech A.i16 --noise noise.f16 --nr_file NR_FILE --cw_file CW_FILE
             [--per 40] [--real KIWI_CW_DIR] [--cond noisy fw:neural:10 fw:neural:5 fw:spectral:5 pt:MODEL.pt ...]

The test set (OUT_DIR/cw_val.npz and cw_val.json) is made once with a fixed seed: SNRs of -8
to +16 dB in 500 Hz, --per examples each, 14 s, no other CW in the passband (the decoders are
scored against the wanted signal's text). Conditions:
  clean             the clean CW (the decoders' best case)
  noisy             the input
  fw:MODE:LEVEL     the firmware's audio path (host/nr_file, audio input) with that NR; with a
                    filter of 1 kHz or less, neural is the Cooee CW network
  pt:MODEL.pt       a PyTorch model (model.py) on the 9.6 kHz audio; pt:MODEL.pt@DB limits its
                    cut to DB (16.5 is NR level 5, 30 is level 9)
host/cw_file runs decoders/cw_rx (set to the true pitch) and decoders/deepcw_rx.
"""
import argparse, json, os, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
from scipy.signal import resample_poly
from concurrent.futures import ThreadPoolExecutor
import sim, sim_cw

N = int(14 * sim.FS)
SNRS = (-8, -4, 0, 4, 8, 12, 16)


def make_set(out, sp, nz, per):
    p = os.path.join(out, 'cw_val.npz')
    if not os.path.exists(p):
        rng = np.random.default_rng(3001); b = sim.Banks(sp, nz, 'val')
        xs, ss, ms = [], [], []
        for snr in SNRS:
            k = 0
            while k < per:
                x, s, m = sim_cw.example_cw(b, rng, N, snr500=snr, qrm=False)
                if 'text' not in m or not m['text']: continue
                xs.append(x); ss.append(s); ms.append(m); k += 1
        np.savez(p, x=np.stack(xs), s=np.stack(ss)); json.dump(ms, open(p[:-4] + '.json', 'w'))
    d = np.load(p)
    return d['x'], d['s'], json.load(open(p[:-4] + '.json'))


def keydown_power(y):
    """mean power of the key-down tone at 650 Hz: the 95th percentile of 50 ms frames' power within 40 Hz
    of the pitch, scaled so that a sine of amplitude A reads A^2/2"""
    def stat(v):
        n, h = 512, 192
        idx = np.arange(n)[None, :] + h * np.arange((len(v) - n) // h + 1)[:, None]
        S = np.abs(np.fft.rfft(v[idx] * np.hanning(n), axis=1)) ** 2
        f = np.fft.rfftfreq(n, 1 / sim.FS)
        return np.percentile(S[:, np.abs(f - 650) < 40].sum(1), 95)
    ref = stat(np.sin(2 * np.pi * 650 * np.arange(sim.FS) / sim.FS))
    return stat(y) / ref * 0.5


def make_real(out, nz, kdir, cwf):
    """on-air CW (kiwi/collect_cw.py, tier scored, not rejected): 30 s + 4 s of silence, DeepCW's reading of it
    the reference text, real held-out noise added (400-900 Hz) at each SNR"""
    p = os.path.join(out, 'cw_real.npz')
    if not os.path.exists(p):
        import wave
        rng = np.random.default_rng(3002); b = sim.Banks([], nz, 'val')
        recs = [json.loads(l) for l in open(os.path.join(kdir, 'manifest.jsonl'))]
        recs = [r for r in recs if r.get('tier') == 'scored' and r.get('review') != 'rejected']
        n30, n = 30 * sim.FS, 34 * sim.FS
        xs, ss, ms = [], [], []
        wd = tempfile.mkdtemp(dir=out)
        for k, r in enumerate(recs):
            w = wave.open(os.path.join(kdir, r['test_file']))
            c = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(np.float64)[:n30]
            c = np.r_[c, np.zeros(n - len(c))] * (0.1 / np.sqrt(2 * keydown_power(c)))     # key-down amplitude 0.1
            ref = decode(c, 650, cwf, wd, f'r{k}')[1]
            for snr in SNRS:
                v = b.noise(rng, n).astype(np.float64)
                v = sim.band(v.astype(np.float32), 400, 900, 100.0).astype(np.float64)
                v *= np.sqrt(0.1 ** 2 / 2 / (np.mean(v ** 2) / 500 * 500) / 10 ** (snr / 10))
                g = 10 ** (rng.uniform(-30, 10) / 20)
                xs.append(((c + v) * g).astype(np.float32)); ss.append((c * g).astype(np.float32))
                ms.append(dict(text=ref, pitch=650, lo=400, hi=900, snr500=snr, clip=r['test_file'], own_snr500=r['snr500']))
        subprocess.run(['rm', '-rf', wd])
        np.savez(p, x=np.stack(xs), s=np.stack(ss)); json.dump(ms, open(p[:-4] + '.json', 'w'))
    d = np.load(p)
    return d['x'], d['s'], json.load(open(p[:-4] + '.json'))


def lev(a, b, free_ends=False):
    """edit distance from a (the truth) to b; free_ends: text in b before and after the best match is free"""
    d = [0] * (len(b) + 1) if free_ends else list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        prev, d[0] = d[0], i
        for j, cb in enumerate(b, 1):
            prev, d[j] = d[j], min(d[j] + 1, d[j - 1] + 1, prev + (ca != cb))
    return min(d) if free_ends else d[len(b)]


def norm(t):
    return ' '.join(t.upper().split())


def cer(truth, got, free_ends=False):
    """character error rate, capped at 100 % per example; free_ends: within the transmission only
    (text decoded from the silence before and after it is not counted)"""
    t = norm(truth)
    return min(1.0, lev(t, norm(got), free_ends) / max(1, len(t)))


def si_sdr(y, s):
    sk = int(0.3 * sim.FS); y, s = y[sk:], s[sk:]
    a = (y @ s) / (s @ s + 1e-12); e = y - a * s
    return 10 * np.log10(((a * s) ** 2).sum() / ((e ** 2).sum() + 1e-12) + 1e-12)


def fw(x, s, m, nrf, mode, lvl, wd, i):
    """the firmware audio path at 16 kHz, aligned to the clean signal by cross-correlation"""
    u = resample_poly(x, 5, 3); u = u * (0.005 / (np.sqrt(np.mean(u ** 2)) + 1e-12))
    fi, fo = os.path.join(wd, f'{i}.s16'), os.path.join(wd, f'{i}.wav')
    np.clip(np.concatenate([u, np.zeros(3000)]) * 32767, -32768, 32767).astype(np.int16).tofile(fi)
    bw = int(m['hi'] - m['lo']) + 100                       # nr_file: bw_hz = bw - 100, the filter width
    subprocess.run([nrf, fi, 'audio', fo, mode, str(lvl), str(bw)], check=True, capture_output=True, env=dict(os.environ, NOAGC='1'))
    y = np.fromfile(fo, np.int16, offset=44).astype(np.float64)
    c = resample_poly(s, 5, 3)
    best, lag = -1, 0
    for d in range(0, 1500, 4):
        v = abs(np.dot(y[d:d + len(c)], c[: len(y) - d]))
        if v > best: best, lag = v, d
    y = y[lag:lag + len(c)]
    y = np.concatenate([y, np.zeros(len(c) - len(y))])
    return resample_poly(y, 3, 5)[: len(s)]


def decode(y, pitch, cwf, wd, tag):
    u = resample_poly(y, 5, 3); u = u / (np.sqrt(np.mean(u ** 2)) + 1e-12) * 0.05
    f = os.path.join(wd, f'{tag}.s16'); np.clip(u * 32767, -32767, 32767).astype('<i2').tofile(f)
    out = subprocess.run([cwf, f, str(pitch)], check=True, capture_output=True, text=True).stdout
    cw = out.split('cw: ', 1)[1].split('\n', 1)[0] if 'cw: ' in out else ''
    dc = out.split('deepcw: ', 1)[1].split('\n', 1)[0] if 'deepcw: ' in out else ''
    return cw, dc


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out'); ap.add_argument('--speech', nargs='+', required=True); ap.add_argument('--noise', required=True)
    ap.add_argument('--nr_file', required=True); ap.add_argument('--cw_file', required=True)
    ap.add_argument('--per', type=int, default=40)
    ap.add_argument('--real', default=None)            # kiwi/collect_cw.py output: score on on-air CW instead
    ap.add_argument('--cond', nargs='+', default=['clean', 'noisy', 'fw:neural:10', 'fw:neural:5', 'fw:spectral:5'])
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    X, S, M = make_real(a.out, a.noise, a.real, a.cw_file) if a.real else make_set(a.out, a.speech, a.noise, a.per)
    res = {}
    for cond in a.cond:
        wd = tempfile.mkdtemp(dir=a.out)
        if cond == 'noisy':
            Y = list(X)
        elif cond == 'clean':                              # the decoders' best case
            Y = list(S)
        elif cond.startswith('fw:'):
            _, mode, lvl = cond.split(':')
            with ThreadPoolExecutor(14) as ex:
                Y = list(ex.map(lambda i: fw(X[i], S[i], M[i], a.nr_file, mode, lvl, wd, i), range(len(X))))
        elif cond.startswith('pt:'):
            import torch, model as Mo
            path, _, floor = cond[3:].partition('@')            # pt:MODEL.pt@16.5: mixed with the input to cut at most 16.5 dB (NR level 5)
            ck = torch.load(path, map_location='cuda', weights_only=False)
            net = Mo.Net(**ck['cfg']).cuda().eval(); net.load_state_dict(ck['state'])
            Y = []
            with torch.no_grad():
                for i in range(0, len(X), 32):
                    xb = torch.from_numpy(X[i:i + 32]).cuda()
                    if floor:
                        dry = 10 ** (-float(floor) / 20)                 # as the firmware's NR level: the rest is the original audio
                        Xs = Mo.stft(xb); g = (1 - dry) * net(Xs) + dry
                        Y += list(Mo.istft(Xs * g, xb.shape[-1]).cpu().numpy())
                    else:
                        Y += list(net.denoise(xb).cpu().numpy())
        dec = lambda i: decode(np.asarray(Y[i], np.float64), M[i]['pitch'], a.cw_file, wd, f'd{i}')
        with ThreadPoolExecutor(14) as ex: D = list(ex.map(dec, range(len(X))))
        rows = []
        for i in range(len(X)):
            rows.append(dict(snr=M[i]['snr500'], sdr=si_sdr(np.asarray(Y[i], np.float64), S[i].astype(np.float64)),
                             cw=cer(M[i]['text'], D[i][0]), deep=cer(M[i]['text'], D[i][1]),
                             cw_in=cer(M[i]['text'], D[i][0], True), deep_in=cer(M[i]['text'], D[i][1], True),
                             cw_text=D[i][0], deep_text=D[i][1]))
        res[cond] = rows
        subprocess.run(['rm', '-rf', wd])
        json.dump(res, open(os.path.join(a.out, 'cw_eval_results.json'), 'w'))
    for key, name in (('sdr', 'SI-SDR (dB)'), ('cw', 'cw_rx CER (%)'), ('cw_in', 'cw_rx CER within the transmission (%)'),
                      ('deep', 'DeepCW CER (%)'), ('deep_in', 'DeepCW CER within the transmission (%)')):
        print(f'\n{name}')
        print(f"{'SNR in 500 Hz':>14}" + ''.join(f'{c[-18:]:>20}' for c in a.cond))
        for snr in SNRS:
            vals = [np.mean([r[key] for r in res[c] if r['snr'] == snr]) for c in a.cond]
            print(f'{snr:>14}' + ''.join(f'{(v if key == "sdr" else 100 * min(v, 1.0)):>20.1f}' for v in vals))


if __name__ == '__main__':
    main()

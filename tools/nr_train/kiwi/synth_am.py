"""synth_am.py OUTDIR NR_FILE [N] [SEED] — weak AM test clips made from accepted strong / medium clips.

Real weak AM that is still clearly speech is rare, and the automatic voice check cannot tell it from
noise or music. So: take the I/Q of an accepted clip, add the I/Q of a recorded noise session from a
different receiver, and demodulate the sum through the firmware chain (nr_file, AM, NR off) exactly
as the collector does. The noise is added before the detector, as on the air. The level is set so that
the voice check's snr falls in the weak tier (target 7.5 dB, accepted 6-9 dB).

Each clip keeps a clean reference: the accepted clip it was made from. Records in manifest.jsonl get
source 'synthetic', review 'pending', and a 'synthetic' field naming the clean clip, the noise and the
carrier-to-noise ratio in the 12 kHz I/Q bandwidth. One clip per station, strongest sources first.
"""
import json, os, random, subprocess, sys, wave
import numpy as np
from scipy.signal import resample_poly
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import voicecheck, voicerules

O, NRF = sys.argv[1], sys.argv[2]
N = int(sys.argv[3]) if len(sys.argv) > 3 else 8
rng = random.Random(int(sys.argv[4]) if len(sys.argv) > 4 else 1)
MAN = os.path.join(O, 'manifest.jsonl')
SYN = os.path.join(O, 'test', 'synth'); os.makedirs(SYN, exist_ok=True)
TARGET, LO, HI = 7.5, 6.0, 9.0

def read_iq(fn):
    w = wave.open(fn)
    x = np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, 2).astype(np.float64)
    return x[:, 0] + 1j * x[:, 1]

def demod(z, path):
    """As collect3.to_raw160 + the AM call: 12 kHz -> 160 kHz raw (L = Q, R = I), nr_file AM, NR off, fixed gain."""
    y = resample_poly(np.stack([z.real, z.imag], 1), 40, 3, axis=0)
    g = min(2500.0 / (np.sqrt((y ** 2).mean()) + 1e-9), 30000.0 / (np.abs(y).max() + 1e-9))
    raw = path[:-4] + '.raw'
    np.clip(y * g, -32767, 32767).astype('<i2')[:, ::-1].copy().tofile(raw)
    subprocess.run([NRF, raw, '0', path, 'off', '5', '3000'], check=True, capture_output=True,
                   env=dict(os.environ, RXAM='1', NOAGC='1'))
    os.remove(raw)
    w = wave.open(path)
    return np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(np.float64)[16000:]

def score(a):
    pcs = [voicecheck.speech_score(a[i:i + 96000], 16000) for i in range(0, len(a) - 96000 + 1, 96000)]
    return voicecheck.speech_score(a, 16000), sum(voicecheck.is_voice(p) for p in pcs), len(pcs)

rows = [json.loads(l) for l in open(MAN)]
done = {r['synthetic']['clean_test'] for r in rows if r.get('source') == 'synthetic'}
src = [r for r in rows if r['kind'] == 'am' and r.get('review') == 'accepted' and r.get('source') != 'synthetic'
       and r['tier'] in ('strong', 'medium') and r['test_file'] not in done]
src.sort(key=lambda r: -r['score']['snr'])
seen, pick = set(), []
for r in src:
    k = voicerules.station_key(r)
    if k not in seen: seen.add(k); pick.append(r)
pick = pick[:N]
noise = [r for r in rows if r['kind'] == 'noise' and r.get('result') == 'ok'
         and r.get('channels', []).count('noise') == 4 and os.path.exists(os.path.join(O, r['file']))]

new = []
for r in pick:
    x = read_iq(os.path.join(O, r['file'])); x = x - x.mean()
    nr = rng.choice([n for n in noise if n['rx_id'] != r['rx_id']])
    v = read_iq(os.path.join(O, nr['file'])); v = v - v.mean()
    v = np.tile(v, len(x) // len(v) + 1)[:len(x)]
    x /= np.sqrt(np.mean(np.abs(x) ** 2)); v /= np.sqrt(np.mean(np.abs(v) ** 2))
    out = os.path.join(SYN, os.path.basename(r['test_file'])[:-4] + '_weak.wav')
    lo, hi, best = -10.0, 40.0, None          # carrier-to-noise in dB; the voice snr rises with it
    for _ in range(9):
        cnr = (lo + hi) / 2
        sc, nv, npc = score(demod(x + v * 10 ** (-cnr / 20), out))
        if best is None or abs(sc['snr'] - TARGET) < abs(best[1]['snr'] - TARGET): best = (cnr, sc, nv, npc)
        if LO <= sc['snr'] < HI and abs(sc['snr'] - TARGET) < 0.5: break
        lo, hi = (cnr, hi) if sc['snr'] < TARGET else (lo, cnr)
    cnr, sc, nv, npc = best
    sc, nv, npc = score(demod(x + v * 10 ** (-cnr / 20), out))
    ok = LO <= sc['snr'] < HI
    rec = {k: r[k] for k in ('utc', 'kind', 'rx_id', 'rx_name', 'lat', 'lon', 'antenna', 'local_solar_h', 'khz', 'band', 'station')}
    rec.update(source='synthetic', score=sc, pieces_voice=f'{nv}/{npc}', test_file=os.path.relpath(out, O), tier=voicecheck.tier(sc),
               voice_ok=ok, review='pending' if ok else 'synthetic failed', key=r['key'] + '_syn', result='synthetic',
               synthetic=dict(clean_test=r['test_file'], clean_iq=r['file'], clean_tier=r['tier'], noise_iq=nr['file'],
                              noise_rx=nr['rx_name'], cnr_db=round(cnr, 1)))
    if not ok: os.remove(out); rec.pop('test_file')
    new.append(rec)
    print(f"{r['khz']:>8.1f} {str(r.get('station'))[:28]:28} {r['tier']:6} -> cnr {cnr:5.1f} dB snr {sc['snr']:4.1f} "
          f"swing {sc['swing']:4.1f} pieces {nv}/{npc} {'ok' if ok else 'FAILED'}")
with open(MAN, 'a') as f:
    for rec in new: f.write(json.dumps(rec) + '\n')
print(f"{sum(r['voice_ok'] for r in new)} of {len(new)} made")

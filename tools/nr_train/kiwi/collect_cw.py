"""collect_cw.py — on-air CW from public KiwiSDRs, for testing the CW noise reduction.

One session: a 15 s waterfall of a CW segment; up to 4 keyed narrow signals found in it; each recorded
40 s as I/Q (one connection). Each recording is received as the radio would with its default CW filter
(400-900 Hz, pitch 650 Hz), its SNR in 500 Hz measured, and decoded by the radio's two CW decoders
(host/cw_file: decoders/cw_rx and deepcw_rx).
  strong (SNR >= 15 dB) and the decoders agree: scored (DeepCW's text is the reference; cw_eval.py --real
                                                adds real noise to it at known SNRs)
  otherwise                                     kept to listen to (tiers medium 5-15 dB, weak < 5 dB)
Etiquette as collect3.py: owner allows API clients; >= 2 channels free at connect time; one channel; a
receiver is not used again within an hour; at most WORKERS receivers at once; identifies as "noise-survey".

usage: python3 -I collect_cw.py OUTDIR TOOLS_DIR KIWICLIENT_DIR CW_FILE KIWILIST_DIR [MAX_HOURS]
  KIWILIST_DIR holds (or receives) linkfanel.js, the receiver list from rx.linkfanel.net
"""
import json, os, random, re, subprocess, sys, threading, time, traceback, urllib.request, urllib.error, wave
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import numpy as np
from scipy.signal import resample_poly, firwin, lfilter

OUT, TOOLS, KC, CWF, LIST_DIR = sys.argv[1:6]
MAX_H = float(sys.argv[6]) if len(sys.argv) > 6 else 12

WORKERS = 6
GAP_S = 3600
NAME = 'noise-survey'
LIST_URL = 'http://rx.linkfanel.net/kiwisdr_com.js'
for d in ('iq', 'test', 'wf', 'tmp'):
    os.makedirs(os.path.join(OUT, d), exist_ok=True)
MAN = os.path.join(OUT, 'manifest.jsonl')
STATE = os.path.join(OUT, 'last_used.json')
PROG = os.path.join(OUT, 'progress.json')
lock = threading.Lock()
last_used = json.load(open(STATE)) if os.path.exists(STATE) else {}
# one collector per OUTDIR: two would each keep their own "used within the hour" and connection counts
import fcntl
_LOCKF = open(os.path.join(OUT, 'collector.lock'), 'w')
try:
    fcntl.flock(_LOCKF, fcntl.LOCK_EX | fcntl.LOCK_NB)
except OSError:
    sys.exit('another collector is running on ' + OUT)
active = set()
LAST_CLAIM = {}

# CW segments (kHz) and the waterfall that covers each (centre kHz, zoom 10 = 29 kHz, ~29 Hz a bin)
SEG = {'80m': (3505, 3565), '40m': (7002, 7037), '30m': (10101, 10129), '20m': (14002, 14060),
       '17m': (18069, 18094), '15m': (21002, 21065), '10m': (28002, 28065)}
WFC = {'80m': (3530, 10), '40m': (7020, 10), '30m': (10115, 10), '20m': (14030, 10),
       '17m': (18082, 10), '15m': (21030, 10), '10m': (28030, 10)}
FS_IQ, FS = 12000, 9600
PITCH, LO, HI = 650.0, 400.0, 900.0
REC_S = 40
PER_RX = 3                                    # scored clips from one receiver at most

T_SCORED, T_LISTEN = 60, 30                   # scored clips; clips to listen to in each of medium and weak
T_SCORED_RX = 30                              # ... from at least this many receivers

tally = dict(tier=Counter(), scored_rx=Counter(), sessions=Counter(), started=time.time())


def load_tally():
    if os.path.exists(MAN):
        for l in open(MAN):
            r = json.loads(l)
            if r.get('tier'):
                tally['tier'][r['tier']] += 1
                if r['tier'] == 'scored': tally['scored_rx'][r['rx_id']] += 1


def deficits():
    t = tally['tier']
    return dict(scored=t['scored'] < T_SCORED or len(tally['scored_rx']) < T_SCORED_RX,
                medium=t['medium'] < T_LISTEN, weak=t['weak'] < T_LISTEN)


def write_progress():
    p = dict(updated=datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'),
             hours_running=round((time.time() - tally['started']) / 3600, 2), tiers=dict(tally['tier']),
             scored_receivers=len(tally['scored_rx']), sessions=dict(tally['sessions']), deficits=deficits())
    json.dump(p, open(PROG, 'w'), indent=1)
    return p


# ---------------- receivers (as collect3.py) ----------------
RX = []
def refresh_list():
    global RX
    p = os.path.join(LIST_DIR, 'linkfanel.js')
    try:
        req = urllib.request.Request(LIST_URL, headers={'User-Agent': NAME})
        with urllib.request.urlopen(req, timeout=30) as h:
            data = h.read()
        if len(data) > 100000:
            open(p, 'wb').write(data)
    except Exception as e:
        say('list refresh failed', type(e).__name__)
    t = open(p, encoding='utf-8').read()
    t = re.sub(r',\s*([\]}])', r'\1', t[t.index('['):t.rindex(']') + 1])
    out = []
    for x in json.loads(t):
        try:
            lo, hi = map(int, x['bands'].split('-'))
            lat, lon = map(float, re.findall(r'-?\d+\.\d+', x['gps'])[:2])
            ov_rate = int(x.get('adc_ov') or 0) / max(1, int(x.get('uptime') or 1))
            ok = (x.get('status') == 'active' and x.get('offline') == 'no' and int(x.get('ext_api') or 0) >= 1
                  and x.get('ant_connected') == '1' and ov_rate < 1e-3 and float(x.get('freq_offset') or 0) == 0
                  and int(x['users_max']) >= 3)
        except Exception:
            continue
        m = re.match(r'https?://([^/:]+)(?::(\d+))?', x.get('url', ''))
        if ok and m:
            out.append(dict(id=x['id'], name=x['name'], host=m.group(1), port=int(m.group(2) or 8073),
                            lat=lat, lon=lon, lo=lo, hi=hi, antenna=x.get('antenna', '')))
    RX = out
    say(f'receiver list: {len(RX)} usable')


def local_h(r, utc):
    return (utc.hour + utc.minute / 60 + r['lon'] / 15) % 24


def claim(cands):
    now = time.time()
    with lock:
        if os.path.exists(STATE):                         # another tool may have used receivers: the latest use counts
            try:
                for k, t in json.load(open(STATE)).items(): last_used[k] = max(last_used.get(k, 0), t)
            except (OSError, ValueError): pass
        for r in cands:
            if r['id'] not in active and now - last_used.get(r['id'], 0) >= GAP_S:
                active.add(r['id']); last_used[r['id']] = now; LAST_CLAIM[threading.get_ident()] = r['id']
                json.dump(last_used, open(STATE, 'w'))
                return r
    return None


def release(r):
    with lock:
        active.discard(r['id'])


def live_ok(r):
    req = urllib.request.Request(f'http://{r["host"]}:{r["port"]}/status', headers={'User-Agent': NAME})
    with urllib.request.urlopen(req, timeout=8) as h:
        kv = dict(l.split('=', 1) for l in h.read().decode('utf-8', 'replace').splitlines() if '=' in l)
    free = int(kv.get('users_max', 0)) - int(kv.get('users', 99))
    return kv.get('offline') != 'yes' and kv.get('status') == 'active' and free >= 2


def say(*a):
    with lock:
        print(datetime.now().strftime('%H:%M:%S'), *a, flush=True)


def log(d):
    with lock:
        open(MAN, 'a').write(json.dumps(d) + '\n')


def session(r, mode, *a, timeout=400):
    p = subprocess.run([sys.executable, '-I', os.path.join(TOOLS, 'kiwi_session.py'), KC, mode, r['host'], str(r['port'])] + [str(x) for x in a],
                       cwd=TOOLS, capture_output=True, text=True, timeout=timeout)
    res = []
    for l in p.stdout.splitlines():
        if l.startswith('{'):
            try: res.append(json.loads(l))
            except Exception: pass
    for f in os.listdir(a[0]):
        if f.startswith('kiwi_noname') or '_raw' in f or '_wfraw' in f:
            try: os.remove(os.path.join(a[0], f))
            except Exception: pass
    return res


# ---------------- CW ----------------
def cw_signals(W, start_khz, stop_khz, lo_k, hi_k, max_n=4, min_db=10):
    """Narrow signals that key on and off: strongest first, at least 1 kHz apart. Returns [(khz, info)]."""
    T, B = W.shape
    rbw = (stop_khz - start_khz) / B
    nf = np.median(np.percentile(W, 20, axis=0))
    X = W.astype(np.float64) - nf
    X2 = np.maximum(X, np.roll(X, 1, axis=1))                  # a signal may straddle two bins
    found = []
    for j in np.argsort(-np.percentile(X2, 90, axis=0)):
        if len(found) >= max_n: break
        khz = start_khz + (j + 0.5) * rbw
        if not (lo_k <= khz <= hi_k) or any(abs(khz - f) < 1.0 for f, _ in found): continue
        x = X2[:, j]
        p90 = np.percentile(x, 90)
        if p90 < min_db: break
        on = x > p90 - 6
        frac = on.mean()
        swing = p90 - np.percentile(x, 10)
        k = max(3, int(round(0.25 / rbw)))                    # 250 Hz either side: the signal must be narrow
        side = np.c_[X[:, max(0, j - 2 * k):max(0, j - k)], X[:, j + k:j + 2 * k]]
        narrow = bool(side.size) and on.any() and np.percentile(side[on], 90) < p90 - 12
        if 0.1 < frac < 0.9 and swing > 8 and narrow:
            found.append((round(khz, 3), dict(p90_db=round(float(p90), 1), on=round(float(frac), 2))))
    return found


def receive(x):
    """Kiwi I/Q (12 kHz, carrier near 0 Hz) -> the radio's default CW audio at 9.6 kHz (pitch 650 Hz,
    400-900 Hz), and the carrier's offset found."""
    z = x[:, 0] + 1j * x[:, 1]
    n = 8192; seg = z[: len(z) // n * n].reshape(-1, n) * np.hanning(n)
    P = np.fft.fftshift((np.abs(np.fft.fft(seg, axis=1)) ** 2).mean(0)); f = np.fft.fftshift(np.fft.fftfreq(n, 1 / FS_IQ))
    m = np.abs(f) < 250
    f0 = float(f[m][np.argmax(P[m])])
    t = np.arange(len(z)) / FS_IQ
    zb = z * np.exp(-2j * np.pi * f0 * t)
    zb = lfilter(firwin(511, (HI - LO) / 2, fs=FS_IQ), 1, zb)             # complex filter, centred on the carrier
    a = np.real(zb * np.exp(2j * np.pi * PITCH * t))                     # carrier to the pitch
    return resample_poly(a, 4, 5)[FS // 10:], f0


def measure(a):
    """SNR in 500 Hz of the key-down tone, the share of time keyed, and the noise density."""
    n, h = 512, 192
    fr = a[: (len(a) - n) // h * h + n]
    idx = np.arange(n)[None, :] + h * np.arange((len(fr) - n) // h + 1)[:, None]
    S = np.abs(np.fft.rfft(fr[idx] * np.hanning(n), axis=1)) ** 2
    f = np.fft.rfftfreq(n, 1 / FS)
    tone = S[:, np.abs(f - PITCH) < 40].sum(1)
    nb = (f > LO + 20) & (f < HI - 20) & (np.abs(f - PITCH) > 90)
    dens = np.median(S[:, nb]) / np.median(np.diff(f))
    noise500 = dens * 500
    kd = np.percentile(tone, 95)
    on = (tone > 0.25 * kd).mean()
    return 10 * np.log10(kd / noise500 + 1e-12), float(on)


def lev(a, b):
    d = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        prev, d[0] = d[0], i
        for j, cb in enumerate(b, 1):
            prev, d[j] = d[j], min(d[j] + 1, d[j - 1] + 1, prev + (ca != cb))
    return d[len(b)]


def decode(a, path):
    u = resample_poly(a, 5, 3); u = u / (np.sqrt(np.mean(u ** 2)) + 1e-12) * 0.05
    np.clip(np.r_[u, np.zeros(4 * 16000)] * 32767, -32767, 32767).astype('<i2').tofile(path)
    out = subprocess.run([CWF, path, str(int(PITCH))], check=True, capture_output=True, text=True, timeout=120).stdout
    os.remove(path)
    g = lambda k: ' '.join(out.split(k, 1)[1].split('\n', 1)[0].split()) if k in out else ''
    return g('cw: '), g('deepcw: ')


def cw_clip(r, s, extra, utc, lh):
    w = wave.open(s['file']); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, 2).astype(np.float64)
    rec = dict(utc=utc.strftime('%Y-%m-%dT%H:%M:%SZ'), rx_id=r['id'], rx_name=r['name'], lat=r['lat'], lon=r['lon'],
               antenna=r['antenna'], local_solar_h=round(lh, 1), khz=s['khz'], gain=s['gain'], rms=s['rms'],
               clipped=s['clipped'], file=os.path.relpath(s['file'], OUT), **extra)
    if s['clipped'] > 20 or s['rms'] < 8:
        rec['result'] = 'poor level'; return rec
    a, f0 = receive(x)
    snr, on = measure(a)
    cw, deep = decode(a, os.path.join(OUT, 'tmp', os.path.basename(s['file'])[:-4] + '.s16'))
    agree = lev(deep, cw) / max(1, len(deep))
    rec.update(offset_hz=round(f0), snr500=round(snr, 1), keyed=round(on, 2), cw_text=cw, deep_text=deep, agree_cer=round(agree, 2))
    if not (0.15 < on < 0.6):                                  # noise alone gives ~0.7 (the station stopped)
        rec['result'] = 'not keyed CW'; return rec
    if len(deep) < 5:
        rec['result'] = 'no text'; return rec
    if snr >= 15 and len(deep) >= 20 and agree <= 0.3:
        with lock:
            if tally['scored_rx'][r['id']] >= PER_RX:
                rec['result'] = 'excluded: per-receiver cap'; return rec
            tier = 'scored'; tally['scored_rx'][r['id']] += 1
    elif snr >= 15:
        rec['result'] = 'strong, decoders disagree'; tier = 'medium'
    else:
        tier = 'medium' if snr >= 5 else 'weak'
    with lock:
        if tier != 'scored' and tally['tier'][tier] >= T_LISTEN:
            rec['result'] = f'{tier}: enough'; return rec
        tally['tier'][tier] += 1
    out = os.path.join(OUT, 'test', os.path.basename(s['file'])[:-4] + '_cw.wav')
    y = np.clip(a / (np.abs(a).max() + 1e-9) * 0.7 * 32767, -32767, 32767).astype('<i2')
    with wave.open(out, 'wb') as wo:
        wo.setnchannels(1); wo.setsampwidth(2); wo.setframerate(FS); wo.writeframes(y.tobytes())
    rec.update(tier=tier, test_file=os.path.relpath(out, OUT), review='pending')
    rec.setdefault('result', 'kept')
    return rec


def job_cw():
    utc = datetime.now(timezone.utc)
    cands = list(RX); random.shuffle(cands)
    r = claim(cands)
    if not r: return 'no receiver'
    try:
        lh = local_h(r, utc)
        if lh >= 21 or lh < 5: b = random.choice(['80m', '40m', '40m', '30m'])
        elif lh < 8 or lh >= 17: b = random.choice(['40m', '30m', '20m', '20m'])
        else: b = random.choice(['20m', '20m', '17m', '15m', '30m', '10m'])
        c, z = WFC[b]
        if not (r['lo'] <= (c - 20) * 1000 and (c + 20) * 1000 <= r['hi']): return 'band not covered'
        if not live_ok(r): return 'busy/offline'
        tag = f'{r["id"]}_{utc.strftime("%Y%m%dT%H%M%SZ")}_{b}'
        wf = session(r, 'wf', os.path.join(OUT, 'wf'), tag, c, z, 15, timeout=60)
        if not wf: return 'no waterfall'
        W = np.load(wf[0]['wf']).astype(np.float64)
        os.remove(wf[0]['wf'])
        found = cw_signals(W, wf[0]['start_khz'], wf[0]['stop_khz'], *SEG[b])
        if not found:
            return f'{b}: no CW | {r["name"][:40]}'
        res = session(r, 'snd', os.path.join(OUT, 'iq'), tag + '_c', 50, ','.join(f'{k}:{REC_S}' for k, _ in found), timeout=400)
        kept = []
        for s in res:
            khz, info = found[s['seg']]
            rec = cw_clip(r, s, dict(band=b, wf=info), utc, lh)
            log(rec); kept.append(rec.get('tier', '-'))
        return f'{b}: {len(found)} found, kept {" ".join(kept)} | {r["name"][:40]}'
    finally:
        release(r)


def run_job():
    try:
        msg = job_cw()
    except Exception as e:
        msg = f'error {type(e).__name__}: {str(e)[:80]}'
        with lock: traceback.print_exc(file=sys.stderr)
        if isinstance(e, (urllib.error.URLError, ConnectionError, TimeoutError, OSError)) and LAST_CLAIM.get(threading.get_ident()):
            with lock:                                        # unreachable: leave it alone for 6 hours
                last_used[LAST_CLAIM[threading.get_ident()]] = time.time() + 5 * 3600
                json.dump(last_used, open(STATE, 'w'))
    with lock: tally['sessions']['cw'] += 1
    say(f'cw {msg}')
    if msg == 'no receiver':
        time.sleep(60)
    return msg


if __name__ == '__main__':
    load_tally()
    refresh_list()
    last_refresh = time.time()
    say('start', json.dumps(write_progress()['deficits']))
    if os.environ.get('ONE'):
        run_job(); write_progress(); sys.exit(0)
    futs = []
    with ThreadPoolExecutor(WORKERS) as ex:
        while time.time() - tally['started'] < MAX_H * 3600:
            futs = [f for f in futs if not f.done()]
            if time.time() - last_refresh > 3600:
                refresh_list(); last_refresh = time.time()
            want = any(deficits().values())
            if not want and not futs:
                break
            if want and len(futs) < WORKERS:
                futs.append(ex.submit(run_job))
                time.sleep(3)
                continue
            time.sleep(5)
            with lock: write_progress()
        for f in futs: f.result()
    say('finished', json.dumps(write_progress()))

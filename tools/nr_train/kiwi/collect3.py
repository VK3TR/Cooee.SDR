"""collect3.py — parallel collection of HF noise and on-air voice from public KiwiSDRs, until the targets are met.

Session types (each one receiver, one channel, a few minutes at most):
  noise  4 x 40 s I/Q at random phone-segment frequencies on 2-3 bands suited to the receiver's local time,
         in one connection; each cut into 4 SSB channels by the firmware chain (host/iq_chan) and screened
  voice  15 s waterfall of a phone segment; up to 5 voice-like signals recorded 30 s each (one connection);
         each demodulated through the firmware chain (nr_file, NR off) and kept if the voice check passes
  am     15 s waterfall of a broadcast band; the 3 strongest carriers with programme recorded 30 s each
  spot   a DX Summit phone spot under 6 minutes old, recorded 30 s by the nearest usable receiver
Etiquette: owner allows API clients; >= 2 channels free at connect time; one channel; a receiver is not used
again within an hour; at most WORKERS receivers at once; identifies as "noise-survey".

usage: python3 -I collect3.py OUTDIR TOOLS_DIR KIWICLIENT_DIR EIBI.csv NR_FILE IQ_CHAN [MAX_HOURS]
"""
import json, math, os, random, re, subprocess, sys, threading, time, traceback, urllib.request, urllib.error, wave
from collections import Counter, defaultdict
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone, timedelta
import numpy as np
from scipy.signal import resample_poly

OUT, TOOLS, KC, EIBI, NRF, IQC = sys.argv[1:7]
MAX_H = float(sys.argv[7]) if len(sys.argv) > 7 else 12
sys.path.insert(0, TOOLS)
import wfdetect, voicecheck, voicerules

WORKERS = 6
GAP_S = 3600
NAME = 'noise-survey'
LIST_URL = 'http://rx.linkfanel.net/kiwisdr_com.js'
LIST_DIR = os.path.join(OUT, 'dl_kiwilist')   # downloaded receiver list stays with the data, not the code
for d in ('iq', 'bank', 'test', 'wf', 'tmp', 'dl_kiwilist'):
    os.makedirs(os.path.join(OUT, d), exist_ok=True)
MAN = os.path.join(OUT, 'manifest.jsonl')
BANKIDX = os.path.join(OUT, 'bank', 'index.tsv')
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

SEG = {'80m': (3600, 3790), '40m': (7060, 7195), '20m': (14150, 14340), '17m': (18120, 18165), '15m': (21200, 21440), '10m': (28300, 28600)}
WFC = {'80m': (3700, 7), '40m': (7130, 7), '20m': (14250, 7), '17m': (18140, 8), '15m': (21325, 7), '10m': (28450, 7)}
BC = {'49m': (6050, 7), '41m': (7325, 7), '31m': (9650, 6), '25m': (11850, 6), '19m': (15450, 6)}
BANDGRP = {'80m': '80m', '40m': '40m', '20m': '20m', '17m': 'high', '15m': 'high', '10m': 'high'}

# ---------------- targets ----------------
T_NOISE_H, T_NOISE_RX = 30.0, 150
T_NOISE_BIN_H = 2.0                      # each 3-hour local-time bin
T_NOISE_BAND_H = {'80m': 3.0, '40m': 6.0, '20m': 6.0, 'high': 4.0}
T_VOICE = {'ssb': (50, 10), 'am': (40, 8)}   # clips, and at least this many in each of strong / medium / weak

tally = dict(noise_s=0.0, noise_rx=set(), noise_bin=defaultdict(float), noise_band=defaultdict(float),
             voice={'ssb': Counter(), 'am': Counter()}, voice_keys={'ssb': set(), 'am': set()},
             orient=Counter(), sessions=Counter(), started=time.time(), cap=Counter())

def load_tally():
    if os.path.exists(BANKIDX):
        for l in open(BANKIDX):
            f = l.rstrip('\n').split('\t')
            if len(f) >= 9 and f[2] == 'noise':
                s = int(f[1]) / 9600
                tally['noise_s'] += s; tally['noise_rx'].add(f[3]); tally['noise_bin'][int(float(f[6]) // 3)] += s
                tally['noise_band'][BANDGRP.get(f[4], 'high')] += s
    if os.path.exists(MAN):
        for l in open(MAN):
            r = json.loads(l)
            if r.get('voice_ok'):
                k = r['kind'] if r['kind'] == 'am' else 'ssb'
                tally['voice'][k][r['tier']] += 1; tally['voice_keys'][k].add(r['key'])
                if r.get('source') != 'synthetic': tally['cap'][cap_key(r)] += 1

def cap_key(r):
    return ('ssb', r['rx_id']) if r['kind'] == 'ssb' else ('am', voicerules.station_key(r))

def deficits():
    d = {}
    d['noise'] = (tally['noise_s'] / 3600 < T_NOISE_H or len(tally['noise_rx']) < T_NOISE_RX
                  or any(tally['noise_bin'][b] / 3600 < T_NOISE_BIN_H for b in range(8))
                  or any(tally['noise_band'][g] / 3600 < h for g, h in T_NOISE_BAND_H.items()))
    for k, (n, per) in T_VOICE.items():
        c = tally['voice'][k]
        d[k] = sum(c.values()) < n or any(c[t] < per for t in ('strong', 'medium', 'weak'))
    return d

def write_progress():
    c = tally
    p = dict(updated=datetime.now(timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ'), hours_running=round((time.time() - c['started']) / 3600, 2),
             noise_hours=round(c['noise_s'] / 3600, 2), noise_receivers=len(c['noise_rx']),
             noise_bin_hours={f'{b*3:02d}-{b*3+3:02d}h': round(c['noise_bin'][b] / 3600, 2) for b in range(8)},
             noise_band_hours={g: round(c['noise_band'][g] / 3600, 2) for g in T_NOISE_BAND_H},
             ssb_voice=dict(c['voice']['ssb']), am_voice=dict(c['voice']['am']), orientation=dict(c['orient']),
             sessions=dict(c['sessions']), deficits=deficits())
    json.dump(p, open(PROG, 'w'), indent=1)
    return p

# ---------------- receivers ----------------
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
            ov_rate = int(x.get('adc_ov') or 0) / max(1, int(x.get('uptime') or 1))   # adc_ov counts overloads since boot
            ok = (x.get('status') == 'active' and x.get('offline') == 'no' and int(x.get('ext_api') or 0) >= 1
                  and x.get('ant_connected') == '1' and ov_rate < 1e-3 and float(x.get('freq_offset') or 0) == 0
                  and int(x['users_max']) >= 3)                         # free channels are checked live before connecting
        except Exception:
            continue
        m = re.match(r'https?://([^/:]+)(?::(\d+))?', x.get('url', ''))
        if ok and m:
            out.append(dict(id=x['id'], name=x['name'], host=m.group(1), port=int(m.group(2) or 8073),
                            lat=lat, lon=lon, lo=lo, hi=hi, grid=x.get('grid', ''), antenna=x.get('antenna', '')))
    RX = out
    say(f'receiver list: {len(RX)} usable')

def local_h(r, utc=None):
    utc = utc or datetime.now(timezone.utc)
    return (utc.hour + utc.minute / 60 + r['lon'] / 15) % 24

def claim(cands):
    """Atomically take the first receiver that is free (not active, not used within the hour)."""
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

# ---------------- sessions ----------------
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

def read_iq(fn):
    w = wave.open(fn)
    return np.frombuffer(w.readframes(w.getnframes()), '<i2').reshape(-1, 2).astype(np.float64)

def to_raw160(x, path, mirror=False):
    """Kiwi I/Q (L = I, R = Q) at 12 kHz -> firmware raw (L = Q, R = I) at 160 kHz; mirror=True keeps L = I (the mirror image)."""
    y = resample_poly(x, 40, 3, axis=0)
    g = min(2500.0 / (np.sqrt((y ** 2).mean()) + 1e-9), 30000.0 / (np.abs(y).max() + 1e-9))
    y = np.clip(y * g, -32767, 32767).astype('<i2')
    (y if mirror else y[:, ::-1]).copy().tofile(path)

def classify_channel(x):
    """As tools/nr_train/chan_stats.py: noise / busy / carrier."""
    fr = x[: len(x) // 800 * 800].reshape(-1, 800)
    e = 10 * np.log10((fr ** 2).mean(1) + 1e-20)
    p10, p90 = np.percentile(e, [10, 90])
    n = 4096; seg = x[: len(x) // n * n].reshape(-1, n) * np.hanning(n)
    S = (np.abs(np.fft.rfft(seg, axis=1)) ** 2).mean(0)
    b = slice(int(300 / 16000 * n), int(2700 / 16000 * n))
    ton = 10 * np.log10(S[b].max() / np.median(S[b]))
    return 'carrier' if ton > 15 else 'noise' if p90 - p10 < 4.5 else 'busy'

def lh_band(lh):
    if lh >= 22 or lh < 5: return ['80m', '40m', '40m', '20m']
    if lh < 8 or lh >= 17: return ['40m', '20m', '80m']
    return ['20m', '17m', '15m', '40m', '10m']

def job_noise():
    # prefer receivers in the local-time bins and bands that are short
    utc = datetime.now(timezone.utc)
    need_bin = sorted(range(8), key=lambda b: tally['noise_bin'][b])
    cands = list(RX); random.shuffle(cands)
    cands.sort(key=lambda r: (need_bin.index(int(local_h(r, utc) // 3)) // 3, r['id'] in tally['noise_rx']))
    r = claim(cands)
    if not r: return 'no receiver'
    try:
        lh = local_h(r, utc)
        bands = lh_band(lh)
        short = sorted(bands, key=lambda b: tally['noise_band'][BANDGRP[b]] / T_NOISE_BAND_H[BANDGRP[b]])
        pick = [short[0], short[0], short[1 % len(short)], random.choice(bands)]
        plan = []
        for b in pick:
            k = random.randint(*SEG[b])
            if r['lo'] <= k * 1000 <= r['hi']: plan.append((b, k))
        if not plan: return 'no band'
        if not live_ok(r): return 'busy/offline'
        tag = f'{r["id"]}_{utc.strftime("%Y%m%dT%H%M%SZ")}_noise'
        res = session(r, 'snd', os.path.join(OUT, 'iq'), tag, 50, ','.join(f'{k}:40' for b, k in plan), timeout=300)
        tmp = os.path.join(OUT, 'tmp', tag + '.raw'); chd = os.path.join(OUT, 'tmp', tag); os.makedirs(chd, exist_ok=True)
        got = 0
        for s in res:
            b = plan[s['seg']][0]
            rec = dict(utc=utc.strftime('%Y-%m-%dT%H:%M:%SZ'), kind='noise', rx_id=r['id'], rx_name=r['name'], lat=r['lat'], lon=r['lon'],
                       antenna=r['antenna'], local_solar_h=round(lh, 1), band=b, khz=s['khz'], gain=s['gain'], rms=s['rms'], peak=s['peak'],
                       clipped=s['clipped'], file=os.path.relpath(s['file'], OUT))
            if s['clipped'] > 20 or s['rms'] < 8:
                rec['result'] = 'poor level'; log(rec); continue
            to_raw160(read_iq(s['file']), tmp)
            kinds = []
            for off in (-4850, -2800, 150, 2150):
                subprocess.run([IQC, tmp, chd, str(off), str(off), '1', '2800'], check=True)
                x = np.fromfile(os.path.join(chd, f'ch_{off}.f32'), np.float32)[16000:].astype(np.float64)
                kind = classify_channel(x); kinds.append(kind)
                y = resample_poly(x, 3, 5); y /= np.sqrt(np.mean(y ** 2)) + 1e-12
                name = f'{os.path.basename(s["file"])[:-4]}_{off}.f16'
                y.astype(np.float16).tofile(os.path.join(OUT, 'bank', name))
                with lock:
                    open(BANKIDX, 'a').write(f'{name}\t{len(y)}\t{kind}\t{r["id"]}\t{b}\t{s["khz"]}\t{lh:.1f}\t{rec["utc"]}\t{r["lat"]},{r["lon"]}\n')
                    if kind == 'noise':
                        sec = len(y) / 9600
                        tally['noise_s'] += sec; tally['noise_rx'].add(r['id']); tally['noise_bin'][int(lh // 3)] += sec
                        tally['noise_band'][BANDGRP[b]] += sec
                os.remove(os.path.join(chd, f'ch_{off}.f32'))
            rec['channels'] = kinds; rec['result'] = 'ok'; log(rec); got += 1
        for p in (tmp,):
            if os.path.exists(p): os.remove(p)
        os.rmdir(chd)
        return f'{got}/{len(plan)} segments | {r["name"][:40]}'
    finally:
        release(r)

def refine_dial(x, sideband_side):
    """Edge of the speech band on the carrier side (Hz from centre); sideband_side +1 = energy above, -1 = below."""
    z = x[:, 0] + 1j * x[:, 1]
    n = 2048; seg = z[: len(z) // n * n].reshape(-1, n) * np.hanning(n)
    P = np.fft.fftshift((np.abs(np.fft.fft(seg, axis=1)) ** 2).mean(0)); f = np.fft.fftshift(np.fft.fftfreq(n, 1 / 12000))
    Pd = 10 * np.log10(np.convolve(P, np.ones(9) / 9, 'same') + 1e-20)
    floor = np.median(Pd)
    above = Pd > floor + 8
    if sideband_side > 0:
        idx = np.where(above & (f > -800) & (f < 1200))[0]
        return float(f[idx[0]] - 200) if len(idx) else 0.0
    idx = np.where(above & (f < 800) & (f > -1200))[0]
    return float(f[idx[-1]] + 200) if len(idx) else 0.0

def voice_clip(r, s, kind, extra, utc, lh):
    """Demodulate one recorded segment through the firmware chain and score it."""
    x = read_iq(s['file'])
    rec = dict(utc=utc.strftime('%Y-%m-%dT%H:%M:%SZ'), kind=kind, rx_id=r['id'], rx_name=r['name'], lat=r['lat'], lon=r['lon'],
               antenna=r['antenna'], local_solar_h=round(lh, 1), khz=s['khz'], gain=s['gain'], rms=s['rms'], peak=s['peak'],
               clipped=s['clipped'], file=os.path.relpath(s['file'], OUT), **extra)
    if s['clipped'] > 20 or s['rms'] < 8:
        rec['result'] = 'poor level'; rec['voice_ok'] = False; return rec
    tmp = s['file'][:-4] + '.raw'
    out = os.path.join(OUT, 'test', os.path.basename(s['file'])[:-4] + ('_am.wav' if kind == 'am' else '_ssb.wav'))
    if kind == 'am':
        to_raw160(x, tmp)
        subprocess.run([NRF, tmp, '0', out, 'off', '5', '3000'], check=True, capture_output=True, env=dict(os.environ, RXAM='1', NOAGC='1'))
    else:
        z = x[:, 0] + 1j * x[:, 1]
        ratio = voicecheck.side_ratio_db(z, 12000, 0.0)
        expect = 1 if extra.get('sideband') == 'USB' else -1
        side = (1 if ratio > 0 else -1) if abs(ratio) >= 3 else expect
        rec['side_ratio_db'] = round(ratio, 1)
        if abs(ratio) >= 3:
            with lock: tally['orient']['as expected' if side == expect else 'mirrored'] += 1
        dial = refine_dial(x, side)
        rec['dial_hz'] = round(dial)
        rec['sideband_used'] = 'USB' if side > 0 else 'LSB'
        if side > 0:
            to_raw160(x, tmp); off = dial
        else:
            to_raw160(x, tmp, mirror=True); off = -dial
        subprocess.run([NRF, tmp, str(int(off)), out, 'off', '5', '2800'], check=True, capture_output=True, env=dict(os.environ, NOAGC='1'))
    os.remove(tmp)
    w = wave.open(out); a = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(np.float64)[16000:]
    # score in 6 s pieces; the clip counts if most pieces hold voice
    pcs = [voicecheck.speech_score(a[i:i + 96000], 16000) for i in range(0, len(a) - 96000 + 1, 96000)]
    vo = [voicecheck.is_voice(p) for p in pcs]
    whole = voicecheck.speech_score(a, 16000)
    rec.update(score=whole, pieces_voice=f'{sum(vo)}/{len(vo)}', test_file=os.path.relpath(out, OUT))
    rec['voice_ok'] = len(vo) > 0 and sum(vo) >= max(2, (len(vo) + 1) // 2)
    rec['tier'] = voicecheck.tier(whole)
    rec['key'] = f'{r["id"]}_{round(float(s["khz"]))}'
    rec['result'] = 'voice' if rec['voice_ok'] else 'no voice'
    # cut-offs learned from the 25 Dec listening review (every clip below them was rejected)
    if rec['voice_ok'] and ((kind != 'am' and whole['ton'] < 4.5) or (kind == 'am' and whole['swing'] < 8.5)):
        rec['voice_ok'] = False; rec['result'] = 'below review threshold'
    if rec['voice_ok']:
        cap = voicerules.SSB_PER_RX if kind == 'ssb' else voicerules.AM_PER_STATION
        with lock:
            if tally['cap'][cap_key(rec)] >= cap:
                rec['voice_ok'] = False; rec['result'] = 'excluded: ' + ('per-receiver cap' if kind == 'ssb' else 'per-station cap')
            else:
                tally['cap'][cap_key(rec)] += 1
    if not rec['voice_ok']:
        os.remove(out); rec.pop('test_file')
    else:
        rec['review'] = 'pending'
        k = 'am' if kind == 'am' else 'ssb'
        with lock:
            tally['voice'][k][rec['tier']] += 1; tally['voice_keys'][k].add(rec['key'])
    return rec

def job_voice():
    utc = datetime.now(timezone.utc)
    cands = list(RX); random.shuffle(cands)
    r = claim(cands)
    if not r: return 'no receiver'
    try:
        lh = local_h(r, utc)
        if lh >= 21 or lh < 5: b = random.choice(['40m', '40m', '40m', '80m', '80m'])
        elif lh < 8 or lh >= 17: b = random.choice(['40m', '40m', '20m', '20m'])
        else: b = random.choice(['20m', '20m', '20m', '40m', '15m'])
        c, z = WFC[b]
        if not (r['lo'] <= (c - 150) * 1000 and (c + 150) * 1000 <= r['hi']): return 'band not covered'
        if not live_ok(r): return 'busy/offline'
        tag = f'{r["id"]}_{utc.strftime("%Y%m%dT%H%M%SZ")}_{b}'
        wf = session(r, 'wf', os.path.join(OUT, 'wf'), tag, c, z, 15, timeout=60)
        if not wf: return 'no waterfall'
        W = np.load(wf[0]['wf']).astype(np.float64)
        a0, a1 = wf[0]['start_khz'], wf[0]['stop_khz']
        sb = 'LSB' if c < 10000 else 'USB'
        lo_k, hi_k = SEG[b]
        found = [(d, sc) for d, sc in wfdetect.ssb_voice(W, a0, a1, sb, max_n=10) if lo_k <= d <= hi_k and not voicerules.digital(d)][:5]
        os.remove(wf[0]['wf'])
        if not found:
            return f'{b}: no voice candidates | {r["name"][:40]}'
        res = session(r, 'snd', os.path.join(OUT, 'iq'), tag + '_v', 50, ','.join(f'{d}:30' for d, sc in found), timeout=300)
        n = 0
        for s in res:
            d, sc = found[s['seg']]
            rec = voice_clip(r, s, 'ssb', dict(band=b, sideband=sb, wf_score=sc, source='waterfall'), utc, lh)
            log(rec); n += rec.get('voice_ok', False)
        return f'{b}: {n}/{len(found)} voice | {r["name"][:40]}'
    finally:
        release(r)

REGION = [(34, 72, -25, 45, {'Eu', 'WEu', 'EEu', 'NEu', 'SEu', 'CEu'}), (14, 75, -170, -50, {'NAm', 'ENA', 'WNA', 'CNA', 'Am', 'NAO'}),
          (5, 30, -120, -58, {'CAm', 'Car', 'LAm', 'Am', 'CUB'}), (-57, 14, -90, -30, {'SAm', 'LAm', 'Am', 'B'}),
          (-36, 37, -20, 52, {'Af', 'WAf', 'EAf', 'CAf', 'SAf', 'NAf'}), (12, 42, 34, 63, {'ME', 'IRN'}),
          (5, 37, 60, 98, {'SAs', 'NIn', 'SIn', 'AFG'}), (-11, 25, 90, 141, {'SEA', 'INS', 'PHL', 'FE'}),
          (18, 55, 98, 146, {'FE', 'CHN', 'KRE', 'J', 'TWN'}), (-50, -10, 110, 180, {'Oc', 'WOc', 'NOc', 'AUS'})]
EIBI_ROWS = []
for line in open(EIBI, encoding='latin1').read().splitlines()[1:]:
    f = line.split(';')
    try: EIBI_ROWS.append((float(f[0]), *map(int, f[1].split('-')), f[4], f[6], f[2]))
    except Exception: pass

def eibi_name(khz, utc):
    hm = utc.hour * 100 + utc.minute
    for k, a, b, st, tg, days in EIBI_ROWS:
        if abs(k - khz) < 0.6 and (a <= hm < b if a < b else hm >= a or hm < b):
            return f'{st} ({tg})'
    return ''

def job_am():
    utc = datetime.now(timezone.utc)
    cands = list(RX); random.shuffle(cands)
    r = claim(cands)
    if not r: return 'no receiver'
    try:
        lh = local_h(r, utc)
        bands = ['49m', '41m', '31m'] if (lh >= 17 or lh < 7) else ['31m', '25m', '19m', '41m']
        b = random.choice(bands); c, z = BC[b]
        span = 30000 / 2 ** z
        if not (r['lo'] <= (c - span / 2) * 1000 and (c + span / 2) * 1000 <= r['hi']): return 'band not covered'
        if not live_ok(r): return 'busy/offline'
        tag = f'{r["id"]}_{utc.strftime("%Y%m%dT%H%M%SZ")}_{b}'
        wf = session(r, 'wf', os.path.join(OUT, 'wf'), tag, c, z, 15, timeout=60)
        if not wf: return 'no waterfall'
        W = np.load(wf[0]['wf']).astype(np.float64); os.remove(wf[0]['wf'])
        found = [(k, sc) for k, sc in wfdetect.am_carriers(W, wf[0]['start_khz'], wf[0]['stop_khz'], max_n=6)
                 if not voicerules.jammer(eibi_name(k, utc))
                 and tally['cap'][('am', eibi_name(k, utc).split(' (')[0] or f'{k} kHz')] < voicerules.AM_PER_STATION][:3]
        if not found: return f'{b}: no carriers | {r["name"][:40]}'
        res = session(r, 'snd', os.path.join(OUT, 'iq'), tag + '_am', 50, ','.join(f'{k}:30' for k, sc in found), timeout=200)
        n = 0
        for s in res:
            k, sc = found[s['seg']]
            rec = voice_clip(r, s, 'am', dict(band=b, wf_score=sc, station=eibi_name(k, utc), source='waterfall'), utc, lh)
            log(rec); n += rec.get('voice_ok', False)
        return f'{b}: {n}/{len(found)} voice | {r["name"][:40]}'
    finally:
        release(r)

NOT_PHONE = re.compile(r'\b(ft8|ft4|cw|rtty|psk|digi|jt65|js8|olivia|sstv|fm)\b', re.I)
used_calls = set()
def dist_km(a, b, c, d):
    a, b, c, d = map(math.radians, (a, b, c, d))
    return 6371 * math.acos(max(-1, min(1, math.sin(a) * math.sin(c) + math.cos(a) * math.cos(c) * math.cos(b - d))))

def job_spot():
    utc = datetime.now(timezone.utc)
    req = urllib.request.Request('http://www.dxsummit.fi/api/v1/spots?limit=150', headers={'User-Agent': NAME})
    with urllib.request.urlopen(req, timeout=15) as h:
        S = json.load(h)
    ok = []
    for s in S:
        try:
            khz = float(s['frequency']); t = datetime.fromisoformat(s['time']).replace(tzinfo=timezone.utc)
        except Exception:
            continue
        b = next((x for x, (a, z) in SEG.items() if a <= khz <= z), None)
        if b and not voicerules.digital(khz) and utc - t < timedelta(minutes=6) and not NOT_PHONE.search(s.get('info') or '') and s['dx_call'] not in used_calls \
                and s.get('de_latitude') is not None:
            ok.append((s, b, khz))
    random.shuffle(ok)
    for s, b, khz in ok:
        la, lo = float(s['de_latitude']), -float(s['de_longitude'])        # DX Summit longitudes are west-positive
        near = sorted([r for r in RX if r['lo'] <= khz * 1000 <= r['hi'] and dist_km(la, lo, r['lat'], r['lon']) < 2000],
                      key=lambda r: dist_km(la, lo, r['lat'], r['lon']))[:3]
        r = claim(near)
        if not r: continue
        try:
            used_calls.add(s['dx_call'])
            if not live_ok(r): continue
            lh = local_h(r, utc); sb = 'LSB' if khz < 10000 else 'USB'
            tag = f'{r["id"]}_{utc.strftime("%Y%m%dT%H%M%SZ")}_spot'
            res = session(r, 'snd', os.path.join(OUT, 'iq'), tag, 50, f'{khz}:30', timeout=120)
            for x in res:
                rec = voice_clip(r, x, 'ssb', dict(band=b, sideband=sb, source='spot', dx_call=s['dx_call'], spotter=s['de_call'],
                                                   spot_time=s['time'], spot_info=s.get('info')), utc, lh)
                log(rec)
                return f'spot {s["dx_call"]} {khz}: {rec["result"]} | {r["name"][:40]}'
            return f'spot {s["dx_call"]}: no recording'
        finally:
            release(r)
    return 'no usable spot'

JOBS = {'noise': job_noise, 'voice': job_voice, 'am': job_am, 'spot': job_spot}
def run_job(kind):
    try:
        msg = JOBS[kind]()
    except Exception as e:
        msg = f'error {type(e).__name__}: {str(e)[:80]}'
        with lock: traceback.print_exc(file=sys.stderr)
        if isinstance(e, (urllib.error.URLError, ConnectionError, TimeoutError, OSError)) and LAST_CLAIM.get(threading.get_ident()):
            with lock:                                        # unreachable: leave it alone for 6 hours
                last_used[LAST_CLAIM[threading.get_ident()]] = time.time() + 5 * 3600
                json.dump(last_used, open(STATE, 'w'))
    with lock: tally['sessions'][kind] += 1
    say(f'{kind:5s} {msg}')
    if msg in ('no receiver', 'no usable spot'):
        time.sleep(60)
    return msg

def choose():
    d = deficits()
    opts = []
    if d['noise']: opts += ['noise'] * 3
    if d['ssb']: opts += ['voice'] * 3 + ['spot']
    if d['am']: opts += ['am'] * 2
    return random.choice(opts) if opts else None

# ---------------- main ----------------
load_tally()
refresh_list()
last_refresh = time.time()
say('start', json.dumps(write_progress()['deficits']))
if os.environ.get('ONE'):
    run_job(os.environ['ONE']); write_progress(); sys.exit(0)
futs = []
with ThreadPoolExecutor(WORKERS) as ex:
    while time.time() - tally['started'] < MAX_H * 3600:
        futs = [f for f in futs if not f.done()]
        if time.time() - last_refresh > 3600:
            refresh_list(); last_refresh = time.time()
        kind = choose()
        if kind is None and not futs:
            break
        if kind and len(futs) < WORKERS:
            futs.append(ex.submit(run_job, kind))
            time.sleep(3)                                    # stagger connections
            continue
        time.sleep(5)
        with lock: write_progress()
    for f in futs: f.result()
p = write_progress()
say('finished', json.dumps(p))

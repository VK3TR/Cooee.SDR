"""CW training and test examples: Morse keyed through a simulated CW channel, plus real noise.

example_cw(b, rng, n) returns (noisy, target, meta) at 9.6 kHz; b is a sim.Banks (only its
noise bank is used). The target is the CW after the receiver's filter: the net removes noise,
not fading, drift or the other CW signals in the passband.

- Text: callsigns, QSO words and numbers, or random 5-letter groups.
- Keying: 10-45 WPM (sometimes Farnsworth spacing); machine-perfect or hand-sent (dash
  ratio 2.6-3.6, timing jitter); keying edges 1-8 ms (raised cosine).
- Tone: pitch 400-900 Hz, a slow drift, sometimes chirp on key-down; flat (Rician) fading.
- Other CW: 30 % of examples have one or two more CW signals in the passband (kept in
  the target).
- Receiver: the CW filter, 150-1000 Hz wide, centred within 40 Hz of the pitch.
- Noise: one or two real channels from the bank, at an SNR of -10 to +20 dB in 500 Hz
  (key-down carrier power against the noise in 500 Hz); 5 % of examples are noise only.
- Level: random, -30 to +10 dB.
"""
import numpy as np
import sim

FS = sim.FS
MORSE = {
    'A': '.-', 'B': '-...', 'C': '-.-.', 'D': '-..', 'E': '.', 'F': '..-.', 'G': '--.', 'H': '....',
    'I': '..', 'J': '.---', 'K': '-.-', 'L': '.-..', 'M': '--', 'N': '-.', 'O': '---', 'P': '.--.',
    'Q': '--.-', 'R': '.-.', 'S': '...', 'T': '-', 'U': '..-', 'V': '...-', 'W': '.--', 'X': '-..-',
    'Y': '-.--', 'Z': '--..', '0': '-----', '1': '.----', '2': '..---', '3': '...--', '4': '....-',
    '5': '.....', '6': '-....', '7': '--...', '8': '---..', '9': '----.', '/': '-..-.', '?': '..--..',
    '=': '-...-', '.': '.-.-.-', ',': '--..--'}
WORDS = ('CQ DE K TU 73 5NN 599 RST UR NAME QTH WX RIG ANT HR ES FB GM GA GE OM R BK QRZ QSL '
         'TEST AGN PSE TNX FER CALL DX = ?').split()
LET, DIG = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ', '0123456789'


def callsign(rng):
    p = ''.join(rng.choice(list(LET), rng.integers(1, 3)))
    if rng.random() < 0.3: p = p[0] + rng.choice(list(DIG))
    return p + rng.choice(list(DIG)) + ''.join(rng.choice(list(LET), rng.integers(1, 4)))


def text(rng, nwords=40):
    if rng.random() < 0.15:                                   # random 5-letter groups (code practice)
        return ' '.join(''.join(rng.choice(list(LET + DIG), 5)) for _ in range(nwords))
    out = []
    for _ in range(nwords):
        r = rng.random()
        out.append(callsign(rng) if r < 0.3 else str(rng.integers(1, 1000)) if r < 0.4 else rng.choice(WORDS))
    return ' '.join(out)


def keying(rng, txt, wpm, fs, hand, farns=1.0):
    """key-down intervals (start, stop) in samples, and the end of the last element"""
    u = 1.2 / wpm * fs
    ratio = rng.uniform(2.6, 3.6) if hand else 3.0
    jit = rng.uniform(0.03, 0.15) if hand else 0.0
    weight = rng.uniform(-0.1, 0.15) if hand else 0.0         # heavy / light keying: marks longer
    t, iv = 0.0, []
    j = lambda: max(0.3, 1 + rng.normal(0, jit))
    for w in txt.split():
        for ch in w:
            for e in MORSE.get(ch, ''):
                L = u * (1 if e == '.' else ratio) * j() + weight * u
                iv.append((t, t + L)); t += L + u * j() - weight * u
            t += 2 * u * farns * j()
        t += 4 * u * farns * j()
    end = iv[-1][1] if iv else 0.0
    return iv, end


def tone(rng, n, iv, pitch, fs, start):
    """one keyed CW signal starting at sample start; amplitude 1 while key-down"""
    key = np.zeros(n)
    for a, b in iv:
        a, b = max(0, int(start + a)), int(start + b)
        if a < n and b > 0: key[a:min(b, n)] = 1.0
    rise = rng.choice([1e-3, rng.uniform(2e-3, 8e-3)], p=[0.1, 0.9])
    k = max(1, int(rise * fs)); w = np.hanning(2 * k + 1)[: k + 1]; w = np.concatenate([w, w[::-1]]); w /= w.sum()
    env = np.convolve(key, w, 'same')
    t = np.arange(n) / fs
    f = pitch + rng.normal(0, 4) * t / t[-1]                   # slow drift, a few Hz
    if rng.random() < 0.05:                                    # chirp on key-down
        dk = np.diff(np.concatenate([[0], key])) > 0
        since = np.full(n, 1e9)
        last = -1e9
        for i in np.flatnonzero(dk): since[i:] = (np.arange(i, n) - i) / fs
        f = f + rng.uniform(5, 30) * np.exp(-since / 0.02)
    ph = 2 * np.pi * np.cumsum(f) / fs + rng.uniform(0, 6.3)
    return env * np.sin(ph)


def example_cw(b, rng, n, snr500=None, qrm=None, train=False):
    """train: a piece of a longer transmission (it may start or end mid-text), no 4 s tail"""
    meta = {}
    nseg = n / FS
    s = np.zeros(n)
    pitch = rng.uniform(400, 900)
    talk = rng.random() > 0.05
    if talk:
        wpm = rng.uniform(10, 45); hand = rng.random() < 0.5
        farns = rng.uniform(1.3, 2.5) if (wpm < 18 and rng.random() < 0.3) else 1.0
        start = rng.uniform(-3.0, 1.0 if rng.random() < 0.8 else nseg - 0.5) * FS if train else rng.uniform(0.3, 1.5) * FS
        txt = text(rng, 15 if train else 40)
        iv, end = keying(rng, txt, wpm, FS, hand, farns)
        words = txt.split()
        while words and not train and start + end > n - 4.0 * FS:            # leave 4 s at the end (DeepCW commits its window)
            words = words[:-1]; txt = ' '.join(words); iv, end = keying(rng, txt, wpm, FS, hand, farns)
        s = tone(rng, n, iv, pitch, FS, start)
        if rng.random() < 0.4:                                 # QSB
            K = rng.uniform(0, 4); r = sim.slow(rng, n, rng.uniform(0.05, 1.0))
            s = s * np.abs((np.sqrt(K) + r) / np.sqrt(K + 1))
        meta.update(text=txt, wpm=round(wpm, 1), hand=bool(hand), pitch=round(pitch, 1))
    bw = rng.uniform(150, 1000)
    c = pitch + rng.uniform(-40, 40)
    lo, hi = max(100.0, c - bw / 2), c + bw / 2
    # other CW signals in the passband (kept in the target)
    if (qrm if qrm is not None else rng.random() < 0.3) and talk:
        for _ in range(rng.integers(1, 3)):
            off = rng.choice([-1, 1]) * rng.uniform(60, max(80, bw / 2))
            p2 = pitch + off
            if not (lo + 20 < p2 < hi - 20): continue
            t2 = text(rng); iv2, _ = keying(rng, t2, rng.uniform(10, 40), FS, rng.random() < 0.5)
            s = s + tone(rng, n, iv2, p2, FS, rng.uniform(0, 3) * FS) * 10 ** (rng.uniform(-15, 6) / 20)
        meta['qrm'] = True
    s = sim.band(s.astype(np.float32), lo, hi, 100.0)
    v = b.noise(rng, n).astype(np.float64)
    if rng.random() < 0.3: v = v + b.noise(rng, n) * rng.uniform(0.3, 1.0)
    vb = sim.band(v.astype(np.float32), lo, hi, 100.0)
    pn500 = float(np.mean(vb.astype(np.float64) ** 2)) / (hi - lo) * 500.0 + 1e-20
    snr = rng.uniform(-10, 20) if snr500 is None else snr500
    if talk:
        A = 0.1
        vb = vb * np.sqrt(A * A / 2 / pn500 / 10 ** (snr / 10))  # key-down carrier A^2/2 against the noise in 500 Hz
        s = s * A
    else:
        vb = vb * 0.05 / np.sqrt(np.mean(vb ** 2) + 1e-20)
    gain = 10 ** (rng.uniform(-30, 10) / 20)
    meta.update(snr500=round(float(snr), 1), lo=round(lo), hi=round(hi))
    return ((s + vb) * gain).astype(np.float32), (s * gain).astype(np.float32), meta

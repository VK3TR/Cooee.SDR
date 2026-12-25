"""Training examples: clean speech through a simulated SSB path, plus real noise recorded
from the radio (prep.py banks). Returns (noisy, target) float32 at 9.6 kHz; the target is
the speech after the channel (the net removes noise, not fading or mistuning).

With a complex noise bank (kiwi/prep_iq.py), a share AM_FRAC of the examples go through an
AM path instead: carrier plus modulation, fading, complex noise before the detector, and the
radio's envelope detector and carrier tracker (dsp/rx_chain.c), so the noise is two-sided and
as wide as the AM filter, and weak signals show the detector's threshold effect."""
import zlib
import numpy as np
from scipy.signal import hilbert

FS = 9600
AM_FRAC = 0.2


def held_out(name):
    """validation noise: whole receivers (KiwiSDR id, or the recording for the radio's own), about 1 in 20"""
    f = name.split('/')
    g = f[-1].split('_')[0] if f[0] in ('kiwi3', 'iq') else f[0]
    return zlib.crc32(g.encode()) % 20 == 0


class Banks:
    def __init__(self, speech_paths, noise_path, split='train', noise_iq=None):
        self.sp = [np.memmap(p, np.int16, 'r') for p in speech_paths]
        self.nz = np.memmap(noise_path, np.float16, 'r')
        self.idx = [l.split('\t') for l in open(noise_path + '.idx').read().splitlines()]
        # validation: the last 5 % of each speech bank, and whole receivers (about 1 in 20) of noise
        self.split = split
        self.idx = [(int(a), int(b), k) for a, b, k, f in self.idx if held_out(f) == (split == 'val')]
        self.iq = np.memmap(noise_iq, np.float16, 'r') if noise_iq else None
        if noise_iq:
            self.iqidx = [l.split('\t') for l in open(noise_iq + '.idx').read().splitlines()]
            self.iqidx = [(int(a), int(b)) for a, b, _, f in self.iqidx if held_out(f) == (split == 'val')]

    def speech(self, rng, n):
        s = self.sp[rng.integers(len(self.sp))]
        L = len(s); cut = int(L * 0.95)
        lo, hi = (0, cut - n) if self.split == 'train' else (cut, L - n)
        o = rng.integers(lo, hi)
        return s[o:o + n].astype(np.float32) / 32768.0

    def noise(self, rng, n):
        a, L, _ = self.idx[rng.integers(len(self.idx))]
        o = a + rng.integers(0, max(1, L - n))
        return self.nz[o:o + n].astype(np.float32)

    def iq_noise(self, rng, n):
        """complex noise, unit power, from the I/Q bank (interleaved re, im)"""
        a, L = self.iqidx[rng.integers(len(self.iqidx))]
        o = a + rng.integers(0, max(1, L - n))
        v = self.iq[2 * o:2 * (o + n)].astype(np.float64)
        return v[0::2] + 1j * v[1::2]


def band(x, lo, hi, edge=80.0):
    X = np.fft.rfft(x); f = np.fft.rfftfreq(len(x), 1 / FS)
    g = np.clip((f - lo) / edge + 0.5, 0, 1) * np.clip((hi - f) / edge + 0.5, 0, 1)
    g = np.sin(g * np.pi / 2) ** 2
    return np.fft.irfft(X * g, len(x)).astype(np.float32)


def slow(rng, n, fd):
    """complex Gaussian process low-passed to about fd Hz, unit mean power"""
    m = max(4, int(n / FS * fd * 4) + 4)
    c = rng.normal(size=m) + 1j * rng.normal(size=m)
    t = np.linspace(0, m - 3, n)
    r = np.interp(t, np.arange(m), c.real) + 1j * np.interp(t, np.arange(m), c.imag)
    return r / np.sqrt(np.mean(np.abs(r) ** 2))


def speech_track(rng, b, n):
    """speech with natural pauses: 1-3 pieces separated by silences"""
    out = np.zeros(n, np.float32); p = int(rng.uniform(0, 0.6) * FS)
    while p < n:
        L = int(rng.uniform(0.8, 3.0) * FS)
        seg = b.speech(rng, L)
        out[p:p + L] = seg[:max(0, min(L, n - p))]
        p += L + int(rng.choice([0, rng.uniform(0.1, 1.2)]) * FS)
    return out


def active_power(s):
    fr = s[: len(s) // 480 * 480].reshape(-1, 480)
    e = (fr ** 2).mean(1)
    if e.max() <= 0: return 0.0
    return float(e[e > e.max() * 1e-3].mean())


def cband(z, hi, edge=500.0):
    """complex low-pass to +-hi (the AM channel filter; 500 Hz transition as in rx_chain)"""
    Z = np.fft.fft(z); f = np.abs(np.fft.fftfreq(len(z), 1 / FS))
    g = np.sin(np.clip((hi - f) / edge + 0.5, 0, 1) * np.pi / 2) ** 2
    return np.fft.ifft(Z * g)


def am_detect(y, hi, lo):
    """the radio's AM demodulator: channel filter, envelope, ~1.3 Hz carrier tracker, low cut"""
    from scipy.signal import lfilter
    e = np.abs(cband(y, hi))
    al = 1.0 / (0.125 * FS)                                       # rx_chain: 0.0005 per sample at 16 kHz
    dc = lfilter([al], [1, al - 1], e, zi=[(1 - al) * e[:4800].mean()])[0]
    a = (e - dc).astype(np.float32)
    return band(a, lo, 5000.0, 60) if lo > 20 else a


def example_am(b, rng, n):
    talk = rng.random() > 0.07
    s = speech_track(rng, b, n) if talk else np.zeros(n, np.float32)
    ref = active_power(s)
    # transmitter: speech processing, audio bandwidth, modulation depth (overmodulation clips)
    if rng.random() < 0.7:
        g = rng.uniform(1.5, 8); pk = np.abs(s).max() + 1e-9
        s = np.tanh(g * s / pk) / np.tanh(g) * pk
    s = band(s, rng.uniform(50, 300), rng.uniform(2500, 4500))
    pk = np.abs(s).max()
    z = (np.maximum(1 + rng.uniform(0.3, 1.0) * s / pk, 0) if pk > 0 else np.ones(n)).astype(np.complex128)
    # fading: flat (Rician), and selective (two-path), which turns carrier against sidebands
    if rng.random() < 0.5:
        K = rng.uniform(0, 4); r = slow(rng, n, rng.uniform(0.05, 1.0))
        z = z * (np.sqrt(K) + r) / np.sqrt(K + 1)
    if rng.random() < 0.3:
        d = int(rng.uniform(0.3e-3, 3e-3) * FS) + 1
        ph = np.exp(1j * np.cumsum(rng.normal(0, 2 * np.pi * rng.uniform(0.05, 1) / FS, n)))
        z = z + rng.uniform(0.3, 1.0) * np.roll(z, d) * ph
    # receiver filter: 3 kHz amateur to 6 kHz broadcast, but the network sees no more than 4.2 kHz
    hi = rng.uniform(2500, 4200); lo = 100.0 if rng.random() < 0.5 else 0.0
    # noise: real complex channels (one or two), before the detector, at a carrier-to-noise ratio in the filter
    v = b.iq_noise(rng, n)
    if rng.random() < 0.3: v = v + b.iq_noise(rng, n) * rng.uniform(0.3, 1.0)
    v = v / np.sqrt(np.mean(np.abs(v) ** 2)) * np.sqrt(10 ** (-rng.uniform(7, 42) / 10) * FS / (2 * hi))
    if rng.random() < 0.25:                                       # heterodynes from other carriers
        t = np.arange(n) / FS
        for _ in range(rng.integers(1, 3)):
            f0 = rng.uniform(-hi, hi); dr = rng.normal(0, 5)
            v = v + 10 ** (rng.uniform(-35, -10) / 20) * np.exp(2j * np.pi * (f0 * t + 0.5 * dr * t * t / (n / FS)) + 1j * rng.uniform(0, 6.3))
    x, st = am_detect(z + v, hi, lo), am_detect(z, hi, lo)
    k = np.sqrt(ref / active_power(st)) if talk and active_power(st) > 0 else 0.05 / (np.sqrt(np.mean(x ** 2)) + 1e-12)
    gain = 10 ** (rng.uniform(-30, 10) / 20) * k
    if not talk: st = np.zeros(n)
    return (x * gain).astype(np.float32), (st * gain).astype(np.float32)


def example(b, rng, n):
    if b.iq is not None and rng.random() < AM_FRAC:
        return example_am(b, rng, n)
    s = speech_track(rng, b, n) if rng.random() > 0.07 else np.zeros(n, np.float32)
    # transmitter: mic EQ tilt and speech processing
    if rng.random() < 0.5:
        g = rng.uniform(1.5, 6); pk = np.abs(s).max() + 1e-9
        s = np.tanh(g * s / pk) / np.tanh(g) * pk
    s = band(s, rng.uniform(100, 400), rng.uniform(2300, 3100))
    # mistuning
    if rng.random() < 0.7:
        a = hilbert(s); df = rng.normal(0, 60)
        s = np.real(a * np.exp(2j * np.pi * df * np.arange(n) / FS)).astype(np.float32)
    # fading: flat (Rician) and selective (two-path)
    if rng.random() < 0.5:
        K = rng.uniform(0, 4); r = slow(rng, n, rng.uniform(0.05, 1.0))
        env = np.abs((np.sqrt(K) + r) / np.sqrt(K + 1))
        s = s * env.astype(np.float32)
    if rng.random() < 0.3:
        a = hilbert(s); d = int(rng.uniform(0.3e-3, 3e-3) * FS) + 1
        ph = np.exp(1j * np.cumsum(rng.normal(0, 2 * np.pi * rng.uniform(0.05, 1) / FS, n)))
        s = np.real(a + rng.uniform(0.3, 1.0) * np.roll(a, d) * ph).astype(np.float32)
    s = band(s, 100, 2800, 60)                                    # the receiver's filter
    # noise: real recorded channels, sometimes two, plus heterodynes / CW interference
    v = b.noise(rng, n)
    if rng.random() < 0.3: v = v + b.noise(rng, n) * rng.uniform(0.3, 1.0)
    if rng.random() < 0.25:
        t = np.arange(n) / FS
        for _ in range(rng.integers(1, 4)):
            f0 = rng.uniform(200, 2800); dr = rng.normal(0, 10)
            tone = np.sin(2 * np.pi * (f0 * t + 0.5 * dr * t * t / (n / FS)) + rng.uniform(0, 6.3))
            if rng.random() < 0.4:                                # keyed (CW-like)
                key = (slow(rng, n, rng.uniform(2, 8)).real > 0).astype(np.float32)
                tone = band(tone * key, 100, 3000, 200)
            v = v + tone * 10 ** (rng.uniform(-15, 5) / 20) * np.sqrt(2)
    pv = float(np.mean(v ** 2)) + 1e-12
    ps = active_power(s)
    if ps > 0:
        snr = rng.uniform(-5, 25)
        v = v * np.sqrt(ps / pv / 10 ** (snr / 10))
    else:
        v = v * 0.05 / np.sqrt(pv)
    gain = 10 ** (rng.uniform(-30, 10) / 20)
    x = (s + v) * gain
    return x.astype(np.float32), (s * gain).astype(np.float32)

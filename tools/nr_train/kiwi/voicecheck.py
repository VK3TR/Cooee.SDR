"""voicecheck.py — is there speech in this audio? Plus a quick SSB demodulator for 12 kHz Kiwi I/Q."""
import numpy as np

def ssb_demod(z, fs, sideband, dial_hz=0.0, lo=200, hi=2900):
    """z: complex baseband (I + jQ). Returns real audio of the sideband above (USB) or below (LSB) dial_hz."""
    n = len(z)
    Z = np.fft.fft(z)
    f = np.fft.fftfreq(n, 1 / fs) - dial_hz
    m = ((f >= lo) & (f <= hi)) if sideband == 'USB' else ((f <= -lo) & (f >= -hi))
    y = np.fft.ifft(Z * m)
    t = np.arange(n) / fs
    y = y * np.exp(-2j * np.pi * dial_hz * t)
    return np.real(y) if sideband == 'USB' else np.real(np.conj(y))

def side_ratio_db(z, fs, dial_hz=0.0):
    """Energy 0.3-2.7 kHz above the dial over the same band below it (dB)."""
    Z = np.abs(np.fft.fft(z)) ** 2
    f = np.fft.fftfreq(len(z), 1 / fs) - dial_hz
    u = Z[(f > 300) & (f < 2700)].mean(); l = Z[(f < -300) & (f > -2700)].mean()
    return float(10 * np.log10(u / l))

def speech_score(x, fs):
    """Frame energy (300-2800 Hz) swing, and the share of the envelope's modulation at syllable rate (2-8 Hz)."""
    hop = int(fs * 0.02); n = 2 * hop
    x = x[: (len(x) - n) // hop * hop + n]
    idx = np.arange(0, len(x) - n + 1, hop)
    fr = np.stack([x[i:i + n] for i in idx]) * np.hanning(n)
    S = np.abs(np.fft.rfft(fr, axis=1)) ** 2
    fb = np.fft.rfftfreq(n, 1 / fs)
    e = S[:, (fb > 300) & (fb < 2800)].sum(1) + 1e-20
    edb = 10 * np.log10(e)
    swing = float(np.percentile(edb, 90) - np.percentile(edb, 15))
    env = np.sqrt(e); env = env - env.mean()
    M = np.abs(np.fft.rfft(env * np.hanning(len(env)))) ** 2
    fm = np.fft.rfftfreq(len(env), 0.02)
    mod = float(M[(fm >= 2) & (fm <= 8)].sum() / (M[(fm >= 0.5) & (fm <= 20)].sum() + 1e-30))
    # tonality: a steady carrier or a data tone
    P = S.mean(0); b = (fb > 300) & (fb < 2800)
    ton = float(10 * np.log10(P[b].max() / np.median(P[b])))
    # SNR estimate: loud frames (top 30 %) over quiet frames (bottom 20 %)
    snr = float(10 * np.log10(np.percentile(e, 85) / np.percentile(e, 10)))
    return dict(swing=round(swing, 1), mod=round(mod, 3), ton=round(ton, 1), snr=round(snr, 1))

def is_voice(sc):
    # calibrated on the radio's own on-air speech vs KiwiSDR noise, carrier and switching-interference channels:
    # speech swings (6-22 dB) and has spectral structure (4-15 dB); noise has neither, interference has no structure
    return sc['swing'] >= 5.5 and 3 <= sc['ton'] < 16

def tier(sc):
    return 'strong' if sc['snr'] >= 15 else 'medium' if sc['snr'] >= 9 else 'weak'

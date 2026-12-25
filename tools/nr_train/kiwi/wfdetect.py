"""wfdetect.py — find SSB voice signals and AM broadcast carriers in a KiwiSDR waterfall (rows of dBm)."""
import numpy as np

def _floor(W):
    return np.median(np.percentile(W, 20, axis=0))

def ssb_voice(W, start_khz, stop_khz, sideband, max_n=3, min_snr=6):
    """Windows 2.4 kHz wide whose power is bursty (speech), spread across the window (not a carrier),
    and not on all the time (not data). Returns [(dial_khz, score dict)], strongest first."""
    T, B = W.shape
    rbw = (stop_khz - start_khz) / B
    k = max(3, int(round(2.4 / rbw)))
    nf = _floor(W)
    L = 10 ** (W / 10)
    cs = np.cumsum(np.c_[np.zeros(T), L], axis=1)
    win = (cs[:, k:] - cs[:, :-k]) / k                       # T x (B-k+1) mean power per window
    wdb = 10 * np.log10(win + 1e-30) - nf
    found = []
    taken = np.zeros(B, bool)
    for j in np.argsort(-np.median(wdb, axis=0)):
        if len(found) >= max_n:
            break
        if taken[max(0, j - k):j + 2 * k].any():
            continue
        x = wdb[:, j]
        active = x > min_snr
        frac = active.mean()
        if frac < 0.15:
            continue
        p90 = np.percentile(x, 90)
        swing = p90 - np.percentile(x, 15)
        seg = W[active][:, j:j + k] if active.any() else W[:, j:j + k]
        prof = np.median(seg, axis=0)
        occ = (prof > prof.max() - 10).mean()                  # share of the window within 10 dB of its peak
        ok = p90 > min_snr + 3 and swing > 6 and frac < 0.97 and occ > 0.4
        if not ok:
            continue
        lo_khz = start_khz + j * rbw
        hi_khz = lo_khz + k * rbw
        dial = hi_khz + 0.2 if sideband == 'LSB' else lo_khz - 0.2
        found.append((round(dial, 2), dict(snr_p90=round(float(p90), 1), swing=round(float(swing), 1), active=round(float(frac), 2), occ=round(float(occ), 2))))
        taken[j:j + k] = True
    return found

def am_carriers(W, start_khz, stop_khz, max_n=3, min_car=20):
    """Carriers on the 5 kHz broadcast grid (+-0.6 kHz), well above the floor, with programme sidebands."""
    T, B = W.shape
    rbw = (stop_khz - start_khz) / B
    nf = _floor(W)
    med = np.median(W, axis=0) - nf
    f = start_khz + (np.arange(B) + 0.5) * rbw
    out = []
    for khz in range(int(np.ceil(start_khz / 5) * 5), int(stop_khz), 5):
        i = np.where(np.abs(f - khz) <= max(0.6, rbw))[0]
        if not len(i):
            continue
        c = i[np.argmax(med[i])]
        car = med[c]
        side = np.r_[np.arange(c - int(4 / rbw), c - int(1 / rbw)), np.arange(c + int(1 / rbw) + 1, c + int(4 / rbw) + 1)]
        side = side[(side >= 0) & (side < B)]
        if car < min_car or not len(side):
            continue
        sd = W[:, side].mean(axis=1) - nf
        if np.median(sd) < 6 or np.percentile(sd, 90) - np.percentile(sd, 10) < 3:
            continue
        out.append((khz, dict(carrier_db=round(float(car), 1), side_db=round(float(np.median(sd)), 1))))
    out.sort(key=lambda x: -x[1]['carrier_db'])
    return out[:max_n]

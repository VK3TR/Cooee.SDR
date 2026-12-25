"""voicerules.py — test-set rules applied on top of the voice check (shared by collect3.py and the clean-up)."""
DIGI = [(3565, 3600), (7038, 7050), (7068, 7082), (14068, 14100), (18095, 18110), (21068, 21100), (28068, 28100)]
SSB_PER_RX, AM_PER_STATION = 3, 6

def digital(khz):
    return any(a <= float(khz) <= b for a, b in DIGI)

def jammer(station):
    s = (station or '').lower()
    return any(w in s for w in ('firedrake', 'jammer', 'jamming'))

def station_key(r):
    return (r.get('station') or '').split(' (')[0] or f"{round(float(r['khz']))} kHz"

def quality(r):
    a, b = map(int, r.get('pieces_voice', '0/1').split('/'))
    return (a / max(1, b), r['score']['snr'])

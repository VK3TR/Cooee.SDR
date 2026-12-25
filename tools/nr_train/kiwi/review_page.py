# Build a local HTML review page: spectrogram + player for every voice clip.
import json, sys, os, wave, html
import numpy as np
import matplotlib; matplotlib.use('Agg')
import matplotlib.pyplot as plt
O = sys.argv[1]; R = os.path.join(O, 'review2' if sys.argv[2:] == ['pending'] else 'review'); os.makedirs(R, exist_ok=True)
rows = [json.loads(l) for l in open(os.path.join(O, 'manifest.jsonl'))]
v = [r for r in rows if r.get('voice_ok')]
if len(sys.argv) > 2 and sys.argv[2] == 'pending': v = [r for r in v if r.get('review') == 'pending']
order = {'strong': 0, 'medium': 1, 'weak': 2}
v.sort(key=lambda r: (r['kind'], order[r['tier']], -r['score']['snr']))
cards = {'ssb': [], 'am': []}
for n, r in enumerate(v):
    p = os.path.join(O, r['test_file'])
    with wave.open(p) as w:
        fs = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(float)
    png = os.path.basename(p)[:-4] + '.png'
    fig, ax = plt.subplots(figsize=(6, 1.8), dpi=80)
    from matplotlib import mlab
    P, f, t = mlab.specgram(x, NFFT=512, Fs=fs, noverlap=384)
    D = 10*np.log10(P[f <= 4000] + 1e-9)
    ax.imshow(D, origin='lower', aspect='auto', cmap='magma', extent=(t[0], t[-1], 0, 4000),
              vmin=np.percentile(D, 30), vmax=np.percentile(D, 99.7))
    ax.set_ylim(0, 4000); ax.set_yticks([0, 1000, 2000, 3000, 4000]); ax.set_yticklabels(['0', '1', '2', '3', '4 kHz'], fontsize=7)
    ax.tick_params(labelsize=7); fig.tight_layout(pad=0.2); fig.savefig(os.path.join(R, png)); plt.close(fig)
    s = r['score']
    where = r['rx_name'].split(',')[-2:] if ',' in r['rx_name'] else [r['rx_name']]
    label = f"{r['khz']:.1f} kHz {r['band']} · {html.escape(r.get('station') or '')}"
    meta = f"{r['tier']} · snr {s['snr']:.0f} dB · swing {s['swing']:.0f} · pieces {r['pieces_voice']} · {html.escape(','.join(where).strip())} · {r['utc'][11:16]} UTC"
    cards[r['kind']].append(f"<div class=c><label><input type=checkbox data-k='{os.path.basename(p)}'> reject</label> <b>{label}</b><br><small>{meta}</small><br><img src='{png}'><br><audio controls preload=none src='../{r['test_file']}'></audio></div>")
page = ["<!DOCTYPE html><meta charset=utf-8><title>Kiwi voice clips review</title><style>body{font:14px system-ui;margin:1em;background:#f7f7f5}.c{display:inline-block;vertical-align:top;margin:6px;padding:8px;background:#fff;border:1px solid #ddd;border-radius:6px;width:490px}img{width:480px}audio{width:480px}h2{margin-top:1.5em}</style>",
        "<h1>Kiwi voice clips: review</h1><p>Tick <i>reject</i> on any clip that is not speech, then copy the list at the bottom. Sorted by tier, strongest first.</p>"]
for k, name in (('ssb', 'SSB'), ('am', 'AM')):
    page.append(f"<h2>{name} ({len(cards[k])})</h2>" + ''.join(cards[k]))
page.append("<h2>Rejected</h2><textarea id=out rows=6 cols=90 readonly></textarea><script>document.addEventListener('change',()=>{out.value=[...document.querySelectorAll('input:checked')].map(e=>e.dataset.k).join('\\n')})</script>")
open(os.path.join(R, 'index.html'), 'w').write('\n'.join(page))
print(len(v), os.path.join(R, 'index.html'))

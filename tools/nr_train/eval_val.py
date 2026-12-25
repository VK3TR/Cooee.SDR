"""Score models on several validation sets, speech examples only (mean SI-SDR, and the gain over the input).

  eval_val.py RUNS_DIR --speech A.i16 --noise noise.f16 --noise_iq noise_iq.f16 [--old OLD_VAL.npz] MODEL.pt [...]

Sets (made once in RUNS_DIR with fixed seeds, like train.py's val.npz):
  val_ssb.npz  SSB path only, noise from the whole bank
  val_am.npz   AM path only
  val.npz      the mix train.py validates on (made by train.py)
  --old        any earlier set, e.g. the first runs/val.npz (the radio's own 7 recordings)
"""
import argparse, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np, torch
import sim, model as M
from train import evaluate, SEG


def make(path, kind, seed, sp, nz, iq, n=256):
    if not os.path.exists(path):
        rng = np.random.default_rng(seed); b = sim.Banks(sp, nz, 'val', iq)
        xs, ss = [], []
        for _ in range(n):
            if kind == 'am':
                x, s = sim.example_am(b, rng, SEG)
            else:
                b.iq, keep = None, b.iq                  # the SSB path only
                x, s = sim.example(b, rng, SEG); b.iq = keep
            xs.append(x); ss.append(s)
        np.savez(path, x=np.stack(xs), s=np.stack(ss))
    d = np.load(path)
    return torch.from_numpy(d['x']), torch.from_numpy(d['s'])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('runs'); ap.add_argument('models', nargs='+')
    ap.add_argument('--speech', nargs='+', required=True); ap.add_argument('--noise', required=True)
    ap.add_argument('--noise_iq', required=True); ap.add_argument('--old', default=None)
    a = ap.parse_args()
    sets = {'ssb': make(os.path.join(a.runs, 'val_ssb.npz'), 'ssb', 2001, a.speech, a.noise, a.noise_iq),
            'am': make(os.path.join(a.runs, 'val_am.npz'), 'am', 2002, a.speech, a.noise, a.noise_iq)}
    if os.path.exists(os.path.join(a.runs, 'val.npz')):
        d = np.load(os.path.join(a.runs, 'val.npz')); sets['mixed'] = (torch.from_numpy(d['x']), torch.from_numpy(d['s']))
    if a.old:
        d = np.load(a.old); sets['old'] = (torch.from_numpy(d['x']), torch.from_numpy(d['s']))
    print(f"{'model':40}" + ''.join(f'{k:>18}' for k in sets))
    for m in a.models:
        ck = torch.load(m, map_location='cuda', weights_only=False)
        net = M.Net(**ck['cfg']).cuda(); net.load_state_dict(ck['state'])
        row = []
        for k, (vx, vs) in sets.items():
            v, v0 = evaluate(net, vx, vs, 'cuda'); row.append(f'{v:6.2f} (+{v - v0:5.2f})')
        print(f'{m[-40:]:40}' + ''.join(f'{r:>18}' for r in row))


if __name__ == '__main__':
    main()

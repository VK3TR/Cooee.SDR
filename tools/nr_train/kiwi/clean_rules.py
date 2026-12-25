"""clean_rules.py OUTDIR — apply voicerules to an existing manifest (idempotent); excluded clips are marked and their audio removed."""
import sys, json, os
from collections import defaultdict, Counter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import voicerules as vr
O = sys.argv[1]
R = [json.loads(l) for l in open(O + '/manifest.jsonl')]
def exclude(r, why):
    r['voice_ok'] = False; r['result'] = 'excluded: ' + why
    if r.get('test_file') and os.path.exists(os.path.join(O, r['test_file'])): os.remove(os.path.join(O, r['test_file']))
    r.pop('test_file', None)
for r in R:
    if r.get('voice_ok') and r['kind'] == 'ssb' and vr.digital(r['khz']): exclude(r, 'digital segment')
    if r.get('voice_ok') and r['kind'] == 'am' and vr.jammer(r.get('station')): exclude(r, 'jammer')
g = defaultdict(list)
for r in R:
    if r.get('voice_ok') and r.get('source') != 'synthetic':   # synthetic clips copy an accepted clip; not capped
        g[('ssb', r['rx_id']) if r['kind'] == 'ssb' else ('am', vr.station_key(r))].append(r)
for (k, key), rs in g.items():
    cap = vr.SSB_PER_RX if k == 'ssb' else vr.AM_PER_STATION
    for r in sorted(rs, key=vr.quality, reverse=True)[cap:]:
        exclude(r, 'per-receiver cap' if k == 'ssb' else 'per-station cap')
open(O + '/manifest.jsonl', 'w').write(''.join(json.dumps(r) + '\n' for r in R))
V = [r for r in R if r.get('voice_ok')]
for k in ('ssb', 'am'):
    print(k, len([r for r in V if r['kind'] == k]), dict(Counter(r['tier'] for r in V if r['kind'] == k)))

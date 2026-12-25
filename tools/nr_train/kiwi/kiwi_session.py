"""kiwi_session.py — one connection to one KiwiSDR, built on kiwiclient's own classes.

  snd: python3 -I kiwi_session.py KC snd HOST PORT OUTDIR PREFIX GAIN0 KHZ:SECS[,KHZ:SECS...]
       I/Q at 12 kHz, AGC off. After each retune: 0.6 s settle, then 1.2 s level checks that step the
       fixed gain (20 dB) until nothing clips and the rms is clear of the 16-bit floor; then SECS recorded.
       Each segment -> OUTDIR/PREFIX_<i>.wav; one JSON line per segment on stdout.
  wf:  python3 -I kiwi_session.py KC wf HOST PORT OUTDIR PREFIX CENTER_KHZ ZOOM SECS
       raw waterfall rows (dBm) -> OUTDIR/PREFIX_wf.npy, plus a JSON line with start/stop kHz.
Identifies as "noise-survey"; one connection retry, one busy retry.
"""
import atexit, importlib.util, json, os, sys, time, wave
import numpy as np

MY = sys.argv[1:]
KC, MODE = MY[0], MY[1]
sys.path.insert(0, KC)
spec = importlib.util.spec_from_file_location('kiwirecorder', os.path.join(KC, 'kiwirecorder.py'))
kr = importlib.util.module_from_spec(spec)
sys.argv = ['kiwirecorder.py']                       # module-level code sees a neutral argv
spec.loader.exec_module(kr)
FS = 12000
COMMON = ['-u', 'noise-survey', '-q', '--connect-retries', '1', '--busy-retries', '1', '--busy-timeout', '5', '-k', '10']

def out(d):
    print(json.dumps(d), flush=True)

def run_snd(host, port, outdir, prefix, gain0, plan):
    segs = [(float(a), float(b)) for a, b in (p.split(':') for p in plan.split(','))]
    st = dict(i=0, phase='settle', buf=[], n=0, gain=int(gain0), tries=0)
    def start_settle(self):
        st.update(phase='settle', buf=[], n=0)
    def my_write(self, s, *a):
        if st['i'] >= len(segs):
            self._stop = True; return
        st['buf'].append(np.array(s, dtype=np.int16)); st['n'] += len(s) // 2
        if st['phase'] == 'settle' and st['n'] >= 0.6 * FS:
            st.update(phase='probe', buf=[], n=0)
        elif st['phase'] == 'probe' and st['n'] >= 1.2 * FS:
            x = np.concatenate(st['buf']).astype(float)
            rms, pk = np.sqrt((x ** 2).mean()), np.abs(x).max()
            st['tries'] += 1
            if st['tries'] <= 4 and pk >= 32000 and st['gain'] > 10:
                st['gain'] = max(10, st['gain'] - 20)
            elif st['tries'] <= 4 and rms < 40 and st['gain'] < 100:
                st['gain'] = min(100, st['gain'] + (20 if rms > 8 else 40))
            else:
                st.update(phase='rec', buf=[], n=0); return
            self.set_agc(on=False, gain=st['gain']); start_settle(self)
        elif st['phase'] == 'rec' and st['n'] >= segs[st['i']][1] * FS:
            x = np.concatenate(st['buf'])[: int(segs[st['i']][1] * FS) * 2]
            fn = os.path.join(outdir, f'{prefix}_{st["i"]}.wav')
            with wave.open(fn, 'wb') as w:
                w.setnchannels(2); w.setsampwidth(2); w.setframerate(FS); w.writeframes(x.astype('<i2').tobytes())
            xf = x.astype(float)
            out(dict(seg=st['i'], khz=segs[st['i']][0], secs=segs[st['i']][1], gain=st['gain'], file=fn,
                     rms=round(float(np.sqrt((xf ** 2).mean())), 1), peak=int(np.abs(xf).max()), clipped=int((np.abs(xf) >= 32000).sum())))
            st['i'] += 1; st['tries'] = 0
            if st['i'] >= len(segs):
                self._stop = True; return
            self.set_freq(segs[st['i']][0]); start_settle(self)
    kr.KiwiSoundRecorder._write_samples = my_write
    total = sum(b for a, b in segs) + 9 * len(segs) + 10
    sys.argv = ['kiwirecorder.py', '-s', host, '-p', str(port), '-f', str(segs[0][0]), '-m', 'iq', '-g', str(gain0),
                '--tlimit', str(int(total)), '-d', outdir, '--fn', prefix + '_raw'] + COMMON
    kr.main()

def run_wf(host, port, outdir, prefix, center, zoom, secs):
    rows = []
    def my_wf(self, seq, samples):
        rows.append(np.frombuffer(bytes(samples), np.uint8) if not isinstance(samples, np.ndarray) else samples.astype(np.uint8))
    kr.KiwiWaterfallRecorder._process_waterfall_samples = my_wf
    span = 30000 / 2 ** int(zoom)
    def save():
        if rows:
            n = min(len(r) for r in rows)
            W = np.stack([r[:n] for r in rows]).astype(np.int16) - 255          # dBm
            np.save(os.path.join(outdir, prefix + '_wf.npy'), W)
            out(dict(wf=os.path.join(outdir, prefix + '_wf.npy'), rows=len(rows), bins=n,
                     start_khz=float(center) - span / 2, stop_khz=float(center) + span / 2))
    atexit.register(save)
    sys.argv = ['kiwirecorder.py', '-s', host, '-p', str(port), '-f', str(center), '-z', str(zoom), '--wf', '--speed', '4',
                '--tlimit', str(secs), '-d', outdir, '--fn', prefix + '_wfraw'] + COMMON
    kr.main()

if MODE == 'snd':
    run_snd(*MY[2:8])
elif MODE == 'wf':
    run_wf(*MY[2:9])

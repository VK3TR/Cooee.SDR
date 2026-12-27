# tools/latprobe.py — FreeRTOS port, phase 0 baseline (docs/FREERTOS-PORT.md).
# Main-loop latency probe: sends "flashinfo" (served by the main loop) every PERIOD s and
# times each reply ("chip: DEV_ID"). Also captures FT8 "-- N decodes in M ms" lines.
# usage: latprobe.py <seconds> [period]
import sys, time, glob, os, termios, select, re
port = [p for p in glob.glob('/dev/serial/by-id/*Cooee_SDR*-if00')][0]
fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
a = termios.tcgetattr(fd); a[0]=a[1]=a[3]=0; a[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
termios.tcsetattr(fd, termios.TCSANOW, a)
dur = float(sys.argv[1]); period = float(sys.argv[2]) if len(sys.argv) > 2 else 0.2
t_end = time.time() + dur
buf = ''; pending = None; lats = []; decs = []; nextsend = time.time() + 1.0
time.sleep(0.3)
while time.time() < t_end:
    now = time.time()
    if pending is None and now >= nextsend:
        os.write(fd, b'flashinfo\r'); pending = now
    r,_,_ = select.select([fd],[],[],0.005)
    if r:
        buf += os.read(fd, 8192).decode(errors='replace')
        while '\n' in buf:
            line, buf = buf.split('\n', 1)
            if 'chip: DEV_ID' in line and pending is not None:
                lats.append((pending, time.time() - pending)); pending = None; nextsend = time.time() + period
            m = re.search(r'-- (\d+) decodes in (\d+) ms(?: \((\d+) passes\))?', line)
            if m: decs.append((int(m.group(1)), int(m.group(2))) + ((int(m.group(3)),) if m.group(3) else ()))
            m = re.search(r'WSPR: (\d+) decodes in (\d+) ms', line)
            if m: decs.append(('wspr', int(m.group(2))))
    if pending is not None and time.time() - pending > 5:
        lats.append((pending, 5.0)); pending = None; nextsend = time.time() + period
L = sorted(x[1] * 1000 for x in lats)
if L:
    pct = lambda p: L[min(len(L) - 1, int(p * len(L)))]
    print(f'probes {len(L)}: median {pct(0.5):.0f} ms, p90 {pct(0.9):.0f}, p99 {pct(0.99):.0f}, max {L[-1]:.0f} ms')
    print('over 200 ms:', sum(1 for x in L if x > 200), ' over 1000 ms:', sum(1 for x in L if x > 1000))
print('decodes:', decs)

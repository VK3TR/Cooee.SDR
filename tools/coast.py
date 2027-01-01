#!/usr/bin/env python3
"""coast.py: the coastline file for the AIS chart's land (ui/coast.h), and loading it.

  python3 tools/coast.py build ne_10m_land.zip coast.bin
  python3 tools/coast.py load coast.bin [PORT]

build: reads a polygon shapefile (the .shp, or the Natural Earth .zip that holds it), for
example Natural Earth 1:10m land (public domain):
  https://naciscdn.org/naturalearth/10m/physical/ne_10m_land.zip
and writes the file in the radio's format: every ring, simplified to within 200 m, points at
1/1000 degree (~111 m), each point after the first as zigzag varint steps. ne_10m_land:
331 000 points, ~0.85 MB (flash bank 2 holds 1 MB).

load: sends it to the radio's console port (the Cooee SDR "-if00" port; give PORT, e.g.
/dev/ttyACM0 or COM5, if it is not found) with "coast load N", one 4096-byte block at a
time, each after the radio's "coast: ok". The radio writes it to flash bank 2 and checks
it: 89 s for the 843 KB world file on the owner's radio (2027-01-01). Close other programs that use the port first. Needs pyserial.

No third-party code; GPLv3 (Cooee SDR).
"""
import glob
import io
import math
import struct
import sys
import time
import zipfile
import zlib

UNITS = 1000           # per degree (~111 m): Natural Earth 1:10m is good to ~1 km
TOL_M = 200            # lines simplified to within 200 m (Douglas-Peucker): ne_10m_land fits 1 MB
HDR, IDX, BLOCK = 64, 16, 4096


def read_shp(path):
    """polygon rings [(lon, lat), ...] from a .shp (shape type 5), or the first .shp in a .zip"""
    if path.lower().endswith('.zip'):
        with zipfile.ZipFile(path) as z:
            name = next(n for n in z.namelist() if n.lower().endswith('.shp'))
            data = z.read(name)
    else:
        with open(path, 'rb') as f:
            data = f.read()
    if struct.unpack('>i', data[:4])[0] != 9994:
        sys.exit('%s: not a shapefile' % path)
    rings, i = [], 100
    while i + 8 <= len(data):
        _, clen = struct.unpack('>ii', data[i:i + 8])
        rec = data[i + 8:i + 8 + 2 * clen]
        i += 8 + 2 * clen
        if len(rec) < 44 or struct.unpack('<i', rec[:4])[0] != 5:
            continue
        nparts, npts = struct.unpack('<ii', rec[36:44])
        parts = list(struct.unpack('<%di' % nparts, rec[44:44 + 4 * nparts])) + [npts]
        xy = struct.unpack('<%dd' % (2 * npts), rec[44 + 4 * nparts:44 + 4 * nparts + 16 * npts])
        for k in range(nparts):
            rings.append([(xy[2 * j], xy[2 * j + 1]) for j in range(parts[k], parts[k + 1])])
    return rings


def simplify(pts, tol_m):
    """Douglas-Peucker on a closed ring (lon scaled by cos lat), split at the point farthest
    from the first"""
    n = len(pts)
    if n < 5:
        return pts
    cl = math.cos(math.radians(sum(p[1] for p in pts) / n))
    tol = tol_m / 111195.0
    keep = [False] * n
    keep[0] = keep[-1] = True
    f = max(range(n), key=lambda i: ((pts[i][0] - pts[0][0]) * cl) ** 2 + (pts[i][1] - pts[0][1]) ** 2)
    keep[f] = True
    todo = [(0, f), (f, n - 1)]
    while todo:
        a, b = todo.pop()
        if b <= a + 1:
            continue
        ax, ay, bx, by = pts[a][0] * cl, pts[a][1], pts[b][0] * cl, pts[b][1]
        dx, dy = bx - ax, by - ay
        ln = math.hypot(dx, dy)
        best, bi = -1.0, -1
        for i in range(a + 1, b):
            px, py = pts[i][0] * cl, pts[i][1]
            d = abs(dx * (ay - py) - dy * (ax - px)) / ln if ln > 0 else math.hypot(px - ax, py - ay)
            if d > best:
                best, bi = d, i
        if best > tol:
            keep[bi] = True
            todo += [(a, bi), (bi, b)]
    return [p for p, k in zip(pts, keep) if k]


def varint(v, out):
    u = (v << 1) ^ (v >> 31) if v >= 0 else ((-v) << 1) - 1      # zigzag
    while True:
        b = u & 0x7f
        u >>= 7
        out.append(b | (0x80 if u else 0))
        if not u:
            return


def build(src, dst, source_text):
    rings = []
    for r in read_shp(src):
        q = []
        for lon, lat in simplify(r, TOL_M):
            p = (int(round(lon * UNITS)), int(round(lat * UNITS)))
            if not q or p != q[-1]:
                q.append(p)
        if len(q) >= 4:
            if q[0] != q[-1]:
                q.append(q[0])
            rings.append(q)
    idx, pts = bytearray(), bytearray()
    base = HDR + IDX * len(rings)
    npts = 0
    for q in rings:
        lons = [p[0] for p in q]
        lats = [p[1] for p in q]
        box = (math.floor(min(lats) / (UNITS / 100)), math.ceil(max(lats) / (UNITS / 100)),
               math.floor(min(lons) / (UNITS / 100)), math.ceil(max(lons) / (UNITS / 100)))
        box = [max(-18000, min(18000, v)) for v in box]
        idx += struct.pack('<hhhhII', box[0], box[1], box[2], box[3], base + len(pts), len(q))
        pts += struct.pack('<ii', q[0][0], q[0][1])
        for a, b in zip(q, q[1:]):
            varint(b[0] - a[0], pts)
            varint(b[1] - a[1], pts)
        npts += len(q)
    body = bytes(idx + pts)
    total = HDR + len(body)
    if total > 0x100000:
        sys.exit('%d bytes: more than flash bank 2 (1 MB)' % total)
    src_b = source_text.encode()[:31]
    hdr = b'COOEECST' + struct.pack('<IIIIII', 1, total, zlib.crc32(body) & 0xffffffff, len(rings), npts, UNITS)
    hdr += src_b + bytes(32 - len(src_b))
    assert len(hdr) == HDR
    with open(dst, 'wb') as f:
        f.write(hdr + body)
    print('%s: %d rings, %d points, %d bytes' % (dst, len(rings), npts, total))


def find_port():
    ports = sorted(glob.glob('/dev/serial/by-id/*Cooee_SDR*-if00'))
    if ports:
        return ports[0]
    try:
        from serial.tools import list_ports
        for p in list_ports.comports():
            if 'Cooee' in (p.product or '') + (p.description or '') and (p.location or '').endswith('.0'):
                return p.device
    except ImportError:
        pass
    sys.exit('no Cooee SDR console port found: give it, e.g. /dev/ttyACM0 or COM5')


def load(path, port):
    import serial
    data = open(path, 'rb').read()
    if data[:8] != b'COOEECST':
        sys.exit('%s: not a coastline file (run build first)' % path)
    s = serial.Serial(port or find_port(), 115200, timeout=0.2)
    time.sleep(0.5)                                  # the radio ignores input for 250 ms after the port opens
    s.reset_input_buffer()
    buf = io.StringIO()
    pending = ['']

    def line(prefix, timeout):
        """the next line starting with prefix (others are log lines: skipped)"""
        end = time.time() + timeout
        while time.time() < end:
            ch = s.read(256).decode('utf-8', 'replace')
            pending[0] += ch
            while '\n' in pending[0]:
                ln, pending[0] = pending[0].split('\n', 1)
                ln = ln.strip().lstrip('> ').strip()
                buf.write(ln + '\n')
                if ln.startswith('coast: error'):
                    sys.exit(ln)
                if ln.startswith(prefix):
                    return ln
        sys.exit('no "%s" from the radio in %d s' % (prefix, timeout))

    s.write(b'coast load %d\r' % len(data))
    line('coast: send', 5)
    t0 = time.time()
    for off in range(0, len(data), BLOCK):
        s.write(data[off:off + BLOCK])
        s.flush()
        if off + BLOCK < len(data):
            line('coast: ok %d' % min(off + BLOCK, len(data)), 10)   # a new sector: ~1 s erase first
            print('\r%3d %%' % (100 * (off + BLOCK) // len(data)), end='', flush=True)
    done = line('coast: loaded', 20)
    print('\r%s (%.0f s)' % (done, time.time() - t0))


def main():
    if len(sys.argv) >= 4 and sys.argv[1] == 'build':
        text = sys.argv[4] if len(sys.argv) > 4 else 'Natural Earth 1:10m land'
        build(sys.argv[2], sys.argv[3], text)
    elif len(sys.argv) >= 3 and sys.argv[1] == 'load':
        load(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else None)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()

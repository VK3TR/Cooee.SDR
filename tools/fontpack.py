"""fontpack.py - write a 4-bit font as C for ui/gfx.h (used by gen_fonts.py and gen_fonts_cooee.py).

Each glyph keeps only its ink box: the smallest rectangle of the cell with any alpha above 0,
its position and size in gfx_glyph_t, its pixels 4 bpp, 2 per byte, row by row, from a byte
boundary. Outside the box the alpha is 0, so nothing is lost: about half the bytes of whole
cells. {name}_check is FNV-1a over every whole cell (one byte per pixel, 0..15, glyph by glyph,
row by row); host/test_ui.c reads the glyphs back through gfx_glyph_alpha and compares."""


def emit(out, name, w, h, chars, cells):
    """out: list of lines to append to; cells: per glyph, w*h alpha values 0..15, row by row"""
    data, glyphs, check = [], [], 0x811c9dc5
    for px in cells:
        assert len(px) == w * h and all(0 <= a <= 15 for a in px)
        for a in px:
            check = ((check ^ a) * 0x01000193) & 0xffffffff
        rows = [r for r in range(h) if any(px[r * w:(r + 1) * w])]
        cols = [c for c in range(w) if any(px[r * w + c] for r in range(h))]
        if not rows:
            glyphs.append((len(data), 0, 0, 0, 0))
            continue
        x0, y0, bw, bh = cols[0], rows[0], cols[-1] - cols[0] + 1, rows[-1] - rows[0] + 1
        box = [px[(y0 + r) * w + x0 + c] for r in range(bh) for c in range(bw)]
        glyphs.append((len(data), x0, y0, bw, bh))
        for i in range(0, len(box), 2):
            data.append(box[i] | ((box[i + 1] if i + 1 < len(box) else 0) << 4))
    assert len(data) < 65536 and w < 256 and h < 256
    out.append(f'static const uint8_t {name}_data[{max(1, len(data))}] = {{')
    for i in range(0, len(data), 24):
        out.append('  ' + ','.join(f'0x{v:02x}' for v in data[i:i + 24]) + ',')
    out.append('};')
    out.append(f'static const gfx_glyph_t {name}_glyphs[{len(glyphs)}] = {{')
    for i in range(0, len(glyphs), 8):
        out.append('  ' + ', '.join('{%d,%d,%d,%d,%d}' % g for g in glyphs[i:i + 8]) + ',')
    out.append('};')
    out.append(f'const uint32_t {name}_check = 0x{check:08x};')
    cs = ''.join('\\\\' if ch == '\\' else ('\\"' if ch == '"' else ch) for ch in chars)
    out.append(f'const gfx_font_t {name} = {{ {w}, {h}, "{cs}", {name}_data, {name}_glyphs }};')
    out.append('')

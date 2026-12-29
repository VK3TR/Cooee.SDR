#!/usr/bin/env python3
"""eibi_pack.py - pack the EiBi shortwave schedule into ui/stations_gen.c.

EiBi (Eike Bierwirth, www.eibispace.de/dx) publishes the broadcast schedule each season as
sked-<season>.csv, with README.TXT explaining the codes. Its conditions of use: "All my
frequency lists are free of cost, and any person is absolutely free to download, use, copy,
or distribute these files or to use them within third-party software."

Usage:  python3 -I tools/eibi_pack.py sked-b26.csv README.TXT B26 2027-03-28 > ui/stations_gen.c
(season name, and the date the season ends: the radio shows names as an old schedule after it)

Kept: every entry but inactive ones (persistence 8), summer-only ones in a winter file and
winter-only in a summer file (5 / 4), alternative frequencies ("alt"), harmonics and
intermodulation ("harm", "imod") and those on single dates ("24Dec", "1.Sa": a one-day
special is no help as a hint). Days of the week (Mo-Fr, Tu,Th, SaSu, 1245) become a mask;
"irr", "test", "tent", "USB" and "LSB" count as every day. Entries valid for part of the
season (persistence 6, start and stop as DDMM) keep their dates.

Layout (ui/stations.h), entries sorted by frequency and start time:
  stn_fq_hz[f]   frequency f in 100 Hz units; stn_fq_first[f] its first entry (and a last
                 one, stn_count, after the end)
  stn_ent[i]     programme index (bits 0-10) | time index (11-21) | date range (22-28: 0 none,
                 else stn_dates[n - 1])
  stn_prog[p]    name (0-9) | language (10-17) | ITU country (18-24) | target (25-31)
  stn_time[t]    start minute of the UTC day (0-10) | end minute (11-21, 1440 = 24:00) | day
                 mask (22-28, bit 0 Monday; 0 = every day)
  Strings: each in one block of text with 16-bit offsets (stn_text for the names and labels;
  the languages, countries and targets in their own, which the linker drops while nothing
  shows them). A label that is the start of its name is that name's offset and a length.
  stn_check: FNV-1a over every entry as the CSV gave it (host/test_stations.c decodes the
  tables and compares).
"""
import csv, datetime, re, sys, unicodedata

DAYS = {"Mo": 0, "Tu": 1, "We": 2, "Th": 3, "Fr": 4, "Sa": 5, "Su": 6}


def day_mask(s):
    s = s.strip()
    if s in ("", "irr", "test", "tent", "USB", "LSB"):
        return 0
    if re.fullmatch(r"[1-7]+", s):
        return sum(1 << (int(c) - 1) for c in set(s))
    m = 0
    for part in s.split(","):
        r = re.fullmatch(r"(Mo|Tu|We|Th|Fr|Sa|Su)-(Mo|Tu|We|Th|Fr|Sa|Su)", part)
        if r:
            a, b = DAYS[r.group(1)], DAYS[r.group(2)]
            i = a
            while True:
                m |= 1 << i
                if i == b:
                    break
                i = (i + 1) % 7
            continue
        toks = re.findall(r"Mo|Tu|We|Th|Fr|Sa|Su", part)
        if not toks or "".join(toks) != part:
            return None                                  # not a day list: a date, alt, harm ...
        for t in toks:
            m |= 1 << DAYS[t]
    return m


def doy(ddmm, year):
    m = re.match(r"(\d\d)(\d\d)", ddmm or "")
    if not m:
        return None
    d, mo = int(m.group(1)), int(m.group(2))
    try:
        return datetime.date(year, mo, d).timetuple().tm_yday
    except ValueError:
        return None


def languages(readme):
    """code -> name from README section I (e.g. 'E     English: ...' -> 'English')"""
    out, on = {}, False
    for line in readme.splitlines():
        if re.match(r"\s*I\) Language codes\.", line):
            on = True
            continue
        if on and re.match(r"\s*II\) Country codes\.", line):
            break
        if not on:
            continue
        m = re.match(r"\s{2,4}(-?[A-Za-z0-9]{1,4})\s{2,}(.+)", line)
        if m:
            name = re.split(r"[:(\[]", m.group(2))[0].strip()
            out.setdefault(m.group(1), name)
    return out


# short names for the labels over the spectrum (14 characters): the well-known initials, then
# shorter words, then cut at a word
SHORT = [("China Radio International", "CRI"), ("China Radio Int.", "CRI"), ("China National Radio", "CNR"),
         ("Voice of America", "VOA"), ("Radio Romania International", "RRI"), ("Radio Romania Int.", "RRI"),
         ("Radio France Internationale", "RFI"), ("Radio France Int.", "RFI"), ("Trans World Radio", "TWR"),
         ("All India Radio", "AIR"), ("Radio Free Asia", "RFA"), ("Radio Free Europe", "RFE"),
         ("Deutsche Welle", "DW"), ("Channel Marker", "Marker"), ("Broadcasting", "BC"),
         ("International", "Int."), ("Corporation", "Corp."), ("Voice of ", "V.of ")]


def short(s, n=14):
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    for a, b in SHORT:
        if len(s) <= n:
            break
        s = s.replace(a, b)
    if len(s) > n and s.startswith("Radio "):
        s = "R." + s[6:]
    if len(s) > n:
        s = re.sub(r"\s*\([^)]*\)?", "", s).strip() or s      # "(ID in Morse)" and the like
    if len(s) > n:
        cut = s.rfind(" ", 0, n + 1)
        s = s[:cut] if cut >= 6 else s[:n]
        words = s.split()
        while len(words) > 1 and words[-1].lower() in ("of", "v.of", "de", "do", "da", "du", "del", "la", "le",
                                                       "the", "for", "from", "and", "&", "-", "/"):
            words.pop()
        s = " ".join(words)
    return s.rstrip(" ,(-/")


def cstr(s):
    """a C string in plain ASCII (the radio's fonts): accents dropped, anything else left out"""
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def main():
    csv_path, readme_path, season, ends = sys.argv[1:5]
    winter = season.upper().startswith("B")
    year = int(ends[:4])
    langs = languages(open(readme_path, encoding="latin-1").read())
    rows = list(csv.reader(open(csv_path, encoding="latin-1"), delimiter=";"))[1:]
    names, lcodes, itus, tgts, dates = {}, {}, {}, {}, {}
    ent, skipped = [], 0

    def idx(d, k):
        if k not in d:
            d[k] = len(d)
        return d[k]

    for r in rows:
        if len(r) < 11:
            skipped += 1
            continue
        khz, times, days, itu, name, lang, tgt, _site, pers, start, stop = r[:11]
        try:
            f100 = int(round(float(khz) * 10))
            p = int(pers or 0)
        except ValueError:
            skipped += 1
            continue
        if p == 8 or (winter and p == 5) or (not winter and p == 4):
            skipped += 1
            continue
        if days.strip() in ("alt", "harm", "imod") or days.strip().startswith("alt"):
            skipped += 1
            continue
        mask = day_mask(days)
        m = re.fullmatch(r"(\d\d)(\d\d)-(\d\d)(\d\d)", times.strip())
        if mask is None or not m or not name.strip():
            skipped += 1
            continue
        t0 = int(m.group(1)) * 60 + int(m.group(2))
        t1 = int(m.group(3)) * 60 + int(m.group(4))
        if t0 > 1440 or t1 > 1440:
            skipped += 1
            continue
        di, has_d = 0, 0
        if p == 6:
            a, b = doy(start, year), doy(stop, year)
            if a or b:
                has_d = 1
                di = idx(dates, (a or 1, b or 366))
        ni = idx(names, name.strip())
        li = idx(lcodes, lang.strip())
        ii = idx(itus, itu.strip())
        ti = idx(tgts, tgt.strip())
        ent.append((f100, t0, t1, ni, mask, has_d, li, ii, ti, di))
    ent.sort(key=lambda e: (e[0], e[1]))

    shorts = [short(k) for k in sorted(names, key=names.get)]
    lnames = [langs.get(k, k) for k in sorted(lcodes, key=lcodes.get)]
    emit(sys.stdout, season, ends, skipped, ent, sorted(names, key=names.get), shorts, lnames,
         sorted(itus, key=itus.get), sorted(tgts, key=tgts.get), sorted(dates, key=dates.get))


def ascii_(s):
    return unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()


def fnv(h, b):
    for c in b:
        h = ((h ^ c) * 0x01000193) & 0xffffffff
    return h


def emit(o, season, ends, skipped, ent, names, shorts, lnames, itus, tgts, dates):
    """ent: (f100, t0, t1, name, mask, has_dates, lang, itu, target, date) index tuples, sorted
    by (f100, t0); the rest: the tables those indexes point into, in order"""
    names = [ascii_(x) for x in names]
    shorts = [ascii_(x) for x in shorts]
    lnames, itus, tgts = ([ascii_(x) for x in t] for t in (lnames, itus, tgts))
    assert len(names) < 1024 and len(lnames) < 256 and len(itus) < 128 and len(tgts) < 128 and len(dates) < 127

    def block(strs):
        """one block of NUL-terminated text, each string once; offsets"""
        text, at = "", {}
        for x in strs:
            if x not in at:
                at[x] = len(text)
                text += x + "\0"
        assert len(text) < 65536
        return text, [at[x] for x in strs]
    text, name_off = block(names)
    extra = [x for x, n in zip(shorts, names) if not n.startswith(x)]
    text2, extra_off = block(extra)
    text += text2
    short_off, short_len, k = [], [], 0
    for x, n, no in zip(shorts, names, name_off):
        if n.startswith(x):
            short_off.append(no)
        else:
            short_off.append(len(text) - len(text2) + extra_off[k])
            k += 1
        short_len.append(len(x))
    assert len(text) < 65536 and max(short_len) < 256
    ltext, loff = block(lnames)
    itext, ioff = block(itus)
    ttext, toff = block(tgts)

    progs, times, fq = {}, {}, []
    words, check = [], 0x811c9dc5
    for i, (f100, t0, t1, ni, mask, has_d, li, ii, ti, di) in enumerate(ent):
        if not fq or fq[-1][0] != f100:
            fq.append((f100, i))
        p = progs.setdefault((ni, li, ii, ti), len(progs))
        t = times.setdefault((t0, t1, mask), len(times))
        words.append(p | t << 11 | ((di + 1) if has_d else 0) << 22)
        a, b = dates[di] if has_d else (0, 0)
        check = fnv(check, f100.to_bytes(4, "little") + t0.to_bytes(2, "little") + t1.to_bytes(2, "little") +
                    bytes([mask]) + a.to_bytes(2, "little") + b.to_bytes(2, "little"))
        for x in (names[ni], shorts[ni], lnames[li], itus[ii], tgts[ti]):
            check = fnv(check, x.encode() + b"\0")
    assert len(progs) < 2048 and len(times) < 2048 and len(ent) < 65536

    def cblock(nm, t):
        o.write("const char %s[%d] =\n" % (nm, len(t)))      # the last NUL is the literal's own
        parts = t.split("\0")[:-1]
        lits = ['"%s%s"' % (x.replace("\\", "\\\\").replace('"', '\\"'), "\\0" if j < len(parts) - 1 else "")
                for j, x in enumerate(parts)]
        for j in range(0, len(lits), 6):
            o.write("    " + " ".join(lits[j:j + 6]) + "\n")
        o.write(";\n")

    def nums(typ, nm, xs, fmt="%d", per=12):
        o.write("const %s %s[%d] = {\n" % (typ, nm, max(1, len(xs))))
        for j in range(0, len(xs), per):
            o.write("    " + ", ".join(fmt % x for x in xs[j:j + per]) + ",\n")
        o.write("};\n")

    o.write("/* stations_gen.c - GENERATED by tools/eibi_pack.py from the EiBi schedule %s\n" % season)
    o.write(" * (www.eibispace.de/dx: \"free to download, use, copy, or distribute ... within third-party\n")
    o.write(" * software\"). %d entries, %d left out (see the tool). Do not edit. */\n" % (len(ent), skipped))
    o.write('#include "stations.h"\n\n')
    o.write('const char stn_season[] = "%s";\n' % ascii_(season))
    y, mo, d = (int(x) for x in ends.split("-"))
    o.write("const int32_t stn_ends_day = %d;   /* %s: days since 1970-01-01 */\n" %
            ((datetime.date(y, mo, d) - datetime.date(1970, 1, 1)).days, ends))
    o.write("const int stn_count = %d, stn_nfq = %d;\n" % (len(ent), len(fq)))
    o.write("const uint32_t stn_check = 0x%08x;\n" % check)
    cblock("stn_text", text)
    nums("uint16_t", "stn_name_off", name_off)
    nums("uint16_t", "stn_short_off", short_off)
    nums("uint8_t", "stn_short_len", short_len, per=24)
    cblock("stn_text_lang", ltext); nums("uint16_t", "stn_lang_off", loff)
    cblock("stn_text_itu", itext); nums("uint16_t", "stn_itu_off", ioff)
    cblock("stn_text_target", ttext); nums("uint16_t", "stn_target_off", toff)
    o.write("const uint16_t stn_dates[%d][2] = {" % max(1, len(dates)))
    o.write(", ".join("{%d, %d}" % k for k in dates) or "{0, 0}")
    o.write("};\n")
    nums("uint32_t", "stn_prog", [ni | li << 10 | ii << 18 | ti << 25 for (ni, li, ii, ti) in progs], "0x%x", 8)
    nums("uint32_t", "stn_time", [t0 | t1 << 11 | mask << 22 for (t0, t1, mask) in times], "0x%x", 8)
    nums("uint32_t", "stn_fq_hz", [f for f, _ in fq], per=10)
    nums("uint16_t", "stn_fq_first", [i for _, i in fq] + [len(ent)])
    nums("uint32_t", "stn_ent", words, "0x%x", 8)
    print("packed %d entries (%d frequencies, %d programmes, %d times), %d names, %d left out" %
          (len(ent), len(fq), len(progs), len(times), len(names), skipped), file=sys.stderr)


if __name__ == "__main__":
    main()

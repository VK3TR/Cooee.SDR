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

Entry (3 x uint32), sorted by frequency:
  w0: frequency in 100 Hz units (bits 0-18) | name index (19-28)
  w1: start minute of the UTC day (0-10) | end minute (11-21, 1440 = 24:00) | day mask (22-28,
      bit 0 Monday; 0 = every day) | 1 if it has dates (29)
  w2: language index (0-8) | ITU country index (9-15) | target index (16-22) | date index (23-31)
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
    assert len(names) < 1024 and len(lcodes) < 512 and len(itus) < 128 and len(tgts) < 128 and len(dates) < 512
    assert max(e[0] for e in ent) < (1 << 19)
    ent.sort(key=lambda e: (e[0], e[1]))

    o = sys.stdout
    o.write("/* stations_gen.c - GENERATED by tools/eibi_pack.py from the EiBi schedule %s\n" % season)
    o.write(" * (www.eibispace.de/dx: \"free to download, use, copy, or distribute ... within third-party\n")
    o.write(" * software\"). %d entries, %d left out (see the tool). Do not edit. */\n" % (len(ent), skipped))
    o.write('#include "stations.h"\n\n')
    o.write('const char stn_season[] = %s;\n' % cstr(season))
    y, mo, d = (int(x) for x in ends.split("-"))
    o.write("const int32_t stn_ends_day = %d;   /* %s: days since 1970-01-01 */\n" %
            ((datetime.date(y, mo, d) - datetime.date(1970, 1, 1)).days, ends))
    def table(nm, d, conv=lambda k: cstr(k)):
        ks = sorted(d, key=d.get)
        o.write("const char *const %s[%d] = {\n" % (nm, len(ks)))
        for i in range(0, len(ks), 6):
            o.write("    " + ", ".join(conv(k) for k in ks[i:i + 6]) + ",\n")
        o.write("};\n")
    table("stn_names", names)
    table("stn_short", names, lambda k: cstr(short(k)))
    table("stn_lang", lcodes, lambda k: cstr(langs.get(k, k)))
    table("stn_itu", itus)
    table("stn_target", tgts)
    o.write("const uint16_t stn_dates[%d][2] = {" % max(1, len(dates)))
    o.write(", ".join("{%d, %d}" % k for k in sorted(dates, key=dates.get)) or "{0, 0}")
    o.write("};\n")
    o.write("const int stn_count = %d;\n" % len(ent))
    o.write("const stn_entry_t stn_entries[%d] = {\n" % len(ent))
    for (f100, t0, t1, ni, mask, has_d, li, ii, ti, di) in ent:
        w0 = f100 | ni << 19
        w1 = t0 | t1 << 11 | mask << 22 | has_d << 29
        w2 = li | ii << 9 | ti << 16 | di << 23
        o.write("    {0x%x, 0x%x, 0x%x},\n" % (w0, w1, w2))
    o.write("};\n")
    print("packed %d entries, %d names, %d languages, %d left out" % (len(ent), len(names), len(lcodes), skipped),
          file=sys.stderr)


if __name__ == "__main__":
    main()

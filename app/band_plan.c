/* band_plan.c — see band_plan.h */
#include "band_plan.h"
#include "settings.h"
#include <math.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

static bool blank(const uint8_t *p, uint32_t n)
{
    bool z = true, f = true;
    for (uint32_t i = 0; i < n; ++i) { z &= p[i] == 0x00; f &= p[i] == 0xff; }
    return z || f;
}

/* Australian amateur bands (WIA band plan / LCD) */
static const band_t BANDS[] = {
    { "160m",    1800000u,    1875000u },
    { "80m",     3500000u,    3800000u },
    { "60m",     5351500u,    5366500u },
    { "40m",     7000000u,    7300000u },
    { "30m",    10100000u,   10150000u },
    { "20m",    14000000u,   14350000u },
    { "17m",    18068000u,   18168000u },
    { "15m",    21000000u,   21450000u },
    { "12m",    24890000u,   24990000u },
    { "10m",    28000000u,   29700000u },
    { "6m",     50000000u,   54000000u },
    { "2m",    144000000u,  148000000u },
    { "70cm",  420000000u,  450000000u },
    { "23cm", 1240000000u, 1300000000u },
};
#define NBANDS (sizeof BANDS / sizeof BANDS[0])

const band_t *band_of(uint32_t hz)
{
    for (size_t i = 0; i < NBANDS; ++i) if (hz >= BANDS[i].lo_hz && hz <= BANDS[i].hi_hz) return &BANDS[i];
    return NULL;
}

const band_t *band_nearest(uint32_t hz)
{
    const band_t *best = NULL;
    double bd = 1e9;
    if (hz == 0) hz = 1;
    for (size_t i = 0; i < NBANDS; ++i) {
        double d = 0.0;
        if (hz < BANDS[i].lo_hz) d = log((double)BANDS[i].lo_hz / hz);
        else if (hz > BANDS[i].hi_hz) d = log((double)hz / BANDS[i].hi_hz);
        if (d < bd) { bd = d; best = &BANDS[i]; }
    }
    return best;
}

/* Dial frequencies. FT8/FT4/WSPR: the published WSJT-X defaults (WSPR: dial for the
 * 1400-1600 Hz audio window). CW: the QRP calling frequencies. RTTY: the usual
 * activity centres (LSB, as the RTTY decoder's default). SSTV: the calling
 * frequencies (USB), ISS 145.800 NFM. */
typedef struct { uint32_t hz; uint8_t mode; } fq_t;
#define U DM_USB
#define L DM_LSB
#define C DM_CW
#define N DM_NFM
static const fq_t FT8[]  = { {1840000,U}, {3573000,U}, {5357000,U}, {7074000,U}, {10136000,U}, {14074000,U},
                             {18100000,U}, {21074000,U}, {24915000,U}, {28074000,U}, {50313000,U}, {144174000,U} };
static const fq_t FT4[]  = { {3575000,U}, {7047500,U}, {10140000,U}, {14080000,U}, {18104000,U}, {21140000,U},
                             {24919000,U}, {28180000,U}, {50318000,U}, {144170000,U} };
static const fq_t WSPR[] = { {1836600,U}, {3568600,U}, {7038600,U}, {10138700,U}, {14095600,U},
                             {18104600,U}, {21094600,U}, {24924600,U}, {28124600,U}, {50293000,U}, {144489000,U} };
static const fq_t CW[]   = { {1836000,C}, {3560000,C}, {7030000,C}, {10116000,C}, {14060000,C}, {18086000,C},
                             {21060000,C}, {24906000,C}, {28060000,C}, {50090000,C} };
static const fq_t RTTY[] = { {3590000,L}, {7040000,L}, {10142000,L}, {14085000,L}, {18105000,L}, {21085000,L},
                             {24925000,L}, {28085000,L} };
static const fq_t SSTV[] = { {3730000,U}, {7165000,U}, {14230000,U}, {21340000,U}, {28680000,U}, {145800000,N} };
/* single-channel services */
static const fq_t APRS[]  = { {145175000,N} };          /* AU APRS */
static const fq_t AIS[]   = { {162000000,N} };          /* between AIS 1 (161.975) and 2 (162.025) */
static const fq_t MESH[]  = { {919875000,N} };          /* Meshtastic AU_915 LongFast */
static const fq_t HORUS[] = { {434198500,U} };          /* Project Horus 434.200 MHz, dial 1.5 kHz below */
static const fq_t SONDE[] = { {401500000,N} };          /* radiosondes: 400-406 MHz, default 401.5 */
static const fq_t POCSAG[] = { {148337500,N} };         /* pagers: owner's default */
static const fq_t ISM[]    = { {433920000,DM_AM} };     /* 433.92 MHz OOK sensors and remotes (AM to listen) */
/* NAVTEX and the HF MSI (SITOR-B) broadcasts: the assigned frequency is the centre of
 * the two tones; USB dial 1 kHz below (decoder centre 1000 Hz). 490, 518, 4209.5 NAVTEX;
 * 4210 .. 22376 HF MSI (26100.5 left out: one page of 10). */
static const uint32_t NAVTEX_HZ[] = { 489000, 517000, 4208500, 4209000, 6313000, 8415500, 12578000,
                                      16805500, 19679500, 22375000 };
/* Bureau of Meteorology HF radiofax (NOAA worldwide radiofax schedule, Charleville & Wiluna,
 * assigned frequencies): VMC Charleville 2628, 5100, 11030, 13920, 20469 kHz; VMW Wiluna
 * 5755, 7535, 10555, 15615, 18060 kHz. Carrier (USB dial) 1.9 kHz below. */
static const uint32_t WEFAX_HZ[] = { 2626100, 5098100, 11028100, 13918100, 20467100,
                                     5753100, 7533100, 10553100, 15613100, 18058100 };
/* NCDXF/IARU beacons (decoders/ncdxf.c): 14.100, 18.110, 21.150, 24.930, 28.200 MHz, CW
 * with the dial 650 Hz below (the beacon at the centre of the default 400-900 Hz filter) */
static const uint32_t NCDXF_HZ[] = { 14099350, 18109350, 21149350, 24929350, 28199350 };
/* WWV and WWVH (decoders/wwv_rx.c): AM on the carrier */
static const uint32_t WWV_HZ[] = { 2500000, 5000000, 10000000, 15000000, 20000000, 25000000 };
#undef U
#undef L
#undef C
#undef N

/* single: one channel; stay_lo..stay_hi (if set): already inside that service band = stay */
typedef struct { const fq_t *t; int n; bool single; int8_t mode; uint32_t stay_lo, stay_hi; } plan_t;
#define P(g, s, m) { G[g].e, G[g].n, s, m, 0, 0 }
#define PS(g, m, lo, hi) { G[g].e, G[g].n, true, m, lo, hi }

/* ------------------------------------------------------------------ the live tables
 * The lists above are the defaults. The radio works on copies in RAM that the browser page
 * can read, edit and write back (blob below, kept in the FRAM next to the settings). */
enum { BPG_FT8, BPG_FT4, BPG_WSPR, BPG_CW, BPG_RTTY, BPG_SSTV, BPG_APRS, BPG_AIS, BPG_MESH, BPG_HORUS,
       BPG_SONDE, BPG_POCSAG, BPG_ISM, BPG_NG };
typedef struct { uint8_t n; fq_t e[BP_CAP]; } grp_t;
BULK_RAM_SECTION static grp_t G[BPG_NG];
typedef struct { uint8_t n; uint32_t hz[BP_LCAP]; } lst_t;
BULK_RAM_SECTION static lst_t NX, WF;                                             /* NAVTEX, WEFAX */
static bool s_ready;

#define DEF(g, a) do { G[g].n = (uint8_t)(sizeof a / sizeof a[0]); memcpy(G[g].e, a, sizeof a); } while (0)
static void bp_defaults(void)
{
    memset(G, 0, sizeof G);
    DEF(BPG_FT8, FT8); DEF(BPG_FT4, FT4); DEF(BPG_WSPR, WSPR); DEF(BPG_CW, CW); DEF(BPG_RTTY, RTTY); DEF(BPG_SSTV, SSTV);
    DEF(BPG_APRS, APRS); DEF(BPG_AIS, AIS); DEF(BPG_MESH, MESH); DEF(BPG_HORUS, HORUS); DEF(BPG_SONDE, SONDE);
    DEF(BPG_POCSAG, POCSAG); DEF(BPG_ISM, ISM);
    memset(&NX, 0, sizeof NX); memset(&WF, 0, sizeof WF);
    NX.n = (uint8_t)(sizeof NAVTEX_HZ / sizeof NAVTEX_HZ[0]); memcpy(NX.hz, NAVTEX_HZ, sizeof NAVTEX_HZ);
    WF.n = (uint8_t)(sizeof WEFAX_HZ / sizeof WEFAX_HZ[0]); memcpy(WF.hz, WEFAX_HZ, sizeof WEFAX_HZ);
    s_ready = true;
}
static void ensure(void) { if (!s_ready) bp_defaults(); }
void band_plan_reset(void) { bp_defaults(); }

const uint32_t *band_plan_list(int dec, int *n)
{
    ensure();
    switch (dec) {
    case DEC_NAVTEX: *n = NX.n; return NX.hz;
    case DEC_WEFAX:  *n = WF.n; return WF.hz;
    case DEC_NCDXF:  *n = (int)(sizeof NCDXF_HZ / sizeof NCDXF_HZ[0]); return NCDXF_HZ;   /* fixed: the beacon schedule */
    case DEC_WWV:    *n = (int)(sizeof WWV_HZ / sizeof WWV_HZ[0]); return WWV_HZ;         /* fixed: the standard carriers */
    default: *n = 0; return NULL;
    }
}

/* the mode the list's frequencies are dials for */
static uint8_t list_mode(int dec) { return dec == DEC_NCDXF ? DM_CW : dec == DEC_WWV ? DM_AM : DM_USB; }

/* blob, format 2: u8 format (2), u8 number of lists, then each list: u8 decoder (DEC_*), u8 kind
 * (0: u32 Hz LE + u8 mode DM_* per entry; 1: u32 Hz LE per entry, the NAVTEX / WEFAX lists, USB),
 * u8 count, the entries. Labelled lists, so that a decoder added later does not make stored lists
 * unreadable: a list the radio does not know is skipped, and one the blob leaves out keeps what
 * the radio has (the defaults, when loaded from the FRAM). The single-channel services have
 * exactly one entry, NAVTEX / WEFAX at least one. Format 1 (DL8LDN's first: the 13 lists then
 * NAVTEX and WEFAX, in BPG order, no labels) is still read. */
#define BP_FORMAT 2
static const uint8_t BPG_DEC[BPG_NG] = { DEC_FT8, DEC_FT4, DEC_WSPR, DEC_CW, DEC_RTTY, DEC_SSTV, DEC_APRS,
                                         DEC_AIS, DEC_MESH, DEC_HORUS, DEC_SONDE, DEC_POCSAG, DEC_ISM };
_Static_assert(2 + (BPG_NG + 2) * 3 + BPG_APRS * BP_CAP * 5 + (BPG_NG - BPG_APRS) * 5 + 2 * BP_LCAP * 4 <= BP_BLOB_MAX,
               "BP_BLOB_MAX too small for the biggest blob");
_Static_assert(16 + BP_BLOB_MAX <= BP_FRAM_SIZE, "the blob must fit the FRAM area");
static void put32(uint8_t *o, uint32_t v) { for (int k = 0; k < 4; ++k) o[k] = (uint8_t)(v >> (8 * k)); }

int band_plan_export(uint8_t *o)
{
    ensure();
    int w = 0;
    o[w++] = BP_FORMAT; o[w++] = BPG_NG + 2;
    for (int g = 0; g < BPG_NG; ++g) {
        o[w++] = BPG_DEC[g]; o[w++] = 0; o[w++] = G[g].n;
        for (int i = 0; i < G[g].n; ++i, w += 5) { put32(o + w, G[g].e[i].hz); o[w + 4] = G[g].e[i].mode; }
    }
    const lst_t *L[2] = { &NX, &WF };
    for (int l = 0; l < 2; ++l) {
        o[w++] = l ? DEC_WEFAX : DEC_NAVTEX; o[w++] = 1; o[w++] = L[l]->n;
        for (int i = 0; i < L[l]->n; ++i, w += 4) put32(o + w, L[l]->hz[i]);
    }
    return w;
}

static bool hz_ok(uint32_t hz) { return hz >= SET_FREQ_MIN_HZ && hz <= SET_FREQ_MAX_HZ; }
static uint32_t rd32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

/* one list at b[*r] into the copies: g = BPG index (Hz + mode) or BPG_NG + 0/1 (NAVTEX/WEFAX, Hz) */
static bool take_list(const uint8_t *b, int len, int *r, int g, int n, grp_t *tg, lst_t *tl)
{
    if (g < BPG_NG) {
        const bool single = g >= BPG_APRS;
        if (n > BP_CAP || (single && n != 1) || *r + 5 * n > len) return false;
        memset(&tg[g], 0, sizeof tg[g]);
        tg[g].n = (uint8_t)n;
        for (int i = 0; i < n; ++i, *r += 5) {
            const uint32_t hz = rd32(b + *r);
            if (!hz_ok(hz) || b[*r + 4] >= DM_COUNT) return false;
            tg[g].e[i].hz = hz; tg[g].e[i].mode = b[*r + 4];
        }
        return true;
    }
    lst_t *t = &tl[g - BPG_NG];
    if (n < 1 || n > BP_LCAP || *r + 4 * n > len) return false;
    memset(t, 0, sizeof *t);
    t->n = (uint8_t)n;
    for (int i = 0; i < n; ++i, *r += 4) {
        const uint32_t hz = rd32(b + *r);
        if (!hz_ok(hz)) return false;
        t->hz[i] = hz;
    }
    return true;
}

static bool import_into(const uint8_t *b, int len, grp_t *tg, lst_t *tl);
bool band_plan_import(const uint8_t *b, int len)
{
    ensure();
    /* the copies are checked whole before the live tables change; from the heap for the moment
     * (D2 is nearly full), so no heap: refused, nothing changes */
    if (len < 1) return false;
    struct { grp_t tg[BPG_NG]; lst_t tl[2]; } *t = malloc(sizeof *t);
    if (!t) return false;
    const bool ok = import_into(b, len, t->tg, t->tl);
    if (ok) { memcpy(G, t->tg, sizeof G); NX = t->tl[0]; WF = t->tl[1]; }
    free(t);
    return ok;
}

static bool import_into(const uint8_t *b, int len, grp_t *tg, lst_t *tl)
{
    memcpy(tg, G, sizeof G); tl[0] = NX; tl[1] = WF;        /* a list left out keeps what the radio has */
    int r = 0;
    const int fmt = b[r++];
    if (fmt == 1) {                                         /* positional: all 15 lists in BPG order */
        for (int g = 0; g < BPG_NG + 2; ++g) {
            if (r >= len) return false;
            const int n = b[r++];
            if (!take_list(b, len, &r, g, n, tg, tl)) return false;
        }
    } else if (fmt == BP_FORMAT) {
        if (r >= len) return false;
        const int nl = b[r++];
        uint32_t seen = 0;
        for (int k = 0; k < nl; ++k) {
            if (r + 3 > len) return false;
            const int dec = b[r], kind = b[r + 1], n = b[r + 2];
            r += 3;
            if (kind > 1) return false;
            int g = -1;
            for (int i = 0; i < BPG_NG; ++i) if (BPG_DEC[i] == dec) g = i;
            if (dec == DEC_NAVTEX) g = BPG_NG;
            if (dec == DEC_WEFAX) g = BPG_NG + 1;
            if (g < 0) {                                    /* not a list this firmware has: skip it */
                r += n * (kind ? 4 : 5);
                if (r > len) return false;
                continue;
            }
            if ((g < BPG_NG) != (kind == 0) || (seen >> g & 1u)) return false;   /* wrong kind, or twice */
            seen |= 1u << g;
            if (!take_list(b, len, &r, g, n, tg, tl)) return false;
        }
    } else return false;
    return r == len;
}

/* FRAM record: magic, version, length, CRC32, blob */
typedef struct { uint32_t magic, version, len, crc; } bp_hdr_t;
#define BP_MAGIC 0x314c5042u                 /* "BPL1" */
set_load_t band_plan_load(set_read_fn rd)
{
    ensure();
    bp_hdr_t h;
    if (!rd(BP_FRAM_ADDR, &h, sizeof h)) return SET_IO_ERROR;
    if (h.magic != BP_MAGIC) {                             /* blank as far as the spur record (spurs.h, 0x4680) */
        uint8_t area[64];
        for (uint32_t a = 0; a < BP_SPUR_OFF; a += sizeof area) {
            if (!rd((uint16_t)(BP_FRAM_ADDR + a), area, sizeof area)) return SET_IO_ERROR;
            if (!blank(area, sizeof area)) return SET_FOREIGN;
        }
        return SET_BLANK;
    }
    if ((h.version != 1 && h.version != 2) || h.len == 0 || h.len > BP_BLOB_MAX) return SET_BAD_CRC;
    uint8_t *buf = malloc(BP_BLOB_MAX);                    /* boot only: from the heap (D2 is nearly full) */
    if (!buf) return SET_IO_ERROR;
    set_load_t res = SET_LOADED;
    if (!rd(BP_FRAM_ADDR + sizeof h, buf, h.len)) res = SET_IO_ERROR;
    else if (settings_crc32(buf, h.len) != h.crc || !band_plan_import(buf, (int)h.len)) res = SET_BAD_CRC;
    free(buf);
    return res;
}

bool band_plan_save(set_write_fn wr)
{
    uint8_t *buf = malloc(BP_BLOB_MAX);                    /* from the heap for the moment */
    if (!buf) return false;
    int n = band_plan_export(buf);
    bp_hdr_t h = { BP_MAGIC, 2, (uint32_t)n, settings_crc32(buf, (uint32_t)n) };
    bool ok = wr(BP_FRAM_ADDR + sizeof h, buf, (uint32_t)n) && wr(BP_FRAM_ADDR, &h, sizeof h);   /* payload first, header last */
    free(buf);
    return ok;
}

/* NAVTEX / WEFAX: the listed frequency nearest hz (by ratio) */
static uint32_t list_nearest(const uint32_t *t, int n, uint32_t hz)
{
    uint32_t best = t[0];
    double bd = 1e9;
    if (hz == 0) hz = 1;
    for (int i = 0; i < n; ++i) {
        double d = fabs(log((double)t[i] / hz));
        if (d < bd) { bd = d; best = t[i]; }
    }
    return best;
}

static bool plan_for(int dec, plan_t *p)
{
    static const plan_t none = { NULL, 0, false, -1, 0, 0 };
    ensure();
    *p = none;
    switch (dec) {
    case DEC_FT8:    *p = (plan_t)P(BPG_FT8, false, DM_USB); break;
    case DEC_FT4:    *p = (plan_t)P(BPG_FT4, false, DM_USB); break;
    case DEC_WSPR:   *p = (plan_t)P(BPG_WSPR, false, DM_USB); break;
    case DEC_CW:     *p = (plan_t)P(BPG_CW, false, DM_CW); break;
    case DEC_RTTY:   *p = (plan_t)P(BPG_RTTY, false, DM_LSB); break;
    case DEC_SSTV:   *p = (plan_t)P(BPG_SSTV, false, DM_USB); break;
    case DEC_APRS:   *p = (plan_t)P(BPG_APRS, true, DM_NFM); break;
    case DEC_AIS:    *p = (plan_t)P(BPG_AIS, true, DM_NFM); break;
    case DEC_MESH:   *p = (plan_t)P(BPG_MESH, true, DM_NFM); break;
    case DEC_HORUS:  *p = (plan_t)P(BPG_HORUS, true, DM_USB); break;
    case DEC_SONDE:  *p = (plan_t)PS(BPG_SONDE, DM_NFM, 400000000u, 406000000u); break;
    case DEC_POCSAG: *p = (plan_t)P(BPG_POCSAG, true, DM_NFM); break;
    case DEC_ISM:    *p = (plan_t)P(BPG_ISM, true, DM_AM); break;
    default: return false;
    }
    return true;
}

static const fq_t *in_band(const plan_t *p, const band_t *b)
{
    if (!b) return NULL;
    for (int i = 0; i < p->n; ++i) if (p->t[i].hz >= b->lo_hz && p->t[i].hz <= b->hi_hz) return &p->t[i];
    return NULL;
}

bool band_plan_snap(int dec, uint32_t new_hz, uint32_t *hz, uint8_t *mode)
{
    *hz = new_hz;
    int nl;
    const uint32_t *l = band_plan_list(dec, &nl);
    if (l) {
        uint32_t f = list_nearest(l, nl, new_hz);
        uint32_t d = f > new_hz ? f - new_hz : new_hz - f;
        const band_t *b = band_of(new_hz);
        /* NCDXF: anywhere in the beacon's amateur band (a BAND button) */
        if (d > 5000u && !(dec == DEC_NCDXF && b && f >= b->lo_hz && f <= b->hi_hz)) return false;
        *hz = f; *mode = list_mode(dec);
        return true;
    }
    plan_t p;
    const band_t *b = band_of(new_hz);
    if (!b || !plan_for(dec, &p)) return false;
    const fq_t *best = NULL;
    uint32_t bd = 0;
    for (int i = 0; i < p.n; ++i) {
        if (p.t[i].hz < b->lo_hz || p.t[i].hz > b->hi_hz) continue;
        uint32_t d = p.t[i].hz > new_hz ? p.t[i].hz - new_hz : new_hz - p.t[i].hz;
        if (!best || d < bd) { best = &p.t[i]; bd = d; }
    }
    if (!best) return false;
    *hz = best->hz; *mode = best->mode;
    return true;
}

bool band_plan_preset(int dec, uint32_t cur_hz, uint32_t *hz, uint8_t *mode)
{
    *hz = cur_hz;
    int nl;
    const uint32_t *l = band_plan_list(dec, &nl);
    if (l) { *hz = list_nearest(l, nl, cur_hz); *mode = list_mode(dec); return *hz != cur_hz; }
    plan_t p;
    if (!plan_for(dec, &p)) return false;
    const fq_t *e = NULL;
    if (p.single) {
        if (p.stay_hi && cur_hz >= p.stay_lo && cur_hz <= p.stay_hi) { *mode = (uint8_t)p.mode; return false; }
        e = &p.t[0];
    }
    else if (p.n) {
        e = in_band(&p, band_of(cur_hz));                       /* 1. this band */
        if (!e) e = in_band(&p, band_nearest(cur_hz));          /* 2. nearest band */
        if (!e) e = in_band(&p, band_of(14100000u));            /* 3. 20 m */
    }
    if (e) { *hz = e->hz; *mode = e->mode; }                    /* 4. else stay */
    else if (p.mode >= 0) *mode = (uint8_t)p.mode;
    return *hz != cur_hz;
}

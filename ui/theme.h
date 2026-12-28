/* theme.h — colour themes (MENU > Display > Theme; a long press on MENU steps to the next).
 * From DL8LDN's patch (issue #16, GPL v3), brought onto the current colours: the UI colours, the
 * scope, the spot map's palette, and a waterfall palette the theme forces (-1: the user's MENU >
 * Spectrum > Colours). Colours are 0xRRGGBB.
 *
 * Dark teal holds the colours as they were before the themes, exactly (host/test_ui.c checks the
 * screens are unchanged). For the other four the UI, scope and map colours are DL8LDN's. The map's
 * country colours, borders and unheard marks came later than his patch; for those themes they are
 * made from the theme's own map colours: the seven countries are the theme's land colour at 72,
 * 96, 82, 108, 66, 90 and 118 % (one hue, so Red night stays red), the borders the sea at 70 %,
 * the marks the dim text. To add a theme: add a row and its name, and raise UI_NTHEMES (and SET_NTHEMES). */
#ifndef THEME_H
#define THEME_H
#include <stdint.h>
#include "spectrum.h"
#include "wspr_map.h"

typedef struct {
    uint32_t bg, surf, raise, line, line2, fg, dim, acc;     /* ground, rails, selected row, outlines, dividers, text, dim text, accent */
    uint32_t acc_bg, acc_dk, freq, amber, amb_bg, panel, pass, smeter;   /* ..., text on the accent, frequency digits, warnings,
                                                                          * ..., the filter picture, its passband, S-meter below S9 */
    uint32_t sp_bg, sp_grid, sp_band, sp_trace, sp_marker, sp_lab, sp_lab_dim;   /* the scope */
    uint32_t map[WMC_N];
    int8_t   wf_pal;                                          /* forced waterfall palette, -1 = the user's */
} theme_t;

#define UI_NTHEMES 5
#include "settings.h"
_Static_assert(UI_NTHEMES == SET_NTHEMES, "app/settings.h SET_NTHEMES must match the themes");
static const char *const THEMEN[UI_NTHEMES] = { "Dark teal", "Blue", "Amber", "Light", "Red night" };

static const theme_t THEMES[UI_NTHEMES] = {
    {   /* Dark teal: the Cooee look, the colours as before the themes */
        0x0a0e13, 0x111821, 0x1a2230, 0x2a3442, 0x222c38, 0xe8eef4, 0x93a1b0, 0x35d6c0,
        0x18303a, 0x062019, 0xfa9628, 0xf2b33d, 0x2e2614, 0x0c121a, 0x14383a, 0x35d6c0,
        0x0c121a, 0x18212b, 0x10262c, 0x40e060, 0x35d6c0, 0xf2b33d, 0x96a0ac,
        { [WMC_SEA] = 0x0d1724, [WMC_LAND] = 0x4a8a80, [WMC_PATH] = 0xffffff, [WMC_SPOT] = 0x35d6c0, [WMC_HOME] = 0xf2b33d, [WMC_TEXT] = 0xe8eef4, [WMC_EDGE] = 0x0a0e13, [WMC_STRIP] = 0x0a0e13, [WMC_DIM] = 0xe8eef4, [WMC_SEL] = 0xf2b33d, [WMC_RING] = 0x6b7a8a,
          [WMC_C1] = 0x3f706a, [WMC_C2] = 0x5b7449, [WMC_C3] = 0x7b6b49, [WMC_C4] = 0x6b5772, [WMC_C5] = 0x4d6785, [WMC_C6] = 0x7b5b51, [WMC_C7] = 0x5f7b73, [WMC_BORDER] = 0x0a1018, [WMC_MARK] = 0x8f9aa6 },
        -1 },
    {   /* Blue: black, blue accents, yellow frequency (DL8LDN's "IC-7300") */
        0x000000, 0x0a1020, 0x142040, 0x2c3a5c, 0x1c2640, 0xffffff, 0x9aa8c8, 0x2e8bff,
        0x0e2a55, 0xffffff, 0xffe000, 0xffb000, 0x302400, 0x00040c, 0x0e2a55, 0xffffff,
        0x00040c, 0x101c34, 0x0a1c3c, 0xffffff, 0xffe000, 0xffb000, 0x9aa8c8,
        { [WMC_SEA] = 0x000a1e, [WMC_LAND] = 0x2a5a96, [WMC_PATH] = 0xffe000, [WMC_SPOT] = 0x4fc3ff, [WMC_HOME] = 0xffb000, [WMC_TEXT] = 0xffffff, [WMC_EDGE] = 0x000000, [WMC_STRIP] = 0x000000, [WMC_DIM] = 0xffffff, [WMC_SEL] = 0xffb000, [WMC_RING] = 0x5070a0,
          [WMC_C1] = 0x1e416c, [WMC_C2] = 0x285690, [WMC_C3] = 0x224a7b, [WMC_C4] = 0x2d61a2, [WMC_C5] = 0x1c3b63, [WMC_C6] = 0x265187, [WMC_C7] = 0x326ab1, [WMC_BORDER] = 0x000715, [WMC_MARK] = 0x9aa8c8 },
        -1 },
    {   /* Amber: amber on black, easy on the eyes at night */
        0x000000, 0x120c00, 0x201400, 0x4a3200, 0x2e1e00, 0xffc040, 0xa07020, 0xffb000,
        0x3a2600, 0x1a0f00, 0xffd060, 0xffe080, 0x3a2c00, 0x080500, 0x2e1e00, 0xffb000,
        0x080500, 0x201400, 0x2e1e00, 0xffd060, 0xffb000, 0xffe080, 0xa07020,
        { [WMC_SEA] = 0x0a0600, [WMC_LAND] = 0x6a4a10, [WMC_PATH] = 0xffe9a0, [WMC_SPOT] = 0xffb000, [WMC_HOME] = 0xffffff, [WMC_TEXT] = 0xffc040, [WMC_EDGE] = 0x000000, [WMC_STRIP] = 0x000000, [WMC_DIM] = 0xffc040, [WMC_SEL] = 0xffffff, [WMC_RING] = 0x805818,
          [WMC_C1] = 0x4c350c, [WMC_C2] = 0x66470f, [WMC_C3] = 0x573d0d, [WMC_C4] = 0x725011, [WMC_C5] = 0x46310b, [WMC_C6] = 0x5f430e, [WMC_C7] = 0x7d5713, [WMC_BORDER] = 0x070400, [WMC_MARK] = 0xa07020 },
        SPEC_PAL_AMBER },
    {   /* Light: for daylight */
        0xf2f4f7, 0xe2e6ec, 0xd0d8e4, 0xa8b4c4, 0xc4ccd8, 0x101820, 0x58667a, 0x00796b,
        0xb8e4de, 0xffffff, 0xc2410c, 0xb45309, 0xfde8c8, 0xeef2f6, 0xc8e8e4, 0x00796b,
        0xeef2f6, 0xd0d8e2, 0xc8e8e4, 0x102030, 0x00796b, 0xb45309, 0x58667a,
        { [WMC_SEA] = 0xcfe3f2, [WMC_LAND] = 0x7fb08a, [WMC_PATH] = 0xc026d3, [WMC_SPOT] = 0x00796b, [WMC_HOME] = 0xc2410c, [WMC_TEXT] = 0x101820, [WMC_EDGE] = 0xe2e6ec, [WMC_STRIP] = 0xe2e6ec, [WMC_DIM] = 0x101820, [WMC_SEL] = 0xc2410c, [WMC_RING] = 0x607080,
          [WMC_C1] = 0x5b7f63, [WMC_C2] = 0x7aa984, [WMC_C3] = 0x689071, [WMC_C4] = 0x89be95, [WMC_C5] = 0x54745b, [WMC_C6] = 0x729e7c, [WMC_C7] = 0x96d0a3, [WMC_BORDER] = 0x919fa9, [WMC_MARK] = 0x58667a },
        -1 },
    {   /* Red night: red only, keeps the night vision */
        0x000000, 0x100000, 0x1c0000, 0x4a0808, 0x2c0404, 0xff4040, 0x992020, 0xff2020,
        0x3a0808, 0x000000, 0xff5050, 0xff8080, 0x300808, 0x060000, 0x2c0404, 0xff2020,
        0x060000, 0x200404, 0x2c0404, 0xff6060, 0xff2020, 0xff8080, 0x992020,
        { [WMC_SEA] = 0x080000, [WMC_LAND] = 0x601010, [WMC_PATH] = 0xff9090, [WMC_SPOT] = 0xff3030, [WMC_HOME] = 0xffa0a0, [WMC_TEXT] = 0xff4040, [WMC_EDGE] = 0x000000, [WMC_STRIP] = 0x000000, [WMC_DIM] = 0xff4040, [WMC_SEL] = 0xffa0a0, [WMC_RING] = 0x701818,
          [WMC_C1] = 0x450c0c, [WMC_C2] = 0x5c0f0f, [WMC_C3] = 0x4f0d0d, [WMC_C4] = 0x681111, [WMC_C5] = 0x3f0b0b, [WMC_C6] = 0x560e0e, [WMC_C7] = 0x711313, [WMC_BORDER] = 0x060000, [WMC_MARK] = 0x992020 },
        SPEC_PAL_RED },
};
#endif

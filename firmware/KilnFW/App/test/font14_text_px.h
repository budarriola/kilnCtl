/* Pixel width of a text in lv_font_montserrat_14 (the LCD's text font), from the font's own advance widths: each glyph is (adv_w + 8) >> 4 px, rounded per
 * glyph as lv_font_fmt_txt.c does. Kerning is not counted (a few px per line): callers keep a margin. Same table as test_cooling_text.c. */
#ifndef FONT14_TEXT_PX_H
#define FONT14_TEXT_PX_H

#include <stdint.h>

static const uint8_t FONT14_TXT_ADV[95] = {60,60,88,157,139,189,154,47,75,76,90,130,51,86,51,79,149,83,129,128,150,129,138,134,144,138,51,51,130,130,130,128,
    232,164,170,162,185,150,142,173,182,69,115,161,133,214,182,188,162,188,163,139,131,177,159,252,151,145,147,75,79,75,131,112,134,134,
    153,128,153,137,79,155,153,62,64,138,62,237,153,142,153,153,92,112,93,152,125,201,124,125,117,79,67,79,130};

static inline int font14_text_px(const char *s)
{
    int w = 0;
    for (; *s; s++) {
        const int a = (*s >= 32 && *s <= 126) ? FONT14_TXT_ADV[*s - 32] : 160;
        w += (a + 8) >> 4;
    }
    return w;
}

#endif

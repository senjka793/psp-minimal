/* 8x8 bitmap font helpers: glyph lookup, UTF-8 decode, uppercase mapping. */
#include "pspmin.h"
#include "pm_font_data.h"

unsigned int pm_font_upper(unsigned int c)
{
    if (c >= 'a' && c <= 'z')
        return c - 32;
    if (c >= 0x430 && c <= 0x44F)
        return c - 0x20;
    if (c == 0x451)
        return 0x401;
    return c;
}

/* Decodes one UTF-8 code point, advances *ps. Invalid bytes give '?'. */
unsigned int pm_utf8_next(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    unsigned int c = s[0];
    if (c == 0)
        return 0;
    if (c < 0x80) {
        *ps += 1;
        return c;
    }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        *ps += 2;
        return ((c & 0x1F) << 6) | (s[1] & 0x3F);
    }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *ps += 3;
        return ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    }
    if ((c & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        *ps += 4;
        return 0x3F;
    }
    *ps += 1;
    return '?';
}

const unsigned char *pm_font_glyph(unsigned int cp)
{
    cp = pm_font_upper(cp);
    for (int i = 0; i < PM_GLYPH_COUNT; i++)
        if (PM_GLYPHS[i].cp == cp)
            return PM_GLYPHS[i].r;
    return 0;
}

int pm_font_width(unsigned int cp)
{
    const unsigned char *g = pm_font_glyph(cp);
    int col, w = 0;
    if (!g)
        return 0;
    /* glyphs are stored by columns: g[col] bits 0..7 are rows */
    for (col = 0; col < 8; col++)
        if (g[col])
            w = col + 1;
    return w;
}

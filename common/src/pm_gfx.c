/* Software-drawn UI: 480x272, 32-bit framebuffer, double buffered, no GU. */
#include <string.h>
#include <pspdisplay.h>
#include "pspmin.h"

unsigned int pm_font_upper(unsigned int c);
unsigned int pm_utf8_next(const char **ps);
const unsigned char *pm_font_glyph(unsigned int cp);
int pm_font_width(unsigned int cp);

static unsigned int __attribute__((aligned(64))) fbuf[2][PM_STRIDE * PM_H];
static unsigned int *fb;
static int back = 1;
static int started;
static int g_dim = 100;

void pm_gfx_set_dim(int percent)
{
    if (percent < 10) percent = 10;
    if (percent > 100) percent = 100;
    g_dim = percent;
}

void pm_gfx_apply_saved_dim(void)
{
    PmConfig c;
    pm_cfg_init(&c, PM_CONFIG_PATH);
    if (pm_cfg_load(&c) == 0)
        pm_gfx_set_dim(pm_cfg_get_int(&c, "brightness", 60));
}

static unsigned int dimmed(unsigned int c)
{
    if (g_dim >= 100)
        return c;
    unsigned int r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
    r = r * (unsigned int)g_dim / 100;
    g = g * (unsigned int)g_dim / 100;
    b = b * (unsigned int)g_dim / 100;
    return (c & 0xFF000000u) | (b << 16) | (g << 8) | r;
}

void pm_gfx_init(void)
{
    sceDisplaySetMode(0, PM_W, PM_H);
    memset(fbuf[0], 0, sizeof(fbuf[0]));
    sceKernelDcacheWritebackRange(fbuf[0], sizeof(fbuf[0]));
    sceDisplaySetFrameBuf(fbuf[0], PM_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_IMMEDIATE);
    back = 1;
    started = 1;
}

void pm_gfx_begin(unsigned int clear)
{
    int i;
    if (started)
        sceDisplayWaitVblankStart();
    fb = fbuf[back];
    clear = dimmed(clear) | 0xFF000000u;
    for (i = 0; i < PM_STRIDE * PM_H; i++)
        fb[i] = clear;
}

void pm_gfx_end(void)
{
    /* the display reads RAM directly: flush the CPU cache first */
    sceKernelDcacheWritebackRange(fbuf[back], PM_STRIDE * PM_H * (int)sizeof(unsigned int));
    sceDisplaySetFrameBuf(fbuf[back], PM_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
    back ^= 1;
}

void pm_gfx_rect(int x, int y, int w, int h, unsigned int color)
{
    int i, j;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > PM_W) w = PM_W - x;
    if (y + h > PM_H) h = PM_H - y;
    if (w <= 0 || h <= 0 || !fb)
        return;
    color = dimmed(color);
    for (j = 0; j < h; j++) {
        unsigned int *row = fb + (y + j) * PM_STRIDE + x;
        for (i = 0; i < w; i++)
            row[i] = color;
    }
}

void pm_gfx_frame(int x, int y, int w, int h, unsigned int color)
{
    pm_gfx_rect(x, y, w, 1, color);
    pm_gfx_rect(x, y + h - 1, w, 1, color);
    pm_gfx_rect(x, y, 1, h, color);
    pm_gfx_rect(x + w - 1, y, 1, h, color);
}

void pm_gfx_panel(int x, int y, int w, int h, unsigned int fill, unsigned int border)
{
    pm_gfx_rect(x, y, w, h, fill);
    pm_gfx_frame(x, y, w, h, border);
}

static void draw_glyph(int x, int y, const unsigned char *g, unsigned int color, int scale)
{
    int col, r, sy, sx;
    /* glyphs are stored by columns: g[col] bits 0..7 are rows */
    for (col = 0; col < 8; col++) {
        if (!g[col])
            continue;
        for (r = 0; r < 8; r++) {
            if (!(g[col] & (1 << r)))
                continue;
            for (sy = 0; sy < scale; sy++)
                for (sx = 0; sx < scale; sx++) {
                    int px = x + col * scale + sx, py = y + r * scale + sy;
                    if (px >= 0 && px < PM_W && py >= 0 && py < PM_H && fb)
                        fb[py * PM_STRIDE + px] = color;
                }
        }
    }
}

int pm_gfx_text_width_scale(const char *s, int scale)
{
    int w = 0;
    const char *p = s;
    while (*p) {
        unsigned int cp = pm_utf8_next(&p);
        if (!cp)
            break;
        int gw = pm_font_width(cp);
        w += (gw ? gw + 1 : 3) * scale;
    }
    return w;
}

int pm_gfx_text_width(const char *s)
{
    return pm_gfx_text_width_scale(s, 1);
}

int pm_gfx_text_wrap(int x, int y, const char *s, unsigned int color,
                     int max_w, int line_h, int max_lines)
{
    char line[192];
    int lines = 0;
    const char *p = s;
    if (!s || max_w <= 0 || max_lines <= 0)
        return 0;
    while (*p && lines < max_lines) {
        while (*p == ' ' || *p == '\t' || *p == '\r')
            p++;
        if (*p == '\n') {
            p++;
            continue;
        }
        int n = 0, w = 0;
        int brk = 0;   /* byte offset just after the last space that fits */
        const char *q = p;
        while (*q && *q != '\n') {
            const char *nq = q;
            unsigned int cp = pm_utf8_next(&nq);
            if (!cp)
                break;
            int gw = pm_font_width(cp);
            int cw = gw ? gw + 1 : 3;
            if (n > 0 && w + cw > max_w)
                break;
            if (n + (int)(nq - q) > (int)sizeof(line) - 1)
                break;
            memcpy(line + n, q, (size_t)(nq - q));
            n += (int)(nq - q);
            w += cw;
            if (cp == ' ')
                brk = n;
            q = nq;
        }
        if (*q && *q != '\n' && brk > 0 && brk < n) {
            /* a word does not fit: end the line after the last space */
            q = p + brk;
            n = brk;
        }
        int m = n;
        while (m > 0 && (line[m - 1] == ' ' || line[m - 1] == '\t' || line[m - 1] == '\r'))
            m--;
        line[m] = 0;
        pm_gfx_text(x, y + lines * line_h, line, color);
        lines++;
        p = q;
        if (*p == '\n')
            p++;
    }
    return lines;
}

void pm_gfx_text_scale(int x, int y, const char *s, unsigned int color, int scale)
{
    const char *p = s;
    int cx = x;
    if (!fb || scale < 1)
        return;
    color = dimmed(color);
    while (*p && cx < PM_W) {
        unsigned int cp = pm_utf8_next(&p);
        const unsigned char *g;
        int gw;
        if (!cp)
            break;
        g = pm_font_glyph(cp);
        gw = pm_font_width(cp);
        if (g && gw > 0)
            draw_glyph(cx, y, g, color, scale);
        cx += (gw ? gw + 1 : 3) * scale;
    }
}

void pm_gfx_text(int x, int y, const char *s, unsigned int color)
{
    pm_gfx_text_scale(x, y, s, color, 1);
}

void pm_gfx_text_right(int xr, int y, const char *s, unsigned int color)
{
    pm_gfx_text(xr - pm_gfx_text_width(s), y, s, color);
}

void pm_gfx_image_cover(int x, int y, int w, int h, const unsigned int *src,
                        int sw, int sh, int bright_percent)
{
    if (!fb || !src || sw <= 0 || sh <= 0 || w <= 0 || h <= 0)
        return;
    /* crop the source to the aspect ratio of the target rect (cover) */
    int cw = sw, ch = sh, cx0 = 0, cy0 = 0;
    long long lhs = (long long)sw * h, rhs = (long long)sh * w;
    if (lhs > rhs) {
        cw = (int)(rhs / h);
        cx0 = (sw - cw) / 2;
    } else if (lhs < rhs) {
        ch = (int)(lhs / w);
        cy0 = (sh - ch) / 2;
    }
    if (cw <= 0 || ch <= 0)
        return;
    int br = bright_percent * g_dim / 100;
    if (br < 0) br = 0;
    if (br > 100) br = 100;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > PM_W ? PM_W : x + w;
    int y1 = y + h > PM_H ? PM_H : y + h;
    /* integer stepping for the source row; no division in the pixel loop */
    int ry = y0 - y;
    int sy = cy0 + ry * ch / h;
    int yacc = ry * ch % h;
    for (int py = y0; py < y1; py++) {
        if (sy < 0) sy = 0;
        if (sy >= sh) sy = sh - 1;
        const unsigned int *srow = src + sy * sw;
        unsigned int *drow = fb + py * PM_STRIDE;
        int rx = x0 - x;
        int sx = cx0 + rx * cw / w;
        int xacc = rx * cw % w;
        for (int px = x0; px < x1; px++) {
            unsigned int c = srow[sx];
            xacc += cw;
            while (xacc >= w) {
                xacc -= w;
                sx++;
            }
            if ((c >> 24) < 0x80)
                continue;   /* transparent pixel: keep the pixel under it */
            unsigned int r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
            if (br < 100) {
                r = r * (unsigned int)br / 100;
                g = g * (unsigned int)br / 100;
                b = b * (unsigned int)br / 100;
            }
            drow[px] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
        yacc += ch;
        while (yacc >= h) {
            yacc -= h;
            sy++;
        }
    }
}

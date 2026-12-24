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
    for (i = 0; i < PM_STRIDE * PM_H; i++)
        fb[i] = clear | 0xFF000000u;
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

void pm_gfx_text_scale(int x, int y, const char *s, unsigned int color, int scale)
{
    const char *p = s;
    int cx = x;
    if (!fb || scale < 1)
        return;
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

/* PSP Minimal - PS (HOME) menu inside a game. Kernel PRX for ARK-5.
 *
 * How it works:
 *  - loaded only in games (game, ms0:/SEPLUGINS/pspmin_menu.prx, on);
 *  - the Sony HOME dialog is switched off (sceImposeSetHomePopup(0));
 *    a short PS press opens this panel, a 1 s hold gives HOME back to Sony;
 *  - while the panel is open the game's user threads are suspended, the game
 *    input is masked, the game sound is muted, and the game frame is copied
 *    (darkened) into our own 512x272 RGB565 buffer shown on display layer 0;
 *  - the game's own framebuffer is never written, so closing the panel shows
 *    the same frame again;
 *  - close order: panel off, sound on, input unmasked, threads resumed;
 *  - no flash0 writes: settings live in ms0:/PSPMINIMAL/config.cfg;
 *  - watchdog thread: if the panel thread stops for 3 s, the game is resumed
 *    and HOME returns to the Sony dialog;
 *  - a screenshot is saved after the game runs again (no file I/O while paused). */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspctrl.h>
#include <pspctrl_kernel.h>
#include <pspdisplay.h>
#include <pspdisplay_kernel.h>
#include <psppower.h>
#include <psprtc.h>
#include <pspimpose.h>
#include <pspimpose_driver.h>
#include <pspinit.h>
#include <psploadexec_kernel.h>
#include <pspsysmem_kernel.h>
#include <pspthreadman_kernel.h>
#include <psploadcore.h>
#include <pspmodulemgr_kernel.h>
#include <pspiofilemgr.h>
#include <systemctrl.h>
#include "pm_font_data.h"

PSP_MODULE_INFO("PSPMinMenu", PSP_MODULE_KERNEL, 1, 0);

#define SCR_W      480
#define SCR_H      272
#define OV_STRIDE  512
#define PANEL_Y    160
#define PANEL_H    112
#define OV_BYTES    (OV_STRIDE * SCR_H * 2)
#define PANEL_BYTES (SCR_W * PANEL_H * 2)
#define SHOT_BYTES  (OV_STRIDE * SCR_H * 2)
#define ALL_BYTES   (OV_BYTES + PANEL_BYTES + SHOT_BYTES)

#define RGB565(r, g, b) ((u16)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define C_PANEL  RGB565(20, 26, 34)
#define C_SEL    RGB565(40, 56, 76)
#define C_ACCENT RGB565(0, 176, 255)
#define C_TEXT   RGB565(232, 238, 244)
#define C_DIM    RGB565(120, 132, 146)
#define C_GOOD   RGB565(70, 214, 140)
#define C_WARN   RGB565(255, 96, 96)

#define HOLD_MS        1000
#define AUTOCLOSE_MS   10000
#define WATCHDOG_MS    3000
#define BRIGHT_MIN     20
#define BRIGHT_MAX     84
#define BRIGHT_STEP    10
#define VOLUME_MAX     30
#define USER_BUTTONS   0xFFFF
#define PNG_BLK        8192     /* 8 KB IDAT blocks: 24 KB less kernel RAM than 32 KB */
#define CFG_BUF_SIZE   2600     /* config.cfg is ~1.3 KB and grows with app keys */

/* ---------------- tiny helpers (kernel libc is not linked) ---------------- */
static int k_len(const char *s) { int n = 0; while (s[n]) n++; return n; }
static void k_zero(void *p, int n) { unsigned char *b = (unsigned char *)p; while (n-- > 0) *b++ = 0; }
static void k_cpy(char *d, const char *s) { while ((*d++ = *s++) != 0) ; }
static void k_cat(char *d, const char *s) { d += k_len(d); while ((*d++ = *s++) != 0) ; }
static int k_cmp_n(const char *a, const char *b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i] != b[i])
            return 1;
    return 0;
}
static void k_cat_int(char *d, int v)
{
    char t[12];
    int n = 0, l = k_len(d);
    if (v < 0) { d[l++] = '-'; v = -v; }
    if (v == 0) t[n++] = '0';
    while (v > 0 && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) d[l++] = t[--n];
    d[l] = 0;
}
static void k_itoa(char *out, int v)
{
    out[0] = 0;
    k_cat_int(out, v);
}
static unsigned now_ms(void) { return sceKernelGetSystemTimeLow() / 1000; }

/* kernel-to-kernel import stub that the loader linked: "j target" */
static int linked(void *stub) { return stub && ((*(volatile u32 *)stub) >> 26) == 2; }

/* ---------------- state ---------------- */
static u16 *ov_draw;      /* cached view: draw here */
static void *ov_show;     /* uncached view: handed to the display */
static u16 *panel_buf;    /* 480x92 panel scratch */
static u16 *shot_buf;     /* untouched copy of the game frame for screenshots */
static SceUID ov_block = -1;
static int shown;
static int paused;
static volatile int in_menu;
static volatile unsigned heartbeat;
static volatile int rescued;
static volatile int home_disabled;
static SceUID susp[128];
static int nsusp;

static int lang_en;
static int saved_brightness = 60;
static int saved_volume = 20;
static int cur_bright = 60;
static int cur_volume = -1;
static int cfg_dirty;
static int shot_pending;
static volatile int fps_val;    /* game frames per second, measured while playing */

#define STICK_LOW  72
#define STICK_HIGH 184
#define ITEM_COUNT 5

static const char *T(const char *ru, const char *en) { return lang_en ? en : ru; }

/* ---------------- config: ms0:/PSPMINIMAL/config.cfg ---------------- */
static char cfg_path[64];
static char cfg_buf[CFG_BUF_SIZE];
static int cfg_len;
static int cfg_ok;   /* the whole file fits: safe to rewrite */

static int cfg_get_int(const char *key, int def)
{
    int klen = k_len(key);
    const char *p = cfg_buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == '#') { while (*p && *p != '\n') p++; continue; }
        const char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if ((int)(p - line) > klen && line[klen] == '=' && k_cmp_n(line, key, klen) == 0) {
            const char *v = line + klen + 1;
            int neg = 0, val = 0;
            while (v < p && *v == ' ') v++;
            if (v < p && *v == '-') { neg = 1; v++; }
            while (v < p && *v >= '0' && *v <= '9') { val = val * 10 + (*v - '0'); v++; }
            return neg ? -val : val;
        }
    }
    return def;
}

static void cfg_get_str(const char *key, char *out, int out_size)
{
    int klen = k_len(key), n = 0;
    const char *p = cfg_buf;
    out[0] = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        const char *line = p;
        while (*p && *p != '\n' && *p != '\r') p++;
        if ((int)(p - line) > klen && line[klen] == '=' && k_cmp_n(line, key, klen) == 0) {
            const char *v = line + klen + 1;
            while (v < p && *v == ' ') v++;
            while (v < p && n < out_size - 1) out[n++] = *v++;
            out[n] = 0;
            return;
        }
    }
}

static void cfg_load(void)
{
    k_cpy(cfg_path, "ms0:/PSPMINIMAL/config.cfg");
    cfg_len = 0;
    cfg_ok = 0;
    cfg_buf[0] = 0;
    SceUID fd = sceIoOpen(cfg_path, PSP_O_RDONLY, 0);
    if (fd < 0) {
        cfg_ok = 1;   /* no file yet: an empty buffer may be written */
        return;
    }
    int n = sceIoRead(fd, cfg_buf, sizeof(cfg_buf) - 1);
    sceIoClose(fd);
    if (n < 0) n = 0;
    cfg_buf[n] = 0;
    cfg_len = n;
    cfg_ok = n < (int)sizeof(cfg_buf) - 1;
}

static void cfg_write(void)
{
    sceIoMkdir("ms0:/PSPMINIMAL", 0777);
    SceUID fd = sceIoOpen(cfg_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, cfg_buf, cfg_len);
        sceIoClose(fd);
    }
}

/* Replaces "key=..." or appends it; all other lines are kept as they are. */
static void cfg_set_int(const char *key, int value)
{
    static char tmp[CFG_BUF_SIZE];
    char vb[16];
    int klen = k_len(key), n = 0, done = 0;
    const char *p = cfg_buf;
    k_itoa(vb, value);
    while (*p && n < (int)sizeof(tmp) - 40) {
        const char *line = p;
        while (*p && *p != '\n') p++;
        int llen = (int)(p - line);
        const char *q = line;
        while (q < p && (*q == ' ' || *q == '\t')) q++;
        if (!done && (int)(p - q) > klen && q[klen] == '=' && k_cmp_n(q, key, klen) == 0) {
            for (int i = 0; i < klen; i++) tmp[n++] = key[i];
            tmp[n++] = '=';
            for (const char *s = vb; *s; s++) tmp[n++] = *s;
            tmp[n++] = '\n';
            done = 1;
        } else {
            for (int i = 0; i < llen && n < (int)sizeof(tmp) - 2; i++) tmp[n++] = line[i];
            tmp[n++] = '\n';
        }
        if (*p == '\n') p++;
    }
    if (!done) {
        for (int i = 0; i < klen; i++) tmp[n++] = key[i];
        tmp[n++] = '=';
        for (const char *s = vb; *s; s++) tmp[n++] = *s;
        tmp[n++] = '\n';
    }
    tmp[n] = 0;
    for (int i = 0; i <= n; i++) cfg_buf[i] = tmp[i];
    cfg_len = n;
}

/* ---------------- display, brightness, volume ---------------- */
static int get_brightness(void)
{
    if (!linked((void *)sceDisplayGetBrightness))
        return -1;
    int lvl = -1, unk = 0;
    sceDisplayGetBrightness(&lvl, &unk);
    return lvl;
}

static void set_brightness(int level)
{
    if (linked((void *)sceDisplaySetBrightness))
        sceDisplaySetBrightness(level, 0);
}

static int clamp_b(int b)
{
    if (b < BRIGHT_MIN) b = BRIGHT_MIN;
    if (b > BRIGHT_MAX) b = BRIGHT_MAX;
    return b;
}

/* ---------------- overlay memory ---------------- */
static int ov_alloc(void)
{
    if (ov_block >= 0)
        return 1;
    static const int parts[2] = { 1, 2 };   /* kernel, then user */
    for (int i = 0; i < 2; i++) {
        ov_block = sceKernelAllocPartitionMemory(parts[i], "pspmin_menu", PSP_SMEM_High, ALL_BYTES, NULL);
        if (ov_block >= 0) {
            u32 phys = (u32)sceKernelGetBlockHeadAddr(ov_block) & 0x1FFFFFFF;
            ov_draw = (u16 *)(0x80000000u | phys);
            ov_show = (void *)(0xA0000000u | phys);
            panel_buf = ov_draw + OV_BYTES / 2;
            shot_buf = ov_draw + (OV_BYTES + PANEL_BYTES) / 2;
            return 1;
        }
    }
    ov_block = -1;
    return 0;
}

/* Copies the displayed game frame into shot_buf (original) and ov_draw (dimmed). */
static int copy_game_frame(void)
{
    void *top = 0;
    int bw = 0, fmt = 0;
    if (sceDisplayGetFrameBuf(&top, &bw, &fmt, PSP_DISPLAY_SETBUF_IMMEDIATE) < 0 || !top)
        return 0;
    if (bw < SCR_W)
        bw = SCR_W;
    /* the 480 visible columns are written below; the 32 padding columns of the
     * 512 stride are never shown, so they are not cleared */
    for (int y = 0; y < SCR_H; y++) {
        for (int x = 0; x < SCR_W; x++) {
            unsigned int r = 0, g = 0, b = 0;
            if (fmt == PSP_DISPLAY_PIXEL_FORMAT_8888) {
                u32 p = ((u32 *)top)[y * bw + x];
                r = p & 0xFF; g = (p >> 8) & 0xFF; b = (p >> 16) & 0xFF;
            } else if (fmt == PSP_DISPLAY_PIXEL_FORMAT_565) {
                u16 p = ((u16 *)top)[y * bw + x];
                r = ((p >> 11) & 31) << 3; g = ((p >> 5) & 63) << 2; b = (p & 31) << 3;
            } else if (fmt == PSP_DISPLAY_PIXEL_FORMAT_5551) {
                u16 p = ((u16 *)top)[y * bw + x];
                r = (p & 31) << 3; g = ((p >> 5) & 31) << 3; b = ((p >> 10) & 31) << 3;
            } else {
                u16 p = ((u16 *)top)[y * bw + x];
                r = (p & 15) << 4; g = ((p >> 4) & 15) << 4; b = ((p >> 8) & 15) << 4;
            }
            u16 c = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            shot_buf[y * OV_STRIDE + x] = c;
            unsigned int r2 = r * 140 / 255, g2 = g * 140 / 255, b2 = b * 140 / 255;
            ov_draw[y * OV_STRIDE + x] = (u16)(((r2 >> 3) << 11) | ((g2 >> 2) << 5) | (b2 >> 3));
        }
    }
    return 1;
}

static void close_overlay(void)
{
    if (shown) {
        sceDisplaySetFrameBufferInternal(0, 0, OV_STRIDE, 0, PSP_DISPLAY_SETBUF_NEXTFRAME);
        sceDisplayWaitVblankStart();
        sceDisplayWaitVblankStart();
        shown = 0;
    }
}

/* ---------------- panel drawing (480x92 RGB565) ---------------- */
static unsigned font_upper(unsigned c)
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 0x20;
    if (c == 0x451) return 0x401;
    return c;
}

static unsigned utf8_next(const char **ps)
{
    const unsigned char *s = (const unsigned char *)*ps;
    unsigned c = s[0];
    if (c == 0) return 0;
    if (c < 0x80) { *ps += 1; return c; }
    if ((c & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) { *ps += 2; return ((c & 0x1F) << 6) | (s[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *ps += 3;
        return ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    }
    *ps += 1;
    return '?';
}

static const unsigned char *glyph_of(unsigned cp)
{
    cp = font_upper(cp);
    for (int i = 0; i < PM_GLYPH_COUNT; i++)
        if (PM_GLYPHS[i].cp == cp)
            return PM_GLYPHS[i].r;
    return 0;
}

static int glyph_width(const unsigned char *g)
{
    int w = 0;
    /* glyphs are stored by columns: g[col] bits 0..7 are rows */
    for (int col = 0; col < 8; col++)
        if (g[col])
            w = col + 1;
    return w;
}

static int text_width(const char *s)
{
    int w = 0;
    const char *p = s;
    while (*p) {
        unsigned cp = utf8_next(&p);
        if (!cp) break;
        const unsigned char *g = glyph_of(cp);
        int gw = g ? glyph_width(g) : 0;
        w += gw ? gw + 1 : 3;
    }
    return w;
}

static void ptr_rect(int x, int y, int w, int h, u16 c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > PANEL_H) h = PANEL_H - y;
    for (int j = 0; j < h; j++) {
        u16 *row = panel_buf + (y + j) * SCR_W + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}

static void ptr_text(int x, int y, const char *s, u16 c)
{
    const char *p = s;
    int cx = x;
    while (*p) {
        unsigned cp = utf8_next(&p);
        if (!cp) break;
        const unsigned char *g = glyph_of(cp);
        int gw = g ? glyph_width(g) : 0;
        if (g) {
            for (int col = 0; col < 8; col++)
                for (int r = 0; r < 8; r++)
                    if (g[col] & (1 << r)) {
                        int px = cx + col, py = y + r;
                        if (px >= 0 && px < SCR_W && py >= 0 && py < PANEL_H)
                            panel_buf[py * SCR_W + px] = c;
                    }
        }
        cx += gw ? gw + 1 : 3;
    }
}

static void ptr_text_right(int xr, int y, const char *s, u16 c)
{
    ptr_text(xr - text_width(s), y, s, c);
}

static void panel_blit(void)
{
    for (int y = 0; y < PANEL_H; y++) {
        u16 *dst = ov_draw + (PANEL_Y + y) * OV_STRIDE;
        const u16 *src = panel_buf + y * SCR_W;
        for (int x = 0; x < SCR_W; x++) dst[x] = src[x];
    }
    sceKernelDcacheWritebackAll();
}

typedef struct {
    int sel;
    int bright;
    int volume;        /* -1: system volume API is not available */
    int off;           /* screen is off */
    int confirm;       /* quit dialog */
    int confirm_yes;
    int shot_marked;
    int warn;          /* video or recording may be running */
} Menu;

static const char *ITEM_RU[ITEM_COUNT] = { "ЯРКОСТЬ", "ГРОМКОСТЬ", "ЭКРАН", "СКРИНШОТ", "ВЫХОД ИЗ ИГРЫ" };
static const char *ITEM_EN[ITEM_COUNT] = { "BRIGHTNESS", "VOLUME", "SCREEN", "SCREENSHOT", "QUIT GAME" };

static int cpu_mhz_now(void)
{
    if (linked((void *)sctrlHENGetSpeed)) {
        u32 s = sctrlHENGetSpeed();
        if (s >= 100 && s <= 400)
            return (int)s;
    }
    return scePowerGetCpuClockFrequencyInt();
}

/* small stats window at the bottom of the panel: FPS, clocks, temperature */
static void draw_stats(void)
{
    char b[96];
    int temp = -1;
    if (linked((void *)scePowerGetBatteryTemp))
        temp = scePowerGetBatteryTemp();
    int bat = scePowerGetBatteryLifePercent();
    k_cpy(b, "FPS ");
    k_cat_int(b, fps_val);
    k_cat(b, T("  ЦП ", "  CPU "));
    k_cat_int(b, cpu_mhz_now());
    k_cat(b, T("  ШИНА ", "  BUS "));
    k_cat_int(b, scePowerGetBusClockFrequencyInt());
    k_cat(b, T("  ТЕМП ", "  TEMP "));
    if (temp > 0) {
        k_cat_int(b, temp);
        k_cat(b, "C");
    } else {
        k_cat(b, "-");
    }
    k_cat(b, T("  БАТ ", "  BAT "));
    if (bat >= 0) {
        k_cat_int(b, bat);
        k_cat(b, "%");
    } else {
        k_cat(b, "-");
    }
    ptr_rect(4, 88, SCR_W - 8, 19, C_PANEL);
    ptr_rect(4, 88, SCR_W - 8, 1, C_ACCENT);
    ptr_rect(4, 106, SCR_W - 8, 1, C_ACCENT);
    ptr_rect(4, 88, 1, 19, C_ACCENT);
    ptr_rect(SCR_W - 5, 88, 1, 19, C_ACCENT);
    ptr_text(10, 94, b, C_TEXT);
}

static void panel_draw(const Menu *m)
{
    ptr_rect(0, 0, SCR_W, PANEL_H, C_PANEL);
    ptr_rect(0, 0, SCR_W, 1, m->confirm ? C_WARN : C_ACCENT);
    ptr_text(6, 4, "PSP MINIMAL", C_ACCENT);
    ptr_text_right(474, 4, T("PS - ЗАКРЫТЬ", "PS - CLOSE"), C_DIM);

    if (m->confirm) {
        ptr_text(12, 22, T("ВЫЙТИ ИЗ ИГРЫ?", "QUIT THE GAME?"), C_TEXT);
        ptr_text(12, 40, T("НЕСОХРАНЁННЫЙ ПРОГРЕСС БУДЕТ ПОТЕРЯН.", "UNSAVED PROGRESS WILL BE LOST."), C_DIM);
        if (m->confirm_yes)
            ptr_rect(286, 57, 90, 18, C_SEL);
        else
            ptr_rect(152, 57, 90, 18, C_SEL);
        /* cancel and confirm are both red: the border tells the warning */
        ptr_text(160, 62, m->confirm_yes ? "  НЕТ" : "> НЕТ", C_WARN);
        ptr_text(292, 62, m->confirm_yes ? "> ДА" : "  ДА", C_WARN);
        ptr_text(6, 80, T("ВЛЕВО/ВПРАВО - ВЫБОР  X - ОК  O - ОТМЕНА", "LEFT/RIGHT - CHOOSE  X - OK  O - CANCEL"), C_DIM);
        draw_stats();
        return;
    }

    for (int i = 0; i < ITEM_COUNT; i++) {
        int col = i / 3, row = i % 3;
        int x = 8 + col * 238, y = 22 + row * 20;
        char v[40];
        v[0] = 0;
        if (i == m->sel)
            ptr_rect(x - 4, y - 4, 230, 17, C_SEL);
        ptr_text(x, y, lang_en ? ITEM_EN[i] : ITEM_RU[i], i == m->sel ? C_TEXT : C_DIM);
        if (i == 0) {
            k_cat_int(v, m->bright);
            k_cat(v, "%");
        } else if (i == 1) {
            if (m->volume >= 0) k_cat_int(v, m->volume);
            else k_cpy(v, T("КАЧЕЛЬКА", "SIDE KEYS"));
        } else if (i == 2) {
            k_cpy(v, T("ВЫКЛЮЧИТЬ", "TURN OFF"));
        } else if (i == 3) {
            k_cpy(v, m->shot_marked ? T("БУДЕТ СОХРАНЁН", "WILL BE SAVED") : T("СНЯТЬ", "CAPTURE"));
        } else {
            k_cpy(v, T("ВЫЙТИ", "QUIT"));
        }
        ptr_text_right(x + 222, y, v, i == m->sel ? C_ACCENT : C_DIM);
    }
    if (m->warn)
        ptr_text(6, 78, T("ВИДЕО/ЗАПИСЬ: ПАУЗА МОЖЕТ ПОВРЕДИТЬ РОЛИК",
                          "VIDEO/RECORDING: PAUSE MAY HURT THE CLIP"), C_WARN);
    else
        ptr_text(6, 78, T("ВВЕРХ/ВНИЗ - ВЫБОР  ВЛЕВО/ВПРАВО - ЗНАЧЕНИЕ  X - ДЕЙСТВИЕ",
                          "UP/DOWN - SELECT  LEFT/RIGHT - VALUE  X - ACTION"), C_DIM);
    draw_stats();
}

/* ---------------- pause / resume ---------------- */
static void pause_game(void)
{
    static SceUID ids[128];
    int n = 0;
    nsusp = 0;
    if (sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, 128, &n) < 0) {
        paused = 1;
        return;
    }
    if (n > 128) n = 128;
    SceUID me = sceKernelGetThreadId();
    for (int i = 0; i < n; i++) {
        if (ids[i] == me)
            continue;
        SceKernelThreadInfo info;
        k_zero(&info, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelReferThreadStatus(ids[i], &info) < 0)
            continue;
        if (!(info.attr & PSP_THREAD_ATTR_USER))
            continue;   /* kernel threads keep running */
        if (info.status & (PSP_THREAD_SUSPEND | PSP_THREAD_STOPPED | PSP_THREAD_KILLED))
            continue;
        if (sceKernelSuspendThread(ids[i]) >= 0)
            susp[nsusp++] = ids[i];
    }
    paused = 1;
}

static void resume_game(void)
{
    for (int i = nsusp - 1; i >= 0; i--)
        sceKernelResumeThread(susp[i]);
    nsusp = 0;
    paused = 0;
}

/* Best-effort check: is a video/music or recording task running?
 * The PSP has no common flag for this, so we look at user thread names.
 * A hit does not block the menu; the panel only shows a warning for 2.5 s. */
static int k_has_ci(const char *hay, const char *needle)
{
    for (const char *p = hay; *p; p++) {
        const char *a = p, *b = needle;
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca += 32;
            if (cb >= 'A' && cb <= 'Z') cb += 32;
            if (ca != cb) break;
            a++; b++;
        }
        if (!*b) return 1;
    }
    return 0;
}

static int media_busy(void)
{
    static const char *words[] = {
        "rec", "mpeg", "video", "avc", "codec", "psmf", "mp3", "movie"
    };
    static SceUID ids[128];
    int n = 0;
    if (sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, 128, &n) < 0)
        return 0;
    if (n > 128) n = 128;
    for (int i = 0; i < n; i++) {
        SceKernelThreadInfo info;
        k_zero(&info, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelReferThreadStatus(ids[i], &info) < 0)
            continue;
        if (!(info.attr & PSP_THREAD_ATTR_USER))
            continue;
        for (unsigned w = 0; w < sizeof(words) / sizeof(words[0]); w++)
            if (k_has_ci(info.name, words[w]))
                return 1;
    }
    return 0;
}

/* buttons plus the analog nub as LEFT/RIGHT/UP/DOWN */
static u32 pad_now(void)
{
    SceCtrlData pad;
    k_zero(&pad, sizeof(pad));
    if (sceCtrlPeekBufferPositive(&pad, 1) <= 0)
        return 0;
    u32 b = pad.Buttons;
    if (pad.Lx < STICK_LOW) b |= PSP_CTRL_LEFT;
    else if (pad.Lx > STICK_HIGH) b |= PSP_CTRL_RIGHT;
    if (pad.Ly < STICK_LOW) b |= PSP_CTRL_UP;
    else if (pad.Ly > STICK_HIGH) b |= PSP_CTRL_DOWN;
    return b;
}

/* ---------------- screenshot: PNG, RGB888, zlib stored blocks ---------------- */
static u32 crc32_update(u32 crc, const unsigned char *p, int n)
{
    crc = ~crc;
    while (n-- > 0) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static u32 adler32_update(u32 a, const unsigned char *p, int n)
{
    u32 s1 = a & 0xFFFFu, s2 = (a >> 16) & 0xFFFFu;
    while (n-- > 0) {
        s1 = (s1 + *p++) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static void wr32(unsigned char *p, u32 v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static unsigned char png_blk[PNG_BLK + 5];

static void png_flush_block(SceUID fd, u32 len, int final, u32 *crc_stream, u32 *adler)
{
    u16 nlen = (u16)~len;
    png_blk[0] = (unsigned char)(final ? 1 : 0);
    png_blk[1] = (unsigned char)(len & 0xFF);
    png_blk[2] = (unsigned char)(len >> 8);
    png_blk[3] = (unsigned char)(nlen & 0xFF);
    png_blk[4] = (unsigned char)(nlen >> 8);
    sceIoWrite(fd, png_blk, 5 + (int)len);
    *crc_stream = crc32_update(*crc_stream, png_blk, 5 + (int)len);
    *adler = adler32_update(*adler, png_blk + 5, (int)len);
}

static int save_png(const char *path)
{
    u32 raw = (u32)SCR_H * (1u + SCR_W * 3u);
    u32 full = raw / PNG_BLK, rem = raw % PNG_BLK;
    u32 idat = 2u + full * 5u + (rem ? 5u + rem : 0u) + 4u;
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0)
        return -1;

    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    sceIoWrite(fd, sig, 8);

    unsigned char ihdr[25];
    wr32(ihdr, 13);
    ihdr[4] = 'I'; ihdr[5] = 'H'; ihdr[6] = 'D'; ihdr[7] = 'R';
    wr32(ihdr + 8, SCR_W);
    wr32(ihdr + 12, SCR_H);
    ihdr[16] = 8; ihdr[17] = 2; ihdr[18] = 0; ihdr[19] = 0; ihdr[20] = 0;
    wr32(ihdr + 21, crc32_update(0, ihdr + 4, 17));
    sceIoWrite(fd, ihdr, 25);

    unsigned char ch[8];
    wr32(ch, idat);
    ch[4] = 'I'; ch[5] = 'D'; ch[6] = 'A'; ch[7] = 'T';
    sceIoWrite(fd, ch, 8);
    u32 crc_stream = crc32_update(0, ch + 4, 4);

    unsigned char zh[2] = { 0x78, 0x01 };
    sceIoWrite(fd, zh, 2);
    crc_stream = crc32_update(crc_stream, zh, 2);

    u32 adler = 1;
    u32 plen = 0, done = 0;
    unsigned char row[1 + SCR_W * 3];
    for (int y = 0; y < SCR_H; y++) {
        int rl = 1 + SCR_W * 3, off = 0;
        row[0] = 0;
        for (int x = 0; x < SCR_W; x++) {
            u16 c = shot_buf[y * OV_STRIDE + x];
            row[1 + x * 3] = (unsigned char)(((c >> 11) & 31) << 3);
            row[2 + x * 3] = (unsigned char)(((c >> 5) & 63) << 2);
            row[3 + x * 3] = (unsigned char)((c & 31) << 3);
        }
        while (off < rl) {
            u32 take = PNG_BLK - plen;
            if (take > (u32)(rl - off)) take = (u32)(rl - off);
            for (u32 i = 0; i < take; i++) png_blk[5 + plen + i] = row[off + (int)i];
            plen += take;
            off += (int)take;
            done += take;
            if (plen == PNG_BLK) {
                png_flush_block(fd, plen, done == raw, &crc_stream, &adler);
                plen = 0;
            }
        }
    }
    if (plen > 0)
        png_flush_block(fd, plen, done == raw, &crc_stream, &adler);

    unsigned char ad[4];
    wr32(ad, adler);
    sceIoWrite(fd, ad, 4);
    crc_stream = crc32_update(crc_stream, ad, 4);
    wr32(ch, crc_stream);
    sceIoWrite(fd, ch, 4);

    static const unsigned char iend[12] = { 0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82 };
    sceIoWrite(fd, iend, 12);
    sceIoClose(fd);
    return 0;
}

static void take_screenshot(void)
{
    sceIoMkdir("ms0:/PSP", 0777);
    sceIoMkdir("ms0:/PSP/SCREENSHOT", 0777);
    for (int i = 1; i < 1000; i++) {
        char p[64];
        int l;
        SceIoStat st;
        k_cpy(p, "ms0:/PSP/SCREENSHOT/shot_");
        l = k_len(p);
        p[l] = (char)('0' + (i / 100) % 10);
        p[l + 1] = (char)('0' + (i / 10) % 10);
        p[l + 2] = (char)('0' + i % 10);
        p[l + 3] = '.'; p[l + 4] = 'p'; p[l + 5] = 'n'; p[l + 6] = 'g'; p[l + 7] = 0;
        if (sceIoGetstat(p, &st) < 0) {
            save_png(p);
            return;
        }
    }
}

/* ---------------- the panel ---------------- */
enum { ACT_RESUME, ACT_EXIT, ACT_RESCUED };

static int run_menu(void)
{
    Menu m;
    int mute_ok = linked((void *)sceImposeSetParam);
    if (!ov_alloc())
        return -1;
    k_zero(&m, sizeof(m));
    m.sel = 0;
    m.bright = cur_bright > 0 ? clamp_b(cur_bright) : 60;
    m.volume = cur_volume;
    m.warn = media_busy();
    unsigned t_warn = now_ms();

    /* mute the game while the panel is open (before the pause) */
    if (mute_ok)
        sceImposeSetParam(PSP_IMPOSE_MUTE, 1);

    heartbeat = now_ms();
    in_menu = 1;
    pause_game();
    sceCtrlSetButtonIntercept(USER_BUTTONS, SCE_CTRL_MASK_IGNORE_BUTTONS);
    sceDisplayWaitVblankStart();
    sceDisplayWaitVblankStart();
    copy_game_frame();

    panel_draw(&m);
    panel_blit();
    if (sceDisplaySetFrameBufferInternal(0, ov_show, OV_STRIDE, PSP_DISPLAY_PIXEL_FORMAT_565, PSP_DISPLAY_SETBUF_NEXTFRAME) < 0) {
        sceCtrlSetButtonIntercept(USER_BUTTONS, SCE_CTRL_MASK_NO_MASK);
        if (mute_ok)
            sceImposeSetParam(PSP_IMPOSE_MUTE, 0);
        resume_game();
        in_menu = 0;
        return -1;
    }
    shown = 1;

    u32 last = pad_now();
    unsigned t_act = now_ms();
    int act = -1;
    int hold_dir = 0;
    unsigned hold_next = 0;

    while (act < 0) {
        sceDisplayWaitVblankStart();
        heartbeat = now_ms();
        if (rescued) { act = ACT_RESCUED; break; }

        u32 b = pad_now(), pr = b & ~last;
        unsigned t = now_ms();
        last = b;
        int dir = ((b & PSP_CTRL_LEFT) && !(b & PSP_CTRL_RIGHT)) ? -1
                : ((b & PSP_CTRL_RIGHT) && !(b & PSP_CTRL_LEFT)) ? 1 : 0;
        if (!dir)
            hold_dir = 0;
        if (m.warn && t - t_warn > 2500) {
            m.warn = 0;
            panel_draw(&m);
            panel_blit();
        }
        if (pr)
            t_act = t;

        if (pr & PSP_CTRL_HOME) {
            act = ACT_RESUME;
        } else if (m.off) {
            /* screen is dark: any button brings the picture back */
            if (pr) {
                m.off = 0;
                set_brightness(m.bright);
                panel_draw(&m);
                panel_blit();
            }
        } else if (m.confirm) {
            if (pr & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT)) {
                m.confirm_yes = !m.confirm_yes;
                panel_draw(&m);
                panel_blit();
            } else if (pr & PSP_CTRL_CROSS) {
                if (m.confirm_yes) {
                    act = ACT_EXIT;
                } else {
                    m.confirm = 0;
                    panel_draw(&m);
                    panel_blit();
                }
            } else if (pr & PSP_CTRL_CIRCLE) {
                m.confirm = 0;
                panel_draw(&m);
                panel_blit();
            }
        } else {
            int changed = 0;
            if (pr & PSP_CTRL_UP) { m.sel = (m.sel + ITEM_COUNT - 1) % ITEM_COUNT; changed = 1; hold_dir = 0; }
            if (pr & PSP_CTRL_DOWN) { m.sel = (m.sel + 1) % ITEM_COUNT; changed = 1; hold_dir = 0; }
            /* brightness and volume: tap to step, hold to repeat */
            if (dir && (m.sel == 0 || m.sel == 1)) {
                int fire = 0;
                if (hold_dir != dir) {
                    hold_dir = dir;
                    fire = 1;
                    hold_next = t + 400;
                } else if ((int)(t - hold_next) >= 0) {
                    fire = 1;
                    hold_next = t + 80;
                }
                if (fire && m.sel == 0) {
                    int nb = clamp_b(m.bright + dir * BRIGHT_STEP);
                    if (nb != m.bright) {
                        m.bright = nb;
                        set_brightness(nb);
                        changed = 1;
                    }
                } else if (fire && m.volume >= 0) {
                    int nv = m.volume + dir;
                    if (nv < 0) nv = 0;
                    if (nv > VOLUME_MAX) nv = VOLUME_MAX;
                    if (nv != m.volume) {
                        m.volume = nv;
                        if (linked((void *)sceImposeSetParam))
                            sceImposeSetParam(PSP_IMPOSE_MAIN_VOLUME, nv);
                        changed = 1;
                    }
                }
                if (fire)
                    changed = 1;
            } else if (dir) {
                hold_dir = 0;
            }
            if (pr & PSP_CTRL_CROSS) {
                if (m.sel == 2) {
                    /* screen off: the game stays paused */
                    m.off = 1;
                    set_brightness(0);
                    changed = 0;
                } else if (m.sel == 3) {
                    m.shot_marked = 1;
                    shot_pending = 1;
                    changed = 1;
                } else if (m.sel == 4) {
                    m.confirm = 1;
                    m.confirm_yes = 0;
                    changed = 1;
                }
                /* sel 0/1: value changes live; sel 1 without API: hint "SIDE KEYS" is shown */
            }
            if (pr & PSP_CTRL_CIRCLE)
                act = ACT_RESUME;
            if (changed) {
                panel_draw(&m);
                panel_blit();
            }
        }
        if (act < 0 && t - t_act > AUTOCLOSE_MS)
            act = ACT_RESUME;   /* 10 s without input: back to the game */
    }

    /* close order: 1) panel off, 2) sound on, 3) input + pause */
    close_overlay();
    if (m.off) {
        m.off = 0;
        set_brightness(m.bright);
    }
    if (mute_ok)
        sceImposeSetParam(PSP_IMPOSE_MUTE, 0);
    if (act != ACT_RESCUED) {
        unsigned t0 = now_ms();
        while ((pad_now() & USER_BUTTONS) && now_ms() - t0 < 1000)
            sceKernelDelayThread(10000);
        sceCtrlSetButtonIntercept(USER_BUTTONS, SCE_CTRL_MASK_NO_MASK);
        resume_game();
    }
    in_menu = 0;

    if (m.bright != cur_bright) { cur_bright = m.bright; saved_brightness = m.bright; cfg_dirty = 1; }
    if (m.volume >= 0 && m.volume != cur_volume) { cur_volume = m.volume; cfg_dirty = 1; }
    return act;
}

/* the game is running again: file I/O is allowed here */
static void after_menu(void)
{
    if (cfg_dirty) {
        /* reload first: an app or the telemetry plugin may have changed other
         * keys while the game was running; never write a stale buffer back */
        cfg_load();
        if (cfg_ok) {
            cfg_set_int("brightness", cur_bright);
            if (cur_volume >= 0)
                cfg_set_int("volume", cur_volume);
            cfg_write();
        }
        cfg_dirty = 0;
    }
    if (shot_pending) {
        shot_pending = 0;
        take_screenshot();
    }
}

/* ---------------- watchdog ---------------- */
static int watchdog_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    for (;;) {
        sceKernelDelayThread(500000);
        if (in_menu && paused && !rescued && now_ms() - heartbeat > WATCHDOG_MS) {
            rescued = 1;
            home_disabled = 1;      /* HOME goes back to the Sony dialog */
            close_overlay();
            sceCtrlSetButtonIntercept(USER_BUTTONS, SCE_CTRL_MASK_NO_MASK);
            resume_game();
            if (linked((void *)sceImposeSetHomePopup))
                sceImposeSetHomePopup(1);
        }
    }
    return 0;
}

/* ---------------- HOME handover to the Sony dialog ---------------- */
enum { H_OFF, H_WAIT, H_DIALOG };
static int hstate;
static unsigned h_t0;

static void popup(int on)
{
    if (linked((void *)sceImposeSetHomePopup))
        sceImposeSetHomePopup(on ? 1 : 0);
}

/* Sony dialog on: a synthetic HOME press for impose, then wait for the user
 * to close the dialog (Circle, Cross or HOME again) or for 30 s. */
static void handover_start(void)
{
    popup(1);
    if (linked((void *)sceCtrlSetButtonIntercept)) {
        sceCtrlSetButtonIntercept(PSP_CTRL_HOME, SCE_CTRL_MASK_APPLY_BUTTONS);
        sceKernelDelayThread(60000);
        sceCtrlSetButtonIntercept(PSP_CTRL_HOME, SCE_CTRL_MASK_NO_MASK);
    }
    hstate = H_DIALOG;
    h_t0 = now_ms();
}

/* ---------------- main thread ---------------- */
static int main_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    sceKernelDelayThread(800000);   /* let the game start */

    /* PSP Minimal's own apps are not games: leave the PS button to the system
     * there (no panel, no HOME popup change). */
    {
        char *fn = sceKernelInitFileName();
        if (fn && k_has_ci(fn, "pspmin"))
            return 0;
    }

    cfg_load();
    {
        char lg[8];
        cfg_get_str("lang", lg, sizeof(lg));
        lang_en = (lg[0] == 'e' || lg[0] == 'E');
        saved_brightness = cfg_get_int("brightness", 60);
        saved_volume = cfg_get_int("volume", 20);
    }
    {
        int b = get_brightness();
        cur_bright = b > 0 ? clamp_b(b) : clamp_b(saved_brightness);
        if (linked((void *)sceImposeGetParam) && linked((void *)sceImposeSetParam)) {
            int v = sceImposeGetParam(PSP_IMPOSE_MAIN_VOLUME);
            cur_volume = (v >= 0 && v <= VOLUME_MAX) ? v : saved_volume;
        } else {
            cur_volume = -1;
        }
    }

    int armed = 1;
    void *need[] = {
        (void *)sceImposeSetHomePopup, (void *)sceImposeGetHomePopup,
        (void *)sceCtrlPeekBufferPositive, (void *)sceCtrlSetButtonIntercept,
        (void *)sceDisplaySetFrameBufferInternal, (void *)sceDisplayGetFrameBuf,
        (void *)sceDisplayWaitVblankStart, (void *)sceKernelGetThreadmanIdList,
        (void *)sceKernelReferThreadStatus, (void *)sceKernelSuspendThread,
        (void *)sceKernelResumeThread, (void *)sceKernelAllocPartitionMemory,
        (void *)sceKernelGetBlockHeadAddr, (void *)sceKernelFreePartitionMemory,
        (void *)sceKernelDcacheWritebackAll
    };
    for (unsigned i = 0; i < sizeof(need) / sizeof(need[0]); i++)
        if (!linked(need[i]))
            armed = 0;
    if (armed && sceImposeSetHomePopup(0) < 0)
        armed = 0;

    /* the analog nub is used for the menu too (some games use digital mode) */
    if (linked((void *)sceCtrlSetSamplingMode))
        sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);

    u32 last = pad_now();
    int home_down = 0, ignore_home = 0;
    unsigned t_home = 0, t_popup = now_ms(), t_boot = t_popup;
    int b_applied = 0;
    static void *fb_prev;
    unsigned t_fps = t_popup, fps_frames = 0;

    for (;;) {
        sceKernelDelayThread(10000);
        unsigned t = now_ms();
        u32 b = pad_now(), pr = b & ~last;

        /* FPS estimate: count framebuffer switches while the game runs */
        if (in_menu) {
            t_fps = t;
            fps_frames = 0;
        } else {
            void *fb = 0;
            int bw = 0, fmt = 0;
            if (sceDisplayGetFrameBuf(&fb, &bw, &fmt, PSP_DISPLAY_SETBUF_IMMEDIATE) == 0 && fb) {
                if (fb != fb_prev) {
                    fb_prev = fb;
                    fps_frames++;
                }
            }
            if (t - t_fps >= 1000) {
                fps_val = (int)(fps_frames * 1000 / (t - t_fps));
                fps_frames = 0;
                t_fps = t;
            }
        }

        /* re-apply the saved brightness once the game has settled */
        if (!b_applied && t - t_boot > 2500) {
            b_applied = 1;
            if (saved_brightness > 0)
                set_brightness(clamp_b(saved_brightness));
        }

        if (hstate != H_OFF) {
            if (pr & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS | PSP_CTRL_HOME)) {
                if (t - h_t0 > 500) {
                    popup(0);
                    hstate = H_OFF;
                    last = pad_now();
                    continue;
                }
            } else if (t - h_t0 > 30000) {
                popup(0);
                hstate = H_OFF;
            }
            last = b;
            continue;
        }

        if (!armed || home_disabled) {
            last = b;
            continue;
        }

        /* a game may switch the HOME popup on again: keep it off */
        if (t - t_popup >= 1000) {
            t_popup = t;
            if (linked((void *)sceImposeGetHomePopup) && sceImposeGetHomePopup() != 0)
                sceImposeSetHomePopup(0);
        }
        if (ignore_home) {
            if (!(b & PSP_CTRL_HOME))
                ignore_home = 0;
            last = b;
            continue;
        }

        if (pr & PSP_CTRL_HOME) {
            home_down = 1;
            t_home = t;
        } else if (home_down && !(b & PSP_CTRL_HOME)) {
            /* released: short press -> our panel */
            home_down = 0;
            if (t - t_home < HOLD_MS) {
                int act = run_menu();
                if (act < 0) {
                    handover_start();
                } else {
                    after_menu();
                    if (act == ACT_EXIT) {
                        if (linked((void *)sceKernelExitVSHVSH))
                            sceKernelExitVSHVSH(NULL);
                    }
                    if (pad_now() & PSP_CTRL_HOME)
                        ignore_home = 1;
                    last = pad_now();
                    continue;
                }
            }
        } else if (home_down && t - t_home >= HOLD_MS) {
            /* 1 s hold: the Sony dialog */
            home_down = 0;
            handover_start();
        }
        last = b;
    }
    return 0;
}

int module_start(SceSize args, void *argp)
{
    (void)args; (void)argp;
    if (sceKernelInitKeyConfig() != PSP_INIT_KEYCONFIG_GAME)
        return 0;
    SceUID th = sceKernelCreateThread("PSPMinMenu", main_thread, 0x18, 0x4000, 0, NULL);
    if (th >= 0)
        sceKernelStartThread(th, 0, NULL);
    SceUID wd = sceKernelCreateThread("PSPMinMenuWd", watchdog_thread, 0x17, 0x1000, 0, NULL);
    if (wd >= 0)
        sceKernelStartThread(wd, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args; (void)argp;
    return 0;
}

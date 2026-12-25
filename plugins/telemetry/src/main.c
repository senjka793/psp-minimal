/* PSP Minimal - telemetry overlay for games. Kernel PRX for ARK-5.
 *
 * What it shows in a game (a small card at the top left, drawn into the game's
 * own VRAM framebuffer):
 *   FPS 60        frames per second: how often the displayed frame buffer
 *                 address changes (double/triple buffering games)
 *   CPU 43%       CPU busy share: 100% minus the time the kernel idle threads
 *                 (idle0, idle1) ran during the last second (estimate)
 *   CELL/BUS MHz  the clocks now (sctrlHENGetSpeed / scePower)
 *   BAT 27C 78%   battery temperature (the only temperature the PSP has) and
 *                 the battery charge
 *
 * Why there is no CPU load and no CPU temperature from a sensor:
 *  - the PSP has a single CPU core and no API, register or counter that
 *    reports its load; the idle threads are the only way to estimate it;
 *  - the PSP has no CPU or GPU temperature sensor at all; only the battery
 *    pack reports its temperature (scePowerGetBatteryTemp).
 *
 * How it works:
 *  - the module is loaded by ARK with the game (PLUGINS.TXT line
 *    "game, ms0:/SEPLUGINS/pspmin_tel.prx, on");
 *  - one kernel thread wakes every 15 ms (sceKernelDelayThread, never a
 *    display wait: a thread blocked in the display driver cannot be stopped
 *    when the game ends), reads the displayed buffer with
 *    sceDisplayGetFrameBuf, and writes the card into every game buffer it has
 *    seen (all buffers in VRAM 0x04000000..0x041FFFFF, through the uncached
 *    mirror 0x44000000: no cache flush is needed and no VRAM is read back);
 *  - buffers outside VRAM (homebrew that keeps its frame in main RAM) are
 *    skipped: writing into memory we do not own can hang the PSP;
 *  - the game's frame is never replaced and the display modes are not
 *    changed, so a game that is not covered here keeps its own picture;
 *  - no flash0/flash1 writes; the state is a "telemetry" key in
 *    ms0:/PSPMINIMAL/config.cfg (default 1);
 *  - hold L + R + SELECT for one second to switch the overlay on/off while a
 *    game runs; the new value is saved to config.cfg.
 *  - over our own apps (file name contains "pspmin") the plugin stays off.
 */
#include <pspkernel.h>
#include <pspsdk.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspdisplay_kernel.h>
#include <psppower.h>
#include <pspthreadman_kernel.h>
#include <pspinit.h>
#include <systemctrl.h>
#include "pm_font_data.h"

PSP_MODULE_INFO("PSPMinTel", PSP_MODULE_KERNEL, 1, 0);

#define SCREEN_W   480
#define SCREEN_H   272
#define ROW_PITCH  9
#define MAXROWS    4
#define ROW_CHARS  28
#define FRAME_US   15000    /* loop pace: about one frame */
#define HOLD_MS    1000     /* L + R + SELECT held this long: on/off */
#define GRACE_MS   2000     /* no drawing while the game sets up its display */
#define FB_MAX     4
#define COMBO      (PSP_CTRL_LTRIGGER | PSP_CTRL_RTRIGGER | PSP_CTRL_SELECT)
#define CFG_PATH   "ms0:/PSPMINIMAL/config.cfg"
#define LOG_PATH   "ms0:/PSPMINIMAL/tel.log"
#define CFG_BUF    2048

#define VRAM_PHYS_LO 0x04000000u
#define VRAM_PHYS_HI 0x04200000u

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
    unsigned int u = v < 0 ? (unsigned int)-v : (unsigned int)v;
    if (v < 0) d[l++] = '-';
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 11);
    while (n > 0) d[l++] = t[--n];
    d[l] = 0;
}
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
static unsigned int now_ms(void) { return sceKernelGetSystemTimeLow() / 1000; }

/* kernel-to-kernel import stub that the loader linked: "j target" */
static int linked(void *stub) { return stub && ((*(volatile unsigned int *)stub) >> 26) == 2; }

/* ---------------- state ---------------- */
static volatile int running = 1;
static SceUID th_id = -1;
static int tel_on = 1;

/* ---------------- config: ms0:/PSPMINIMAL/config.cfg ---------------- */
static char cfg_buf[CFG_BUF];
static int cfg_len;
static int cfg_fits;   /* the whole file was read: it can be rewritten safely */

static void cfg_load(void)
{
    cfg_buf[0] = 0;
    cfg_len = 0;
    cfg_fits = 0;
    SceUID fd = sceIoOpen(CFG_PATH, PSP_O_RDONLY, 0);
    if (fd < 0)
        return;
    int n = sceIoRead(fd, cfg_buf, CFG_BUF - 1);
    sceIoClose(fd);
    if (n < 0) n = 0;
    cfg_buf[n] = 0;
    cfg_len = n;
    cfg_fits = n < CFG_BUF - 1;
}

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

/* Replaces "key=..." or appends it; all other lines are kept. If the file did
 * not fit into cfg_buf it is left untouched (it is only bigger than 2 KB). */
static void cfg_set_int(const char *key, int value)
{
    if (!cfg_fits)
        return;
    static char tmp[CFG_BUF];
    char vb[12];
    int klen = k_len(key), n = 0, done = 0;
    const char *p = cfg_buf;
    vb[0] = 0;
    k_cat_int(vb, value);
    while (*p && n < CFG_BUF - 48) {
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
            for (int i = 0; i < llen && n < CFG_BUF - 2; i++) tmp[n++] = line[i];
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

    sceIoMkdir("ms0:/PSPMINIMAL", 0777);
    SceUID fd = sceIoOpen(CFG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, cfg_buf, cfg_len);
        sceIoClose(fd);
    }
}

/* one short line to ms0:/PSPMINIMAL/tel.log (start and toggles only, never per frame) */
static void tel_log(const char *what, int num)
{
    char line[80];
    k_cpy(line, "tel: ");
    k_cat(line, what);
    if (num >= 0) {
        k_cat(line, "=");
        k_cat_int(line, num);
    }
    k_cat(line, "\n");
    sceIoMkdir("ms0:/PSPMINIMAL", 0777);
    SceUID fd = sceIoOpen(LOG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite(fd, line, k_len(line));
        sceIoClose(fd);
    }
}

/* ---------------- clocks, battery ---------------- */
static int cpu_mhz_now(void)
{
    if (linked((void *)sctrlHENGetSpeed)) {
        unsigned int s = sctrlHENGetSpeed();
        if (s >= 100 && s <= 400)
            return (int)s;
    }
    if (linked((void *)scePowerGetCpuClockFrequencyInt))
        return scePowerGetCpuClockFrequencyInt();
    return 0;
}

static int bus_mhz_now(void)
{
    if (linked((void *)scePowerGetBusClockFrequencyInt))
        return scePowerGetBusClockFrequencyInt();
    return 0;
}

/* ---------------- CPU load from the idle threads ----------------
 * The PSP has one CPU and no load counter. The kernel idle threads idle0 and
 * idle1 run only when nothing else does, so the time they ran during a second
 * is the part of the CPU that was free: load = 100 - idle. If the threads are
 * not found the load is shown as "--". */
static SceUID idle_id[2];
static int n_idle;

static void find_idle(void)
{
    SceUID ids[96];
    int n = 0;
    n_idle = 0;
    if (sceKernelGetThreadmanIdList(SCE_KERNEL_TMID_Thread, ids, 96, &n) < 0)
        return;
    if (n > 96) n = 96;
    for (int i = 0; i < n && n_idle < 2; i++) {
        SceKernelThreadInfo info;
        k_zero(&info, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelReferThreadStatus(ids[i], &info) < 0)
            continue;
        const char *nm = info.name;
        if (k_cmp_n(nm, "idle0", 6) == 0 && nm[5] == 0)
            idle_id[n_idle++] = ids[i];
        else if (k_cmp_n(nm, "idle1", 6) == 0 && nm[5] == 0)
            idle_id[n_idle++] = ids[i];
    }
}

static unsigned long long idle_us(void)
{
    unsigned long long us = 0;
    for (int i = 0; i < n_idle; i++) {
        SceKernelThreadInfo info;
        k_zero(&info, sizeof(info));
        info.size = sizeof(info);
        if (sceKernelReferThreadStatus(idle_id[i], &info) == 0)
            us += ((unsigned long long)info.runClocks.hi << 32) | info.runClocks.low;
    }
    return us;
}

/* ---------------- the lines and the card ---------------- */
static char rows[MAXROWS][ROW_CHARS];
static int nrows;
static int card_w;

static int glyph_width(const unsigned char *g)
{
    int w = 0;
    for (int col = 0; col < 8; col++)
        if (g[col])
            w = col + 1;
    return w;
}

static const unsigned char *glyph_of(unsigned cp)
{
    for (int i = 0; i < PM_GLYPH_COUNT; i++)
        if (PM_GLYPHS[i].cp == cp)
            return PM_GLYPHS[i].r;
    return 0;
}

static int text_width(const char *s)
{
    int w = 0;
    for (const char *p = s; *p; p++) {
        const unsigned char *g = glyph_of((unsigned char)*p);
        int gw = g ? glyph_width(g) : 0;
        w += gw ? gw + 1 : 3;
    }
    return w;
}

static void row_begin(void) { rows[nrows][0] = 0; }
static void row_add(const char *s) { k_cat(rows[nrows], s); }
static void row_add_int(int v) { k_cat_int(rows[nrows], v); }
static void row_end(void)
{
    int w = text_width(rows[nrows]);
    if (w > card_w)
        card_w = w;
    nrows++;
}

/* fps, load < 0: not known; temp <= 0: not known; bat < 0: not known */
static void build_rows(int fps, int load, int cpu, int bus, int temp, int bat)
{
    nrows = 0;
    card_w = 0;
    row_begin(); row_add("FPS ");
    if (fps >= 0) row_add_int(fps); else row_add("--");
    row_end();
    row_begin(); row_add("CPU ");
    if (load >= 0) { row_add_int(load); row_add("%"); } else row_add("--");
    row_end();
    row_begin();
    row_add_int(cpu); row_add("/"); row_add_int(bus); row_add(" MHz");
    row_end();
    row_begin(); row_add("BAT ");
    if (temp > 0) { row_add_int(temp); row_add("C"); } else row_add("-");
    if (bat >= 0) { row_add(" "); row_add_int(bat); row_add("%"); }
    row_end();
}

/* ---------------- drawing into the game's frame ----------------
 * Colours: 0 black, 1 white. Per pixel format: 565, 5551, 4444 (alpha bit
 * set for opaque) and 8888 (ABGR). The frame is written through the uncached
 * VRAM mirror, so nothing is written back to RAM and no VRAM is read. ---------- */
static const unsigned short k16[3][2] = {
    { 0x0000, 0xFFFF },   /* 565 */
    { 0x8000, 0xFFFF },   /* 5551: bit 15 = opaque */
    { 0xF000, 0xFFFF },   /* 4444: top nibble = opaque */
};
static const unsigned int k32[2] = { 0xFF000000u, 0xFFFFFFFFu };

static void fb_dot(void *fb, int stride, int fmt, int x, int y, int colour)
{
    if (x < 0 || y < 0 || x >= SCREEN_W || y >= SCREEN_H)
        return;
    if (fmt == PSP_DISPLAY_PIXEL_FORMAT_8888)
        ((unsigned int *)fb)[y * stride + x] = k32[colour];
    else if (fmt >= 0 && fmt <= 2)
        ((unsigned short *)fb)[y * stride + x] = k16[fmt][colour];
}

static void fb_box(void *fb, int stride, int fmt, int x0, int y0, int w, int h)
{
    for (int y = 0; y < h; y++) {
        int edge_row = (y == 0 || y == h - 1);
        for (int x = 0; x < w; x++)
            fb_dot(fb, stride, fmt, x0 + x, y0 + y, (edge_row || x == 0 || x == w - 1) ? 1 : 0);
    }
}

static void draw_card(void *fb, int stride, int fmt)
{
    const int bx = 3, by = 3;
    fb_box(fb, stride, fmt, bx, by, card_w + 6, nrows * ROW_PITCH + 5);
    for (int i = 0; i < nrows; i++) {
        int cx = bx + 3, cy = by + 2 + i * ROW_PITCH;
        for (const char *p = rows[i]; *p; p++) {
            const unsigned char *g = glyph_of((unsigned char)*p);
            int gw = g ? glyph_width(g) : 0;
            if (g) {
                for (int col = 0; col < 8; col++) {
                    unsigned char bits = g[col];
                    if (!bits)
                        continue;
                    for (int r = 0; r < 8; r++)
                        if (bits & (1 << r))
                            fb_dot(fb, stride, fmt, cx + col, cy + r, 1);
                }
            }
            cx += gw ? gw + 1 : 3;
        }
    }
}

/* the game's frame buffers seen so far (double/triple buffering: the overlay
 * goes into all of them, so whichever one is on screen has it) */
static unsigned int fbs[FB_MAX];
static int fbw[FB_MAX], fbf[FB_MAX];
static int nfb, fb_next;

static void fbs_add(unsigned int a, int w, int f)
{
    if (!a)
        return;
    for (int i = 0; i < nfb; i++)
        if (fbs[i] == a) {
            fbw[i] = w;
            fbf[i] = f;
            return;
        }
    fbs[fb_next] = a;
    fbw[fb_next] = w;
    fbf[fb_next] = f;
    fb_next = (fb_next + 1) % FB_MAX;
    if (nfb < FB_MAX)
        nfb++;
}

static int is_vram(const void *p)
{
    unsigned int a = (unsigned int)p & 0x1FFFFFFFu;
    return a >= VRAM_PHYS_LO && a < VRAM_PHYS_HI;
}

static void draw_all(void)
{
    for (int i = 0; i < nfb; i++) {
        if (fbw[i] < SCREEN_W || fbf[i] < PSP_DISPLAY_PIXEL_FORMAT_565 ||
            fbf[i] > PSP_DISPLAY_PIXEL_FORMAT_8888)
            continue;
        /* uncached VRAM mirror: 0x04000000 -> 0x44000000 */
        void *fb = (void *)((fbs[i] & 0x1FFFFFFFu) | 0x40000000u);
        draw_card(fb, fbw[i], fbf[i]);
    }
}

/* ---------------- the thread ---------------- */
static int is_own_app(void)
{
    char *fn = sceKernelInitFileName();
    return fn && k_has_ci(fn, "pspmin");
}

static int tel_thread(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    sceKernelDelayThread(1500000);   /* let the game start */
    if (!running)
        return 0;
    cfg_load();
    tel_on = cfg_get_int("telemetry", 1) ? 1 : 0;
    find_idle();
    tel_log("start", tel_on);

    unsigned int t0 = now_ms();
    unsigned int t_sec = t0;
    unsigned long long wall0 = (unsigned long long)sceKernelGetSystemTimeWide();
    unsigned long long idle0 = idle_us();
    void *last = 0;
    int flips = 0;
    int m_fps = -1, m_load = -1;
    int m_cpu = cpu_mhz_now(), m_bus = bus_mhz_now();
    int m_temp = -1, m_bat = -1;
    int held = 0;
    unsigned int t_hold = 0;
    build_rows(m_fps, m_load, m_cpu, m_bus, m_temp, m_bat);

    for (;;) {
        sceKernelDelayThread(FRAME_US);
        if (!running)
            break;
        unsigned int now = now_ms();

        /* L + R + SELECT held 1 s: overlay on/off (one change per hold) */
        SceCtrlData pad;
        k_zero(&pad, sizeof(pad));
        if (sceCtrlPeekBufferPositive(&pad, 1) > 0 && (pad.Buttons & COMBO) == COMBO) {
            if (!held) {
                held = 1;
                t_hold = now;
            } else if (held == 1 && (int)(now - t_hold) >= HOLD_MS) {
                held = 2;
                tel_on = tel_on ? 0 : 1;
                cfg_set_int("telemetry", tel_on);
                tel_log("toggle", tel_on);
            }
        } else {
            held = 0;
        }

        /* the frame the display shows now */
        void *game = 0;
        int gw = 0, gf = 0;
        if (sceDisplayGetFrameBuf(&game, &gw, &gf, PSP_DISPLAY_SETBUF_IMMEDIATE) >= 0 && game) {
            if (game != last) {
                flips++;
                last = game;
            }
            if (gw >= SCREEN_W && is_vram(game))
                fbs_add((unsigned int)game, gw, gf);
        }

        /* once a second: the numbers */
        if ((int)(now - t_sec) >= 1000) {
            unsigned int span = now - t_sec;
            unsigned long long wall = (unsigned long long)sceKernelGetSystemTimeWide();
            unsigned long long idle = idle_us();
            m_fps = flips > 0 ? (int)((unsigned int)flips * 1000u / span) : -1;
            unsigned int di = (unsigned int)(idle - idle0);
            unsigned int dw = (unsigned int)(wall - wall0);
            m_load = (n_idle > 0 && dw >= 100) ? 100 - (int)(di / (dw / 100)) : -1;
            if (m_load < 0 || m_load > 100)
                m_load = -1;
            m_cpu = cpu_mhz_now();
            m_bus = bus_mhz_now();
            m_temp = linked((void *)scePowerGetBatteryTemp) ? scePowerGetBatteryTemp() : -1;
            m_bat = linked((void *)scePowerGetBatteryLifePercent) ? scePowerGetBatteryLifePercent() : -1;
            build_rows(m_fps, m_load, m_cpu, m_bus, m_temp, m_bat);
            flips = 0;
            t_sec = now;
            idle0 = idle;
            wall0 = wall;
        }

        if (!tel_on)
            continue;
        if ((int)(now - t0) < GRACE_MS)   /* the game is still setting up its display */
            continue;
        draw_all();
    }
    return 0;
}

int module_start(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    if (sceKernelInitKeyConfig() != PSP_INIT_KEYCONFIG_GAME)
        return 0;
    if (is_own_app())
        return 0;
    th_id = sceKernelCreateThread("PSPMinTel", tel_thread, 0x12, 0x2800, 0, NULL);
    if (th_id >= 0)
        sceKernelStartThread(th_id, 0, NULL);
    return 0;
}

int module_stop(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    running = 0;
    if (th_id >= 0) {
        /* the thread paces on sceKernelDelayThread, so it ends within ~15 ms;
         * if it is stuck, end it - it is never inside a display wait */
        SceUInt timeout = 150000;
        if (sceKernelWaitThreadEnd(th_id, &timeout) < 0)
            sceKernelTerminateThread(th_id);
        sceKernelDeleteThread(th_id);
        th_id = -1;
    }
    return 0;
}

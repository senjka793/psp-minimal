/* PSP Minimal - main panel (home screen).
 * - top bar: battery, Wi-Fi, free space, clock
 * - home: "Continue" banner with a darkened picture of the last app/game, tiles row below
 * - one row of tiles: Games, Downloads, Files, Music, Settings
 * - Select: quick switches (Wi-Fi, overclock, brightness, plugins)
 * - L: phone-like control shade (shared module pm_shade)
 * - boot watchdog: after 3 failed starts only the recovery screen is shown
 * - overclock rollback: 2 failed starts after overclock -> safe 333 MHz */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <psppower.h>
#include <psprtc.h>
#include <pspwlan.h>
#include <pspumd.h>
#include <psploadexec_kernel.h>
#include <systemctrl.h>
#include <systemctrl_se.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinLauncher", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL  PM_COLOR(24, 30, 39)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

enum { ST_HOME, ST_GAMES, ST_QUICK, ST_PLUGINS, ST_RECOVERY, ST_MSG, ST_CYBER };

static PmConfig cfg;
static int state = ST_HOME;
static int sel_tile, sel_game, sel_quick, sel_plugin, sel_recovery;
static int cyber_freq = 350;   /* CYBER confirmation dialog */
static char message[160];
static int msg_ttl;
static int msg_prev = ST_HOME;

/* control shade (L button): shared module */
static PmShade shade;

/* "continue" banner: last launched app or game */
static int last_ok;          /* saved item exists on the card */
static char last_path[192];
static char last_name[64];
static int last_iso;
static int art_ok;           /* picture of the last item is decoded */
static int art_w, art_h;

static unsigned int now_ms(void) { return sceKernelGetSystemTimeLow() / 1000; }

/* ---------------- small file helpers ---------------- */
static int read_int_file(const char *path, int def)
{
    char b[24];
    int n = pm_read_file(path, b, sizeof(b) - 1);
    if (n <= 0)
        return def;
    b[n] = 0;
    return atoi(b);
}

static void write_int_file(const char *path, int v)
{
    char b[24];
    snprintf(b, sizeof(b), "%d\n", v);
    pm_write_file(path, b, (int)strlen(b));
}

static void show_msg(const char *m)
{
    strncpy(message, m, sizeof(message) - 1);
    message[sizeof(message) - 1] = 0;
    msg_ttl = 180;
    /* the message is drawn only in ST_MSG: switch to it and remember where to go back */
    if (state != ST_MSG) {
        if (state != ST_RECOVERY)
            msg_prev = state;
        state = ST_MSG;
    }
}

/* ---------------- overclock ----------------
 * Modes shown in the quick switches: ECO+ (266), BALANCE (333), CYBER (334..366).
 * oc_exp_cpu >= 334 means CYBER (it was used by older versions too). */
#define OC_CYBER_DEF 350

static int oc_mode_of(const PmConfig *c)
{
    int exp = pm_cfg_get_int(c, "oc_exp_cpu", 0);
    if (exp >= 334 && exp <= 366)
        return 2;   /* CYBER */
    return pm_cfg_get_int(c, "oc_cpu", 333) <= 266 ? 0 : 1;   /* ECO+ or BALANCE */
}

static int oc_freq_of(const PmConfig *c)
{
    int mode = oc_mode_of(c);
    if (mode == 2)
        return pm_cfg_get_int(c, "oc_exp_cpu", OC_CYBER_DEF);
    int cpu = pm_cfg_get_int(c, "oc_cpu", 333);
    if (mode == 0) {
        if (cpu < 222 || cpu > 266)
            cpu = 266;
    } else if (cpu < 267 || cpu > 333) {
        cpu = 333;
    }
    return cpu;
}

static void apply_oc(const PmConfig *c)
{
    pm_power_set_cpu(oc_freq_of(c));
}

/* Called once on every start. If the previous start was experimental and the
 * system did not reach the 15 s mark twice in a row, go back to 333/222. */
static void oc_boot_check(PmConfig *c, int *reset_needed)
{
    if (pm_cfg_get_int(c, "oc_pending", 0) != 1)
        return;
    int boots = pm_cfg_get_int(c, "oc_boots", 0) + 1;
    if (boots >= 2) {
        pm_cfg_set_int(c, "oc_pending", 0);
        pm_cfg_set_int(c, "oc_boots", 0);
        pm_cfg_set_int(c, "oc_exp_cpu", 0);
        pm_cfg_set_int(c, "oc_cpu", 333);
        pm_cfg_set_int(c, "oc_mode", 1);
        pm_cfg_save(c);
        *reset_needed = 1;
    } else {
        pm_cfg_set_int(c, "oc_boots", boots);
        pm_cfg_save(c);
    }
}

/* ---------------- games ---------------- */
#define MAX_GAMES 48
typedef struct {
    char name[64];
    char path[160];
    int  iso;
} Game;

static Game games[MAX_GAMES];
static int ngames;

static int interesting(const char *path)
{
    const char *e = pm_ext(path);
    return !strcasecmp(e, "iso") || !strcasecmp(e, "cso");
}

static void scan_games(void)
{
    ngames = 0;
    SceUID d = sceIoDopen(PM_ISO_DIR);
    if (d >= 0) {
        SceIoDirent de;
        while (ngames < MAX_GAMES && sceIoDread(d, &de) > 0) {
            if (de.d_stat.st_attr & FIO_SO_IFDIR)
                continue;
            if (!interesting(de.d_name))
                continue;
            Game *g = &games[ngames++];
            strncpy(g->path, PM_ISO_DIR "/", sizeof(g->path) - 1);
            strncat(g->path, de.d_name, sizeof(g->path) - strlen(g->path) - 1);
            strncpy(g->name, de.d_name, sizeof(g->name) - 1);
            char *dot = strrchr(g->name, '.');
            if (dot) *dot = 0;
            g->iso = 1;
        }
        sceIoDclose(d);
    }
    d = sceIoDopen(PM_GAME_DIR);
    if (d >= 0) {
        SceIoDirent de;
        while (ngames < MAX_GAMES && sceIoDread(d, &de) > 0) {
            if (!(de.d_stat.st_attr & FIO_SO_IFDIR))
                continue;
            if (!strncmp(de.d_name, "PSPMIN", 6) || de.d_name[0] == '.')
                continue;   /* own apps are not games */
            char p[160];
            snprintf(p, sizeof(p), "%s/%s/EBOOT.PBP", PM_GAME_DIR, de.d_name);
            if (!pm_exists(p))
                continue;
            Game *g = &games[ngames++];
            strncpy(g->path, p, sizeof(g->path) - 1);
            strncpy(g->name, de.d_name, sizeof(g->name) - 1);
            g->iso = 0;
        }
        sceIoDclose(d);
    }
}

/* ---------------- last launched item / picture for "Continue" ---------------- */
static void save_last(const char *path, const char *name, int iso)
{
    pm_cfg_set(&cfg, "last_path", path);
    pm_cfg_set(&cfg, "last_name", name);
    pm_cfg_set_int(&cfg, "last_iso", iso);
    pm_cfg_save(&cfg);
}

static void load_last(void)
{
    last_ok = 0;
    art_ok = 0;
    last_path[0] = 0;
    last_name[0] = 0;
    last_iso = 0;
    art_w = art_h = 0;
    pm_cfg_get_str(&cfg, "last_path", last_path, sizeof(last_path));
    pm_cfg_get_str(&cfg, "last_name", last_name, sizeof(last_name));
    last_iso = pm_cfg_get_int(&cfg, "last_iso", 0) ? 1 : 0;
    if (!last_path[0] || !pm_exists(last_path))
        return;
    if (!last_name[0])
        strncpy(last_name, pm_basename(last_path), sizeof(last_name) - 1);
    last_name[sizeof(last_name) - 1] = 0;
    last_ok = 1;
}

static unsigned int rd32le(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

/* picture from a PBP file: PIC1.PNG, then PIC0.PNG, then ICON0.PNG */
static int art_from_pbp(const char *path)
{
    unsigned char hdr[40];
    int n = pm_read_file(path, hdr, sizeof(hdr));
    if (n < 40 || memcmp(hdr, "\0PBP", 4) != 0)
        return 0;
    long fsize = pm_file_size(path);
    static const int order[3] = { 4, 3, 1 };
    for (int k = 0; k < 3; k++) {
        int i = order[k];
        unsigned int a = rd32le(hdr + 8 + i * 4);
        unsigned int b = (i < 7) ? rd32le(hdr + 8 + (i + 1) * 4)
                                 : (unsigned int)(fsize > 0 ? fsize : 0);
        if (b <= a || a < 40 || (fsize > 0 && (long)b > fsize))
            continue;
        int w = 0, h = 0;
        if (pm_png_decode_at(path, (long long)a, (int)(b - a), &w, &h) == 0 && w > 0 && h > 0) {
            art_w = w;
            art_h = h;
            return 1;
        }
    }
    return 0;
}

/* ISO9660: names in directory records end with ";1" and may have spaces */
static int iso_name_is(const char *rec, int nlen, const char *want)
{
    int n = nlen;
    while (n > 0 && rec[n - 1] == ' ')
        n--;
    if (n > 2 && rec[n - 2] == ';' && rec[n - 1] == '1')
        n -= 2;
    int wl = (int)strlen(want);
    if (n != wl)
        return 0;
    for (int i = 0; i < n; i++) {
        unsigned char a = (unsigned char)rec[i], b = (unsigned char)want[i];
        if (a >= 'a' && a <= 'z') a = (unsigned char)(a - 32);
        if (b >= 'a' && b <= 'z') b = (unsigned char)(b - 32);
        if (a != b)
            return 0;
    }
    return 1;
}

/* Find a file or folder in an ISO9660 directory. Returns 1 and its LBA and size. */
static int iso_find(SceUID fd, unsigned int dir_lba, unsigned int dir_size,
                    const char *want, unsigned int *out_lba, unsigned int *out_size,
                    int *out_dir)
{
    static unsigned char sec[2048];
    unsigned int sec_idx = 0;
    while ((unsigned long long)sec_idx * 2048ULL < dir_size) {
        SceOff off = (SceOff)(((unsigned long long)(dir_lba + sec_idx)) * 2048ULL);
        if (sceIoLseek(fd, off, PSP_SEEK_SET) < 0)
            return 0;
        int n = sceIoRead(fd, sec, 2048);
        if (n < 4)
            return 0;
        int lim = n;
        int p = 0;
        while (p < lim) {
            int rl = sec[p];
            if (rl == 0)
                break;   /* next sector */
            if (p + rl > lim || rl < 34)
                break;
            int nlen = sec[p + 32];
            if (nlen > 0 && p + 33 + nlen <= lim &&
                iso_name_is((const char *)sec + p + 33, nlen, want)) {
                *out_lba = rd32le(sec + p + 2);
                *out_size = rd32le(sec + p + 10);
                *out_dir = (sec[p + 25] & 2) ? 1 : 0;
                return 1;
            }
            p += rl;
        }
        sec_idx++;
    }
    return 0;
}

/* picture from an ISO game image: PSP_GAME/PIC1.PNG, then PSP_GAME/ICON0.PNG */
static int art_from_iso(const char *path)
{
    static const char *names[2] = { "PIC1.PNG", "ICON0.PNG" };
    static unsigned char sec[2048];
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return 0;
    if (sceIoLseek(fd, (SceOff)(16 * 2048), PSP_SEEK_SET) < 0 ||
        sceIoRead(fd, sec, 2048) != 2048 || memcmp(sec + 1, "CD001", 5) != 0) {
        sceIoClose(fd);
        return 0;
    }
    unsigned int root_lba = rd32le(sec + 156 + 2);
    unsigned int root_size = rd32le(sec + 156 + 10);
    unsigned int game_lba = 0, game_size = 0;
    int is_dir = 0;
    if (!iso_find(fd, root_lba, root_size, "PSP_GAME", &game_lba, &game_size, &is_dir) || !is_dir) {
        sceIoClose(fd);
        return 0;
    }
    int ok = 0;
    for (int k = 0; k < 2 && !ok; k++) {
        unsigned int flba = 0, fsize = 0;
        int fdir = 0;
        if (iso_find(fd, game_lba, game_size, names[k], &flba, &fsize, &fdir) &&
            !fdir && fsize > 0) {
            int w = 0, h = 0;
            long long off = (long long)flba * 2048LL;
            if (pm_png_decode_at(path, off, (int)fsize, &w, &h) == 0 && w > 0 && h > 0) {
                art_w = w;
                art_h = h;
                ok = 1;
            }
        }
    }
    sceIoClose(fd);
    return ok;
}

static void art_load(void)
{
    art_ok = 0;
    art_w = art_h = 0;
    if (!last_ok)
        return;
    if (last_iso) {
        /* compressed CSO images are not supported here: no picture, panel only */
        if (!strcasecmp(pm_ext(last_path), "iso"))
            art_ok = art_from_iso(last_path);
    } else {
        art_ok = art_from_pbp(last_path);
    }
}

/* ---------------- launch ---------------- */
static int launch_game(const Game *g)
{
    static char s_path[192];
    static char s_argp[128];
    if (sctrlSEGetVersion() <= 0 && sctrlHENGetVersion() <= 0) {
        show_msg(pm_t("Нужна прошивка ARK-5.", "ARK-5 firmware is required."));
        return -1;
    }
    strncpy(s_path, g->path, sizeof(s_path) - 1);
    s_path[sizeof(s_path) - 1] = 0;
    save_last(s_path, g->name, g->iso);
    struct SceKernelLoadExecVSHParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    int r;
    if (g->iso) {
        /* ARK mounts the ISO as a UMD image and starts its EBOOT.BIN */
        strcpy(s_argp, "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN");
        param.key = "umdemu";
        param.argp = s_argp;
        param.args = (unsigned int)strlen(s_argp) + 1;
        sctrlSESetDiscType(PSP_UMD_TYPE_GAME);
        sctrlSESetBootConfFileIndex(3);          /* ISO driver */
        sctrlSESetUmdFile(s_path);
        r = sctrlKernelLoadExecVSHWithApitype(0x123, s_path, &param);
    } else {
        param.key = "game";
        param.argp = s_path;
        param.args = (unsigned int)strlen(s_path) + 1;
        r = sctrlKernelLoadExecVSHWithApitype(0x141, s_path, &param);   /* homebrew */
    }
    pm_log("launch.log", "launcher: game %s rc=0x%08X", s_path, (unsigned)r);
    char em[120];
    snprintf(em, sizeof(em), pm_t("НЕ УДАЛОСЬ ЗАПУСТИТЬ: %08X", "LAUNCH FAILED: %08X"), (unsigned)r);
    show_msg(em);
    return -1;
}

static void launch_app(const char *dir, const char *name)
{
    static char s_path[160];
    static char s_argp[160];
    snprintf(s_path, sizeof(s_path), "%s/%s/EBOOT.PBP", PM_GAME_DIR, dir);
    if (!pm_exists(s_path)) {
        char m[120];
        snprintf(m, sizeof(m), pm_t("%s не установлено.", "%s is not installed."), dir);
        show_msg(m);
        return;
    }
    if (sctrlSEGetVersion() <= 0 && sctrlHENGetVersion() <= 0) {
        show_msg(pm_t("Нужна прошивка ARK-5.", "ARK-5 firmware is required."));
        return;
    }
    save_last(s_path, (name && name[0]) ? name : dir, 0);
    sctrlSESetUmdFile("");
    sctrlSESetBootConfFileIndex(0);
    strcpy(s_argp, s_path);
    struct SceKernelLoadExecVSHParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    param.key = "game";
    param.argp = s_argp;
    param.args = (unsigned int)strlen(s_argp) + 1;
    int r = sctrlKernelLoadExecVSHWithApitype(0x141, s_path, &param);
    pm_log("launch.log", "launcher: %s rc=0x%08X", s_path, (unsigned)r);
    char em[120];
    snprintf(em, sizeof(em), pm_t("НЕ УДАЛОСЬ ЗАПУСТИТЬ: %08X", "LAUNCH FAILED: %08X"), (unsigned)r);
    show_msg(em);
}

/* ---------------- system values ---------------- */
static const char *wifi_text(int *on)
{
    int sw = sceWlanGetSwitchState();
    *on = sw > 0 ? 1 : 0;
    return *on ? "WI-FI" : "WI-FI -";
}

static long long free_space_mb(void)
{
    unsigned int buf[5] = {0, 0, 0, 0, 0};
    unsigned int *pbuf = buf;
    if (sceIoDevctl("ms0:", 0x02425818, &pbuf, sizeof(pbuf), NULL, 0) < 0)
        return -1;
    unsigned long long bytes = (unsigned long long)buf[1] * buf[3] * buf[4];
    return (long long)(bytes / (1024ULL * 1024ULL));
}

static void format_mb(char *out, int size, long long mb)
{
    if (mb >= 1024)
        snprintf(out, size, "%u.%uGB", (unsigned)(mb / 1024), (unsigned)((mb % 1024) * 10 / 1024));
    else
        snprintf(out, size, "%uMB", (unsigned)mb);
}

static void free_space_str(char *out, int size)
{
    long long mb = free_space_mb();
    out[0] = 0;
    if (mb < 0)
        return;
    format_mb(out, size, mb);
}

/* ---------------- drawing ---------------- */
static const char *TILES_KEY[5] = { "ИГРЫ", "ЗАГРУЗКИ", "ФАЙЛЫ", "МУЗЫКА", "НАСТРОЙКИ" };
static const char *TILES_EN[5]  = { "GAMES", "DOWNLOADS", "FILES", "MUSIC", "SETTINGS" };
static const char *TILES_APP[5] = { 0, "PSPMINDOWNLOADER", "PSPMINFILES", "PSPMINMUSIC", "PSPMINSETTINGS" };

static const char *tile_name(int i)
{
    return pm_t(TILES_KEY[i], TILES_EN[i]);
}

static void draw_status(void)
{
    char b[64], space[24];
    ScePspDateTime t;
    memset(&t, 0, sizeof(t));
    sceRtcGetCurrentClockLocalTime(&t);
    pm_gfx_rect(0, 0, PM_W, 22, COL_PANEL);
    pm_gfx_text(8, 8, "PSP MINIMAL", COL_ACCENT);

    int on = 0;
    const char *wf = wifi_text(&on);
    pm_gfx_text_right(472, 8, wf, on ? COL_GOOD : COL_DIM);

    int bat = scePowerGetBatteryLifePercent();
    if (bat < 0) bat = 0;
    if (scePowerIsBatteryCharging() > 0)
        snprintf(b, sizeof(b), "%d%%+", bat);
    else
        snprintf(b, sizeof(b), "%d%%", bat);
    pm_gfx_text_right(428, 8, b, bat < 15 ? COL_WARN : COL_TEXT);

    free_space_str(space, sizeof(space));
    if (space[0])
        pm_gfx_text_right(366, 8, space, COL_DIM);

    snprintf(b, sizeof(b), "%02d:%02d", t.hour, t.minute);
    pm_gfx_text_right(258, 8, b, COL_TEXT);
}

/* centred line, cut to maxw pixels on a UTF-8 character boundary */
static void draw_centered(int cx, int y, const char *s, int maxw, unsigned int col)
{
    char b[64];
    int n = (int)strlen(s);
    if (n > (int)sizeof(b) - 1)
        n = (int)sizeof(b) - 1;
    memcpy(b, s, (size_t)n);
    b[n] = 0;
    while (n > 0 && pm_gfx_text_width(b) > maxw) {
        n--;
        while (n > 0 && ((unsigned char)b[n] & 0xC0) == 0x80)
            n--;
        b[n] = 0;
    }
    pm_gfx_text(cx - pm_gfx_text_width(b) / 2, y, b, col);
}

static void draw_home(void)
{
    pm_gfx_text(10, 28, pm_t("ГЛАВНАЯ ПАНЕЛЬ", "HOME PANEL"), COL_DIM);
    int base_sel = 0;
    if (last_ok) {
        base_sel = 1;
        int x = 10, y = 42, w = PM_W - 20, h = 112;
        int sel = (state == ST_HOME && sel_tile == 0);
        pm_gfx_rect(x, y, w, h, COL_PANEL);
        if (art_ok)
            pm_gfx_image_cover(x, y, w, h, pm_png_pixels(), art_w, art_h, 35);
        pm_gfx_frame(x, y, w, h, sel ? COL_ACCENT : COL_PANEL2);
        if (sel)
            pm_gfx_frame(x + 1, y + 1, w - 2, h - 2, COL_ACCENT);
        const char *lab = pm_t("ПРОДОЛЖИТЬ", "CONTINUE");
        int lw = pm_gfx_text_width_scale(lab, 2);
        int lx = x + (w - lw) / 2;
        pm_gfx_text_scale(lx + 1, y + 31, lab, COL_BG, 2);
        pm_gfx_text_scale(lx, y + 30, lab, COL_TEXT, 2);
        draw_centered(x + w / 2 + 1, y + 79, last_name, w - 20, COL_BG);
        draw_centered(x + w / 2, y + 78, last_name, w - 20, COL_TEXT);
    }
    int y = last_ok ? 162 : 96;
    int th = last_ok ? 64 : 84;
    int tw = 86, gap = 6, x0 = (PM_W - (5 * tw + 4 * gap)) / 2;
    for (int i = 0; i < 5; i++) {
        int x = x0 + i * (tw + gap);
        int sel = (state == ST_HOME && sel_tile == i + base_sel);
        pm_gfx_rect(x, y, tw, th, sel ? COL_PANEL2 : COL_PANEL);
        pm_gfx_frame(x, y, tw, th, sel ? COL_ACCENT : COL_PANEL2);
        if (sel)
            pm_gfx_frame(x + 1, y + 1, tw - 2, th - 2, COL_ACCENT);
        const char *nm = tile_name(i);
        int w = pm_gfx_text_width(nm);
        if (w > tw - 8) {
            /* long name: two lines, split on a UTF-8 character boundary */
            char l1[16], l2[16];
            int half = (int)strlen(nm) / 2;
            while (half > 0 && half < (int)strlen(nm) &&
                   ((unsigned char)nm[half] & 0xC0) == 0x80)
                half--;
            if (half <= 0)
                half = (int)strlen(nm);
            if (half > (int)sizeof(l1) - 1)
                half = (int)sizeof(l1) - 1;
            memcpy(l1, nm, (size_t)half);
            l1[half] = 0;
            strncpy(l2, nm + half, sizeof(l2) - 1);
            l2[sizeof(l2) - 1] = 0;
            int ty = y + (th - 20) / 2;
            pm_gfx_text(x + (tw - pm_gfx_text_width(l1)) / 2, ty, l1, COL_TEXT);
            pm_gfx_text(x + (tw - pm_gfx_text_width(l2)) / 2, ty + 12, l2, COL_TEXT);
        } else {
            pm_gfx_text(x + (tw - w) / 2, y + (th - 8) / 2, nm, COL_TEXT);
        }
    }
    pm_gfx_text(10, PM_H - 18, pm_t("X - ОТКРЫТЬ  SELECT - ПАНЕЛЬ  L - ШТОРКА", "X - OPEN  SELECT - PANEL  L - SHADE"), COL_DIM);
    char cpu[48];
    snprintf(cpu, sizeof(cpu), pm_t("%s %d МГц", "%s %d MHz"), pm_t("ЦП", "CPU"), scePowerGetCpuClockFrequencyInt());
    pm_gfx_text_right(470, PM_H - 18, cpu, COL_DIM);
}

static void draw_games(void)
{
    pm_gfx_text(10, 34, pm_t("ИГРЫ", "GAMES"), COL_ACCENT);
    pm_gfx_text_right(470, 34, pm_t("ISO/CSO и программы", "ISO/CSO and homebrew"), COL_DIM);
    int top = 0;
    if (sel_game > 9) top = sel_game - 9;
    for (int i = top; i < ngames && i < top + 10; i++) {
        int y = 52 + (i - top) * 18;
        if (i == sel_game)
            pm_gfx_rect(6, y - 3, PM_W - 12, 17, COL_PANEL2);
        pm_gfx_text(12, y, games[i].iso ? "ISO" : "APP", games[i].iso ? COL_ACCENT : COL_DIM);
        pm_gfx_text(44, y, games[i].name, i == sel_game ? COL_TEXT : COL_DIM);
    }
    if (!ngames)
        pm_gfx_text(12, 60, pm_t("Игры не найдены: ms0:/ISO и ms0:/PSP/GAME", "No games: ms0:/ISO and ms0:/PSP/GAME"), COL_DIM);
    pm_gfx_text(10, PM_H - 18, pm_t("X - ЗАПУСТИТЬ   O - НАЗАД", "X - LAUNCH   O - BACK"), COL_DIM);
}

static void draw_quick(void)
{
    int ocm = oc_mode_of(&cfg);
    int ocf = oc_freq_of(&cfg);
    int br = pm_cfg_get_int(&cfg, "brightness", 60);
    int wifi = pm_cfg_get_int(&cfg, "wifi_on", 1);
    char v[4][32];
    snprintf(v[0], sizeof(v[0]), "%s", wifi ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"));
    snprintf(v[1], sizeof(v[1]), "%s %d", ocm == 0 ? "ECO+" : ocm == 1 ? "BALANCE" : "CYBER", ocf);
    snprintf(v[2], sizeof(v[2]), "%d%%", br);
    strcpy(v[3], pm_t("ОТКРЫТЬ", "OPEN"));
    const char *nm[4] = { "WI-FI", pm_t("РАЗГОН", "OVERCLOCK"), pm_t("ЯРКОСТЬ", "BRIGHTNESS"), pm_t("ПЛАГИНЫ", "PLUGINS") };
    int x = 70, y = 110, w = 340, h = 26;
    pm_gfx_panel(x - 8, y - 34, w + 16, 178, COL_PANEL, COL_ACCENT);
    pm_gfx_text(x, y - 26, pm_t("БЫСТРЫЕ ПЕРЕКЛЮЧАТЕЛИ", "QUICK SWITCHES"), COL_ACCENT);
    for (int i = 0; i < 4; i++) {
        int ry = y + i * h;
        if (i == sel_quick) {
            pm_gfx_rect(x - 4, ry - 2, w + 8, 22, COL_PANEL2);
            pm_gfx_text(x, ry + 4, ">", COL_ACCENT);
        }
        pm_gfx_text(x + 14, ry + 4, nm[i], COL_TEXT);
        pm_gfx_text_right(x + w - 8, ry + 4, v[i], ocm == 2 && i == 1 ? COL_WARN : COL_ACCENT);
    }
    pm_gfx_text(x, y + 4 * h + 6, pm_t("ВЛЕВО/ВПРАВО - ИЗМЕНИТЬ  O - ЗАКРЫТЬ", "LEFT/RIGHT - CHANGE  O - CLOSE"), COL_DIM);
}

static void draw_cyber(void)
{
    char b[64];
    pm_gfx_panel(60, 72, 360, 136, COL_PANEL, COL_WARN);
    pm_gfx_text(76, 84, pm_t("РАЗГОН CYBER", "CYBER OVERCLOCK"), COL_WARN);
    snprintf(b, sizeof(b), pm_t("ЧАСТОТА: %d МГц", "FREQUENCY: %d MHz"), cyber_freq);
    pm_gfx_text(76, 102, b, COL_TEXT);
    pm_gfx_text_wrap(76, 120, pm_t("ВЫШЕ 333 МГц: ВОЗМОЖНЫ СБОИ, ПЕРЕГРЕВ, БЫСТРЫЙ РАЗРЯД. ГАРАНТИЙ НЕТ.",
                                   "ABOVE 333 MHz: FREEZES, OVERHEATING, BATTERY DRAIN ARE POSSIBLE. NO GUARANTEE."),
                     COL_TEXT, 328, 14, 3);
    pm_gfx_text(76, 164, pm_t("X - ВКЛЮЧИТЬ", "X - ENABLE"), COL_WARN);
    pm_gfx_text_right(404, 164, pm_t("O - ОТМЕНА", "O - CANCEL"), COL_WARN);
    pm_gfx_text(76, 182, pm_t("ВЛЕВО/ВПРАВО - ЧАСТОТА 334..366", "LEFT/RIGHT - FREQUENCY 334..366"), COL_DIM);
}

static void draw_plugin_list(void)
{
    pm_gfx_text(10, 34, pm_t("ПЛАГИНЫ", "PLUGINS"), COL_ACCENT);
    pm_gfx_text_right(470, 34, pm_t("X - ВКЛ/ВЫКЛ", "X - ON/OFF"), COL_DIM);
    int count = 0;
    while (pm_plugins_get(count))
        count++;
    if (!count)
        pm_gfx_text(12, 60, pm_t("Список пуст: ms0:/SEPLUGINS/PLUGINS.TXT", "No plugins: ms0:/SEPLUGINS/PLUGINS.TXT"), COL_DIM);
    int top = 0;
    if (sel_plugin > 9) top = sel_plugin - 9;
    for (int i = top; i < count && i < top + 10; i++) {
        const PmPlugin *p = pm_plugins_get(i);
        int y = 56 + (i - top) * 18;
        if (i == sel_plugin)
            pm_gfx_rect(6, y - 3, PM_W - 12, 17, COL_PANEL2);
        pm_gfx_text(12, y, p->name, i == sel_plugin ? COL_TEXT : COL_DIM);
        pm_gfx_text(300, y, p->runlevel, COL_DIM);
        pm_gfx_text_right(468, y, p->on ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"), p->on ? COL_GOOD : COL_DIM);
    }
    pm_gfx_text(10, PM_H - 18, pm_t("ВВЕРХ/ВНИЗ - ВЫБОР   X - ПЕРЕКЛЮЧИТЬ   O - НАЗАД", "UP/DOWN - SELECT   X - TOGGLE   O - BACK"), COL_DIM);
}

static void draw_recovery(void)
{
    const char *opts[3] = {
        pm_t("СБРОСИТЬ НАСТРОЙКИ И ПРОДОЛЖИТЬ", "RESET SETTINGS AND CONTINUE"),
        pm_t("ВЫЙТИ В МЕНЮ SONY", "EXIT TO SONY MENU"),
        pm_t("ВЫКЛЮЧИТЬ PSP", "POWER OFF PSP")
    };
    pm_gfx_rect(0, 0, PM_W, PM_H, PM_COLOR(30, 8, 8));
    pm_gfx_text_scale(24, 36, pm_t("РЕЖИМ ВОССТАНОВЛЕНИЯ", "RECOVERY MODE"), COL_WARN, 2);
    pm_gfx_text(24, 76, pm_t("Оболочка не запустилась 3 раза подряд.", "The shell failed to start 3 times in a row."), COL_TEXT);
    pm_gfx_text(24, 94, pm_t("Ядро ARK-5 и Recovery работают.", "The ARK-5 kernel and Recovery are running."), COL_DIM);
    for (int i = 0; i < 3; i++) {
        int y = 132 + i * 26;
        if (i == sel_recovery)
            pm_gfx_rect(16, y - 4, PM_W - 32, 22, PM_COLOR(70, 20, 20));
        pm_gfx_text(28, y, opts[i], i == sel_recovery ? COL_TEXT : COL_DIM);
    }
    pm_gfx_text(24, PM_H - 22, pm_t("Полная инструкция: /RECOVERY/README.txt на карте памяти", "Guide: /RECOVERY/README.txt on the memory stick"), COL_DIM);
}

static void draw_msg(void)
{
    pm_gfx_panel(50, 92, 380, 80, COL_PANEL, COL_ACCENT);
    pm_gfx_text_wrap(62, 106, message, COL_TEXT, 356, 16, 4);
}

static void draw_ui(void)
{
    pm_gfx_begin(COL_BG);
    if (state == ST_RECOVERY) {
        draw_recovery();
    } else {
        draw_status();
        if (state == ST_GAMES) draw_games();
        else if (state == ST_PLUGINS) draw_plugin_list();
        else draw_home();
        if (state == ST_QUICK) draw_quick();
        if (state == ST_CYBER) draw_cyber();
        if (state == ST_MSG) draw_msg();
        pm_shade_panel(&shade);
    }
    pm_gfx_end();
}

/* ---------------- actions ---------------- */
static void reset_defaults(void)
{
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_set(&cfg, "lang", "ru");
    pm_cfg_set_int(&cfg, "wifi_on", 1);
    pm_cfg_set_int(&cfg, "oc_cpu", 333);
    pm_cfg_set_int(&cfg, "oc_exp_cpu", 0);
    pm_cfg_set_int(&cfg, "oc_mode", 1);
    pm_cfg_set_int(&cfg, "oc_cyber_cpu", OC_CYBER_DEF);
    pm_cfg_set_int(&cfg, "oc_pending", 0);
    pm_cfg_set_int(&cfg, "oc_boots", 0);
    pm_cfg_set_int(&cfg, "brightness", 60);
    pm_cfg_set_int(&cfg, "volume", 20);
    pm_cfg_save(&cfg);
    pm_gfx_set_dim(60);
}

static void quick_change(int dir)
{
    if (sel_quick == 0) {
        int v = pm_cfg_get_int(&cfg, "wifi_on", 1) ? 0 : 1;
        pm_cfg_set_int(&cfg, "wifi_on", v);
        pm_cfg_save(&cfg);
        int r = pm_ark_setting_set("wpa2", v);
        pm_log("net.log", "launcher: wpa2=%d ark rc=%d", v, r);
        if (r == 0) {
            pm_cfg_set_int(&cfg, "wpa2_restart", 1);
            pm_cfg_save(&cfg);
            show_msg(v ? pm_t("WI-FI WPA2: ВКЛ. ПЕРЕЗАГРУЗИТЕ PSP.", "WI-FI WPA2: ON. RESTART THE PSP.")
                       : pm_t("WI-FI WPA2: ВЫКЛ. ПЕРЕЗАГРУЗИТЕ PSP.", "WI-FI WPA2: OFF. RESTART THE PSP."));
        } else
            show_msg(pm_t("НЕ УДАЛОСЬ ЗАПИСАТЬ SETTINGS.TXT ARK.", "COULD NOT WRITE ARK SETTINGS.TXT."));
    } else if (sel_quick == 1) {
        int m = (oc_mode_of(&cfg) + dir + 3) % 3;
        if (m == 2) {
            /* CYBER is experimental: ask first and let the user pick 334..366 */
            cyber_freq = pm_cfg_get_int(&cfg, "oc_cyber_cpu", OC_CYBER_DEF);
            if (cyber_freq < 334) cyber_freq = 334;
            if (cyber_freq > 366) cyber_freq = 366;
            state = ST_CYBER;
            return;
        }
        pm_cfg_set_int(&cfg, "oc_mode", m);
        pm_cfg_set_int(&cfg, "oc_cpu", m == 0 ? 266 : 333);
        pm_cfg_set_int(&cfg, "oc_exp_cpu", 0);
        pm_cfg_set_int(&cfg, "oc_pending", 0);
        pm_cfg_set_int(&cfg, "oc_boots", 0);
        pm_cfg_save(&cfg);
        apply_oc(&cfg);
    } else if (sel_quick == 2) {
        int b = pm_cfg_get_int(&cfg, "brightness", 60) + dir * 10;
        if (b < 20) b = 20;
        if (b > 100) b = 100;
        pm_cfg_set_int(&cfg, "brightness", b);
        pm_cfg_save(&cfg);
        pm_gfx_set_dim(b);
    } else {
        sel_plugin = 0;
        state = ST_PLUGINS;
    }
}

static void plugins_toggle(void)
{
    const PmPlugin *p = pm_plugins_get(sel_plugin);
    if (!p)
        return;
    pm_plugins_set(sel_plugin, p->on ? 0 : 1);
    pm_plugins_save();
}

static void launch_continue(void)
{
    Game g;
    memset(&g, 0, sizeof(g));
    strncpy(g.path, last_path, sizeof(g.path) - 1);
    strncpy(g.name, last_name, sizeof(g.name) - 1);
    g.iso = last_iso;
    launch_game(&g);
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_input_init();
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    if (pm_cfg_load(&cfg) < 0)
        reset_defaults();
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    pm_gfx_set_dim(pm_cfg_get_int(&cfg, "brightness", 60));
    if (pm_cfg_get_int(&cfg, "wpa2_restart", 0)) {
        /* this is a fresh start of the shell: the ARK setting is active now */
        pm_cfg_set_int(&cfg, "wpa2_restart", 0);
        pm_cfg_save(&cfg);
    }

    int boot = read_int_file(PM_BOOT_CNT, 0);
    int recovery = boot >= 3;
    if (!recovery)
        write_int_file(PM_BOOT_CNT, boot + 1);

    int oc_reset = 0;
    if (!recovery) {
        oc_boot_check(&cfg, &oc_reset);
        apply_oc(&cfg);
        if (oc_reset || pm_cfg_get_int(&cfg, "oc_notice", 0)) {
            pm_cfg_set_int(&cfg, "oc_notice", 0);
            pm_cfg_save(&cfg);
            if (oc_reset)
                show_msg(pm_t("Разгон сброшен на 333 МГц после 2 сбоев.", "Overclock reset to 333 MHz after 2 failures."));
        }
    }
    pm_plugins_load();
    scan_games();
    pm_shade_init(&shade);
    load_last();
    if (!recovery)
        art_load();
    if (recovery)
        state = ST_RECOVERY;   /* otherwise keep ST_MSG if a boot message was shown */

    unsigned int t_start = now_ms();
    unsigned int t_ok = 0, t_msg = 0;
    int boot_cleared = 0;

    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        unsigned int t = now_ms();

        /* the shell stayed alive for 3 s: the start is good, clear boot counter */
        if (!recovery && !boot_cleared && t - t_start > 3000) {
            write_int_file(PM_BOOT_CNT, 0);
            boot_cleared = 1;
        }
        /* overclock start is good after 15 s: clear pending flag */
        if (!recovery && !t_ok && pm_cfg_get_int(&cfg, "oc_pending", 0) == 1 && t - t_start > 15000) {
            pm_cfg_set_int(&cfg, "oc_pending", 0);
            pm_cfg_set_int(&cfg, "oc_boots", 0);
            pm_cfg_save(&cfg);
            t_ok = 1;
        }

        if (msg_ttl > 0 && state != ST_RECOVERY) {
            if (t - t_msg > 33) { t_msg = t; msg_ttl--; }
        }

        /* control shade (L): every screen except recovery and messages */
        if (!recovery && state != ST_MSG) {
            int was_open = shade.open;
            const char *smsg = (msg_ttl > 0 && message[0]) ? message : NULL;
            if (pm_shade_input(&shade, &in, smsg)) {
                draw_ui();
                continue;
            }
            if (was_open) {
                /* the shade may have changed brightness or volume: reload config */
                pm_cfg_load(&cfg);
            }
        }

        /* a message closes by itself after ~6 s, or on X/O */
        if (state == ST_MSG && (msg_ttl == 0 || (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS)))) {
            state = msg_prev;
            msg_ttl = 0;
        } else if (state == ST_MSG) {
            /* wait */
        } else if (state == ST_RECOVERY) {
            if (in.pressed & PSP_CTRL_UP) sel_recovery = (sel_recovery + 2) % 3;
            if (in.pressed & PSP_CTRL_DOWN) sel_recovery = (sel_recovery + 1) % 3;
            if (in.pressed & PSP_CTRL_CROSS) {
                if (sel_recovery == 0) {
                    reset_defaults();
                    write_int_file(PM_BOOT_CNT, 0);
                    pm_i18n_set("ru");
                    recovery = 0;
                    state = ST_HOME;
                    msg_prev = ST_HOME;
                    last_ok = 0;
                    art_ok = 0;
                    sel_tile = 0;
                    show_msg(pm_t("Настройки сброшены.", "Settings reset."));
                } else if (sel_recovery == 1) {
                    write_int_file(PM_BOOT_CNT, 0);
                    sceKernelExitGame();
                } else {
                    write_int_file(PM_BOOT_CNT, 0);
                    scePowerRequestStandby();
                    sceKernelExitGame();
                }
            }
        } else if (state == ST_QUICK) {
            if (in.pressed & PSP_CTRL_UP) sel_quick = (sel_quick + 3) % 4;
            if (in.pressed & PSP_CTRL_DOWN) sel_quick = (sel_quick + 1) % 4;
            if (in.pressed & PSP_CTRL_LEFT) quick_change(-1);
            if (in.pressed & PSP_CTRL_RIGHT) quick_change(1);
            if (in.pressed & PSP_CTRL_CROSS) {
                if (sel_quick == 1) {
                    cyber_freq = pm_cfg_get_int(&cfg, "oc_cyber_cpu", OC_CYBER_DEF);
                    if (cyber_freq < 334) cyber_freq = 334;
                    if (cyber_freq > 366) cyber_freq = 366;
                    state = ST_CYBER;
                } else if (sel_quick == 3) {
                    quick_change(1);
                } else {
                    state = ST_HOME;
                }
            }
            if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_SELECT))
                state = ST_HOME;
        } else if (state == ST_CYBER) {
            if (in.pressed & PSP_CTRL_LEFT) {
                cyber_freq -= 2;
                if (cyber_freq < 334) cyber_freq = 334;
            }
            if (in.pressed & PSP_CTRL_RIGHT) {
                cyber_freq += 2;
                if (cyber_freq > 366) cyber_freq = 366;
            }
            if (in.pressed & PSP_CTRL_CROSS) {
                pm_cfg_set_int(&cfg, "oc_mode", 2);
                pm_cfg_set_int(&cfg, "oc_cpu", 333);
                pm_cfg_set_int(&cfg, "oc_exp_cpu", cyber_freq);
                pm_cfg_set_int(&cfg, "oc_cyber_cpu", cyber_freq);
                pm_cfg_set_int(&cfg, "oc_pending", 1);
                pm_cfg_set_int(&cfg, "oc_boots", 0);
                pm_cfg_save(&cfg);
                apply_oc(&cfg);
                char m[160];
                snprintf(m, sizeof(m), pm_t("CYBER: %d МГц. ЕСЛИ 2 ЗАПУСКА ПОДРЯД НЕ УДАДУТСЯ, ВЕРНЁТСЯ 333 МГц.",
                                             "CYBER: %d MHz. IF 2 STARTS IN A ROW FAIL, 333 MHz RETURNS."), cyber_freq);
                state = ST_QUICK;
                show_msg(m);
            }
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_QUICK;
        } else if (state == ST_PLUGINS) {
            int count = 0;
            while (pm_plugins_get(count)) count++;
            if (in.pressed & PSP_CTRL_UP) sel_plugin = (sel_plugin + count - 1) % (count ? count : 1);
            if (in.pressed & PSP_CTRL_DOWN) sel_plugin = (sel_plugin + 1) % (count ? count : 1);
            if (in.pressed & PSP_CTRL_CROSS) plugins_toggle();
            if (in.pressed & PSP_CTRL_CIRCLE) state = ST_HOME;
        } else if (state == ST_GAMES) {
            if (in.pressed & PSP_CTRL_UP) sel_game = (sel_game + ngames - 1) % (ngames ? ngames : 1);
            if (in.pressed & PSP_CTRL_DOWN) sel_game = (sel_game + 1) % (ngames ? ngames : 1);
            if ((in.pressed & PSP_CTRL_CROSS) && ngames > 0)
                launch_game(&games[sel_game]);
            if (in.pressed & PSP_CTRL_CIRCLE) state = ST_HOME;
        } else { /* ST_HOME */
            int nitems = last_ok ? 6 : 5;
            if (sel_tile >= nitems)
                sel_tile = 0;
            if (in.pressed & PSP_CTRL_LEFT) sel_tile = (sel_tile + nitems - 1) % nitems;
            if (in.pressed & PSP_CTRL_RIGHT) sel_tile = (sel_tile + 1) % nitems;
            if (last_ok) {
                if (in.pressed & PSP_CTRL_DOWN) sel_tile = sel_tile == 0 ? 1 : sel_tile;
                if (in.pressed & PSP_CTRL_UP) sel_tile = 0;
            }
            if (in.pressed & PSP_CTRL_SELECT) { sel_quick = 0; state = ST_QUICK; }
            if (in.pressed & PSP_CTRL_CROSS) {
                int tile = sel_tile - (last_ok ? 1 : 0);
                if (tile < 0) {
                    launch_continue();
                } else if (tile == 0) {
                    scan_games();
                    sel_game = 0;
                    state = ST_GAMES;
                } else {
                    launch_app(TILES_APP[tile], tile_name(tile));
                }
            }
            if (in.pressed & PSP_CTRL_START) {
                write_int_file(PM_BOOT_CNT, 0);
                sceKernelExitGame();
            }
        }

        /* redraw every frame (static UI, cheap); the status bar once a second is enough,
         * but full frames keep the code simple and the screen never tears */
        draw_ui();
    }
    return 0;
}

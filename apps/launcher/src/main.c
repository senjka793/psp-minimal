/* PSP Minimal - main panel (home screen).
 * - top bar: battery, Wi-Fi, free space, clock
 * - one row of tiles: Games, Downloads, Files, Music, Settings
 * - Select: quick switches (Wi-Fi, overclock, brightness, plugins)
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

enum { ST_HOME, ST_GAMES, ST_QUICK, ST_PLUGINS, ST_RECOVERY, ST_MSG };

static PmConfig cfg;
static int state = ST_HOME;
static int sel_tile, sel_game, sel_quick, sel_plugin, sel_recovery;
static char message[160];
static int msg_ttl;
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
}

/* ---------------- overclock ---------------- */
static void apply_oc(const PmConfig *c)
{
    int cpu = pm_cfg_get_int(c, "oc_cpu", 333);
    int exp = pm_cfg_get_int(c, "oc_exp_cpu", 0);
    int f = cpu;
    if (exp >= 334 && exp <= 366)
        f = exp;
    if (f < 222) f = 222;
    if (f > 366) f = 366;
    scePowerSetClockFrequency(f, f / 2, f / 2);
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
    char name[48];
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
    struct SceKernelLoadExecVSHParam param;
    memset(&param, 0, sizeof(param));
    param.size = sizeof(param);
    if (g->iso) {
        /* ARK mounts the ISO as a UMD image and starts its EBOOT.BIN */
        strcpy(s_argp, "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN");
        param.key = "umdemu";
        param.argp = s_argp;
        param.args = (unsigned int)strlen(s_argp) + 1;
        sctrlSESetDiscType(PSP_UMD_TYPE_GAME);
        sctrlSESetBootConfFileIndex(3);          /* ISO driver */
        sctrlSESetUmdFile(s_path);
        sctrlKernelLoadExecVSHWithApitype(0x123, s_path, &param);
    } else {
        param.key = "game";
        param.argp = s_path;
        param.args = (unsigned int)strlen(s_path) + 1;
        sctrlKernelLoadExecVSHWithApitype(0x141, s_path, &param);   /* homebrew */
    }
    show_msg(pm_t("Не удалось запустить.", "Launch failed."));
    return -1;
}

static void launch_app(const char *dir)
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

static void free_space_str(char *out, int size)
{
    unsigned int buf[5] = {0, 0, 0, 0, 0};
    unsigned int *pbuf = buf;
    out[0] = 0;
    if (sceIoDevctl("ms0:", 0x02425818, &pbuf, sizeof(pbuf), NULL, 0) < 0)
        return;
    unsigned long long bytes = (unsigned long long)buf[1] * buf[3] * buf[4];
    unsigned long long mb = bytes / (1024ULL * 1024ULL);
    if (mb >= 1024)
        snprintf(out, size, "%u.%uGB", (unsigned)(mb / 1024), (unsigned)((mb % 1024) * 10 / 1024));
    else
        snprintf(out, size, "%uMB", (unsigned)mb);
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

static void draw_home(void)
{
    pm_gfx_text(10, 34, pm_t("ГЛАВНАЯ ПАНЕЛЬ", "HOME PANEL"), COL_DIM);
    int tw = 86, gap = 6, x0 = (PM_W - (5 * tw + 4 * gap)) / 2, y = 96;
    for (int i = 0; i < 5; i++) {
        int x = x0 + i * (tw + gap);
        int sel = (state == ST_HOME && sel_tile == i);
        pm_gfx_rect(x, y, tw, 84, sel ? COL_PANEL2 : COL_PANEL);
        pm_gfx_frame(x, y, tw, 84, sel ? COL_ACCENT : COL_PANEL2);
        if (sel)
            pm_gfx_frame(x + 1, y + 1, tw - 2, 82, COL_ACCENT);
        const char *nm = tile_name(i);
        int w = pm_gfx_text_width(nm);
        if (w > tw - 8) {
            /* long name: two lines */
            char l1[16], l2[16];
            int half = (int)strlen(nm) / 2;
            memcpy(l1, nm, half); l1[half] = 0;
            strcpy(l2, nm + half);
            pm_gfx_text(x + (tw - pm_gfx_text_width(l1)) / 2, y + 32, l1, COL_TEXT);
            pm_gfx_text(x + (tw - pm_gfx_text_width(l2)) / 2, y + 44, l2, COL_TEXT);
        } else {
            pm_gfx_text(x + (tw - w) / 2, y + 38, nm, COL_TEXT);
        }
    }
    pm_gfx_text(10, PM_H - 18, pm_t("X - ОТКРЫТЬ   SELECT - ПАНЕЛЬ", "X - OPEN   SELECT - PANEL"), COL_DIM);
    int bat = scePowerGetBatteryLifePercent();
    char cpu[48];
    snprintf(cpu, sizeof(cpu), pm_t("%s %d МГц", "%s %d MHz"), pm_t("ЦП", "CPU"), scePowerGetCpuClockFrequencyInt());
    pm_gfx_text_right(470, PM_H - 18, cpu, COL_DIM);
    (void)bat;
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
    int oc = pm_cfg_get_int(&cfg, "oc_cpu", 333);
    int br = pm_cfg_get_int(&cfg, "brightness", 60);
    int wifi = pm_cfg_get_int(&cfg, "wifi_on", 1);
    char v[4][32];
    snprintf(v[0], sizeof(v[0]), "%s", wifi ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"));
    snprintf(v[1], sizeof(v[1]), pm_t("%d МГц", "%d MHz"), oc);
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
        pm_gfx_text_right(x + w - 8, ry + 4, v[i], COL_ACCENT);
    }
    pm_gfx_text(x, y + 4 * h + 6, pm_t("ВЛЕВО/ВПРАВО - ИЗМЕНИТЬ  O - ЗАКРЫТЬ", "LEFT/RIGHT - CHANGE  O - CLOSE"), COL_DIM);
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
    pm_gfx_panel(60, 100, 360, 60, COL_PANEL, COL_ACCENT);
    pm_gfx_text(72, 122, message, COL_TEXT);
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
        if (state == ST_MSG) draw_msg();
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
    pm_cfg_set_int(&cfg, "oc_pending", 0);
    pm_cfg_set_int(&cfg, "oc_boots", 0);
    pm_cfg_set_int(&cfg, "brightness", 60);
    pm_cfg_set_int(&cfg, "volume", 20);
    pm_cfg_set_int(&cfg, "screen_mode", 0);
    pm_cfg_save(&cfg);
}

static void quick_change(int dir)
{
    if (sel_quick == 0) {
        int v = pm_cfg_get_int(&cfg, "wifi_on", 1) ? 0 : 1;
        pm_cfg_set_int(&cfg, "wifi_on", v);
        pm_cfg_save(&cfg);
        int r = pm_ark_setting_set("wpa2", v);
        pm_log("net.log", "launcher: wpa2=%d ark rc=%d", v, r);
        if (r == 0)
            show_msg(v ? pm_t("WI-FI WPA2: ВКЛ. ПЕРЕЗАГРУЗИТЕ PSP.", "WI-FI WPA2: ON. RESTART THE PSP.")
                       : pm_t("WI-FI WPA2: ВЫКЛ. ПЕРЕЗАГРУЗИТЕ PSP.", "WI-FI WPA2: OFF. RESTART THE PSP."));
        else
            show_msg(pm_t("НЕ УДАЛОСЬ ЗАПИСАТЬ SETTINGS.TXT ARK.", "COULD NOT WRITE ARK SETTINGS.TXT."));
    } else if (sel_quick == 1) {
        static const int sp[] = { 222, 266, 300, 333 };
        int cur = pm_cfg_get_int(&cfg, "oc_cpu", 333), idx = 3;
        for (int i = 0; i < 4; i++)
            if (sp[i] == cur) idx = i;
        idx = (idx + dir + 4) % 4;
        pm_cfg_set_int(&cfg, "oc_cpu", sp[idx]);
        pm_cfg_set_int(&cfg, "oc_exp_cpu", 0);
        pm_cfg_save(&cfg);
        apply_oc(&cfg);
    } else if (sel_quick == 2) {
        int b = pm_cfg_get_int(&cfg, "brightness", 60) + dir * 10;
        if (b < 20) b = 20;
        if (b > 100) b = 100;
        pm_cfg_set_int(&cfg, "brightness", b);
        pm_cfg_save(&cfg);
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
    state = recovery ? ST_RECOVERY : ST_HOME;

    unsigned int t_start = now_ms();
    unsigned int t_ok = 0, t_msg = 0;
    int boot_cleared = 0;
    unsigned int last_sec = 0;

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
        /* a message closes by itself after ~6 s, or on X/O */
        if (state == ST_MSG && (msg_ttl == 0 || (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS)))) {
            state = ST_HOME;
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
                if (sel_quick == 3) quick_change(1);
                else state = ST_HOME;
            }
            if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_SELECT))
                state = ST_HOME;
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
            if (in.pressed & PSP_CTRL_LEFT) sel_tile = (sel_tile + 4) % 5;
            if (in.pressed & PSP_CTRL_RIGHT) sel_tile = (sel_tile + 1) % 5;
            if (in.pressed & PSP_CTRL_SELECT) { sel_quick = 0; state = ST_QUICK; }
            if (in.pressed & PSP_CTRL_CROSS) {
                if (sel_tile == 0) {
                    scan_games();
                    sel_game = 0;
                    state = ST_GAMES;
                } else {
                    launch_app(TILES_APP[sel_tile]);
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
        (void)last_sec;
    }
    return 0;
}

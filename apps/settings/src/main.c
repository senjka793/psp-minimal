/* PSP Minimal - settings: shell language, Wi-Fi WPA2 switch, brightness, volume,
 * screen mode, apps, plugins, Wi-Fi info page, log viewer, PSP system settings
 * (language, nickname, time zone, daylight saving, date/time format, X/O button). */
#include <string.h>
#include <stdio.h>
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <psploadexec_kernel.h>
#include <psputility.h>
#include <psputility_sysparam.h>
#include <systemctrl.h>
#include <systemctrl_se.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinSettings", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

enum {
    IT_LANG, IT_WIFI, IT_BRIGHT, IT_VOLUME, IT_SCREEN, IT_SAVES, IT_FTP, IT_PLUGINS, IT_WIFI_INFO,
    IT_LOGS, IT_SYS_LANG, IT_SYS_NICK, IT_SYS_TZ, IT_SYS_DST, IT_SYS_DATE, IT_SYS_TIME, IT_SYS_BTN,
    IT_COUNT
};
enum { ST_MAIN, ST_PLUGINS, ST_WIFI_INFO, ST_MSG, ST_LOGS, ST_LOG_VIEW };

#define MAIN_ROWS 9
#define LOG_ROWS 13
#define LOG_COLS 78
#define LOG_BUF_SIZE 8000
#define MAX_LOG_LINES 200
#define MAX_LOG_FILES 16

static PmConfig cfg;
static int state = ST_MAIN;
static int sel, sel_plugin, top, top_main;
static char message[160];
static int ark_wpa2;
static PmShade shade;

/* log viewer */
static char log_names[MAX_LOG_FILES][40];
static int nlogs, sel_log, top_log;
static int log_file;            /* index of the log shown in ST_LOG_VIEW */
static char log_buf[LOG_BUF_SIZE + 1];
static int log_lo[MAX_LOG_LINES], log_ll[MAX_LOG_LINES];
static int log_nlines, log_top;

static void show_msg(const char *m)
{
    strncpy(message, m, sizeof(message) - 1);
    message[sizeof(message) - 1] = 0;
    state = ST_MSG;
}

static int wifi_is_on(void)
{
    /* ARK-5 stores WPA2 in its own SETTINGS.TXT; config.cfg keeps the last value */
    return ark_wpa2;
}

/* ---------------- PSP system settings ---------------- */
static int sys_get_int(int id, int def)
{
    int v = def;
    if (sceUtilityGetSystemParamInt(id, &v) != 0)
        return def;
    return v;
}

static void sys_set_int(int id, int v)
{
    if (sceUtilitySetSystemParamInt(id, v) != 0)
        show_msg(pm_t("НЕ УДАЛОСЬ ИЗМЕНИТЬ ПАРАМЕТР PSP.", "COULD NOT CHANGE THE PSP SETTING."));
}

static void sys_nickname_edit(void)
{
    char nick[32];
    memset(nick, 0, sizeof(nick));
    if (sceUtilityGetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME, nick, sizeof(nick) - 1) != 0)
        nick[0] = 0;
    nick[sizeof(nick) - 1] = 0;
    if (!pm_text_input(pm_t("ИМЯ КОНСОЛИ", "PSP NICKNAME"), nick, 20))
        return;
    if (sceUtilitySetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME, nick) != 0)
        show_msg(pm_t("НЕ УДАЛОСЬ ИЗМЕНИТЬ ПАРАМЕТР PSP.", "COULD NOT CHANGE THE PSP SETTING."));
}

static void tz_text(int tz, char *out, int size)
{
    int a = tz < 0 ? -tz : tz;
    int h = a / 60, m = a % 60;
    if (m)
        snprintf(out, size, "UTC%s%d:%02d", tz < 0 ? "-" : "+", h, m);
    else
        snprintf(out, size, "UTC%s%d", tz < 0 ? "-" : "+", h);
}

static void change(int dir)
{
    if (sel == IT_LANG) {
        int en = pm_cfg_get_int(&cfg, "lang_en", 0) ? 0 : 1;
        pm_cfg_set_int(&cfg, "lang_en", en);
        pm_cfg_set(&cfg, "lang", en ? "en" : "ru");
        pm_i18n_set(en ? "en" : "ru");
        pm_cfg_save(&cfg);
    } else if (sel == IT_WIFI) {
        int v = wifi_is_on() ? 0 : 1;
        pm_cfg_set_int(&cfg, "wifi_on", v);
        pm_cfg_save(&cfg);
        int r = pm_ark_setting_set("wpa2", v);
        pm_log("net.log", "settings: wpa2=%d ark rc=%d", v, r);
        if (r == 0) {
            ark_wpa2 = v;
            pm_cfg_set_int(&cfg, "wpa2_restart", 1);
            pm_cfg_save(&cfg);
            show_msg(v ? pm_t("WPA2 ВКЛ В ARK. ПЕРЕЗАГРУЗИТЕ PSP.", "WPA2 ON IN ARK. RESTART THE PSP.")
                       : pm_t("WPA2 ВЫКЛ В ARK. ПЕРЕЗАГРУЗИТЕ PSP.", "WPA2 OFF IN ARK. RESTART THE PSP."));
        } else
            show_msg(pm_t("НЕ УДАЛОСЬ ЗАПИСАТЬ SETTINGS.TXT ARK.", "COULD NOT WRITE ARK SETTINGS.TXT."));
    } else if (sel == IT_BRIGHT) {
        int b = pm_cfg_get_int(&cfg, "brightness", 60) + dir * 10;
        if (b < 20) b = 20;
        if (b > 100) b = 100;
        pm_cfg_set_int(&cfg, "brightness", b);
        pm_cfg_save(&cfg);
        pm_gfx_set_dim(b);
    } else if (sel == IT_VOLUME) {
        int v = pm_cfg_get_int(&cfg, "volume", 20) + dir;
        if (v < 0) v = 0;
        if (v > 30) v = 30;
        pm_cfg_set_int(&cfg, "volume", v);
        pm_cfg_save(&cfg);
    } else if (sel == IT_SCREEN) {
        int m = pm_cfg_get_int(&cfg, "screen_mode", 0) + dir;
        if (m < 0) m = 2;
        if (m > 2) m = 0;
        pm_cfg_set_int(&cfg, "screen_mode", m);
        pm_cfg_save(&cfg);
    } else if (sel == IT_SYS_LANG) {
        int cur = sys_get_int(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, PSP_SYSTEMPARAM_LANGUAGE_ENGLISH);
        int v = (cur == PSP_SYSTEMPARAM_LANGUAGE_RUSSIAN) ? PSP_SYSTEMPARAM_LANGUAGE_ENGLISH
                                                          : PSP_SYSTEMPARAM_LANGUAGE_RUSSIAN;
        sys_set_int(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, v);
    } else if (sel == IT_SYS_TZ) {
        int tz = sys_get_int(PSP_SYSTEMPARAM_ID_INT_TIMEZONE, 0) + dir * 30;
        if (tz > 840) tz = -720;
        if (tz < -720) tz = 840;
        sys_set_int(PSP_SYSTEMPARAM_ID_INT_TIMEZONE, tz);
    } else if (sel == IT_SYS_DST) {
        int v = sys_get_int(PSP_SYSTEMPARAM_ID_INT_DAYLIGHTSAVINGS, 0) ? 0 : 1;
        sys_set_int(PSP_SYSTEMPARAM_ID_INT_DAYLIGHTSAVINGS, v);
    } else if (sel == IT_SYS_DATE) {
        int v = sys_get_int(PSP_SYSTEMPARAM_ID_INT_DATE_FORMAT, 2) + dir;
        if (v < 0) v = 2;
        if (v > 2) v = 0;
        sys_set_int(PSP_SYSTEMPARAM_ID_INT_DATE_FORMAT, v);
    } else if (sel == IT_SYS_TIME) {
        int v = sys_get_int(PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT, 0) ? 0 : 1;
        sys_set_int(PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT, v);
    } else if (sel == IT_SYS_BTN) {
        int v = sys_get_int(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, 0) ? 0 : 1;
        sys_set_int(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, v);
    }
}

/* ---------------- logs ---------------- */
static void scan_logs(void)
{
    nlogs = 0;
    SceUID d = sceIoDopen(PM_ROOT);
    if (d < 0)
        return;
    SceIoDirent de;
    while (nlogs < MAX_LOG_FILES && sceIoDread(d, &de) > 0) {
        if (de.d_stat.st_attr & FIO_SO_IFDIR)
            continue;
        int l = (int)strlen(de.d_name);
        if (l < 5 || strcasecmp(de.d_name + l - 4, ".log") != 0)
            continue;
        strncpy(log_names[nlogs], de.d_name, sizeof(log_names[0]) - 1);
        log_names[nlogs][sizeof(log_names[0]) - 1] = 0;
        nlogs++;
    }
    sceIoDclose(d);
}

/* read the tail of a log file (up to LOG_BUF_SIZE bytes) */
static int read_log_tail(const char *path)
{
    log_buf[0] = 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    long size = pm_file_size(path);
    long off = (size > LOG_BUF_SIZE) ? size - LOG_BUF_SIZE : 0;
    if (off > 0) {
        if (sceIoLseek(fd, off, PSP_SEEK_SET) < 0) {
            sceIoClose(fd);
            return -1;
        }
    }
    int n = sceIoRead(fd, log_buf, LOG_BUF_SIZE);
    sceIoClose(fd);
    if (n < 0)
        n = 0;
    log_buf[n] = 0;
    if (off > 0) {
        /* the tail may start in the middle of a line: drop the first part */
        char *nl = strchr(log_buf, '\n');
        if (nl && nl[1]) {
            memmove(log_buf, nl + 1, strlen(nl + 1) + 1);
        }
    }
    return 0;
}

/* split log_buf into display lines of up to LOG_COLS bytes, on UTF-8 boundaries */
static void log_wrap(void)
{
    log_nlines = 0;
    log_top = 0;
    const char *p = log_buf;
    while (*p && log_nlines < MAX_LOG_LINES) {
        const char *e = p;
        while (*e && *e != '\n')
            e++;
        int len = (int)(e - p);
        if (len > 0 && p[len - 1] == '\r')
            len--;
        int pos = 0;
        do {
            int take = len - pos;
            if (take > LOG_COLS) {
                take = LOG_COLS;
                while (take > 0 && ((unsigned char)p[pos + take] & 0xC0) == 0x80)
                    take--;
                if (take == 0)
                    take = LOG_COLS;
            }
            if (log_nlines < MAX_LOG_LINES) {
                log_lo[log_nlines] = (int)(p - log_buf) + pos;
                log_ll[log_nlines] = take;
                log_nlines++;
            }
            pos += take;
        } while (pos < len && log_nlines < MAX_LOG_LINES);
        if (!*e)
            break;
        p = e + 1;
    }
}

static void open_log(int i)
{
    if (i < 0 || i >= nlogs)
        return;
    char path[128];
    snprintf(path, sizeof(path), PM_ROOT "/%s", log_names[i]);
    if (read_log_tail(path) < 0) {
        show_msg(pm_t("НЕ УДАЛОСЬ ОТКРЫТЬ ЛОГ.", "COULD NOT OPEN THE LOG."));
        return;
    }
    log_file = i;
    log_wrap();
    state = ST_LOG_VIEW;
}

/* ---------------- apps ---------------- */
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
    /* remember the item for the "Continue" banner on the home screen */
    pm_cfg_set(&cfg, "last_path", s_path);
    pm_cfg_set(&cfg, "last_name", (name && name[0]) ? name : dir);
    pm_cfg_set_int(&cfg, "last_iso", 0);
    pm_cfg_save(&cfg);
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
    pm_log("launch.log", "settings: %s rc=0x%08X", s_path, (unsigned)r);
    char em[120];
    snprintf(em, sizeof(em), pm_t("НЕ УДАЛОСЬ ЗАПУСТИТЬ: %08X", "LAUNCH FAILED: %08X"), (unsigned)r);
    show_msg(em);
}

/* ---------------- drawing ---------------- */
static void item_value(int i, char *val, int size)
{
    val[0] = 0;
    if (i == IT_LANG)
        snprintf(val, size, "%s", pm_cfg_get_int(&cfg, "lang_en", 0) ? "ENGLISH" : "РУССКИЙ");
    else if (i == IT_WIFI)
        snprintf(val, size, "%s", wifi_is_on() ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"));
    else if (i == IT_BRIGHT)
        snprintf(val, size, "%d%%", pm_cfg_get_int(&cfg, "brightness", 60));
    else if (i == IT_VOLUME)
        snprintf(val, size, "%d / 30", pm_cfg_get_int(&cfg, "volume", 20));
    else if (i == IT_SCREEN) {
        int m = pm_cfg_get_int(&cfg, "screen_mode", 0);
        snprintf(val, size, "%s", m == 0 ? pm_t("РАСТЯНУТЬ", "STRETCH")
                                  : m == 1 ? pm_t("ПРОПОРЦИИ", "ASPECT") : pm_t("ОРИГИНАЛ", "ORIGINAL"));
    } else if (i == IT_SAVES || i == IT_FTP || i == IT_PLUGINS || i == IT_WIFI_INFO || i == IT_LOGS)
        snprintf(val, size, ">");
    else if (i == IT_SYS_LANG) {
        int v = sys_get_int(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, PSP_SYSTEMPARAM_LANGUAGE_ENGLISH);
        snprintf(val, size, "%s", v == PSP_SYSTEMPARAM_LANGUAGE_RUSSIAN ? "РУССКИЙ"
                                : v == PSP_SYSTEMPARAM_LANGUAGE_ENGLISH ? "ENGLISH" : pm_t("ДРУГОЙ", "OTHER"));
    } else if (i == IT_SYS_NICK) {
        char nick[32];
        memset(nick, 0, sizeof(nick));
        if (sceUtilityGetSystemParamString(PSP_SYSTEMPARAM_ID_STRING_NICKNAME, nick, sizeof(nick) - 1) != 0)
            nick[0] = 0;
        snprintf(val, size, "%s", nick[0] ? nick : "-");
    } else if (i == IT_SYS_TZ) {
        int tz = sys_get_int(PSP_SYSTEMPARAM_ID_INT_TIMEZONE, 0);
        tz_text(tz, val, size);
    } else if (i == IT_SYS_DST)
        snprintf(val, size, "%s", sys_get_int(PSP_SYSTEMPARAM_ID_INT_DAYLIGHTSAVINGS, 0)
                                    ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"));
    else if (i == IT_SYS_DATE) {
        int m = sys_get_int(PSP_SYSTEMPARAM_ID_INT_DATE_FORMAT, 2);
        snprintf(val, size, "%s", m == 0 ? pm_t("ГГГГ-ММ-ДД", "YYYY-MM-DD")
                                : m == 1 ? pm_t("ММ-ДД-ГГГГ", "MM-DD-YYYY")
                                         : pm_t("ДД-ММ-ГГГГ", "DD-MM-YYYY"));
    } else if (i == IT_SYS_TIME)
        snprintf(val, size, "%s", sys_get_int(PSP_SYSTEMPARAM_ID_INT_TIME_FORMAT, 0)
                                    ? pm_t("12 ЧАСОВ", "12 HOUR") : pm_t("24 ЧАСА", "24 HOUR"));
    else if (i == IT_SYS_BTN)
        snprintf(val, size, "%s", sys_get_int(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, 0) ? "X - OK" : "O - OK");
}

static void draw_main(void)
{
    static const char *keys[IT_COUNT] = {
        "ЯЗЫК", "WI-FI WPA2", "ЯРКОСТЬ", "ГРОМКОСТЬ", "РЕЖИМ ЭКРАНА", "СОХРАНЕНИЯ", "FTP И ВЕБ",
        "ПЛАГИНЫ", "О WI-FI", "ЛОГИ", "ЯЗЫК PSP", "ИМЯ КОНСОЛИ", "ЧАСОВОЙ ПОЯС",
        "ЛЕТНЕЕ ВРЕМЯ", "ФОРМАТ ДАТЫ", "ФОРМАТ ВРЕМЕНИ", "КНОПКИ X/O"
    };
    static const char *ens[IT_COUNT] = {
        "LANGUAGE", "WI-FI WPA2", "BRIGHTNESS", "VOLUME", "SCREEN MODE", "SAVES", "FTP AND WEB",
        "PLUGINS", "ABOUT WI-FI", "LOGS", "PSP LANGUAGE", "PSP NICKNAME", "TIME ZONE",
        "DAYLIGHT SAVING", "DATE FORMAT", "TIME FORMAT", "X/O BUTTONS"
    };
    char val[48];
    if (sel < top_main) top_main = sel;
    if (sel > top_main + MAIN_ROWS - 1) top_main = sel - MAIN_ROWS + 1;
    pm_gfx_text(10, 34, pm_t("НАСТРОЙКИ", "SETTINGS"), COL_ACCENT);
    pm_gfx_text_right(470, 34, "PSP MINIMAL", COL_DIM);
    for (int row = 0; row < MAIN_ROWS; row++) {
        int i = top_main + row;
        if (i >= IT_COUNT)
            break;
        int y = 56 + row * 22;
        if (i == sel)
            pm_gfx_rect(6, y - 4, PM_W - 12, 20, COL_PANEL2);
        pm_gfx_text(16, y, pm_t(keys[i], ens[i]), i == sel ? COL_TEXT : COL_DIM);
        item_value(i, val, sizeof(val));
        pm_gfx_text_right(466, y, val, i == sel ? COL_ACCENT : COL_DIM);
    }
    if (top_main > 0)
        pm_gfx_text(471, 34, "^", COL_DIM);
    if (top_main + MAIN_ROWS < IT_COUNT)
        pm_gfx_text(471, 232, "v", COL_DIM);
    pm_gfx_text(10, PM_H - 18, pm_t("ВЛЕВО/ВПРАВО - ИЗМЕНИТЬ   X - ОТКРЫТЬ   START - ВЫХОД",
                                   "LEFT/RIGHT - CHANGE   X - OPEN   START - EXIT"), COL_DIM);
}

static void draw_plugins(void)
{
    int count = 0;
    while (pm_plugins_get(count)) count++;
    pm_gfx_text(10, 34, pm_t("ПЛАГИНЫ", "PLUGINS"), COL_ACCENT);
    pm_gfx_text_right(470, 34, pm_t("X - ВКЛ/ВЫКЛ   O - НАЗАД", "X - ON/OFF   O - BACK"), COL_DIM);
    if (!count)
        pm_gfx_text(12, 60, pm_t("Нет файла ms0:/SEPLUGINS/PLUGINS.TXT", "Missing ms0:/SEPLUGINS/PLUGINS.TXT"), COL_DIM);
    if (sel_plugin < top) top = sel_plugin;
    if (sel_plugin > top + 9) top = sel_plugin - 9;
    for (int i = top; i < count && i < top + 10; i++) {
        const PmPlugin *p = pm_plugins_get(i);
        int y = 56 + (i - top) * 18;
        if (i == sel_plugin)
            pm_gfx_rect(6, y - 3, PM_W - 12, 17, COL_PANEL2);
        pm_gfx_text(12, y, p->name, i == sel_plugin ? COL_TEXT : COL_DIM);
        pm_gfx_text(300, y, p->runlevel, COL_DIM);
        pm_gfx_text_right(468, y, p->on ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"), p->on ? COL_GOOD : COL_DIM);
    }
}

static void draw_wifi_info(void)
{
    static const char *ru[] = {
        "WI-FI НА PSP: ТОЛЬКО 2,4 ГГЦ, ТОЛЬКО 802.11B.",
        "РОУТЕР: 802.11B/G, КАНАЛ 1-11, WPA2-PSK AES.",
        "СМЕСЬ WPA+WPA2, TKIP И WPA3 НЕ РАБОТАЮТ.",
        "WPA2 В ARK-5: ПУНКТ WI-FI WPA2 В НАСТРОЙКАХ.",
        "ПОСЛЕ СМЕНЫ WPA2 ПЕРЕЗАГРУЗИТЕ PSP.",
        "ЕСЛИ НЕ РАБОТАЕТ: ПОПРОБУЙТЕ WPA2 ВКЛ И ВЫКЛ.",
        "СЕТЬ PSP: ВЫКЛЮЧИТЕ PSP, ЗАЖМИТЕ SELECT, ВКЛЮЧИТЕ.",
        "XMB > НАСТРОЙКИ > НАСТРОЙКИ СЕТИ > ИНФРАСТРУКТУРА.",
        "ПРОФИЛЬ 1 (wifi_profile В config.cfg).",
        "O - НАЗАД"
    };
    static const char *en[] = {
        "PSP WI-FI: 2.4 GHZ ONLY, 802.11B ONLY.",
        "ROUTER: 802.11B/G, CHANNEL 1-11, WPA2-PSK AES.",
        "WPA+WPA2 MIXED, TKIP AND WPA3 DO NOT WORK.",
        "WPA2 IN ARK-5: THE WI-FI WPA2 ITEM IN SETTINGS.",
        "RESTART THE PSP AFTER CHANGING WPA2.",
        "IF IT FAILS: TRY WPA2 ON AND OFF.",
        "PSP NETWORK: POWER OFF, HOLD SELECT, POWER ON.",
        "XMB > SETTINGS > NETWORK SETTINGS > INFRASTRUCTURE.",
        "PROFILE 1 (wifi_profile IN CONFIG.CFG).",
        "O - BACK"
    };
    pm_gfx_text(10, 34, pm_t("WI-FI: ОГРАНИЧЕНИЯ", "WI-FI: LIMITS"), COL_ACCENT);
    for (int i = 0; i < 10; i++)
        pm_gfx_text(14, 58 + i * 18, pm_t(ru[i], en[i]), i == 9 ? COL_DIM : COL_TEXT);
}

static void draw_logs(void)
{
    pm_gfx_text(10, 34, pm_t("ЛОГИ", "LOGS"), COL_ACCENT);
    pm_gfx_text_right(470, 34, pm_t("X - ОТКРЫТЬ   O - НАЗАД", "X - OPEN   O - BACK"), COL_DIM);
    if (!nlogs)
        pm_gfx_text(12, 60, pm_t("Логов нет: ms0:/PSPMINIMAL/*.log", "No logs: ms0:/PSPMINIMAL/*.log"), COL_DIM);
    if (sel_log < top_log) top_log = sel_log;
    if (sel_log > top_log + 9) top_log = sel_log - 9;
    for (int i = top_log; i < nlogs && i < top_log + 10; i++) {
        int y = 56 + (i - top_log) * 18;
        if (i == sel_log)
            pm_gfx_rect(6, y - 3, PM_W - 12, 17, COL_PANEL2);
        pm_gfx_text(12, y, log_names[i], i == sel_log ? COL_TEXT : COL_DIM);
    }
}

static void draw_log_view(void)
{
    char b[LOG_COLS + 2];
    pm_gfx_text(10, 12, log_names[log_file], COL_ACCENT);
    if (log_nlines > LOG_ROWS)
        pm_gfx_text_right(470, 12, pm_t("ВВЕРХ/ВНИЗ - ПРОКРУТКА", "UP/DOWN - SCROLL"), COL_DIM);
    else
        pm_gfx_text_right(470, 12, pm_t("O - НАЗАД", "O - BACK"), COL_DIM);
    for (int i = 0; i < LOG_ROWS; i++) {
        int li = log_top + i;
        if (li >= log_nlines)
            break;
        int l = log_ll[li];
        if (l < 0) l = 0;
        if (l > LOG_COLS) l = LOG_COLS;
        memcpy(b, log_buf + log_lo[li], (size_t)l);
        b[l] = 0;
        pm_gfx_text(10, 34 + i * 16, b, COL_TEXT);
    }
    if (!log_nlines)
        pm_gfx_text(10, 40, pm_t("Файл пуст.", "The file is empty."), COL_DIM);
    pm_gfx_text(10, PM_H - 18, pm_t("O - НАЗАД", "O - BACK"), COL_DIM);
}

static void draw(void)
{
    pm_gfx_begin(COL_BG);
    if (state == ST_MAIN || state == ST_MSG) draw_main();
    else if (state == ST_PLUGINS) draw_plugins();
    else if (state == ST_LOGS) draw_logs();
    else if (state == ST_LOG_VIEW) draw_log_view();
    else draw_wifi_info();
    if (state == ST_MSG) {
        pm_gfx_panel(60, 110, 360, 44, COL_PANEL2, COL_ACCENT);
        pm_gfx_text(72, 128, message, COL_TEXT);
    }
    pm_shade_panel(&shade);
    pm_gfx_end();
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_input_init();
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    if (pm_cfg_load(&cfg) < 0) {
        pm_cfg_set(&cfg, "lang", "ru");
        pm_cfg_set_int(&cfg, "wifi_on", 1);
        pm_cfg_set_int(&cfg, "brightness", 60);
        pm_cfg_set_int(&cfg, "volume", 20);
        pm_cfg_set_int(&cfg, "screen_mode", 0);
        pm_cfg_save(&cfg);
    }
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    pm_gfx_set_dim(pm_cfg_get_int(&cfg, "brightness", 60));
    pm_plugins_load();
    pm_shade_init(&shade);
    ark_wpa2 = pm_ark_setting_get("wpa2", pm_cfg_get_int(&cfg, "wifi_on", 1));

    for (;;) {
        PmInput in;
        pm_input_poll(&in);

        /* control shade (L): drawn full screen, blocks the settings keys */
        {
            int was_open = shade.open;
            if (pm_shade_input(&shade, &in, NULL)) {
                pm_shade_frame(&shade);
                continue;
            }
            if (was_open) {
                /* the shade may have changed brightness or volume: reload config */
                pm_cfg_load(&cfg);
                ark_wpa2 = pm_ark_setting_get("wpa2", pm_cfg_get_int(&cfg, "wifi_on", 1));
            }
        }

        if (state == ST_MSG) {
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_MAIN;
        } else if (state == ST_WIFI_INFO) {
            if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS))
                state = ST_MAIN;
        } else if (state == ST_LOGS) {
            if (nlogs > 0) {
                if (in.pressed & PSP_CTRL_UP) sel_log = (sel_log + nlogs - 1) % nlogs;
                if (in.pressed & PSP_CTRL_DOWN) sel_log = (sel_log + 1) % nlogs;
                if (in.pressed & PSP_CTRL_CROSS)
                    open_log(sel_log);
            }
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_MAIN;
        } else if (state == ST_LOG_VIEW) {
            int max_top = log_nlines - LOG_ROWS;
            if (max_top < 0) max_top = 0;
            if (in.pressed & PSP_CTRL_UP) log_top = log_top > 0 ? log_top - 1 : 0;
            if (in.pressed & PSP_CTRL_DOWN) log_top = log_top < max_top ? log_top + 1 : max_top;
            if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS))
                state = ST_LOGS;
        } else if (state == ST_PLUGINS) {
            int count = 0;
            while (pm_plugins_get(count)) count++;
            if (in.pressed & PSP_CTRL_UP) sel_plugin = (sel_plugin + count - 1) % (count ? count : 1);
            if (in.pressed & PSP_CTRL_DOWN) sel_plugin = (sel_plugin + 1) % (count ? count : 1);
            if ((in.pressed & PSP_CTRL_CROSS) && count > 0) {
                const PmPlugin *p = pm_plugins_get(sel_plugin);
                pm_plugins_set(sel_plugin, p->on ? 0 : 1);
                pm_plugins_save();
            }
            if (in.pressed & PSP_CTRL_CIRCLE) {
                state = ST_MAIN;
                pm_cfg_set_int(&cfg, "wifi_on", wifi_is_on());
                pm_cfg_save(&cfg);
            }
        } else { /* ST_MAIN */
            if (in.pressed & PSP_CTRL_UP) sel = (sel + IT_COUNT - 1) % IT_COUNT;
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % IT_COUNT;
            if (in.pressed & PSP_CTRL_LEFT) change(-1);
            if (in.pressed & PSP_CTRL_RIGHT) change(1);
            if (in.pressed & PSP_CTRL_CROSS) {
                if (sel == IT_SAVES) {
                    launch_app("PSPMINSAVES", pm_t("СОХРАНЕНИЯ", "SAVES"));
                } else if (sel == IT_FTP) {
                    launch_app("PSPMINFTP", pm_t("FTP И ВЕБ", "FTP AND WEB"));
                } else if (sel == IT_PLUGINS) {
                    pm_plugins_load();
                    sel_plugin = 0;
                    top = 0;
                    state = ST_PLUGINS;
                } else if (sel == IT_WIFI_INFO) {
                    state = ST_WIFI_INFO;
                } else if (sel == IT_LOGS) {
                    scan_logs();
                    sel_log = 0;
                    top_log = 0;
                    state = ST_LOGS;
                } else if (sel == IT_SYS_NICK) {
                    sys_nickname_edit();
                }
            }
            if (in.pressed & PSP_CTRL_START)
                break;
        }
        draw();
    }
    sceKernelExitGame();
    return 0;
}

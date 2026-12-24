/* PSP Minimal - settings: language, Wi-Fi WPA2 switch, brightness, volume,
 * screen mode, plugin manager, Wi-Fi limitations page. */
#include <string.h>
#include <stdio.h>
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <psploadexec_kernel.h>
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

enum { IT_LANG, IT_WIFI, IT_BRIGHT, IT_VOLUME, IT_SCREEN, IT_SAVES, IT_FTP, IT_PLUGINS, IT_WIFI_INFO, IT_COUNT };
enum { ST_MAIN, ST_PLUGINS, ST_WIFI_INFO, ST_MSG };

static PmConfig cfg;
static int state = ST_MAIN;
static int sel, sel_plugin, top;
static char message[160];

static void show_msg(const char *m)
{
    strncpy(message, m, sizeof(message) - 1);
    message[sizeof(message) - 1] = 0;
    state = ST_MSG;
}

static int ark_wpa2;

static int wifi_is_on(void)
{
    /* ARK-5 stores WPA2 in its own SETTINGS.TXT; config.cfg keeps the last value */
    return ark_wpa2;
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
        if (r == 0)
            ark_wpa2 = v;
        if (r == 0)
            show_msg(v ? pm_t("WPA2 ВКЛ В ARK. ПЕРЕЗАГРУЗИТЕ PSP.", "WPA2 ON IN ARK. RESTART THE PSP.")
                       : pm_t("WPA2 ВЫКЛ В ARK. ПЕРЕЗАГРУЗИТЕ PSP.", "WPA2 OFF IN ARK. RESTART THE PSP."));
        else
            show_msg(pm_t("НЕ УДАЛОСЬ ЗАПИСАТЬ SETTINGS.TXT ARK.", "COULD NOT WRITE ARK SETTINGS.TXT."));
    } else if (sel == IT_BRIGHT) {
        int b = pm_cfg_get_int(&cfg, "brightness", 60) + dir * 10;
        if (b < 20) b = 20;
        if (b > 100) b = 100;
        pm_cfg_set_int(&cfg, "brightness", b);
        pm_cfg_save(&cfg);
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
    }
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
    pm_log("launch.log", "settings: %s rc=0x%08X", s_path, (unsigned)r);
    char em[120];
    snprintf(em, sizeof(em), pm_t("НЕ УДАЛОСЬ ЗАПУСТИТЬ: %08X", "LAUNCH FAILED: %08X"), (unsigned)r);
    show_msg(em);
}

static void draw_main(void)
{
    static const char *keys[IT_COUNT] = {
        "ЯЗЫК", "WI-FI WPA2", "ЯРКОСТЬ", "ГРОМКОСТЬ", "РЕЖИМ ЭКРАНА", "СОХРАНЕНИЯ", "FTP И ВЕБ", "ПЛАГИНЫ", "О WI-FI"
    };
    static const char *ens[IT_COUNT] = {
        "LANGUAGE", "WI-FI WPA2", "BRIGHTNESS", "VOLUME", "SCREEN MODE", "SAVES", "FTP AND WEB", "PLUGINS", "ABOUT WI-FI"
    };
    char val[32];
    pm_gfx_text(10, 34, pm_t("НАСТРОЙКИ", "SETTINGS"), COL_ACCENT);
    pm_gfx_text_right(470, 34, "PSP MINIMAL", COL_DIM);
    for (int i = 0; i < IT_COUNT; i++) {
        int y = 56 + i * 22;
        if (i == sel)
            pm_gfx_rect(6, y - 4, PM_W - 12, 20, COL_PANEL2);
        pm_gfx_text(16, y, pm_t(keys[i], ens[i]), i == sel ? COL_TEXT : COL_DIM);
        val[0] = 0;
        if (i == IT_LANG)
            snprintf(val, sizeof(val), "%s", pm_cfg_get_int(&cfg, "lang_en", 0) ? "ENGLISH" : "РУССКИЙ");
        else if (i == IT_WIFI)
            snprintf(val, sizeof(val), "%s", wifi_is_on() ? pm_t("ВКЛ", "ON") : pm_t("ВЫКЛ", "OFF"));
        else if (i == IT_BRIGHT)
            snprintf(val, sizeof(val), "%d%%", pm_cfg_get_int(&cfg, "brightness", 60));
        else if (i == IT_VOLUME)
            snprintf(val, sizeof(val), "%d / 30", pm_cfg_get_int(&cfg, "volume", 20));
        else if (i == IT_SCREEN) {
            int m = pm_cfg_get_int(&cfg, "screen_mode", 0);
            snprintf(val, sizeof(val), "%s", m == 0 ? pm_t("РАСТЯНУТЬ", "STRETCH")
                                                : m == 1 ? pm_t("ПРОПОРЦИИ", "ASPECT") : pm_t("ОРИГИНАЛ", "ORIGINAL"));
        } else if (i == IT_SAVES || i == IT_FTP || i == IT_PLUGINS || i == IT_WIFI_INFO)
            snprintf(val, sizeof(val), ">");
        pm_gfx_text_right(466, y, val, i == sel ? COL_ACCENT : COL_DIM);
    }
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
        "PROFILE 1 (wifi_profile IN config.cfg).",
        "O - BACK"
    };
    pm_gfx_text(10, 34, pm_t("WI-FI: ОГРАНИЧЕНИЯ", "WI-FI: LIMITS"), COL_ACCENT);
    for (int i = 0; i < 10; i++)
        pm_gfx_text(14, 58 + i * 18, pm_t(ru[i], en[i]), i == 9 ? COL_DIM : COL_TEXT);
}

static void draw(void)
{
    pm_gfx_begin(COL_BG);
    if (state == ST_MAIN || state == ST_MSG) draw_main();
    else if (state == ST_PLUGINS) draw_plugins();
    else draw_wifi_info();
    if (state == ST_MSG) {
        pm_gfx_panel(60, 110, 360, 44, COL_PANEL2, COL_ACCENT);
        pm_gfx_text(72, 128, message, COL_TEXT);
    }
    pm_gfx_end();
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_input_init();
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    pm_plugins_load();
    ark_wpa2 = pm_ark_setting_get("wpa2", pm_cfg_get_int(&cfg, "wifi_on", 1));

    for (;;) {
        PmInput in;
        pm_input_poll(&in);

        if (state == ST_MSG) {
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_MAIN;
        } else if (state == ST_WIFI_INFO) {
            if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS))
                state = ST_MAIN;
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
                    launch_app("PSPMINSAVES");
                } else if (sel == IT_FTP) {
                    launch_app("PSPMINFTP");
                } else if (sel == IT_PLUGINS) {
                    pm_plugins_load();
                    sel_plugin = 0;
                    top = 0;
                    state = ST_PLUGINS;
                } else if (sel == IT_WIFI_INFO) {
                    state = ST_WIFI_INFO;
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

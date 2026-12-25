/* PSP Minimal - saves manager.
 * - backups of /PSP/SAVEDATA to /BACKUP/SAVEDATA/<date-time>
 * - restore of the newest backup back to /PSP/SAVEDATA
 * - backup of the settings (config.cfg, PLUGINS.TXT) to /BACKUP/CONFIG
 * - upload of the newest backup to an FTP server
 * - FTP server login settings (host, port, user, password, folder) */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <psprtc.h>
#include <pspnet_apctl.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinSaves", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

#define SAVE_ROOT   "ms0:/PSP/SAVEDATA"
#define SAVE_BACKUP "ms0:/BACKUP/SAVEDATA"
#define CFG_BACKUP  "ms0:/BACKUP/CONFIG"

enum { ST_MENU, ST_MSG, ST_CONFIRM, ST_BACKUPS, ST_FTP };

static PmConfig cfg;
static int state = ST_MENU;
static int sel, sel_bk, top_bk;
static int confirm_yes;
static int confirm_what;
static char message[240];
static int msg_color;
static char ip_buf[64];

static const char *FTP_RU[5] = { "СЕРВЕР", "ПОРТ", "ЛОГИН", "ПАРОЛЬ", "ПАПКА" };
static const char *FTP_EN[5] = { "SERVER", "PORT", "LOGIN", "PASSWORD", "FOLDER" };
static const char *FTP_KEY[5] = { "ftp_host", "ftp_port", "ftp_user", "ftp_pass", "ftp_dir" };

static char backups[16][32];
static int nbackups;

static void show_msg(const char *m, int color)
{
    snprintf(message, sizeof(message), "%s", m);
    msg_color = color;
    state = ST_MSG;
}

/* Shows a progress line at once; the action after it blocks the main loop. */
static void show_busy(const char *text)
{
    pm_gfx_begin(COL_BG);
    pm_gfx_text(12, 60, pm_t("СОХРАНЕНИЯ", "SAVES"), COL_ACCENT);
    pm_gfx_text(12, 110, text, COL_TEXT);
    pm_gfx_text(12, PM_H - 18, pm_t("НЕ ВЫКЛЮЧАЙТЕ PSP", "DO NOT POWER OFF"), COL_DIM);
    pm_gfx_end();
}

/* Returns 1 if the folder has at least one file or folder inside. */
static int dir_not_empty(const char *path)
{
    SceUID d = sceIoDopen(path);
    if (d < 0)
        return 0;
    SceIoDirent de;
    int found = 0;
    while (sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        found = 1;
        break;
    }
    sceIoDclose(d);
    return found;
}

static void stamp_now(char out[32])
{
    ScePspDateTime t;
    memset(&t, 0, sizeof(t));
    sceRtcGetCurrentClockLocalTime(&t);
    snprintf(out, 32, "%04d%02d%02d-%02d%02d%02d",
             (int)t.year, (int)t.month, (int)t.day,
             (int)t.hour, (int)t.minute, (int)t.second);
}

static void scan_backups(void)
{
    nbackups = 0;
    SceUID d = sceIoDopen(SAVE_BACKUP);
    if (d < 0)
        return;
    SceIoDirent de;
    while (nbackups < 16 && sceIoDread(d, &de) > 0) {
        if (!(de.d_stat.st_attr & FIO_SO_IFDIR))
            continue;
        if (de.d_name[0] == '.')
            continue;
        strncpy(backups[nbackups], de.d_name, 31);
        backups[nbackups][31] = 0;
        nbackups++;
    }
    sceIoDclose(d);
    /* newest first: names are date-time stamps */
    for (int i = 0; i < nbackups; i++)
        for (int j = i + 1; j < nbackups; j++)
            if (strcmp(backups[i], backups[j]) < 0) {
                char t[32];
                strcpy(t, backups[i]);
                strcpy(backups[i], backups[j]);
                strcpy(backups[j], t);
            }
}

static void backup_saves(void)
{
    if (!dir_not_empty(SAVE_ROOT)) {
        show_msg(pm_t("Сохранений нет: ms0:/PSP/SAVEDATA пуста.", "No saves: ms0:/PSP/SAVEDATA is empty."), COL_WARN);
        return;
    }
    pm_mkdirs("ms0:/BACKUP");
    pm_mkdirs(SAVE_BACKUP);
    char stamp[32], dst[256];
    stamp_now(stamp);
    snprintf(dst, sizeof(dst), "%s/%s", SAVE_BACKUP, stamp);
    if (pm_exists(dst)) {
        show_msg(pm_t("Резервная копия с таким временем уже есть. Повторите через секунду.",
                      "A backup with this time already exists. Try again in a second."), COL_WARN);
        return;
    }
    show_busy(pm_t("Копирование сохранений...", "Copying saves..."));
    int r = pm_copy_tree(SAVE_ROOT, dst);
    scan_backups();
    if (r == 0) {
        char m[200];
        snprintf(m, sizeof(m), pm_t("Сохранения скопированы в /BACKUP/SAVEDATA/%s.", "Saves copied to /BACKUP/SAVEDATA/%s."), stamp);
        show_msg(m, COL_GOOD);
    } else {
        show_msg(pm_t("Ошибка копирования: проверьте место на карте.", "Copy error: check free space."), COL_WARN);
    }
}

static void restore_backup(const char *name)
{
    char src[256];
    snprintf(src, sizeof(src), "%s/%s", SAVE_BACKUP, name);
    if (!pm_is_dir(src)) {
        show_msg(pm_t("Копия не найдена.", "Backup not found."), COL_WARN);
        return;
    }
    pm_mkdirs("ms0:/PSP");
    pm_mkdir(SAVE_ROOT);
    int r = pm_copy_tree(src, SAVE_ROOT);
    show_msg(r == 0 ? pm_t("Сохранения восстановлены из копии.", "Saves restored from the backup.")
                    : pm_t("Ошибка восстановления: проверьте место на карте.", "Restore error: check free space."),
            r == 0 ? COL_GOOD : COL_WARN);
}

static void backup_cfg(void)
{
    pm_mkdirs("ms0:/BACKUP");
    pm_mkdirs(CFG_BACKUP);
    int r = 0;
    if (pm_exists(PM_CONFIG_PATH)) {
        char dst[200];
        snprintf(dst, sizeof(dst), "%s/config.cfg", CFG_BACKUP);
        if (pm_copy_file(PM_CONFIG_PATH, dst, 0) < 0)
            r = -1;
    }
    if (pm_exists(PM_PLUGINS_TXT)) {
        char dst[200];
        snprintf(dst, sizeof(dst), "%s/PLUGINS.TXT", CFG_BACKUP);
        if (pm_copy_file(PM_PLUGINS_TXT, dst, 0) < 0)
            r = -1;
    }
    show_msg(r == 0 ? pm_t("Настройки скопированы в /BACKUP/CONFIG.", "Settings copied to /BACKUP/CONFIG.")
                    : pm_t("Ошибка копирования настроек.", "Settings copy failed."),
            r == 0 ? COL_GOOD : COL_WARN);
}

/* Uploads a local file or folder to the FTP server under remote_path. */
static int ftp_upload_tree(const char *host, int port, const char *user, const char *pass,
                           const char *local, const char *remote)
{
    if (!pm_is_dir(local)) {
        return pm_ftp_put(host, port, user, pass, remote, local, 0) < 0 ? -1 : 0;
    }
    if (pm_ftp_mkdir_path(host, port, user, pass, remote) < 0)
        return -1;
    SceUID d = sceIoDopen(local);
    if (d < 0)
        return -1;
    int r = 0;
    SceIoDirent de;
    while (sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        char l2[256], r2[256];
        if (snprintf(l2, sizeof(l2), "%s/%s", local, de.d_name) >= (int)sizeof(l2) ||
            snprintf(r2, sizeof(r2), "%s/%s", remote, de.d_name) >= (int)sizeof(r2)) {
            r = -1;
            continue;
        }
        if (ftp_upload_tree(host, port, user, pass, l2, r2) < 0)
            r = -1;
    }
    sceIoDclose(d);
    return r;
}

static void ftp_upload_newest(void)
{
    char host[64] = "", user[32] = "", pass[32] = "", dir[96] = "/pspmin-backup";
    pm_cfg_get_str(&cfg, "ftp_host", host, sizeof(host));
    pm_cfg_get_str(&cfg, "ftp_user", user, sizeof(user));
    pm_cfg_get_str(&cfg, "ftp_pass", pass, sizeof(pass));
    pm_cfg_get_str(&cfg, "ftp_dir", dir, sizeof(dir));
    int port = pm_cfg_get_int(&cfg, "ftp_port", 21);
    if (!host[0]) {
        show_msg(pm_t("Не задан ftp_host. Откройте FTP и заполните адрес сервера.", "ftp_host is not set. Open FTP and fill the server address."), COL_WARN);
        return;
    }
    if (!user[0])
        strcpy(user, "anonymous");
    if (!pass[0])
        strcpy(pass, "anonymous@");
    scan_backups();
    if (!nbackups) {
        show_msg(pm_t("Нет резервных копий. Сначала сделайте копию сохранений.", "No backups. Make a save backup first."), COL_WARN);
        return;
    }
    char local[256], remote[256];
    snprintf(local, sizeof(local), "%s/%s", SAVE_BACKUP, backups[0]);
    snprintf(remote, sizeof(remote), "%s/%s", dir, backups[0]);
    show_busy(pm_t("Подключение к сети...", "Connecting to the network..."));
    if (pm_net_init() < 0 || pm_net_connect() < 0) {
        show_msg(pm_t("Нет сети. Проверьте Wi-Fi в настройках PSP и включите WPA2.", "No network. Check Wi-Fi in PSP settings and turn WPA2 on."), COL_WARN);
        return;
    }
    show_busy(pm_t("Отправка копии на FTP...", "Uploading the backup to FTP..."));
    int r = ftp_upload_tree(host, port, user, pass, local, remote);
    if (r == 0) {
        char m[220];
        snprintf(m, sizeof(m), pm_t("Копия %s отправлена на %s.", "Backup %s uploaded to %s."), backups[0], host);
        show_msg(m, COL_GOOD);
    } else {
        show_msg(pm_t("Ошибка FTP: проверьте адрес, логин, пароль и сеть.", "FTP error: check the address, login, password and network."), COL_WARN);
    }
}

static void show_ip(void)
{
    show_busy(pm_t("Подключение к сети...", "Connecting to the network..."));
    if (pm_net_init() < 0 || pm_net_connect() < 0) {
        show_msg(pm_t("Нет сети. Проверьте Wi-Fi в настройках PSP и включите WPA2.", "No network. Check Wi-Fi in PSP settings and turn WPA2 on."), COL_WARN);
        return;
    }
    SceNetApctlInfo info;
    memset(&info, 0, sizeof(info));
    if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0)
        snprintf(ip_buf, sizeof(ip_buf), "%s", info.ip);
    else
        snprintf(ip_buf, sizeof(ip_buf), "%s", pm_t("не получен", "not received"));
    state = ST_MENU;
}

static void draw(void)
{
    pm_gfx_begin(COL_BG);
    if (state == ST_BACKUPS) {
        pm_gfx_text(10, 20, pm_t("ВОССТАНОВИТЬ КОПИЮ", "RESTORE BACKUP"), COL_ACCENT);
        pm_gfx_text_right(470, 20, pm_t("X - ВОССТАНОВИТЬ   O - НАЗАД", "X - RESTORE   O - BACK"), COL_DIM);
        if (!nbackups)
            pm_gfx_text(12, 56, pm_t("Копий нет: ms0:/BACKUP/SAVEDATA пуста", "No backups: ms0:/BACKUP/SAVEDATA is empty"), COL_DIM);
        if (sel_bk < top_bk) top_bk = sel_bk;
        if (sel_bk > top_bk + 9) top_bk = sel_bk - 9;
        for (int i = top_bk; i < nbackups && i < top_bk + 10; i++) {
            int y = 52 + (i - top_bk) * 19;
            if (i == sel_bk)
                pm_gfx_rect(6, y - 4, PM_W - 12, 18, COL_PANEL2);
            pm_gfx_text(14, y, backups[i], i == sel_bk ? COL_TEXT : COL_DIM);
        }
    } else if (state == ST_FTP) {
        /* read values directly so the screen always shows the saved data */
        char host[64] = "", user[32] = "", pass[32] = "", dir[96] = "";
        pm_cfg_get_str(&cfg, "ftp_host", host, sizeof(host));
        pm_cfg_get_str(&cfg, "ftp_user", user, sizeof(user));
        pm_cfg_get_str(&cfg, "ftp_pass", pass, sizeof(pass));
        pm_cfg_get_str(&cfg, "ftp_dir", dir, sizeof(dir));
        char port[16];
        snprintf(port, sizeof(port), "%d", pm_cfg_get_int(&cfg, "ftp_port", 21));
        const char *vals[5] = { host, port, user, pass, dir };
        pm_gfx_text(10, 20, pm_t("FTP ДЛЯ КОПИЙ", "FTP FOR BACKUPS"), COL_ACCENT);
        pm_gfx_text_right(470, 20, pm_t("X - ИЗМЕНИТЬ   O - НАЗАД", "X - EDIT   O - BACK"), COL_DIM);
        for (int i = 0; i < 5; i++) {
            int y = 52 + i * 24;
            if (i == sel)
                pm_gfx_rect(6, y - 5, PM_W - 12, 22, COL_PANEL2);
            pm_gfx_text(14, y, pm_t(FTP_RU[i], FTP_EN[i]), i == sel ? COL_TEXT : COL_DIM);
            pm_gfx_text(160, y, vals[i][0] ? vals[i] : "-", i == sel ? COL_ACCENT : COL_DIM);
        }
        pm_gfx_text(10, PM_H - 18, pm_t("ДАННЫЕ ХРАНЯТСЯ В ФАЙЛЕ НАСТРОЕК НА КАРТЕ", "VALUES ARE KEPT IN THE SETTINGS FILE ON THE CARD"), COL_DIM);
    } else {
        static const char *ru[7] = {
            "СДЕЛАТЬ КОПИЮ СОХРАНЕНИЙ",
            "ВОССТАНОВИТЬ ИЗ КОПИИ",
            "СДЕЛАТЬ КОПИЮ НАСТРОЕК",
            "ОТПРАВИТЬ НОВУЮ КОПИЮ ПО FTP",
            "НАСТРОЙКИ FTP",
            "ПОКАЗАТЬ IP",
            "ВЫХОД"
        };
        static const char *en[7] = {
            "BACK UP SAVES",
            "RESTORE FROM BACKUP",
            "BACK UP SETTINGS",
            "UPLOAD NEWEST BACKUP BY FTP",
            "FTP SETTINGS",
            "SHOW IP",
            "EXIT"
        };
        pm_gfx_text(10, 22, pm_t("СОХРАНЕНИЯ", "SAVES"), COL_ACCENT);
        pm_gfx_text_right(470, 22, pm_t("X - ВЫПОЛНИТЬ", "X - RUN"), COL_DIM);
        for (int i = 0; i < 7; i++) {
            int y = 54 + i * 22;
            if (i == sel)
                pm_gfx_rect(6, y - 4, PM_W - 12, 20, COL_PANEL2);
            pm_gfx_text(14, y, pm_t(ru[i], en[i]), i == sel ? COL_TEXT : COL_DIM);
        }
        if (ip_buf[0]) {
            char ip[80];
            snprintf(ip, sizeof(ip), "%s: %s", pm_t("IP PSP", "PSP IP"), ip_buf);
            pm_gfx_text(10, PM_H - 34, ip, COL_GOOD);
        }
        pm_gfx_text(10, PM_H - 18, pm_t("ВВЕРХ/ВНИЗ - ВЫБОР   START - ВЫХОД", "UP/DOWN - SELECT   START - EXIT"), COL_DIM);
    }
    if (state == ST_CONFIRM) {
        pm_gfx_panel(40, 96, 400, 80, COL_PANEL2, COL_ACCENT);
        pm_gfx_text(56, 112, pm_t("ВОССТАНОВИТЬ СОХРАНЕНИЯ ИЗ КОПИИ?", "RESTORE SAVES FROM THE BACKUP?"), COL_TEXT);
        pm_gfx_text(56, 132, backups[sel_bk], COL_DIM);
        pm_gfx_text(150, 152, pm_t("НЕТ", "NO"), confirm_yes ? COL_DIM : COL_GOOD);
        pm_gfx_text(300, 152, pm_t("ДА", "YES"), confirm_yes ? COL_WARN : COL_DIM);
    } else if (state == ST_MSG) {
        pm_gfx_panel(20, 84, 440, 104, COL_PANEL2, msg_color);
        char tmp[240];
        strncpy(tmp, message, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = 0;
        int len = (int)strlen(tmp);
        for (int i = 0; i < 3 && i * 52 < len; i++) {
            char l[54];
            strncpy(l, tmp + i * 52, 52);
            l[52] = 0;
            pm_gfx_text(32, 100 + i * 18, l, COL_TEXT);
        }
        pm_gfx_text(32, 168, pm_t("X - ЗАКРЫТЬ", "X - CLOSE"), COL_DIM);
    }
    pm_gfx_end();
}

static void edit_ftp_field(int field)
{
    char buf[96] = "";
    if (field == 1)
        snprintf(buf, sizeof(buf), "%d", pm_cfg_get_int(&cfg, "ftp_port", 21));
    else
        pm_cfg_get_str(&cfg, FTP_KEY[field], buf, sizeof(buf));
    if (pm_text_input(pm_t(FTP_RU[field], FTP_EN[field]), buf, 80)) {
        if (field == 1) {
            int p = atoi(buf);
            if (p <= 0 || p > 65535)
                p = 21;
            pm_cfg_set_int(&cfg, FTP_KEY[field], p);
        } else {
            pm_cfg_set(&cfg, FTP_KEY[field], buf);
        }
        pm_cfg_save(&cfg);
    }
    state = ST_FTP;
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_gfx_apply_saved_dim();
    pm_input_init();
    PmShade shade;
    pm_shade_init(&shade);
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    scan_backups();

    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (pm_shade_input(&shade, &in, NULL)) {
            pm_shade_frame(&shade);
            continue;
        }

        if (state == ST_MSG) {
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_MENU;
        } else if (state == ST_BACKUPS) {
            if (nbackups > 0) {
                if (in.pressed & PSP_CTRL_UP) sel_bk = (sel_bk + nbackups - 1) % nbackups;
                if (in.pressed & PSP_CTRL_DOWN) sel_bk = (sel_bk + 1) % nbackups;
                if (in.pressed & PSP_CTRL_CROSS) {
                    confirm_yes = 0;
                    state = ST_CONFIRM;
                }
            }
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_MENU;
        } else if (state == ST_CONFIRM) {
            if (in.pressed & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT))
                confirm_yes = !confirm_yes;
            if (in.pressed & PSP_CTRL_CROSS) {
                if (confirm_yes)
                    restore_backup(backups[sel_bk]);
                else
                    state = ST_BACKUPS;
            }
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_BACKUPS;
        } else if (state == ST_FTP) {
            if (in.pressed & PSP_CTRL_UP) sel = (sel + 4) % 5;
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % 5;
            if (in.pressed & PSP_CTRL_CROSS)
                edit_ftp_field(sel);
            if (in.pressed & PSP_CTRL_CIRCLE) {
                sel = 0;
                state = ST_MENU;
            }
        } else { /* ST_MENU */
            if (in.pressed & PSP_CTRL_UP) sel = (sel + 6) % 7;
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % 7;
            if (in.pressed & PSP_CTRL_CROSS) {
                if (sel == 0) backup_saves();
                else if (sel == 1) { scan_backups(); sel_bk = 0; top_bk = 0; state = ST_BACKUPS; }
                else if (sel == 2) backup_cfg();
                else if (sel == 3) ftp_upload_newest();
                else if (sel == 4) { sel = 0; state = ST_FTP; }
                else if (sel == 5) {
                    show_ip();
                } else {
                    break;
                }
            }
            if (in.pressed & PSP_CTRL_START)
                break;
        }
        draw();
        sceDisplayWaitVblankStart();
    }
    sceKernelExitGame();
    return 0;
}

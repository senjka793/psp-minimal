/* PSP Minimal - FTP server and web access to the memory stick.
 * - FTP server on ftp_port (default 21), login from ftp_user / ftp_pass
 * - HTTP server on web_port (default 8080), read-only file list and files
 * - the root of both servers is ms0:/
 * - CIRCLE or START stops both servers */
#include <string.h>
#include <stdio.h>
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspnet_apctl.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinFtp", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

static volatile int stop_flag;
static int ftp_sock = -1;
static int web_sock = -1;
static char ftp_user[32] = "psp";
static char ftp_pass[32] = "psp";
static int ftp_port = 21;
static int web_port = 8080;
static char ip_buf[64];
static char status_line[160];
static char net_reason[96];
static int status_good;
static SceUID th_ftp = -1, th_web = -1;

static int ftp_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    pm_ftp_serve(ftp_sock, ftp_user, ftp_pass, &stop_flag);
    return 0;
}

static int web_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    pm_http_serve(web_sock, &stop_flag);
    return 0;
}

static void draw(void)
{
    char b[160];
    pm_gfx_begin(COL_BG);
    pm_gfx_text(10, 20, pm_t("FTP И ВЕБ ДОСТУП", "FTP AND WEB ACCESS"), COL_ACCENT);
    pm_gfx_text_right(470, 20, pm_t("O / START - СТОП", "O / START - STOP"), COL_DIM);

    pm_gfx_panel(20, 34, 440, 204, COL_PANEL2, ip_buf[0] ? COL_ACCENT : COL_WARN);

    if (!ip_buf[0]) {
        int y = 88;
        pm_gfx_text(32, 46, pm_t("НЕТ ПОДКЛЮЧЕНИЯ К СЕТИ", "NO NETWORK CONNECTION"), COL_WARN);
        pm_gfx_text(32, 64, net_reason, COL_TEXT);
        pm_gfx_text(32, y, pm_t("1. СЕТЬ PSP: ВЫКЛЮЧИТЕ PSP, ЗАЖМИТЕ SELECT, ВКЛЮЧИТЕ.",
                                "1. PSP NETWORK: POWER OFF, HOLD SELECT, POWER ON."), COL_TEXT); y += 18;
        pm_gfx_text(32, y, pm_t("2. В XMB: НАСТРОЙКИ > НАСТРОЙКИ СЕТИ > ИНФРАСТРУКТУРА.",
                                "2. XMB > SETTINGS > NETWORK SETTINGS > INFRASTRUCTURE."), COL_TEXT); y += 18;
        pm_gfx_text(32, y, pm_t("3. WPA2: НАСТРОЙКИ > WI-FI WPA2, ЗАТЕМ ПЕРЕЗАГРУЗКА.",
                                "3. WPA2: SETTINGS > WI-FI WPA2, THEN RESTART."), COL_TEXT); y += 18;
        pm_gfx_text(32, y, pm_t("4. РОУТЕР: 2,4 ГГЦ, WPA2-PSK AES, БЕЗ WPA3 И TKIP.",
                                "4. ROUTER: 2.4 GHZ, WPA2-PSK AES, NO WPA3 OR TKIP."), COL_TEXT); y += 18;
        pm_gfx_text(32, y, pm_t("5. WPA2 В ARK-5 МОЖЕТ НЕ РАБОТАТЬ: ПРОБУЙТЕ ВКЛ И ВЫКЛ.",
                                "5. ARK-5 WPA2 MAY FAIL: TRY ON AND OFF."), COL_DIM); y += 18;
        pm_gfx_text(32, y, pm_t("ПРОТОКОЛ: ms0:/PSPMINIMAL/net.log",
                                "LOG: ms0:/PSPMINIMAL/net.log"), COL_DIM);
    } else {
        pm_gfx_text(34, 62, pm_t("АДРЕС PSP", "PSP ADDRESS"), COL_DIM);
        pm_gfx_text(180, 62, ip_buf, COL_GOOD);
        snprintf(b, sizeof(b), "ftp://%s:%d/", ip_buf, ftp_port);
        pm_gfx_text(34, 88, "FTP", COL_DIM);
        pm_gfx_text(180, 88, b, COL_TEXT);
        snprintf(b, sizeof(b), "http://%s:%d/", ip_buf, web_port);
        pm_gfx_text(34, 110, "WEB", COL_DIM);
        pm_gfx_text(180, 110, b, COL_TEXT);
        snprintf(b, sizeof(b), "%s / %s", ftp_user, ftp_pass);
        pm_gfx_text(34, 132, pm_t("ЛОГИН / ПАРОЛЬ", "LOGIN / PASSWORD"), COL_DIM);
        pm_gfx_text(180, 132, b, COL_TEXT);
        snprintf(b, sizeof(b), pm_t("FTP-порт %d   ВЕБ-порт %d", "FTP port %d   WEB port %d"), ftp_port, web_port);
        pm_gfx_text(34, 154, b, COL_DIM);
    }

    if (status_line[0])
        pm_gfx_text(20, 200, status_line, status_good ? COL_GOOD : COL_WARN);
    pm_gfx_text(20, PM_H - 18, pm_t("ПОКА ПРИЛОЖЕНИЕ ОТКРЫТО, КАРТА ДОСТУПНА В СЕТИ", "THE CARD IS SHARED WHILE THIS APP IS OPEN"), COL_DIM);
    pm_gfx_end();
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_gfx_apply_saved_dim();
    pm_input_init();
    PmShade shade;
    pm_shade_init(&shade);
    PmConfig cfg;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);

    ftp_port = pm_cfg_get_int(&cfg, "ftp_port", 21);
    if (ftp_port <= 0 || ftp_port > 65535)
        ftp_port = 21;
    web_port = pm_cfg_get_int(&cfg, "web_port", 8080);
    if (web_port <= 0 || web_port > 65535)
        web_port = 8080;
    pm_cfg_get_str(&cfg, "ftp_user", ftp_user, sizeof(ftp_user));
    if (!ftp_user[0])
        strcpy(ftp_user, "psp");
    pm_cfg_get_str(&cfg, "ftp_pass", ftp_pass, sizeof(ftp_pass));
    if (!ftp_pass[0])
        strcpy(ftp_pass, "psp");

    /* connect to the saved Wi-Fi profile */
    status_line[0] = 0;
    net_reason[0] = 0;
    pm_gfx_begin(COL_BG);
    pm_gfx_text(20, 100, pm_t("Подключение к сети...", "Connecting to the network..."), COL_ACCENT);
    pm_gfx_text(20, 122, pm_t("Подключение занимает до 40 секунд.", "The connection can take up to 40 seconds."), COL_DIM);
    pm_gfx_end();
    int init_rc = pm_net_init();
    int conn_rc = init_rc == 0 ? pm_net_connect() : init_rc;
    if (init_rc != 0) {
        pm_log("net.log", "ftp: net init rc=0x%08X", (unsigned)init_rc);
        snprintf(net_reason, sizeof(net_reason), pm_t("ОШИБКА МОДУЛЕЙ СЕТИ: 0x%08X", "NETWORK MODULES ERROR: 0x%08X"), (unsigned)init_rc);
    } else if (conn_rc == 0) {
        SceNetApctlInfo info;
        memset(&info, 0, sizeof(info));
        if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0)
            snprintf(ip_buf, sizeof(ip_buf), "%s", info.ip);
        ftp_sock = pm_sock_listen(ftp_port);
        web_sock = pm_sock_listen(web_port);
        int ok = 1;
        if (ftp_sock >= 0) {
            th_ftp = sceKernelCreateThread("pspmin_ftp", ftp_thread, 0x18, 0x4000, 0, NULL);
            if (th_ftp >= 0)
                sceKernelStartThread(th_ftp, 0, NULL);
            else
                ok = 0;
        }
        if (web_sock >= 0) {
            th_web = sceKernelCreateThread("pspmin_web", web_thread, 0x18, 0x4000, 0, NULL);
            if (th_web >= 0)
                sceKernelStartThread(th_web, 0, NULL);
            else
                ok = 0;
        }
        if (ftp_sock < 0)
            snprintf(status_line, sizeof(status_line), pm_t("FTP-порт %d занят или закрыт.", "FTP port %d is busy or blocked."), ftp_port);
        else if (web_sock < 0)
            snprintf(status_line, sizeof(status_line), pm_t("Веб-порт %d занят или закрыт.", "Web port %d is busy or blocked."), web_port);
        else if (!ok)
            snprintf(status_line, sizeof(status_line), pm_t("Не удалось запустить потоки серверов.", "Could not start the server threads."));
        status_good = ok && ftp_sock >= 0 && web_sock >= 0;
        if (status_good)
            snprintf(status_line, sizeof(status_line), pm_t("Серверы запущены.", "Servers are running."));
    } else {
        pm_log("net.log", "ftp: connect rc=%d (0x%08X)", conn_rc, (unsigned)conn_rc);
        if (conn_rc == -2)
            strcpy(net_reason, pm_t("ТАЙМ-АУТ ПОДКЛЮЧЕНИЯ (40 С)", "CONNECT TIMEOUT (40 S)"));
        else if (conn_rc == -3)
            strcpy(net_reason, pm_t("ПЕРЕКЛЮЧАТЕЛЬ WI-FI ВЫКЛЮЧЕН", "WI-FI SWITCH IS OFF"));
        else if (conn_rc == -4)
            strcpy(net_reason, pm_t("ТОЧКА ДОСТУПА ОТКЛОНИЛА ПОДКЛЮЧЕНИЕ", "ACCESS POINT REJECTED THE CONNECTION"));
        else
            snprintf(net_reason, sizeof(net_reason), pm_t("ОШИБКА ПОДКЛЮЧЕНИЯ: 0x%08X", "CONNECT ERROR: 0x%08X"), (unsigned)conn_rc);
        status_good = 0;
    }

    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (pm_shade_input(&shade, &in, NULL)) {
            pm_shade_frame(&shade);
            continue;
        }
        if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START))
            break;
        draw();
        sceDisplayWaitVblankStart();
    }

    stop_flag = 1;
    if (th_ftp >= 0 || th_web >= 0)
        sceKernelDelayThread(500 * 1000);
    if (th_ftp >= 0)
        sceKernelTerminateDeleteThread(th_ftp);
    if (th_web >= 0)
        sceKernelTerminateDeleteThread(th_web);
    if (ftp_sock >= 0)
        pm_sock_close(ftp_sock);
    if (web_sock >= 0)
        pm_sock_close(web_sock);
    sceKernelExitGame();
    return 0;
}

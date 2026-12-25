/* PSP Minimal - game loader over Wi-Fi.
 * - reads /PSPMINIMAL/catalog.json (JSON: name, file, url, size, sha256, target)
 * - HTTP download with Range resume, and FTP download with REST resume
 * - queue: SQUARE marks items, SELECT starts the queue
 * - during a transfer: SELECT = pause/resume, CIRCLE = cancel (.part stays)
 * - SHA-256 check: a bad file is deleted and not installed
 * - installs to /ISO or /PSP/GAME (ZIP is unpacked)
 * - checks /PSPMINIMAL/update.json: signature + SHA-256 (bad package is refused)
 * - HTTPS is refused with an explanation: the PSP TLS stack is too old */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinDownloader", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

enum { ST_LIST, ST_BUSY, ST_MSG };

static PmConfig cfg;
static int state = ST_LIST;
static int sel, top;
static char line1[120], line2[120];
static char msg[240];
static int msg_color;
static long dl_done, dl_total;
static unsigned int last_draw;
static int paused;
static unsigned int tick_last;
static unsigned int tick_pad;
static int queued[PM_MAX_CATALOG];

static unsigned int now_ms(void) { return sceKernelGetSystemTimeLow() / 1000; }

static void set_msg(const char *l1, const char *l2, int color)
{
    strncpy(line1, l1, sizeof(line1) - 1);
    line1[sizeof(line1) - 1] = 0;
    strncpy(line2, l2 ? l2 : "", sizeof(line2) - 1);
    line2[sizeof(line2) - 1] = 0;
    strncpy(msg, l1, sizeof(msg) - 1);
    msg_color = color;
}

static void show_msg(const char *text, int color)
{
    strncpy(msg, text, sizeof(msg) - 1);
    msg[sizeof(msg) - 1] = 0;
    msg_color = color;
    state = ST_MSG;
}

/* ---------------- screens ---------------- */
static void draw(void);

static void redraw_now(void)
{
    if (state == ST_BUSY)
        draw();
}

static void tick_screen(void)
{
    if (now_ms() - last_draw > 120) {
        last_draw = now_ms();
        redraw_now();
    }
}

/* Pause / cancel while a transfer is running.
 * Returns 0 to continue, 1 to abort. */
static int net_tick(void)
{
    unsigned int t = now_ms();
    if (t - tick_last < 30)
        return 0;
    tick_last = t;
    unsigned int b = pm_input_peek();
    unsigned int pr = b & ~tick_pad;
    tick_pad = b;

    if (pr & PSP_CTRL_CIRCLE)
        return 1;
    if (pr & PSP_CTRL_SELECT)
        paused = !paused;
    if (paused) {
        for (;;) {
            redraw_now();
            b = pm_input_peek();
            pr = b & ~tick_pad;
            tick_pad = b;
            if (pr & PSP_CTRL_CIRCLE)
                return 1;
            if (pr & PSP_CTRL_SELECT) {
                paused = 0;
                break;
            }
            sceKernelDelayThread(30 * 1000);
        }
    } else {
        tick_screen();
    }
    return 0;
}

static void draw(void)
{
    pm_gfx_begin(COL_BG);
    if (state == ST_BUSY) {
        char b[80];
        pm_gfx_text(12, 34, pm_t("ЗАГРУЗКА", "DOWNLOAD"), COL_ACCENT);
        pm_gfx_text(12, 70, line1, COL_TEXT);
        pm_gfx_text(12, 88, line2, COL_DIM);
        int w = PM_W - 48;
        pm_gfx_frame(24, 116, w, 16, COL_DIM);
        if (dl_total > 0) {
            int fill = (int)((long)w * dl_done / dl_total);
            if (fill > w - 2) fill = w - 2;
            if (fill < 0) fill = 0;
            pm_gfx_rect(25, 117, fill, 14, COL_ACCENT);
            snprintf(b, sizeof(b), "%ld / %ld KB", dl_done / 1024, dl_total / 1024);
        } else {
            snprintf(b, sizeof(b), "%ld KB", dl_done / 1024);
        }
        pm_gfx_text(12, 140, b, COL_TEXT);
        if (paused)
            pm_gfx_text(12, 164, pm_t("ПАУЗА. SELECT - ПРОДОЛЖИТЬ, O - ОТМЕНА",
                                      "PAUSED. SELECT - RESUME, O - CANCEL"), COL_ACCENT);
        else
            pm_gfx_text(12, 164, pm_t("SELECT - ПАУЗА   O - ОТМЕНА", "SELECT - PAUSE   O - CANCEL"), COL_DIM);
        pm_gfx_text(12, PM_H - 18, pm_t("НЕ ВЫКЛЮЧАЙТЕ PSP", "DO NOT POWER OFF"), COL_DIM);
    } else if (state == ST_MSG) {
        pm_gfx_panel(20, 84, 440, 104, COL_PANEL2, msg_color);
        char tmp[240];
        strncpy(tmp, msg, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = 0;
        int len = (int)strlen(tmp);
        for (int i = 0; i < 3 && i * 52 < len; i++) {
            char l[54];
            strncpy(l, tmp + i * 52, 52);
            l[52] = 0;
            pm_gfx_text(32, 100 + i * 18, l, COL_TEXT);
        }
        pm_gfx_text(32, 168, pm_t("X - ЗАКРЫТЬ", "X - CLOSE"), COL_DIM);
    } else {
        int n = 0;
        while (pm_catalog_get(n)) n++;
        pm_gfx_text(10, 30, pm_t("ЗАГРУЗКИ", "DOWNLOADS"), COL_ACCENT);
        pm_gfx_text_right(470, 30, pm_t("X - СКАЧАТЬ  КВАДРАТ - В ОЧЕРЕДЬ", "X - DOWNLOAD  SQUARE - QUEUE"), COL_DIM);
        if (sel < top) top = sel;
        if (sel > top + 9) top = sel - 9;
        for (int i = top; i <= n && i <= top + 9; i++) {
            int y = 52 + (i - top) * 19;
            if (i == sel)
                pm_gfx_rect(6, y - 4, PM_W - 12, 18, COL_PANEL2);
            if (i < n) {
                const PmCatalogEntry *e = pm_catalog_get(i);
                char meta[48], nm[80];
                snprintf(meta, sizeof(meta), "%u MB  %s", e->size / (1024 * 1024), e->target);
                snprintf(nm, sizeof(nm), "%s%s", queued[i] ? "* " : "", e->name);
                pm_gfx_text(14, y, nm, i == sel ? COL_TEXT : COL_DIM);
                pm_gfx_text_right(468, y, meta, COL_DIM);
            } else {
                pm_gfx_text(14, y, pm_t("ПРОВЕРИТЬ ОБНОВЛЕНИЕ (update.json)", "CHECK UPDATE (update.json)"), i == sel ? COL_TEXT : COL_DIM);
            }
        }
        if (!n)
            pm_gfx_text(12, 200, pm_t("Нет каталога: ms0:/PSPMINIMAL/catalog.json", "No catalog: ms0:/PSPMINIMAL/catalog.json"), COL_DIM);
        int nq = 0;
        for (int i = 0; i < PM_MAX_CATALOG; i++)
            nq += queued[i] ? 1 : 0;
        if (nq > 0) {
            char q[64];
            snprintf(q, sizeof(q), pm_t("Очередь: %d. SELECT - СКАЧАТЬ ОЧЕРЕДЬ", "Queue: %d. SELECT - DOWNLOAD QUEUE"), nq);
            pm_gfx_text(10, PM_H - 34, q, COL_GOOD);
        }
        pm_gfx_text(10, PM_H - 18, pm_t("ВВЕРХ/ВНИЗ - ВЫБОР   X - ДЕЙСТВИЕ   SELECT - ОЧЕРЕДЬ   START - ВЫХОД",
                                        "UP/DOWN - SELECT   X - ACTION   SELECT - QUEUE   START - EXIT"), COL_DIM);
    }
    pm_gfx_end();
}

/* ---------------- URL helpers ---------------- */
typedef struct {
    int http;          /* 1 = http, 0 = ftp */
    char host[96];
    int port;
    char user[48], pass[48];
    char path[224];
} Url;

static void url_copy(char *dst, int size, const char *src, const char *end)
{
    int n = 0;
    while (src < end && *src && n < size - 1)
        dst[n++] = *src++;
    dst[n] = 0;
}

static int url_parse(const char *url, Url *u)
{
    memset(u, 0, sizeof(*u));
    const char *p;
    if (!strncmp(url, "http://", 7)) {
        u->http = 1;
        u->port = 80;
        p = url + 7;
    } else if (!strncmp(url, "ftp://", 6)) {
        u->http = 0;
        u->port = 21;
        p = url + 6;
        const char *at = strchr(p, '@');
        const char *slash0 = strchr(p, '/');
        if (at && (!slash0 || at < slash0)) {
            const char *col = memchr(p, ':', (size_t)(at - p));
            if (col) {
                url_copy(u->user, sizeof(u->user), p, col);
                url_copy(u->pass, sizeof(u->pass), col + 1, at);
            } else {
                url_copy(u->user, sizeof(u->user), p, at);
            }
            p = at + 1;
        }
        if (!u->user[0]) {
            strncpy(u->user, "anonymous", sizeof(u->user) - 1);
            strncpy(u->pass, "anonymous@", sizeof(u->pass) - 1);
        }
    } else {
        return -1;
    }
    const char *slash = strchr(p, '/');
    const char *hend = slash ? slash : p + strlen(p);
    const char *col = memchr(p, ':', (size_t)(hend - p));
    if (col) {
        url_copy(u->host, sizeof(u->host), p, col);
        char ps[8];
        url_copy(ps, sizeof(ps), col + 1, hend);
        u->port = atoi(ps);
    } else {
        url_copy(u->host, sizeof(u->host), p, hend);
    }
    if (!u->host[0] || u->port <= 0 || u->port > 65535)
        return -1;
    snprintf(u->path, sizeof(u->path), "%s", slash ? slash : "/");
    return 0;
}

static int url_join(const char *url, char *out, int out_size)
{
    if (!strncmp(url, "http://", 7) || !strncmp(url, "ftp://", 6)) {
        snprintf(out, out_size, "%s", url);
        return 0;
    }
    if (!strncmp(url, "https://", 8))
        return -2;
    char base[160];
    base[0] = 0;
    pm_cfg_get_str(&cfg, "catalog_base", base, sizeof(base));
    if (!base[0])
        return -3;
    snprintf(out, out_size, "%s%s%s", base, base[strlen(base) - 1] == '/' ? "" : "/", url);
    return 0;
}

/* ---------------- one download ---------------- */
/* Returns 0 ok, -1 network, -2 server answer, -3 aborted. */
static int transfer(const char *full, const char *part, int *code)
{
    Url u;
    if (url_parse(full, &u) < 0)
        return -1;
    tick_last = 0;
    tick_pad = pm_input_peek();
    if (u.http)
        return pm_http_get(full, part, &dl_done, &dl_total, code, net_tick);
    return pm_ftp_get(u.host, u.port, u.user, u.pass, u.path, part, &dl_done, &dl_total, net_tick);
}

static int do_download(int index)
{
    const PmCatalogEntry *e = pm_catalog_get(index);
    char full[300];
    char url[300];
    char part[200];
    int jr = url_join(e->url[0] ? e->url : e->file, url, sizeof(url));
    if (jr == -2) {
        show_msg(pm_t("HTTPS не поддерживается: TLS в прошивке PSP слишком старый и не проходит проверку сертификата. Используйте HTTP или FTP.",
                      "HTTPS is not supported: the PSP TLS stack is too old to pass a certificate check. Use HTTP or FTP."), COL_WARN);
        return -1;
    }
    if (jr < 0) {
        show_msg(pm_t("Не задан catalog_base в config.cfg (например http://192.168.1.10/pspmin/ или ftp://psp:psp@192.168.1.10/pspmin/).",
                      "catalog_base is not set in config.cfg (for example http://192.168.1.10/pspmin/ or ftp://psp:psp@192.168.1.10/pspmin/)."), COL_WARN);
        return -1;
    }
    snprintf(full, sizeof(full), "%s", url);
    pm_mkdir(PM_ROOT);
    pm_mkdir(PM_DOWNLOAD_DIR);
    snprintf(part, sizeof(part), "%s/%s.part", PM_DOWNLOAD_DIR, e->file);

    set_msg(pm_t("Подключение к сети...", "Connecting to the network..."), e->name, COL_ACCENT);
    state = ST_BUSY;
    paused = 0;
    dl_done = pm_file_size(part);
    if (dl_done < 0) dl_done = 0;
    dl_total = e->size;
    last_draw = 0;
    draw();
    if (pm_net_init() < 0 || pm_net_connect() < 0) {
        show_msg(pm_t("Нет сети. Проверьте Wi-Fi в настройках PSP и включите WPA2.",
                      "No network. Check Wi-Fi in PSP settings and turn WPA2 on."), COL_WARN);
        return -1;
    }

    set_msg(e->name, pm_t("Загрузка с докачкой...", "Downloading with resume..."), COL_TEXT);
    int code = 0;
    int r = transfer(full, part, &code);
    if (r == -3) {
        show_msg(pm_t("Отменено. Часть файла сохранена, при следующем запуске загрузка продолжится.",
                      "Cancelled. The partial file is kept; the next run resumes it."), COL_WARN);
        return -3;
    }
    if (r < 0) {
        char m[240];
        if (r == -2)
            snprintf(m, sizeof(m), pm_t("Сервер ответил %d. Файл не скачан; докачка возможна позже.",
                                        "Server answered %d. File not downloaded; resume is possible later."), code);
        else
            strcpy(m, pm_t("Обрыв связи. Часть файла сохранена, при следующем запуске загрузка продолжится.",
                           "Connection lost. The partial file is kept; the next run resumes it."));
        show_msg(m, COL_WARN);
        return -1;
    }

    /* SHA-256 check */
    set_msg(pm_t("Проверка SHA-256...", "Checking SHA-256..."), e->file, COL_ACCENT);
    draw();
    if (e->sha256[0]) {
        char hex[65];
        if (pm_sha256_file(part, hex, 0) < 0 || strcasecmp(hex, e->sha256) != 0) {
            pm_remove(part);
            show_msg(pm_t("Неверная SHA-256. Битый файл удалён и не установлен.",
                          "Wrong SHA-256. The bad file was deleted and not installed."), COL_WARN);
            return -1;
        }
    }

    /* install */
    set_msg(pm_t("Установка...", "Installing..."), e->target, COL_ACCENT);
    draw();
    int ir = -1;
    char dest[200];
    if (!strcmp(e->target, "zip-iso") || !strcmp(e->target, "zip-game")) {
        const char *dir = !strcmp(e->target, "zip-iso") ? PM_ISO_DIR : PM_GAME_DIR;
        pm_mkdir(dir);
        ir = pm_zip_extract_all(part, dir, 0);
        if (ir >= 0)
            pm_remove(part);
    } else {
        pm_mkdir(PM_ISO_DIR);
        snprintf(dest, sizeof(dest), "%s/%s", PM_ISO_DIR, e->file);
        pm_remove(dest);
        ir = pm_copy_file(part, dest, 0);
        if (ir == 0)
            pm_remove(part);
    }
    if (ir < 0) {
        show_msg(pm_t("Ошибка установки: проверьте место на карте и формат.",
                      "Install error: check free space and the format."), COL_WARN);
        return -1;
    }
    show_msg(pm_t("Готово. Игра появилась в списке «Игры».", "Done. The game is now in the Games list."), COL_GOOD);
    return 0;
}

static void do_update_check(void)
{
    char dg[65];
    int r = pm_update_verify(PM_ROOT "/update.json", dg);
    if (r == 0)
        show_msg(pm_t("Обновление подтверждено: SHA-256 и подпись верны.", "Update verified: SHA-256 and signature are correct."), COL_GOOD);
    else if (r == -4)
        show_msg(pm_t("Неверная подпись пакета. Установка запрещена.", "Wrong package signature. Install refused."), COL_WARN);
    else if (r == -6)
        show_msg(pm_t("SHA-256 пакета не совпадает. Установка запрещена.", "Package SHA-256 mismatch. Install refused."), COL_WARN);
    else if (r == -3)
        show_msg(pm_t("Файл пакета не найден рядом с update.json.", "The package file is not next to update.json."), COL_WARN);
    else
        show_msg(pm_t("update.json не найден или повреждён.", "update.json is missing or broken."), COL_WARN);
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_gfx_apply_saved_dim();
    pm_input_init();
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    pm_catalog_load(PM_CATALOG_PATH);
    PmShade shade;
    pm_shade_init(&shade);

    for (;;) {
        if (state == ST_LIST) {
            PmInput in;
            pm_input_poll(&in);
            if (pm_shade_input(&shade, &in, NULL)) {
                pm_shade_frame(&shade);
                continue;
            }
            int n = 0;
            while (pm_catalog_get(n)) n++;
            int total = n + 1;
            if (in.pressed & PSP_CTRL_UP) sel = (sel + total - 1) % total;
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % total;
            if (in.pressed & PSP_CTRL_SQUARE) {
                if (sel < n)
                    queued[sel] = !queued[sel];
            }
            if (in.pressed & PSP_CTRL_CROSS) {
                if (sel < n) {
                    int r = do_download(sel);
                    if (r == 0)
                        queued[sel] = 0;
                    if (state == ST_MSG)
                        state = ST_MSG;
                } else {
                    do_update_check();
                }
            }
            if (in.pressed & PSP_CTRL_SELECT) {
                for (int i = 0; i < n; i++) {
                    if (!queued[i])
                        continue;
                    int r = do_download(i);
                    if (r == 0)
                        queued[i] = 0;
                    if (r == -3)
                        break;
                    if (r == 0 && state == ST_MSG)
                        continue;
                    if (r < 0)
                        break;
                }
            }
            if (in.pressed & PSP_CTRL_START)
                break;
        } else if (state == ST_MSG) {
            PmInput in;
            pm_input_poll(&in);
            if (pm_shade_input(&shade, &in, NULL)) {
                pm_shade_frame(&shade);
                continue;
            }
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_LIST;
        }
        draw();
        sceDisplayWaitVblankStart();
    }
    sceKernelExitGame();
    return 0;
}

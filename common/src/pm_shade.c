/* PSP Minimal - control shade (L button), shared by all apps.
 * Brightness (software dim), volume (saved value), battery, Wi-Fi status
 * (asks the Wi-Fi module when opened), memory card space and notices.
 * LEFT/RIGHT can be held: the value repeats while the key is down.
 * The Wi-Fi switch is re-read every frame: moving it updates the shade. */
#include <string.h>
#include <stdio.h>
#include <pspkernel.h>
#include <psppower.h>
#include <pspwlan.h>
#include "pspmin.h"

#define SH_BG     PM_COLOR(14, 17, 22)
#define SH_PANEL  PM_COLOR(24, 30, 39)
#define SH_PANEL2 PM_COLOR(34, 44, 57)
#define SH_ACCENT PM_COLOR(0, 176, 255)
#define SH_TEXT   PM_COLOR(232, 238, 244)
#define SH_DIM    PM_COLOR(120, 132, 146)
#define SH_GOOD   PM_COLOR(70, 214, 140)
#define SH_WARN   PM_COLOR(255, 96, 96)

#define SH_HOLD_DELAY 400   /* ms before the value starts to repeat */
#define SH_HOLD_STEP  80    /* ms between repeats */
#define SH_WIFI_RETRY 8000  /* ms between checks while the shade stays open */

static unsigned int shade_ms(void)
{
    return sceKernelGetSystemTimeLow() / 1000;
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

static void notice_add(PmShade *s, const char *txt)
{
    if (s->nnotices >= 4 || !txt || !txt[0])
        return;
    int max = (int)sizeof(s->notices[0]) - 1;
    int l = (int)strlen(txt);
    if (l > max) {
        /* cut on a UTF-8 character boundary: do not leave a half letter */
        l = max;
        while (l > 0 && ((unsigned char)txt[l] & 0xC0) == 0x80)
            l--;
    }
    char *d = s->notices[s->nnotices];
    memcpy(d, txt, (size_t)l);
    d[l] = 0;
    s->nnotices++;
}

void pm_shade_init(PmShade *s)
{
    memset(s, 0, sizeof(*s));
}

/* Rebuild the notice list: battery, Wi-Fi switch, WPA2 restart, free space, app text. */
static void shade_fill_notices(PmShade *s)
{
    char b[80];
    PmConfig cfg;
    s->nnotices = 0;
    s->none = 0;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    if (s->bat < 20 && !s->charging) {
        snprintf(b, sizeof(b), pm_t("БАТАРЕЯ РАЗРЯЖЕНА: %d%%", "LOW BATTERY: %d%%"), s->bat);
        notice_add(s, b);
    }
    if (!s->wifi_sw)
        notice_add(s, pm_t("WI-FI: ПЕРЕКЛЮЧАТЕЛЬ ВЫКЛЮЧЕН", "WI-FI: SWITCH IS OFF"));
    if (pm_cfg_get_int(&cfg, "wpa2_restart", 0))
        notice_add(s, pm_t("WPA2: НУЖНА ПЕРЕЗАГРУЗКА PSP", "WPA2: RESTART THE PSP"));
    if (s->mb_ok && s->mb < 32)
        notice_add(s, pm_t("МАЛО МЕСТА НА КАРТЕ ПАМЯТИ", "LOW SPACE ON MEMORY STICK"));
    if (s->msg[0])
        notice_add(s, s->msg);
    if (s->nnotices == 0) {
        notice_add(s, pm_t("НОВЫХ УВЕДОМЛЕНИЙ НЕТ", "NO NEW NOTIFICATIONS"));
        s->none = 1;
    }
}

static void shade_open(PmShade *s, const char *msg)
{
    PmConfig cfg;
    pm_shade_init(s);
    s->open = 1;
    s->t0 = shade_ms();
    if (msg)
        snprintf(s->msg, sizeof(s->msg), "%s", msg);
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    s->bright = pm_cfg_get_int(&cfg, "brightness", 60);
    if (s->bright < 20) s->bright = 20;
    if (s->bright > 100) s->bright = 100;
    s->vol = pm_cfg_get_int(&cfg, "volume", 20);
    if (s->vol < 0) s->vol = 0;
    if (s->vol > 30) s->vol = 30;

    s->bat = scePowerGetBatteryLifePercent();
    if (s->bat < 0) s->bat = 0;
    s->charging = scePowerIsBatteryCharging() > 0;
    s->wifi_sw = sceWlanGetSwitchState() > 0;
    s->wifi = s->wifi_sw ? PM_WIFI_CHECKING : PM_WIFI_OFF;
    s->wifi_t0 = s->t0;
    if (s->wifi_sw)
        pm_net_wifi_check_start();
    s->mb = free_space_mb();
    s->mb_ok = s->mb >= 0;
    shade_fill_notices(s);
}

/* Change the selected value by dir (-1 or +1); the file is saved later. */
static void shade_change(PmShade *s, int dir)
{
    if (s->sel == 0) {
        int b = s->bright + dir * 10;
        if (b < 20) b = 20;
        if (b > 100) b = 100;
        if (b == s->bright)
            return;
        s->bright = b;
        pm_gfx_set_dim(b);
    } else {
        int v = s->vol + dir;
        if (v < 0) v = 0;
        if (v > 30) v = 30;
        if (v == s->vol)
            return;
        s->vol = v;
    }
    s->cfg_dirty = 1;
    s->cfg_t = shade_ms();
}

static void shade_save(PmShade *s)
{
    if (!s->cfg_dirty)
        return;
    PmConfig cfg;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    pm_cfg_set_int(&cfg, "brightness", s->bright);
    pm_cfg_set_int(&cfg, "volume", s->vol);
    pm_cfg_save(&cfg);
    s->cfg_dirty = 0;
}

/* Wi-Fi switch moved while the shade is open: restart or stop the check. */
static void shade_wifi_refresh(PmShade *s, unsigned int now)
{
    int sw = sceWlanGetSwitchState() > 0;
    if (sw != s->wifi_sw) {
        s->wifi_sw = sw;
        if (sw) {
            s->wifi = PM_WIFI_CHECKING;
            s->wifi_t0 = now;
            pm_net_wifi_check_start();
        } else {
            s->wifi = PM_WIFI_OFF;
        }
        shade_fill_notices(s);
        return;
    }
    if (s->wifi == PM_WIFI_CHECKING) {
        s->wifi = pm_net_wifi_check_poll(now - s->wifi_t0);
        if (s->wifi == PM_WIFI_OFF) {
            s->wifi_sw = 0;
            return;
        }
        if (s->wifi == PM_WIFI_FAILED)
            s->wifi_retry = now + SH_WIFI_RETRY;
    } else if (s->wifi == PM_WIFI_FAILED && s->wifi_sw) {
        if ((int)(now - s->wifi_retry) >= 0) {
            s->wifi = PM_WIFI_CHECKING;
            s->wifi_t0 = now;
            pm_net_wifi_check_start();
        }
    }
}

int pm_shade_input(PmShade *s, PmInput *in, const char *msg)
{
    if (!s->open) {
        if (in->pressed & PSP_CTRL_LTRIGGER) {
            shade_open(s, msg);
            return 1;
        }
        return 0;
    }
    unsigned int now = shade_ms();
    shade_wifi_refresh(s, now);

    if (in->pressed & (PSP_CTRL_LTRIGGER | PSP_CTRL_CIRCLE | PSP_CTRL_CROSS)) {
        shade_save(s);
        s->open = 0;
        s->hold_dir = 0;
        in->pressed = 0;
        in->released = 0;
        return 0;
    }
    if (in->pressed & PSP_CTRL_UP) {
        s->sel = 0;
        s->hold_dir = 0;
    }
    if (in->pressed & PSP_CTRL_DOWN) {
        s->sel = 1;
        s->hold_dir = 0;
    }

    /* LEFT/RIGHT (or the stick) change the value; hold to repeat */
    unsigned int held = in->pad.Buttons;
    int left = (held & PSP_CTRL_LEFT) != 0;
    int right = (held & PSP_CTRL_RIGHT) != 0;
    int dir = (left && !right) ? -1 : (right && !left) ? 1 : 0;
    if (dir != 0) {
        if (s->hold_dir != dir) {
            s->hold_dir = dir;
            shade_change(s, dir);
            s->hold_next = now + SH_HOLD_DELAY;
        } else if ((int)(now - s->hold_next) >= 0) {
            shade_change(s, dir);
            s->hold_next = now + SH_HOLD_STEP;
        }
    } else {
        s->hold_dir = 0;
    }
    if (s->cfg_dirty && (int)(now - s->cfg_t) >= 300)
        shade_save(s);

    in->pressed = 0;
    in->released = 0;
    return 1;
}

static void draw_bar(int x, int y, int w, int h, int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pm_gfx_rect(x, y, w, h, SH_PANEL2);
    if (pct > 0)
        pm_gfx_rect(x, y, w * pct / 100, h, SH_ACCENT);
    pm_gfx_frame(x, y, w, h, SH_DIM);
}

void pm_shade_panel(PmShade *s)
{
    if (!s->open)
        return;
    unsigned int el = shade_ms() - s->t0;
    int oy = 0;
    if (el < 160)
        oy = -(int)((160 - el) * PM_H / 160);

    int x = 56, w = 368;
    char b[96], space[24];

    pm_gfx_rect(x, oy, w, PM_H, SH_PANEL);
    pm_gfx_rect(x, oy, 1, PM_H, SH_ACCENT);
    pm_gfx_rect(x + w - 1, oy, 1, PM_H, SH_ACCENT);
    pm_gfx_rect(x, oy + PM_H - 1, w, 1, SH_ACCENT);
    pm_gfx_rect(x, oy, w, 22, SH_PANEL2);
    pm_gfx_text(x + 10, oy + 7, pm_t("ПАНЕЛЬ УПРАВЛЕНИЯ", "CONTROL PANEL"), SH_ACCENT);
    pm_gfx_text_right(x + w - 10, oy + 7, pm_t("L - ЗАКРЫТЬ", "L - CLOSE"), SH_DIM);

    int ry = 38;
    if (s->sel == 0)
        pm_gfx_rect(x + 6, oy + ry - 4, w - 12, 32, SH_PANEL2);
    pm_gfx_text(x + 14, oy + ry, pm_t("ЯРКОСТЬ", "BRIGHTNESS"), s->sel == 0 ? SH_TEXT : SH_DIM);
    snprintf(b, sizeof(b), "%d%%", s->bright);
    pm_gfx_text_right(x + w - 14, oy + ry, b, SH_ACCENT);
    draw_bar(x + 14, oy + ry + 14, w - 28, 8, (s->bright - 20) * 100 / 80);

    ry = 82;
    if (s->sel == 1)
        pm_gfx_rect(x + 6, oy + ry - 4, w - 12, 32, SH_PANEL2);
    pm_gfx_text(x + 14, oy + ry, pm_t("ГРОМКОСТЬ", "VOLUME"), s->sel == 1 ? SH_TEXT : SH_DIM);
    snprintf(b, sizeof(b), "%d/30", s->vol);
    pm_gfx_text_right(x + w - 14, oy + ry, b, SH_ACCENT);
    draw_bar(x + 14, oy + ry + 14, w - 28, 8, s->vol * 100 / 30);

    int sy = 128;
    if (s->charging)
        snprintf(b, sizeof(b), pm_t("БАТАРЕЯ: %d%% (ЗАРЯДКА)", "BATTERY: %d%% (CHARGING)"), s->bat);
    else
        snprintf(b, sizeof(b), pm_t("БАТАРЕЯ: %d%%", "BATTERY: %d%%"), s->bat);
    pm_gfx_text(x + 14, oy + sy, b, (s->bat < 15 && !s->charging) ? SH_WARN : SH_TEXT);

    {
        const char *ws;
        int wc;
        if (s->wifi == PM_WIFI_CONNECTED) {
            ws = pm_t("WI-FI: ПОДКЛЮЧЁН", "WI-FI: CONNECTED");
            wc = SH_GOOD;
        } else if (s->wifi == PM_WIFI_CHECKING) {
            ws = pm_t("WI-FI: ПРОВЕРКА...", "WI-FI: CHECKING...");
            wc = SH_DIM;
        } else if (s->wifi == PM_WIFI_OFF) {
            ws = pm_t("WI-FI: ВЫКЛЮЧЕН", "WI-FI: OFF");
            wc = SH_DIM;
        } else {
            ws = pm_t("WI-FI: НЕ ПОДКЛЮЧЁН", "WI-FI: NOT CONNECTED");
            wc = SH_WARN;
        }
        pm_gfx_text(x + 14, oy + sy + 18, ws, wc);
    }

    if (s->mb_ok) {
        format_mb(space, sizeof(space), s->mb);
        snprintf(b, sizeof(b), "%s: %s", pm_t("КАРТА ПАМЯТИ", "MEMORY CARD"), space);
    } else {
        snprintf(b, sizeof(b), "%s: %s", pm_t("КАРТА ПАМЯТИ", "MEMORY CARD"), pm_t("НЕТ", "NONE"));
    }
    pm_gfx_text(x + 14, oy + sy + 36, b, SH_TEXT);

    int ny = sy + 56;
    pm_gfx_text(x + 14, oy + ny, pm_t("УВЕДОМЛЕНИЯ", "NOTIFICATIONS"), SH_ACCENT);
    for (int i = 0; i < s->nnotices && i < 4; i++)
        pm_gfx_text(x + 14, oy + ny + 15 + i * 15, s->notices[i], s->none ? SH_DIM : SH_TEXT);

    pm_gfx_text(x + 14, oy + PM_H - 12, pm_t("ВВЕРХ/ВНИЗ - ВЫБОР  ВЛЕВО/ВПРАВО - ИЗМЕНИТЬ",
                                             "UP/DOWN - SELECT  LEFT/RIGHT - CHANGE"), SH_DIM);
}

void pm_shade_frame(PmShade *s)
{
    if (!s->open)
        return;
    pm_gfx_begin(SH_BG);
    pm_shade_panel(s);
    pm_gfx_end();
}

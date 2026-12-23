/* On-screen keyboard for file names: 8x6 grid, Latin letters, digits and
 * a few symbols. SELECT switches upper/lower case. */
#include <string.h>
#include <pspctrl.h>
#include "pspmin.h"

#define TXT_COLS 8
#define TXT_ROWS 6
#define TXT_N    48

static const char TXT_KEYS[TXT_N + 1] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._- ()[]/@:+";

static int is_alpha(char c)
{
    return c >= 'A' && c <= 'Z';
}

int pm_text_input(const char *title, char *buf, int max_len)
{
    int len = (int)strlen(buf);
    if (len > max_len)
        len = max_len;
    int cx = 0, cy = 0, shift = 0;
    int result = 0;

    for (;;) {
        PmInput in;
        pm_input_poll(&in);

        if (in.pressed & PSP_CTRL_LEFT) cx = (cx + TXT_COLS - 1) % TXT_COLS;
        if (in.pressed & PSP_CTRL_RIGHT) cx = (cx + 1) % TXT_COLS;
        if (in.pressed & PSP_CTRL_UP) cy = (cy + TXT_ROWS - 1) % TXT_ROWS;
        if (in.pressed & PSP_CTRL_DOWN) cy = (cy + 1) % TXT_ROWS;
        if (in.pressed & PSP_CTRL_SELECT) shift = !shift;
        if (in.pressed & PSP_CTRL_SQUARE) {
            if (len > 0)
                len--;
            buf[len] = 0;
        }
        if (in.pressed & PSP_CTRL_CROSS) {
            int idx = cy * TXT_COLS + cx;
            if (idx < TXT_N && len < max_len) {
                char c = TXT_KEYS[idx];
                if (shift && is_alpha(c))
                    c = (char)(c + 32);
                buf[len++] = c;
                buf[len] = 0;
            }
        }
        if (in.pressed & PSP_CTRL_START) {
            result = 1;
            break;
        }
        if (in.pressed & PSP_CTRL_CIRCLE) {
            result = 0;
            break;
        }

        pm_gfx_begin(PM_COLOR(14, 17, 22));
        pm_gfx_text(12, 12, title, PM_COLOR(0, 176, 255));
        pm_gfx_panel(12, 32, PM_W - 24, 26, PM_COLOR(24, 30, 39), PM_COLOR(34, 44, 57));
        pm_gfx_text(20, 41, buf, PM_COLOR(232, 238, 244));
        int x0 = 60, y0 = 72, cw = 44, ch = 26;
        for (int i = 0; i < TXT_N; i++) {
            int col = i % TXT_COLS, row = i / TXT_COLS;
            int x = x0 + col * cw, y = y0 + row * ch;
            int sel = (col == cx && row == cy);
            if (sel)
                pm_gfx_rect(x - 2, y - 3, cw - 4, ch - 4, PM_COLOR(34, 44, 57));
            char c = TXT_KEYS[i];
            if (shift && is_alpha(c))
                c = (char)(c + 32);
            char s[2] = { c, 0 };
            pm_gfx_text(x + (cw - 4 - pm_gfx_text_width(s)) / 2, y, s,
                        sel ? PM_COLOR(232, 238, 244) : PM_COLOR(150, 164, 180));
        }
        pm_gfx_text(12, PM_H - 18,
                    pm_t("X - ВВОД  КВАДРАТ - СТЕРЕТЬ  SELECT - РЕГИСТР  START - ГОТОВО  O - ОТМЕНА",
                         "X - TYPE  SQUARE - ERASE  SELECT - CASE  START - DONE  O - CANCEL"),
                    PM_COLOR(120, 132, 146));
        pm_gfx_end();
    }
    return result;
}

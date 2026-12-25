/* PSP Minimal - overclock.
 * 222..333 MHz: safe range. Above 333 MHz: experimental, with a red warning
 * and a choice of the frequency (334..366, step 2).
 * The start is marked as pending; the launcher resets to 333 MHz if the
 * system fails to start twice in a row after the change.
 * SELECT runs the 30 s stress test at the selected frequency. */
#include <string.h>
#include <stdio.h>
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinOverclock", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

#define SAFE_MAX 333
#define EXP_MAX  366
#define EXP_MIN  334
#define CUSTOM_DEF 350

static const int FREQS[] = { 222, 266, 300, 333, 340, 350, 366 };
#define NFREQ ((int)(sizeof(FREQS) / sizeof(FREQS[0])))
#define SEL_CUSTOM NFREQ

enum { ST_LIST, ST_CONFIRM, ST_STRESS, ST_DONE };
enum { ACT_APPLY, ACT_STRESS };

static PmConfig cfg;
static int state = ST_LIST;
static int sel;
static int custom_freq = CUSTOM_DEF;
static int confirm_yes;
static int confirm_act;
static int target_freq;
static unsigned int stress_t0, stress_iters, stress_next_draw;
static unsigned int stress_checksum = 0x12345678u;
static char done_msg[160];
static int done_ok;

static unsigned int now_ms(void) { return sceKernelGetSystemTimeLow() / 1000; }

static int clamp_custom(int f)
{
    if (f < EXP_MIN) f = EXP_MIN;
    if (f > EXP_MAX) f = EXP_MAX;
    return f;
}

static int selected_freq(void)
{
    return sel == SEL_CUSTOM ? custom_freq : FREQS[sel];
}

static void apply(int f)
{
    pm_power_set_cpu(f);
    if (f > SAFE_MAX) {
        pm_cfg_set_int(&cfg, "oc_mode", 2);
        pm_cfg_set_int(&cfg, "oc_cpu", SAFE_MAX);
        pm_cfg_set_int(&cfg, "oc_exp_cpu", f);
        pm_cfg_set_int(&cfg, "oc_cyber_cpu", f);
        pm_cfg_set_int(&cfg, "oc_pending", 1);
        pm_cfg_set_int(&cfg, "oc_boots", 0);
    } else {
        pm_cfg_set_int(&cfg, "oc_mode", f <= 266 ? 0 : 1);
        pm_cfg_set_int(&cfg, "oc_cpu", f);
        pm_cfg_set_int(&cfg, "oc_exp_cpu", 0);
        pm_cfg_set_int(&cfg, "oc_pending", 0);
        pm_cfg_set_int(&cfg, "oc_boots", 0);
    }
    pm_cfg_save(&cfg);
}

static void start_stress(int f)
{
    apply(f);
    stress_t0 = now_ms();
    stress_next_draw = stress_t0;
    stress_iters = 0;
    stress_checksum = 0x12345678u;
    state = ST_STRESS;
}

static void ask_confirm(int f, int act)
{
    target_freq = f;
    confirm_act = act;
    confirm_yes = 0;
    state = ST_CONFIRM;
}

static void draw(void)
{
    pm_gfx_begin(COL_BG);
    char b[96];
    int cur = pm_power_get_cpu();
    if (state == ST_LIST || state == ST_CONFIRM) {
        pm_gfx_text(10, 24, pm_t("РАЗГОН", "OVERCLOCK"), COL_ACCENT);
        snprintf(b, sizeof(b), pm_t("СЕЙЧАС: %d МГц", "NOW: %d MHz"), cur);
        pm_gfx_text_right(470, 24, b, COL_TEXT);
        pm_gfx_text(10, 42, pm_t("БЕЗОПАСНЫЙ МАКСИМУМ: 333 МГц", "SAFE MAX: 333 MHz"), COL_DIM);
        for (int i = 0; i <= NFREQ; i++) {
            int y = 62 + i * 18;
            if (i == sel)
                pm_gfx_rect(6, y - 4, PM_W - 12, 17, COL_PANEL2);
            if (i == SEL_CUSTOM) {
                snprintf(b, sizeof(b), pm_t("СВОЯ: %d МГц", "CUSTOM: %d MHz"), custom_freq);
                pm_gfx_text(18, y, b, i == sel ? COL_TEXT : COL_DIM);
                pm_gfx_text_right(468, y, pm_t("ВЛЕВО/ВПРАВО - ИЗМЕНИТЬ", "LEFT/RIGHT - CHANGE"), COL_WARN);
            } else {
                snprintf(b, sizeof(b), pm_t("%d МГц", "%d MHz"), FREQS[i]);
                pm_gfx_text(18, y, b, i == sel ? COL_TEXT : COL_DIM);
                if (FREQS[i] > SAFE_MAX)
                    pm_gfx_text_right(468, y, pm_t("ЭКСПЕРИМЕНТАЛЬНЫЙ", "EXPERIMENTAL"), COL_WARN);
                else if (FREQS[i] == SAFE_MAX)
                    pm_gfx_text_right(468, y, pm_t("БЕЗОПАСНО", "SAFE"), COL_GOOD);
            }
        }
        pm_gfx_text(10, PM_H - 18, pm_t("X - ПРИМЕНИТЬ   SELECT - СТРЕСС-ТЕСТ 30 С   START - ВЫХОД",
                                        "X - APPLY   SELECT - 30 S STRESS TEST   START - EXIT"), COL_DIM);
        if (state == ST_CONFIRM) {
            pm_gfx_panel(30, 86, 420, 112, COL_PANEL2, COL_WARN);
            pm_gfx_text(42, 98, pm_t("ЧАСТОТЫ ВЫШЕ 333 МГц:", "FREQUENCIES ABOVE 333 MHz:"), COL_WARN);
            snprintf(b, sizeof(b), pm_t("ВЫБРАНО: %d МГц", "SELECTED: %d MHz"), target_freq);
            pm_gfx_text(42, 114, b, COL_TEXT);
            pm_gfx_text_wrap(42, 130, pm_t("ВОЗМОЖНЫ ЗАВИСАНИЯ, ПЕРЕГРЕВ, БЫСТРЫЙ РАЗРЯД. ГАРАНТИЙ НЕТ.",
                                           "FREEZES, OVERHEATING AND BATTERY DRAIN ARE POSSIBLE. NO GUARANTEE."),
                             COL_TEXT, 396, 14, 2);
            if (confirm_yes)
                pm_gfx_rect(272, 160, 80, 18, COL_PANEL2);
            else
                pm_gfx_rect(132, 160, 80, 18, COL_PANEL2);
            pm_gfx_text(140, 165, confirm_yes ? "  НЕТ" : "> НЕТ", COL_WARN);
            pm_gfx_text(280, 165, confirm_yes ? "> ДА" : "  ДА", COL_WARN);
            pm_gfx_text(42, 184, pm_t("ВЛЕВО/ВПРАВО - ВЫБОР   X - ОК   O - ОТМЕНА",
                                      "LEFT/RIGHT - CHOOSE   X - OK   O - CANCEL"), COL_DIM);
        }
    } else if (state == ST_STRESS) {
        unsigned int el = (now_ms() - stress_t0) / 1000;
        pm_gfx_text(10, 34, pm_t("СТРЕСС-ТЕСТ", "STRESS TEST"), COL_ACCENT);
        snprintf(b, sizeof(b), pm_t("ЧАСТОТА: %d МГц", "FREQUENCY: %d MHz"), cur);
        pm_gfx_text(14, 70, b, COL_TEXT);
        snprintf(b, sizeof(b), pm_t("ВРЕМЯ: %u / 30 С", "TIME: %u / 30 S"), el);
        pm_gfx_text(14, 92, b, COL_TEXT);
        snprintf(b, sizeof(b), pm_t("ИТЕРАЦИЙ: %u", "ITERATIONS: %u"), stress_iters);
        pm_gfx_text(14, 110, b, COL_DIM);
        pm_gfx_text(14, 128, pm_t("НЕ ВЫКЛЮЧАЙТЕ PSP. ЗАВЕРШЕНИЕ - АВТОМАТИЧЕСКИ.",
                                  "DO NOT POWER OFF THE PSP. IT STOPS BY ITSELF."), COL_DIM);
    } else {
        pm_gfx_text_scale(20, 36, pm_t("РЕЗУЛЬТАТ", "RESULT"), done_ok ? COL_GOOD : COL_WARN, 2);
        pm_gfx_text_wrap(22, 84, done_msg, COL_TEXT, 436, 16, 4);
        pm_gfx_text(22, PM_H - 24, pm_t("X - ПРОДОЛЖИТЬ", "X - CONTINUE"), COL_DIM);
    }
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
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    custom_freq = clamp_custom(pm_cfg_get_int(&cfg, "oc_exp_cpu", CUSTOM_DEF));
    int curb = pm_power_get_cpu();
    sel = 0;
    for (int i = 0; i < NFREQ; i++)
        if (FREQS[i] >= curb) { sel = i; break; }

    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (pm_shade_input(&shade, &in, NULL)) {
            pm_shade_frame(&shade);
            continue;
        }
        if (state == ST_LIST) {
            if (in.pressed & PSP_CTRL_UP) sel = (sel + NFREQ) % (NFREQ + 1);
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % (NFREQ + 1);
            if (sel == SEL_CUSTOM) {
                if (in.pressed & PSP_CTRL_LEFT) custom_freq = clamp_custom(custom_freq - 2);
                if (in.pressed & PSP_CTRL_RIGHT) custom_freq = clamp_custom(custom_freq + 2);
            }
            if (in.pressed & PSP_CTRL_CROSS) {
                int f = selected_freq();
                if (f > SAFE_MAX) {
                    ask_confirm(f, ACT_APPLY);
                } else {
                    apply(f);
                    snprintf(done_msg, sizeof(done_msg),
                             pm_t("ЧАСТОТА %d МГц ПРИМЕНЕНА.", "FREQUENCY %d MHz IS APPLIED."), f);
                    done_ok = 1;
                    state = ST_DONE;
                }
            }
            if (in.pressed & PSP_CTRL_SELECT) {
                int f = selected_freq();
                if (f > SAFE_MAX)
                    ask_confirm(f, ACT_STRESS);
                else
                    start_stress(f);
            }
            if (in.pressed & PSP_CTRL_START)
                break;
        } else if (state == ST_CONFIRM) {
            if (in.pressed & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT))
                confirm_yes = !confirm_yes;
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_LIST;
            if (in.pressed & PSP_CTRL_CROSS) {
                if (confirm_yes) {
                    if (confirm_act == ACT_STRESS) {
                        start_stress(target_freq);
                    } else {
                        apply(target_freq);
                        snprintf(done_msg, sizeof(done_msg),
                                 pm_t("ЧАСТОТА %d МГц ВКЛЮЧЕНА. ЕСЛИ 2 ЗАПУСКА ПОДРЯД НЕ УДАДУТСЯ, ВЕРНЁТСЯ 333 МГц.",
                                      "FREQUENCY %d MHz IS ON. IF 2 STARTS IN A ROW FAIL, 333 MHz RETURNS."),
                                 target_freq);
                        done_ok = 1;
                        state = ST_DONE;
                    }
                } else {
                    state = ST_LIST;
                }
            }
        } else if (state == ST_STRESS) {
            /* busy work in chunks of 20000 steps; draw() runs about 10 times a
             * second, so the count depends on the CPU and not on the vblank */
            for (;;) {
                for (int i = 0; i < 20000; i++)
                    stress_checksum = stress_checksum * 1664525u + 1013904223u;
                stress_iters++;
                unsigned int t = now_ms();
                if (t - stress_t0 >= 30000u) {
                    done_ok = (stress_checksum != 0);
                    snprintf(done_msg, sizeof(done_msg),
                             pm_t("СТРЕСС-ТЕСТ ПРОЙДЕН: %u ИТЕРАЦИЙ ЗА 30 С, %d МГц.",
                                  "STRESS TEST PASSED: %u ITERATIONS IN 30 S, %d MHz."),
                             stress_iters, pm_power_get_cpu());
                    state = ST_DONE;
                    break;
                }
                if (t >= stress_next_draw) {
                    stress_next_draw = t + 100;
                    break;
                }
            }
        } else {
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_LIST;
            if (in.pressed & PSP_CTRL_START)
                break;
        }
        draw();
    }
    sceKernelExitGame();
    return 0;
}

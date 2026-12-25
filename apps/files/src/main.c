/* PSP Minimal - file manager: browse the memory stick, copy to /BACKUP/FILES,
 * rename, delete (with a question), unpack ZIP. */
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include "pspmin.h"

PSP_MODULE_INFO("PSPMinFiles", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

#define MAX_ENT 128
#define LOG_PATH PM_ROOT "/files.log"

enum { ST_LIST, ST_ACT, ST_MSG, ST_CONFIRM };

typedef struct {
    char name[64];
    int is_dir;
    long size;
} Entry;

static Entry ent[MAX_ENT];
static int nent;
static int dir_err;   /* 0 or the error code of the last sceIoDopen */
static int sel, top;
static char cur[256] = "ms0:/";
static char message[160];
static int msg_color;
static int state = ST_LIST;
static int sel_act;
static int has_unzip;
static char op_path[256];
static int op_unzip;

/* Startup trace: one line per step in ms0:/PSPMINIMAL/files.log. The file is
 * opened and closed on every line, so the last line stays on the card even if
 * the PSP reboots right after it. */
static void log_msg(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line) - 2, fmt, ap);   /* room for "\n" and NUL */
    va_end(ap);
    int n = (int)strlen(line);
    line[n++] = '\n';
    line[n] = 0;
    SceUID fd = sceIoOpen(LOG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd < 0)
        return;
    sceIoWrite(fd, line, n);
    sceIoClose(fd);
}

static void log_reset(void)
{
    pm_mkdir(PM_ROOT);
    SceUID fd = sceIoOpen(LOG_PATH, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0)
        return;
    const char *s = "files: start\n";
    sceIoWrite(fd, s, (int)strlen(s));
    sceIoClose(fd);
}

static void show_msg(const char *m, int color)
{
    strncpy(message, m, sizeof(message) - 1);
    message[sizeof(message) - 1] = 0;
    msg_color = color;
    state = ST_MSG;
}

static void join_path(const char *dir, const char *name, char *out, int out_size)
{
    if (!strcmp(dir, "ms0:/"))
        snprintf(out, out_size, "ms0:/%s", name);
    else
        snprintf(out, out_size, "%s/%s", dir, name);
}

static void load_dir(const char *path)
{
    log_msg("dir: open \"%s\"", path);
    nent = 0;
    sel = 0;
    top = 0;
    SceUID d = sceIoDopen(path);
    if (d < 0) {
        dir_err = (int)d;
        log_msg("dir: dopen failed (%d)", (int)d);
        return;
    }
    dir_err = 0;
    log_msg("dir: dopen ok");
    SceIoDirent de;
    while (nent < MAX_ENT && sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        Entry *e = &ent[nent++];
        strncpy(e->name, de.d_name, sizeof(e->name) - 1);
        e->name[sizeof(e->name) - 1] = 0;
        e->is_dir = (de.d_stat.st_attr & FIO_SO_IFDIR) ? 1 : 0;
        e->size = (long)de.d_stat.st_size;
        log_msg("dir: entry %d \"%s\"%s", nent, e->name, e->is_dir ? "/" : "");
    }
    log_msg("dir: list done, %d entries", nent);
    sceIoDclose(d);
    log_msg("dir: closed");
    /* folders first, same order inside each group (no lseek on a folder) */
    int out = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nent; i++) {
            if ((ent[i].is_dir != 0) != (pass == 0))
                continue;
            if (out != i) {
                Entry t = ent[i];
                for (int j = i; j > out; j--)
                    ent[j] = ent[j - 1];
                ent[out] = t;
            }
            out++;
        }
    }
    log_msg("dir: sorted, ready");
}

static int act_total(void)
{
    return has_unzip ? 5 : 4;
}

static const char *act_ru(int i)
{
    if (has_unzip) {
        static const char *ru5[] = { "РАСПАКОВАТЬ ZIP", "КОПИРОВАТЬ В /BACKUP/FILES", "ПЕРЕИМЕНОВАТЬ", "УДАЛИТЬ", "ОТМЕНА" };
        return ru5[i];
    }
    static const char *ru4[] = { "КОПИРОВАТЬ В /BACKUP/FILES", "ПЕРЕИМЕНОВАТЬ", "УДАЛИТЬ", "ОТМЕНА" };
    return ru4[i];
}

static const char *act_en(int i)
{
    if (has_unzip) {
        static const char *en5[] = { "UNZIP ZIP", "COPY TO /BACKUP/FILES", "RENAME", "DELETE", "CANCEL" };
        return en5[i];
    }
    static const char *en4[] = { "COPY TO /BACKUP/FILES", "RENAME", "DELETE", "CANCEL" };
    return en4[i];
}

static void draw(void)
{
    static int frames;
    static int last_state = -1, last_nent = -1;
    int trace = (frames < 3 || state != last_state || nent != last_nent);
    if (trace)
        log_msg("draw: begin frame %d state=%d entries=%d", frames + 1, state, nent);
    last_state = state;
    last_nent = nent;
    pm_gfx_begin(COL_BG);
    if (state == ST_LIST) {
        pm_gfx_text(10, 12, cur, COL_ACCENT);
        pm_gfx_text_right(470, 12, pm_t("X - ОТКРЫТЬ/ДЕЙСТВИЯ   O - НАЗАД", "X - OPEN/ACTIONS   O - BACK"), COL_DIM);
        if (sel < top) top = sel;
        if (sel > top + 10) top = sel - 10;
        for (int i = top; i < nent && i < top + 11; i++) {
            int y = 40 + (i - top) * 19;
            if (i == sel)
                pm_gfx_rect(6, y - 4, PM_W - 12, 18, COL_PANEL2);
            pm_gfx_text(12, y, ent[i].is_dir ? "DIR" : "   ", ent[i].is_dir ? COL_ACCENT : COL_DIM);
            pm_gfx_text(52, y, ent[i].name, i == sel ? COL_TEXT : COL_DIM);
            if (!ent[i].is_dir) {
                char sz[24];
                snprintf(sz, sizeof(sz), "%ld KB", (ent[i].size + 1023) / 1024);
                pm_gfx_text_right(468, y, sz, COL_DIM);
            }
        }
        if (!nent)
            pm_gfx_text(12, 50, pm_t("Папка пуста", "Empty folder"), COL_DIM);
        pm_gfx_text(10, PM_H - 18, pm_t("START - ВЫХОД", "START - EXIT"), COL_DIM);
    } else if (state == ST_ACT) {
        pm_gfx_panel(60, 70, 360, 140, COL_PANEL2, COL_ACCENT);
        pm_gfx_text(72, 82, pm_t("ДЕЙСТВИЕ", "ACTION"), COL_ACCENT);
        for (int i = 0; i < act_total(); i++) {
            int y = 106 + i * 20;
            if (i == sel_act)
                pm_gfx_rect(64, y - 4, 352, 19, COL_PANEL2);
            pm_gfx_text(76, y, pm_t(act_ru(i), act_en(i)), i == sel_act ? COL_TEXT : COL_DIM);
        }
    } else if (state == ST_CONFIRM) {
        pm_gfx_panel(40, 96, 400, 80, COL_PANEL2, COL_WARN);
        pm_gfx_text(56, 112, pm_t("УДАЛИТЬ БЕЗ ВОЗВРАТА?", "DELETE WITHOUT UNDO?"), COL_TEXT);
        pm_gfx_text(56, 132, pm_basename(op_path), COL_DIM);
        pm_gfx_text(150, 152, pm_t("НЕТ", "NO"), COL_GOOD);
        pm_gfx_text(300, 152, pm_t("ДА", "YES"), COL_WARN);
        pm_gfx_text(56, 164, pm_t("ВЛЕВО/ВПРАВО - ВЫБОР   X - ОК   O - ОТМЕНА", "LEFT/RIGHT - CHOOSE   X - OK   O - CANCEL"), COL_DIM);
    } else {
        pm_gfx_panel(20, 84, 440, 104, COL_PANEL2, msg_color);
        char tmp[160];
        strncpy(tmp, message, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = 0;
        int len = (int)strlen(tmp);
        for (int i = 0; i < 3 && i * 48 < len; i++) {
            char l[50];
            strncpy(l, tmp + i * 48, 48);
            l[48] = 0;
            pm_gfx_text(32, 100 + i * 18, l, COL_TEXT);
        }
        pm_gfx_text(32, 168, pm_t("X - ЗАКРЫТЬ", "X - CLOSE"), COL_DIM);
    }
    pm_gfx_end();
    if (trace)
        log_msg("draw: end frame %d", frames + 1);
    frames++;
}

static int confirm_yes;

static void do_action(int a)
{
    const char *name = pm_basename(op_path);
    (void)name;
    if (has_unzip && a == 0) {
        int r = pm_zip_extract_all(op_path, cur, 0);
        show_msg(r >= 0 ? pm_t("ZIP распакован в текущую папку.", "ZIP unpacked into the current folder.")
                        : pm_t("Ошибка распаковки: проверьте место на карте.", "Unpack error: check free space."),
                r >= 0 ? COL_GOOD : COL_WARN);
        load_dir(cur);
        return;
    }
    int base = has_unzip ? 1 : 0;
    if (a == base) {   /* copy to /BACKUP/FILES */
        char dst[256], parent[256];
        pm_mkdirs("ms0:/BACKUP");
        pm_mkdirs("ms0:/BACKUP/FILES");
        snprintf(dst, sizeof(dst), "ms0:/BACKUP/FILES/%s", pm_basename(op_path));
        if (pm_exists(dst)) {
            if (pm_is_dir(dst))
                pm_remove_tree(dst);
            else
                pm_remove(dst);
        }
        snprintf(parent, sizeof(parent), "%s", op_path);
        char *sl = strrchr(parent, '/');
        if (sl)
            *sl = 0;
        int r = pm_copy_tree(op_path, dst);
        show_msg(r == 0 ? pm_t("Скопировано в /BACKUP/FILES.", "Copied to /BACKUP/FILES.")
                        : pm_t("Ошибка копирования: проверьте место на карте.", "Copy error: check free space."),
                r == 0 ? COL_GOOD : COL_WARN);
        load_dir(cur);
    } else if (a == base + 1) {   /* rename */
        char nb[64];
        strncpy(nb, pm_basename(op_path), sizeof(nb) - 1);
        nb[sizeof(nb) - 1] = 0;
        if (pm_text_input(pm_t("НОВОЕ ИМЯ", "NEW NAME"), nb, 60) && nb[0]) {
            char dst[256], parent[256];
            strncpy(parent, op_path, sizeof(parent) - 1);
            parent[sizeof(parent) - 1] = 0;
            char *sl = strrchr(parent, '/');
            if (sl) {
                *sl = 0;
                if (!strcmp(parent, "ms0:"))
                    strcpy(parent, "ms0:/");
                join_path(parent, nb, dst, sizeof(dst));
                if (!strcmp(dst, op_path)) {
                    state = ST_LIST;
                } else if (pm_exists(dst)) {
                    show_msg(pm_t("Такое имя уже есть.", "The name already exists."), COL_WARN);
                } else {
                    int r = pm_rename(op_path, dst);
                    show_msg(r == 0 ? pm_t("Переименовано.", "Renamed.") : pm_t("Ошибка переименования.", "Rename failed."),
                            r == 0 ? COL_GOOD : COL_WARN);
                    load_dir(cur);
                }
            }
        } else {
            state = ST_LIST;
        }
    } else if (a == base + 2) {   /* delete */
        confirm_yes = 0;
        state = ST_CONFIRM;
    } else {
        state = ST_LIST;
    }
}

static void open_actions(void)
{
    if (sel < 0 || sel >= nent)
        return;
    join_path(cur, ent[sel].name, op_path, sizeof(op_path));
    has_unzip = (!ent[sel].is_dir && !strcasecmp(pm_ext(op_path), "zip")) ? 1 : 0;
    sel_act = 0;
    state = ST_ACT;
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    log_reset();
    log_msg("main: log ready");
    pm_gfx_init();
    pm_gfx_apply_saved_dim();
    log_msg("main: gfx init ok");
    pm_input_init();
    PmShade shade;
    pm_shade_init(&shade);
    log_msg("main: input init ok");
    PmConfig cfg;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    int cfg_ok = pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    log_msg("main: config load=%d lang=%s", cfg_ok, lang);
    int mk = pm_mkdir(PM_ISO_DIR);
    log_msg("main: mkdir ISO -> %d", mk);
    load_dir(cur);
    log_msg("main: first load_dir ok");
    if (dir_err) {
        char em[64];
        snprintf(em, sizeof(em), pm_t("ОШИБКА ОТКРЫТИЯ ПАПКИ: %d", "FOLDER OPEN ERROR: %d"), dir_err);
        show_msg(em, COL_WARN);
    }

    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (pm_shade_input(&shade, &in, NULL)) {
            pm_shade_frame(&shade);
            continue;
        }
        if (state == ST_MSG) {
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_LIST;
        } else if (state == ST_ACT) {
            int n = act_total();
            if (in.pressed & PSP_CTRL_UP) sel_act = (sel_act + n - 1) % n;
            if (in.pressed & PSP_CTRL_DOWN) sel_act = (sel_act + 1) % n;
            if (in.pressed & PSP_CTRL_CROSS) {
                int a = sel_act;
                state = ST_LIST;
                do_action(a);
            }
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_LIST;
        } else if (state == ST_CONFIRM) {
            if (in.pressed & (PSP_CTRL_LEFT | PSP_CTRL_RIGHT))
                confirm_yes = !confirm_yes;
            if (in.pressed & PSP_CTRL_CROSS) {
                if (confirm_yes) {
                    int r = pm_remove_tree(op_path);
                    show_msg(r == 0 ? pm_t("Удалено.", "Deleted.") : pm_t("Не удалось удалить.", "Delete failed."),
                            r == 0 ? COL_GOOD : COL_WARN);
                    if (!strcmp(cur, op_path))
                        strcpy(cur, "ms0:/");
                    load_dir(cur);
                } else {
                    state = ST_LIST;
                }
            }
            if (in.pressed & PSP_CTRL_CIRCLE)
                state = ST_LIST;
        } else { /* ST_LIST */
            if (in.pressed & PSP_CTRL_UP) sel = (sel + nent - 1) % (nent ? nent : 1);
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % (nent ? nent : 1);
            if (in.pressed & PSP_CTRL_CROSS) {
                if (nent > 0) {
                    if (ent[sel].is_dir) {
                        char nxt[256];
                        join_path(cur, ent[sel].name, nxt, sizeof(nxt));
                        if (strlen(nxt) < sizeof(cur) && pm_is_dir(nxt)) {
                            strcpy(cur, nxt);
                            load_dir(cur);
                        }
                    } else {
                        open_actions();
                    }
                }
            }
            if (in.pressed & PSP_CTRL_CIRCLE) {
                char *sl = strrchr(cur, '/');
                if (sl && strcmp(cur, "ms0:/")) {
                    *sl = 0;
                    if (!strcmp(cur, "ms0:"))
                        strcpy(cur, "ms0:/");
                    load_dir(cur);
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
    log_msg("main: exit");
    sceKernelExitGame();
    return 0;
}

/* /SEPLUGINS/PLUGINS.TXT: one plugin per line, "runlevel, path, on|off".
 * The file is kept line for line; only the last field of a toggled line changes. */
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include "pspmin.h"

#define P_LINES 96
#define P_LINE  192

static char lines[P_LINES][P_LINE];
static int  nlines;
static PmPlugin plugins[PM_MAX_PLUGINS];
static int  pline[PM_MAX_PLUGINS];
static int  nplugins;
static int  dirty;

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r')
        s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        *--e = 0;
    return s;
}

static int is_on(const char *v)
{
    return !strcmp(v, "on") || !strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "enabled");
}

static void parse_line(int li)
{
    char tmp[P_LINE];
    char *part[3];
    char *save = 0, *p;
    int n = 0;
    if (nplugins >= PM_MAX_PLUGINS)
        return;
    strncpy(tmp, lines[li], P_LINE - 1);
    tmp[P_LINE - 1] = 0;
    p = trim(tmp);
    if (!*p || *p == '#' || *p == ';')
        return;
    for (p = strtok_r(p, ",", &save); p && n < 3; p = strtok_r(0, ",", &save))
        part[n++] = trim(p);
    if (n != 3)
        return;
    PmPlugin *pl = &plugins[nplugins];
    memset(pl, 0, sizeof(*pl));
    strncpy(pl->runlevel, part[0], sizeof(pl->runlevel) - 1);
    strncpy(pl->name, pm_basename(part[1]), sizeof(pl->name) - 1);
    pl->on = is_on(part[2]);
    pline[nplugins] = li;
    nplugins++;
}

int pm_plugins_load(void)
{
    static char buf[P_LINES * P_LINE];
    nlines = 0;
    nplugins = 0;
    dirty = 0;
    SceUID fd = sceIoOpen(PM_PLUGINS_TXT, PSP_O_RDONLY, 0);
    if (fd < 0)
        return 0;
    int len = sceIoRead(fd, buf, sizeof(buf) - 1);
    sceIoClose(fd);
    if (len <= 0)
        return 0;
    buf[len] = 0;
    char *p = buf;
    while (*p && nlines < P_LINES) {
        char *nl = strchr(p, '\n');
        int l = nl ? (int)(nl - p) : (int)strlen(p);
        if (l > 0 && p[l - 1] == '\r')
            l--;
        if (l >= P_LINE)
            l = P_LINE - 1;
        memcpy(lines[nlines], p, l);
        lines[nlines][l] = 0;
        nlines++;
        if (!nl)
            break;
        p = nl + 1;
    }
    for (int i = 0; i < nlines; i++)
        parse_line(i);
    return nplugins;
}

const PmPlugin *pm_plugins_get(int index)
{
    if (index < 0 || index >= nplugins)
        return 0;
    return &plugins[index];
}

int pm_plugins_find(const char *name)
{
    for (int i = 0; i < nplugins; i++)
        if (!strcasecmp(plugins[i].name, name) || !strcmp(plugins[i].name, name))
            return i;
    return -1;
}

void pm_plugins_set(int index, int on)
{
    if (index < 0 || index >= nplugins)
        return;
    if (plugins[index].on == (on ? 1 : 0))
        return;
    plugins[index].on = on ? 1 : 0;
    dirty = 1;
}

int pm_plugins_save(void)
{
    if (!dirty)
        return 0;
    for (int i = 0; i < nplugins; i++) {
        char *line = lines[pline[i]];
        char *last = strrchr(line, ',');
        if (!last)
            continue;
        snprintf(last, P_LINE - (int)(last - line), ", %s", plugins[i].on ? "on" : "off");
    }
    SceUID fd = sceIoOpen(PM_PLUGINS_TXT, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0)
        return -1;
    for (int i = 0; i < nlines; i++) {
        sceIoWrite(fd, lines[i], (int)strlen(lines[i]));
        if (i < nlines - 1)
            sceIoWrite(fd, "\n", 1);
    }
    sceIoClose(fd);
    dirty = 0;
    return 0;
}

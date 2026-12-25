#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "pspmin.h"

void pm_cfg_init(PmConfig *c, const char *path)
{
    memset(c, 0, sizeof(*c));
    strncpy(c->path, path, sizeof(c->path) - 1);
}

int pm_cfg_load(PmConfig *c)
{
    c->data[0] = 0;
    c->len = 0;
    SceUID fd = sceIoOpen(c->path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    int n = sceIoRead(fd, c->data, PM_CFG_SIZE - 1);
    sceIoClose(fd);
    if (n < 0)
        n = 0;
    c->data[n] = 0;
    c->len = n;
    return 0;
}

int pm_cfg_save(const PmConfig *c)
{
    sceIoMkdir(PM_ROOT, 0777);
    SceUID fd = sceIoOpen(c->path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0)
        return -1;
    int n = sceIoWrite(fd, c->data, c->len);
    sceIoClose(fd);
    return n < 0 ? -1 : 0;
}

/* Value of "key=..." on its own line, or NULL. */
static const char *cfg_find(const PmConfig *c, const char *key)
{
    int klen = (int)strlen(key);
    const char *p = c->data;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            p++;
        if (*p == '#' || !*p) {
            while (*p && *p != '\n')
                p++;
            continue;
        }
        const char *line = p;
        while (*p && *p != '\n' && *p != '\r')
            p++;
        if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
            static char val[256];
            const char *v = line + klen + 1;
            int n = 0;
            while (v < p && *v == ' ')
                v++;
            while (v < p && n < (int)sizeof(val) - 1)
                val[n++] = *v++;
            while (n > 0 && (val[n - 1] == ' ' || val[n - 1] == '\t'))
                n--;
            val[n] = 0;
            return val;
        }
    }
    return NULL;
}

int pm_cfg_get_int(const PmConfig *c, const char *key, int def)
{
    const char *v = cfg_find(c, key);
    return v ? atoi(v) : def;
}

int pm_cfg_get_str(const PmConfig *c, const char *key, char *out, int out_size)
{
    const char *v = cfg_find(c, key);
    if (!v) {
        if (out_size > 0)
            out[0] = 0;
        return 0;
    }
    strncpy(out, v, out_size - 1);
    out[out_size - 1] = 0;
    return 1;
}

void pm_cfg_set(PmConfig *c, const char *key, const char *value)
{
    static char tmp[PM_CFG_SIZE];
    int klen = (int)strlen(key);
    int n = 0;
    int done = 0;
    const char *p = c->data;
    while (*p && n < PM_CFG_SIZE - 8) {
        const char *line = p;
        while (*p && *p != '\n')
            p++;
        int llen = (int)(p - line);
        const char *q = line;
        while (q < p && (*q == ' ' || *q == '\t'))
            q++;
        if (!done && (int)(p - q) > klen && strncmp(q, key, (size_t)klen) == 0 && q[klen] == '=') {
            int w = snprintf(tmp + n, (size_t)(PM_CFG_SIZE - n), "%s=%s\n", key, value);
            if (w > 0)
                n += w;
            if (n > PM_CFG_SIZE - 1)
                n = PM_CFG_SIZE - 1;
            done = 1;
        } else {
            if (n + llen + 2 >= PM_CFG_SIZE)
                break;
            memcpy(tmp + n, line, llen);
            n += llen;
            tmp[n++] = '\n';
        }
        if (*p == '\n')
            p++;
    }
    if (!done && n < PM_CFG_SIZE - 8) {
        int w = snprintf(tmp + n, (size_t)(PM_CFG_SIZE - n), "%s=%s\n", key, value);
        if (w > 0)
            n += w;
    }
    if (n > PM_CFG_SIZE - 1)
        n = PM_CFG_SIZE - 1;
    memcpy(c->data, tmp, n);
    c->data[n] = 0;
    c->len = n;
}

void pm_cfg_set_int(PmConfig *c, const char *key, int value)
{
    char b[24];
    snprintf(b, sizeof(b), "%d", value);
    pm_cfg_set(c, key, b);
}

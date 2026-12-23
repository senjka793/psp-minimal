/* Small JSON reader for the game catalog:
 * { "version": 1, "items": [ { "name": "...", "file": "...", "url": "...",
 *   "size": 123, "sha256": "...", "target": "iso" }, ... ] } */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "pspmin.h"

static PmCatalogEntry entries[PM_MAX_CATALOG];
static int nentries;

/* Finds "key" inside the object text and copies a string value. */
static int json_str(const char *obj, const char *key, char *out, int out_size)
{
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(obj, pat);
    if (!p)
        return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p != ':')
        return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p != '"')
        return 0;
    p++;
    int n = 0;
    while (*p && *p != '"' && n < out_size - 1) {
        if (*p == '\\' && p[1]) {
            p++;
            out[n++] = (*p == 'n') ? '\n' : *p;
            p++;
        } else {
            out[n++] = *p++;
        }
    }
    out[n] = 0;
    return 1;
}

static unsigned int json_num(const char *obj, const char *key)
{
    char pat[40];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(obj, pat);
    if (!p)
        return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p)
        return 0;
    return (unsigned int)strtoul(p + 1, 0, 10);
}

int pm_catalog_load(const char *json_path)
{
    static char buf[32 * 1024];
    nentries = 0;
    int n = pm_read_file(json_path, buf, sizeof(buf) - 1);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    const char *p = strstr(buf, "\"items\"");
    if (!p)
        return -1;
    p = strchr(p, '[');
    if (!p)
        return -1;
    p++;
    while (*p && nentries < PM_MAX_CATALOG) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')
            p++;
        if (*p != '{')
            break;
        /* find the end of this object (strings may contain braces) */
        const char *s = p;
        int depth = 0, instr = 0;
        for (; *p; p++) {
            if (instr) {
                if (*p == '\\' && p[1])
                    p++;
                else if (*p == '"')
                    instr = 0;
                continue;
            }
            if (*p == '"') instr = 1;
            else if (*p == '{') depth++;
            else if (*p == '}' && --depth == 0) { p++; break; }
        }
        int len = (int)(p - s);
        if (len <= 1 || len >= 2000)
            break;
        char obj[2000];
        memcpy(obj, s, len);
        obj[len] = 0;

        PmCatalogEntry *e = &entries[nentries];
        memset(e, 0, sizeof(*e));
        json_str(obj, "name", e->name, sizeof(e->name));
        json_str(obj, "file", e->file, sizeof(e->file));
        json_str(obj, "url", e->url, sizeof(e->url));
        json_str(obj, "sha256", e->sha256, sizeof(e->sha256));
        json_str(obj, "target", e->target, sizeof(e->target));
        e->size = json_num(obj, "size");
        if (!e->name[0] && e->file[0])
            strncpy(e->name, e->file, sizeof(e->name) - 1);
        if (!e->file[0])
            strncpy(e->file, pm_basename(e->url), sizeof(e->file) - 1);
        if (!e->target[0])
            strncpy(e->target, "iso", sizeof(e->target) - 1);
        if (e->name[0] && (e->url[0] || e->file[0]))
            nentries++;
    }
    return nentries;
}

const PmCatalogEntry *pm_catalog_get(int index)
{
    if (index < 0 || index >= nentries)
        return 0;
    return &entries[index];
}

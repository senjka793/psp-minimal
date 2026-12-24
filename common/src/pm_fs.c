#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <pspiofilemgr.h>
#include "pspmin.h"

void pm_log(const char *file, const char *fmt, ...)
{
    char line[256];
    char path[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line) - 2, fmt, ap);
    va_end(ap);
    int n = (int)strlen(line);
    line[n++] = '\n';
    line[n] = 0;
    snprintf(path, sizeof(path), PM_ROOT "/%s", file);
    pm_mkdir(PM_ROOT);
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd < 0)
        return;
    sceIoWrite(fd, line, n);
    sceIoClose(fd);
}

int pm_exists(const char *path)
{
    SceIoStat st;
    return sceIoGetstat(path, &st) >= 0;
}

int pm_is_dir(const char *path)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0)
        return 0;
    return (st.st_attr & FIO_SO_IFDIR) ? 1 : 0;
}

long pm_file_size(const char *path)
{
    SceIoStat st;
    if (sceIoGetstat(path, &st) < 0)
        return -1;
    return (long)st.st_size;
}

int pm_mkdir(const char *path)
{
    if (pm_is_dir(path))
        return 0;
    return sceIoMkdir(path, 0777);
}

int pm_read_file(const char *path, void *buf, int max)
{
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    int n = sceIoRead(fd, buf, max);
    sceIoClose(fd);
    return n;
}

int pm_write_file(const char *path, const void *buf, int len)
{
    SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (fd < 0)
        return -1;
    int n = sceIoWrite(fd, buf, len);
    sceIoClose(fd);
    return n == len ? 0 : -1;
}

int pm_copy_file(const char *src, const char *dst, void (*progress)(long done, long total))
{
    static char buf[64 * 1024];
    SceUID in = sceIoOpen(src, PSP_O_RDONLY, 0);
    if (in < 0)
        return -1;
    SceUID out = sceIoOpen(dst, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (out < 0) {
        sceIoClose(in);
        return -1;
    }
    long total = pm_file_size(src);
    long done = 0;
    int r = 0;
    for (;;) {
        int n = sceIoRead(in, buf, sizeof(buf));
        if (n < 0) {
            r = -1;
            break;
        }
        if (n == 0)
            break;
        if (sceIoWrite(out, buf, n) != n) {
            r = -1;
            break;
        }
        done += n;
        if (progress)
            progress(done, total);
    }
    sceIoClose(in);
    sceIoClose(out);
    return r;
}

int pm_remove(const char *path)
{
    return sceIoRemove(path);
}

int pm_rename(const char *from, const char *to)
{
    return sceIoRename(from, to);
}

/* Creates the folder and all missing parents: ms0:/A/B/C */
int pm_mkdirs(const char *path)
{
    char tmp[256];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp))
        return -1;
    memcpy(tmp, path, len + 1);
    for (size_t i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = 0;
            if (tmp[i - 1] != ':')
                pm_mkdir(tmp);
            tmp[i] = '/';
        }
    }
    return pm_mkdir(tmp);
}

/* Copies a file or a folder with all content (recursive). */
int pm_copy_tree(const char *src, const char *dst)
{
    if (!pm_is_dir(src)) {
        char parent[256];
        const char *slash = strrchr(dst, '/');
        if (slash && slash > dst) {
            size_t d = (size_t)(slash - dst);
            if (d < sizeof(parent)) {
                memcpy(parent, dst, d);
                parent[d] = 0;
                pm_mkdirs(parent);
            }
        }
        return pm_copy_file(src, dst, 0);
    }
    if (pm_mkdirs(dst) < 0 && !pm_is_dir(dst))
        return -1;
    SceUID d = sceIoDopen(src);
    if (d < 0)
        return -1;
    int r = 0;
    SceIoDirent de;
    while (sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        char s2[256], d2[256];
        if (snprintf(s2, sizeof(s2), "%s/%s", src, de.d_name) >= (int)sizeof(s2) ||
            snprintf(d2, sizeof(d2), "%s/%s", dst, de.d_name) >= (int)sizeof(d2)) {
            r = -1;
            continue;
        }
        if (pm_copy_tree(s2, d2) < 0)
            r = -1;
    }
    sceIoDclose(d);
    return r;
}

/* Removes a file or a folder with all content (recursive). The root
 * "ms0:/" (and "ms0:/PSP", "ms0:/ISO") cannot be removed. */
int pm_remove_tree(const char *path)
{
    size_t len = strlen(path);
    if (len < 6 || !strcmp(path, "ms0:/") ||
        !strcmp(path, "ms0:/PSP") || !strcmp(path, "ms0:/ISO"))
        return -1;
    if (!pm_is_dir(path))
        return pm_remove(path);
    SceUID d = sceIoDopen(path);
    if (d < 0)
        return -1;
    int r = 0;
    SceIoDirent de;
    while (sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        char p2[256];
        if (snprintf(p2, sizeof(p2), "%s/%s", path, de.d_name) >= (int)sizeof(p2)) {
            r = -1;
            continue;
        }
        if (pm_remove_tree(p2) < 0)
            r = -1;
    }
    sceIoDclose(d);
    if (sceIoRmdir(path) < 0)
        r = -1;
    return r;
}

const char *pm_basename(const char *path)
{
    const char *b = strrchr(path, '/');
    return b ? b + 1 : path;
}

const char *pm_ext(const char *path)
{
    const char *b = pm_basename(path);
    const char *d = strrchr(b, '.');
    return d ? d + 1 : "";
}

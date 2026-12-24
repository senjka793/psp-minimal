/* ARK-5 CFW settings: ms0:/PSP/SAVEDATA/ARK_01234/SETTINGS.TXT
 * One option per line: runlevel, name, on|off
 * These helpers change only the named option; all other lines and comments
 * stay as they are. Changes take effect after a PSP restart. */
#include <string.h>
#include <stdio.h>
#include "pspmin.h"

static char ark_in[4096];
static char ark_out[4096];

static int field_is(const char *s, int n, const char *word)
{
    while (n > 0 && (*s == ' ' || *s == '\t'))
        s++, n--;
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n'))
        n--;
    int wl = (int)strlen(word);
    if (n != wl)
        return 0;
    for (int i = 0; i < n; i++) {
        char a = s[i], b = word[i];
        if (a >= 'A' && a <= 'Z')
            a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z')
            b = (char)(b + 32);
        if (a != b)
            return 0;
    }
    return 1;
}

/* Splits "runlevel, name, value"; returns 1 if the line has the option name. */
static int line_opt(const char *line, int len, const char *name,
                    const char **val, int *vlen)
{
    const char *end = line + len;
    const char *q = line;
    while (q < end && (*q == ' ' || *q == '\t'))
        q++;
    if (q == end || *q == '#' || *q == ';')
        return 0;   /* comment */
    const char *c1 = (const char *)memchr(line, ',', (size_t)len);
    if (!c1)
        return 0;
    const char *s2 = c1 + 1;
    const char *c2 = (const char *)memchr(s2, ',', (size_t)(end - s2));
    if (!c2)
        return 0;
    if (!field_is(s2, (int)(c2 - s2), name))
        return 0;
    *val = c2 + 1;
    *vlen = (int)(end - (c2 + 1));
    return 1;
}

static int ark_load(void)
{
    int n = pm_read_file(PM_ARK_SETTINGS, ark_in, (int)sizeof(ark_in) - 1);
    if (n < 0)
        n = 0;
    ark_in[n] = 0;
    return n;
}

int pm_ark_setting_set(const char *name, int on)
{
    int len = ark_load();
    int n = 0, done = 0;
    const char *p = ark_in;
    while (p < ark_in + len) {
        const char *line = p;
        while (p < ark_in + len && *p != '\n')
            p++;
        int llen = (int)(p - line);
        if (p < ark_in + len && *p == '\n')
            p++;
        const char *val;
        int vlen;
        if (line_opt(line, llen, name, &val, &vlen)) {
            if (!done) {
                int w = snprintf(ark_out + n, (size_t)(sizeof(ark_out) - n),
                                 "always, %s, %s\n", name, on ? "on" : "off");
                if (w > 0)
                    n += w;
                done = 1;
            }
            continue;
        }
        if (n + llen + 2 >= (int)sizeof(ark_out))
            break;
        if (llen > 0)
            memcpy(ark_out + n, line, (size_t)llen);
        n += llen;
        ark_out[n++] = '\n';
    }
    if (!done) {
        int w = snprintf(ark_out + n, (size_t)(sizeof(ark_out) - n),
                         "always, %s, %s\n", name, on ? "on" : "off");
        if (w > 0)
            n += w;
    }
    if (n > (int)sizeof(ark_out) - 1)
        n = (int)sizeof(ark_out) - 1;
    pm_mkdir(PM_ROOT);
    return pm_write_file(PM_ARK_SETTINGS, ark_out, n);
}

int pm_ark_setting_get(const char *name, int def)
{
    int len = ark_load();
    const char *p = ark_in;
    int res = def;
    while (p < ark_in + len) {
        const char *line = p;
        while (p < ark_in + len && *p != '\n')
            p++;
        int llen = (int)(p - line);
        if (p < ark_in + len && *p == '\n')
            p++;
        const char *val;
        int vlen;
        if (line_opt(line, llen, name, &val, &vlen)) {
            while (vlen > 0 && (*val == ' ' || *val == '\t'))
                val++, vlen--;
            if (vlen > 0 && (*val == 'o' || *val == 'O' || *val == '1'))
                res = 1;
            else
                res = 0;
        }
    }
    return res;
}

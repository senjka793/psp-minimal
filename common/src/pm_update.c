/* Update package check: the manifest is signed with HMAC-SHA256 and carries
 * the SHA-256 of the package. A package with a wrong digest or a wrong
 * signature is not installed.
 * Manifest: { "version": "0.5.0", "file": "PSPMinimal.zip", "size": 123,
 *             "sha256": "<hex>", "sig": "<hex>" }
 * Signed text: version|file|size|sha256 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "pspmin.h"

#ifndef PM_UPDATE_KEY
#define PM_UPDATE_KEY "pspminimal-dev-key-change-me"
#endif

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex2bin(const char *hex, unsigned char *out, int out_size)
{
    int n = 0;
    while (hex[0] && hex[1] && n < out_size) {
        int a = hexval(hex[0]), b = hexval(hex[1]);
        if (a < 0 || b < 0)
            return -1;
        out[n++] = (unsigned char)((a << 4) | b);
        hex += 2;
    }
    return n;
}

static int jget(const char *json, const char *key, char *out, int out_size)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p)
        return 0;
    p = strchr(p + strlen(pat), ':');
    if (!p)
        return 0;
    p++;
    while (*p == ' ' || *p == '\t')
        p++;
    int n = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && n < out_size - 1)
            out[n++] = *p++;
    } else {
        while (*p && *p != ',' && *p != '}' && *p != ' ' && n < out_size - 1)
            out[n++] = *p++;
    }
    out[n] = 0;
    return 1;
}

int pm_update_verify(const char *manifest_path, char digest_hex[65])
{
    static char manifest[2048];
    char version[32], file[96], size_s[24], sha[80], sig[80];
    char pkg[160];
    unsigned char want[32], got[32], sigbin[32];
    char h2[65];
    int n;

    version[0] = file[0] = size_s[0] = sha[0] = sig[0] = 0;
    if (digest_hex)
        digest_hex[0] = 0;
    n = pm_read_file(manifest_path, manifest, sizeof(manifest) - 1);
    if (n <= 0)
        return -1;
    manifest[n] = 0;
    jget(manifest, "version", version, sizeof(version));
    jget(manifest, "file", file, sizeof(file));
    jget(manifest, "size", size_s, sizeof(size_s));
    jget(manifest, "sha256", sha, sizeof(sha));
    jget(manifest, "sig", sig, sizeof(sig));
    if (!version[0] || !file[0] || !sha[0] || !sig[0])
        return -2;

    /* directory of the manifest + package file name */
    const char *slash = strrchr(manifest_path, '/');
    if (slash) {
        int d = (int)(slash - manifest_path + 1);
        if (d > (int)sizeof(pkg) - 2)
            return -2;
        memcpy(pkg, manifest_path, d);
        pkg[d] = 0;
    } else {
        pkg[0] = 0;
    }
    if (strlen(pkg) + strlen(file) >= sizeof(pkg))
        return -2;
    strcat(pkg, file);
    if (!pm_exists(pkg))
        return -3;

    /* signature over version|file|size|sha256 */
    {
        char msg[320];
        snprintf(msg, sizeof(msg), "%s|%s|%s|%s", version, file, size_s, sha);
        pm_hmac_sha256(PM_UPDATE_KEY, (int)strlen(PM_UPDATE_KEY), msg, (int)strlen(msg), want);
        if (hex2bin(sig, sigbin, 32) != 32 || memcmp(want, sigbin, 32) != 0)
            return -4;
    }

    /* SHA-256 of the package */
    if (pm_sha256_file(pkg, h2, 0) < 0)
        return -5;
    if (digest_hex)
        strcpy(digest_hex, h2);
    if (strcasecmp(h2, sha) != 0)
        return -6;
    return 0;
}

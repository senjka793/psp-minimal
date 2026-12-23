/* HTTP GET with Range resume. Plain http:// only: the PSP TLS stack is too
 * old for modern HTTPS servers (see docs/ACCEPTANCE.md). */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include "pspmin.h"

static int find_ci(const char *hay, const char *needle)
{
    size_t nl = strlen(needle);
    for (size_t i = 0; hay[i]; i++) {
        size_t j = 0;
        while (j < nl && hay[i + j]) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b)
                break;
            j++;
        }
        if (j == nl)
            return (int)i;
    }
    return -1;
}

int pm_http_get(const char *url, const char *part_path, long *done, long *total,
                int *http_code, int (*tick)(void))
{
    char host[96], path[224], req[512];
    int port = 80;
    if (done) *done = 0;
    if (total) *total = 0;
    if (http_code) *http_code = 0;
    if (strncmp(url, "http://", 7))
        return -1;
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    int hlen = slash ? (int)(slash - p) : (int)strlen(p);
    if (hlen <= 0 || hlen >= (int)sizeof(host))
        return -1;
    memcpy(host, p, hlen);
    host[hlen] = 0;
    char *colon = strchr(host, ':');
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
        if (port <= 0 || port > 65535)
            return -1;
    }
    snprintf(path, sizeof(path), "%s", slash ? slash : "/");

    int s = pm_sock_connect(host, port);
    if (s < 0)
        return -1;

    long have = pm_file_size(part_path);
    if (have < 0)
        have = 0;
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "User-Agent: PSPMinimal/0.5\r\n"
                     "Accept: */*\r\n"
                     "Connection: close\r\n"
                     "Range: bytes=%ld-\r\n\r\n",
                     path, host, have);
    if (pm_sock_send(s, req, n) < 0) {
        pm_sock_close(s);
        return -1;
    }

    char hdr[2048];
    int hl = 0;
    while (hl < (int)sizeof(hdr) - 1) {
        char c;
        int r = pm_sock_recv(s, &c, 1, 3000);
        if (r <= 0)
            break;
        hdr[hl++] = c;
        if (hl >= 4 && hdr[hl - 4] == '\r' && hdr[hl - 3] == '\n' &&
            hdr[hl - 2] == '\r' && hdr[hl - 1] == '\n')
            break;
    }
    hdr[hl] = 0;
    if (hl < 12 || strncmp(hdr, "HTTP/", 5)) {
        pm_sock_close(s);
        return -1;
    }
    int code = atoi(hdr + 9);
    if (http_code) *http_code = code;
    if (code != 200 && code != 206) {
        pm_sock_close(s);
        return -2;
    }
    long clen = -1;
    int cl = find_ci(hdr, "content-length:");
    if (cl >= 0)
        clen = atol(hdr + cl + 15);

    /* 206: append to the .part file, 200: start again from zero */
    if (code == 206) {
        if (done) *done = have;
        if (total) *total = clen > 0 ? have + clen : 0;
    } else {
        have = 0;
        if (done) *done = 0;
        if (total) *total = clen;
    }
    SceUID fd = sceIoOpen(part_path, PSP_O_WRONLY | PSP_O_CREAT | (code == 200 ? PSP_O_TRUNC : 0), 0777);
    if (fd < 0) {
        pm_sock_close(s);
        return -1;
    }
    sceIoLseek(fd, have, PSP_SEEK_SET);

    static char buf[16 * 1024];
    int rv = 0;
    for (;;) {
        if (tick && tick()) {
            rv = -3;
            break;
        }
        int r = pm_sock_recv(s, buf, sizeof(buf), 100);
        if (r == 0)
            continue;
        if (r < 0)
            break;   /* end of stream or connection lost */
        if (sceIoWrite(fd, buf, r) != r) {
            rv = -1;
            break;
        }
        if (done) *done += r;
    }
    sceIoClose(fd);
    pm_sock_close(s);
    return rv;
}

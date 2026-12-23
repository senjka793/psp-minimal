/* Small web server for PSP Minimal: GET/HEAD, files and directory listing of
 * the memory stick (read only). Listens on the port of the given socket. */
#include <string.h>
#include <stdio.h>
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include "pspmin.h"

static int ext_is(const char *ext, const char *name)
{
    for (; *ext || *name; ext++, name++) {
        char a = *ext, b = *name;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b)
            return 0;
    }
    return 1;
}

static const char *mime_of(const char *path)
{
    const char *e = pm_ext(path);
    if (ext_is(e, "html") || ext_is(e, "htm")) return "text/html; charset=utf-8";
    if (ext_is(e, "txt") || ext_is(e, "cfg") || ext_is(e, "md")) return "text/plain; charset=utf-8";
    if (ext_is(e, "json")) return "application/json";
    if (ext_is(e, "png")) return "image/png";
    if (ext_is(e, "jpg") || ext_is(e, "jpeg")) return "image/jpeg";
    if (ext_is(e, "mp3")) return "audio/mpeg";
    if (ext_is(e, "ogg")) return "audio/ogg";
    if (ext_is(e, "wav")) return "audio/wav";
    if (ext_is(e, "mp4")) return "video/mp4";
    return "application/octet-stream";
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(char *s)
{
    char *d = s;
    while (*s) {
        if (*s == '%' && hexv(s[1]) >= 0 && hexv(s[2]) >= 0) {
            *d++ = (char)((hexv(s[1]) << 4) | hexv(s[2]));
            s += 3;
        } else {
            *d++ = *s++;
        }
    }
    *d = 0;
}

static void send_str(int s, const char *t)
{
    pm_sock_send(s, t, (int)strlen(t));
}

static void send_dir(int s, const char *ftppath, const char *psp)
{
    char head[256];
    SceUID d = sceIoDopen(psp);
    if (d < 0) {
        send_str(s, "HTTP/1.0 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot found");
        return;
    }
    /* two passes: count first? simpler: build HTML in a buffer-limited way */
    static char html[32 * 1024];
    int n = snprintf(html, sizeof(html),
                     "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                     "<title>PSP Minimal - %s</title></head><body>"
                     "<h2>PSP Minimal: %s</h2><ul>", ftppath, ftppath);
    if (strcmp(ftppath, "/"))
        n += snprintf(html + n, sizeof(html) - (size_t)n, "<li><a href=\"../\">..</a></li>");
    SceIoDirent de;
    while (sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        int is_dir = (de.d_stat.st_attr & FIO_SO_IFDIR) ? 1 : 0;
        if (n > (int)sizeof(html) - 600)
            break;
        /* escape the file name for HTML and URL */
        char esc[200];
        int e = 0;
        for (const char *p = de.d_name; *p && e < (int)sizeof(esc) - 8; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '&') { memcpy(esc + e, "&amp;", 5); e += 5; }
            else if (c == '<') { memcpy(esc + e, "&lt;", 4); e += 4; }
            else if (c == '>') { memcpy(esc + e, "&gt;", 4); e += 4; }
            else if (c == '"') { memcpy(esc + e, "&quot;", 6); e += 6; }
            else if (c == ' ') { memcpy(esc + e, "%20", 3); e += 3; }
            else esc[e++] = (char)c;
        }
        esc[e] = 0;
        n += snprintf(html + n, sizeof(html) - (size_t)n,
                      "<li><a href=\"%s%s\">%s%s</a> (%ld)</li>",
                      esc, is_dir ? "/" : "", esc, is_dir ? "/" : "",
                      (long)de.d_stat.st_size);
    }
    sceIoDclose(d);
    n += snprintf(html + n, sizeof(html) - (size_t)n, "</ul></body></html>");
    snprintf(head, sizeof(head),
             "HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
             "Content-Length: %d\r\nConnection: close\r\n\r\n", n);
    send_str(s, head);
    pm_sock_send(s, html, n);
}

static void send_file(int s, const char *psp, int head_only)
{
    long size = pm_file_size(psp);
    SceUID fd = sceIoOpen(psp, PSP_O_RDONLY, 0);
    if (size < 0 || fd < 0) {
        if (fd >= 0)
            sceIoClose(fd);
        send_str(s, "HTTP/1.0 404 Not Found\r\nContent-Length: 9\r\nConnection: close\r\n\r\nNot found");
        return;
    }
    char hdr[256];
    snprintf(hdr, sizeof(hdr),
             "HTTP/1.0 200 OK\r\nContent-Type: %s\r\nContent-Length: %ld\r\n"
             "Connection: close\r\n\r\n", mime_of(psp), size);
    if (head_only) {
        send_str(s, hdr);
        sceIoClose(fd);
        return;
    }
    if (pm_sock_send(s, hdr, (int)strlen(hdr)) < 0) {
        sceIoClose(fd);
        return;
    }
    static char buf[16 * 1024];
    for (;;) {
        int n = sceIoRead(fd, buf, sizeof(buf));
        if (n <= 0)
            break;
        if (pm_sock_send(s, buf, n) < 0)
            break;
    }
    sceIoClose(fd);
}

static void handle(int c)
{
    char req[4096];
    int n = 0;
    int tries = 0;
    req[0] = 0;
    while (n < (int)sizeof(req) - 1) {
        int r = pm_sock_recv(c, req + n, sizeof(req) - 1 - n, 3000);
        if (r <= 0) {
            if (r == 0) {
                /* timeout while waiting: give up after a few tries */
                if (++tries > 2)
                    break;
                continue;
            }
            break;
        }
        n += r;
        req[n] = 0;
        if (strstr(req, "\r\n\r\n"))
            break;
    }
    req[n] = 0;
    if (strncmp(req, "GET ", 4) && strncmp(req, "HEAD ", 5)) {
        send_str(c, "HTTP/1.0 400 Bad Request\r\nContent-Length: 11\r\nConnection: close\r\n\r\nBad request");
        return;
    }
    int head_only = !strncmp(req, "HEAD ", 5);
    const char *p = strchr(req, ' ') + 1;
    char path[512];
    int i = 0;
    while (*p && *p != ' ' && *p != '\r' && i < (int)sizeof(path) - 1)
        path[i++] = *p++;
    path[i] = 0;
    char *q = strchr(path, '?');
    if (q)
        *q = 0;
    url_decode(path);
    if (path[0] != '/') {
        send_str(c, "HTTP/1.0 400 Bad Request\r\nContent-Length: 11\r\nConnection: close\r\n\r\nBad request");
        return;
    }
    /* normalize: escape ".." */
    char clean[512];
    int m = 0, bad = 0;
    clean[m++] = '/';
    for (const char *s = path; *s; ) {
        while (*s == '/')
            s++;
        if (!*s)
            break;
        const char *st = s;
        while (*s && *s != '/')
            s++;
        int len = (int)(s - st);
        if ((len == 1 && st[0] == '.') || (len == 2 && st[0] == '.' && st[1] == '.')) {
            if (len == 2)
                bad = 1;
            continue;
        }
        if (m + len + 2 >= (int)sizeof(clean)) {
            bad = 1;
            break;
        }
        if (m > 1)
            clean[m++] = '/';
        memcpy(clean + m, st, (size_t)len);
        m += len;
    }
    clean[m] = 0;
    if (bad) {
        send_str(c, "HTTP/1.0 403 Forbidden\r\nContent-Length: 9\r\nConnection: close\r\n\r\nForbidden");
        return;
    }
    char psp[600];
    snprintf(psp, sizeof(psp), "ms0:%s", clean);
    if (pm_is_dir(psp)) {
        if (head_only)
            send_str(c, "HTTP/1.0 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n");
        else
            send_dir(c, clean, psp);
    } else {
        send_file(c, psp, head_only);
    }
}

int pm_http_serve(int listen_sock, volatile int *stop)
{
    while (!*stop) {
        int c = pm_sock_accept_to(listen_sock, 200);
        if (c < 0)
            continue;
        handle(c);
        pm_sock_close(c);
    }
    return 0;
}

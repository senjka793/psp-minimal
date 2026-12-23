/* Small FTP client (RFC 959): login, PASV, SIZE, REST, RETR, STOR, MKD.
 * Used by the downloader (ftp:// links) and by the backup upload. */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include <pspnet_inet.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "pspmin.h"

typedef struct {
    int ctrl;
    char buf[1024];
    int len;
} Ftp;

static int ftp_line(Ftp *f, char *out, int out_size)
{
    int n = 0;
    for (;;) {
        while (f->len == 0) {
            int r = pm_sock_recv(f->ctrl, f->buf, sizeof(f->buf), 15000);
            if (r <= 0)
                return -1;
            f->len = r;
        }
        char c = f->buf[0];
        memmove(f->buf, f->buf + 1, (size_t)--f->len);
        if (c == '\n')
            break;
        if (c != '\r' && n < out_size - 1)
            out[n++] = c;
    }
    out[n] = 0;
    return n;
}

static int ftp_cmd(Ftp *f, const char *cmd, char *out, int out_size)
{
    char line[1024];
    if (pm_sock_send(f->ctrl, cmd, (int)strlen(cmd)) < 0 ||
        pm_sock_send(f->ctrl, "\r\n", 2) < 0)
        return -1;
    if (ftp_line(f, line, sizeof(line)) < 0)
        return -1;
    if (line[3] == '-') {   /* multi-line answer: skip lines until "code " */
        char code[3] = { line[0], line[1], line[2] };
        do {
            if (ftp_line(f, line, sizeof(line)) < 0)
                return -1;
        } while (line[0] != code[0] || line[1] != code[1] || line[2] != code[2] || line[3] != ' ');
    }
    if (out && out_size > 0) {
        strncpy(out, line, (size_t)out_size - 1);
        out[out_size - 1] = 0;
    }
    return atoi(line);
}

static int ftp_login(const char *host, int port, const char *user, const char *pass, Ftp *f)
{
    char cmd[256], rep[256];
    memset(f, 0, sizeof(*f));
    f->ctrl = pm_sock_connect(host, port);
    if (f->ctrl < 0)
        return -1;
    if (ftp_line(f, rep, sizeof(rep)) < 0 || atoi(rep) != 220)
        return -2;
    snprintf(cmd, sizeof(cmd), "USER %s", user && user[0] ? user : "anonymous");
    int r = ftp_cmd(f, cmd, rep, sizeof(rep));
    if (r == 331) {
        snprintf(cmd, sizeof(cmd), "PASS %s", pass ? pass : "");
        r = ftp_cmd(f, cmd, rep, sizeof(rep));
    }
    if (r != 230)
        return -2;
    ftp_cmd(f, "TYPE I", rep, sizeof(rep));
    return 0;
}

/* PASV: opens the data connection, returns socket. */
static int ftp_pasv(Ftp *f)
{
    char rep[256];
    int r = ftp_cmd(f, "PASV", rep, sizeof(rep));
    if (r != 227)
        return -1;
    const char *p = strchr(rep, '(');
    int h1, h2, h3, h4, p1, p2;
    if (!p || sscanf(p, "(%d,%d,%d,%d,%d,%d)", &h1, &h2, &h3, &h4, &p1, &p2) != 6)
        return -1;
    (void)h1; (void)h2; (void)h3; (void)h4;
    /* use the address of the control connection: the PASV IP can be a LAN address behind NAT */
    struct sockaddr_in sa;
    socklen_t sl = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    if (sceNetInetGetpeername(f->ctrl, (struct sockaddr *)&sa, &sl) < 0)
        return -1;
    sa.sin_port = htons((unsigned short)(p1 * 256 + p2));
    int d = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
    if (d < 0)
        return -1;
    if (sceNetInetConnect(d, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        sceNetInetClose(d);
        return -1;
    }
    return d;
}

/* Copies the data stream to a part file (append from *have). */
static int ftp_copy_in(int data, const char *part_path, long have, long *done, int (*tick)(void))
{
    SceUID fd = sceIoOpen(part_path, PSP_O_WRONLY | PSP_O_CREAT | (have == 0 ? PSP_O_TRUNC : 0), 0777);
    if (fd < 0)
        return -1;
    sceIoLseek(fd, have, PSP_SEEK_SET);
    if (done) *done = have;
    static char buf[16 * 1024];
    int rv = 0;
    for (;;) {
        if (tick && tick()) {
            rv = -3;
            break;
        }
        int r = pm_sock_recv(data, buf, sizeof(buf), 100);
        if (r == 0)
            continue;
        if (r < 0)
            break;
        if (sceIoWrite(fd, buf, r) != r) {
            rv = -1;
            break;
        }
        if (done) *done += r;
    }
    sceIoClose(fd);
    return rv;
}

int pm_ftp_get(const char *host, int port, const char *user, const char *pass,
               const char *remote, const char *part_path, long *done, long *total,
               int (*tick)(void))
{
    Ftp f;
    char cmd[512], rep[256];
    if (done) *done = 0;
    if (total) *total = 0;
    int lr = ftp_login(host, port, user, pass, &f);
    if (lr < 0) {
        if (f.ctrl >= 0)
            pm_sock_close(f.ctrl);
        return lr == -1 ? -1 : -2;
    }
    long have = pm_file_size(part_path);
    if (have < 0)
        have = 0;
    long size = -1;
    snprintf(cmd, sizeof(cmd), "SIZE %s", remote);
    if (ftp_cmd(&f, cmd, rep, sizeof(rep)) == 213)
        size = atol(rep + 4);
    if (size > 0 && have >= size) {
        if (done) *done = size;
        if (total) *total = size;
        pm_sock_close(f.ctrl);
        return 0;   /* already complete */
    }
    if (have > 0) {
        snprintf(cmd, sizeof(cmd), "REST %ld", have);
        if (ftp_cmd(&f, cmd, rep, sizeof(rep)) != 350)
            have = 0;   /* server cannot resume: start from zero */
    }
    int data = ftp_pasv(&f);
    if (data < 0) {
        pm_sock_close(f.ctrl);
        return -2;
    }
    snprintf(cmd, sizeof(cmd), "RETR %s", remote);
    int r = ftp_cmd(&f, cmd, rep, sizeof(rep));
    if (r != 150 && r != 125) {
        pm_sock_close(data);
        pm_sock_close(f.ctrl);
        return -2;
    }
    if (total && size > 0)
        *total = size;
    int rv = ftp_copy_in(data, part_path, have, done, tick);
    pm_sock_close(data);
    if (rv == 0)
        ftp_line(&f, rep, sizeof(rep));   /* 226 Transfer complete */
    pm_sock_close(f.ctrl);
    return rv;
}

int pm_ftp_put(const char *host, int port, const char *user, const char *pass,
               const char *remote, const char *local_path, int (*tick)(void))
{
    Ftp f;
    char cmd[512], rep[256];
    SceUID fd = sceIoOpen(local_path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    int lr = ftp_login(host, port, user, pass, &f);
    if (lr < 0) {
        sceIoClose(fd);
        if (f.ctrl >= 0)
            pm_sock_close(f.ctrl);
        return lr == -1 ? -1 : -2;
    }
    int data = ftp_pasv(&f);
    if (data < 0) {
        sceIoClose(fd);
        pm_sock_close(f.ctrl);
        return -2;
    }
    snprintf(cmd, sizeof(cmd), "STOR %s", remote);
    int r = ftp_cmd(&f, cmd, rep, sizeof(rep));
    if (r != 150 && r != 125) {
        pm_sock_close(data);
        sceIoClose(fd);
        pm_sock_close(f.ctrl);
        return -2;
    }
    static char buf[16 * 1024];
    int rv = 0;
    for (;;) {
        if (tick && tick()) {
            rv = -3;
            break;
        }
        int n = sceIoRead(fd, buf, sizeof(buf));
        if (n < 0) {
            rv = -1;
            break;
        }
        if (n == 0)
            break;
        if (pm_sock_send(data, buf, n) < 0) {
            rv = -1;
            break;
        }
    }
    sceIoClose(fd);
    pm_sock_close(data);
    if (rv == 0)
        ftp_line(&f, rep, sizeof(rep));   /* 226 Transfer complete */
    pm_sock_close(f.ctrl);
    return rv;
}

int pm_ftp_mkdir_path(const char *host, int port, const char *user, const char *pass,
                      const char *remote_dir)
{
    Ftp f;
    char cmd[512], rep[256], part[256];
    int lr = ftp_login(host, port, user, pass, &f);
    if (lr < 0) {
        if (f.ctrl >= 0)
            pm_sock_close(f.ctrl);
        return lr == -1 ? -1 : -2;
    }
    strncpy(part, remote_dir, sizeof(part) - 1);
    part[sizeof(part) - 1] = 0;
    for (char *q = part; ; q++) {
        if (*q == '/' || *q == 0) {
            char save = *q;
            *q = 0;
            if (part[0]) {
                snprintf(cmd, sizeof(cmd), "MKD %s", part);
                ftp_cmd(&f, cmd, rep, sizeof(rep));   /* 257 or 550: ignore */
            }
            *q = save;
            if (!save)
                break;
        }
    }
    pm_sock_close(f.ctrl);
    return 0;
}

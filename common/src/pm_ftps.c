/* FTP server for PSP Minimal: one client at a time.
 * Supported: USER/PASS, SYST, FEAT, TYPE, PWD, CWD, CDUP, PASV, LIST, NLST,
 * RETR, STOR, REST, SIZE, DELE, MKD, RMD, RNFR/RNTO, NOOP, QUIT.
 * Access is limited to the memory stick: ms0: */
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
    int data_listen;
    int user_ok;
    int logged;
    char cwd[256];
    char rnfr[256];
    long rest;
    const char *user;
    const char *pass;
    char rbuf[512];
    int rlen;
} Fs;

static void cp_reply(int s, const char *text)
{
    pm_sock_send(s, text, (int)strlen(text));
    pm_sock_send(s, "\r\n", 2);
}

static int cp_line(Fs *f, char *out, int out_size)
{
    int n = 0;
    for (;;) {
        while (f->rlen == 0) {
            int r = pm_sock_recv(f->ctrl, f->rbuf, sizeof(f->rbuf), 1000);
            if (r == 0)
                continue;
            if (r < 0) {
                out[0] = 0;
                return -1;
            }
            f->rlen = r;
        }
        char c = f->rbuf[0];
        memmove(f->rbuf, f->rbuf + 1, (size_t)--f->rlen);
        if (c == '\n')
            break;
        if (c != '\r' && n < out_size - 1)
            out[n++] = c;
    }
    out[n] = 0;
    return n;
}

/* "/a/./b/../c" -> "/a/c". Returns 0 on success, -1 on bad path. */
static int norm_path(const char *base, const char *arg, char *out, int out_size)
{
    char raw[512];
    if (arg[0] == '/')
        snprintf(raw, sizeof(raw), "%s", arg);
    else if (!strcmp(base, "/"))
        snprintf(raw, sizeof(raw), "/%s", arg);
    else
        snprintf(raw, sizeof(raw), "%s/%s", base, arg);
    char parts[32][48];
    int np = 0;
    const char *p = raw;
    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        const char *s = p;
        while (*p && *p != '/')
            p++;
        int len = (int)(p - s);
        if (len == 1 && s[0] == '.')
            continue;
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            if (np > 0)
                np--;
            continue;
        }
        if (len >= 48 || np >= 32)
            return -1;
        memcpy(parts[np], s, (size_t)len);
        parts[np][len] = 0;
        np++;
    }
    int n = 0;
    if (out_size < 2)
        return -1;
    if (np == 0) {
        out[0] = '/';
        out[1] = 0;
        return 0;
    }
    for (int i = 0; i < np; i++) {
        int l = (int)strlen(parts[i]);
        if (n + 1 + l >= out_size)
            return -1;
        out[n++] = '/';
        memcpy(out + n, parts[i], (size_t)l);
        n += l;
    }
    out[n] = 0;
    return 0;
}

static void fs_path(const char *ftppath, char *out, int out_size)
{
    snprintf(out, out_size, "ms0:%s", ftppath);
}

static void list_line(char *out, int out_size, const char *name, int is_dir, long size)
{
    snprintf(out, out_size, "%s 1 psp psp %8ld Jan 01 00:00 %s\r\n",
             is_dir ? "drwxr-xr-x" : "-rw-r--r--", size, name);
}

static int open_data(Fs *f)
{
    if (f->data_listen < 0)
        return -1;
    int d = pm_sock_accept_to(f->data_listen, 10000);
    pm_sock_close(f->data_listen);
    f->data_listen = -1;
    return d;
}

/* Sends a directory listing (LIST or NLST). */
static int send_list(Fs *f, const char *dir_arg, int names_only)
{
    char ftp[256], psp[300];
    if (norm_path(f->cwd, dir_arg, ftp, sizeof(ftp)) < 0) {
        cp_reply(f->ctrl, "550 Bad path");
        return -1;
    }
    fs_path(ftp, psp, sizeof(psp));
    SceUID d = sceIoDopen(psp);
    if (d < 0) {
        cp_reply(f->ctrl, "550 Cannot open directory");
        return -1;
    }
    int data = open_data(f);
    if (data < 0) {
        sceIoDclose(d);
        cp_reply(f->ctrl, "425 Use PASV first");
        return -1;
    }
    cp_reply(f->ctrl, "150 Opening data connection");
    SceIoDirent de;
    char line[320];
    while (sceIoDread(d, &de) > 0) {
        if (!strcmp(de.d_name, ".") || !strcmp(de.d_name, ".."))
            continue;
        int is_dir = (de.d_stat.st_attr & FIO_SO_IFDIR) ? 1 : 0;
        if (names_only)
            snprintf(line, sizeof(line), "%s\r\n", de.d_name);
        else
            list_line(line, sizeof(line), de.d_name, is_dir, (long)de.d_stat.st_size);
        if (pm_sock_send(data, line, (int)strlen(line)) < 0)
            break;
    }
    sceIoDclose(d);
    pm_sock_close(data);
    cp_reply(f->ctrl, "226 Transfer complete");
    return 0;
}

static int do_pasv(Fs *f)
{
    if (f->data_listen >= 0) {
        pm_sock_close(f->data_listen);
        f->data_listen = -1;
    }
    int l = pm_sock_listen(0);
    if (l < 0) {
        cp_reply(f->ctrl, "425 Cannot open passive port");
        return -1;
    }
    int port = pm_sock_local_port(l);
    struct sockaddr_in sa;
    socklen_t sl = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    unsigned char *ip = (unsigned char *)&sa.sin_addr.s_addr;
    if (port < 0 || sceNetInetGetsockname(f->ctrl, (struct sockaddr *)&sa, &sl) < 0) {
        pm_sock_close(l);
        cp_reply(f->ctrl, "425 Cannot open passive port");
        return -1;
    }
    f->data_listen = l;
    char rep[96];
    snprintf(rep, sizeof(rep), "227 Entering Passive Mode (%u,%u,%u,%u,%d,%d)",
             ip[0], ip[1], ip[2], ip[3], port / 256, port % 256);
    cp_reply(f->ctrl, rep);
    return 0;
}

static void session(int ctrl, const char *user, const char *pass)
{
    Fs f;
    memset(&f, 0, sizeof(f));
    f.ctrl = ctrl;
    f.data_listen = -1;
    f.user = user;
    f.pass = pass;
    strcpy(f.cwd, "/");
    cp_reply(ctrl, "220 PSP Minimal FTP ready");

    char line[512];
    for (;;) {
        if (cp_line(&f, line, sizeof(line)) < 0)
            break;
        if (!line[0])
            continue;
        char *arg = strchr(line, ' ');
        if (arg) {
            *arg++ = 0;
            while (*arg == ' ')
                arg++;
        } else {
            arg = line + strlen(line);
        }
        /* uppercase the verb in place */
        for (char *q = line; *q; q++)
            if (*q >= 'a' && *q <= 'z')
                *q = (char)(*q - 32);

        if (!strcmp(line, "USER")) {
            f.user_ok = !strcmp(arg, f.user);
            cp_reply(ctrl, f.user_ok ? "331 Password required" : "530 Login incorrect");
        } else if (!strcmp(line, "PASS")) {
            if (f.user_ok && !strcmp(arg, f.pass)) {
                f.logged = 1;
                cp_reply(ctrl, "230 Logged in");
            } else {
                cp_reply(ctrl, "530 Login incorrect");
            }
        } else if (!strcmp(line, "QUIT")) {
            cp_reply(ctrl, "221 Bye");
            break;
        } else if (!f.logged) {
            cp_reply(ctrl, "530 Please login with USER and PASS");
        } else if (!strcmp(line, "SYST")) {
            cp_reply(ctrl, "215 UNIX Type: L8");
        } else if (!strcmp(line, "FEAT")) {
            cp_reply(ctrl, "211-Features:\r\n PASV\r\n REST STREAM\r\n SIZE\r\n211 End");
        } else if (!strcmp(line, "TYPE")) {
            cp_reply(ctrl, "200 Type set");
        } else if (!strcmp(line, "NOOP")) {
            cp_reply(ctrl, "200 OK");
        } else if (!strcmp(line, "PWD") || !strcmp(line, "XPWD")) {
            char rep[300];
            snprintf(rep, sizeof(rep), "257 \"%s\" is current directory", f.cwd);
            cp_reply(ctrl, rep);
        } else if (!strcmp(line, "CWD") || !strcmp(line, "XCWD")) {
            char ftp[256], psp[300];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) < 0) {
                cp_reply(ctrl, "550 Bad path");
            } else {
                fs_path(ftp, psp, sizeof(psp));
                if (pm_is_dir(psp)) {
                    strcpy(f.cwd, ftp);
                    cp_reply(ctrl, "250 Directory changed");
                } else {
                    cp_reply(ctrl, "550 No such directory");
                }
            }
        } else if (!strcmp(line, "CDUP")) {
            char ftp[256];
            if (norm_path(f.cwd, "..", ftp, sizeof(ftp)) == 0)
                strcpy(f.cwd, ftp);
            cp_reply(ctrl, "250 Directory changed");
        } else if (!strcmp(line, "PASV")) {
            do_pasv(&f);
        } else if (!strcmp(line, "LIST") || !strcmp(line, "NLST")) {
            char dir[256];
            /* skip flags like "-l" or "-a" */
            while (*arg == '-') {
                while (*arg && *arg != ' ')
                    arg++;
                while (*arg == ' ')
                    arg++;
            }
            snprintf(dir, sizeof(dir), "%s", *arg ? arg : f.cwd);
            send_list(&f, dir, !strcmp(line, "NLST"));
        } else if (!strcmp(line, "SIZE")) {
            char ftp[256], psp[300];
            long sz = -1;
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) == 0) {
                fs_path(ftp, psp, sizeof(psp));
                sz = pm_file_size(psp);
            }
            if (sz < 0) {
                cp_reply(ctrl, "550 No such file");
            } else {
                char rep[48];
                snprintf(rep, sizeof(rep), "213 %ld", sz);
                cp_reply(ctrl, rep);
            }
        } else if (!strcmp(line, "REST")) {
            f.rest = atol(arg);
            cp_reply(ctrl, "350 Restart position accepted");
        } else if (!strcmp(line, "RETR")) {
            char ftp[256], psp[300];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) < 0) {
                cp_reply(ctrl, "550 Bad path");
            } else {
                fs_path(ftp, psp, sizeof(psp));
                SceUID fd = sceIoOpen(psp, PSP_O_RDONLY, 0);
                if (fd < 0) {
                    cp_reply(ctrl, "550 Cannot open file");
                } else {
                    int data = open_data(&f);
                    if (data < 0) {
                        sceIoClose(fd);
                        cp_reply(ctrl, "425 Use PASV first");
                    } else {
                        cp_reply(ctrl, "150 Opening BINARY mode data connection");
                        if (f.rest > 0)
                            sceIoLseek(fd, f.rest, PSP_SEEK_SET);
                        f.rest = 0;
                        static char buf[16 * 1024];
                        for (;;) {
                            int n = sceIoRead(fd, buf, sizeof(buf));
                            if (n <= 0)
                                break;
                            if (pm_sock_send(data, buf, n) < 0)
                                break;
                        }
                        sceIoClose(fd);
                        pm_sock_close(data);
                        cp_reply(ctrl, "226 Transfer complete");
                    }
                }
            }
        } else if (!strcmp(line, "STOR")) {
            char ftp[256], psp[300];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) < 0) {
                cp_reply(ctrl, "550 Bad path");
            } else {
                fs_path(ftp, psp, sizeof(psp));
                int data = open_data(&f);
                if (data < 0) {
                    cp_reply(ctrl, "425 Use PASV first");
                } else {
                    SceUID fd = sceIoOpen(psp, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
                    if (fd < 0) {
                        pm_sock_close(data);
                        cp_reply(ctrl, "550 Cannot create file");
                    } else {
                        cp_reply(ctrl, "150 Opening BINARY mode data connection");
                        static char buf[16 * 1024];
                        for (;;) {
                            int n = pm_sock_recv(data, buf, sizeof(buf), 15000);
                            if (n <= 0)
                                break;
                            if (sceIoWrite(fd, buf, n) != n)
                                break;
                        }
                        sceIoClose(fd);
                        pm_sock_close(data);
                        cp_reply(ctrl, "226 Transfer complete");
                    }
                }
            }
        } else if (!strcmp(line, "DELE")) {
            char ftp[256], psp[300];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) == 0) {
                fs_path(ftp, psp, sizeof(psp));
                if (!pm_is_dir(psp) && pm_remove(psp) == 0) {
                    cp_reply(ctrl, "250 File deleted");
                    continue;
                }
            }
            cp_reply(ctrl, "550 Cannot delete");
        } else if (!strcmp(line, "MKD") || !strcmp(line, "XMKD")) {
            char ftp[256], psp[300];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) == 0) {
                fs_path(ftp, psp, sizeof(psp));
                if (pm_mkdir(psp) == 0) {
                    char rep[300];
                    snprintf(rep, sizeof(rep), "257 \"%s\" created", ftp);
                    cp_reply(ctrl, rep);
                    continue;
                }
            }
            cp_reply(ctrl, "550 Cannot create directory");
        } else if (!strcmp(line, "RMD") || !strcmp(line, "XRMD")) {
            char ftp[256], psp[300];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) == 0 && strcmp(ftp, "/") != 0) {
                fs_path(ftp, psp, sizeof(psp));
                if (sceIoRmdir(psp) == 0) {
                    cp_reply(ctrl, "250 Directory removed");
                    continue;
                }
            }
            cp_reply(ctrl, "550 Cannot remove directory");
        } else if (!strcmp(line, "RNFR")) {
            char ftp[256];
            if (norm_path(f.cwd, arg, ftp, sizeof(ftp)) == 0) {
                fs_path(ftp, f.rnfr, sizeof(f.rnfr));
                cp_reply(ctrl, "350 Ready for RNTO");
            } else {
                cp_reply(ctrl, "550 Bad path");
            }
        } else if (!strcmp(line, "RNTO")) {
            char ftp[256], psp[300];
            if (f.rnfr[0] && norm_path(f.cwd, arg, ftp, sizeof(ftp)) == 0) {
                fs_path(ftp, psp, sizeof(psp));
                if (pm_rename(f.rnfr, psp) == 0) {
                    f.rnfr[0] = 0;
                    cp_reply(ctrl, "250 Renamed");
                    continue;
                }
            }
            cp_reply(ctrl, "550 Rename failed");
        } else {
            cp_reply(ctrl, "502 Command not implemented");
        }
    }
    if (f.data_listen >= 0)
        pm_sock_close(f.data_listen);
}

int pm_ftp_serve(int listen_sock, const char *user, const char *pass, volatile int *stop)
{
    while (!*stop) {
        int c = pm_sock_accept_to(listen_sock, 200);
        if (c < 0)
            continue;
        session(c, user, pass);
        pm_sock_close(c);
    }
    return 0;
}

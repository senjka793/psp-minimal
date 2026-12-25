/* Network sockets for PSP Minimal: thin layer over sceNetInet.
 * Host tests replace the sceNet* functions with BSD/Winsock stubs. */
#include <string.h>
#include <pspkernel.h>
#include <psputility.h>
#include <psputility_netmodules.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <pspnet_resolver.h>
#include <pspwlan.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "pspmin.h"

/* 0 = not loaded, 1 = loading now, 2 = ready */
static volatile int net_inited;
static volatile int net_rc;

int pm_net_init(void)
{
    if (net_inited == 2)
        return 0;
    if (net_inited == 1) {
        /* the Wi-Fi check thread is loading the modules now: wait for it */
        for (int i = 0; i < 400 && net_inited == 1; i++)
            sceKernelDelayThread(50 * 1000);
        return net_inited == 2 ? 0 : net_rc;
    }
    net_inited = 1;
    sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON);
    sceUtilityLoadNetModule(PSP_NET_MODULE_INET);
    int r = sceNetInit(128 * 1024, 42, 4, 42, 4);
    if (r < 0) {
        pm_log("net.log", "sceNetInit rc=0x%08X", (unsigned)r);
        net_rc = r;
        net_inited = 0;
        return r;
    }
    sceNetInetInit();
    sceNetApctlInit(0x8000, 48);
    sceNetResolverInit();
    net_inited = 2;
    return 0;
}

static unsigned net_ms(void)
{
    return sceKernelGetSystemTimeLow() / 1000;
}

int pm_net_connect(void)
{
    if (sceWlanGetSwitchState() <= 0) {
        pm_log("net.log", "wlan switch is off");
        return -3;
    }
    {
        /* the shade check may have connected the console already */
        int st = 0;
        if (net_inited == 2 && sceNetApctlGetState(&st) == 0 && st == 4)
            return 0;
    }
    PmConfig cfg;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    int prof = pm_cfg_get_int(&cfg, "wifi_profile", 1);
    if (prof < 1 || prof > 9)
        prof = 1;

    unsigned t0 = net_ms();
    int r = sceNetApctlConnect(prof);
    if (r < 0) {
        pm_log("net.log", "apctl connect prof=%d rc=0x%08X", prof, (unsigned)r);
        return r;
    }
    int seen = 0, last = -1;
    for (int i = 0; i < 400; i++) {
        int st = 0;
        int gr = sceNetApctlGetState(&st);
        if (gr == 0 && st != last) {
            last = st;
            pm_log("net.log", "state %d after %u ms", st, net_ms() - t0);
        }
        if (gr == 0 && st == 4) {
            pm_log("net.log", "connected prof=%d in %u ms", prof, net_ms() - t0);
            return 0;
        }
        if (gr == 0 && st > 0)
            seen = 1;
        if (gr == 0 && seen && st == 0) {
            pm_log("net.log", "connect failed prof=%d after %u ms", prof, net_ms() - t0);
            return -4;
        }
        sceKernelDelayThread(100 * 1000);
    }
    pm_log("net.log", "connect timeout prof=%d seen=%d after %u ms", prof, seen, net_ms() - t0);
    return -2;
}

/* ---- Wi-Fi status for the control shade ----
 * The module load and the connect request run in a small worker thread, so the
 * shade stays smooth. The 10 s timeout counts from the moment the connect
 * request was sent, not from the moment the shade was opened. */
static volatile int wifi_req;     /* 0 none, 1 starting, 2 request sent, 3 failed */
static volatile int wifi_seen;    /* APCTL left the idle state */
static volatile unsigned int wifi_t_req;
static int wifi_prof;

static int wifi_worker(SceSize args, void *argp)
{
    (void)args;
    (void)argp;
    if (pm_net_init() < 0) {
        wifi_req = 3;
        sceKernelExitDeleteThread(0);
        return 0;
    }
    int r = sceNetApctlConnect(wifi_prof);
    if (r < 0) {
        /* already connecting or connected (the shade was reopened): not an error */
        int st = 0;
        if (sceNetApctlGetState(&st) == 0 && st > 0) {
            wifi_t_req = net_ms();
            wifi_seen = 1;
            wifi_req = 2;
        } else {
            pm_log("net.log", "wifi check: connect prof=%d rc=0x%08X", wifi_prof, (unsigned)r);
            wifi_req = 3;
        }
    } else {
        wifi_t_req = net_ms();
        wifi_req = 2;
    }
    sceKernelExitDeleteThread(0);
    return 0;
}

void pm_net_wifi_check_start(void)
{
    if (wifi_req == 1)
        return;   /* the previous start is still loading the modules */
    wifi_seen = 0;
    wifi_t_req = 0;
    wifi_req = 0;
    if (sceWlanGetSwitchState() <= 0)
        return;
    PmConfig cfg;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    wifi_prof = pm_cfg_get_int(&cfg, "wifi_profile", 1);
    if (wifi_prof < 1 || wifi_prof > 9)
        wifi_prof = 1;
    wifi_req = 1;
    SceUID th = sceKernelCreateThread("pm_wifi", wifi_worker, 0x25, 0x8000, 0, NULL);
    if (th < 0)
        wifi_req = 3;
    else
        sceKernelStartThread(th, 0, NULL);
}

int pm_net_wifi_check_poll(unsigned int elapsed_ms)
{
    if (sceWlanGetSwitchState() <= 0) {
        wifi_req = 0;
        return PM_WIFI_OFF;
    }
    int st = 0;
    if (net_inited == 2 && sceNetApctlGetState(&st) != 0)
        st = 0;
    if (st == 4)
        return PM_WIFI_CONNECTED;
    if (wifi_req == 3)
        return PM_WIFI_FAILED;
    if (st > 0)
        wifi_seen = 1;
    else if (wifi_seen && wifi_req == 2)
        return PM_WIFI_FAILED;   /* was connecting, then dropped */
    if (wifi_req == 2 && net_ms() - wifi_t_req >= 10000)
        return PM_WIFI_FAILED;
    if (wifi_req == 1 && elapsed_ms >= 15000)
        return PM_WIFI_FAILED;
    return PM_WIFI_CHECKING;
}

int pm_sock_connect(const char *host, int port)
{
    int rid = -1;
    char rbuf[1024];
    struct in_addr addr;
    if (sceNetResolverCreate(&rid, rbuf, sizeof(rbuf)) < 0)
        return -1;
    int rr = sceNetResolverStartNtoA(rid, host, &addr, 5, 2);
    sceNetResolverDelete(rid);
    if (rr < 0)
        return -1;

    int s = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1;
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    sa.sin_addr = addr;
    if (sceNetInetConnect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        sceNetInetClose(s);
        return -1;
    }
    return s;
}

int pm_sock_listen(int port)
{
    int s = sceNetInetSocket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return -1;
    int one = 1;
    sceNetInetSetsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    sa.sin_addr.s_addr = htonl(INADDR_ANY);
    if (sceNetInetBind(s, (struct sockaddr *)&sa, sizeof(sa)) < 0 ||
        sceNetInetListen(s, 4) < 0) {
        sceNetInetClose(s);
        return -1;
    }
    return s;
}

int pm_sock_accept_to(int listen_sock, int timeout_ms)
{
    SceNetInetPollfd pfd;
    pfd.fd = listen_sock;
    pfd.events = SCE_NET_INET_POLLIN;
    pfd.revents = 0;
    int r = sceNetInetPoll(&pfd, 1, timeout_ms);
    if (r <= 0)
        return -1;
    return sceNetInetAccept(listen_sock, NULL, NULL);
}

void pm_sock_close(int s)
{
    if (s >= 0)
        sceNetInetClose(s);
}

int pm_sock_send(int s, const void *buf, int len)
{
    const char *p = (const char *)buf;
    int off = 0;
    while (off < len) {
        int n = (int)sceNetInetSend(s, p + off, (size_t)(len - off), 0);
        if (n <= 0)
            return -1;
        off += n;
    }
    return 0;
}

int pm_sock_recv(int s, void *buf, int max, int timeout_ms)
{
    SceNetInetPollfd pfd;
    pfd.fd = s;
    pfd.events = SCE_NET_INET_POLLIN;
    pfd.revents = 0;
    int r = sceNetInetPoll(&pfd, 1, timeout_ms);
    if (r == 0)
        return 0;
    if (r < 0)
        return -1;
    int n = (int)sceNetInetRecv(s, buf, (size_t)max, 0);
    if (n <= 0)
        return -1;
    return n;
}

int pm_sock_local_port(int s)
{
    struct sockaddr_in sa;
    socklen_t len = sizeof(sa);
    memset(&sa, 0, sizeof(sa));
    if (sceNetInetGetsockname(s, (struct sockaddr *)&sa, &len) < 0)
        return -1;
    return (int)ntohs(sa.sin_port);
}

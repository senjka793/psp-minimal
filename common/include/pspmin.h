/* PSP Minimal - shared library for apps (user mode, PSPSDK). */
#ifndef PSPMIN_H
#define PSPMIN_H

#include <pspkernel.h>
#include <pspctrl.h>
#include <pspiofilemgr.h>

/* ---- paths on the memory stick ---- */
#define PM_ROOT            "ms0:/PSPMINIMAL"
#define PM_CONFIG_PATH     PM_ROOT "/config.cfg"
#define PM_PSPMENU_CFG     PM_ROOT "/pspmenu.cfg"
#define PM_OC_CFG          PM_ROOT "/oc.cfg"
#define PM_BOOT_CNT        PM_ROOT "/boot.cnt"
#define PM_RECOVERY_FLAG   PM_ROOT "/recovery.flag"
#define PM_CATALOG_PATH    PM_ROOT "/catalog.json"
#define PM_DOWNLOAD_DIR    PM_ROOT "/downloads"
#define PM_PLUGINS_TXT     "ms0:/SEPLUGINS/PLUGINS.TXT"
#define PM_ARK_SETTINGS    "ms0:/PSP/SAVEDATA/ARK_01234/SETTINGS.TXT"
#define PM_SCREENSHOT_DIR  "ms0:/PSP/SCREENSHOT"
#define PM_GAME_DIR        "ms0:/PSP/GAME"
#define PM_ISO_DIR         "ms0:/ISO"
#define PM_SAVEDATA_DIR    "ms0:/PSP/SAVEDATA"
#define PM_BACKUP_DIR      "ms0:/BACKUP"

/* ---- screen geometry ---- */
#define PM_STRIDE 512
#define PM_W      480
#define PM_H      272

/* ---- config: key=value text file, comments start with '#' ---- */
#define PM_CFG_SIZE 4096
typedef struct {
    char data[PM_CFG_SIZE];
    int  len;
    char path[128];
} PmConfig;

void pm_cfg_init(PmConfig *c, const char *path);
int  pm_cfg_load(PmConfig *c);
int  pm_cfg_save(const PmConfig *c);
int  pm_cfg_get_int(const PmConfig *c, const char *key, int def);
int  pm_cfg_get_str(const PmConfig *c, const char *key, char *out, int out_size);
void pm_cfg_set(PmConfig *c, const char *key, const char *value);
void pm_cfg_set_int(PmConfig *c, const char *key, int value);

/* ---- files ---- */
int  pm_exists(const char *path);
int  pm_is_dir(const char *path);
long pm_file_size(const char *path);
int  pm_mkdir(const char *path);
int  pm_read_file(const char *path, void *buf, int max);
int  pm_write_file(const char *path, const void *buf, int len);
int  pm_copy_file(const char *src, const char *dst, void (*progress)(long done, long total));
int  pm_remove(const char *path);
int  pm_rename(const char *from, const char *to);
const char *pm_basename(const char *path);
const char *pm_ext(const char *path);
int  pm_mkdirs(const char *path);
int  pm_copy_tree(const char *src, const char *dst);
int  pm_remove_tree(const char *path);

/* ---- small log file: ms0:/PSPMINIMAL/<file>, one line per call ---- */
void pm_log(const char *file, const char *fmt, ...);

/* ---- ARK-5 CFW settings (SETTINGS.TXT): option on/off ---- */
int  pm_ark_setting_set(const char *name, int on);
int  pm_ark_setting_get(const char *name, int def);

/* ---- SHA-256 / HMAC-SHA256 ---- */
typedef struct {
    unsigned int h[8];
    unsigned long long bits;
    unsigned char buf[64];
    int n;
} PmSha256;

void pm_sha256_init(PmSha256 *s);
void pm_sha256_update(PmSha256 *s, const void *data, unsigned int len);
void pm_sha256_final(PmSha256 *s, unsigned char out[32]);
void pm_sha256_hex(const unsigned char digest[32], char hex[65]);
int  pm_sha256_file(const char *path, char hex[65], void (*progress)(long done, long total));
void pm_hmac_sha256(const void *key, int key_len, const void *msg, int msg_len, unsigned char out[32]);

/* ---- graphics (software framebuffer, 32-bit, double buffered) ---- */
#define PM_RGBA(r, g, b, a) ((((unsigned int)(a)) << 24) | (((unsigned int)(b)) << 16) | (((unsigned int)(g)) << 8) | ((unsigned int)(r)))
#define PM_COLOR(r, g, b)   PM_RGBA(r, g, b, 255)

void pm_gfx_init(void);
/* software screen dim: 10..100 percent (used where the display driver is not available) */
void pm_gfx_set_dim(int percent);
/* read "brightness" from config.cfg and apply it (call once after pm_gfx_init) */
void pm_gfx_apply_saved_dim(void);
void pm_gfx_begin(unsigned int clear);
void pm_gfx_end(void);
void pm_gfx_rect(int x, int y, int w, int h, unsigned int color);
void pm_gfx_frame(int x, int y, int w, int h, unsigned int color);
void pm_gfx_panel(int x, int y, int w, int h, unsigned int fill, unsigned int border);
void pm_gfx_text(int x, int y, const char *s, unsigned int color);
void pm_gfx_text_scale(int x, int y, const char *s, unsigned int color, int scale);
void pm_gfx_text_right(int xr, int y, const char *s, unsigned int color);
int  pm_gfx_text_width(const char *s);
int  pm_gfx_text_width_scale(const char *s, int scale);
/* Draw text wrapped to max_w pixels, on UTF-8 boundaries and at spaces where
 * possible. Returns the number of lines drawn (at most max_lines). */
int  pm_gfx_text_wrap(int x, int y, const char *s, unsigned int color,
                      int max_w, int line_h, int max_lines);
/* draw a PM_COLOR image scaled to cover the rect (centre crop).
 * bright_percent 0..100 dims the image; transparent pixels are skipped. */
void pm_gfx_image_cover(int x, int y, int w, int h, const unsigned int *src,
                        int sw, int sh, int bright_percent);

/* ---- input ---- */
typedef struct {
    SceCtrlData pad;
    unsigned int pressed;   /* buttons that went down since the last poll */
    unsigned int released;  /* buttons that went up since the last poll */
} PmInput;

void pm_input_init(void);
void pm_input_poll(PmInput *in);
unsigned int pm_input_peek(void);

/* ---- control shade (L button): brightness, volume, battery, Wi-Fi, memory card, notices ----
 * Shared by all apps. Typical use in the app loop:
 *   pm_input_poll(&in);
 *   if (pm_shade_input(&shade, &in, NULL)) { pm_shade_frame(&shade); continue; }
 * (pm_shade_frame draws its own full screen; launcher draws pm_shade_panel over its screen) */
typedef struct PmShade {
    int open;
    int sel;                /* 0 = brightness, 1 = volume */
    unsigned int t0;        /* open time (slide animation) */
    int bright, vol;        /* values shown in the shade */
    int bat, charging;
    int wifi_sw;
    int wifi;               /* PM_WIFI_* */
    unsigned int wifi_t0;
    int mb_ok;
    long long mb;
    int nnotices, none;
    char notices[4][72];
    char msg[72];             /* notice text given by the app when opened */
    unsigned int wifi_retry;  /* retry time after PM_WIFI_FAILED */
    int hold_dir;             /* -1/1: LEFT/RIGHT is held, 0: not held */
    unsigned int hold_next;   /* next hold repeat time (ms) */
    int cfg_dirty;            /* brightness/volume changed, not saved yet */
    unsigned int cfg_t;       /* time of the last change (ms) */
} PmShade;

void pm_shade_init(PmShade *s);
/* Call every frame after pm_input_poll. Opens on L; returns 1 while the shade is open
 * (the app must skip its own keys). On the closing frame it returns 0 and clears
 * in->pressed / in->released, so the close key does not reach the app.
 * msg: optional text shown in notifications. */
int  pm_shade_input(PmShade *s, PmInput *in, const char *msg);
void pm_shade_panel(PmShade *s);   /* sliding panel only: call inside pm_gfx_begin/end */
void pm_shade_frame(PmShade *s);   /* full screen: begin, panel, end */

/* ---- CPU clock (PSP: 222..333 safe, above 333 via ARK) ---- */
void pm_power_set_cpu(int mhz);
int  pm_power_get_cpu(void);

/* ---- PNG image decode: 8-bit, non-interlaced (grey, RGB, palette, grey+alpha, RGBA) ----
 * Decodes one image at a time into a static pixel buffer (max 480x272).
 * Returns 0 ok; *w / *h get the image size. */
int  pm_png_decode_at(const char *path, long long offset, int size, int *w, int *h);
/* pixels of the last decoded image, PM_COLOR format (0 means transparent) */
const unsigned int *pm_png_pixels(void);

/* ---- language: "ru" or "en" ---- */
void pm_i18n_set(const char *code);
const char *pm_i18n_code(void);
const char *pm_t(const char *ru, const char *en);

/* ---- PLUGINS.TXT manager ---- */
#define PM_MAX_PLUGINS 32
typedef struct {
    char name[48];      /* file name without path */
    char runlevel[16];  /* game / vsh / pops */
    int  on;
} PmPlugin;

int  pm_plugins_load(void);                   /* returns count */
const PmPlugin *pm_plugins_get(int index);
int  pm_plugins_find(const char *name);       /* index or -1 */
void pm_plugins_set(int index, int on);
int  pm_plugins_save(void);

/* ---- game catalog (JSON from the user's server) ---- */
#define PM_MAX_CATALOG 32
typedef struct {
    char name[64];      /* title shown in the UI */
    char file[64];      /* file name on the server / after download */
    char url[200];      /* absolute http:// URL or path relative to the catalog */
    char sha256[65];    /* hex SHA-256 of the downloaded file ("" = no check) */
    unsigned int size;
    char target[48];    /* iso | zip-iso | zip-game */
} PmCatalogEntry;

int  pm_catalog_load(const char *json_path);  /* returns count or <0 */
const PmCatalogEntry *pm_catalog_get(int index);

/* ---- update package check: HMAC-SHA256 signature + SHA-256 ---- */
int  pm_update_verify(const char *manifest_path, char digest_hex[65]);

/* ---- ZIP unpack (stored + deflate, zlib) ---- */
int  pm_zip_extract_all(const char *zip_path, const char *dest_dir, void (*progress)(long done, long total));

/* ---- on-screen keyboard: returns 1 on OK, 0 on cancel ---- */
int  pm_text_input(const char *title, char *buf, int max_len);

/* ---- network: sockets (PSP: sceNetInet; host tests: BSD/Winsock) ---- */
int  pm_net_init(void);          /* load net modules and start inet (PSP); 0 ok or PSP error code */
/* Connect the Wi-Fi profile (index wifi_profile from config.cfg, default 1).
 * Returns 0 ok; a negative PSP error code from sceNetApctlConnect;
 * -2 timeout (40 s), -3 WLAN switch is off, -4 connection dropped. */
int  pm_net_connect(void);
/* Wi-Fi status for the control shade: non-blocking check started when the shade opens.
 * pm_net_wifi_check_start() first, then pm_net_wifi_check_poll(elapsed_ms) each frame. */
#define PM_WIFI_OFF       0   /* WLAN switch is off */
#define PM_WIFI_CHECKING  1   /* connecting / checking */
#define PM_WIFI_CONNECTED 2
#define PM_WIFI_FAILED    3   /* switch is on, but there is no connection */
void pm_net_wifi_check_start(void);
int  pm_net_wifi_check_poll(unsigned int elapsed_ms);
int  pm_sock_connect(const char *host, int port);
int  pm_sock_listen(int port);
int  pm_sock_accept_to(int listen_sock, int timeout_ms);
void pm_sock_close(int s);
int  pm_sock_send(int s, const void *buf, int len);
int  pm_sock_recv(int s, void *buf, int max, int timeout_ms); /* >0 data, 0 timeout, <0 closed/error */
int  pm_sock_local_port(int s);

/* ---- HTTP download with Range resume ----
 * tick: called about every 100 ms; returns 0 to continue, 1 to abort.
 * Returns 0 ok, -1 network/URL error, -2 bad HTTP answer, -3 aborted. */
int  pm_http_get(const char *url, const char *part_path, long *done, long *total,
                 int *http_code, int (*tick)(void));

/* ---- FTP client ----
 * Same return codes as pm_http_get (0 / -1 network / -2 server error / -3 aborted). */
int  pm_ftp_get(const char *host, int port, const char *user, const char *pass,
                const char *remote, const char *part_path, long *done, long *total,
                int (*tick)(void));
int  pm_ftp_put(const char *host, int port, const char *user, const char *pass,
                const char *remote, const char *local_path, int (*tick)(void));
int  pm_ftp_mkdir_path(const char *host, int port, const char *user, const char *pass,
                       const char *remote_dir);

/* ---- FTP server and web server: serve one client after another ---- */
int  pm_ftp_serve(int listen_sock, const char *user, const char *pass, volatile int *stop);
int  pm_http_serve(int listen_sock, volatile int *stop);

/* ---- WAV: PCM 16-bit only ---- */
typedef struct {
    SceUID fd;
    int rate, channels, bits;
    long data_off, data_size, pos;
} PmWav;

int  pm_wav_open(PmWav *w, const char *path);
int  pm_wav_read(PmWav *w, void *buf, int max_bytes);
void pm_wav_close(PmWav *w);

#endif

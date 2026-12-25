/* Minimal PNG decoder for PSP Minimal: 8-bit, non-interlaced.
 * Color types: 0 grey, 2 RGB, 3 palette, 4 grey+alpha, 6 RGBA.
 * The decoded image goes to a static pixel buffer (max 480x272). */
#include <string.h>
#include <pspiofilemgr.h>
#include "pspmin.h"
#include <zlib.h>

#define PNG_MAX_W 480
#define PNG_MAX_H 272
#define PNG_Z_MAX (384 * 1024)
#define PNG_RAW_MAX (PNG_MAX_H * (PNG_MAX_W * 4 + 1))

static unsigned char png_in[PNG_Z_MAX];      /* compressed IDAT stream */
static unsigned char png_raw[PNG_RAW_MAX];   /* inflated scanlines */
static unsigned int  png_pix[PNG_MAX_W * PNG_MAX_H];
static unsigned char png_pal[768];
static unsigned char png_trns[256];

const unsigned int *pm_png_pixels(void)
{
    return png_pix;
}

static unsigned int be32(const unsigned char *p)
{
    return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) |
           ((unsigned int)p[2] << 8) | (unsigned int)p[3];
}

static int read_full(SceUID fd, unsigned char *buf, int n)
{
    int got = 0;
    while (got < n) {
        int r = sceIoRead(fd, buf + got, n - got);
        if (r <= 0)
            return got;
        got += r;
    }
    return got;
}

static int paeth(int a, int b, int c)
{
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc)
        return a;
    if (pb <= pc)
        return b;
    return c;
}

/* Reads the PNG file at path/offset/size and decodes it. Returns 0 ok, -1 error. */
int pm_png_decode_at(const char *path, long long offset, int size, int *w, int *h)
{
    unsigned char sig[8], ch[8], hdr[13];
    int fw = 0, fh = 0, depth = 0, ctype = -1, inter = 0;
    int pal_len = 0, trns_len = 0;
    int zlen = 0, saw_ihdr = 0, done = 0;

    if (w) *w = 0;
    if (h) *h = 0;
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    if (offset > 0 && sceIoLseek(fd, (SceOff)offset, PSP_SEEK_SET) < 0) {
        sceIoClose(fd);
        return -1;
    }
    long left = size > 0 ? (long)size : 0x7FFFFFFFL;
    if (left < 33 || read_full(fd, sig, 8) != 8) {
        sceIoClose(fd);
        return -1;
    }
    left -= 8;
    static const unsigned char png_sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    if (memcmp(sig, png_sig, 8) != 0) {
        sceIoClose(fd);
        return -1;
    }

    while (!done && left >= 12) {
        if (read_full(fd, ch, 8) != 8)
            break;
        left -= 8;
        unsigned int len = be32(ch);
        if (len > 0x40000000u || (long)len + 4 > left)
            break;
        int is_idat = !memcmp(ch + 4, "IDAT", 4);
        int is_ihdr = !memcmp(ch + 4, "IHDR", 4);
        int is_plte = !memcmp(ch + 4, "PLTE", 4);
        int is_trns = !memcmp(ch + 4, "tRNS", 4);
        int is_iend = !memcmp(ch + 4, "IEND", 4);

        if (is_idat) {
            if ((int)len > PNG_Z_MAX - zlen)
                break;
            if (read_full(fd, png_in + zlen, (int)len) != (int)len)
                break;
            zlen += (int)len;
        } else if (is_ihdr) {
            if (len < 13 || read_full(fd, hdr, 13) != 13)
                break;
            fw = (int)be32(hdr);
            fh = (int)be32(hdr + 4);
            depth = hdr[8];
            ctype = hdr[9];
            inter = hdr[12];
            saw_ihdr = 1;
            if (len > 13 && sceIoLseek(fd, (long)(len - 13), PSP_SEEK_CUR) < 0)
                break;
        } else if (is_plte) {
            if (len <= sizeof(png_pal) && read_full(fd, png_pal, (int)len) == (int)len)
                pal_len = (int)len;
            else
                break;
        } else if (is_trns) {
            if (len <= sizeof(png_trns) && read_full(fd, png_trns, (int)len) == (int)len)
                trns_len = (int)len;
            else
                break;
        } else if (len > 0) {
            if (sceIoLseek(fd, (long)len, PSP_SEEK_CUR) < 0)
                break;
        }
        left -= (long)len;

        unsigned char crc[4];
        if (read_full(fd, crc, 4) != 4)
            break;
        left -= 4;
        if (is_iend) {
            done = 1;
            break;
        }
    }
    sceIoClose(fd);

    if (!saw_ihdr || zlen <= 0 || !done)
        return -1;
    if (fw <= 0 || fh <= 0 || fw > PNG_MAX_W || fh > PNG_MAX_H)
        return -1;
    if (depth != 8 || inter != 0)
        return -1;
    int channels;
    if (ctype == 0 || ctype == 3) channels = 1;
    else if (ctype == 2) channels = 3;
    else if (ctype == 4) channels = 2;
    else if (ctype == 6) channels = 4;
    else return -1;

    int rowbytes = fw * channels;
    int stride = rowbytes + 1;
    unsigned long need = (unsigned long)stride * (unsigned long)fh;
    if (need > sizeof(png_raw))
        return -1;

    uLongf dlen = (uLongf)need;
    if (uncompress(png_raw, &dlen, png_in, (uLong)zlen) != Z_OK || (unsigned long)dlen < need)
        return -1;

    int bpp = channels;
    unsigned char *prev = NULL;
    for (int y = 0; y < fh; y++) {
        unsigned char *row = png_raw + y * stride;
        unsigned char *cur = row + 1;
        int f = row[0];
        for (int i = 0; i < rowbytes; i++) {
            int a = i >= bpp ? cur[i - bpp] : 0;
            int b = prev ? prev[i] : 0;
            int c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            switch (f) {
            case 0: break;
            case 1: cur[i] = (unsigned char)(cur[i] + a); break;
            case 2: cur[i] = (unsigned char)(cur[i] + b); break;
            case 3: cur[i] = (unsigned char)(cur[i] + ((a + b) >> 1)); break;
            case 4: cur[i] = (unsigned char)(cur[i] + paeth(a, b, c)); break;
            default: return -1;
            }
        }
        unsigned int *out = png_pix + y * fw;
        for (int x = 0; x < fw; x++) {
            unsigned int r = 0, g = 0, bl = 0, al = 255;
            if (ctype == 0) {
                r = g = bl = cur[x];
            } else if (ctype == 2) {
                r = cur[x * 3]; g = cur[x * 3 + 1]; bl = cur[x * 3 + 2];
            } else if (ctype == 3) {
                int idx = cur[x];
                if (idx * 3 + 2 < pal_len) {
                    r = png_pal[idx * 3];
                    g = png_pal[idx * 3 + 1];
                    bl = png_pal[idx * 3 + 2];
                }
                if (idx < trns_len)
                    al = png_trns[idx];
            } else if (ctype == 4) {
                r = g = bl = cur[x * 2];
                al = cur[x * 2 + 1];
            } else { /* 6 */
                r = cur[x * 4]; g = cur[x * 4 + 1]; bl = cur[x * 4 + 2]; al = cur[x * 4 + 3];
            }
            out[x] = al ? PM_COLOR(r, g, bl) : 0u;
        }
        prev = cur;
    }
    if (w) *w = fw;
    if (h) *h = fh;
    return 0;
}

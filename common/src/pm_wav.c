/* WAV reader: RIFF/WAVE, PCM 16-bit, mono or stereo. */
#include <string.h>
#include <pspkernel.h>
#include <pspiofilemgr.h>
#include "pspmin.h"

static unsigned int rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static unsigned int rd16(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

int pm_wav_open(PmWav *w, const char *path)
{
    unsigned char h[12];
    memset(w, 0, sizeof(*w));
    w->fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (w->fd < 0)
        return -1;
    if (sceIoRead(w->fd, h, 12) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        pm_wav_close(w);
        return -1;
    }
    int got_fmt = 0;
    for (;;) {
        unsigned char ch[8];
        if (sceIoRead(w->fd, ch, 8) != 8)
            break;
        unsigned int size = rd32(ch + 4);
        long next = (long)sceIoLseek(w->fd, 0, PSP_SEEK_CUR) + (long)size + (long)(size & 1);
        if (!memcmp(ch, "fmt ", 4)) {
            unsigned char f[16];
            if (size < 16 || sceIoRead(w->fd, f, 16) != 16)
                break;
            if (rd16(f) != 1 || rd16(f + 14) != 16) {
                pm_wav_close(w);
                return -1;   /* not PCM 16-bit */
            }
            w->channels = (int)rd16(f + 2);
            w->rate = (int)rd32(f + 4);
            w->bits = 16;
            if (w->channels < 1 || w->channels > 2 || w->rate < 8000 || w->rate > 48000) {
                pm_wav_close(w);
                return -1;
            }
            got_fmt = 1;
        } else if (!memcmp(ch, "data", 4)) {
            if (!got_fmt) {
                pm_wav_close(w);
                return -1;
            }
            w->data_off = (long)sceIoLseek(w->fd, 0, PSP_SEEK_CUR);
            w->data_size = (long)size;
            w->pos = 0;
            return 0;
        }
        sceIoLseek(w->fd, next, PSP_SEEK_SET);
    }
    pm_wav_close(w);
    return -1;
}

int pm_wav_read(PmWav *w, void *buf, int max_bytes)
{
    if (w->fd < 0 || w->pos >= w->data_size)
        return 0;
    long left = w->data_size - w->pos;
    if (max_bytes > left)
        max_bytes = (int)left;
    int frame = w->channels * 2;
    max_bytes -= max_bytes % frame;
    if (max_bytes <= 0)
        return 0;
    sceIoLseek(w->fd, w->data_off + w->pos, PSP_SEEK_SET);
    int n = sceIoRead(w->fd, buf, max_bytes);
    if (n <= 0)
        return 0;
    w->pos += n;
    return n;
}

void pm_wav_close(PmWav *w)
{
    if (w->fd >= 0)
        sceIoClose(w->fd);
    w->fd = -1;
}

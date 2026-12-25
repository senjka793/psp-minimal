/* PSP Minimal - media player.
 * Audio: MP3 (sceMp3), OGG Vorbis (stb_vorbis, public domain), WAV PCM 16-bit.
 * Video: MP4 (sceMpeg, H.264 video; the audio track of MP4 is not decoded).
 * Files: ms0:/MUSIC/*.mp3|ogg|wav and ms0:/VIDEO/*.mp4 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <pspaudio.h>
#include <pspmp3.h>
#include <pspmpeg.h>
#include <psputility.h>
#include <psputility_modules.h>
#include "pspmin.h"
#include "../third_party/stb_vorbis.c"

PSP_MODULE_INFO("PSPMinMusic", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER | PSP_THREAD_ATTR_VFPU);

#define COL_BG     PM_COLOR(14, 17, 22)
#define COL_PANEL2 PM_COLOR(34, 44, 57)
#define COL_ACCENT PM_COLOR(0, 176, 255)
#define COL_TEXT   PM_COLOR(232, 238, 244)
#define COL_DIM    PM_COLOR(120, 132, 146)
#define COL_GOOD   PM_COLOR(70, 214, 140)
#define COL_WARN   PM_COLOR(255, 96, 96)

#define MAX_MEDIA 96
#define AUDIO_DIR  "ms0:/MUSIC"
#define VIDEO_DIR  "ms0:/VIDEO"

enum { ST_LIST, ST_PLAY, ST_MSG };
enum { T_MP3, T_OGG, T_WAV, T_MP4 };

typedef struct {
    char name[64];
    char path[160];
    int type;
} Media;

static Media media[MAX_MEDIA];
static int nmedia;
static int sel, top;
static int state = ST_LIST;
static int sel_type;
static char message[160];
static int msg_color;
static int cfg_volume = 20;
static int paused;
static unsigned int play_start;

static unsigned int now_ms(void) { return sceKernelGetSystemTimeLow() / 1000; }

static int audio_vol(void)
{
    int v = cfg_volume;
    if (v < 0) v = 0;
    if (v > 30) v = 30;
    return (PSP_AUDIO_VOLUME_MAX * v) / 30;
}

static void show_msg(const char *m, int color)
{
    strncpy(message, m, sizeof(message) - 1);
    message[sizeof(message) - 1] = 0;
    msg_color = color;
    state = ST_MSG;
}

static int type_of(const char *path)
{
    const char *e = pm_ext(path);
    if (!strcasecmp(e, "mp3")) return T_MP3;
    if (!strcasecmp(e, "ogg")) return T_OGG;
    if (!strcasecmp(e, "wav")) return T_WAV;
    return T_MP4;
}

static void scan_dir(const char *dir, int video)
{
    SceUID d = sceIoDopen(dir);
    if (d < 0)
        return;
    SceIoDirent de;
    while (nmedia < MAX_MEDIA && sceIoDread(d, &de) > 0) {
        if (de.d_stat.st_attr & FIO_SO_IFDIR)
            continue;
        const char *e = pm_ext(de.d_name);
        int ok = video ? !strcasecmp(e, "mp4")
                       : (!strcasecmp(e, "mp3") || !strcasecmp(e, "ogg") || !strcasecmp(e, "wav"));
        if (!ok)
            continue;
        Media *m = &media[nmedia++];
        strncpy(m->name, de.d_name, sizeof(m->name) - 1);
        m->name[sizeof(m->name) - 1] = 0;
        snprintf(m->path, sizeof(m->path), "%s/%s", dir, de.d_name);
        m->type = type_of(m->path);
    }
    sceIoDclose(d);
}

/* ---------------- playback: WAV / OGG ---------------- */
static void stop_poll_wait(void)
{
    /* small pause so the CPU is not busy in tight loops */
    sceDisplayWaitVblankStart();
}

/* Plays WAV or OGG. Returns 0 at the end, 1 when the user stops. */
static int play_audio_stream(const char *path, int type)
{
    PmWav w;
    stb_vorbis *v = NULL;
    int rate = 0, ch = 1;
    if (type == T_WAV) {
        if (pm_wav_open(&w, path) < 0) {
            show_msg(pm_t("WAV не открыт: нужен PCM 16 бит.", "WAV not opened: PCM 16-bit required."), COL_WARN);
            return 1;
        }
        rate = w.rate;
        ch = w.channels;
    } else {
        int err = 0;
        v = stb_vorbis_open_filename(path, &err, NULL);
        if (!v) {
            show_msg(pm_t("OGG не открыт: файл повреждён.", "OGG not opened: broken file."), COL_WARN);
            return 1;
        }
        stb_vorbis_info info = stb_vorbis_get_info(v);
        rate = (int)info.sample_rate;
        ch = info.channels > 1 ? 2 : 1;
    }
    if (rate < 8000 || rate > 48000)
        rate = 44100;
    if (sceAudioSRCChReserve(1024, rate, 2) < 0) {
        if (v)
            stb_vorbis_close(v);
        else
            pm_wav_close(&w);
        show_msg(pm_t("Аудиоканал занят.", "Audio channel busy."), COL_WARN);
        return 1;
    }

    static short pcm[2048];
    int stop = 0;
    paused = 0;
    play_start = now_ms();
    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START)) {
            stop = 1;
            break;
        }
        if (in.pressed & PSP_CTRL_CROSS)
            paused = !paused;
        if (in.pressed & PSP_CTRL_UP) {
            cfg_volume = cfg_volume >= 30 ? 30 : cfg_volume + 1;
            sceAudioSRCChRelease();
            sceAudioSRCChReserve(1024, rate, 2);
        }
        if (in.pressed & PSP_CTRL_DOWN) {
            cfg_volume = cfg_volume <= 0 ? 0 : cfg_volume - 1;
            sceAudioSRCChRelease();
            sceAudioSRCChReserve(1024, rate, 2);
        }
        if (paused) {
            sceDisplayWaitVblankStart();
            continue;
        }
        int frames = 0;
        if (type == T_WAV) {
            int bytes = pm_wav_read(&w, pcm, ch == 1 ? 2048 : 4096);
            frames = bytes / (2 * ch);
            if (frames <= 0)
                break;
            if (ch == 1) {
                for (int i = frames - 1; i >= 0; i--) {
                    pcm[i * 2] = pcm[i];
                    pcm[i * 2 + 1] = pcm[i];
                }
            }
        } else {
            frames = stb_vorbis_get_samples_short_interleaved(v, ch, pcm, 2048);
            if (frames <= 0)
                break;
            if (ch == 1) {
                for (int i = frames - 1; i >= 0; i--) {
                    pcm[i * 2] = pcm[i];
                    pcm[i * 2 + 1] = pcm[i];
                }
            }
        }
        if (frames < 1024)
            memset(pcm + frames * 2, 0, (size_t)(1024 - frames) * 4);
        sceAudioSRCOutputBlocking(audio_vol(), pcm);
        if (frames < 1024)
            break;
    }
    sceAudioSRCChRelease();
    if (v)
        stb_vorbis_close(v);
    else
        pm_wav_close(&w);
    state = ST_LIST;
    return stop;
}

/* ---------------- playback: MP3 ---------------- */
static unsigned char mp3_buf[16 * 1024] __attribute__((aligned(64)));
static unsigned char mp3_pcm[16 * 1152] __attribute__((aligned(64)));

static int mp3_fill(int fd, int handle)
{
    unsigned char *dst;
    SceInt32 towrite;
    SceInt32 pos;
    if (sceMp3GetInfoToAddStreamData(handle, &dst, &towrite, &pos) < 0)
        return 0;
    sceIoLseek32(fd, pos, PSP_SEEK_SET);
    int rd = sceIoRead(fd, dst, (unsigned int)towrite);
    if (rd <= 0)
        return 0;
    sceMp3NotifyAddStreamData(handle, rd);
    return 1;
}

static void play_mp3(const char *path)
{
    if (sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC) < 0 ||
        sceUtilityLoadModule(PSP_MODULE_AV_MP3) < 0) {
        show_msg(pm_t("Модуль MP3 не загружен.", "MP3 module not loaded."), COL_WARN);
        return;
    }
    int fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) {
        show_msg(pm_t("Файл не открыт.", "File not opened."), COL_WARN);
        return;
    }
    if (sceMp3InitResource() < 0) {
        sceIoClose(fd);
        show_msg(pm_t("Ошибка MP3.", "MP3 error."), COL_WARN);
        return;
    }
    SceMp3InitArg a;
    a.mp3StreamStart = 0;
    a.mp3StreamEnd = sceIoLseek32(fd, 0, PSP_SEEK_END);
    a.mp3Buf = mp3_buf;
    a.mp3BufSize = sizeof(mp3_buf);
    a.pcmBuf = mp3_pcm;
    a.pcmBufSize = sizeof(mp3_pcm);
    int handle = sceMp3ReserveMp3Handle(&a);
    if (handle < 0) {
        sceMp3TermResource();
        sceIoClose(fd);
        show_msg(pm_t("Ошибка MP3.", "MP3 error."), COL_WARN);
        return;
    }
    mp3_fill(fd, handle);
    if (sceMp3Init(handle) < 0) {
        sceMp3ReleaseMp3Handle(handle);
        sceMp3TermResource();
        sceIoClose(fd);
        show_msg(pm_t("Ошибка MP3.", "MP3 error."), COL_WARN);
        return;
    }
    int rate = sceMp3GetSamplingRate(handle);
    int nch = sceMp3GetMp3ChannelNum(handle);
    if (rate <= 0) rate = 44100;
    if (nch <= 0 || nch > 2) nch = 2;
    int channel = -1, last_decoded = -1;
    paused = 0;
    play_start = now_ms();
    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START))
            break;
        if (in.pressed & PSP_CTRL_CROSS)
            paused = !paused;
        if (in.pressed & PSP_CTRL_UP)
            cfg_volume = cfg_volume >= 30 ? 30 : cfg_volume + 1;
        if (in.pressed & PSP_CTRL_DOWN)
            cfg_volume = cfg_volume <= 0 ? 0 : cfg_volume - 1;
        if (paused) {
            sceDisplayWaitVblankStart();
            continue;
        }
        if (sceMp3CheckStreamDataNeeded(handle) > 0)
            mp3_fill(fd, handle);
        short *buf = NULL;
        int bytes = 0;
        for (int tries = 0; tries < 2; tries++) {
            bytes = sceMp3Decode(handle, &buf);
            if (bytes > 0)
                break;
            if (sceMp3CheckStreamDataNeeded(handle) <= 0)
                break;
            if (!mp3_fill(fd, handle))
                break;
        }
        if (bytes == 0 || (unsigned int)bytes == 0x80671402u)
            break;
        if (bytes < 0)
            break;
        if (channel < 0 || last_decoded != bytes) {
            if (channel >= 0)
                sceAudioSRCChRelease();
            channel = sceAudioSRCChReserve(bytes / (2 * nch), rate, nch);
            last_decoded = bytes;
            if (channel < 0)
                break;
        }
        sceAudioSRCOutputBlocking(audio_vol(), buf);
    }
    if (channel >= 0)
        sceAudioSRCChRelease();
    sceMp3ReleaseMp3Handle(handle);
    sceMp3TermResource();
    sceIoClose(fd);
    state = ST_LIST;
}

/* ---------------- playback: MP4 (sceMpeg, video only) ---------------- */
static unsigned int __attribute__((aligned(64))) vid_fb[512 * 272];
static int mpeg_fd = -1;

static SceInt32 mpeg_ring_cb(void *data, SceInt32 packets, void *param)
{
    (void)param;
    if (mpeg_fd < 0)
        return 0;
    return sceIoRead(mpeg_fd, data, (unsigned int)packets * 2048u);
}

static void play_mp4(const char *path)
{
    if (sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC) < 0 ||
        sceUtilityLoadModule(PSP_MODULE_AV_MPEGBASE) < 0) {
        show_msg(pm_t("Модуль MP4 не загружен.", "MP4 module not loaded."), COL_WARN);
        return;
    }
    mpeg_fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (mpeg_fd < 0) {
        show_msg(pm_t("Файл не открыт.", "File not opened."), COL_WARN);
        return;
    }
    int res = 0;   /* 0 = ok, else error text code */
    if (sceMpegInit() < 0) {
        res = 1;
    }
    int packets = 512;
    int ring_size = sceMpegRingbufferQueryMemSize(packets);
    int mpeg_size = sceMpegQueryMemSize(0);
    void *ring_mem = NULL, *mpeg_mem = NULL;
    SceMpegRingbuffer rb;
    SceMpeg mpeg = 0;
    SceMpegStream *stream = NULL;
    u8 *es = NULL;
    SceMpegAu au;
    if (!res) {
        ring_mem = malloc((size_t)ring_size);
        mpeg_mem = malloc((size_t)mpeg_size);
        if (!ring_mem || !mpeg_mem || ring_size <= 0 || mpeg_size <= 0) {
            res = 1;
        }
    }
    if (!res) {
        memset(&rb, 0, sizeof(rb));
        if (sceMpegRingbufferConstruct(&rb, packets, ring_mem, ring_size, mpeg_ring_cb, NULL) < 0)
            res = 1;
    }
    if (!res) {
        if (sceMpegCreate(&mpeg, mpeg_mem, mpeg_size, &rb, 512, 0, 0) < 0)
            res = 1;
    }
    if (!res) {
        u8 hdr[0x10000];
        sceIoLseek(mpeg_fd, 0, PSP_SEEK_SET);
        int n = sceIoRead(mpeg_fd, hdr, sizeof(hdr));
        SceInt32 offset = 0, stream_size = 0;
        if (n <= 0 || sceMpegQueryStreamOffset(&mpeg, hdr, &offset) < 0 ||
            sceMpegQueryStreamSize(hdr, &stream_size) < 0) {
            res = 2;
        } else {
            sceIoLseek(mpeg_fd, offset, PSP_SEEK_SET);
            rb.pData = ring_mem;
            sceMpegRingbufferPut(&rb, packets, 8);
            stream = sceMpegRegistStream(&mpeg, 0, 0);
            es = (u8 *)sceMpegMallocAvcEsBuf(&mpeg);
            if (!stream || !es || sceMpegInitAu(&mpeg, es, &au) < 0)
                res = 2;
        }
    }
    if (!res) {
        SceMpegAvcMode mode;
        mode.iUnk0 = -1;
        mode.iPixelFormat = SCE_MPEG_AVC_FORMAT_8888;
        sceMpegAvcDecodeMode(&mpeg, &mode);
        memset(vid_fb, 0, sizeof(vid_fb));
        sceDisplaySetFrameBuf(vid_fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_IMMEDIATE);
        SceInt32 init = 0;
        paused = 0;
        for (;;) {
            PmInput in;
            pm_input_poll(&in);
            if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START))
                break;
            if (in.pressed & PSP_CTRL_CROSS)
                paused = !paused;
            if (paused) {
                sceDisplayWaitVblankStart();
                continue;
            }
            int r = sceMpegGetAvcAu(&mpeg, stream, &au, NULL);
            if (r < 0)
                break;
            r = sceMpegAvcDecode(&mpeg, &au, 512, vid_fb, &init);
            if (r < 0)
                break;
            sceDisplayWaitVblankStart();
            sceDisplayWaitVblankStart();
        }
        init = 0;
        sceDisplaySetFrameBuf(vid_fb, 512, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_IMMEDIATE);
    }
    if (mpeg && stream)
        sceMpegUnRegistStream(mpeg, stream);
    if (mpeg && es)
        sceMpegFreeAvcEsBuf(&mpeg, es);
    if (mpeg)
        sceMpegDelete(&mpeg);
    if (ring_mem)
        sceMpegRingbufferDestruct(&rb);
    sceMpegFinish();
    free(ring_mem);
    free(mpeg_mem);
    sceIoClose(mpeg_fd);
    mpeg_fd = -1;
    pm_gfx_init();
    if (res == 1)
        show_msg(pm_t("MP4: ошибка декодера.", "MP4: decoder error."), COL_WARN);
    else if (res == 2)
        show_msg(pm_t("MP4: формат не поддерживается (нужен H.264).", "MP4: format not supported (H.264 required)."), COL_WARN);
    else
        state = ST_LIST;
}

/* ---------------- screens ---------------- */
static void draw(void)
{
    pm_gfx_begin(COL_BG);
    if (state == ST_LIST) {
        pm_gfx_text(10, 20, pm_t("МУЗЫКА И ВИДЕО", "MUSIC AND VIDEO"), COL_ACCENT);
        char vb[40];
        snprintf(vb, sizeof(vb), pm_t("ГРОМКОСТЬ %d/30", "VOLUME %d/30"), cfg_volume);
        pm_gfx_text_right(470, 20, vb, COL_DIM);
        if (sel < top) top = sel;
        if (sel > top + 10) top = sel - 10;
        for (int i = top; i < nmedia && i < top + 11; i++) {
            int y = 46 + (i - top) * 19;
            if (i == sel)
                pm_gfx_rect(6, y - 4, PM_W - 12, 18, COL_PANEL2);
            const char *tag = media[i].type == T_MP4 ? "MP4" : "AUD";
            pm_gfx_text(12, y, tag, media[i].type == T_MP4 ? COL_WARN : COL_ACCENT);
            pm_gfx_text(50, y, media[i].name, i == sel ? COL_TEXT : COL_DIM);
        }
        if (!nmedia)
            pm_gfx_text(12, 54, pm_t("Нет файлов: ms0:/MUSIC (mp3, ogg, wav) и ms0:/VIDEO (mp4)",
                                     "No files: ms0:/MUSIC (mp3, ogg, wav) and ms0:/VIDEO (mp4)"), COL_DIM);
        pm_gfx_text(10, PM_H - 18, pm_t("X - ИГРАТЬ   START - ВЫХОД   MP4 - БЕЗ ЗВУКА",
                                        "X - PLAY   START - EXIT   MP4 - NO SOUND"), COL_DIM);
    } else if (state == ST_MSG) {
        pm_gfx_panel(20, 84, 440, 104, COL_PANEL2, msg_color);
        char tmp[160];
        strncpy(tmp, message, sizeof(tmp) - 1);
        tmp[sizeof(tmp) - 1] = 0;
        int len = (int)strlen(tmp);
        for (int i = 0; i < 3 && i * 48 < len; i++) {
            char l[50];
            strncpy(l, tmp + i * 48, 48);
            l[48] = 0;
            pm_gfx_text(32, 100 + i * 18, l, COL_TEXT);
        }
        pm_gfx_text(32, 168, pm_t("X - ЗАКРЫТЬ", "X - CLOSE"), COL_DIM);
    }
    pm_gfx_end();
}

int main(int argc, char *argv[])
{
    (void)argc; (void)argv;
    pm_gfx_init();
    pm_gfx_apply_saved_dim();
    pm_input_init();
    PmShade shade;
    pm_shade_init(&shade);
    PmConfig cfg;
    pm_cfg_init(&cfg, PM_CONFIG_PATH);
    pm_cfg_load(&cfg);
    char lang[8] = "ru";
    pm_cfg_get_str(&cfg, "lang", lang, sizeof(lang));
    pm_i18n_set(lang);
    cfg_volume = pm_cfg_get_int(&cfg, "volume", 20);
    scan_dir(AUDIO_DIR, 0);
    scan_dir(VIDEO_DIR, 1);

    for (;;) {
        PmInput in;
        pm_input_poll(&in);
        if (pm_shade_input(&shade, &in, NULL)) {
            pm_shade_frame(&shade);
            continue;
        }
        if (state == ST_MSG) {
            if (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE))
                state = ST_LIST;
        } else if (state == ST_LIST) {
            if (in.pressed & PSP_CTRL_UP) sel = (sel + nmedia - 1) % (nmedia ? nmedia : 1);
            if (in.pressed & PSP_CTRL_DOWN) sel = (sel + 1) % (nmedia ? nmedia : 1);
            if ((in.pressed & PSP_CTRL_CROSS) && nmedia > 0) {
                sel_type = media[sel].type;
                int v0 = cfg_volume;
                if (sel_type == T_MP4) {
                    play_mp4(media[sel].path);
                } else if (sel_type == T_MP3) {
                    play_mp3(media[sel].path);
                } else {
                    play_audio_stream(media[sel].path, sel_type);
                }
                if (cfg_volume != v0) {
                    pm_cfg_set_int(&cfg, "volume", cfg_volume);
                    pm_cfg_save(&cfg);
                }
            }
            if (in.pressed & PSP_CTRL_START)
                break;
        }
        if (state != ST_PLAY)
            draw();
        sceDisplayWaitVblankStart();
        (void)play_start;
        (void)stop_poll_wait;
    }
    sceKernelExitGame();
    return 0;
}

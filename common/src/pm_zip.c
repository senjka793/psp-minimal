/* ZIP unpack: stored (0) and deflate (8), with zlib raw inflate. */
#include <string.h>
#include <stdio.h>
#include <zlib.h>
#include "pspmin.h"

static unsigned short rd16(const unsigned char *p) { return (unsigned short)(p[0] | (p[1] << 8)); }
static unsigned int rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) | ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static int unsafe_name(const char *n)
{
    if (n[0] == '/' || strstr(n, ".."))
        return 1;
    if (n[0] && n[1] == ':')
        return 1;
    return 0;
}

static int extract_one(SceUID zf, unsigned int off, const char *name, const char *dest_dir,
                       unsigned int comp_size, unsigned int uncomp_size, int method,
                       void (*progress)(long, long))
{
    unsigned char lh[30];
    unsigned char in[16 * 1024];
    unsigned char out[32 * 1024];
    char path[320];
    snprintf(path, sizeof(path), "%s/%s", dest_dir, name);
    if (uncomp_size > 512u * 1024 * 1024)
        return -1;
    if (sceIoLseek(zf, off, PSP_SEEK_SET) != (SceOff)off)
        return -1;
    if (sceIoRead(zf, lh, 30) != 30)
        return -1;
    unsigned int data_off = off + 30 + rd16(lh + 26) + rd16(lh + 28);

    /* create parent folders ("A/B/C.txt") */
    for (char *p = path; *p; p++) {
        if (*p == '/' && p > path + 3) {
            char save = *p;
            *p = 0;
            sceIoMkdir(path, 0777);
            *p = save;
        }
    }

    SceUID of = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (of < 0)
        return -1;
    int r = 0;
    if (method == 0) {
        sceIoLseek(zf, data_off, PSP_SEEK_SET);
        unsigned int left = comp_size;
        while (left > 0) {
            int want = left > sizeof(in) ? (int)sizeof(in) : (int)left;
            int n = sceIoRead(zf, in, want);
            if (n <= 0) { r = -1; break; }
            if (sceIoWrite(of, in, n) != n) { r = -1; break; }
            left -= (unsigned int)n;
            if (progress) progress((long)comp_size - (long)left, (long)comp_size);
        }
    } else if (method == 8) {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            sceIoClose(of);
            return -1;
        }
        sceIoLseek(zf, data_off, PSP_SEEK_SET);
        unsigned int left = comp_size;
        int zr = Z_OK;
        while (zr != Z_STREAM_END) {
            if (zs.avail_in == 0 && left > 0) {
                int want = left > sizeof(in) ? (int)sizeof(in) : (int)left;
                int n = sceIoRead(zf, in, want);
                if (n <= 0) { r = -1; break; }
                left -= (unsigned int)n;
                zs.next_in = in;
                zs.avail_in = (uInt)n;
                if (progress) progress((long)comp_size - (long)left, (long)comp_size);
            }
            zs.next_out = out;
            zs.avail_out = sizeof(out);
            zr = inflate(&zs, Z_NO_FLUSH);
            if (zr != Z_OK && zr != Z_STREAM_END) { r = -1; break; }
            unsigned int have = sizeof(out) - zs.avail_out;
            if (have && sceIoWrite(of, out, (int)have) != (int)have) { r = -1; break; }
            if (zs.avail_in == 0 && left == 0 && zr == Z_OK && have == 0) { r = -1; break; }
        }
        inflateEnd(&zs);
    } else {
        r = -1;
    }
    sceIoClose(of);
    if (r < 0)
        sceIoRemove(path);
    return r;
}

int pm_zip_extract_all(const char *zip_path, const char *dest_dir, void (*progress)(long done, long total))
{
    unsigned char tail[66 * 1024];
    unsigned char cd[46];
    SceUID zf = sceIoOpen(zip_path, PSP_O_RDONLY, 0);
    if (zf < 0)
        return -1;
    long fsize = pm_file_size(zip_path);
    if (fsize < 22) {
        sceIoClose(zf);
        return -1;
    }
    int tail_len = fsize > (long)sizeof(tail) - 1 ? (int)sizeof(tail) - 1 : (int)fsize;
    sceIoLseek(zf, fsize - tail_len, PSP_SEEK_SET);
    if (sceIoRead(zf, tail, tail_len) != tail_len) {
        sceIoClose(zf);
        return -1;
    }
    int eocd = -1;
    for (int i = tail_len - 22; i >= 0; i--) {
        if (rd32(tail + i) == 0x06054b50u) { eocd = i; break; }
    }
    if (eocd < 0) {
        sceIoClose(zf);
        return -1;
    }
    unsigned int count = rd16(tail + eocd + 10);
    unsigned int cd_off = rd32(tail + eocd + 16);
    sceIoMkdir(dest_dir, 0777);
    unsigned int pos = cd_off;
    int done = 0, failed = 0;
    for (unsigned int i = 0; i < count; i++) {
        if (sceIoLseek(zf, pos, PSP_SEEK_SET) != (SceOff)pos)
            break;
        if (sceIoRead(zf, cd, 46) != 46 || rd32(cd) != 0x02014b50u)
            break;
        int method = rd16(cd + 10);
        unsigned int comp_size = rd32(cd + 20);
        unsigned int uncomp_size = rd32(cd + 24);
        int name_len = rd16(cd + 28);
        int extra_len = rd16(cd + 30);
        int comment_len = rd16(cd + 32);
        unsigned int local_off = rd32(cd + 42);
        if (name_len <= 0 || name_len >= 240)
            break;
        char name[240];
        if (sceIoRead(zf, name, name_len) != name_len)
            break;
        name[name_len] = 0;
        pos += 46 + name_len + extra_len + comment_len;
        if (name[name_len - 1] == '/') {
            char dir[320];
            snprintf(dir, sizeof(dir), "%s/%s", dest_dir, name);
            sceIoMkdir(dir, 0777);
            continue;
        }
        if (unsafe_name(name) || extract_one(zf, local_off, name, dest_dir, comp_size, uncomp_size, method, progress) < 0)
            failed++;
        else
            done++;
    }
    sceIoClose(zf);
    return failed ? -2 : done;
}

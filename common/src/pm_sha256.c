/* SHA-256 and HMAC-SHA256 (FIPS 180-4, RFC 2104). */
#include <string.h>
#include "pspmin.h"

static const unsigned int K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(PmSha256 *s, const unsigned char *p)
{
    unsigned int w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = ((unsigned int)p[i * 4] << 24) | ((unsigned int)p[i * 4 + 1] << 16) |
               ((unsigned int)p[i * 4 + 2] << 8) | (unsigned int)p[i * 4 + 3];
    for (i = 16; i < 64; i++) {
        unsigned int s0 = ROTR(w[i - 15], 7) ^ ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        unsigned int s1 = ROTR(w[i - 2], 17) ^ ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        unsigned int S1 = ROTR(e, 6) ^ ROTR(e, 11) ^ ROTR(e, 25);
        unsigned int ch = (e & f) ^ (~e & g);
        unsigned int t1 = h + S1 + ch + K[i] + w[i];
        unsigned int S0 = ROTR(a, 2) ^ ROTR(a, 13) ^ ROTR(a, 22);
        unsigned int mj = (a & b) ^ (a & c) ^ (b & c);
        unsigned int t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

void pm_sha256_init(PmSha256 *s)
{
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u; s->h[2] = 0x3c6ef372u; s->h[3] = 0xa54ff53au;
    s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu; s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    s->bits = 0;
    s->n = 0;
}

void pm_sha256_update(PmSha256 *s, const void *data, unsigned int len)
{
    const unsigned char *p = (const unsigned char *)data;
    s->bits += (unsigned long long)len * 8;
    while (len > 0) {
        int take = 64 - s->n;
        if ((unsigned int)take > len)
            take = (int)len;
        memcpy(s->buf + s->n, p, take);
        s->n += take;
        p += take;
        len -= (unsigned int)take;
        if (s->n == 64) {
            sha256_block(s, s->buf);
            s->n = 0;
        }
    }
}

void pm_sha256_final(PmSha256 *s, unsigned char out[32])
{
    unsigned char pad[72];
    unsigned long long bits = s->bits;
    int padlen, i;
    padlen = (s->n < 56) ? (56 - s->n) : (120 - s->n);
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    for (i = 0; i < 8; i++)
        pad[padlen + i] = (unsigned char)(bits >> (56 - 8 * i));
    pm_sha256_update(s, pad, (unsigned int)(padlen + 8));
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(s->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(s->h[i]);
    }
}

void pm_sha256_hex(const unsigned char digest[32], char hex[65])
{
    static const char d[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        hex[i * 2] = d[digest[i] >> 4];
        hex[i * 2 + 1] = d[digest[i] & 15];
    }
    hex[64] = 0;
}

int pm_sha256_file(const char *path, char hex[65], void (*progress)(long done, long total))
{
    static unsigned char buf[32 * 1024];
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return -1;
    long total = pm_file_size(path);
    long done = 0;
    PmSha256 s;
    unsigned char dg[32];
    pm_sha256_init(&s);
    for (;;) {
        int n = sceIoRead(fd, buf, sizeof(buf));
        if (n < 0) {
            sceIoClose(fd);
            return -1;
        }
        if (n == 0)
            break;
        pm_sha256_update(&s, buf, (unsigned int)n);
        done += n;
        if (progress)
            progress(done, total);
    }
    sceIoClose(fd);
    pm_sha256_final(&s, dg);
    pm_sha256_hex(dg, hex);
    return 0;
}

void pm_hmac_sha256(const void *key, int key_len, const void *msg, int msg_len, unsigned char out[32])
{
    unsigned char k[64], pad[64], inner[32];
    PmSha256 s;
    int i;
    memset(k, 0, sizeof(k));
    if (key_len > 64) {
        pm_sha256_init(&s);
        pm_sha256_update(&s, key, (unsigned int)key_len);
        pm_sha256_final(&s, k);
    } else {
        memcpy(k, key, (unsigned int)key_len);
    }
    for (i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    pm_sha256_init(&s);
    pm_sha256_update(&s, pad, 64);
    pm_sha256_update(&s, msg, (unsigned int)msg_len);
    pm_sha256_final(&s, inner);
    for (i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    pm_sha256_init(&s);
    pm_sha256_update(&s, pad, 64);
    pm_sha256_update(&s, inner, 32);
    pm_sha256_final(&s, out);
}

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal
 *
 * ChaCha20-Poly1305 for processors like the R5000, where the clear code of Monocypher takes most of the
 * time of a picture. The result is the same as that of Monocypher's crypto_aead_write(),
 * with a nonce of zeros, and secure_test() compares the two. Everything else stays with Monocypher.
 *
 * Nothing here branches on a secret or uses one as an index, so that the time it takes tells nothing.
 *
 * C89 plus "long long". It is fastest if the data starts at a multiple of 4.
 */
#include <string.h>
#include "cipher.h"

typedef unsigned char u8;
typedef unsigned int u32;       /* 32 bits on every IRIX ABI */
typedef unsigned long long u64;

#define ROT(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define LOAD(p) ((u32)(p)[0] | (u32)(p)[1] << 8 | (u32)(p)[2] << 16 | (u32)(p)[3] << 24)
#define STORE(p, v) ((p)[0] = (u8)(v), (p)[1] = (u8)((v) >> 8), (p)[2] = (u8)((v) >> 16), (p)[3] = (u8)((v) >> 24))
#define SWAP(x) ((x) << 24 | ((x) & 0xff00) << 8 | ((x) >> 8 & 0xff00) | (x) >> 24)

/* ---- ChaCha ---- */

#define QUARTER(a, b, c, d) \
    a += b; d ^= a; d = ROT(d, 16); c += d; b ^= c; b = ROT(b, 12); \
    a += b; d ^= a; d = ROT(d, 8); c += d; b ^= c; b = ROT(b, 7)

static void block(const u32 key[8], u32 count, u32 o[16])
{
    u32 a = 0x61707865, b = 0x3320646e, c = 0x79622d32, d = 0x6b206574;
    u32 e = key[0], f = key[1], g = key[2], h = key[3], i = key[4], j = key[5], k = key[6], l = key[7];
    u32 m = count, n = 0, p = 0, q = 0;
    int rounds;

    for (rounds = 20; rounds > 0; rounds -= 2) {
        QUARTER(a, e, i, m); QUARTER(b, f, j, n); QUARTER(c, g, k, p); QUARTER(d, h, l, q);
        QUARTER(a, f, k, q); QUARTER(b, g, l, m); QUARTER(c, h, i, n); QUARTER(d, e, j, p);
    }
    o[0] = a + 0x61707865; o[1] = b + 0x3320646e; o[2] = c + 0x79622d32; o[3] = d + 0x6b206574;
    o[4] = e + key[0]; o[5] = f + key[1]; o[6] = g + key[2]; o[7] = h + key[3];
    o[8] = i + key[4]; o[9] = j + key[5]; o[10] = k + key[6]; o[11] = l + key[7];
    o[12] = m + count; o[13] = n; o[14] = p; o[15] = q;
}

static void encrypt_or_decrypt(const u32 key[8], u8 *out, const u8 *in, int n)
{
    u32 o[16], count = 1, w;
    u8 rest[64];
    int i;

    for (; n >= 64; n -= 64, in += 64, out += 64) {
        block(key, count++, o);
#ifdef __sgi                    /* big-endian, and it can't load a word from just any address */
        if (!(((unsigned long)in | (unsigned long)out) & 3)) {
            for (i = 0; i < 16; i++) {
                w = o[i];
                ((u32 *)out)[i] = ((const u32 *)in)[i] ^ SWAP(w);
            }
            continue;
        }
#endif
        for (i = 0; i < 16; i++) {
            w = LOAD(in + 4 * i) ^ o[i];
            STORE(out + 4 * i, w);
        }
    }
    if (n) {
        block(key, count, o);
        for (i = 0; i < 16; i++)
            STORE(rest + 4 * i, o[i]);
        for (i = 0; i < n; i++)
            out[i] = in[i] ^ rest[i];
    }
}

/* ---- Poly1305, with five parts of 26 bits ---- */

typedef struct {
    u32 r[5], h[5], pad[4];
} Poly;

#define PART 0x3ffffff

static void poly_start(Poly *p, const u32 k[8])
{
    p->r[0] = k[0] & PART;
    p->r[1] = (k[0] >> 26 | k[1] << 6) & 0x3ffff03;
    p->r[2] = (k[1] >> 20 | k[2] << 12) & 0x3ffc0ff;
    p->r[3] = (k[2] >> 14 | k[3] << 18) & 0x3f03fff;
    p->r[4] = (k[3] >> 8) & 0x00fffff;
    memset(p->h, 0, sizeof p->h);
    memcpy(p->pad, k + 4, sizeof p->pad);
}

static void poly_blocks(Poly *p, const u8 *m, int n)
{
    u32 r0 = p->r[0], r1 = p->r[1], r2 = p->r[2], r3 = p->r[3], r4 = p->r[4];
    u32 s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    u32 h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4], c, w0, w1, w2, w3;
    u64 d0, d1, d2, d3, d4;
#ifdef __sgi
    int whole = !((unsigned long)m & 3);
#endif

    for (; n >= 16; n -= 16, m += 16) {
#ifdef __sgi
        if (whole) {
            w0 = ((const u32 *)m)[0]; w0 = SWAP(w0);
            w1 = ((const u32 *)m)[1]; w1 = SWAP(w1);
            w2 = ((const u32 *)m)[2]; w2 = SWAP(w2);
            w3 = ((const u32 *)m)[3]; w3 = SWAP(w3);
        } else
#endif
        {
            w0 = LOAD(m); w1 = LOAD(m + 4); w2 = LOAD(m + 8); w3 = LOAD(m + 12);
        }
        h0 += w0 & PART;
        h1 += (w0 >> 26 | w1 << 6) & PART;
        h2 += (w1 >> 20 | w2 << 12) & PART;
        h3 += (w2 >> 14 | w3 << 18) & PART;
        h4 += w3 >> 8 | 1 << 24;
        d0 = (u64)h0 * r0 + (u64)h1 * s4 + (u64)h2 * s3 + (u64)h3 * s2 + (u64)h4 * s1;
        d1 = (u64)h0 * r1 + (u64)h1 * r0 + (u64)h2 * s4 + (u64)h3 * s3 + (u64)h4 * s2;
        d2 = (u64)h0 * r2 + (u64)h1 * r1 + (u64)h2 * r0 + (u64)h3 * s4 + (u64)h4 * s3;
        d3 = (u64)h0 * r3 + (u64)h1 * r2 + (u64)h2 * r1 + (u64)h3 * r0 + (u64)h4 * s4;
        d4 = (u64)h0 * r4 + (u64)h1 * r3 + (u64)h2 * r2 + (u64)h3 * r1 + (u64)h4 * r0;
        c = (u32)(d0 >> 26); h0 = (u32)d0 & PART; d1 += c;
        c = (u32)(d1 >> 26); h1 = (u32)d1 & PART; d2 += c;
        c = (u32)(d2 >> 26); h2 = (u32)d2 & PART; d3 += c;
        c = (u32)(d3 >> 26); h3 = (u32)d3 & PART; d4 += c;
        c = (u32)(d4 >> 26); h4 = (u32)d4 & PART; h0 += c * 5;
        c = h0 >> 26; h0 &= PART; h1 += c;
    }
    p->h[0] = h0; p->h[1] = h1; p->h[2] = h2; p->h[3] = h3; p->h[4] = h4;
}

/* Whole blocks, and the rest filled up with zeros */
static void poly_add(Poly *p, const u8 *m, int n)
{
    u8 last[16];
    int whole = n & ~15;

    poly_blocks(p, m, whole);
    if (n > whole) {
        memset(last, 0, 16);
        memcpy(last, m + whole, n - whole);
        poly_blocks(p, last, 16);
    }
}

static void poly_end(Poly *p, u8 mac[16])
{
    u32 h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4], c, g0, g1, g2, g3, g4, mask;
    u64 f;

    c = h1 >> 26; h1 &= PART; h2 += c;
    c = h2 >> 26; h2 &= PART; h3 += c;
    c = h3 >> 26; h3 &= PART; h4 += c;
    c = h4 >> 26; h4 &= PART; h0 += c * 5;
    c = h0 >> 26; h0 &= PART; h1 += c;
    /* If h is 2^130 - 5 or more, take h + 5 - 2^130. */
    g0 = h0 + 5; c = g0 >> 26; g0 &= PART;
    g1 = h1 + c; c = g1 >> 26; g1 &= PART;
    g2 = h2 + c; c = g2 >> 26; g2 &= PART;
    g3 = h3 + c; c = g3 >> 26; g3 &= PART;
    g4 = h4 + c - ((u32)1 << 26);
    mask = (g4 >> 31) - 1;
    h0 = (h0 & ~mask) | (g0 & mask);
    h1 = (h1 & ~mask) | (g1 & mask);
    h2 = (h2 & ~mask) | (g2 & mask);
    h3 = (h3 & ~mask) | (g3 & mask);
    h4 = (h4 & ~mask) | (g4 & mask);
    f = (u64)(h0 | h1 << 26) + p->pad[0]; c = (u32)f; STORE(mac, c);
    f = (u64)(h1 >> 6 | h2 << 20) + p->pad[1] + (f >> 32); c = (u32)f; STORE(mac + 4, c);
    f = (u64)(h2 >> 12 | h3 << 14) + p->pad[2] + (f >> 32); c = (u32)f; STORE(mac + 8, c);
    f = (u64)(h3 >> 18 | h4 << 8) + p->pad[3] + (f >> 32); c = (u32)f; STORE(mac + 12, c);
}

/* ---- both together ---- */

static void make_mac(const u32 k[8], const u8 *head, int hn, const u8 *text, int n, u8 mac[16])
{
    Poly p;
    u8 sizes[16];

    memset(sizes, 0, sizeof sizes);
    STORE(sizes, (u32)hn);
    STORE(sizes + 8, (u32)n);
    poly_start(&p, k);
    poly_add(&p, head, hn);
    poly_add(&p, text, n);
    poly_blocks(&p, sizes, 16);
    poly_end(&p, mac);
}

void cipher_start(Cipher *c, const unsigned char key[32])
{
    int i;

    for (i = 0; i < 8; i++)
        c->key[i] = LOAD(key + 4 * i);
}

void cipher_seal(Cipher *c, unsigned char *out, unsigned char mac[16],
                 const unsigned char *head, int hn, const unsigned char *in, int n)
{
    u32 k[16];                  /* the first block: the mac's key, and the next record's */

    block(c->key, 0, k);
    encrypt_or_decrypt(c->key, out, in, n);
    make_mac(k, head, hn, out, n, mac);
    memcpy(c->key, k + 8, sizeof c->key);
}

int cipher_open(Cipher *c, unsigned char *out, const unsigned char mac[16],
                const unsigned char *head, int hn, const unsigned char *in, int n)
{
    u32 k[16];
    u8 real[16];
    int i, differ = 0;

    block(c->key, 0, k);
    make_mac(k, head, hn, in, n, real);
    for (i = 0; i < 16; i++)
        differ |= mac[i] ^ real[i];
    if (differ)
        return 0;
    encrypt_or_decrypt(c->key, out, in, n);
    memcpy(c->key, k + 8, sizeof c->key);
    return 1;
}

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal
 *
 * The encrypted connection between the client on the SGI and the server.
 *
 * The key is three words, few enough to try them all against a recording. So nothing that is sent may
 * let a listener check a guess. The start is CPace, a password-authenticated key exchange:
 *
 *     server: WHISPERER 3 NONCE      32 hexadecimal digits, and a line end
 *     client: HOW NONCE2 C           HOW = "k" with the key, or "p" to pair. C = c * G, with a random c
 *     server: S PROOF                S = s * G, with a random s
 *     client: PROOF2                 and then records, both ways
 *
 * G is a point on Curve25519 made from the key and both nonces. Both sides then know c * s * G, and all
 * keys come from that and from everything sent so far. A listener learns nothing to try keys against.
 * Someone who pretends to be the server or the client can try one key for each connection. The proofs
 * show each side that the other one knows the key.
 *
 * A client without the key pairs: it uses the word SECURE_PAIRING, which everybody knows, in place of the key.
 * Then a listener still learns nothing, but there is no proof of who the other side is. The server only
 * gives such a client the key, and only while it may (gate.c).
 *
 * A record is TYPE LENGTH(2) DATA MAC(16), encrypted with ChaCha20-Poly1305 (cipher.c). The MAC covers type
 * and length too. Every record gets new keys from the one before it, so records can't be left out, repeated
 * or put in another order.
 *
 * The user chooses how the server's data is sent: SECURE_CHACHA20 or SECURE_NONE. With the second, the
 * server's records are of type PLAIN, without a MAC. The client asks with a MODE record, and the server
 * confirms with one of its own before the first record of the new kind. MODE records and everything the client
 * sends are always encrypted. The server can also encrypt without being asked, for a site on the user's list,
 * and tells the client with such a record too. That way nobody on the network can turn the encryption off,
 * type into the browser or read what is typed.
 *
 * C89 for the o32 build, where the compiler for this file and for Monocypher is the C++ one.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/time.h>
#include <unistd.h>
#include "monocypher.h"
#include "cipher.h"
#include "secure.h"

#define DATA 1
#define PLAIN 2
#define MODE 3
#define SHIFT 1                 /* a record starts here in "in", so that its data is at a multiple of 4 */
#define DOMAIN "BTTF 3 "        /* goes into everything that is hashed. Change it with the protocol. */

typedef unsigned char Byte;

struct Secure {
    int is_server;
    char key[256];
    Byte nonces[2 * SECURE_NONCE];      /* the server's, the client's */
    Byte secret[32], base[32];          /* ours, and G */
    Byte publics[64];                   /* the client's, the server's */
    Byte expected[32];                  /* the other side's proof */
    Cipher send, receive;
    int ready;
    int sends, gets;                    /* one of the three above */
    int asked;                          /* server: "wanted" is to be confirmed */
    int wanted;
    int insists;                        /* server: encrypts whatever "wanted" says */
    union {
        unsigned int aligned;
        Byte room[SHIFT + SECURE_DATA + SECURE_EXTRA];
    } buffer;
    Byte *in;
    int have;                           /* bytes of a record in "in" */
    int from, left;                     /* its data that nobody has read yet */
};

int secure_random(void *out, int n)
{
    int fd = open("/dev/urandom", O_RDONLY), got = 0, i;

    if (fd < 0)
        return 0;
    while (got < n && (i = read(fd, (char *)out + got, n - got)) > 0)
        got += i;
    close(fd);
    return got == n;
}

/* HASH(domain, what, 4-byte length and bytes of a, then b). With a secret, it goes in as the hash's key. */
static void hash(Byte *out, int size, const Byte *secret, const char *what, const void *a, int an, const void *b, int bn)
{
    crypto_blake2b_ctx c;
    Byte length[4];

    crypto_blake2b_keyed_init(&c, size, secret, secret ? 64 : 0);
    crypto_blake2b_update(&c, (const Byte *)DOMAIN, sizeof DOMAIN - 1);
    crypto_blake2b_update(&c, (const Byte *)what, strlen(what) + 1);
    length[0] = (Byte)(an >> 24);
    length[1] = (Byte)(an >> 16);
    length[2] = (Byte)(an >> 8);
    length[3] = (Byte)an;
    crypto_blake2b_update(&c, length, 4);
    crypto_blake2b_update(&c, (const Byte *)a, an);
    crypto_blake2b_update(&c, (const Byte *)b, bn);
    crypto_blake2b_final(&c, out);
}

Secure *secure_new(int is_server, const char *key, const unsigned char nonce[SECURE_NONCE])
{
    Secure *s = (Secure *)calloc(1, sizeof *s);

    if (!s || strlen(key) >= sizeof s->key) {
        free(s);
        return 0;
    }
    s->is_server = is_server;
    s->in = s->buffer.room + SHIFT;
    s->sends = s->gets = s->wanted = SECURE_CHACHA20;
    strcpy(s->key, key);
    memcpy(s->nonces, nonce, SECURE_NONCE);
    return s;
}

void secure_free(Secure *s)
{
    if (s)
        crypto_wipe(s, sizeof *s);
    free(s);
}

/* Both nonces are known: choose a secret and calculate our half. */
static int half(Secure *s, Byte *ours)
{
    Byte h[32];

    if (!secure_random(s->secret, 32))
        return 0;
    hash(h, 32, 0, "base", s->key, strlen(s->key), s->nonces, sizeof s->nonces);
    crypto_elligator_map(s->base, h);
    crypto_x25519(ours, s->secret, s->base);
    crypto_wipe(h, sizeof h);
    crypto_wipe(s->key, sizeof s->key);
    return 1;
}

/* Both halves are known: work out the keys. */
static int agree(Secure *s, Byte proof[SECURE_PROOF])
{
    static const Byte zero[32] = {0};
    Byte shared[32], master[64], mine[32], theirs[32], sent[sizeof s->nonces + sizeof s->publics];
    int ok;

    crypto_x25519(shared, s->secret, s->publics + (s->is_server ? 0 : 32));
    ok = crypto_verify32(shared, zero) != 0;    /* zero: a point made to give the same result for any key */
    memcpy(sent, s->nonces, sizeof s->nonces);
    memcpy(sent + sizeof s->nonces, s->publics, sizeof s->publics);
    hash(master, 64, 0, "master", shared, 32, sent, sizeof sent);
    hash(proof, 32, master, s->is_server ? "server proof" : "client proof", 0, 0, 0, 0);
    hash(s->expected, 32, master, s->is_server ? "client proof" : "server proof", 0, 0, 0, 0);
    hash(mine, 32, master, s->is_server ? "server sends" : "client sends", 0, 0, 0, 0);
    hash(theirs, 32, master, s->is_server ? "client sends" : "server sends", 0, 0, 0, 0);
    cipher_start(&s->send, mine);
    cipher_start(&s->receive, theirs);
    crypto_wipe(shared, sizeof shared);
    crypto_wipe(master, sizeof master);
    crypto_wipe(mine, sizeof mine);
    crypto_wipe(theirs, sizeof theirs);
    crypto_wipe(s->secret, sizeof s->secret);
    crypto_wipe(s->base, sizeof s->base);
    return ok;
}

int secure_hello(Secure *s, unsigned char hello[SECURE_HELLO])
{
    if (s->is_server || !secure_random(s->nonces + SECURE_NONCE, SECURE_NONCE) || !half(s, s->publics))
        return 0;
    memcpy(hello, s->nonces + SECURE_NONCE, SECURE_NONCE);
    memcpy(hello + SECURE_NONCE, s->publics, 32);
    return 1;
}

int secure_answer(Secure *s, const unsigned char hello[SECURE_HELLO], unsigned char answer[SECURE_ANSWER])
{
    memcpy(s->nonces + SECURE_NONCE, hello, SECURE_NONCE);
    memcpy(s->publics, hello + SECURE_NONCE, 32);
    if (!s->is_server || !half(s, s->publics + 32) || !agree(s, answer + 32))
        return 0;
    memcpy(answer, s->publics + 32, 32);
    return 1;
}

int secure_prove(Secure *s, const unsigned char answer[SECURE_ANSWER], unsigned char proof[SECURE_PROOF])
{
    memcpy(s->publics + 32, answer, 32);
    if (s->is_server || !agree(s, proof) || crypto_verify32(s->expected, answer + 32)) {
        crypto_wipe(proof, SECURE_PROOF);
        return 0;
    }
    return s->ready = 1;
}

int secure_accept(Secure *s, const unsigned char proof[SECURE_PROOF])
{
    if (!s->is_server || crypto_verify32(s->expected, proof))
        return 0;
    return s->ready = 1;
}

/* ---- records ---- */

static int make(Secure *s, int type, const void *data, int n, Byte *record)
{
    record[0] = (Byte)type;
    record[1] = (Byte)(n >> 8);
    record[2] = (Byte)n;
    if (type == PLAIN) {
        memcpy(record + 3, data, n);
        return n + 3;
    }
    cipher_seal(&s->send, record + 3, record + 3 + n, record, 3,
                (const Byte *)data, n);
    return n + SECURE_EXTRA;
}

int secure_seal(Secure *s, const void *data, int n, unsigned char *record)
{
    if (!s->ready || n < 1 || n > SECURE_DATA)
        abort();
    return make(s, s->sends == SECURE_NONE ? PLAIN : DATA, data, n, record);
}

static int send_all(int fd, const Byte *p, int n)
{
    fd_set wait;
    int i;

    while (n > 0) {
        i = write(fd, (const char *)p, n);
        if (i > 0) {
            p += i;
            n -= i;
        } else if (i < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            FD_ZERO(&wait);
            FD_SET(fd, &wait);
            if (select(fd + 1, 0, &wait, 0, 0) < 0 && errno != EINTR)
                return 0;
        } else
            return 0;           /* also when an alarm went off: the client uses that as its time limit */
    }
    return 1;
}

int secure_write(Secure *s, int fd, const void *data, int n)
{
    Byte record[SECURE_DATA + SECURE_EXTRA];
    int done, part;

    for (done = 0; done < n; done += part) {
        part = n - done > SECURE_DATA ? SECURE_DATA : n - done;
        if (!send_all(fd, record, secure_seal(s, (const Byte *)data + done, part, record)))
            return -1;
    }
    return n;
}

int secure_ask(Secure *s, int fd, int how)
{
    Byte mode = (Byte)how, record[1 + SECURE_EXTRA];

    return !s->is_server && s->ready && send_all(fd, record, make(s, MODE, &mode, 1, record));
}

void secure_insist(Secure *s, int on)
{
    s->insists = on;
    if (s->sends != (on ? SECURE_CHACHA20 : s->wanted))
        s->asked = 1;
}

int secure_confirm(Secure *s, unsigned char *record)
{
    Byte mode;

    if (!s->asked)
        return 0;
    s->asked = 0;
    s->sends = s->insists ? SECURE_CHACHA20 : s->wanted;
    mode = (Byte)s->sends;
    return make(s, MODE, &mode, 1, record);
}

int secure_mode(const Secure *s)
{
    return s->is_server ? s->sends : s->gets;
}

int secure_waiting(const Secure *s)
{
    return s->left > 0;
}

/* A whole record is in "in". Return 0 if it is not genuine. */
static int open_record(Secure *s, int n)
{
    int type = s->in[0];

    if (type == PLAIN) {
        if (s->gets != SECURE_NONE)
            return 0;
    } else {
        if (!cipher_open(&s->receive, s->in + 3, s->in + 3 + n, s->in, 3,
                         s->in + 3, n))
            return 0;
        if (type == MODE) {
            if (n != 1 || s->in[3] > SECURE_CHACHA20)
                return 0;
            if (s->is_server) {
                s->wanted = s->in[3];
                s->asked = 1;
            } else
                s->gets = s->in[3];
            return 1;
        }
        if (type != DATA || s->gets == SECURE_NONE)
            return 0;
    }
    s->from = 3;
    s->left = n;
    return 1;
}

int secure_read(Secure *s, int fd, void *out, int n)
{
    int need, size, i;

    while (!s->left) {
        need = 3;
        size = 0;
        if (s->have >= 3) {
            size = s->in[1] << 8 | s->in[2];
            if (size < 1 || size > SECURE_DATA || s->in[0] < DATA || s->in[0] > MODE) {
                errno = EIO;
                return -1;
            }
            need = size + (s->in[0] == PLAIN ? 3 : SECURE_EXTRA);
        }
        if (s->have < need) {
            i = read(fd, (char *)s->in + s->have, need - s->have);
            if (i <= 0)
                return i;
            s->have += i;
            continue;
        }
        if (s->have == 3)
            continue;                   /* now its length is known */
        s->have = 0;
        if (!open_record(s, size)) {
            errno = EIO;
            return -1;
        }
    }
    if (n > s->left)
        n = s->left;
    memcpy(out, s->in + s->from, n);
    s->from += n;
    s->left -= n;
    return n;
}

/* ---- the client's side of the start ---- */

static int read_all(int fd, Byte *p, int n)
{
    int i;

    for (; n > 0; p += i, n -= i)
        if ((i = read(fd, (char *)p, n)) <= 0)
            return 0;
    return 1;
}

Secure *secure_connect(int fd, const char *key, const unsigned char nonce[SECURE_NONCE], int *why)
{
    Byte hello[SECURE_HELLO], answer[SECURE_ANSWER], proof[SECURE_PROOF];
    Secure *s = secure_new(0, key[0] ? key : SECURE_PAIRING, nonce);

    *why = SECURE_NO_RANDOM;
    if (s && secure_hello(s, hello)) {
        *why = SECURE_BROKE;
        if (send_all(fd, (const Byte *)(key[0] ? "k" : "p"), 1) && send_all(fd, hello, sizeof hello) && read_all(fd, answer, sizeof answer)) {
            *why = SECURE_KEY;
            if (secure_prove(s, answer, proof)) {
                *why = SECURE_BROKE;
                if (send_all(fd, proof, sizeof proof))
                    return s;
            }
        }
    }
    secure_free(s);
    return 0;
}

/* ---- known answers: MIPSpro has silently miscompiled code like this before ---- */

/* cipher.c against Monocypher */
static int test_cipher(void)
{
    static Byte text[SECURE_DATA + 4], one[SECURE_DATA + 4], two[SECURE_DATA + 4];
    Byte key[32], zero[8], mac[16], other[16];
    crypto_aead_ctx m;
    Cipher seal, open;
    int i, n, ok = 1;

    memset(zero, 0, sizeof zero);
    for (i = 0; i < 32; i++)
        key[i] = (Byte)(7 * i + 3);
    for (i = 0; i < (int)sizeof text; i++)
        text[i] = (Byte)(i < 200 ? 255 : i * i >> 3);
    crypto_aead_init_djb(&m, key, zero);
    cipher_start(&seal, key);
    open = seal;
    for (n = 0; n <= SECURE_DATA && ok; n += n < 140 ? 1 : 1319) {      /* 140, 1459, 2778, 4097 is over */
        i = n & 3;              /* any place in memory */
        crypto_aead_write(&m, one + i, mac, key, 3, text + i, n);
        cipher_seal(&seal, two + i, other, key, 3, text + i, n);
        ok = !memcmp(one + i, two + i, n) && !memcmp(mac, other, 16);
        other[n & 15] ^= 1;
        ok = ok && !cipher_open(&open, two + i, other, key, 3, two + i, n);
        ok = ok && cipher_open(&open, two + i, mac, key, 3, two + i, n) && !memcmp(two + i, text + i, n);
    }
    return ok;
}

/* One record from a to b, as the socket would carry it. Leaves what b got in out. */
static int carry(Secure *b, const Byte *record, int n, Byte *out, int room)
{
    int ends[2], got = -1;

    if (pipe(ends) < 0)
        return -1;
    if (write(ends[1], (const char *)record, n) == n) {
        close(ends[1]);
        got = secure_read(b, ends[0], out, room);
    } else
        close(ends[1]);
    close(ends[0]);
    return got;
}

/* The server's three ways to send, one after the other. a is the client. */
static int test_modes(Secure *a, Secure *b)
{
    static const int how[3] = {SECURE_CHACHA20, SECURE_NONE, SECURE_CHACHA20};
    Byte record[100], out[100], mode;
    int i, n, plain;

    for (i = 0; i < 3; i++) {
        mode = (Byte)how[i];
        n = make(a, MODE, &mode, 1, record);
        if (carry(b, record, n, out, sizeof out) != 0 || !(n = secure_confirm(b, record))
            || carry(a, record, n, out, sizeof out) != 0 || secure_mode(a) != how[i] || secure_mode(b) != how[i])
            return 0;
        n = secure_seal(b, "a picture", 9, record);
        plain = !memcmp(record + 3, "a picture", 9);
        if (plain != (how[i] == SECURE_NONE) || carry(a, record, n, out, sizeof out) != 9 || memcmp(out, "a picture", 9))
            return 0;
        n = secure_seal(a, "typing", 6, record);
        if (!memcmp(record + 3, "typing", 6) || carry(b, record, n, out, sizeof out) != 6 || memcmp(out, "typing", 6))
            return 0;
    }
    /* The server encrypts although the client asked for none, and stops when it no longer has to. */
    mode = SECURE_NONE;
    n = make(a, MODE, &mode, 1, record);
    if (carry(b, record, n, out, sizeof out) != 0)
        return 0;
    for (i = 1; i >= 0; i--) {
        secure_insist(b, i);
        if (!(n = secure_confirm(b, record)) || carry(a, record, n, out, sizeof out) != 0
            || secure_mode(a) != (i ? SECURE_CHACHA20 : SECURE_NONE) || secure_mode(b) != secure_mode(a))
            return 0;
        secure_insist(b, i);
        if (secure_confirm(b, record))
            return 0;                   /* nothing new to say */
    }
    secure_insist(b, 1);
    n = secure_confirm(b, record);
    if (carry(a, record, n, out, sizeof out) != 0)
        return 0;
    /* Someone on the network sends a plain record while encryption is on. */
    record[0] = PLAIN;
    record[1] = 0;
    record[2] = 1;
    return carry(a, record, 4, out, sizeof out) == -1;
}

int secure_test(void)
{
    static const char text[] = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the "
                               "future, sunscreen would be it.";
    /* RFC 8439 for Monocypher's cipher, which cipher.c is compared with */
    static const Byte nonce[12] = {7, 0, 0, 0, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47},
        extra[12] = {0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7},
        aead[16] = {0x1a, 0xe1, 0x0b, 0x59, 0x4f, 0x09, 0xe2, 0x6a, 0x7e, 0x90, 0x2e, 0xcb, 0xd0, 0x60, 0x06, 0x91},
        x[32] = {0x42, 0x2c, 0x8e, 0x7a, 0x62, 0x27, 0xd7, 0xbc, 0xa1, 0x35, 0x0b, 0x3e, 0x2b, 0xb7, 0x27, 0x9f,
                 0x78, 0x97, 0xb8, 0x7b, 0xb6, 0x85, 0x4b, 0x78, 0x3c, 0x60, 0xe8, 0x03, 0x11, 0xae, 0x30, 0x79},
        abc[16] = {0xba, 0x80, 0xa5, 0x3f, 0x98, 0x1c, 0x4d, 0x0d, 0x6a, 0x27, 0x97, 0xb6, 0x9f, 0x12, 0xf6, 0xe9};
    /* A whole start and one record each way, with the two sides of this file itself */
    static const Byte n[SECURE_NONCE] = {1, 2, 3};
    Byte key[32], out[128], mac[16], nine[32], hello[SECURE_HELLO], answer[SECURE_ANSWER], proof[SECURE_PROOF];
    crypto_aead_ctx c;
    Secure *a, *b, *w;
    int i, ok;

    for (i = 0; i < 32; i++)
        key[i] = (Byte)(0x80 + i);
    crypto_aead_init_ietf(&c, key, nonce);
    crypto_aead_write(&c, out, mac, extra, 12, (const Byte *)text, 114);
    ok = !memcmp(mac, aead, 16);
    crypto_aead_init_ietf(&c, key, nonce);
    ok = ok && !crypto_aead_read(&c, out, mac, extra, 12, out, 114) && !memcmp(out, text, 114);
    ok = ok && test_cipher();
    memset(nine, 0, 32);
    nine[0] = 9;
    crypto_x25519(out, nine, nine);
    ok = ok && !memcmp(out, x, 32);
    crypto_blake2b(out, 64, (const Byte *)"abc", 3);
    ok = ok && !memcmp(out, abc, 16);
    a = secure_new(0, "one-two-three", n);
    b = secure_new(1, "one-two-three", n);
    w = secure_new(1, "one-two-four", n);
    ok = ok && a && b && w && secure_hello(a, hello) && secure_answer(w, hello, answer)
         && !secure_prove(a, answer, proof);    /* another key */
    if (ok) {
        secure_free(a);
        a = secure_new(0, "one-two-three", n);
        ok = a && secure_hello(a, hello) && secure_answer(b, hello, answer) && secure_prove(a, answer, proof)
             && secure_accept(b, proof) && test_modes(a, b);
    }
    secure_free(a);
    secure_free(b);
    secure_free(w);
    return ok;
}

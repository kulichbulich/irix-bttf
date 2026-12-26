/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal
 *
 * The encryption of the records: ChaCha20-Poly1305.
 */
#ifndef CIPHER_H
#define CIPHER_H
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned int key[8];
} Cipher;

void cipher_start(Cipher *c, const unsigned char key[32]);
/* Encrypt n bytes, and calculate the mac over them and over "head". "out" may be "in". Then the key is replaced. */
void cipher_seal(Cipher *c, unsigned char *out, unsigned char mac[16],
                 const unsigned char *head, int hn, const unsigned char *in, int n);
/* The other way round. Returns 0, and writes nothing, if the mac is wrong. */
int cipher_open(Cipher *c, unsigned char *out, const unsigned char mac[16],
                const unsigned char *head, int hn, const unsigned char *in, int n);

#ifdef __cplusplus
}
#endif
#endif

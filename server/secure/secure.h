/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal
 *
 * The encrypted connection between the client on the SGI and the server.
 * secure.c is the authority on how it works. Both halves are built from it.
 */
#ifndef SECURE_H
#define SECURE_H
#ifdef __cplusplus
extern "C" {
#endif

#define SECURE_NONCE 16         /* the server's, sent as text in its greeting */
#define SECURE_HELLO 48         /* client: its nonce and its half of the exchange */
#define SECURE_ANSWER 64        /* server: its half, and its proof */
#define SECURE_PROOF 32         /* client: its proof */
#define SECURE_DATA 4096        /* the most that one record holds */
#define SECURE_EXTRA 19         /* what a record adds: 3 before the data, 16 after */

/* In place of the key, for a client that has none yet and wants the server to give it. No key is this short. */
#define SECURE_PAIRING "pairing"

typedef struct Secure Secure;

int secure_random(void *out, int n);            /* 0 if the system has no source of random numbers */
int secure_test(void);                          /* does this build calculate right? Takes a while: for the build and the server's start */

/* The start. Each returns 0 if the other side is not to be trusted. */
Secure *secure_new(int is_server, const char *key, const unsigned char nonce[SECURE_NONCE]);
int secure_hello(Secure *s, unsigned char hello[SECURE_HELLO]);
int secure_answer(Secure *s, const unsigned char hello[SECURE_HELLO], unsigned char answer[SECURE_ANSWER]);
int secure_prove(Secure *s, const unsigned char answer[SECURE_ANSWER], unsigned char proof[SECURE_PROOF]);
int secure_accept(Secure *s, const unsigned char proof[SECURE_PROOF]);
void secure_free(Secure *s);

/* Make one record of up to SECURE_DATA bytes. Returns its length. */
int secure_seal(Secure *s, const void *data, int n, unsigned char *record);

/* Like read(). -1 with EAGAIN if no whole record is there yet, -1 with EIO if one is not genuine. */
int secure_read(Secure *s, int fd, void *out, int n);
int secure_waiting(const Secure *s);            /* could secure_read return data without reading fd? */
/* Sends everything, and waits if it must. Returns n, or -1. */
int secure_write(Secure *s, int fd, const void *data, int n);

/* The client: how the server is to send its data from now on. What the client sends is always encrypted. Returns 0 if the connection broke. */
#define SECURE_NONE 0
#define SECURE_CHACHA20 1       /* at the start of each connection */
int secure_ask(Secure *s, int fd, int how);
/* The server: the record that confirms such a request, or 0 if there is none. Send it before any more data. */
int secure_confirm(Secure *s, unsigned char *record);
/* The server: encrypt whatever the client asked for, or no longer. secure_confirm tells the client. */
void secure_insist(Secure *s, int on);
int secure_mode(const Secure *s);               /* how the server sends now */

/* The client's side of the start, on a connected socket. NULL with a reason in *why. An empty key asks to pair. */
#define SECURE_BROKE 1          /* the connection ended, or time ran out */
#define SECURE_KEY 2            /* the keys differ, or it is not our server */
#define SECURE_NO_RANDOM 3
Secure *secure_connect(int fd, const char *key, const unsigned char nonce[SECURE_NONCE], int *why);

#ifdef __cplusplus
}
#endif
#endif

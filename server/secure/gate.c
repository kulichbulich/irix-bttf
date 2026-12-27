/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal
 *
 * bttf-gate: the server's open ports. It lets in clients that have the key, over the encrypted connection of
 * secure.c, and passes their data on to a program that listens inside the container only. The first byte that a
 * client sends names it. On port 5902 that is "s" for its settings (serve-client) or "v" for the picture (Xvnc).
 * Port 5903 is for files only, "f", so that their traffic is easy to tell apart (serve-client and send-files).
 *
 * A client without the key can get it, once, while the file on descriptor 4 allows that. Only root can open it,
 * so the browser can't. It holds one of these:
 *     nothing      a new server. Its first client gets the key, or shows that it has it.
 *     open         the user ran "pair"
 *     paired       nobody gets the key
 * The first two end after PAIR_MINUTES from the file's time, unless that is "unlimited". Somebody else on the
 * network could be first. That is known and accepted: see docs/client.md.
 *
 * The key is on standard input. Each connection gets a process of its own, so one can't disturb another.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "secure.h"

#define PORT 5902
#define VANISHED_SECONDS 30     /* without a sign of life from the client's machine */
#define FILES_PORT 5903         /* always the one after PORT. The client counts on it. */
#define PICTURE 5901            /* these three listen inside the container */
#define SETTINGS 5904
#define FILES 5905
#define PROTOCOL 3              /* 3: encrypted. The same number is in serve-client and in client/bttf-client.c. */
#define START_SECONDS 10        /* for the whole start. An old SGI takes a while to calculate. */
#define MOST 16                 /* connections at a time */
#define PIECES 8                /* records to send at once */
#define PAIRED 4                /* the descriptor of the file above */
#define PAIR_MINUTES 10
#define SAVE_SECONDS 20         /* for the client to save the key */

static char peer[INET_ADDRSTRLEN];
/* Its first byte is '1' while a site from the user's list is open: see watch-sites. "start" makes the file. */
static const volatile char *must_encrypt;

static void quit(const char *why)
{
    if (why)
        fprintf(stderr, "bttf-gate: %s %s\n", why, peer);
    exit(0);
}

static void too_slow(int sig)
{
    static const char text[] = "bttf-gate: gave up a connection that was too slow\n";
    (void)sig;
    if (write(2, text, sizeof text - 1)) {}
    _exit(0);
}

static int get(int fd, unsigned char *p, int n)
{
    int i;

    for (; n > 0; p += i, n -= i)
        if ((i = read(fd, p, n)) <= 0)
            return 0;
    return 1;
}

static int dial(int port)
{
    struct sockaddr_in to = {0};
    struct timespec pause = {0, 100 * 1000 * 1000};
    int fd, one = 1, tries;

    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (tries = 0; tries < 50; tries++) {      /* it may still be starting */
        fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd >= 0 && !connect(fd, (struct sockaddr *)&to, sizeof to)) {
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
            return fd;
        }
        close(fd);
        nanosleep(&pause, NULL);
    }
    return -1;
}

/* What waits to be sent to one side. More is read for it only when it is empty. */
typedef struct { unsigned char data[PIECES * (SECURE_DATA + SECURE_EXTRA) + SECURE_DATA]; int from, to; } Queue;

static int flush(Queue *q, int fd)
{
    int i;

    while (q->from < q->to) {
        i = write(fd, q->data + q->from, q->to - q->from);
        if (i < 0)
            return errno == EAGAIN || errno == EINTR;
        q->from += i;
    }
    q->from = q->to = 0;
    return 1;
}

static int watching = 1;        /* not for files: send-files asks by itself, and waits a minute */

/*
 * Whether the client vanished without a word, such as an SGI that lost its power. An SGI that is only busy still
 * confirms what it gets, or that it can't take more now, so it isn't meant here however long that lasts.
 */
static int vanished(int fd)
{
    struct tcp_info t;
    socklen_t n = sizeof t;

    return watching && !getsockopt(fd, IPPROTO_TCP, TCP_INFO, &t, &n) && t.tcpi_last_ack_recv > VANISHED_SECONDS * 1000
        && ((t.tcpi_unacked && t.tcpi_retransmits) || t.tcpi_probes > 1);
}

/* When nothing is sent, Linux asks now and then whether the client is still there. */
static void keep_asking(int fd)
{
    int on = 1, quiet = VANISHED_SECONDS / 2, again = 5, times = 3;

    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &quiet, sizeof quiet);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &again, sizeof again);
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &times, sizeof times);
}

static void pass_on(Secure *s, int out, int in)
{
    static Queue to_client, to_server;
    static unsigned char fresh[PIECES * SECURE_DATA];
    struct pollfd p[2];
    int n, i, part;

    fcntl(out, F_SETFL, fcntl(out, F_GETFL) | O_NONBLOCK);
    fcntl(in, F_SETFL, fcntl(in, F_GETFL) | O_NONBLOCK);
    if (watching)
        keep_asking(out);
    p[0].fd = out;
    p[1].fd = in;
    for (;;) {
        p[0].revents = p[1].revents = 0;
        p[0].events = (to_client.to ? POLLOUT : 0) | (to_server.to ? 0 : POLLIN);
        p[1].events = (to_server.to ? POLLOUT : 0) | (to_client.to ? 0 : POLLIN);
        if (poll(p, 2, must_encrypt ? 250 : 5000) < 0 && errno != EINTR)
            quit("poll failed for");
        if (vanished(out))
            quit("no more signs of life from");
        if (!to_server.to && p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            while (to_server.to < SECURE_DATA) {
                n = secure_read(s, out, to_server.data + to_server.to, SECURE_DATA);
                if (n == 0) {
                    flush(&to_server, in);
                    return;
                }
                if (n < 0 && errno == EIO)
                    quit("a message was not genuine from");
                if (n < 0 && errno != EAGAIN && errno != EINTR)
                    return;
                if (n < 0)
                    break;
                to_server.to += n;
            }
        }
        if (!to_client.to) {
            n = p[1].revents & (POLLIN | POLLHUP | POLLERR) ? read(in, fresh, sizeof fresh) : -2;
            /* Only now: whatever was drawn after the byte changed is encrypted. */
            if (must_encrypt)
                secure_insist(s, *must_encrypt != '0');
            to_client.to = secure_confirm(s, to_client.data);
            if (n != -2) {
                if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                    flush(&to_client, out);
                    return;
                }
                for (i = 0; i < n; i += part) {
                    part = n - i > SECURE_DATA ? SECURE_DATA : n - i;
                    to_client.to += secure_seal(s, fresh + i, part, to_client.data + to_client.to);
                }
            }
        }
        if (!flush(&to_client, out) || !flush(&to_server, in))
            return;
    }
}

/* ---- pairing ---- */

enum { CLOSED, NEW, OPEN, LATE };

static int pairing(void)
{
    const char *minutes = getenv("PAIR_MINUTES");
    char word[8] = "";
    struct stat st;
    char *end;
    long most = PAIR_MINUTES;
    int state;

    if (fstat(PAIRED, &st) || !S_ISREG(st.st_mode) || pread(PAIRED, word, sizeof word - 1, 0) < 0)
        return CLOSED;
    state = !st.st_size ? NEW : !strncmp(word, "open", 4) ? OPEN : CLOSED;
    if (state == CLOSED || (minutes && !strcmp(minutes, "unlimited")))
        return state;
    if (minutes && *minutes) {
        most = strtol(minutes, &end, 10);
        if (*end || most < 0 || most > 1000000)
            most = PAIR_MINUTES;
    }
    return time(NULL) - st.st_mtime < most * 60 ? state : LATE;
}

static void end_pairing(void)
{
    if (pwrite(PAIRED, "paired\n", 7, 0) != 7)
        fprintf(stderr, "bttf-gate: could not note that the server is paired\n");
}

/* The client has no key. Give it ours if it may have it, and end the pairing once it has saved that. */
static void give_key(Secure *s, int fd, const char *key)
{
    struct flock one_at_a_time = {.l_type = F_WRLCK, .l_whence = SEEK_SET};     /* ends with this process */
    char text[300], saved;
    int state = fcntl(PAIRED, F_SETLK, &one_at_a_time) ? CLOSED : pairing(), n;

    if (state == CLOSED || state == LATE) {
        n = sprintf(text, "NO %s\n", state == LATE ? "late" : "paired");
        secure_write(s, fd, text, n);
        quit("did not give the key to");
    }
    n = sprintf(text, "KEY %s\n", key);
    alarm(SAVE_SECONDS);
    if (secure_write(s, fd, text, n) != n || secure_read(s, fd, &saved, 1) != 1 || saved != 'y')
        quit("could not finish pairing with");
    end_pairing();
    quit("paired with");
}

static void serve(int fd, const char *key, int for_files)
{
    unsigned char nonce[SECURE_NONCE], hello[SECURE_HELLO], answer[SECURE_ANSWER], proof[SECURE_PROOF], how, target;
    char text[80];
    Secure *s;
    int i, n, in, one = 1;

    signal(SIGALRM, too_slow);
    alarm(START_SECONDS);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    if (!secure_random(nonce, sizeof nonce))
        quit("could not start for");
    n = sprintf(text, "WHISPERER %d ", PROTOCOL);
    for (i = 0; i < SECURE_NONCE; i++)
        n += sprintf(text + n, "%02x", nonce[i]);
    text[n++] = '\n';
    if (write(fd, text, n) != n || !get(fd, &how, 1) || (how != 'k' && (how != 'p' || for_files)) || !get(fd, hello, sizeof hello))
        quit(NULL);             /* It only looked whether somebody is there. */
    if (!(s = secure_new(1, how == 'p' ? SECURE_PAIRING : key, nonce)))
        quit("could not start for");
    if (!secure_answer(s, hello, answer) || write(fd, answer, sizeof answer) != sizeof answer
        || !get(fd, proof, sizeof proof) || !secure_accept(s, proof)) {
        sleep(1);               /* and keep a place taken: nobody can try many keys */
        quit("refused");
    }
    if (how == 'p')
        give_key(s, fd, key);
    if (pairing() == NEW)
        end_pairing();          /* The user typed the key. */
    if (secure_read(s, fd, &target, 1) != 1 || (for_files ? target != 'f' : target != 's' && target != 'v'))
        quit("no known request from");
    alarm(0);
    in = dial(target == 's' ? SETTINGS : target == 'f' ? FILES : PICTURE);
    if (in < 0)
        quit("nothing answers inside for");
    fprintf(stderr, "bttf-gate: %s for %s\n", target == 's' ? "settings" : target == 'f' ? "files" : "picture", peer);
    if (target != 'v')
        must_encrypt = NULL;    /* The client doesn't ask for anything else there. */
    watching = target != 'f';
    pass_on(s, fd, in);
    secure_free(s);
}

static void find_must_encrypt(void)
{
    static const char always = '1';
    char path[1024];
    void *at = MAP_FAILED;
    int fd;

    must_encrypt = &always;
    snprintf(path, sizeof path, "%s/.config/bttf-sites/now", getenv("HOME") ? getenv("HOME") : "");
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0 && lseek(fd, 0, SEEK_END) > 0)
        at = mmap(NULL, 1, PROT_READ, MAP_SHARED, fd, 0);
    if (at == MAP_FAILED)
        fprintf(stderr, "bttf-gate: can't tell which sites are open, so everything is encrypted\n");
    else
        must_encrypt = at;
    close(fd);
}

static int listen_on(int port)
{
    struct sockaddr_in at = {0};
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;

    at.sin_family = AF_INET;
    at.sin_port = htons(port);
    at.sin_addr.s_addr = htonl(INADDR_ANY);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (fd < 0 || bind(fd, (struct sockaddr *)&at, sizeof at) || listen(fd, 16)) {
        fprintf(stderr, "bttf-gate: port %d: %s\n", port, strerror(errno));
        return -1;
    }
    return fd;
}

int main(void)
{
    char key[256];
    struct sockaddr_in from;
    socklen_t size;
    struct pollfd ports[2];
    int which = 0, fd, n, children = 0;

    prctl(PR_SET_DUMPABLE, 0);  /* other programs of this user can't look into its memory */
    signal(SIGPIPE, SIG_IGN);
    find_must_encrypt();
    if (!secure_test()) {
        fprintf(stderr, "bttf-gate: this build calculates wrong\n");
        return 1;
    }
    n = pread(0, key, sizeof key - 1, 0);       /* "start" and serve-client read it too */
    while (n > 0 && strchr(" \t\r\n", key[n - 1]))
        n--;
    if (n < 11) {
        fprintf(stderr, "bttf-gate: no usable key\n");
        return 1;
    }
    key[n] = 0;
    close(0);
    open("/dev/null", O_RDONLY);
    ports[0].fd = listen_on(PORT);
    ports[1].fd = listen_on(FILES_PORT);
    if (ports[0].fd < 0 || ports[1].fd < 0)
        return 1;
    ports[0].events = ports[1].events = POLLIN;
    for (;;) {
        while (children > 0 && waitpid(-1, NULL, children < MOST ? WNOHANG : 0) > 0)
            children--;
        if (poll(ports, 2, -1) < 0)
            continue;
        which = !which;         /* in turn, if both have somebody waiting */
        if (!ports[which].revents)
            which = !which;
        size = sizeof from;
        fd = accept(ports[which].fd, (struct sockaddr *)&from, &size);
        if (fd < 0)
            continue;
        inet_ntop(AF_INET, &from.sin_addr, peer, sizeof peer);
        n = fork();
        if (n == 0) {
            close(ports[0].fd);
            close(ports[1].fd);
            serve(fd, key, which);
            exit(0);
        }
        if (n > 0)
            children++;
        close(fd);
    }
}

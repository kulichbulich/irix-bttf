/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/*
 * bttf: open the browser that runs on the server, on this SGI.
 *
 * usage: bttf                       open the browser
 *        bttf -setup HOST[:PORT]    save where the server is, and its key
 *        bttf -colours              show the colours and font it would send
 *
 * It reads the desktop's colours, sends them with a window size to the
 * server, and starts the VNC viewer when the browser is ready. Both talk to
 * the server over the encrypted connection that server/secure/secure.c
 * describes. server/serve-client describes the messages inside it. The
 * settings are in ~/.bttf/bttf-client.conf, which only its owner may read.
 *
 * One program holds all the parts, and starts itself again for each of them.
 * So the picture can't hold up the menus, and a viewer that stops with an error
 * leaves the window open:
 *
 *   bttf                            the window with the menus (window.c)
 *     -into WINDOW SIZE             connects, for that window
 *     -close LAUNCH                 closes the browser of that window
 *     -update LAUNCH                sends it the changed list of sites that are always encrypted
 *       -viewer ...                 draws in it (viewer/embedded.c)
 *       and a copy of itself          that saves downloads, on a connection of its own (files.c)
 *     -settings                     the settings window (settings.c)
 *
 * Plain C89 and X11, so that any compiler and a stock IRIX 6.5 will do. It also
 * avoids what IRIX 5.3 lacks, such as snprintf(), <ctype.h>'s newer tables and
 * the newer terminal calls.
 */
#define _OLD_TERMIOS
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include "config.h"
#include "files.h"
#include "secure.h"

#ifndef SCHEMES
#define SCHEMES "/usr/lib/X11/schemes"
#endif
#ifndef XCONFIRM
#define XCONFIRM "/usr/bin/X11/xconfirm"        /* IRIX's own dialog box */
#endif
#define DEFAULT_PORT 5902
#define PROTOCOL 3              /* the same as in server/serve-client, which says when to raise it */
#define CONNECT_SECONDS 10
#define CLOSING_SECONDS 60      /* for the last changes of the browser's data, once the window has gone */
#define SILENT_SECONDS 90       /* the server says something at least every 10 on the connection for files */
#define SILENT_BEATS 5          /* seconds without a heartbeat until the window says so */
#define LOOK_SECONDS 5          /* between two looks at a server that has no heartbeat */
#define LOOK_WAIT 4             /* for its answer */
#define GIVEN_UP_SECONDS 14     /* after a longer break, the server may have dropped the picture */
#define READY_SECONDS 60        /* the first start of the browser takes a while */
#define LINE 512
#define BARS 64                 /* about the height of the window's two bars */
#define PATHLEN 1024
#define BODY 32768              /* the same in server/serve-client. Most of it is for "enforced". */

/* The other parts, each with a main() of its own. */
extern int window_main(int argc, char **argv);
extern int settings_main(int argc, char **argv);
extern int first_main(int argc, char **argv);
extern int viewer_main(int argc, char **argv);
#ifdef ALONE                    /* tests/client/logic.sh builds this file by itself */
int window_main(int argc, char **argv) { fprintf(stderr, "window %s\n", argv[1]); return 0; }
int settings_main(int argc, char **argv) { fprintf(stderr, "settings\n"); return 0; }
int first_main(int argc, char **argv) { fprintf(stderr, "first\n"); return 0; }
int viewer_main(int argc, char **argv) { return 0; }
int (*ViewerConnected)(int sock), (*ViewerRead)(int sock, char *out, int n), (*ViewerWrite)(int sock, char *data, int n);
int (*ViewerEncrypt)(int sock, int how);
void ReportEncryption(int how) { }
#else
extern int (*ViewerEncrypt)(int sock, int how);
extern void ReportEncryption(int how);
extern int (*ViewerConnected)(int sock), (*ViewerRead)(int sock, char *out, int n), (*ViewerWrite)(int sock, char *data, int n);
#endif

static char home[PATHLEN];
static char host[256], key[256], size[32], last_size[32], max_size[32], viewer_option[32];
static int port = DEFAULT_PORT, send_colours = 1, may_restart = 1, name_bttf = 1, warned = 0;
static int encryption = SECURE_CHACHA20;        /* of the picture. What this side sends always is encrypted. */
static char enforced[BODY - 4096];              /* the lines with sites that are always encrypted */
static char downloads[16];      /* "sgi": they come here. Else they stay on the server. */
static char download_folder[PATHLEN];
static char browser_data[16];   /* "sgi": it lives here, in ~/.bttf. Else in the server. */
static int keep_cache = 1;
static int ping_wanted = 0, wait_wanted = 0;    /* seconds, or 0 to leave them to the server */
static Secure *secure;
static char *into = NULL;       /* the window that the picture goes in */

/* ---- messages ---- */

static int pairing = 0;         /* the first window wants the key, and shows what we print: see settings.c */
static int failed = 1;          /* our exit status then. NEEDS_KEY if the user has to type the key */

/* Started from an icon there is no terminal, so ask IRIX to show a dialog. */
static void fail(const char *text, const char *detail)
{
    pid_t pid;

    alarm(0);                   /* or it would end the dialog */
    fprintf(stderr, "bttf: %s%s%s\n", text, detail ? " " : "", detail ? detail : "");
    /* The window shows the line itself. */
    if (!isatty(2) && !into && !pairing && (pid = fork()) >= 0) {
        if (!pid) {
            execl(XCONFIRM, "xconfirm", "-c", "-header", "BTTF", "-icon", "error",
                  "-B", "OK", "-t", text, detail ? "-t" : (char *)0, detail, (char *)0);
            _exit(1);
        }
        waitpid(pid, (int *)0, 0);
    }
    exit(failed);
}

/* ---- SHA-256 and HMAC (FIPS 180-4, RFC 2104) ---- */

typedef unsigned int u32;       /* 32 bits on every IRIX ABI */
typedef struct { u32 h[8]; unsigned char block[64]; int used; u32 total; } Sha;

static const u32 K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(Sha *s)
{
    u32 w[64], v[8], a, b;
    int i;

    for (i = 0; i < 16; i++)
        w[i] = (u32)s->block[i * 4] << 24 | (u32)s->block[i * 4 + 1] << 16
             | (u32)s->block[i * 4 + 2] << 8 | (u32)s->block[i * 4 + 3];
    for (; i < 64; i++) {
        a = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        b = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + a + w[i - 7] + b;
    }
    for (i = 0; i < 8; i++)
        v[i] = s->h[i];
    for (i = 0; i < 64; i++) {
        a = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25))
          + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        b = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22))
          + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + a;
        v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = a + b;
    }
    for (i = 0; i < 8; i++)
        s->h[i] += v[i];
    s->used = 0;
}

static void sha_start(Sha *s)
{
    static const u32 h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                              0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, h, sizeof h);
    s->used = 0;
    s->total = 0;
}

static void sha_add(Sha *s, const void *data, int n)
{
    const unsigned char *p = (const unsigned char *)data;

    s->total += n;
    while (n-- > 0) {
        s->block[s->used++] = *p++;
        if (s->used == 64)
            sha_block(s);
    }
}

static void sha_end(Sha *s, unsigned char out[32])
{
    u32 bits = s->total * 8;    /* messages here are far below 512 MB */
    unsigned char c = 0x80;
    int i;

    sha_add(s, &c, 1);
    c = 0;
    while (s->used != 56)
        sha_add(s, &c, 1);
    for (i = 0; i < 4; i++)     /* the length has 64 bits; the upper half is 0 */
        sha_add(s, &c, 1);
    for (i = 24; i >= 0; i -= 8) {
        c = (unsigned char)(bits >> i);
        sha_add(s, &c, 1);
    }
    for (i = 0; i < 32; i++)
        out[i] = (unsigned char)(s->h[i / 4] >> (24 - i % 4 * 8));
}

/* MIPSpro 7.4.4m at -O2 builds the code above wrongly, without a warning. */
static void check_sha(void)
{
    static const unsigned char abc[4] = { 0xba, 0x78, 0x16, 0xbf };
    unsigned char out[32];
    Sha s;

    sha_start(&s);
    sha_add(&s, "abc", 3);
    sha_end(&s, out);
    if (memcmp(out, abc, 4))
        fail("This program was built wrongly. Build it again with -O1.", NULL);
}

/* HMAC of "PURPOSE NONCE\nBODY" with the key. */
static void mac(const char *purpose, const char *nonce, const char *body, unsigned char out[32])
{
    unsigned char pad[64], k[64];
    Sha s;
    int i, n = strlen(key);

    memset(k, 0, sizeof k);
    if (n > 64) {
        sha_start(&s);
        sha_add(&s, key, n);
        sha_end(&s, k);
    } else
        memcpy(k, key, n);
    for (i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x36;
    sha_start(&s);
    sha_add(&s, pad, 64);
    sha_add(&s, purpose, strlen(purpose));
    sha_add(&s, " ", 1);
    sha_add(&s, nonce, strlen(nonce));
    sha_add(&s, "\n", 1);
    sha_add(&s, body, strlen(body));
    sha_end(&s, out);
    for (i = 0; i < 64; i++)
        pad[i] = k[i] ^ 0x5c;
    sha_start(&s);
    sha_add(&s, pad, 64);
    sha_add(&s, out, 32);
    sha_end(&s, out);
}

/* ---- settings file ---- */

static int blank(int c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

/* Split "Name: value" in place. Return the value, or NULL. */
static char *value_of(char *line)
{
    char *v = strchr(line, ':'), *end;

    if (!v)
        return NULL;
    *v++ = 0;
    while (blank(*v))
        v++;
    end = v + strlen(v);
    while (end > v && blank(end[-1]))
        *--end = 0;
    return v;
}

static void copy(char *to, int room, const char *from)
{
    strncpy(to, from, room - 1);
    to[room - 1] = 0;
}

static void config_path(char *path)
{
    sprintf(path, "%s/%s", home, CONFIG);
}

/* Find this program's own file, to start it again. */
static void find_self(const char *self, char *path)
{
    char dir[PATHLEN], *p, *slash;
    int n;

    if (strchr(self, '/'))
        copy(path, PATHLEN - 20, self);
    else {
        for (p = getenv("PATH"), path[0] = 0; p && *p; p += n + (p[n] == ':')) {
            n = strcspn(p, ":");
            if (n + strlen(self) + 22 > PATHLEN)
                continue;
            sprintf(path, "%.*s/%s", n ? n : 1, n ? p : ".", self);
            if (!access(path, X_OK))
                break;
            path[0] = 0;
        }
    }
    /* An installed command may be a link into the program's folder. */
    n = readlink(path, dir, sizeof dir - 1);
    if (n > 0) {
        dir[n] = 0;
        slash = strrchr(path, '/');
        /* A relative link starts from its own folder. */
        p = dir[0] == '/' || !slash ? path : slash + 1;
        if (p - path + n < PATHLEN - 20)
            strcpy(p, dir);
    }
    if (access(path, X_OK))
        fail("This program can't find itself. Start it with its whole path.", NULL);
}

static void fail_setup(const char *problem)
{
    fail(problem, "Run: bttf -settings");
}

static void read_config(void)
{
    char path[PATHLEN + 32], line[LINE], *v;
    struct stat st;
    FILE *f;

    config_path(path);
    f = fopen(path, "r");
    if (!f)
        fail_setup("Not set up yet.");
    if (fstat(fileno(f), &st) < 0 || st.st_uid != getuid() || (st.st_mode & 077))
        fail("Other users can read the key. In a shell, run: chmod 600", path);
    while (fgets(line, sizeof line, f)) {
        if (!(v = value_of(line)))
            continue;
        if (!strcmp(line, "Host")) copy(host, sizeof host, v);
        else if (!strcmp(line, "Port")) port = atoi(v);
        else if (!strcmp(line, "Key")) copy(key, sizeof key, v);
        else if (!strcmp(line, "Size")) copy(size, sizeof size, v);
        else if (!strcmp(line, "LastSize")) copy(last_size, sizeof last_size, v);
        else if (!strcmp(line, "MaxSize")) copy(max_size, sizeof max_size, v);
        else if (!strcmp(line, "Viewer")) copy(viewer_option, sizeof viewer_option, v);
        else if (!strcmp(line, "Warned")) warned = !strcmp(v, "yes");
        else if (!strcmp(line, "Colours")) send_colours = strcmp(v, "no") != 0;
        else if (!strcmp(line, "Restart")) may_restart = strcmp(v, "no") != 0;
        else if (!strcmp(line, "Encryption")) encryption = strcmp(v, "none") ? SECURE_CHACHA20 : SECURE_NONE;
        else if (!strcmp(line, "Enforced")) {
            if (v[0] && strlen(enforced) + strlen(v) + 12 < sizeof enforced)
                sprintf(enforced + strlen(enforced), "Enforced: %s\n", v);
        }
        else if (!strcmp(line, "Downloads")) copy(downloads, sizeof downloads, v);
        else if (!strcmp(line, "BrowserData")) copy(browser_data, sizeof browser_data, v);
        else if (!strcmp(line, "KeepCache")) keep_cache = strcmp(v, "no") != 0;
        else if (!strcmp(line, "HeartbeatPing")) ping_wanted = atoi(v);
        else if (!strcmp(line, "HeartbeatWait")) wait_wanted = atoi(v);
        else if (!strcmp(line, "DownloadFolder")) copy(download_folder, sizeof download_folder, v);
        else if (!strcmp(line, "NameBTTF")) name_bttf = strcmp(v, "no") != 0;
    }
    fclose(f);
    if (!host[0] || host[0] == '-' || port < 2 || port > 65535)
        fail_setup("The settings are incomplete.");
}

static struct termios before;

/* Interrupted while the key was being typed: show typing again. */
static void echo_again(int sig)
{
    (void)sig;
    tcsetattr(0, TCSAFLUSH, &before);
    _exit(1);
}

/* Remove what a save that was cut short left behind, as it has the key in it. */
static void remove_leftovers(void)
{
    static const char name[] = "bttf-client.conf.";
    char path[PATHLEN + 300], *end;
    struct dirent *e;
    long pid;
    DIR *d;

    sprintf(path, "%s/" FOLDER, home);
    d = opendir(path);
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, name, sizeof name - 1) || strlen(e->d_name) > 250)
            continue;
        pid = strtol(e->d_name + sizeof name - 1, &end, 10);
        if (pid <= 0 || *end || kill((pid_t)pid, 0) == 0 || errno != ESRCH)
            continue;           /* not ours, or that program is still running */
        sprintf(path, "%s/" FOLDER "/%s", home, e->d_name);
        unlink(path);
    }
    if (d)
        closedir(d);
}

/*
 * Put these lines in the settings file, in place of the older ones with the same names,
 * and keep the rest. The new file replaces the old one only when it is safely on the disk.
 */
static void save(const char *lines, int only_if_there)
{
    char path[PATHLEN + 32], fresh[PATHLEN + 64], line[LINE];
    const char *p;
    FILE *in, *out = NULL;
    int fd, ok, whole = 1;

    config_path(path);
    if (!(in = fopen(path, "r")) && only_if_there)
        fail("Cannot read", path);
    remove_leftovers();
    sprintf(fresh, "%s.%ld", path, (long)getpid());
    unlink(fresh);
    fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || !(out = fdopen(fd, "w")))
        fail("Cannot write", fresh);
    if (!in)
        fprintf(out, "Spec: %d\n", SPEC);
    fputs(lines, out);
    while (in && fgets(line, sizeof line, in)) {
        for (p = lines; p; p = (p = strchr(p, '\n')) && p[1] ? p + 1 : NULL)
            if (!strncmp(p, line, strcspn(line, ":") + 1))
                break;
        if (p)
            continue;
        fputs(line, out);
        whole = strchr(line, '\n') != NULL;
    }
    if (!whole)
        fputs("\n", out);
    ok = !(in && ferror(in)) && !ferror(out) && !fflush(out) && !fsync(fd);
    if (in)
        fclose(in);
    if (fclose(out) || !ok || rename(fresh, path) < 0) {
        unlink(fresh);
        fail("Cannot write", path);
    }
}

static void setup(char *where)
{
    char path[PATHLEN + 32], lines[LINE + 300], *colon;
    struct termios quiet;
    int tty = isatty(0), i, c = '\n';

    if ((colon = strchr(where, ':'))) {
        *colon = 0;
        port = atoi(colon + 1);
    }
    if (!where[0] || where[0] == '-' || strlen(where) > 250 || port < 2 || port > 65535)
        fail("usage: bttf -setup HOST[:PORT]", NULL);
    if (tty) {
        printf("Key (it is not shown; press Enter to get it from a new server): ");
        fflush(stdout);
        tcgetattr(0, &before);
        signal(SIGINT, echo_again);
        signal(SIGQUIT, echo_again);
        signal(SIGTERM, echo_again);
        signal(SIGHUP, echo_again);
        quiet = before;
        quiet.c_lflag &= ~ECHO;
        tcsetattr(0, TCSAFLUSH, &quiet);
    }
    if (!fgets(key, sizeof key, stdin))
        key[0] = 0;
    if (strlen(key) == sizeof key - 1 && key[sizeof key - 2] != '\n')
        c = getchar();
    if (tty) {
        tcsetattr(0, TCSAFLUSH, &before);
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        printf("\n");
    }
    if (c != '\n' && c != EOF)
        fail("That key is too long. Nothing was saved.", NULL);
    for (i = strlen(key); i > 0 && blank(key[i - 1]); i--)
        key[i - 1] = 0;
    for (i = 0; key[i]; i++)
        if (key[i] < ' ' || key[i] > '~')
            fail("That key has a character that isn't plain ASCII. Nothing was saved.", NULL);
    if (key[0] == ' ')
        fail("That key starts with a space. Nothing was saved.", NULL);

    sprintf(lines, "Host: %s\nPort: %d\nKey: %s\n", where, port, key);
    save(lines, 0);
    config_path(path);
    printf("Saved in %s\n", path);
    if (!key[0])
        printf("There is no key. The first start asks the server for it.\n");
}

/* ---- the warning before the first start ---- */

/* Ask with a dialog, or in the shell if there is none. Return 1 to go on. */
static int accepts_risk(void)
{
    static const char dialog[] = XCONFIRM " -c -header BTTF -icon warning"
        " -t 'You turned Display Encryption off: what you see in this browser crosses the network unencrypted.'"
        " -t 'Others on the network could read it or change it. What you type stays encrypted.'"
        " -t 'Do not use it for banking, showing passwords or anything else sensitive.'"
        " -b Cancel -B Continue";
    char answer[LINE];
    int status;
    FILE *f;

    answer[0] = 0;
    if (!access(XCONFIRM, X_OK)) {
        if (!(f = popen(dialog, "r")))
            fail("Cannot show the network warning.", NULL);
        if (!fgets(answer, sizeof answer, f))
            answer[0] = 0;
        status = pclose(f);
        /* 255: xconfirm could not start. 127: the shell could not run it. */
        if (!answer[0] && WIFEXITED(status) && WEXITSTATUS(status) >= 127)
            fail("Cannot show the network warning.", NULL);
        return !strncmp(answer, "Continue", 8);
    }
    if (!isatty(0) || !isatty(2))
        fail("Start it from a shell the first time, to read a warning.", NULL);
    fprintf(stderr, "You turned Display Encryption off: what you see in this browser crosses the network unencrypted.\n"
            "Others on the network could read it or change it. What you type stays encrypted.\n"
            "Do not use it for banking, showing passwords or anything else sensitive.\n"
            "Continue? (yes or no) ");
    return fgets(answer, sizeof answer, stdin) && !strcmp(answer, "yes\n");
}

/* ---- settings from another version ---- */

/* The number in the file's line "Spec", 1 without one, or 0 if it makes no sense. */
static int read_spec(const char *path)
{
    char line[LINE], *v;
    FILE *f = fopen(path, "r");
    int spec = 1;

    while (f && fgets(line, sizeof line, f))
        if ((v = value_of(line)) && !strcmp(line, "Spec"))
            spec = v[0] && strlen(v) < 6 && strspn(v, "0123456789") == strlen(v) ? atoi(v) : 0;
    if (f)
        fclose(f);
    return spec;
}

/* Put the file aside, and make one with only the address and the key in it. */
static void start_fresh(const char *path)
{
    char aside[PATHLEN + 64], fresh[PATHLEN + 64], line[LINE], copy_of[LINE], *v;
    FILE *in = NULL, *out = NULL;
    int fd, i = 1, ok;

    do
        sprintf(aside, "%s.old-%d", path, i++);
    while (link(path, aside) < 0 && errno == EEXIST && i < 1000);
    if (access(aside, F_OK) || !(in = fopen(aside, "r")))
        fail("Cannot write", aside);
    sprintf(fresh, "%s.%ld", path, (long)getpid());
    unlink(fresh);
    fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || !(out = fdopen(fd, "w")))
        fail("Cannot write", fresh);
    fprintf(out, "Spec: %d\n", SPEC);
    while (fgets(line, sizeof line, in)) {
        strcpy(copy_of, line);
        if ((v = value_of(line)) && (!strcmp(line, "Host") || !strcmp(line, "Port") || !strcmp(line, "Key")))
            fputs(copy_of, out);
    }
    fclose(in);
    ok = !ferror(out) && !fflush(out) && !fsync(fd);
    if (fclose(out) || !ok || rename(fresh, path) < 0) {
        unlink(fresh);
        fail("Cannot write", path);
    }
}

/*
 * The file may come from a newer BTTF, or from one so old that this one can't use it. Then the user decides, and
 * nothing in it changes before that. What the user starts from here isn't asked again.
 */
static void check_spec(void)
{
    static char asked[40];
    static const char newer[] = "Your settings are from a newer version of BTTF than this one.";
    static const char older[] = "Your settings are from an older version of BTTF, and this one no longer understands all of them.";
    char path[PATHLEN + 32], command[2000], answer[LINE], *before_us = getenv("BTTF_SPEC");
    const char *what;
    int spec, status;
    FILE *f;

    config_path(path);
    spec = read_spec(path);
    if ((spec >= OLDEST_SPEC && spec <= SPEC) || (before_us && atoi(before_us) == spec))
        return;
    what = spec > SPEC ? newer : older;
    answer[0] = 0;
    if (getenv("DISPLAY") && !access(XCONFIRM, X_OK)) {
        sprintf(command, "%s -c -header BTTF -icon question -t '%s'"
                " -t 'Continue uses what it understands, and leaves the rest as it is.'"
                " -t 'Start Fresh keeps the address and the key, and puts the old file aside.'"
                " -b Quit -b 'Start Fresh' -B Continue", XCONFIRM, what);
        if (!(f = popen(command, "r")))
            fail("Cannot ask what to do with settings from another version.", NULL);
        if (!fgets(answer, sizeof answer, f))
            answer[0] = 0;
        status = pclose(f);
        if (!answer[0] && WIFEXITED(status) && WEXITSTATUS(status) >= 127)
            fail("Cannot ask what to do with settings from another version.", NULL);
    } else if (isatty(0) && isatty(2)) {
        fprintf(stderr, "%s\nContinue uses what it understands, and leaves the rest as it is.\n"
                "Fresh keeps the address and the key, and puts the old file aside.\n"
                "What now? (continue, fresh or quit) ", what);
        if (!fgets(answer, sizeof answer, stdin))
            answer[0] = 0;
    } else
        fail(what, "Start bttf from the desktop or a shell, to choose what to do.");
    if (!strncmp(answer, "Start Fresh", 11) || !strcmp(answer, "fresh\n"))
        start_fresh(path);
    else if (!strncmp(answer, "Continue", 8) || !strcmp(answer, "continue\n")) {
        sprintf(asked, "BTTF_SPEC=%d", spec);
        putenv(asked);
    } else
        exit(0);
}

/* Without encryption, warn once for each user. The answer is kept with the settings. */
static void warn_once(void)
{
    if (warned || encryption != SECURE_NONE)
        return;
    if (!accepts_risk())
        exit(0);
    save("Warned: yes\n", 1);
}

/* ---- the desktop's colours ---- */

static const char *const wanted[] = {
    "BasicBackground", "TextForeground", "TextFieldBackground", "TextSelectedBackground",
    "TextSelectedForeground", "ScrollBarTroughColor", "ScrollBarControlBackground",
    "ButtonBackground", "ObliqueLabelFont", NULL
};

static char found[sizeof wanted / sizeof wanted[0]][LINE];

/* The scheme's name is the "*scheme:" line in ~/.Sgiresources. */
static int scheme_name(char *name, int room)
{
    char path[PATHLEN + 32], line[LINE], *v;
    FILE *f;

    name[0] = 0;
    sprintf(path, "%s/.Sgiresources", home);
    if (!(f = fopen(path, "r")))
        return 0;
    while (fgets(line, sizeof line, f))
        if ((v = value_of(line)) && !strcmp(line, "*scheme"))
            copy(name, room, v);
    fclose(f);
    return name[0] && name[0] != '.' && !strchr(name, '/') && strlen(name) < 100;
}

/*
 * Note the values of the names we want; a later file wins. The files hold a version for
 * each of three gamma ranges, under #ifdef. IRIX uses GAMMA_1_0 at the usual
 * settings, so take that one and anything outside an #ifdef.
 */
static void read_palette(const char *path)
{
    char line[LINE], word[LINE], name[LINE], value[LINE];
    int depth = 0, skipping = 0, i;     /* skipping: the depth that turned us off */
    FILE *f = fopen(path, "r");

    if (!f)
        return;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (blank(*p)) p++;
        if (*p++ != '#')
            continue;
        name[0] = value[0] = 0;
        if (sscanf(p, "%s %s %s", word, name, value) < 1)
            continue;
        if (!strncmp(word, "if", 2)) {
            int on = !strcmp(name, "GAMMA_1_0");
            depth++;
            if (!strcmp(word, "ifndef"))
                on = !on;
            if (!skipping && !on)
                skipping = depth;
        } else if (!strncmp(word, "el", 2)) {
            if (skipping == depth) skipping = 0;
            else if (!skipping) skipping = depth;
        } else if (!strcmp(word, "endif")) {
            if (skipping == depth) skipping = 0;
            if (depth) depth--;
        } else if (!strcmp(word, "define") && !skipping && value[0]) {
            for (i = 0; wanted[i]; i++)
                if (!strcmp(name, wanted[i]))
                    strcpy(found[i], value);
        }
    }
    fclose(f);
}

/* Read one file of the scheme: the user's own copy, or else the system's. */
static void read_file(const char *machine, const char *scheme, const char *file)
{
    char path[PATHLEN + LINE + 300];

    sprintf(path, "%s/.desktop-%s/schemes/%s/%s", home, machine, scheme, file);
    if (access(path, R_OK) < 0)
        sprintf(path, "%s/%s/%s", SCHEMES, scheme, file);
    read_palette(path);
}

/* Add "Name: value" lines for what the scheme sets. */
static void add_colours(char *body)
{
    static const char *const files[] = { "BaseColorPalette", "FontPalette", NULL };
    char scheme[LINE], machine[256];
    int i;

    if (!scheme_name(scheme, sizeof scheme))
        return;
    if (gethostname(machine, sizeof machine) < 0)
        machine[0] = 0;
    machine[sizeof machine - 1] = 0;
    /* A scheme holds only what differs from the one called Base. */
    for (i = 0; files[i]; i++) {
        read_file(machine, "Base", files[i]);
        read_file(machine, scheme, files[i]);
    }
    for (i = 0; wanted[i]; i++)
        if (found[i][0] && strlen(body) + strlen(wanted[i]) + strlen(found[i]) + 4 < BODY)
            sprintf(body + strlen(body), "%s: %s\n", wanted[i], found[i]);
}

/* ---- the window ---- */

/* The size of one monitor. Two of them make one wide screen. */
void monitor_size(Display *d, int *width, int *height)
{
    int screens;

    *width = DisplayWidth(d, DefaultScreen(d));
    *height = DisplayHeight(d, DefaultScreen(d));
    screens = (int)((double)*width / *height / 1.6 + 0.5);
    if (screens > 1)
        *width /= screens;
}

/* Pick a size that fits, and the middle of the monitor that the mouse is on. */
static void place_window(char *geometry, int bars)
{
    Display *d = XOpenDisplay(NULL);
    Window w;
    int width, height, x, y, wx, wy, want_w = 1280, want_h = 960, most_w = 1280, most_h = 960, left;
    unsigned int mask;

    if (!d)
        fail("Cannot open this SGI's display. Start it from the desktop.", NULL);
    monitor_size(d, &width, &height);
    if (!XQueryPointer(d, DefaultRootWindow(d), &w, &w, &x, &y, &wx, &wy, &mask))
        x = 0;
    XCloseDisplay(d);
    left = x / width * width;
    if (sscanf(!strcmp(size, "last") ? last_size : size, "%dx%d", &want_w, &want_h) != 2) {
        want_w = 1280;
        want_h = 960;
    }
    if (!strcmp(max_size, "none")) {    /* the server opens no larger; the window grows later */
        most_w = 2560;
        most_h = 2048;
    } else if (sscanf(max_size, "%dx%d", &most_w, &most_h) != 2 || most_w < 640 || most_h < 480) {
        most_w = 1280;
        most_h = 960;
    }
    if (want_w > most_w) want_w = most_w;
    if (want_h > most_h) want_h = most_h;
    /* Leave room for the frame, the title bar and any bars of our own. */
    if (want_w > width - 16) want_w = width - 16;
    if (want_h > height - 48 - bars) want_h = height - 48 - bars;
    if (want_w < 640) want_w = 640;     /* the server's smallest */
    if (want_h < 480) want_h = 480;
    sprintf(size, "%dx%d", want_w, want_h);
    x = left + (width > want_w ? (width - want_w) / 2 : 0);
    y = height - 32 - bars > want_h ? (height - 32 - bars - want_h) / 2 : 0;
    sprintf(geometry, "+%d+%d", x, y);
}

/* ---- the conversation ---- */

static void ring(int sig)
{
    /* Only here to interrupt a slow call. Ring again in case none was waiting. */
    (void)sig;
    alarm(1);
}

static struct sockaddr_in server_at;    /* where the last call went */

static int dial_port(int number)
{
    struct sockaddr_in to;
    struct hostent *h;
    int fd;

    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)number);
    to.sin_addr.s_addr = inet_addr(host);
    if (to.sin_addr.s_addr == (unsigned int)-1) {
        if (!(h = gethostbyname(host)) || h->h_addrtype != AF_INET)
            fail("This SGI does not know the machine", host);
        memcpy(&to.sin_addr, h->h_addr_list[0], sizeof to.sin_addr);
    }
    server_at = to;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    alarm(CONNECT_SECONDS);
    if (fd < 0 || connect(fd, (struct sockaddr *)&to, sizeof to) < 0)
        fail(pairing ? "No server answered there. Is it running, and is this its address?\nbttf:  "
                     : "The browser's machine did not answer:", host);
    alarm(0);
    return fd;
}

static int dial(void)
{
    return dial_port(port);
}

/* Read one line within the time, without its end. Return 0 on failure. "s" is NULL before the encrypted part. */
static int read_line(Secure *s, int fd, char *line, int room, int seconds)
{
    int n = 0;

    alarm(seconds);
    while (n < room - 1) {
        if ((s ? secure_read(s, fd, line + n, 1) : read(fd, line + n, 1)) != 1)
            break;
        if (line[n] == '\n') {
            line[n] = 0;
            alarm(0);
            return 1;
        }
        n++;
    }
    alarm(0);
    line[0] = 0;
    return 0;
}

/* A continued line starts with two more spaces, and window.c puts it under the first. */
static void check_protocol(int theirs)
{
    if (theirs < PROTOCOL)
        fail("The server is older than this client, and they don't work together.\n"
             "bttf:   To update it, run this on the server's PC or Mac:\n"
             "bttf:   sh bttf-server.sh update", NULL);
    if (theirs > PROTOCOL)
        fail("This client is older than the server, and they don't work together.\n"
             "bttf:   Get a newer client for this SGI from:\n"
             "bttf:   https://github.com/littlejackal/irix-bttf/releases", NULL);
}

/* Read a greeting, and return the server's one-time number in it: 32 hexadecimal digits. */
static void read_greeting(Secure *s, int fd, char *nonce)
{
    char line[LINE];
    int protocol = 0;

    nonce[0] = 0;
    if (!read_line(s, fd, line, sizeof line, CONNECT_SECONDS)
        || sscanf(line, "WHISPERER %4d %32[0-9a-f]", &protocol, nonce) < 1)
        fail("This is not the browser's settings port:", host);
    check_protocol(protocol);
    if (strlen(nonce) != 32)
        fail("This is not the browser's settings port:", host);
}

/* Start the encrypted connection, and say what it is for: 's' for the settings, 'v' for the picture, 'f' for files, 0 to get the key. */
static Secure *start_secure(int fd, char target)
{
    char nonce[40];
    unsigned char bytes[SECURE_NONCE];
    unsigned int v;
    int i, why;
    Secure *s;

    read_greeting(NULL, fd, nonce);
    for (i = 0; i < SECURE_NONCE; i++) {
        sscanf(nonce + 2 * i, "%2x", &v);
        bytes[i] = (unsigned char)v;
    }
    alarm(CONNECT_SECONDS);
    s = secure_connect(fd, key, bytes, &why);
    if (!s && why == SECURE_KEY && pairing) {
        failed = NEEDS_KEY;
        fail("This is not the server's key.", NULL);
    }
    if (!s && why == SECURE_KEY)
        fail("The server refused:", "The key or the message was not accepted.");
    if (!s && why == SECURE_NO_RANDOM)
        fail("This version of IRIX has no /dev/urandom, which encryption needs.", NULL);
    if (!s || (target && secure_write(s, fd, &target, 1) != 1))
        fail("The connection broke while sending to", host);
    alarm(0);
    return s;
}

/*
 * There is no key yet, so ask the server for it. It gives it to the first SGI that connects, for some
 * minutes after its start or after "pair", and only counts this as done once we have saved it.
 */
static void get_key(void)
{
    char line[LINE], text[2 * LINE];
    int fd = dial(), i, n;
    Secure *s = start_secure(fd, 0);

    if (!read_line(s, fd, line, sizeof line, CONNECT_SECONDS))
        fail("The connection broke while getting the key from", host);
    if (!strncmp(line, "NO ", 3))
        failed = NEEDS_KEY;
    if (!strcmp(line, "NO late") && pairing)
        fail("This server no longer gives its key by itself. Type the key here.\n"
             "bttf:   Or run this on the server's PC or Mac, and connect again:\n"
             "bttf:   sh bttf-server.sh pair", NULL);
    if (!strcmp(line, "NO paired") && pairing)
        fail("Another computer already has this server's key. If it is yours,\n"
             "bttf:   type the key here. Or run this on the server's PC or Mac, and connect again:\n"
             "bttf:   sh bttf-server.sh pair\n"
             "bttf:   If you don't know that computer, make a new key: run it with remove, then with start.", NULL);
    if (!strcmp(line, "NO late"))
        fail("The time to get this server's key by itself is over.\n"
             "bttf:   On the server's PC or Mac, run this and try again:\n"
             "bttf:   sh bttf-server.sh pair\n"
             "bttf:   Or type its key in the settings.", NULL);
    if (!strcmp(line, "NO paired"))
        fail("Another computer already has this server's key.\n"
             "bttf:   If it is yours, run this on the server's PC or Mac and try again:\n"
             "bttf:   sh bttf-server.sh pair\n"
             "bttf:   If you don't know it, make a new key: run it with remove, then with start.", NULL);
    n = strlen(line);
    for (i = 4; i < n && line[i] >= (i == 4 ? '!' : ' ') && line[i] <= '~'; i++)
        ;
    if (strncmp(line, "KEY ", 4) || n < 5 || i < n || n - 4 >= (int)sizeof key)
        fail("The server sent no usable key:", host);
    if (pairing)
        sprintf(text, "Host: %s\nPort: %d\nKey: %s\n", host, port, line + 4);
    else
        sprintf(text, "Key: %s\n", line + 4);
    save(text, !pairing);
    strcpy(key, line + 4);
    alarm(CONNECT_SECONDS);
    if (secure_write(s, fd, "y", 1) != 1)
        fprintf(stderr, "bttf: The server may not know that this SGI has its key.\n");
    alarm(0);
    close(fd);
    secure_free(s);
}

/* What the viewer (viewer/tightvnc/vncviewer/sockets.c) uses in place of read() and write() */
static int viewer_connected(int fd)
{
    secure = start_secure(fd, 'v');
    signal(SIGALRM, SIG_DFL);
    return encryption == SECURE_CHACHA20 || secure_ask(secure, fd, encryption);
}

static int viewer_read(int fd, char *out, int n)
{
    int got = secure_read(secure, fd, out, n);

    ReportEncryption(secure_mode(secure));
    if (got < 0 && errno == EIO)
        fprintf(stderr, "bttf: The connection was tampered with, or it broke.\n");
    return got;
}

static int viewer_write(int fd, char *data, int n)
{
    return secure_write(secure, fd, data, n);
}

/* The user chose another encryption while the browser is open. */
static int viewer_encrypt(int fd, int how)
{
    return how < SECURE_NONE || how > SECURE_CHACHA20 || secure_ask(secure, fd, how);
}

/* The key comes first on standard input, then the password that the viewer reads itself. */
static int run_as_viewer(int argc, char **argv)
{
    int n = 0;

    while (n < (int)sizeof key - 1 && read(0, key + n, 1) == 1 && key[n] != '\n')
        n++;
    key[n] = 0;
    into = "";                          /* no dialogs: the window shows what went wrong */
    copy(host, sizeof host, argv[argc - 1]);
    if (getenv("BTTF_ENCRYPTION"))
        encryption = atoi(getenv("BTTF_ENCRYPTION"));
    ViewerConnected = viewer_connected;
    ViewerRead = viewer_read;
    ViewerWrite = viewer_write;
    ViewerEncrypt = viewer_encrypt;
    return viewer_main(argc, argv);
}

/* Tell the window what the server can do, from "OK WIDTHxHEIGHT VERSION FEATURE=1 ...". One like 0.6.0 says only the size. */
static void tell_about(const char *answer)
{
    char text[LINE + 300];
    const char *p = strchr(answer + 3, ' ');
    int i;

    sprintf(text, "about: %s %d %.150s\n", host, port, p && p[1] ? p + 1 : "older");
    for (i = 0; text[i + 1]; i++)
        if (text[i] < ' ' || text[i] > '~')
            text[i] = '?';
    write(1, text, strlen(text));
}

/*
 * What the server says is still there after a session whose files belong on this SGI: "NAME=FILES/BYTES ...". What the
 * settings keep there is no mistake: the cache, and the data of sessions that don't use this SGI's.
 */
static void tell_leftovers(const char *answer)
{
    static const struct { const char *name, *text; int gone; } what[] = {
        {"downloads=", "Downloads", 1}, {"browser=", "Browser data", 1}, {"temporary=", "Temporary files", 1},
        {"cache=", "Cache", 0}, {"own=", "Server's own browser data", 0}
    };
    const char *p;
    unsigned long count;
    double bytes;
    int i, gone, left = 0;

    if (!strchr(answer, '='))
        return;                         /* an older server */
    fprintf(stderr, "bttf: Left on the server after this session:\n");
    for (i = 0; i < (int)(sizeof what / sizeof what[0]); i++)
        if ((p = strstr(answer, what[i].name)) && sscanf(p + strlen(what[i].name), "%lu/%lf", &count, &bytes) == 2) {
            gone = what[i].gone || (!strcmp(what[i].name, "cache=") && !keep_cache);
            if (!count)
                fprintf(stderr, "bttf:   %-27snothing\n", what[i].text);
            else
                fprintf(stderr, "bttf:   %-27s%lu files, %.1f MB, %s\n", what[i].text, count, bytes / 1048576,
                        gone ? "SHOULD BE GONE" : "kept, as set");
            left |= count && gone;
        }
    fprintf(stderr, left ? "bttf: Some of it should have been deleted.\n" : "bttf: Everything that should be gone is gone.\n");
}

static void send_settings(const char *body, char *password)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    char line[LINE], message[BODY + 100], nonce[40];
    unsigned char sum[32];
    u32 bits;
    int fd = dial(), i, n;
    Secure *s = start_secure(fd, 's');

    read_greeting(s, fd, nonce);
    mac("settings", nonce, body, sum);
    for (i = 0; i < 32; i++)
        sprintf(message + i * 2, "%02x", sum[i]);
    sprintf(message + 64, " %d\n%s", (int)strlen(body), body);
    n = strlen(message);
    alarm(CONNECT_SECONDS);
    if (secure_write(s, fd, message, n) != n)
        fail("The connection broke while sending to", host);
    alarm(0);
    if (!read_line(s, fd, line, sizeof line, READY_SECONDS))
        fail("The browser did not get ready in time on", host);
    if (strncmp(line, "OK ", 3)) {
        for (i = 0; line[i]; i++)
            if (line[i] < ' ' || line[i] > '~')
                line[i] = '?';
        fail("The server refused:", strncmp(line, "NO ", 3) ? "unknown answer" : line + 3);
    }
    if (!strncmp(body, "About: ", 7))   /* not when closing or updating */
        tell_about(line);
    if (!strncmp(body, "Close: ", 7))
        tell_leftovers(line);
    close(fd);
    secure_free(s);

    /* The first 48 bits of the MAC in base 64, as serve-client does it. */
    mac("vnc", nonce, "", sum);
    for (i = 0; i < 8; i++) {
        bits = (u32)sum[i / 4 * 3] << 16 | (u32)sum[i / 4 * 3 + 1] << 8 | sum[i / 4 * 3 + 2];
        password[i] = alphabet[bits >> (18 - i % 4 * 6) & 63];
    }
    password[8] = 0;
}

/* ---- the connection for files ---- */

static int files_fd, files_parent;      /* the second one ends when the program that started us does */
static volatile int files_stop = 0;
static time_t files_until = 0;          /* the window has gone, and the server may still send the browser's data */

static void stop_files(int sig)
{
    (void)sig;
    files_stop = 1;
}

/* Like read(), but it also ends when the window has gone, or the server has said nothing for too long. */
static int files_get(char *out, int n)
{
    struct timeval most;
    fd_set set;
    int got;

    for (;;) {
        if (!secure_waiting(secure)) {
            FD_ZERO(&set);
            FD_SET(files_fd, &set);
            if (!files_until)
                FD_SET(files_parent, &set);
            most.tv_sec = files_until ? files_until - time(NULL) : SILENT_SECONDS;
            most.tv_usec = 0;
            if (most.tv_sec < 0)
                return 0;
            got = select((files_fd > files_parent ? files_fd : files_parent) + 1, &set, NULL, NULL, &most);
            if (files_stop)
                return 0;
            if (got > 0 && !files_until && FD_ISSET(files_parent, &set)) {
                if (strcmp(browser_data, "sgi"))
                    return 0;
                /* The server ends this connection once everything is here. Until then, don't hold up the window,
                 * which waits for the end of what we print. */
                files_until = time(NULL) + CLOSING_SECONDS;
                got = open("/dev/null", O_WRONLY);
                dup2(got, 1);
                dup2(got, 2);
                close(got);
                continue;
            }
            if (got < 0 && errno == EINTR)
                continue;
            if (got <= 0)
                return -1;
        }
        got = secure_read(secure, files_fd, out, n);
        if (got >= 0 || (errno != EINTR && errno != EAGAIN) || files_stop)
            return got;
    }
}

static int files_put(const char *data, int n)
{
    return secure_write(secure, files_fd, data, n);
}

/* The window reads these lines: see window.c. In one write, as the viewer has the same pipe. */
static void files_progress(const char *name, unsigned int have, unsigned int total, int state)
{
    char line[LINE];

    sprintf(line, "download: %d %u %u %.300s\n", state, have, total, name);
    write(1, line, strlen(line));
}

/* The name that a download has got, if one like it was there already. The news that it is saved comes next. */
static void files_placed(const char *path)
{
    char line[LINE];

    sprintf(line, "download: as %.300s\n", strrchr(path, '/') + 1);
    write(1, line, strlen(line));
}

/* Delete a file, or a folder and all in it. Links are only deleted themselves. */
static void delete_all(const char *path)
{
    char inside[PATHLEN];
    struct dirent *e;
    struct stat st;
    DIR *d;

    if (lstat(path, &st) < 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    if ((d = opendir(path))) {
        while ((e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..") && strlen(path) + strlen(e->d_name) + 2 <= PATHLEN) {
                sprintf(inside, "%s/%s", path, e->d_name);
                delete_all(inside);
            }
        closedir(d);
    }
    rmdir(path);
}

/* Copy a folder of the browser's data. Returns 0 if something could not be copied. */
static int copy_all(const char *from, const char *to)
{
    char a[PATHLEN], b[PATHLEN], piece[8192];
    struct dirent *e;
    struct stat st;
    int in, out, n = 0, good = 1;
    DIR *d;

    if (mkdir(to, 0700) < 0 || !(d = opendir(from)))
        return 0;
    while (good && (e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        if (strlen(from) + strlen(e->d_name) + 2 > PATHLEN || strlen(to) + strlen(e->d_name) + 2 > PATHLEN) {
            good = 0;
            break;
        }
        sprintf(a, "%s/%s", from, e->d_name);
        sprintf(b, "%s/%s", to, e->d_name);
        if (lstat(a, &st) < 0)
            good = 0;
        else if (S_ISDIR(st.st_mode))
            good = copy_all(a, b);
        else if (S_ISREG(st.st_mode)) {
            in = open(a, O_RDONLY);
            out = open(b, O_WRONLY | O_CREAT | O_EXCL, 0600);
            while (in >= 0 && out >= 0 && (n = read(in, piece, sizeof piece)) > 0)
                if (write(out, piece, n) != n) {
                    n = -1;
                    break;
                }
            if (in < 0 || out < 0 || n < 0)
                good = 0;
            if (in >= 0)
                close(in);
            if (out >= 0 && close(out) < 0)
                good = 0;
        }
    }
    closedir(d);
    return good;
}

/* The browser has closed, and its data here is complete. Keep a second copy, for a file that gets damaged. */
static int keep_good_copy(void)
{
    char from[PATHLEN], new_one[PATHLEN], old[PATHLEN], to[PATHLEN];

    sprintf(from, "%s/" FOLDER "/browser/chromium", home);
    sprintf(new_one, "%s/" FOLDER "/browser/chromium.new", home);
    sprintf(old, "%s/" FOLDER "/browser/chromium.old", home);
    sprintf(to, "%s/" FOLDER "/browser/chromium.good", home);
    delete_all(new_one);
    if (!copy_all(from, new_one)) {
        delete_all(new_one);
        return 0;
    }
    delete_all(old);
    rename(to, old);
    if (rename(new_one, to) < 0)
        return 0;
    delete_all(old);
    return 1;
}

/* A folder that only the user can open, below ~/.bttf. */
static void private_folder(char *path, const char *name)
{
    struct stat st;

    sprintf(path, "%s/" FOLDER "%s", home, name);
    if (mkdir(path, 0700) < 0 && errno != EEXIST)
        fail("Cannot make the folder", path);
    if (stat(path, &st) < 0 || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || chmod(path, 0700) < 0)
        fail("Cannot use the folder", path);
}

/*
 * Make ~/.bttf, and the first time copy the settings of 0.6.0 and older there. Their own file stays as it is, for
 * those versions. The copy can be read by whoever could read the old one, so that the user still hears about that.
 */
static void find_settings(void)
{
    char path[PATHLEN + 32], old[PATHLEN + 32], fresh[PATHLEN + 64], piece[1024];
    struct stat st;
    int in, out, n = 0, good;

    private_folder(path, "");
    config_path(path);
    if (!access(path, F_OK))
        return;
    sprintf(old, "%s/" OLD_CONFIG, home);
    if ((in = open(old, O_RDONLY)) < 0)
        return;
    if (fstat(in, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != getuid()) {
        close(in);
        return;
    }
    sprintf(fresh, "%s.%ld", path, (long)getpid());
    unlink(fresh);
    if ((out = open(fresh, O_WRONLY | O_CREAT | O_EXCL, 0600)) < 0)
        fail("Cannot write", fresh);
    sprintf(piece, "Spec: %d\n", SPEC);
    n = strlen(piece);
    if (write(out, piece, n) == n)
        while ((n = read(in, piece, sizeof piece)) > 0 && write(out, piece, n) == n)
            ;
    good = !n && !fsync(out) && !fchmod(out, st.st_mode & 0777);
    close(in);
    if (close(out) || !good || rename(fresh, path) < 0) {
        unlink(fresh);
        fail("Cannot write", path);
    }
}

/* The folder for downloads, made if need be. */
static void find_download_folder(char *folder)
{
    struct stat st;

    if (download_folder[0] == '/')
        copy(folder, PATHLEN, download_folder);
    else
        sprintf(folder, "%s/Downloads", home);
    if (stat(folder, &st) < 0 && mkdir(folder, 0777) < 0)
        fail("Cannot make the folder for downloads:", folder);
    if (stat(folder, &st) < 0 || !S_ISDIR(st.st_mode) || access(folder, W_OK | X_OK))
        fail("Cannot save in the folder for downloads:", folder);
}

/*
 * Connect for files, in a process of its own, before the browser opens. Returns 1 when it is ready. If it can't,
 * it has said why, and the browser opens without it.
 */
static int start_files(const char *launch)
{
    char *replaces = getenv("BTTF_REPLACES");
    char folder[PATHLEN], data[PATHLEN], good[PATHLEN], body[200], message[300], nonce[40], line[LINE], done = 0;
    int ready[2], life[2], i, count = 0;
    unsigned char sum[32];
    struct sigaction act;
    FilesUser user;
    Folder folders[3];
    pid_t pid;

    if (pipe(ready) < 0 || pipe(life) < 0 || (pid = fork()) < 0)
        return 0;
    if (pid) {
        close(ready[1]);
        close(life[0]);
        fcntl(life[1], F_SETFD, 1);     /* it stays open until we end */
        while ((i = read(ready[0], &done, 1)) < 0 && errno == EINTR)
            ;
        close(ready[0]);
        if (i != 1)
            close(life[1]);
        return i == 1;
    }
    nice(5);                            /* decryption fills a slow processor, and the picture comes first */
    setpgid(0, 0);                      /* the window ends us with a signal to all, and we have to clean up first */
    close(ready[0]);
    close(life[1]);
    fcntl(life[0], F_SETFD, 1);
    memset(folders, 0, sizeof folders);
    if (!strcmp(downloads, "sgi")) {
        find_download_folder(folder);
        folders[count].name = "downloads";
        folders[count].path = folder;
        folders[count++].only_new = 1;
    }
    if (!strcmp(browser_data, "sgi")) {
        private_folder(data, "");
        private_folder(data, "/browser");
        private_folder(good, "/browser/chromium.good");
        private_folder(data, "/browser/chromium");
        folders[count].name = "browser";
        folders[count++].path = data;
        folders[count].name = "good";
        folders[count++].path = good;
    }
    files_fd = dial_port(port + 1);
    files_parent = life[0];
    secure = start_secure(files_fd, 'f');
    read_greeting(secure, files_fd, nonce);
    sprintf(body, "Launch: %s\n%s%s", launch, strcmp(browser_data, "sgi") ? "" : "BrowserData: sgi\n",
            keep_cache ? "" : "KeepCache: no\n");
    if (replaces && replaces[0] && strlen(replaces) <= 32)
        sprintf(body + strlen(body), "Replaces: %s\n", replaces);
    mac("files", nonce, body, sum);
    for (i = 0; i < 32; i++)
        sprintf(message + i * 2, "%02x", sum[i]);
    sprintf(message + 64, " %d\n%s", (int)strlen(body), body);
    if (secure_write(secure, files_fd, message, strlen(message)) < 0
        || !read_line(secure, files_fd, line, sizeof line, CONNECT_SECONDS) || strcmp(line, "OK files"))
        fail("The server refused the connection for files.", NULL);
    if (!strcmp(downloads, "sgi")) {
        write(1, "download: folder ", 17);
        write(1, folder, strlen(folder));
        write(1, "\n", 1);
    }
    write(ready[1], "y", 1);
    close(ready[1]);
    memset(&act, 0, sizeof act);
    act.sa_handler = stop_files;
    sigaction(SIGTERM, &act, NULL);
    sigaction(SIGHUP, &act, NULL);
    memset(&user, 0, sizeof user);
    user.get = files_get;
    user.put = files_put;
    user.progress = files_progress;
    user.placed = files_placed;
    user.clean = keep_good_copy;
    i = files_serve(&user, folders, count);
    if (i < 0 && !files_stop)
        write(1, "download: lost\n", 15);
    _exit(0);
    return 0;
}

/*
 * Whether the server is there: 1 if it greets, 0 if nothing comes back, -1 if its machine says that it isn't running.
 * This makes a connection of its own and ends it after the greeting, which the server doesn't mind. It looks nothing up,
 * as the network may be gone.
 */
static int look_for_server(int number)
{
    struct timeval most;
    fd_set set;
    char word[10];
    int fd = socket(AF_INET, SOCK_STREAM, 0), error = 0, n = 0, got, result = 0;
#ifdef __sgi
    int size = sizeof error;
#else
    socklen_t size = sizeof error;
#endif

    if (fd < 0)
        return 1;                       /* our own trouble, not the server's */
    server_at.sin_port = htons((unsigned short)number);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    if (connect(fd, (struct sockaddr *)&server_at, sizeof server_at) < 0 && errno != EINPROGRESS) {
        result = errno == ECONNREFUSED ? -1 : 0;
        close(fd);
        return result;
    }
    most.tv_sec = LOOK_WAIT;
    most.tv_usec = 0;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    if (select(fd + 1, NULL, &set, NULL, &most) > 0) {
        getsockopt(fd, SOL_SOCKET, SO_ERROR, (void *)&error, &size);
        if (error)
            result = error == ECONNREFUSED ? -1 : 0;
        else
            while (n < (int)sizeof word) {
                most.tv_sec = LOOK_WAIT;
                most.tv_usec = 0;
                FD_ZERO(&set);
                FD_SET(fd, &set);
                if (select(fd + 1, &set, NULL, NULL, &most) <= 0)
                    break;
                if ((got = read(fd, word + n, sizeof word - n)) <= 0) {
                    result = -1;        /* Docker answers for a container that is just stopping. */
                    break;
                }
                n += got;
            }
    }
    close(fd);
    return n == (int)sizeof word && !memcmp(word, "WHISPERER ", 10) ? 1 : result;
}

/*
 * The heartbeat: a process that sends a "." every second, a ping, and prints what comes back. That is "." too, or "e" when the
 * server has ended the session. First come the seconds that the server has agreed to, as "p1 w60 ". It prints "n" if there is no session any more, "t" if another window has it, and "o"
 * if the server knows no heartbeat. It ends when the connection does. Returns where to read, or -1.
 */
static pid_t heart = 0;

static int start_heart(void)
{
    char nonce[40], body[120], message[260], line[LINE], news[64], *launch = getenv("BTTF_LAUNCH");
    unsigned char sum[32];
    struct timeval most;
    fd_set set;
    time_t sent = 0;
    int out[2], fd, i, n, every = 1, patience = 0;
    Secure *s;

    if (!launch || strlen(launch) > 32 || pipe(out) < 0)
        return -1;
    if ((heart = fork()) != 0) {
        close(out[1]);
        if (heart > 0)
            return out[0];
        heart = 0;
        close(out[0]);
        return -1;
    }
    signal(SIGPIPE, SIG_DFL);           /* it also ends when nobody reads any more */
    close(out[0]);
    fd = open("/dev/null", O_WRONLY);   /* the window shows no trouble of this process */
    dup2(fd, 1);
    dup2(fd, 2);
    fd = dial();
    s = start_secure(fd, 's');
    read_greeting(s, fd, nonce);
    sprintf(body, "Heartbeat: %s\n", launch);
    if (ping_wanted > 0)
        sprintf(body + strlen(body), "Ping: %d\n", ping_wanted);
    if (wait_wanted > 0)
        sprintf(body + strlen(body), "Wait: %d\n", wait_wanted);
    mac("heartbeat", nonce, body, sum);
    for (i = 0; i < 32; i++)
        sprintf(message + i * 2, "%02x", sum[i]);
    sprintf(message + 64, " %d\n%s", (int)strlen(body), body);
    if (secure_write(s, fd, message, strlen(message)) < 0 || !read_line(s, fd, line, sizeof line, READY_SECONDS))
        _exit(1);
    if (sscanf(line, "OK heartbeat %d %d", &every, &patience) != 2 || every < 1 || every > 60 || patience < 1) {
        write(out[1], !strcmp(line, "NO taken") ? "t" : !strcmp(line, "NO closed") ? "n" : "o", 1);
        _exit(0);
    }
    sprintf(line, "p%d w%d ", every, patience);
    write(out[1], line, strlen(line));
    for (;;) {
        if (time(NULL) >= sent + every || time(NULL) < sent) {
            sent = time(NULL);
            if (secure_write(s, fd, ".", 1) != 1)
                _exit(1);
        }
        if (!secure_waiting(s)) {
            most.tv_sec = 0;
            most.tv_usec = 500000;
            FD_ZERO(&set);
            FD_SET(fd, &set);
            if (select(fd + 1, &set, NULL, NULL, &most) <= 0) {
                if (getppid() == 1)
                    _exit(0);
                continue;
            }
        }
        if ((n = secure_read(s, fd, news, sizeof news)) <= 0) {
            if (n < 0 && (errno == EINTR || errno == EAGAIN))
                continue;
            _exit(0);
        }
        write(out[1], news, n);
    }
}

static void end_heart(int from)
{
    if (from >= 0)
        close(from);
    if (heart > 0) {
        kill(heart, SIGKILL);
        waitpid(heart, (int *)0, 0);
    }
    heart = 0;
}

static int agreed_ping = 1, agreed_wait = 0;    /* seconds, see serve-client. A server without a heartbeat has no wait */

static void say_server(const char *what, time_t since)
{
    if (since)
        printf("server: %s %ld %d\n", what, (long)(time(NULL) - since), agreed_wait);
    else
        printf("server: %s\n", what);
    fflush(stdout);
}

/* Let the window connect once more. */
static void leave_for_new_start(pid_t child)
{
    say_server("back", 0);
    end_heart(-1);
    if (child > 0)
        kill(child, SIGKILL);
    exit(0);
}

/*
 * Wait for the end of the viewer, and listen to the heartbeat meanwhile. The window shows what this says:
 *     server: silent N W  nothing has come back for N seconds. The server waits for W in all, or 0 if it doesn't say
 *     server: stopped N W the same, but its machine answers
 *     server: still       it is there again, and the picture goes on
 *     server: back        it is there again, and the window has to connect once more
 * A server without a heartbeat is looked at every few seconds instead. Returns the viewer's status. "alive" ends when
 * the viewer does.
 */
static int watch(pid_t child, int alive)
{
    struct timeval most;
    fd_set set;
    char news[64];
    time_t now = time(NULL), started = now, good = now, looked = now, opened = now, ended = 0;
    int from = start_heart(), beats = 0, over = 0, gone = 0, status = 0, running = 1, there, shown = 1, misses = 0, i, n, top, *number = NULL;

    for (;;) {
        FD_ZERO(&set);
        top = -1;
        if (running)
            FD_SET(top = alive, &set);
        if (from >= 0) {
            FD_SET(from, &set);
            if (from > top)
                top = from;
        }
        most.tv_sec = 1;
        most.tv_usec = 0;
        if (select(top + 1, &set, NULL, NULL, &most) <= 0)
            FD_ZERO(&set);
        now = time(NULL);
        if (from >= 0 && FD_ISSET(from, &set)) {
            n = read(from, news, sizeof news);
            for (i = 0; i < n; i++)
                switch (news[i]) {
                case 'p': *(number = &agreed_ping) = 0; break;
                case 'w': *(number = &agreed_wait) = 0; break;
                case ' ': number = NULL; break;
                case '.': beats = 1; good = now; break;
                case 'n': gone = beats; break;
                case 'e':
                case 't': over = 1; break;
                default:
                    if (number && news[i] >= '0' && news[i] <= '9' && *number < 100000)
                        *number = *number * 10 + news[i] - '0';
                }
            if (n <= 0) {
                end_heart(from);
                from = -1;
            }
        }
        if (running && FD_ISSET(alive, &set)) {
            while (waitpid(child, &status, 0) < 0 && errno == EINTR)
                ;
            running = 0;
            ended = now;
            if (WIFEXITED(status) && WEXITSTATUS(status) && now - started < 10 && shown == 1)
                break;                  /* it couldn't start */
        }
        if (over) {                     /* the browser was closed, or another window has it */
            if (running && shown != 1)
                kill(child, SIGKILL);   /* its connection may be dead */
            if (!running)
                break;
            continue;
        }
        if (gone)
            leave_for_new_start(running ? child : 0);
        if (beats && from >= 0 && now - good < (agreed_ping > 2 ? 2 * agreed_ping + 1 : SILENT_BEATS)) {
            if (shown != 1) {
                if (!running || now - looked > GIVEN_UP_SECONDS)
                    leave_for_new_start(running ? child : 0);
                say_server("still", 0);
                shown = 1;
            }
            if (!running && now - ended >= 3)
                break;                  /* only the viewer has ended */
            looked = now;               /* so "looked" is when it was last well */
            misses = 0;
            continue;
        }
        if (beats && shown == 1 && running) {
            say_server("silent", good);
            shown = 0;
        }
        if (!beats && running && shown == 1 && !misses && now - looked < LOOK_SECONDS)
            continue;
        if (from >= 0 && now - opened < CONNECT_SECONDS && good < opened)
            continue;                   /* a new heartbeat needs a moment */
        there = look_for_server(port);
        now = time(NULL);
        if (there == 1 && beats) {
            if (!running)
                leave_for_new_start(0);
            end_heart(from);
            from = start_heart();
            opened = now + 1;           /* so that an old beat doesn't count for it */
            continue;
        }
        if (there == 1) {
            if (shown != 1 && (!running || now - looked > GIVEN_UP_SECONDS))
                leave_for_new_start(running ? child : 0);
            if (!running)
                break;
            if (shown != 1)
                say_server("still", 0);
            shown = 1;
            misses = 0;
            good = looked = now;
            continue;
        }
        /* One miss may be a busy moment, unless the heartbeat or the viewer has ended too. */
        if ((++misses > 1 || beats || !running) && there != shown) {
            say_server(there ? "stopped" : "silent", good);
            shown = there;
        }
    }
    end_heart(from);
    return status;
}

/* The key and the password go through a pipe, so that "ps" does not show them. */
static void run_viewer(const char *path, const char *password)
{
    char line[LINE];
    char server[300], *argv[20];
    int ends[2], alive[2], n = 0, status;
    pid_t child = 0;
    time_t started = time(NULL);

    sprintf(server, "%s::%d", host, port);
    argv[n++] = "bttf-viewer";
    argv[n++] = "-viewer";
    argv[n++] = "-title";
    argv[n++] = "%s";
    argv[n++] = "-x11cursor";
    argv[n++] = "-encodings";
    argv[n++] = "copyrect tight";
    argv[n++] = "-compresslevel";
    argv[n++] = "1";
    /* The server sends moving pictures as JPEG and everything else exactly. */
    if (!strcmp(viewer_option, "-exact"))
        argv[n++] = "-nojpeg";
    else {
        argv[n++] = "-quality";
        argv[n++] = "2";
    }
    argv[n++] = "-autopass";
    argv[n++] = "-into";
    argv[n++] = into;
    argv[n++] = server;
    argv[n] = NULL;
    if (pipe(ends) < 0 || pipe(alive) < 0 || (child = fork()) < 0)
        fail("Cannot start the viewer:", strerror(errno));
    if (child == 0) {
        signal(SIGPIPE, SIG_DFL);
        if (!send_colours)
            putenv("BTTF_POINTER=");    /* keep the browser's own pointer too */
        sprintf(line, "BTTF_ENCRYPTION=%d", encryption);
        putenv(line);
        dup2(ends[0], 0);
        close(ends[0]);
        close(ends[1]);
        close(alive[0]);                /* and the viewer keeps the other end open as long as it runs */
        execv(path, argv);
        _exit(127);
    }
    close(ends[0]);
    write(ends[1], key, strlen(key));
    write(ends[1], "\n", 1);
    write(ends[1], password, 8);
    write(ends[1], "\n", 1);
    close(ends[1]);
    close(alive[1]);
    status = watch(child, alive[0]);
    /* Later on, it also ends with an error when its window is closed. */
    if (WIFEXITED(status) && WEXITSTATUS(status) && time(NULL) - started < 10)
        fail("The viewer stopped with an error. Run bttf in a shell to see it.", NULL);
}

/* Whether the user has to say which server to use. */
static int no_server(void)
{
    char file[PATHLEN + 32], line[LINE], *v;
    FILE *f;
    int none = 1;

    config_path(file);
    if (!(f = fopen(file, "r")))
        return errno == ENOENT;         /* or read_config() says what is wrong */
    while (fgets(line, sizeof line, f))
        if ((v = value_of(line)) && v[0] && !strcmp(line, "Host"))
            none = 0;
    fclose(f);
    return none;
}

/*
 * What the first window starts to connect: "bttf -pair HOST PORT", with the key on standard input, or an empty line to get
 * it from the server. It saves all three once the server has accepted them, or says why not.
 */
static void pair(const char *where, const char *number)
{
    char lines[2 * LINE], nonce[40];
    Secure *s;
    int fd;

    pairing = 1;
    copy(host, sizeof host, where);
    port = atoi(number);
    if (!fgets(key, sizeof key, stdin))
        key[0] = 0;
    key[strcspn(key, "\n")] = 0;
    if (!key[0]) {
        get_key();
        return;
    }
    fd = dial();
    s = start_secure(fd, 's');
    read_greeting(s, fd, nonce);
    close(fd);
    secure_free(s);
    sprintf(lines, "Host: %s\nPort: %d\nKey: %s\n", host, port, key);
    save(lines, 0);
}

/* The first start: ask for the server, connect to it and get its key, then go on. */
static void first_setup(const char *path)
{
    char *args[4];
    pid_t child;

    if (!getenv("DISPLAY") || !no_server())
        return;
    args[0] = "bttf";
    args[1] = "-first";
    args[2] = (char *)path;
    args[3] = NULL;
    if ((child = fork()) == 0) {
        execv(path, args);
        _exit(127);
    }
    while (child > 0 && waitpid(child, (int *)0, 0) < 0 && errno == EINTR)
        ;
    if (no_server())
        exit(0);                        /* closed without connecting */
}

int main(int argc, char **argv)
{
    char body[BODY], geometry[64], password[9], self[PATHLEN], *args[7];
    struct sigaction act;
    struct passwd *pw;
    char *h = getenv("HOME"), *place = NULL, *label = NULL, *launch, *replaces;
    int x, y;
    unsigned int wide, high;

    /* The other parts see the rest of the command line, under their own name. */
    if (argc > 1 && !strcmp(argv[1], "-viewer")) {
        argv[1] = argv[0];
        memset(&act, 0, sizeof act);
        act.sa_handler = ring;
        sigaction(SIGALRM, &act, NULL);
        return run_as_viewer(argc - 1, argv + 1);
    }
    if (!h && (pw = getpwuid(getuid())))
        h = pw->pw_dir;
    if (!h || strlen(h) > PATHLEN - 300)
        fail("Cannot find your home folder.", NULL);
    strcpy(home, h);
    /* The parts that the window starts find the settings there already. */
    if (argc < 2 || (strcmp(argv[1], "-into") && strcmp(argv[1], "-close") && strcmp(argv[1], "-update")
                     && strcmp(argv[1], "-colours"))) {
        find_settings();
        check_spec();
    }
    if (argc > 1 && !strcmp(argv[1], "-settings")) {
        argv[1] = "bttf-settings";
        return settings_main(argc - 1, argv + 1);
    }
    if (argc == 3 && !strcmp(argv[1], "-first"))
        return first_main(argc, argv);
    /* No SA_RESTART, so that an alarm ends connect() and read(). */
    memset(&act, 0, sizeof act);
    act.sa_handler = ring;
    sigaction(SIGALRM, &act, NULL);
    act.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &act, NULL);

    body[0] = 0;
    if (argc == 3 && !strcmp(argv[1], "-setup")) {
        setup(argv[2]);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "-pair")) {
        check_sha();
        pair(argv[2], argv[3]);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "-colours")) {
        add_colours(body);
        fputs(body[0] ? body : "No colour scheme found. The browser will use its default.\n", stdout);
        return 0;
    }
    /* For test builds, and not in the usage: what Product Information shows as the version. */
    if (argc > 2 && !strcmp(argv[argc - 2], "-label") && strlen(argv[argc - 1]) <= 100) {
        label = argv[argc - 1];
        argc -= 2;
    }
    if (argc == 4 && !strcmp(argv[1], "-into"))
        into = argv[2];
    else if (argc == 3 && (!strcmp(argv[1], "-close") || !strcmp(argv[1], "-update")) && strlen(argv[2]) <= 32) {
        into = "";                      /* no dialogs: the user has left, or the window shows it */
        check_sha();
        read_config();
        if (!key[0])
            return 0;                   /* it never opened */
        if (!strcmp(argv[1], "-close"))
            sprintf(body, "Close: %s\n%s", argv[2],
                    !strcmp(downloads, "sgi") || !strcmp(browser_data, "sgi") ? "Check: yes\n" : "");
        else
            sprintf(body, "Update: %s\n%s", argv[2], enforced);
        send_settings(body, password);
        return 0;
    }
    else if (argc == 3 && !strcmp(argv[1], "-geometry") && strlen(argv[2]) < sizeof geometry
             && (XParseGeometry(argv[2], &x, &y, &wide, &high) & (XValue | YValue | WidthValue | HeightValue))
                == (XValue | YValue))
        place = argv[2];
    else if (argc != 1)
        fail("usage: bttf [-geometry +X+Y | -settings | -setup HOST[:PORT] | -colours]", NULL);

    check_sha();
    find_self(argv[0], self);
    if (!into)
        first_setup(self);
    read_config();
    if (!into) {
        place_window(geometry, BARS);   /* first, as it checks that there is a display */
        if (place)
            strcpy(geometry, place);
        warn_once();
        signal(SIGPIPE, SIG_DFL);
        args[0] = "bttf";
        args[1] = self;
        args[2] = host;
        args[3] = size;
        args[4] = geometry;
        args[5] = label;                /* or the end of the list */
        args[6] = NULL;
        return window_main(label ? 6 : 5, args);
    }
    if (!key[0])
        get_key();
    copy(size, sizeof size, argv[3]);
    sprintf(body, "About: yes\nSize: %s\n%s%s", size, may_restart ? "" : "Restart: no\n",
            name_bttf ? "" : "NameBTTF: no\n");
    if ((launch = getenv("BTTF_LAUNCH")) && strlen(launch) <= 32)
        sprintf(body + strlen(body), "Launch: %s\n", launch);
    if ((replaces = getenv("BTTF_REPLACES")) && replaces[0] && strlen(replaces) <= 32)
        sprintf(body + strlen(body), "Replaces: %s\n", replaces);
    if (launch && (!strcmp(downloads, "sgi") || !strcmp(browser_data, "sgi"))) {
        if (port < 65535 && start_files(launch)) {
            if (!strcmp(downloads, "sgi"))
                strcat(body, "Downloads: sgi\n");
            if (!strcmp(browser_data, "sgi"))
                strcat(body, "BrowserData: sgi\n");
        } else if (!strcmp(browser_data, "sgi")) {
            /*
             * A server without the port for files, such as 0.6.0: the browser opens without them, and the window says
             * where the user's data is. After any other trouble don't go on, as nobody expects the data there then.
             */
            close(dial());              /* notes the address, or says that nothing answers */
            if (look_for_server(port) != 1 || (port < 65535 && look_for_server(port + 1) == 1))
                fail("The browser's data on this SGI could not be used.", NULL);
            write(1, "download: apart\n", 16);
        } else
            write(1, "download: off\n", 14);
    }
    strcat(body, enforced);
    if (send_colours)
        add_colours(body);
    send_settings(body, password);
    run_viewer(self, password);
    return 0;
}

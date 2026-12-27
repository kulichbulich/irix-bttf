/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal */
/*
 * The SGI's half of the file connection: the server asks, and this answers.
 *
 * The messages are SFTP's, version 3 (draft-ietf-secsh-filexfer-02), as OpenSSH uses them. There is no SSH:
 * they go over BTTF's own encrypted connection. So OpenSSH's sftp can test this file, and sshfs could
 * mount the folders. Two messages are our own: progress@bttf and clean@bttf, see extended().
 *
 * Nothing that the server sends is trusted. It only sees the folders in "folders", as /NAME. Paths with "..",
 * control characters or a link in them are refused, and so are all files but ordinary ones. In a folder with
 * "only_new" it can make files and nothing else: it can't read, list, replace or delete what the user has there.
 *
 * Plain C89, like the rest of the client.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "files.h"

typedef unsigned int u32;
typedef unsigned char Byte;

enum { INIT = 1, VERSION, OPEN, CLOSE, READ, WRITE, LSTAT, FSTAT, SETSTAT, FSETSTAT, OPENDIR, READDIR, REMOVE,
       MKDIR, RMDIR, REALPATH, STAT, RENAME, STATUS = 101, HANDLE, DATA, NAME, ATTRS, EXTENDED = 200, EXTENDED_REPLY };
enum { OK, END, NO_FILE, DENIED, FAILURE, BAD_MESSAGE, UNSUPPORTED = 8 };
enum { WANT_READ = 1, WANT_WRITE = 2, WANT_APPEND = 4, WANT_NEW = 8, WANT_EMPTY = 16, WANT_ONLY_NEW = 32 };

#define PIECE 32768             /* the most that is read or written at once */
#define PACKET (PIECE + 2048)
#define HANDLES 16
#define MADE 16                 /* new files in an only_new folder that are not finished */
#define PATHLEN 1024
#define NAMES 40                /* files in one answer to READDIR */

static const FilesUser *user;
static const Folder *folders;
static int folder_count;

static struct handle {
    int used, fd, at;           /* at: the next folder in "/" */
    DIR *dir;
    char path[PATHLEN];
} handles[HANDLES];
static char made[MADE][PATHLEN];

/* The message that is being read, and the answer. */
static Byte in[PACKET], out[PACKET + 4];
static int in_size, in_at, bad, out_size;

/* ---- messages ---- */

static u32 get_u32(void)
{
    const Byte *p = in + in_at;

    if (in_size - in_at < 4) {
        bad = 1;
        return 0;
    }
    in_at += 4;
    return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
}

/* An offset or a size. Sets *large if this machine can't have files of that size. */
static off_t get_off(int *large)
{
    u32 high = get_u32(), low = get_u32();

    if (sizeof(off_t) < 8 ? high || low > 0x7fffffff : high > 0x7fffffff) {
        *large = 1;
        return 0;
    }
    return ((off_t)high << 16 << 16) + (off_t)low;
}

static const Byte *get_string(int *n)
{
    u32 size = get_u32();
    const Byte *p = in + in_at;

    *n = 0;
    if (bad || size > (u32)(in_size - in_at)) {
        bad = 1;
        return in;
    }
    *n = (int)size;
    in_at += *n;
    return p;
}

/* A string as text. Returns 0 if it doesn't fit, or has a character that has no place in a name. */
static int get_text(char *to, int room)
{
    int n, i;
    const Byte *p = get_string(&n);

    to[0] = 0;
    if (bad || n >= room)
        return 0;
    for (i = 0; i < n; i++)
        if (p[i] < ' ' || p[i] == 127)
            return 0;
    memcpy(to, p, n);
    to[n] = 0;
    return 1;
}

static void put_u32(u32 v)
{
    Byte *p = out + out_size;

    p[0] = (Byte)(v >> 24);
    p[1] = (Byte)(v >> 16);
    p[2] = (Byte)(v >> 8);
    p[3] = (Byte)v;
    out_size += 4;
}

static void put_off(off_t v)
{
    put_u32((u32)(v >> 16 >> 16));
    put_u32((u32)(v & 0xffffffff));
}

static void put_string(const char *s)
{
    int n = strlen(s);

    put_u32((u32)n);
    memcpy(out + out_size, s, n);
    out_size += n;
}

static void begin(int type, u32 id)
{
    out_size = 4;
    out[out_size++] = (Byte)type;
    put_u32(id);
}

static int send_it(void)
{
    int n = out_size;

    out_size = 0;
    put_u32((u32)(n - 4));
    return user->put((const char *)out, n) < 0 ? -1 : 0;
}

static int status(u32 id, int code, const char *text)
{
    begin(STATUS, id);
    put_u32((u32)code);
    put_string(text);
    put_string("en");
    return send_it();
}

/* The server knows some of these texts, so they don't come from strerror(), which can speak other languages. */
static int failed(u32 id, int why)
{
    switch (why) {
    case ENOENT:
    case ENOTDIR: return status(id, NO_FILE, "no such file");
    case EACCES:
    case EPERM:
    case EROFS: return status(id, DENIED, "not allowed");
    case ENOSPC:
    case EDQUOT: return status(id, FAILURE, "disk full");
    case EFBIG: return status(id, FAILURE, "too large");
    case EEXIST: return status(id, FAILURE, "exists");
    case ENAMETOOLONG: return status(id, FAILURE, "name too long");
    default: return status(id, FAILURE, "failed");
    }
}

static int answer(u32 id, int result)
{
    return result < 0 ? failed(id, errno) : status(id, OK, "");
}

static void put_attributes(const struct stat *st)
{
    put_u32(1 | 4 | 8);         /* size, mode and times */
    put_off(st->st_size);
    put_u32((u32)st->st_mode);
    put_u32((u32)st->st_atime);
    put_u32((u32)st->st_mtime);
}

/* Attributes that the server wants a file to have. Only a size counts. The user's umask decides the rest. */
static off_t get_size(int *given, int *large)
{
    u32 flags = get_u32();

    *given = flags & 1;
    return *given ? get_off(large) : 0;
}

/* ---- paths ---- */

static void copy(char *to, int room, const char *from)
{
    strncpy(to, from, room - 1);
    to[room - 1] = 0;
}

static int is_made(const char *path)
{
    int i;

    for (i = 0; i < MADE; i++)
        if (made[i][0] && !strcmp(made[i], path))
            return i + 1;
    return 0;
}

static int remember(const char *path)
{
    int i;

    for (i = 0; i < MADE; i++)
        if (!made[i][0]) {
            copy(made[i], PATHLEN, path);
            return 1;
        }
    return 0;
}

static void forget(const char *path)
{
    int i = is_made(path);

    if (i)
        made[i - 1][0] = 0;
}

/*
 * Turn the server's path into one of ours. NULL with errno if there is no such thing for the server. Every
 * folder on the way has to be a real one, not a link. For "/", *folder is NULL and the path "".
 */
static char *find(char *path, const char *theirs, const Folder **folder)
{
    struct stat st;
    const char *p = theirs;
    int n, i, size, deep = 0;

    *folder = NULL;
    path[0] = 0;
    errno = EACCES;
    if (*p != '/')
        return NULL;
    for (;;) {
        while (*p == '/')
            p++;
        if (!*p)
            return path;
        n = strcspn(p, "/");
        if (p[0] == '.' && (n == 1 || (n == 2 && p[1] == '.')))
            return NULL;
        if (!*folder) {
            for (i = 0; i < folder_count; i++)
                if ((int)strlen(folders[i].name) == n && !strncmp(folders[i].name, p, n))
                    *folder = &folders[i];
            if (!*folder) {
                errno = ENOENT;
                return NULL;
            }
            copy(path, PATHLEN, (*folder)->path);
        } else {
            /* The user may have chosen the home folder for downloads: no .rhosts there, and nothing in .ssh. */
            if ((*folder)->only_new && (deep || p[0] == '.'))
                return NULL;
            size = strlen(path);
            if (deep && (lstat(path, &st) < 0 || !S_ISDIR(st.st_mode))) {
                errno = ENOENT;
                return NULL;
            }
            if (n > 255 || size + n + 2 > PATHLEN) {
                errno = ENAMETOOLONG;
                return NULL;
            }
            path[size] = '/';
            memcpy(path + size + 1, p, n);
            path[size + 1 + n] = 0;
            deep++;
        }
        p += n;
    }
}

/* The same for the path in the message, and it can't be "/" or one of the folders themselves. */
static char *get_path(char *path, const Folder **folder)
{
    char theirs[PATHLEN];

    errno = EACCES;
    if (!get_text(theirs, sizeof theirs)) {
        *folder = NULL;
        errno = EACCES;
        return NULL;
    }
    if (!find(path, theirs, folder))
        return NULL;
    errno = EACCES;
    return *folder && strcmp(path, (*folder)->path) ? path : NULL;
}

/* An ordinary file or a folder, and one that the server may know of. */
static int look(const char *path, const Folder *folder, struct stat *st)
{
    if (folder->only_new && strcmp(path, folder->path) && !is_made(path)) {
        errno = ENOENT;
        return -1;
    }
    if ((strcmp(path, folder->path) ? lstat(path, st) : stat(path, st)) < 0)
        return -1;
    if (S_ISREG(st->st_mode) || S_ISDIR(st->st_mode))
        return 0;
    errno = EACCES;
    return -1;
}

/* ---- the requests ---- */

static struct handle *new_handle(void)
{
    int i;

    for (i = 0; i < HANDLES; i++)
        if (!handles[i].used) {
            memset(&handles[i], 0, sizeof handles[i]);
            handles[i].used = 1;
            handles[i].fd = -1;
            return &handles[i];
        }
    errno = EMFILE;
    return NULL;
}

static struct handle *get_handle(void)
{
    int n;
    const Byte *p = get_string(&n);

    if (n != 1 || p[0] >= HANDLES || !handles[p[0]].used)
        return NULL;
    return &handles[p[0]];
}

static int end_handle(struct handle *h)
{
    int result = 0;

    if (h->fd >= 0)
        result = close(h->fd);
    if (h->dir)
        closedir(h->dir);
    h->used = 0;
    return result;
}

static int send_handle(u32 id, struct handle *h)
{
    begin(HANDLE, id);
    put_u32(1);
    out[out_size++] = (Byte)(h - handles);
    return send_it();
}

static int open_file(u32 id)
{
    char path[PATHLEN];
    const Folder *folder;
    struct handle *h;
    struct stat st;
    int flags, how, there, new_file;

    if (!get_path(path, &folder))
        return failed(id, errno);
    flags = (int)get_u32();
    there = !lstat(path, &st);
    if (there && !S_ISREG(st.st_mode))
        return failed(id, EACCES);
    if (folder->only_new && there && !is_made(path))
        return failed(id, flags & WANT_NEW ? EEXIST : ENOENT);
    how = flags & WANT_WRITE ? flags & WANT_READ ? O_RDWR : O_WRONLY : O_RDONLY;
    new_file = !there && flags & WANT_NEW && flags & WANT_WRITE;
    /* If it isn't there, only we make it: O_EXCL also refuses a link that points nowhere. */
    if (new_file || (flags & WANT_ONLY_NEW && flags & WANT_NEW))
        how |= O_CREAT | O_EXCL;
    if (flags & WANT_EMPTY && flags & WANT_WRITE && !new_file)
        how |= O_TRUNC;
    if (!(h = new_handle()))
        return failed(id, errno);
    h->fd = open(path, how | O_NONBLOCK, folder->only_new ? 0666 : 0600);
    if (h->fd < 0) {
        flags = errno;
        h->used = 0;
        return failed(id, flags);
    }
    fcntl(h->fd, F_SETFD, 1);
    if (new_file && folder->only_new && !remember(path)) {
        end_handle(h);
        unlink(path);
        return failed(id, EMFILE);
    }
    copy(h->path, PATHLEN, path);
    return send_handle(id, h);
}

static int read_file(u32 id)
{
    struct handle *h = get_handle();
    int large = 0, n;
    off_t at = get_off(&large);
    u32 size = get_u32();

    if (!h || h->fd < 0)
        return status(id, FAILURE, "no such handle");
    if (large)
        return status(id, END, "");
    if (size > PIECE)
        size = PIECE;
    begin(DATA, id);
    n = lseek(h->fd, at, SEEK_SET) < 0 ? -1 : read(h->fd, out + out_size + 4, size);
    if (n < 0)
        return failed(id, errno);
    if (n == 0)
        return status(id, END, "");
    put_u32((u32)n);
    out_size += n;
    return send_it();
}

static int write_file(u32 id)
{
    struct handle *h = get_handle();
    int large = 0, n, i;
    off_t at = get_off(&large);
    const Byte *p = get_string(&n);

    if (bad)
        return 0;
    if (!h || h->fd < 0)
        return status(id, FAILURE, "no such handle");
    if (large)
        return failed(id, EFBIG);
    if (lseek(h->fd, at, SEEK_SET) < 0)
        return failed(id, errno);
    for (; n > 0; n -= i, p += i)
        if ((i = write(h->fd, p, n)) <= 0)
            return failed(id, i ? errno : ENOSPC);
    return status(id, OK, "");
}

static int open_folder(u32 id)
{
    char theirs[PATHLEN], path[PATHLEN];
    const Folder *folder;
    struct handle *h;
    struct stat st;

    if (!get_text(theirs, sizeof theirs))
        return failed(id, EACCES);
    if (!find(path, theirs, &folder))
        return failed(id, errno);
    if (folder && look(path, folder, &st) < 0)
        return failed(id, errno);
    if (!(h = new_handle()))
        return failed(id, errno);
    if (folder && !(h->dir = opendir(path))) {
        h->used = 0;
        return failed(id, errno);
    }
    if (folder && folder->only_new)
        h->at = -1;             /* it looks empty */
    copy(h->path, PATHLEN, path);
    return send_handle(id, h);
}

static void put_name(const char *name, const struct stat *st)
{
    char line[400];

    put_string(name);
    /* What "ls -l" shows, for people. The month and so on are left out. */
    sprintf(line, "%c--------- 1 0 0 %lu %.255s", S_ISDIR(st->st_mode) ? 'd' : '-', (unsigned long)st->st_size, name);
    put_string(line);
    put_attributes(st);
}

static int read_folder(u32 id)
{
    struct handle *h = get_handle();
    char path[PATHLEN];
    struct dirent *e;
    struct stat st;
    const char *p;
    int count = 0, where;

    if (!h || h->fd >= 0)
        return status(id, FAILURE, "no such handle");
    begin(NAME, id);
    where = out_size;
    put_u32(0);
    if (!h->dir)
        for (; h->at < folder_count; h->at++) {
            if (stat(folders[h->at].path, &st) < 0)
                continue;
            put_name(folders[h->at].name, &st);
            count++;
        }
    while (h->dir && h->at >= 0 && count < NAMES && (e = readdir(h->dir))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || strlen(h->path) + strlen(e->d_name) + 2 > PATHLEN)
            continue;
        for (p = e->d_name; (Byte)*p >= ' ' && *p != 127; p++)
            ;
        sprintf(path, "%s/%s", h->path, e->d_name);
        if (*p || lstat(path, &st) < 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)))
            continue;
        put_name(e->d_name, &st);
        count++;
    }
    if (!count)
        return status(id, END, "");
    out[where + 3] = (Byte)count;
    return send_it();
}

static int show_attributes(u32 id)
{
    char theirs[PATHLEN], path[PATHLEN];
    const Folder *folder;
    struct stat st;

    if (!get_text(theirs, sizeof theirs))
        return failed(id, EACCES);
    if (!find(path, theirs, &folder))
        return failed(id, errno);
    if (!folder) {
        memset(&st, 0, sizeof st);
        st.st_mode = S_IFDIR | 0500;
    } else if (look(path, folder, &st) < 0)
        return failed(id, errno);
    begin(ATTRS, id);
    put_attributes(&st);
    return send_it();
}

/* "." is where a client starts, and everything else is its own whole path here. */
static int whole_path(u32 id)
{
    char theirs[PATHLEN + 1], path[PATHLEN];
    const Folder *folder;
    struct stat st;

    theirs[0] = '/';
    if (!get_text(theirs + 1, PATHLEN))
        return failed(id, EACCES);
    if (!strcmp(theirs, "/.") || !theirs[1])
        theirs[1] = 0;
    if (!find(path, theirs, &folder))
        return failed(id, errno);
    memset(&st, 0, sizeof st);
    st.st_mode = S_IFDIR | 0500;
    begin(NAME, id);
    put_u32(1);
    put_name(theirs[1] == '/' ? theirs + 1 : theirs, &st);
    return send_it();
}

static int rename_file(u32 id, int may_replace)
{
    char from[PATHLEN], to[PATHLEN];
    const Folder *a, *b;
    struct stat st;

    if (!get_path(from, &a) || !get_path(to, &b))
        return failed(id, errno);
    if (a != b)
        return failed(id, EACCES);
    if (look(from, a, &st) < 0)
        return failed(id, errno);
    if (!a->only_new && may_replace)
        return !lstat(to, &st) && !S_ISREG(st.st_mode) ? failed(id, EACCES) : answer(id, rename(from, to));
    if (S_ISDIR(st.st_mode))
        return !lstat(to, &st) ? failed(id, EEXIST) : answer(id, rename(from, to));
    /* rename() would replace a file that the user has made just now. link() never does. */
    if (link(from, to) < 0)
        return failed(id, errno);
    unlink(from);
    forget(from);               /* and "to" is the user's from now on */
    if (user->placed && a->only_new)
        user->placed(to);
    return status(id, OK, "");
}

static int change_size(u32 id, int fd, const char *path)
{
    int given, large = 0;
    off_t size = get_size(&given, &large);

    if (bad)
        return 0;
    if (large)
        return failed(id, EFBIG);
    if (!given)
        return status(id, OK, "");
    if (!path)
        return answer(id, ftruncate(fd, size));
    fd = open(path, O_WRONLY | O_NONBLOCK);
    given = fd < 0 ? -1 : ftruncate(fd, size);
    large = errno;
    if (fd >= 0)
        close(fd);
    return given < 0 ? failed(id, large) : status(id, OK, "");
}

/*
 * progress@bttf: name, kilobytes so far, kilobytes in all or 0, state (FILES_ in files.h)
 * clean@bttf:    the browser has ended, and its data here is complete
 */
static int extended(u32 id)
{
    char what[64], text[PATHLEN], path[PATHLEN];
    const Folder *folder;
    struct handle *h;
    struct statvfs v;
    u32 have, total, state;

    if (!get_text(what, sizeof what))
        return status(id, UNSUPPORTED, "unknown");
    if (!strcmp(what, "posix-rename@openssh.com"))
        return rename_file(id, 1);
    if (!strcmp(what, "fsync@openssh.com")) {
        h = get_handle();
        return h && h->fd >= 0 ? answer(id, fsync(h->fd)) : status(id, FAILURE, "no such handle");
    }
    if (!strcmp(what, "statvfs@openssh.com")) {
        if (!get_text(text, sizeof text) || !find(path, text, &folder) || !folder)
            return failed(id, EACCES);
        if (statvfs(folder->path, &v) < 0)
            return failed(id, errno);
        begin(EXTENDED_REPLY, id);
        put_off((off_t)v.f_bsize);
        put_off((off_t)(v.f_frsize ? v.f_frsize : v.f_bsize));
        put_off((off_t)v.f_blocks);
        put_off((off_t)v.f_bfree);
        put_off((off_t)v.f_bavail);
        put_off((off_t)v.f_files);
        put_off((off_t)v.f_ffree);
        put_off((off_t)v.f_ffree);
        put_off((off_t)0);      /* which file system: not the server's business */
        put_off((off_t)0);
        put_off((off_t)255);
        return send_it();
    }
    if (!strcmp(what, "progress@bttf")) {
        if (!get_text(text, sizeof text))
            return failed(id, EACCES);
        have = get_u32();
        total = get_u32();
        state = get_u32();
        if (bad)
            return 0;
        if (user->progress && state <= FILES_NOT_KEPT)
            user->progress(text, have, total, (int)state);
        return status(id, OK, "");
    }
    if (!strcmp(what, "clean@bttf"))
        return !user->clean || user->clean() ? status(id, OK, "") : status(id, FAILURE, "could not keep a copy");
    return status(id, UNSUPPORTED, "unknown");
}

static int handle_request(int type, u32 id)
{
    char path[PATHLEN];
    const Folder *folder;
    struct handle *h;
    struct stat st;
    int result;

    switch (type) {
    case OPEN: return open_file(id);
    case READ: return read_file(id);
    case WRITE: return write_file(id);
    case OPENDIR: return open_folder(id);
    case READDIR: return read_folder(id);
    case STAT:
    case LSTAT: return show_attributes(id);
    case REALPATH: return whole_path(id);
    case RENAME: return rename_file(id, 0);
    case EXTENDED: return extended(id);
    case CLOSE:
        h = get_handle();
        return h ? answer(id, end_handle(h)) : status(id, FAILURE, "no such handle");
    case FSTAT:
        h = get_handle();
        if (!h || h->fd < 0)
            return status(id, FAILURE, "no such handle");
        if (fstat(h->fd, &st) < 0)
            return failed(id, errno);
        begin(ATTRS, id);
        put_attributes(&st);
        return send_it();
    case FSETSTAT:
        h = get_handle();
        return h && h->fd >= 0 ? change_size(id, h->fd, NULL) : status(id, FAILURE, "no such handle");
    case SETSTAT:
        if (!get_path(path, &folder) || look(path, folder, &st) < 0)
            return failed(id, errno);
        return change_size(id, -1, path);
    case REMOVE:
        if (!get_path(path, &folder) || look(path, folder, &st) < 0)
            return failed(id, errno);
        if (!S_ISREG(st.st_mode))       /* root could unlink a folder on IRIX */
            return failed(id, EACCES);
        if (!(result = unlink(path)))
            forget(path);
        return answer(id, result);
    case MKDIR:
    case RMDIR:
        if (!get_path(path, &folder))
            return failed(id, errno);
        if (folder->only_new)
            return failed(id, EACCES);
        return answer(id, type == MKDIR ? mkdir(path, 0700) : rmdir(path));
    default:
        return status(id, UNSUPPORTED, "unknown");
    }
}

/* Read exactly n bytes. 0 at the end, -1 if it ended in the middle. */
static int get_all(Byte *to, int n)
{
    int i, have = 0;

    while (have < n) {
        if ((i = user->get((char *)to + have, n - have)) <= 0)
            return i < 0 || have ? -1 : 0;
        have += i;
    }
    return 1;
}

int files_serve(const FilesUser *u, const Folder *f, int count)
{
    int i, type, result, started = 0;
    u32 id;

    user = u;
    folders = f;
    folder_count = count;
    for (;;) {
        in_size = 4;
        in_at = bad = 0;
        if ((result = get_all(in, 4)) <= 0)
            break;
        id = get_u32();
        result = -1;
        if (id < 5 || id > PACKET)
            break;
        in_size = (int)id;
        in_at = 0;
        if (get_all(in, in_size) <= 0)
            break;
        type = in[in_at++];
        id = get_u32();
        if (!started) {
            if (type != INIT || id < 3)
                break;
            started = 1;
            out_size = 4;
            out[out_size++] = VERSION;
            put_u32(3);
            put_string("posix-rename@openssh.com");
            put_string("1");
            put_string("statvfs@openssh.com");
            put_string("2");
            put_string("fsync@openssh.com");
            put_string("1");
            put_string("progress@bttf");
            put_string("1");
            put_string("clean@bttf");
            put_string("1");
            if (send_it() < 0)
                break;
            continue;
        }
        if (handle_request(type, id) < 0 || bad)
            break;
    }
    for (i = 0; i < HANDLES; i++)
        if (handles[i].used)
            end_handle(&handles[i]);
    /* What the server didn't finish is no use to anybody. */
    for (i = 0; i < MADE; i++)
        if (made[i][0]) {
            unlink(made[i]);
            made[i][0] = 0;
        }
    return result < 0 ? -1 : 0;
}

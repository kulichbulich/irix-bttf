/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal */
#ifndef FILES_H
#define FILES_H
#include <sys/types.h>

/* A folder that the server sees as /NAME. */
typedef struct {
    const char *name;
    const char *path;           /* the user's own folder. This one may be a link. */
    int only_new;               /* the server may only make files here, and sees nothing else in it */
} Folder;

typedef struct {
    int (*get)(char *out, int n);               /* like read(): 0 at the end, -1 if it broke */
    int (*put)(const char *data, int n);        /* sends everything. -1 if it broke */
    /* How far a download is. Both sizes in KB, and total is 0 if nobody knows it. */
    void (*progress)(const char *name, unsigned int have, unsigned int total, int state);
    void (*placed)(const char *path);           /* a file in an "only_new" folder has its final name now */
    int (*clean)(void);         /* the browser's data is complete. 0 if keeping a copy failed */
} FilesUser;

#define FILES_ARRIVING 0
#define FILES_SAVED 1
#define FILES_FAILED 2
#define FILES_CANCELLED 3
#define FILES_NOT_KEPT 4        /* not a download: the browser's data could not be saved here */

/* Answer the server until it leaves. Returns 0 then, or -1 if it sent something that makes no sense. */
int files_serve(const FilesUser *user, const Folder *folders, int count);
#endif

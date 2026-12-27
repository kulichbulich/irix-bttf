/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 littlejackal */
/* The file connection's SGI half on standard input and output, for tests/client/files.sh. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "files.h"

static int get(char *out, int n)
{
    return read(0, out, n);
}

static int put(const char *data, int n)
{
    int i, left = n;

    for (; left > 0; left -= i, data += i)
        if ((i = write(1, data, left)) <= 0)
            return -1;
    return n;
}

static void progress(const char *name, unsigned int have, unsigned int total, int state)
{
    fprintf(stderr, "progress %s %u %u %d\n", name, have, total, state);
}

static int clean(void)
{
    fprintf(stderr, "clean\n");
    return 1;
}

/* usage: files DOWNLOADS BROWSER */
int main(int argc, char **argv)
{
    FilesUser user;
    Folder folders[2];
    int result;

    if (argc != 3)
        return 2;
    user.get = get;
    user.put = put;
    user.progress = progress;
    user.placed = NULL;
    user.clean = clean;
    folders[0].name = "downloads";
    folders[0].path = argv[1];
    folders[0].only_new = 1;
    folders[1].name = "browser";
    folders[1].path = argv[2];
    folders[1].only_new = 0;
    result = files_serve(&user, folders, 2);
    fprintf(stderr, "end %d\n", result);
    return result ? 1 : 0;
}

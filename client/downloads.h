/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/* The window that lists the downloads to this SGI. See downloads.c. */
extern void downloads_setup(Widget top, const char *settings, void (*changed)(int open));
extern void downloads_folder(const char *path);
extern void downloads_news(const char *name, const char *saved_as, unsigned int have, unsigned int total, int state);
extern void downloads_end(int state);
extern void downloads_open(int by_itself);
extern void downloads_close(void);

/* In window.c */
extern void information(const char *title, const char *text);
extern int opens_downloads(void);

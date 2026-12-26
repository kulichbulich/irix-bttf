/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/* Patterns of sites that are always encrypted. See sites.c. */
#define SITE 256
#define SITES 100               /* the same in server/watch-sites */

extern int site_good(const char *pattern);
extern int site_matches(const char *pattern, const char *site);
extern int site_clean(const char *typed, char pattern[SITE]);
extern int site_family(const char *site, char pattern[SITE]);

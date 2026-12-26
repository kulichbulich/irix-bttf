/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/*
 * The patterns of sites that are always encrypted, "Enforced: PATTERN" in the
 * settings file. "www.example.com" is that site alone. "*.example.com" is
 * example.com and everything below it. server/watch-sites acts on them, and has
 * the same rules; the window only shows what they mean for the open site.
 */
#include <stdio.h>
#include <string.h>
#include "sites.h"

static int letter(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

int site_good(const char *p)
{
    int n = strlen(p), i;

    if (!n || n >= SITE)
        return 0;
    if (p[0] == '[') {                  /* an IPv6 address */
        for (i = 1; p[i] && strchr("0123456789abcdef:.", p[i]); i++)
            ;
        return i > 1 && p[i] == ']' && !p[i + 1];
    }
    if (!strncmp(p, "*.", 2))
        p += 2;
    for (;;) {                          /* names with one dot between them */
        if (!letter(*p))
            return 0;
        while (letter(*p))
            p++;
        if (!*p)
            return 1;
        if (*p++ != '.')
            return 0;
    }
}

int site_matches(const char *pattern, const char *site)
{
    int below;

    if (strncmp(pattern, "*.", 2))
        return !strcmp(pattern, site);
    below = strlen(site) - strlen(pattern + 1);
    return !strcmp(pattern + 2, site) || (below > 0 && !strcmp(site + below, pattern + 1));
}

/* What the user typed, or a whole address that was pasted, as a pattern. Return 0 if it is none. */
int site_clean(const char *typed, char pattern[SITE])
{
    const char *p;
    int n = 0, end;

    pattern[0] = 0;
    typed += strspn(typed, " \t");
    p = typed + strcspn(typed, ":/?#");
    if (!strncmp(p, "://", 3))
        typed = p + 3;
    end = strcspn(typed, "/?# \t");
    for (p = typed; p < typed + end; p++)
        if (*p == '@') {                /* a user's name in front of the site */
            end -= p + 1 - typed;
            typed = p + 1;
        }
    if (typed[0] == '[')                /* leave out a port, but not the end of an IPv6 address */
        n = strcspn(typed, "]") + 1;
    else
        n = strcspn(typed, ":");
    if (n < end)
        end = n;
    if (end >= SITE)
        return 0;
    for (n = 0; n < end; n++)
        pattern[n] = typed[n] >= 'A' && typed[n] <= 'Z' ? typed[n] + 'a' - 'A' : typed[n];
    if (n && pattern[n - 1] == '.')
        n--;
    pattern[n] = 0;
    return site_good(pattern);
}

/* "*.example.com" for www.example.com. Return 0 if there is nothing of the kind. */
int site_family(const char *site, char pattern[SITE])
{
    /* Many countries have names like example.co.uk. This needn't be complete: the user sees it. */
    static const char *const shared[] = { "ac", "co", "com", "edu", "go", "gob", "gov", "ne", "net", "or", "org", NULL };
    const char *last = strrchr(site, '.'), *first = strchr(site, '.'), *second;
    int i, n;

    if (!last || site[0] == '[' || strlen(site) + 3 > SITE || strspn(last + 1, "0123456789") == strlen(last + 1))
        return 0;
    if (first != last) {
        second = first + 1;             /* what is left without the first name */
        n = strcspn(second, ".");
        for (i = 0; shared[i]; i++)
            if (second + n == last && strlen(last + 1) == 2 && n == (int)strlen(shared[i])
                && !strncmp(second, shared[i], n))
                break;
        if (!shared[i])
            site = second;
    }
    sprintf(pattern, "*.%s", site);
    return 1;
}

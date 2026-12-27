/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/*
 * The window around the browser's picture, with a menu bar and a status bar.
 * bttf-client.c calls window_main(CLIENT, HOST, WIDTHxHEIGHT, +X+Y [, VERSION]).
 *
 * It runs "CLIENT -into WINDOW WIDTHxHEIGHT", and the VNC viewer then puts
 * its own window inside ours and draws there by itself, so nothing here slows
 * the picture down. From the viewer's window we read the page's title and, about
 * once a second, the property _BTTF_STATUS (see client/viewer/frame.patch). Menu
 * entries for the page send the viewer the browser's own shortcuts.
 *
 * Menus and wording follow SGI's "IRIX Interactive Desktop User Interface
 * Guidelines" (007-2167). Plain C89 and Motif 1.2, which is what IRIX 5.3 has.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <X11/Intrinsic.h>
#include <X11/Shell.h>
#include <X11/StringDefs.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <Xm/Xm.h>
#include <Xm/AtomMgr.h>
#include <Xm/CascadeB.h>
#include <Xm/DrawingA.h>
#include <Xm/DrawnB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/ScrolledW.h>
#include <Xm/Separator.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>

#include "config.h"
#include "downloads.h"
#include "files.h"
#include "sites.h"
#include "version.h"

#define LINE 512                /* the launcher's limit for a line */
#define PATHLEN 1024

static XtAppContext app;
static Display *dpy;
static Widget top, form, scroll, area, bar;
static Window viewer = None;    /* the viewer's window, once it is inside ours */
static char *launcher, *host, *size;
static int picture_w, picture_h;
static int picture_depth = 0;   /* the display's, once the viewer has said it */
enum { LEAST_W = 640, LEAST_H = 480 };
/* The picture grows no larger than this. The settings can say otherwise. */
static int most_w, most_h;
enum { VIEWER_MOST = 8192 };            /* in each direction, whatever the settings say */
static int can_resize = 0;      /* the server can change its size */
static int wish_w, wish_h;      /* the last size we asked for */
static XtIntervalId settling = 0;
static char path[PATHLEN];      /* the settings file */

static pid_t child = 0;
static int from_child = -1;     /* what the launcher and the viewer print */
static XtInputId input;
static char said[LINE];         /* the launcher's last message */
static int leaving = 0;
static int restarting = 0;      /* the browser, for settings that need it */
static char files_here[2 * LINE], files_wanted[2 * LINE]; /* where downloads and data go now, and by the settings */

/* Downloads that are on their way to this SGI, as the launcher prints them: see files.c. */
#define DOWNLOADS 8
static struct { char name[LINE]; unsigned int have, total; int used; } downloading[DOWNLOADS];
static XtIntervalId said_saved = 0;
static char launch[33];         /* names this connection, so that we close no newer one */

/* The fields of the status bar. */
enum { STATE, BROWSER, MEMORY, UPDATES, RATE, METHOD, SIZE, FIELDS };
#define RENDERER "Chromium"             /* the only one so far, and how it ends its titles */
static Widget field[FIELDS];
static char shown[FIELDS][LINE];
static XtIntervalId quiet = 0;

/* How much of its memory the server uses, in percent. -1: it didn't say. */
static Widget gauge;
static int memory = -1;
static long stopped = -1;       /* programs that Linux stopped for lack of memory */
enum { MEMORY_HIGH = 80, MEMORY_FINE = 70 };
static GC gauge_gc, gauge_high_gc;

/* Whether the picture is encrypted, as the viewer reports it: 0 is no, -1 not known. */
static Widget padlock;
static int encryption = -1;
static GC locked_gc, open_gc;
enum { LOCK_W = 11, LOCK_H = 13, SHIELD_W = 11 };

/* The user's choice in the settings: a switch in the status bar, and an entry in a menu. */
static Widget on_off, on_off_entry;
static int wanted = 1;
static GC on_gc, light_gc, dark_gc;
static GC pale_on_gc, pale_edge_gc, pale_dark_gc;       /* while a click does nothing */

/* The sites that are always encrypted, whatever the switch says. The server does it: see
 * server/watch-sites. It also tells us which site is open. */
typedef struct { int count; char site[SITES][SITE]; } Sites;
static Sites sites, sent;       /* in the file, and what the server has */
static char open_site[SITE];    /* "" for a page that isn't from a website */
static int enforced = 0;        /* the server says that a listed site is open, in any tab */
static pid_t updater = 0;       /* takes a new list to the server */
static Widget add_button, add_entry, remove_entry;

/* These make it look like SGI's own windows, with the user's colour scheme. */
static String fallbacks[] = {
    "*sgiMode: True",
    "*useSchemes: all",
    "*schemeFileList: SgiSpec",
    "*paletteFileList: BaseColorPalette, FontPalette",
    "*dragReceiverProtocolStyle: DRAG_NONE",
    NULL
};

/* ---- our lines in the settings file ---- */

extern void monitor_size(Display *d, int *width, int *height);

static int is_line(const char *line, const char *name)
{
    int length = strlen(name);

    return !strncmp(line, name, length) && line[length] == ':';
}

/* What a setting holds, as "form" reads it, or "" if the file doesn't have it. */
static void read_form(const char *name, const char *form, char word[LINE])
{
    char line[LINE];
    FILE *f = fopen(path, "r");

    word[0] = 0;
    if (!f)
        return;
    while (fgets(line, sizeof line, f))
        if (is_line(line, name) && sscanf(line + strlen(name) + 1, form, word) != 1)
            word[0] = 0;
    fclose(f);
}

/* The first word of a setting. */
static void read_line(const char *name, char word[LINE])
{
    read_form(name, "%s", word);
}

static int wants_bar(void)
{
    char word[LINE];

    read_line("StatusBar", word);
    return strcmp(word, "no") != 0;
}

static int wants_warning(void)
{
    char word[LINE];

    read_line("MemoryWarning", word);
    return strcmp(word, "no") != 0;
}

/* Whether the window with the downloads opens when one starts. */
int opens_downloads(void)
{
    char word[LINE];

    read_line("OpenDownloads", word);
    return strcmp(word, "no") != 0;
}

static void read_limit(void)
{
    char word[LINE];
    int w, h;

    /* The usual size, or less on a smaller screen. */
    monitor_size(dpy, &w, &h);
    most_w = w < 1280 ? w : 1280;
    most_h = h < 960 ? h : 960;
    read_line("MaxSize", word);
    if (!strcmp(word, "none"))
        most_w = most_h = VIEWER_MOST;
    else if (sscanf(word, "%dx%d", &w, &h) == 2 && w >= LEAST_W && h >= LEAST_H
             && w <= VIEWER_MOST && h <= VIEWER_MOST) {
        most_w = w;
        most_h = h;
    }
}

/*
 * Give a setting a value, or take its line out for "". Keep every other line.
 * Return 0 if the file could not be written. With "all", there is a line for each site.
 */
static int save_lines(const char *name, const char *value, const Sites *all)
{
    char fresh[PATHLEN + 32], line[LINE];
    FILE *in, *out;
    int fd, bad, i;

    if (!(in = fopen(path, "r")))
        return 0;
    sprintf(fresh, "%s.%ld", path, (long)getpid());
    unlink(fresh);
    fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || !(out = fdopen(fd, "w"))) {
        if (fd >= 0)
            close(fd);
        fclose(in);
        return 0;
    }
    while (fgets(line, sizeof line, in))
        if (!is_line(line, name)) {
            fputs(line, out);
            if (!strchr(line, '\n') && feof(in))
                putc('\n', out);
        }
    if (value[0])
        fprintf(out, "%s: %s\n", name, value);
    for (i = 0; all && i < all->count; i++)
        fprintf(out, "%s: %s\n", name, all->site[i]);
    /* On the disk before the rename, or a power cut could leave an empty file. */
    bad = ferror(in) || ferror(out) || fflush(out) || fsync(fileno(out)) < 0;
    fclose(in);
    bad |= fclose(out) != 0;
    if (bad || rename(fresh, path) < 0) {
        unlink(fresh);
        return 0;
    }
    return 1;
}

static int save_line(const char *name, const char *value)
{
    return save_lines(name, value, NULL);
}

static int has_site(const Sites *all, const char *site)
{
    int i;

    for (i = 0; i < all->count && strcmp(all->site[i], site); i++)
        ;
    return i < all->count;
}

static void read_sites(void)
{
    char line[LINE], word[LINE], site[SITE];
    FILE *f = fopen(path, "r");

    if (!f)
        return;                 /* keep what we know */
    sites.count = 0;
    while (sites.count < SITES && fgets(line, sizeof line, f))
        if (is_line(line, "Enforced") && sscanf(line + 9, "%s", word) == 1 && site_clean(word, site)
            && !has_site(&sites, site))
            strcpy(sites.site[sites.count++], site);
    fclose(f);
}

static int same_sites(const Sites *a, const Sites *b)
{
    int i;

    if (a->count != b->count)
        return 0;
    for (i = 0; i < a->count && !strcmp(a->site[i], b->site[i]); i++)
        ;
    return i == a->count;
}

/* ---- small Motif helpers ---- */

static XmString text_of(const char *text)
{
    return XmStringCreateLtoR((char *)text, XmFONTLIST_DEFAULT_TAG);
}

static void show_field(int which, const char *text)
{
    XmString s;

    if (!strcmp(shown[which], text))
        return;                 /* don't redraw what hasn't changed */
    strncpy(shown[which], text, LINE - 1);
    s = text_of(text);
    XtVaSetValues(field[which], XmNlabelString, s, NULL);
    XmStringFree(s);
}

static void set_title(const char *title)
{
    XtVaSetValues(top, XmNtitle, title, XmNiconName, "BTTF",
                  XmNtitleEncoding, XA_STRING, XmNiconNameEncoding, XA_STRING, NULL);
}

static const char *version = VERSION;

void information(const char *title, const char *text)
{
    static Widget box;
    XmString s = text_of(text);

    if (!box) {
        box = XmCreateInformationDialog(top, "information", NULL, 0);
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_CANCEL_BUTTON));
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_HELP_BUTTON));
    }
    XtVaSetValues(XtParent(box), XmNtitle, title, NULL);
    XtVaSetValues(box, XmNmessageString, s, NULL);
    XmStringFree(s);
    XtManageChild(box);
}

/* ---- the launcher and the viewer ---- */

static void start(void);

/* The settings can have the window open with its last size. */
static void save_size(void)
{
    char text[40], old[LINE];

    if (!can_resize)                    /* it never had a picture */
        return;
    sprintf(text, "%dx%d", picture_w, picture_h);
    read_line("LastSize", old);
    if (strcmp(text, old))
        save_line("LastSize", text);
}

/* The browser closes with its window. That may take a moment, so another process asks for it. */
static void close_browser(void)
{
    if (!launch[0] || fork() != 0)
        return;
    setsid();
    close(ConnectionNumber(dpy));
    execl(launcher, launcher, "-close", launch, (char *)0);
    _exit(127);
}

static void quit(Widget w, XtPointer data, XtPointer call)
{
    if (child > 0) {
        kill(-child, SIGTERM);
        kill(-child, SIGKILL);  /* a viewer that hangs doesn't hear the first */
    }
    save_size();
    close_browser();
    exit(0);
}

static void connect_again(Widget w, XtPointer data, XtPointer call)
{
    start();
}

static void show_failure(const char *text)
{
    static Widget box;
    XmString s = text_of(text), again, close_it;

    if (!box) {
        box = XmCreateErrorDialog(top, "error", NULL, 0);
        again = text_of("Connect Again");
        close_it = text_of("Exit");
        XtVaSetValues(XtParent(box), XmNtitle, "BTTF : Error", NULL);
        XtVaSetValues(box, XmNokLabelString, again, XmNcancelLabelString, close_it, NULL);
        XmStringFree(again);
        XmStringFree(close_it);
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_HELP_BUTTON));
        XtAddCallback(box, XmNokCallback, connect_again, NULL);
        XtAddCallback(box, XmNcancelCallback, quit, NULL);
    }
    XtVaSetValues(box, XmNmessageString, s, NULL);
    XmStringFree(s);
    XtManageChild(box);
}

/* ---- a lost server ---- */

#define TRIES 6                 /* to connect again, as a server that has just started may not be ready */

static time_t lost_at = 0;      /* when the server was last heard, or 0 while it is there */
static int kept_seconds = 0;    /* how long the server keeps the browser open, or 0 if it doesn't say */
static int server_stopped, reconnecting = 0, tries = 0;
static Widget lost_box = NULL;
static XtIntervalId counting = 0;

/* Say what is going on, and count. The launcher looks for the server, see watch() in bttf-client.c. */
static void show_lost(XtPointer data, XtIntervalId *id)
{
    char text[2 * LINE], word[LINE];
    long gone = (long)(time(NULL) - lost_at), left = kept_seconds - gone;
    int n;
    XmString s;

    counting = XtAppAddTimeOut(app, 1000, show_lost, NULL);
    if (reconnecting)
        sprintf(text, "The server on %.200s is there again.\n\nConnecting to it...", host);
    else if (server_stopped)
        sprintf(text, "The server on %.200s stopped %ld second%s ago.\n\n"
                      "BTTF connects again by itself when it runs.", host, gone, gone == 1 ? "" : "s");
    else {
        n = sprintf(text, "Nothing has come from the server on %.200s for %ld seconds.\n"
                          "BTTF connects again by itself when it answers.\n\n", host, gone);
        read_line("BrowserData", word);
        if (!kept_seconds)
            strcpy(text + n, "Your tabs open again then.");
        else if (left <= 0)
            strcpy(text + n, "The server closes the browser about now. Your tabs open again later.");
        else if (!strcmp(word, "sgi"))
            sprintf(text + n, "The server deletes its copy of your data in %ld second%s. Your tabs open again later.",
                    left, left == 1 ? "" : "s");
        else
            sprintf(text + n, "The server keeps your pages open for another %ld second%s.", left, left == 1 ? "" : "s");
    }
    s = text_of(text);
    XtVaSetValues(lost_box, XmNmessageString, s, NULL);
    XmStringFree(s);
}

static void end_lost(void)
{
    if (counting)
        XtRemoveTimeOut(counting);
    counting = 0;
    lost_at = 0;
    reconnecting = 0;
    if (lost_box)
        XtUnmanageChild(lost_box);
}

/* "server: silent N", "stopped N", "still" or "back" */
static void hear_server(const char *line)
{
    XmString s;
    long gone = 0;
    int kept = 0;

    if (leaving)
        return;
    if (!strcmp(line, "still")) {
        end_lost();
        show_field(STATE, "");
        return;
    }
    if (!strcmp(line, "back")) {
        reconnecting = 1;       /* ended() goes on */
        tries = 0;
    } else {
        if (sscanf(line, "%*s %ld %d", &gone, &kept) < 1 || gone < 0)
            return;
        kept_seconds = kept;
        server_stopped = !strncmp(line, "stopped", 7);
        reconnecting = 0;
        lost_at = time(NULL) - gone;
        show_field(STATE, server_stopped ? "The server stopped" : "Session interrupted");
        show_field(UPDATES, "");
        show_field(RATE, "");
    }
    if (!lost_at)
        lost_at = time(NULL);
    if (!lost_box) {
        lost_box = XmCreateWarningDialog(top, "lost", NULL, 0);
        s = text_of("Exit");
        XtVaSetValues(XtParent(lost_box), XmNtitle, "BTTF : Session Interrupted", NULL);
        XtVaSetValues(lost_box, XmNokLabelString, s, XmNautoUnmanage, False, NULL);
        XmStringFree(s);
        XtUnmanageChild(XmMessageBoxGetChild(lost_box, XmDIALOG_CANCEL_BUTTON));
        XtUnmanageChild(XmMessageBoxGetChild(lost_box, XmDIALOG_HELP_BUTTON));
        XtAddCallback(lost_box, XmNokCallback, quit, NULL);
    }
    if (counting)
        XtRemoveTimeOut(counting);
    show_lost(NULL, NULL);
    XtManageChild(lost_box);
}

static void start_once_more(XtPointer data, XtIntervalId *id)
{
    if (reconnecting && !leaving && !child)
        start();
}

/* Both have ended: the browser quit, another SGI took over, or it went wrong. */
static void show_memory(int percent);
static void show_padlock(int how);
static void show_site(const char *site, int forced);
static void forget_downloads(void);

static void ended(void)
{
    int status = 0;

    XtRemoveInput(input);
    close(from_child);
    from_child = -1;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR)
        ;
    child = 0;
    viewer = None;
    forget_downloads();
    if (restarting && !leaving) {
        start();
        return;
    }
    if (reconnecting && !leaving && tries < TRIES) {
        if (tries++)
            XtAppAddTimeOut(app, 3000, start_once_more, NULL);
        else
            start();
        return;
    }
    if (leaving || (WIFEXITED(status) && !WEXITSTATUS(status))) {
        save_size();
        if (leaving)                    /* else the browser quit, or another window took over */
            close_browser();
        exit(0);
    }
    end_lost();
    show_field(STATE, "Not connected");
    show_field(UPDATES, "");
    show_field(RATE, "");
    show_field(METHOD, "");
    show_memory(-1);
    show_padlock(-1);
    show_site("", 0);
    stopped = -1;
    show_failure(said[0] ? said : "The browser could not be opened.");
}

/* ---- downloads ---- */

static void saved_long_ago(XtPointer data, XtIntervalId *id)
{
    said_saved = 0;
    show_field(STATE, "");
}

static void show_downloads(const char *news)
{
    char text[2 * LINE];
    int i, count = 0, last = 0;

    if (viewer == None)
        return;                         /* the field has something more important to say */
    for (i = 0; i < DOWNLOADS; i++)
        if (downloading[i].used) {
            count++;
            last = i;
        }
    if (said_saved)
        XtRemoveTimeOut(said_saved);
    said_saved = 0;
    text[0] = 0;
    if (count > 1)
        sprintf(text, "Saving %d files", count);
    else if (count && downloading[last].total)
        sprintf(text, "Saving %.200s: %.0f%%", downloading[last].name,
                100.0 * downloading[last].have / downloading[last].total);
    else if (count)
        sprintf(text, "Saving %.200s: %.1f MB", downloading[last].name, downloading[last].have / 1024.0);
    else if (news) {
        strcpy(text, news);
        said_saved = XtAppAddTimeOut(app, 8000, saved_long_ago, NULL);
    }
    show_field(STATE, text);
}

static void forget_downloads(void)
{
    memset(downloading, 0, sizeof downloading);
    downloads_end(FILES_CANCELLED);
    if (said_saved)
        XtRemoveTimeOut(said_saved);
    said_saved = 0;
}

static int any_download(void)
{
    int i;

    for (i = 0; i < DOWNLOADS; i++)
        if (downloading[i].used)
            return 1;
    return 0;
}

/* "download: STATE KB KB NAME", or "download: folder PATH", "as NAME", "off", "apart" or "lost" */
static void hear_download(const char *line)
{
    static char saved_as[LINE];
    char news[LINE + 100];
    unsigned int have, total;
    int state, at = 0, i, spare = -1;

    if (!strncmp(line, "folder ", 7)) {
        downloads_folder(line + 7);
        return;
    }
    if (!strncmp(line, "as ", 3)) {
        strcpy(saved_as, line + 3);
        return;
    }
    if (!strcmp(line, "off")) {
        information("BTTF : Downloads",
            "The server can't send downloads to this SGI, so they stay on the server.\n\n"
            "It may be older than this client, or its second port may not be open.\n"
            "On the server's PC or Mac, get the newest bttf-server.sh and run:\n"
            "sh bttf-server.sh update");
        return;
    }
    if (!strcmp(line, "apart")) {
        information("BTTF : Files",
            "This server can't use the Files settings, so the browser opened without them.\n\n"
            "Logins, bookmarks, history and downloads of this session stay on the server.\n"
            "The browser data on this SGI stays as it is.\n\n"
            "The server may be older than this client, or its second port may not be open.\n"
            "On the server's PC or Mac, get the newest bttf-server.sh and run:\n"
            "sh bttf-server.sh update");
        return;
    }
    if (!strcmp(line, "lost")) {
        i = any_download();
        downloads_end(FILES_FAILED);
        forget_downloads();
        show_downloads(NULL);
        if (i)
            information("BTTF : Downloads", "The connection for files broke, so the download did not finish.");
        return;
    }
    if (sscanf(line, "%d %u %u %n", &state, &have, &total, &at) < 3 || !at)
        return;
    if (state == FILES_NOT_KEPT) {
        information("BTTF : Browser Data", "The browser's data could not be saved on this SGI.\n\nIs its disk full?");
        return;
    }
    line += at;
    for (i = 0; i < DOWNLOADS && !(downloading[i].used && !strcmp(downloading[i].name, line)); i++)
        if (!downloading[i].used && spare < 0)
            spare = i;
    if (i == DOWNLOADS)
        i = spare;
    news[0] = 0;
    if (i >= 0) {
        strncpy(downloading[i].name, line, LINE - 1);
        downloading[i].have = have;
        downloading[i].total = have <= total ? total : 0;
        downloading[i].used = state == FILES_ARRIVING;
    }
    downloads_news(line, state == FILES_SAVED ? saved_as : "", have, total, state);
    if (state == FILES_SAVED) {
        sprintf(news, "Saved %.200s", saved_as[0] ? saved_as : line);
        saved_as[0] = 0;
    }
    show_downloads(news[0] ? news : NULL);
    if (state == FILES_FAILED) {
        sprintf(news, "%.200s could not be saved on this SGI.\n\nIs its disk full?", line);
        information("BTTF : Downloads", news);
    }
}

/* What the server can do, for Browser Settings and Product Information: "HOST PORT VERSION FEATURE=1 ..." */
static void hear_about(const char *text)
{
    char old[LINE];

    read_form("Server", " %[^\n]", old);
    if (strcmp(old, text))
        save_line("Server", text);
}

/* Pass on what they print, and remember the launcher's own words. */
static void hear(XtPointer data, int *fd, XtInputId *id)
{
    static char line[LINE];
    static int n = 0;
    char buffer[256];
    int got = read(*fd, buffer, sizeof buffer), i;

    if (got < 0 && errno == EINTR)
        return;
    if (got <= 0) {
        n = 0;
        ended();
        return;
    }
    write(2, buffer, got);
    for (i = 0; i < got; i++) {
        if (buffer[i] != '\n') {
            if (n < LINE - 1)
                line[n++] = buffer[i];
            continue;
        }
        line[n] = 0;
        n = 0;
        if (!strncmp(line, "download: ", 10))
            hear_download(line + 10);
        else if (!strncmp(line, "about: ", 7))
            hear_about(line + 7);
        else if (!strncmp(line, "server: ", 8))
            hear_server(line + 8);
        else if (!strncmp(line, "bttf:   ", 8)) {    /* more of the last message */
            if (strlen(said) + strlen(line + 8) + 2 <= sizeof said)
                strcat(strcat(said, "\n"), line + 8);
        } else if (!strncmp(line, "bttf: ", 6))
            strcpy(said, line + 6);
    }
}

/* The viewer draws the pointer in the browser's shape. Give it the colours that the
 * scheme has for programs' pointers (Base sets red and white), if there are any. */
static void find_pointer(void)
{
    static struct { String inside, edge; } name;
    static XtResource wanted[] = {
        { "normalCursorForeground", "NormalCursorForeground", XtRString, sizeof(String), 0, XtRString, NULL },
        { "normalCursorBackground", "NormalCursorBackground", XtRString, sizeof(String), sizeof(String), XtRString, NULL }
    };
    static char variable[80];
    XColor in, out;
    Colormap map = DefaultColormap(dpy, DefaultScreen(dpy));

    XtGetApplicationResources(top, (XtPointer)&name, wanted, XtNumber(wanted), NULL, 0);
    if (!name.inside || !name.edge || !XParseColor(dpy, map, name.inside, &in)
        || !XParseColor(dpy, map, name.edge, &out))
        return;
    sprintf(variable, "BTTF_POINTER=#%04x%04x%04x #%04x%04x%04x",
            in.red, in.green, in.blue, out.red, out.green, out.blue);
    putenv(variable);
}

static void read_files_wanted(void)
{
    char word[LINE];

    read_line("Downloads", word);
    strcpy(files_wanted, strcmp(word, "sgi") ? "- " : "sgi ");
    read_line("BrowserData", word);
    strcat(files_wanted, strcmp(word, "sgi") ? "- " : "sgi ");
    if (files_wanted[0] == 's') {
        read_form("DownloadFolder", " %[^\n]", word);
        strcat(files_wanted, word);
    }
}

static void start(void)
{
    static char variable[60], before[60];
    char window[40], text[LINE];
    int ends[2];

    said[0] = 0;
    read_sites();
    sent = sites;               /* the launcher reads the file too */
    read_files_wanted();
    strcpy(files_here, files_wanted);
    downloads_folder("");       /* until the launcher says where */
    sprintf(before, "BTTF_REPLACES=%s", restarting ? launch : "");
    putenv(before);             /* so that the server brings the tabs along */
    restarting = 0;
    sprintf(launch, "%08lx%08lx", (unsigned long)time(NULL) & 0xffffffff,
            (unsigned long)getpid() & 0xffffffff);
    sprintf(variable, "BTTF_LAUNCH=%s", launch);
    putenv(variable);
    sprintf(window, "0x%lx", (unsigned long)XtWindow(area));
    if (pipe(ends) < 0 || (child = fork()) < 0) {
        child = 0;
        show_failure("This SGI could not start another program.");
        return;
    }
    if (child == 0) {
        setpgid(0, 0);          /* so that we can end the viewer along with it */
        dup2(ends[1], 1);
        dup2(ends[1], 2);
        close(ends[0]);
        close(ends[1]);
        close(ConnectionNumber(dpy));
        execl(launcher, launcher, "-into", window, size, (char *)0);
        _exit(127);
    }
    close(ends[1]);
    from_child = ends[0];
    fcntl(from_child, F_SETFD, 1);
    input = XtAppAddInput(app, from_child, (XtPointer)XtInputReadMask, hear, NULL);
    sprintf(text, "Connecting to %.300s", host);
    show_field(STATE, text);
}

static void give_up(XtPointer data, XtIntervalId *id)
{
    quit(NULL, NULL, NULL);
}

static void leave(Widget w, XtPointer data, XtPointer call);

static void leave_anyway(Widget w, XtPointer data, XtPointer call)
{
    forget_downloads();
    leave(w, NULL, NULL);
}

/* A download ends with the browser, so ask first. */
static void ask_leave(void)
{
    static Widget box;
    XmString s, yes, no;

    if (!box) {
        box = XmCreateQuestionDialog(top, "question", NULL, 0);
        s = text_of("A download is still running. Exit anyway?");
        yes = text_of("Exit");
        no = text_of("Cancel");
        XtVaSetValues(XtParent(box), XmNtitle, "BTTF : Exit", NULL);
        XtVaSetValues(box, XmNmessageString, s, XmNokLabelString, yes, XmNcancelLabelString, no,
                      XmNdefaultButtonType, XmDIALOG_CANCEL_BUTTON, NULL);
        XmStringFree(s);
        XmStringFree(yes);
        XmStringFree(no);
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_HELP_BUTTON));
        XtAddCallback(box, XmNokCallback, leave_anyway, NULL);
    }
    XtManageChild(box);
}

/* Ask the viewer to end, as closing its own window would. */
static void close_viewer(void)
{
    XClientMessageEvent e;

    memset(&e, 0, sizeof e);
    e.type = ClientMessage;
    e.window = viewer;
    e.message_type = XmInternAtom(dpy, "WM_PROTOCOLS", False);
    e.format = 32;
    e.data.l[0] = XmInternAtom(dpy, "WM_DELETE_WINDOW", False);
    e.data.l[1] = CurrentTime;
    XSendEvent(dpy, viewer, False, 0, (XEvent *)&e);
}

/* Start the browser again if the settings now say something else about files. A running download goes first. */
static void restart_if_needed(void)
{
    char word[LINE];

    if (viewer == None || leaving || restarting || lost_at || !strcmp(files_here, files_wanted) || any_download())
        return;
    read_line("Restart", word);
    if (!strcmp(word, "no"))
        return;                 /* it counts from the next start */
    restarting = 1;
    show_field(STATE, "Restarting the browser");
    close_viewer();
}

static void leave(Widget w, XtPointer data, XtPointer call)
{
    if (viewer != None && !leaving && !lost_at && any_download()) {
        ask_leave();
        return;
    }
    if (viewer == None || leaving || lost_at)
        quit(w, data, call);
    leaving = 1;
    close_viewer();
    XtAppAddTimeOut(app, 2000, give_up, NULL);
}

/* ---- the viewer's window ---- */

static void limit_size(void);

/* The viewer's window may go away at any moment. */
static int ignore(Display *d, XErrorEvent *e)
{
    return 0;
}

static void no_updates(XtPointer data, XtIntervalId *id)
{
    quiet = 0;
    show_field(UPDATES, "0 updates/s");
    show_field(RATE, "0 KB/s");
}

/* The page's title, with our name in place of the browser's. */
static void read_title(void)
{
    static const char ending[] = " - " RENDERER;
    char *title = NULL, text[1024];
    int length;

    if (!XFetchName(dpy, viewer, &title) || !title)
        return;
    length = strlen(title);
    if (length >= (int)sizeof ending - 1 && !strcmp(title + length - (sizeof ending - 1), ending))
        length -= sizeof ending - 1;
    if (!strcmp(title, RENDERER) || length > (int)sizeof text - 8)
        length = 0;
    sprintf(text, "%.*s%sBTTF", length, title, length ? " - " : "");
    if (title[0])
        set_title(text);
    XFree(title);
}

static void draw_gauge(Widget w, XtPointer data, XtPointer call)
{
    Dimension width, height;
    int part;

    if (!XtIsRealized(gauge))
        return;
    XClearWindow(dpy, XtWindow(gauge));
    if (memory < 0)
        return;
    XtVaGetValues(gauge, XmNwidth, &width, XmNheight, &height, NULL);
    part = (int)width * memory / 100;
    if (part > 0)
        XFillRectangle(dpy, XtWindow(gauge), memory >= MEMORY_HIGH ? gauge_high_gc : gauge_gc,
                       0, 0, part, height);
}

static void show_memory(int percent)
{
    char text[LINE];

    if (percent == memory)
        return;
    memory = percent;
    strcpy(text, "Memory");
    if (percent >= 0)
        sprintf(text, "Memory %d%%", percent);
    show_field(MEMORY, text);
    draw_gauge(NULL, NULL, NULL);
}

/*
 * The server says how much memory it uses, and warns us in time if that grows
 * slowly. One huge page can fill it within seconds, so also say what happened.
 */
static void read_memory(void)
{
    static int warned = 0;
    unsigned char *data = NULL;
    unsigned long n, left;
    int percent, format, forced = 0;
    long count;
    char site[SITE];
    Atom type;

    if (XGetWindowProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_MEMORY", False), 0, 75, False,
                           XA_STRING, &type, &format, &n, &left, &data) != Success || !data)
        return;
    site[0] = 0;
    if (format == 8 && sscanf((char *)data, "%*d %*d %d %255s", &forced, site) >= 1)
        show_site(site, forced);
    if (format == 8 && sscanf((char *)data, "%d %ld", &percent, &count) == 2
        && percent >= 0 && percent <= 100 && count >= 0) {
        show_memory(percent);
        if (stopped >= 0 && count > stopped) {
            warned = 1;                 /* one message is enough */
            information("BTTF : Out of Memory",
                "The server ran out of memory, so a page was stopped.\n\n"
                "Close some tabs before you load it again. If it happens again,\n"
                "the page is too large for the server's memory.");
        } else if (percent >= MEMORY_HIGH && !warned) {
            warned = 1;
            if (wants_warning())
                information("BTTF : Memory",
                    "The server's memory is almost full. Close some tabs,\n"
                    "or it may have to stop a page.");
        } else if (percent < MEMORY_FINE)
            warned = 0;
        stopped = count;
    }
    XFree(data);
}

static void show_size(int w, int h)
{
    char text[LINE];

    if (!picture_depth)
        return;
    sprintf(text, "%d x %d, %d-bit", w, h, picture_depth);
    show_field(SIZE, text);
}

static void read_status(void)
{
    unsigned char *data = NULL;
    unsigned long n, left, bytes;
    int w, h, depth, updates, jpeg, format;
    long ms;
    double rate;
    Atom type;
    char text[LINE];

    if (XGetWindowProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_STATUS", False), 0, 60, False,
                           XA_STRING, &type, &format, &n, &left, &data) != Success || !data)
        return;
    if (format == 8 && sscanf((char *)data, "%d %d %d %ld %d %lu %d", &w, &h, &depth, &ms,
                              &updates, &bytes, &jpeg) == 7 && ms > 0) {
        sprintf(text, "%ld updates/s", (updates * 1000L + ms / 2) / ms);
        show_field(UPDATES, text);
        rate = (double)bytes / ms;      /* thousands of bytes a second */
        if (rate < 999.5)
            sprintf(text, "%.0f KB/s", rate);
        else
            sprintf(text, "%.1f MB/s", rate / 1000);
        show_field(RATE, text);
        show_field(METHOD, jpeg ? "JPEG" : "Exact");
        picture_depth = depth;
        show_size(w, h);
        /* It says nothing while the picture stands still. */
        if (quiet)
            XtRemoveTimeOut(quiet);
        quiet = XtAppAddTimeOut(app, 2200, no_updates, NULL);
    }
    XFree(data);
}

/* Our own small picture. Locked in the colour of the text, or open and red. */
static void draw_lock(Window w, GC gc, int x, int height, int locked)
{
    int y = (height - LOCK_H) / 2;

    XFillRectangle(dpy, w, gc, x, y + 6, 9, 7);
    if (locked) {                       /* the bow, two pixels wide */
        XFillRectangle(dpy, w, gc, x + 1, y + 2, 2, 4);
        XFillRectangle(dpy, w, gc, x + 6, y + 2, 2, 4);
        XFillRectangle(dpy, w, gc, x + 2, y, 5, 2);
    } else {                            /* swung open to the right */
        XFillRectangle(dpy, w, gc, x + 5, y + 2, 2, 4);
        XFillRectangle(dpy, w, gc, x + 9, y + 2, 2, 2);
        XFillRectangle(dpy, w, gc, x + 6, y, 4, 2);
    }
}

static int is_enforced(void);

/* Another small picture of our own: a shield with a check mark, while a listed site keeps encryption on. */
static void draw_shield(Window w, GC gc, int x, int height)
{
    static const char inset[] = {4, 0, 0, 0, 0, 0, 0, 1, 1, 2, 3, 4};   /* of each row, from both sides */
    static const char check[][2] = {{2, 5}, {3, 6}, {4, 5}, {5, 4}, {6, 3}};
    int y = (height - (int)sizeof inset) / 2, i;

    for (i = 0; i < (int)sizeof inset; i++)
        XFillRectangle(dpy, w, gc, x + inset[i], y + i, 9 - 2 * inset[i], 1);
    for (i = 0; i < 5; i++)
        XClearArea(dpy, w, x + check[i][0], y + check[i][1], 1, 2, False);
}

static void draw_padlock(Widget w, XtPointer data, XtPointer call)
{
    Dimension height;

    if (!XtIsRealized(padlock))
        return;
    XClearWindow(dpy, XtWindow(padlock));
    if (encryption < 0)
        return;
    XtVaGetValues(padlock, XmNheight, &height, NULL);
    draw_lock(XtWindow(padlock), encryption ? locked_gc : open_gc, 0, height, encryption);
    if (encryption && is_enforced())
        draw_shield(XtWindow(padlock), locked_gc, LOCK_W + 1, height);
}

/* The switch does nothing now. */
static int is_enforced(void)
{
    int i;

    for (i = 0; i < sites.count; i++)
        if (open_site[0] && site_matches(sites.site[i], open_site))
            return 1;
    return enforced;
}

/*
 * A switch and a padlock. The slider is on the right and green when it is on, or on the left and red. For a site
 * that is always encrypted, it is on in paler colours, and a click does nothing.
 */
static void draw_switch(Widget w, XtPointer data, XtPointer call)
{
    enum { WIDE = 22, HIGH = 11, SLIDER = 11 };
    Dimension height;
    Window at;
    int y, forced = is_enforced(), on = wanted || forced, x = on ? WIDE - SLIDER : 0;
    GC edge = forced ? pale_edge_gc : locked_gc, track = forced ? pale_dark_gc : dark_gc;

    if (!XtIsRealized(on_off))
        return;
    at = XtWindow(on_off);
    XtVaGetValues(on_off, XmNheight, &height, NULL);
    y = ((int)height - HIGH) / 2;
    XClearWindow(dpy, at);
    XFillRectangle(dpy, at, track, 0, y, WIDE, HIGH);
    XDrawRectangle(dpy, at, edge, 0, y, WIDE - 1, HIGH - 1);
    XDrawRectangle(dpy, at, edge, x, y, SLIDER - 1, HIGH - 1);
    /* Raised, like a button: light at the top and left, dark at the bottom and right */
    XFillRectangle(dpy, at, light_gc, x + 1, y + 1, SLIDER - 2, HIGH - 2);
    XFillRectangle(dpy, at, track, x + 2, y + 2, SLIDER - 3, HIGH - 3);
    XFillRectangle(dpy, at, forced ? pale_on_gc : on ? on_gc : open_gc, x + 2, y + 2, SLIDER - 4, HIGH - 4);
    draw_lock(at, on ? edge : open_gc, WIDE + 4, height, on);
}

/* A plus sign, a padlock and the shield */
enum { ADD_W = 31 };

static void draw_add(Widget w, XtPointer data, XtPointer call)
{
    Dimension width, height;
    int x, y;
    GC gc = XtIsSensitive(add_button) ? locked_gc : dark_gc;

    if (!XtIsRealized(add_button))
        return;
    XtVaGetValues(add_button, XmNwidth, &width, XmNheight, &height, NULL);
    x = ((int)width - ADD_W) / 2;
    y = (int)height / 2;
    XFillRectangle(dpy, XtWindow(add_button), gc, x, y - 1, 7, 1);
    XFillRectangle(dpy, XtWindow(add_button), gc, x + 3, y - 4, 1, 7);
    draw_lock(XtWindow(add_button), gc, x + 10, height, 1);
    draw_shield(XtWindow(add_button), gc, x + 22, height);
}

/* Everything that depends on the open site and the list. */
static void show_enforced(void)
{
    int i, on_list = 0, forced = is_enforced(), can;

    for (i = 0; i < sites.count; i++)
        on_list |= open_site[0] && site_matches(sites.site[i], open_site);
    can = open_site[0] && !on_list;
    XmToggleButtonSetState(on_off_entry, wanted || forced, False);
    XtSetSensitive(on_off_entry, !forced);
    XtSetSensitive(remove_entry, on_list);
    XtSetSensitive(add_entry, can);
    if (XtIsSensitive(add_button) != can) {
        XtSetSensitive(add_button, can);
        if (XtIsRealized(add_button))   /* draws it again, with the rest of the button */
            XClearArea(dpy, XtWindow(add_button), 0, 0, 0, 0, True);
    }
    draw_switch(on_off, NULL, NULL);
    XtVaSetValues(padlock, XmNwidth, forced ? LOCK_W + SHIELD_W : LOCK_W, NULL);
    draw_padlock(padlock, NULL, NULL);
}

/* The server says which site is open. */
static void show_site(const char *site, int forced)
{
    if (site[0] && !site_good(site))
        site = "";
    if (!strcmp(site, open_site) && forced == enforced)
        return;
    strcpy(open_site, site);
    enforced = forced;
    show_enforced();
}

static void show_switch(int on)
{
    if (on == wanted)
        return;
    wanted = on;
    show_enforced();
}

static void show_padlock(int how)
{
    if (how == encryption)
        return;
    encryption = how;
    draw_padlock(padlock, NULL, NULL);
}

static void read_encryption(void)
{
    unsigned char *data = NULL;
    unsigned long n, left;
    int format;
    Atom type;

    if (XGetWindowProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_ENCRYPTION", False), 0, 3, False,
                           XA_STRING, &type, &format, &n, &left, &data) != Success || !data)
        return;
    if (format == 8 && n == 1)
        show_padlock(data[0] - '0');
    XFree(data);
}

/* Tell the viewer what the settings say now. They may have changed since it started. */
static char asked;

static int wants_encryption(void)
{
    char word[LINE];

    read_line("Encryption", word);
    return strcmp(word, "none") != 0;
}

static void ask_encryption(void)
{
    char how[2];

    show_switch(wants_encryption());
    how[0] = wanted ? '1' : '0';
    how[1] = 0;
    if (viewer == None || how[0] == asked)
        return;
    asked = how[0];
    XChangeProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_ENCRYPT", False), XA_STRING, 8,
                    PropModeReplace, (unsigned char *)how, 1);
}

/* Bring the server a list that has changed. Another process does it, as that may take a moment. */
static void send_sites(void)
{
    int status = 0;

    if (updater > 0) {
        if (waitpid(updater, &status, WNOHANG) == 0)
            return;             /* watch_settings looks again */
        updater = 0;
        if (status && viewer != None && !leaving)
            information("BTTF : Information", "The server did not get the enforcement list. It gets the list\n"
                        "when you open the browser again.");
    }
    if (viewer == None || !launch[0] || same_sites(&sites, &sent))
        return;
    sent = sites;
    if ((updater = fork()) != 0) {
        if (updater < 0)
            updater = 0;
        return;
    }
    setsid();
    close(ConnectionNumber(dpy));
    if (from_child >= 0)
        close(from_child);
    execl(launcher, launcher, "-update", launch, (char *)0);
    _exit(127);
}

/* Ask for a picture as large as the space for it. */
static void ask_size(XtPointer data, XtIntervalId *id)
{
    Dimension width, height;
    int w, h;
    char text[40];

    settling = 0;
    if (!can_resize || viewer == None)
        return;
    XtVaGetValues(scroll, XmNwidth, &width, XmNheight, &height, NULL);
    w = width < LEAST_W ? LEAST_W : width > most_w ? most_w : width;
    h = height < LEAST_H ? LEAST_H : height > most_h ? most_h : height;
    /* Once for each size: the server may have refused it. */
    if ((w == picture_w && h == picture_h) || (w == wish_w && h == wish_h))
        return;
    wish_w = w;
    wish_h = h;
    sprintf(text, "%d %d", w, h);
    XChangeProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_WISH", False), XA_STRING, 8,
                    PropModeReplace, (unsigned char *)text, strlen(text));
}

/* Where a field's frame is: two of them have a picture beside the text. */
static Widget frame_of(int i)
{
    Widget w = XtParent(field[i]);

    return i == MEMORY || i == BROWSER ? XtParent(w) : w;
}

/*
 * The padlock and the shield are always in sight. A long name is cut, and in a narrow window the fields
 * that matter least go, then more of the name.
 */
static void fit_bar(void)
{
    enum { MOST = 30, LEAST = 8, MESSAGE = 30 };
    static const int leave[] = {SIZE, METHOD, RATE, UPDATES, MEMORY};
    static int last_width, last_most;
    Dimension width, w[FIELDS], left, text_w;
    Position left_x;
    int i, need, most = strlen(host) > MOST ? MOST : strlen(host), gone[FIELDS];
    char text[LINE];
    XmFontList font;
    XmString s = NULL;
    Widget right = NULL;

    XtVaGetValues(top, XmNwidth, &width, NULL);
    if (width == last_width)
        return;
    last_width = width;
    XtVaGetValues(add_button, XmNx, &left_x, XmNwidth, &left, NULL);
    need = left_x + left + MESSAGE;
    for (i = BROWSER; i < FIELDS; i++) {
        gone[i] = 0;
        XtVaGetValues(frame_of(i), XmNwidth, &w[i], NULL);
        need += i == BROWSER ? 0 : w[i] + 2;
    }
    /* The name's own width, with room for the shield also while there is none */
    XtVaGetValues(field[BROWSER], XmNfontList, &font, XmNwidth, &text_w, NULL);
    w[BROWSER] -= text_w;
    if (!is_enforced())
        w[BROWSER] += SHIELD_W;
    i = 0;
    for (;;) {
        if (s)
            XmStringFree(s);
        if (most < (int)strlen(host))
            sprintf(text, RENDERER " @ %.*s...", most - 3, host);
        else
            sprintf(text, RENDERER " @ %s", host);
        s = text_of(text);
        text_w = XmStringWidth(font, s) + 4;
        if (need + w[BROWSER] + text_w + 2 <= (int)width)
            break;
        if (i < (int)XtNumber(leave)) {
            need -= w[leave[i]] + 2;
            gone[leave[i++]] = 1;
        } else if (most > LEAST)
            most--;
        else
            break;
    }
    if (most != last_most)
        XtVaSetValues(field[BROWSER], XmNlabelString, s, XmNwidth, text_w, NULL);
    last_most = most;
    XmStringFree(s);
    for (i = FIELDS - 1; i >= BROWSER; i--) {
        if (gone[i]) {
            XtUnmanageChild(frame_of(i));
            continue;
        }
        XtVaSetValues(frame_of(i), XmNrightAttachment, right ? XmATTACH_WIDGET : XmATTACH_FORM,
                      XmNrightWidget, right, NULL);
        XtManageChild(frame_of(i));
        right = frame_of(i);
    }
}

/* The browser draws its page anew for each size, so wait until the user is done. */
static void space_changed(Widget w, XtPointer data, XEvent *event, Boolean *more)
{
    if (event->type != ConfigureNotify)
        return;
    fit_bar();
    if (settling)
        XtRemoveTimeOut(settling);
    settling = XtAppAddTimeOut(app, 300, ask_size, NULL);
}

/* The viewer says how large the picture is, if the server can change that. */
static void read_size(void)
{
    unsigned char *data = NULL;
    unsigned long n, left;
    int w, h, format;
    Atom type;

    if (XGetWindowProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_SIZE", False), 0, 10, False,
                           XA_STRING, &type, &format, &n, &left, &data) != Success || !data)
        return;
    if (format == 8 && sscanf((char *)data, "%d %d", &w, &h) == 2
        && w > 0 && h > 0 && w <= VIEWER_MOST && h <= VIEWER_MOST) {
        can_resize = 1;
        picture_w = w;
        picture_h = h;
        XtVaSetValues(area, XmNwidth, w, XmNheight, h, NULL);
        XResizeWindow(dpy, viewer, w, h);
        limit_size();
        show_size(w, h);
        if (!settling)                  /* the window may have changed again */
            ask_size(NULL, NULL);
    }
    XFree(data);
}

/* The viewer has put its window into ours. */
static void adopt(Window w)
{
    XWindowAttributes a;
    Window both[2];

    viewer = w;
    XSelectInput(dpy, viewer, PropertyChangeMask);
    if (!XGetWindowAttributes(dpy, viewer, &a)) {
        viewer = None;
        return;
    }
    if (a.colormap != DefaultColormapOfScreen(XtScreen(top))) {
        /* The window manager installs these colours along with ours. */
        both[0] = viewer;
        both[1] = XtWindow(top);
        XSetWMColormapWindows(dpy, XtWindow(top), both, 2);
    }
    XMoveResizeWindow(dpy, viewer, 0, 0, picture_w, picture_h);
    end_lost();
    show_field(STATE, "");              /* the server isn't where the page comes from */
    read_title();
    read_status();
    read_memory();
    read_encryption();
    asked = 0;
    ask_encryption();
    send_sites();                       /* it may have changed while we were connecting */
    read_size();
}

static void area_event(Widget w, XtPointer data, XEvent *event, Boolean *more)
{
    if (event->type == ReparentNotify && event->xreparent.parent == XtWindow(area))
        adopt(event->xreparent.window);
    else if (event->type == DestroyNotify && event->xdestroywindow.window == viewer) {
        viewer = None;
        if (leaving)
            quit(NULL, NULL, NULL); /* don't wait for the launcher */
    }
}

/*
 * Alt and a menu's letter open it, also with the mouse over the picture: Motif
 * has X send it those keys. They no longer reach the browser.
 */
static KeyCode menu_key[8];
static int menu_keys = 0;

static int is_menu_key(XKeyEvent *e)
{
    int i;

    for (i = 0; i < menu_keys; i++)
        if ((e->state & Mod1Mask) && e->keycode == menu_key[i])
            return 1;
    return 0;
}

static char passed[256];                /* by keycode: down in the browser because of us */

/*
 * X sends keys to the picture by itself while the mouse is over it. If the
 * window has the keyboard and the mouse is elsewhere, pass each key on.
 */
static void pass_key(Widget w, XtPointer data, XEvent *event, Boolean *more)
{
    if (viewer == None || event->xkey.send_event || is_menu_key(&event->xkey))
        return;
    event->xkey.window = viewer;
    XSendEvent(dpy, viewer, False, 0, event);
    passed[event->xkey.keycode & 255] = event->type == KeyPress;
    *more = False;
}

/*
 * The keyboard goes elsewhere, such as to a menu, which then also gets the
 * release. The browser would think that Alt is still down.
 */
static void release_keys(void)
{
    XKeyEvent e;
    int i;

    memset(&e, 0, sizeof e);
    e.type = KeyRelease;
    e.display = dpy;
    e.window = viewer;
    e.root = RootWindowOfScreen(XtScreen(top));
    e.same_screen = True;
    for (i = 0; i < 256; i++)
        if (passed[i]) {
            passed[i] = 0;
            e.keycode = i;
            if (viewer != None)
                XSendEvent(dpy, viewer, False, 0, (XEvent *)&e);
        }
}

/* Press a shortcut in the browser, such as "Control_L r". */
static void send_keys(Widget w, XtPointer data, XtPointer call)
{
    char text[60], *word;
    KeyCode code[4];
    int n = 0, i;
    XKeyEvent e;

    if (viewer == None)
        return;
    strcpy(text, (char *)data);
    for (word = strtok(text, " "); word && n < 4; word = strtok(NULL, " "))
        if (!(code[n++] = XKeysymToKeycode(dpy, XStringToKeysym(word))))
            return;
    release_keys();
    memset(&e, 0, sizeof e);
    e.display = dpy;
    e.window = viewer;
    e.root = RootWindowOfScreen(XtScreen(top));
    e.time = XtLastTimestampProcessed(dpy);
    e.same_screen = True;
    for (i = 0; i < 2 * n; i++) {       /* down in order, then up in reverse */
        e.type = i < n ? KeyPress : KeyRelease;
        e.keycode = code[i < n ? i : 2 * n - 1 - i];
        XSendEvent(dpy, viewer, False, 0, (XEvent *)&e);
    }
}

/*
 * The viewer looks for text to paste when the mouse reaches the picture. It
 * should also do that for the menus, and when the keyboard comes to us.
 */
static void look_for_text(void)
{
    if (viewer != None)
        XChangeProperty(dpy, viewer, XmInternAtom(dpy, "_BTTF_ENTER", False), XA_STRING, 8,
                        PropModeReplace, (unsigned char *)"", 0);
}

static void entered(Widget w, XtPointer data, XEvent *event, Boolean *more)
{
    if (event->type == EnterNotify || event->type == FocusIn)
        look_for_text();
    if (event->type == FocusOut)
        release_keys();
}

static void press_paste(XtPointer data, XtIntervalId *id)
{
    send_keys(NULL, "Control_L v", NULL);
}

/* The text has to be there before the keys. */
static void paste(Widget w, XtPointer data, XtPointer call)
{
    look_for_text();
    XtAppAddTimeOut(app, 250, press_paste, NULL);
}

/* ---- menus ---- */

static void limit_size(void)
{
    Dimension width, height, aw, ah;

    XtVaGetValues(top, XmNwidth, &width, XmNheight, &height, NULL);
    XtVaGetValues(scroll, XmNwidth, &aw, XmNheight, &ah, NULL);
    /* No larger than the picture can be, and never too small for the menus. */
    XtVaSetValues(top, XmNmaxWidth, width - aw + (can_resize ? most_w : picture_w),
                  XmNmaxHeight, height - ah + (can_resize ? most_h : picture_h),
                  XmNminWidth, 320, XmNminHeight, height - ah + 100, NULL);
}

/* Take over another Max Window Size at once. The settings are a program of their own. */
static void watch_settings(XtPointer data, XtIntervalId *id)
{
    static struct stat last;
    struct stat st;
    int old_w = most_w, old_h = most_h;
    Dimension width, height, aw, ah;

    XtAppAddTimeOut(app, 1000, watch_settings, NULL);
    if (updater > 0)
        send_sites();
    restart_if_needed();
    if (stat(path, &st) < 0
        || (st.st_ino == last.st_ino && st.st_mtime == last.st_mtime && st.st_size == last.st_size))
        return;
    last = st;
    read_files_wanted();        /* and restart_if_needed() a second later */
    read_limit();
    read_sites();
    show_enforced();
    send_sites();
    ask_encryption();
    if (most_w == old_w && most_h == old_h)
        return;
    limit_size();
    XtVaGetValues(top, XmNwidth, &width, XmNheight, &height, NULL);
    XtVaGetValues(scroll, XmNwidth, &aw, XmNheight, &ah, NULL);
    if (can_resize && ((int)aw > most_w || (int)ah > most_h))
        XtVaSetValues(top, XmNwidth, (int)aw > most_w ? width - aw + most_w : width,
                      XmNheight, (int)ah > most_h ? height - ah + most_h : height, NULL);
}

/* The window grows or shrinks, so that the picture keeps its size. */
static void place_bar(int yes)
{
    Dimension height, bar_height;

    if (XtIsManaged(bar) == yes)
        return;
    XtVaGetValues(top, XmNheight, &height, NULL);
    XtVaGetValues(bar, XmNheight, &bar_height, NULL);
    XtVaSetValues(top, XmNmaxHeight, 32767, XmNminHeight, 1, NULL);
    if (yes) {
        XtVaSetValues(top, XmNheight, height + bar_height, NULL);
        XtManageChild(bar);
        XtVaSetValues(scroll, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, bar, NULL);
    } else {
        XtVaSetValues(scroll, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtUnmanageChild(bar);
        XtVaSetValues(top, XmNheight, height - bar_height, NULL);
    }
    limit_size();
}

static void bar_chosen(Widget w, XtPointer data, XtPointer call)
{
    int yes = ((XmToggleButtonCallbackStruct *)call)->set;

    place_bar(yes);
    if (!save_line("StatusBar", yes ? "" : "no"))
        information("BTTF : Information", "The status bar's setting could not be saved.");
}

static void warning_chosen(Widget w, XtPointer data, XtPointer call)
{
    if (!save_line("MemoryWarning", ((XmToggleButtonCallbackStruct *)call)->set ? "" : "no"))
        information("BTTF : Information", "The setting could not be saved.");
}

static Widget downloads_entry;

static void downloads_chosen(Widget w, XtPointer data, XtPointer call)
{
    if (((XmToggleButtonCallbackStruct *)call)->set)
        downloads_open(0);
    else
        downloads_close();
}

/* The window opened by itself, or was closed in its own way. */
static void downloads_changed(int open)
{
    XmToggleButtonSetState(downloads_entry, open, False);
}

static void opens_chosen(Widget w, XtPointer data, XtPointer call)
{
    if (!save_line("OpenDownloads", ((XmToggleButtonCallbackStruct *)call)->set ? "" : "no"))
        information("BTTF : Information", "The setting could not be saved.");
}

/* From the menu, or from the switch, which has no state of its own to pass on. */
static void encryption_chosen(Widget w, XtPointer data, XtPointer call)
{
    int on = w == on_off_entry ? XmToggleButtonGetState(w) : !wanted;

    if (is_enforced())
        return;
    if (!save_line("Encryption", on ? "" : "none"))
        information("BTTF : Information", "The setting could not be saved.");
    wanted = -1;                        /* so that both show what the file says now */
    ask_encryption();
}

static void switch_pressed(Widget w, XtPointer data, XtPointer call)
{
    XEvent *e = ((XmDrawingAreaCallbackStruct *)call)->event;

    if (e->type == ButtonPress && e->xbutton.button == Button1)
        encryption_chosen(w, NULL, NULL);
}

/* ---- the enforcement list ---- */

static int save_sites(const Sites *all)
{
    if (!save_lines("Enforced", "", all)) {
        information("BTTF : Information", "The enforcement list could not be saved.");
        return 0;
    }
    read_sites();
    show_enforced();
    send_sites();
    return 1;
}

/* Add what a text field holds. Return 0 after saying what is wrong with it. */
static int add_typed(Widget field_of, Sites *all)
{
    char *typed = XmTextFieldGetString(field_of), site[SITE];
    int good = site_clean(typed, site);

    XtFree(typed);
    if (!good)
        information("BTTF : Information", "Enter a site such as www.example.com. For all of a site's\n"
                    "addresses, enter *.example.com.");
    else if (all->count == SITES && !has_site(all, site)) {
        information("BTTF : Information", "The enforcement list is full.");
        good = 0;
    } else if (!has_site(all, site))
        strcpy(all->site[all->count++], site);
    return good;
}

static void close_dialog(Widget w, XtPointer data, XtPointer call)
{
    XtUnmanageChild(w);
}

/* The keyboard goes to the text field when its dialog opens. */
static void type_in(Widget w, XtPointer data, XtPointer call)
{
    XmProcessTraversal((Widget)data, XmTRAVERSE_CURRENT);
}

/* A dialog with our own widgets above its two buttons. Returns the column for them. */
static Widget dialog(Widget *box, const char *title, const char *yes, XtCallbackProc run)
{
    XmString y = text_of(yes), n = text_of("Cancel");
    Widget column;
    Arg args[2];

    /* It has only the buttons that are named now. */
    XtSetArg(args[0], XmNokLabelString, y);
    XtSetArg(args[1], XmNcancelLabelString, n);
    *box = XmCreateTemplateDialog(top, "enforcement", args, 2);
    XtVaSetValues(XtParent(*box), XmNtitle, title, NULL);
    XtVaSetValues(*box, XmNautoUnmanage, False, NULL);
    XmStringFree(y);
    XmStringFree(n);
    XtAddCallback(*box, XmNokCallback, run, NULL);
    XtAddCallback(*box, XmNcancelCallback, close_dialog, NULL);
    column = XtVaCreateManagedWidget("column", xmRowColumnWidgetClass, *box, XmNspacing, 6, NULL);
    return column;
}

static void words(Widget parent, const char *text)
{
    XmString s = text_of(text);

    XtVaCreateManagedWidget("words", xmLabelWidgetClass, parent, XmNlabelString, s,
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    XmStringFree(s);
}

/* Add Site: this site alone, or everything of its owner. */
static Widget add_box, add_text, choice[2];
static char offered[2][SITE];

static void offer_chosen(Widget w, XtPointer data, XtPointer call)
{
    if (((XmToggleButtonCallbackStruct *)call)->set)
        XmTextFieldSetString(add_text, offered[w == choice[1]]);
}

static void add_site(Widget w, XtPointer data, XtPointer call)
{
    static Sites all;

    all = sites;
    if (add_typed(add_text, &all) && save_sites(&all))
        XtUnmanageChild(add_box);
}

static void open_add(Widget w, XtPointer data, XtPointer call)
{
    Widget column, radio;
    XmString s;
    int i, two;

    if (!open_site[0])
        return;
    if (!add_box) {
        column = dialog(&add_box, "BTTF : Add Site", "Add", add_site);
        words(column, "Always use Display Encryption for:");
        radio = XmCreateRadioBox(column, "radio", NULL, 0);
        for (i = 0; i < 2; i++) {
            choice[i] = XtVaCreateManagedWidget("choice", xmToggleButtonWidgetClass, radio, NULL);
            XtAddCallback(choice[i], XmNvalueChangedCallback, offer_chosen, NULL);
        }
        XtManageChild(radio);
        add_text = XtVaCreateManagedWidget("site", xmTextFieldWidgetClass, column, XmNcolumns, 40,
                                           XmNmaxLength, SITE - 1, NULL);
        XtAddCallback(add_box, XmNmapCallback, type_in, (XtPointer)add_text);
    }
    strcpy(offered[0], open_site);
    two = site_family(open_site, offered[1]);
    if (!two)
        offered[1][0] = 0;
    for (i = 0; i < 2; i++) {
        s = text_of(offered[i]);
        XtVaSetValues(choice[i], XmNlabelString, s, NULL);
        XmStringFree(s);
        /* Many sites have the login page at another of their addresses. */
        XmToggleButtonSetState(choice[i], i == two, False);
    }
    if (two)
        XtManageChild(choice[1]);
    else
        XtUnmanageChild(choice[1]);
    XmTextFieldSetString(add_text, offered[two]);
    XtManageChild(add_box);
    XRaiseWindow(dpy, XtWindow(XtParent(add_box)));
}

/* Remove Site: whatever covers the open site. That can be more than one line. */
static Sites leaves;

static void remove_site(Widget w, XtPointer data, XtPointer call)
{
    static Sites all;
    int i;

    all.count = 0;
    for (i = 0; i < sites.count; i++)
        if (!has_site(&leaves, sites.site[i]))
            strcpy(all.site[all.count++], sites.site[i]);
    save_sites(&all);
}

static void open_remove(Widget w, XtPointer data, XtPointer call)
{
    static Widget box;
    char text[4 * SITE + 200];
    XmString s;
    int i;

    leaves.count = 0;
    for (i = 0; i < sites.count; i++)
        if (open_site[0] && site_matches(sites.site[i], open_site))
            strcpy(leaves.site[leaves.count++], sites.site[i]);
    if (!leaves.count)
        return;
    if (!box) {
        box = XmCreateQuestionDialog(top, "remove", NULL, 0);
        XtVaSetValues(XtParent(box), XmNtitle, "BTTF : Remove Site", NULL);
        s = text_of("Remove");
        XtVaSetValues(box, XmNokLabelString, s, NULL);
        XmStringFree(s);
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_HELP_BUTTON));
        XtAddCallback(box, XmNokCallback, remove_site, NULL);
    }
    strcpy(text, "Remove this from the enforcement list?\n");
    for (i = 0; i < leaves.count; i++) {
        if (i == 3) {
            sprintf(text + strlen(text), "\nand %d more", leaves.count - i);
            break;
        }
        strcat(strcat(text, "\n"), leaves.site[i]);
    }
    s = text_of(text);
    XtVaSetValues(box, XmNmessageString, s, NULL);
    XmStringFree(s);
    XtManageChild(box);
}

/* Edit Enforcement List: works on a copy until OK. */
static Widget edit_box, edit_list, edit_text;
static Sites edited;

static void show_edited(void)
{
    XmString s;
    int i;

    XmListDeleteAllItems(edit_list);
    for (i = 0; i < edited.count; i++) {
        s = text_of(edited.site[i]);
        XmListAddItemUnselected(edit_list, s, 0);
        XmStringFree(s);
    }
}

static void edit_add(Widget w, XtPointer data, XtPointer call)
{
    if (!add_typed(edit_text, &edited))
        return;
    XmTextFieldSetString(edit_text, "");
    show_edited();
    XmListSetBottomPos(edit_list, 0);
}

static void take_out(int at)            /* counted from 1, as Motif does */
{
    for (; at < edited.count; at++)
        strcpy(edited.site[at - 1], edited.site[at]);
    edited.count--;
}

static void edit_remove(Widget w, XtPointer data, XtPointer call)
{
    int *at, n;

    if (!XmListGetSelectedPos(edit_list, &at, &n))
        return;
    while (n > 0)
        take_out(at[--n]);
    XtFree((char *)at);
    show_edited();
}

/* A double click takes a line back into the field. */
static void edit_line(Widget w, XtPointer data, XtPointer call)
{
    int at = ((XmListCallbackStruct *)call)->item_position;

    if (at < 1 || at > edited.count)
        return;
    XmTextFieldSetString(edit_text, edited.site[at - 1]);
    take_out(at);
    show_edited();
    XmProcessTraversal(edit_text, XmTRAVERSE_CURRENT);
}

static void edit_done(Widget w, XtPointer data, XtPointer call)
{
    char *typed = XmTextFieldGetString(edit_text);
    int more = typed[strspn(typed, " \t")] != 0;

    XtFree(typed);
    if (more && !add_typed(edit_text, &edited))
        return;                         /* typed, but not added yet */
    if (save_sites(&edited))
        XtUnmanageChild(edit_box);
}

static void open_edit(Widget w, XtPointer data, XtPointer call)
{
    Widget column, row, button;
    XmString s;
    Arg args[4];
    int i;

    if (!edit_box) {
        column = dialog(&edit_box, "BTTF : Edit Enforcement List", "OK", edit_done);
        words(column, "Always use Display Encryption for these sites:");
        i = 0;
        XtSetArg(args[i], XmNvisibleItemCount, 8); i++;
        XtSetArg(args[i], XmNselectionPolicy, XmEXTENDED_SELECT); i++;
        XtSetArg(args[i], XmNlistSizePolicy, XmCONSTANT); i++;
        edit_list = XmCreateScrolledList(column, "list", args, i);
        XtAddCallback(edit_list, XmNdefaultActionCallback, edit_line, NULL);
        XtManageChild(edit_list);
        words(column, "To change a site, double-click it. *.example.com also covers www.example.com.");
        edit_text = XtVaCreateManagedWidget("site", xmTextFieldWidgetClass, column, XmNcolumns, 40,
                                            XmNmaxLength, SITE - 1, NULL);
        row = XtVaCreateManagedWidget("row", xmRowColumnWidgetClass, column, XmNorientation, XmHORIZONTAL,
                                      XmNmarginWidth, 0, NULL);
        for (i = 0; i < 2; i++) {
            s = text_of(i ? "Remove" : "Add");
            button = XtVaCreateManagedWidget("button", xmPushButtonWidgetClass, row, XmNlabelString, s, NULL);
            XmStringFree(s);
            XtAddCallback(button, XmNactivateCallback, i ? edit_remove : edit_add, NULL);
        }
        XtAddCallback(edit_box, XmNmapCallback, type_in, (XtPointer)edit_text);
    }
    if (!XtIsManaged(edit_box)) {
        edited = sites;
        show_edited();
        XmTextFieldSetString(edit_text, "");
        XtManageChild(edit_box);
    }
    XRaiseWindow(dpy, XtWindow(XtParent(edit_box)));
}

static void open_settings(Widget w, XtPointer data, XtPointer call)
{
    pid_t pid = fork();

    if (pid == 0) {
        /* Let init be its parent, so that nobody has to wait for it. */
        close(ConnectionNumber(dpy));
        if (from_child >= 0)
            close(from_child);
        if (fork() == 0) {
            execl(launcher, "bttf-settings", "-settings", (char *)0);
            _exit(127);
        }
        _exit(0);
    }
    while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR)
        ;
}

static void show_keys(Widget w, XtPointer data, XtPointer call)
{
    information("BTTF : Keys & Shortcuts",
        "F10: use the menu bar\n"
        "Ctrl+Q: exit\n"
        "\n"
        "All other keys go to the browser. The menus show its most useful shortcuts.");
}

static void show_product(Widget w, XtPointer data, XtPointer call)
{
    char text[400], line[LINE], which[LINE];

    read_form("Server", " %*s %*s %s", which);
    sprintf(line, "Server: %.100s\n", !strcmp(which, "older") ? "0.6.0 or older" : which);
    sprintf(text, "BTTF: Chromium for IRIX\n"
            "Browse to the Future! ...well, Present.\n\n"
            "Client: %.100s\n"
            "Commit: " COMMIT "\n%s", version, which[0] ? line : "");
    information("BTTF : Product Information", text);
}

static Widget menu(Widget menubar, const char *name, char mnemonic)
{
    Widget pane = XmCreatePulldownMenu(menubar, "menu", NULL, 0), title;
    XmString s = text_of(name);

    title = XtVaCreateManagedWidget("title", xmCascadeButtonWidgetClass, menubar, XmNlabelString, s,
                                    XmNmnemonic, (KeySym)mnemonic, XmNsubMenuId, pane, NULL);
    XmStringFree(s);
    menu_key[menu_keys++] = XKeysymToKeycode(dpy, (KeySym)(mnemonic + 'a' - 'A'));
    if (!strcmp(name, "Help"))
        XtVaSetValues(menubar, XmNmenuHelpWidget, title, NULL);
    return pane;
}

/* "keys" is only shown: the browser itself, or "accelerator", acts on it. */
static Widget entry(Widget pane, const char *name, char mnemonic, const char *keys,
                    XtCallbackProc run, const char *data)
{
    XmString s = text_of(name), k = text_of(keys);
    Widget w = XtVaCreateManagedWidget("entry", xmPushButtonWidgetClass, pane, XmNlabelString, s,
                                       XmNmnemonic, (KeySym)mnemonic, XmNacceleratorText, k, NULL);
    XmStringFree(s);
    XmStringFree(k);
    XtAddCallback(w, XmNactivateCallback, run, (XtPointer)data);
    return w;
}

static void line(Widget pane)
{
    XtVaCreateManagedWidget("line", xmSeparatorWidgetClass, pane, NULL);
}

static void submenu(Widget pane, const char *name, char letter, Widget opens)
{
    XmString s = text_of(name);

    XtVaCreateManagedWidget("entry", xmCascadeButtonWidgetClass, pane, XmNlabelString, s,
                            XmNmnemonic, (KeySym)letter, XmNsubMenuId, opens, NULL);
    XmStringFree(s);
}

static Widget build_menus(void)
{
    Widget menubar = XmCreateMenuBar(form, "menubar", NULL, 0), m, w, secret, sites;
    XmString s;

    m = menu(menubar, "File", 'F');
    entry(m, "Open Location...", 'L', "Ctrl+L", send_keys, "Control_L l");
    line(m);
    w = entry(m, "Exit", 'x', "Ctrl+Q", leave, NULL);
    XtVaSetValues(w, XmNaccelerator, "Ctrl<Key>q", NULL);

    m = menu(menubar, "Edit", 'E');
    entry(m, "Undo", 'U', "Ctrl+Z", send_keys, "Control_L z");
    line(m);
    entry(m, "Cut", 't', "Ctrl+X", send_keys, "Control_L x");
    entry(m, "Copy", 'C', "Ctrl+C", send_keys, "Control_L c");
    entry(m, "Paste", 'P', "Ctrl+V", paste, NULL);
    entry(m, "Select All", 'A', "Ctrl+A", send_keys, "Control_L a");
    line(m);
    entry(m, "Find...", 'F', "Ctrl+F", send_keys, "Control_L f");

    m = menu(menubar, "View", 'V');
    entry(m, "Reload", 'R', "Ctrl+R", send_keys, "Control_L r");
    line(m);
    entry(m, "Zoom In", 'I', "Ctrl+=", send_keys, "Control_L equal");
    entry(m, "Zoom Out", 'O', "Ctrl+-", send_keys, "Control_L minus");
    entry(m, "Normal Size", 'N', "Ctrl+0", send_keys, "Control_L 0");
    line(m);
    s = text_of("Downloads");
    downloads_entry = XtVaCreateManagedWidget("entry", xmToggleButtonWidgetClass, m, XmNlabelString, s,
                                XmNmnemonic, (KeySym)'D', XmNindicatorType, XmN_OF_MANY,
                                XmNvisibleWhenOff, True, NULL);
    XmStringFree(s);
    XtAddCallback(downloads_entry, XmNvalueChangedCallback, downloads_chosen, NULL);
    s = text_of("Status Bar");
    w = XtVaCreateManagedWidget("entry", xmToggleButtonWidgetClass, m, XmNlabelString, s,
                                XmNmnemonic, (KeySym)'S', XmNindicatorType, XmN_OF_MANY,
                                XmNvisibleWhenOff, True, XmNset, wants_bar(), NULL);
    XmStringFree(s);
    XtAddCallback(w, XmNvalueChangedCallback, bar_chosen, NULL);

    m = menu(menubar, "Go", 'G');
    entry(m, "Back", 'B', "Alt+Left", send_keys, "Alt_L Left");
    entry(m, "Forward", 'F', "Alt+Right", send_keys, "Alt_L Right");
    entry(m, "Home", 'H', "Alt+Home", send_keys, "Alt_L Home");

    m = menu(menubar, "Options", 'O');
    entry(m, "Browser Settings...", 'S', "", open_settings, NULL);
    s = text_of("Memory Warning");
    w = XtVaCreateManagedWidget("entry", xmToggleButtonWidgetClass, m, XmNlabelString, s,
                                XmNmnemonic, (KeySym)'M', XmNindicatorType, XmN_OF_MANY,
                                XmNvisibleWhenOff, True, XmNset, wants_warning(), NULL);
    XmStringFree(s);
    XtAddCallback(w, XmNvalueChangedCallback, warning_chosen, NULL);
    s = text_of("Open Downloads Automatically");
    w = XtVaCreateManagedWidget("entry", xmToggleButtonWidgetClass, m, XmNlabelString, s,
                                XmNmnemonic, (KeySym)'D', XmNindicatorType, XmN_OF_MANY,
                                XmNvisibleWhenOff, True, XmNset, opens_downloads(), NULL);
    XmStringFree(s);
    XtAddCallback(w, XmNvalueChangedCallback, opens_chosen, NULL);
    secret = XmCreatePulldownMenu(m, "menu", NULL, 0);
    submenu(m, "Display Encryption", 'E', secret);
    s = text_of("Display Encryption On");
    on_off_entry = XtVaCreateManagedWidget("entry", xmToggleButtonWidgetClass, secret, XmNlabelString, s,
                                           XmNmnemonic, (KeySym)'O', XmNindicatorType, XmN_OF_MANY,
                                           XmNvisibleWhenOff, True, XmNset, wanted, NULL);
    XmStringFree(s);
    XtAddCallback(on_off_entry, XmNvalueChangedCallback, encryption_chosen, NULL);
    line(secret);
    sites = XmCreatePulldownMenu(secret, "menu", NULL, 0);
    submenu(secret, "Enforcement", 'E', sites);
    add_entry = entry(sites, "Add Site...", 'A', "", open_add, NULL);
    remove_entry = entry(sites, "Remove Site...", 'R', "", open_remove, NULL);
    entry(sites, "Edit Enforcement List...", 'E', "", open_edit, NULL);

    m = menu(menubar, "Help", 'H');
    entry(m, "Keys & Shortcuts", 'K', "", show_keys, NULL);
    entry(m, "Product Information", 'P', "", show_product, NULL);

    XtVaSetValues(menubar, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(menubar);
    return menubar;
}

/* ---- the window ---- */

static void build_padlock(Widget inner)
{
    XGCValues v;
    XColor red, exact;
    Pixel ground;

    XtVaSetValues(field[BROWSER], XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, NULL);
    padlock = XtVaCreateManagedWidget("padlock", xmDrawingAreaWidgetClass, inner, XmNwidth, LOCK_W,
        XmNheight, LOCK_H, XmNmarginWidth, 0, XmNmarginHeight, 0, XmNresizePolicy, XmRESIZE_NONE,
        XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, field[BROWSER], XmNleftOffset, 3,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 4, NULL);
    XtAddCallback(padlock, XmNexposeCallback, draw_padlock, NULL);
    /* Black in the usual schemes, and visible in the dark ones */
    XtVaGetValues(field[BROWSER], XmNforeground, &v.foreground, XmNbackground, &ground, NULL);
    XtVaSetValues(padlock, XmNbackground, ground, NULL);
    locked_gc = XtGetGC(padlock, GCForeground, &v);
    if (XAllocNamedColor(dpy, DefaultColormapOfScreen(XtScreen(top)), "red", &red, &exact)
        && red.pixel != ground)
        v.foreground = red.pixel;
    open_gc = XtGetGC(padlock, GCForeground, &v);
}

/* A colour halfway to the background's, or the colour itself if the display has no room for one more. */
static GC pale(GC of, Pixel ground)
{
    Colormap map = DefaultColormapOfScreen(XtScreen(top));
    XGCValues v;
    XColor c[2];

    XGetGCValues(dpy, of, GCForeground, &v);
    c[0].pixel = v.foreground;
    c[1].pixel = ground;
    XQueryColors(dpy, map, c, 2);
    c[0].red = c[0].red / 2 + c[1].red / 2;
    c[0].green = c[0].green / 2 + c[1].green / 2;
    c[0].blue = c[0].blue / 2 + c[1].blue / 2;
    if (XAllocColor(dpy, map, &c[0]))
        v.foreground = c[0].pixel;
    return XtGetGC(on_off, GCForeground, &v);
}

/* At the far left, with the button for the enforcement list beside it. Returns the button. */
static Widget build_switch(void)
{
    XGCValues v;
    XColor green, exact;
    Pixel ground;
    Widget frame = XtVaCreateManagedWidget("frame", xmFrameWidgetClass, bar, XmNshadowType, XmSHADOW_IN,
        XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 2, NULL), inner;

    inner = XtVaCreateManagedWidget("with_picture", xmFormWidgetClass, frame, NULL);
    on_off = XtVaCreateManagedWidget("on_off", xmDrawingAreaWidgetClass, inner, XmNwidth, 26 + LOCK_W,
        XmNheight, LOCK_H, XmNmarginWidth, 0, XmNmarginHeight, 0, XmNresizePolicy, XmRESIZE_NONE,
        XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 4,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 2, NULL);
    XtAddCallback(on_off, XmNexposeCallback, draw_switch, NULL);
    XtAddCallback(on_off, XmNinputCallback, switch_pressed, NULL);
    XtVaGetValues(field[BROWSER], XmNforeground, &v.foreground, XmNbackground, &ground, NULL);
    XtVaSetValues(on_off, XmNbackground, ground, NULL);
    if (XAllocNamedColor(dpy, DefaultColormapOfScreen(XtScreen(top)), "#00b000", &green, &exact)
        && green.pixel != ground)
        v.foreground = green.pixel;
    on_gc = XtGetGC(on_off, GCForeground, &v);
    XtVaGetValues(frame, XmNtopShadowColor, &v.foreground, NULL);
    light_gc = XtGetGC(on_off, GCForeground, &v);
    XtVaGetValues(frame, XmNbottomShadowColor, &v.foreground, NULL);
    dark_gc = XtGetGC(on_off, GCForeground, &v);
    pale_on_gc = pale(on_gc, ground);
    pale_edge_gc = pale(locked_gc, ground);
    pale_dark_gc = pale(dark_gc, ground);
    /* It leaves the keyboard with the browser. */
    add_button = XtVaCreateManagedWidget("add", xmDrawnButtonWidgetClass, bar, XmNwidth, ADD_W + 10,
        XmNpushButtonEnabled, True, XmNshadowType, XmSHADOW_OUT, XmNtraversalOn, False,
        XmNhighlightThickness, 0, XmNrecomputeSize, False,
        XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, frame, XmNleftOffset, 2, NULL);
    XtAddCallback(add_button, XmNexposeCallback, draw_add, NULL);
    XtAddCallback(add_button, XmNactivateCallback, open_add, NULL);
    return add_button;
}

static void build_gauge(Widget inner)
{
    XGCValues v;
    XColor red, exact;
    Pixel ground;
    Widget frame;

    XtVaSetValues(field[MEMORY], XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM, NULL);
    frame = XtVaCreateManagedWidget("frame", xmFrameWidgetClass, inner, XmNshadowType, XmSHADOW_IN,
        XmNshadowThickness, 1, XmNtopAttachment, XmATTACH_FORM, XmNtopOffset, 3,
        XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 3, XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, field[MEMORY], XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 4, NULL);
    gauge = XtVaCreateManagedWidget("gauge", xmDrawingAreaWidgetClass, frame, XmNwidth, 50, XmNheight, 6,
        XmNmarginWidth, 0, XmNmarginHeight, 0, XmNresizePolicy, XmRESIZE_NONE, NULL);
    XtAddCallback(gauge, XmNexposeCallback, draw_gauge, NULL);
    /* The colour of the text, so it shows in every scheme. */
    XtVaGetValues(field[MEMORY], XmNforeground, &v.foreground, XmNbackground, &ground, NULL);
    /* A scheme gives a drawing area the colour of a canvas. */
    XtVaSetValues(gauge, XmNbackground, ground, NULL);
    gauge_gc = XtGetGC(gauge, GCForeground, &v);
    if (XAllocNamedColor(dpy, DefaultColormapOfScreen(XtScreen(top)), "red", &red, &exact)
        && red.pixel != ground)
        v.foreground = red.pixel;
    gauge_high_gc = XtGetGC(gauge, GCForeground, &v);
    show_field(MEMORY, "Memory");
}

static void build(void)
{
    /* Each field is as wide as the widest text it should hold. */
    static const char *const widest[FIELDS] = {
        NULL, NULL, "Memory 100%", "000 updates/s", "000.0 MB/s", "Exact", "0000 x 0000, 00-bit"
    };
    Widget menubar, frame, inner, right = NULL;
    XmString s;
    Dimension width;
    char browser[LINE];
    /* A picture that doesn't fit gets scrollbars. */
    int i, room_w = WidthOfScreen(XtScreen(top)) - 16, room_h = HeightOfScreen(XtScreen(top)) - 112;

    sprintf(browser, RENDERER " @ %.40s", host);        /* fit_bar cuts it better */
    wanted = wants_encryption();
    form = XtVaCreateWidget("form", xmFormWidgetClass, top, NULL);
    menubar = build_menus();

    bar = XtVaCreateManagedWidget("bar", xmFormWidgetClass, form, XmNmarginHeight, 1,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM, NULL);
    for (i = FIELDS - 1; i >= 0; i--) {
        frame = XtVaCreateManagedWidget("frame", xmFrameWidgetClass, bar,
            XmNshadowType, XmSHADOW_IN, XmNtopAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM, XmNrightOffset, 2,
            XmNrightAttachment, right ? XmATTACH_WIDGET : XmATTACH_FORM, NULL);
        if (right)
            XtVaSetValues(frame, XmNrightWidget, right, NULL);
        s = text_of(i == BROWSER ? browser : widest[i] ? widest[i] : " ");
        inner = frame;
        if (i == MEMORY || i == BROWSER)
            inner = XtVaCreateManagedWidget("with_picture", xmFormWidgetClass, frame, NULL);
        field[i] = XtVaCreateManagedWidget("field", xmLabelWidgetClass, inner, XmNlabelString, s,
            XmNalignment, i == STATE ? XmALIGNMENT_BEGINNING : XmALIGNMENT_CENTER, NULL);
        XmStringFree(s);
        /* The scheme beats a resource here, so set the font in code. */
        XtVaSetValues(field[i], XtVaTypedArg, XmNfontList, XmRString,
                      "SGI_DYNAMIC SmallPlainLabelFont", 32, NULL);
        XtVaGetValues(field[i], XmNwidth, &width, NULL);
        XtVaSetValues(field[i], XmNrecomputeSize, False, XmNwidth, width, NULL);
        if (i == STATE)
            XtVaSetValues(frame, XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, build_switch(),
                          XmNleftOffset, 2, NULL);
        else if (i == MEMORY)
            build_gauge(inner);
        else if (i == BROWSER)          /* only fit_bar changes its text */
            build_padlock(inner);
        else
            show_field(i, " ");
        right = frame;
    }

    scroll = XtVaCreateManagedWidget("scroll", xmScrolledWindowWidgetClass, form,
        XmNscrollingPolicy, XmAUTOMATIC, XmNscrollBarDisplayPolicy, XmAS_NEEDED,
        XmNshadowThickness, 0, XmNspacing, 0,
        XmNscrolledWindowMarginWidth, 0, XmNscrolledWindowMarginHeight, 0,
        XmNwidth, picture_w < room_w ? picture_w : room_w,
        XmNheight, picture_h < room_h ? picture_h : room_h,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, menubar,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, bar, NULL);
    area = XtVaCreateManagedWidget("area", xmDrawingAreaWidgetClass, scroll,
        XmNwidth, picture_w, XmNheight, picture_h, XmNmarginWidth, 0, XmNmarginHeight, 0,
        XmNresizePolicy, XmRESIZE_NONE, NULL);
    XtAddEventHandler(scroll, StructureNotifyMask, False, space_changed, NULL);
    XtAddEventHandler(area, SubstructureNotifyMask, False, area_event, NULL);
    XtAddEventHandler(top, EnterWindowMask | FocusChangeMask, False, entered, NULL);
    XtInsertEventHandler(area, KeyPressMask | KeyReleaseMask, False, pass_key, NULL, XtListHead);
    XtManageChild(form);
    read_sites();
    show_enforced();
    if (!wants_bar()) {
        XtVaSetValues(scroll, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XtUnmanageChild(bar);
    }
}

int window_main(int argc, char **argv)
{
    struct passwd *pw;
    char *h = getenv("HOME");
    XEvent event;

    if (!h && (pw = getpwuid(getuid())))
        h = pw->pw_dir;
    if (!h || strlen(h) + strlen(CONFIG) + 2 > sizeof path) {
        fprintf(stderr, "bttf: Cannot find your home folder.\n");
        return 1;
    }
    sprintf(path, "%s/%s", h, CONFIG);

    top = XtVaAppInitialize(&app, "BttfClient", NULL, 0, &argc, argv, fallbacks,
                            XmNdeleteResponse, XmDO_NOTHING, NULL);
    if (argc < 5 || argc > 6 || sscanf(argv[3], "%dx%d", &picture_w, &picture_h) != 2
        || picture_w < 100 || picture_h < 100 || picture_w > 8192 || picture_h > 8192) {
        fprintf(stderr, "bttf: The window got a bad size.\n");
        return 1;
    }
    launcher = argv[1];
    host = argv[2];
    size = argv[3];
    if (argc == 6)
        version = argv[5];
    dpy = XtDisplay(top);
    XSetErrorHandler(ignore);
    XtVaSetValues(top, XmNgeometry, argv[4], NULL);
    set_title("BTTF");
    XmAddWMProtocolCallback(top, XmInternAtom(dpy, "WM_DELETE_WINDOW", False), leave, NULL);
    read_limit();
    build();
    downloads_setup(top, path, downloads_changed);
    XtRealizeWidget(top);
    fit_bar();
    limit_size();
    find_pointer();
    watch_settings(NULL, NULL);
    start();
    for (;;) {
        XtAppNextEvent(app, &event);
        if (viewer != None && event.type == PropertyNotify && event.xproperty.window == viewer) {
            if (event.xproperty.atom == XA_WM_NAME)
                read_title();
            else if (event.xproperty.atom == XmInternAtom(dpy, "_BTTF_SIZE", False))
                read_size();
            else if (event.xproperty.atom == XmInternAtom(dpy, "_BTTF_MEMORY", False))
                read_memory();
            else if (event.xproperty.atom == XmInternAtom(dpy, "_BTTF_ENCRYPTION", False))
                read_encryption();
            else if (event.xproperty.atom == XmInternAtom(dpy, "_BTTF_STATUS", False))
                read_status();
        } else
            XtDispatchEvent(&event);
    }
}

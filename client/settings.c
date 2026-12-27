/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/*
 * The settings window of bttf. bttf-client.c calls settings_main().
 *
 * It edits ~/.bttf/bttf-client.conf, the client's own file, one line at a time,
 * and keeps lines that it does not know. Like SGI's own windows under
 * Desktop > Customize, it saves each change at once, so there is no OK button.
 * The client reads the file when it opens the browser.
 *
 * The key only shows while Show is on. Otherwise MASK stands for a saved key,
 * whatever its length, and a new one shows as stars.
 *
 * The small window of the first start is here too, see first_main().
 *
 * Plain C89 and Motif 1.2, which is what IRIX 5.3 has. To add a setting, give
 * it a name in "names", a factory value, and a row in build().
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
#include <unistd.h>
#include <X11/Intrinsic.h>
#include <X11/Shell.h>
#include <X11/StringDefs.h>
#include <Xm/Xm.h>
#include <Xm/AtomMgr.h>
#include <Xm/DrawingA.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/MwmUtil.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Text.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>
#include "config.h"

#define DOWNLOADS_HERE "~/Downloads"
#define DEFAULT_PORT "5902"
#define LINE 512                /* the client's limit for a line */
#define VALUE 256
#define PATHLEN 1024

/* The lines of the file that this window edits. */
enum { HOST, PORT, KEY, MAX, SIZE, COLOURS, RESTART, VIEWER, NAMED, ENCRYPTION, DOWNLOADS, BROWSER_DATA, KEEP_CACHE, PING, WAIT, DOWNLOAD_FOLDER, SETTINGS };
static const char *const names[SETTINGS] = {
    "Host", "Port", "Key", "MaxSize", "Size", "Colours", "Restart", "Viewer", "NameBTTF",
    "Encryption", "Downloads", "BrowserData", "KeepCache", "HeartbeatPing", "HeartbeatWait",
    "DownloadFolder"
};

static char server[LINE];               /* the line "Server", which the browser window writes: see server_has() */
static char now[SETTINGS][VALUE];       /* what the window shows. "" means no such line */
static char saved[SETTINGS][VALUE];     /* what the file holds */
static char before[SETTINGS][VALUE];    /* as they were when the window opened */
static char path[PATHLEN];
static char home[PATHLEN];

static const char *const sizes[] = {
    "800x600", "1024x768", "1152x864", "1280x960", "1280x1024", "1600x1200", "1920x1080", NULL
};
#define MAX_SIZES 12
#define UNRESTRICTED "none"
#define LAST "last"

extern void monitor_size(Display *d, int *width, int *height);

static XtAppContext app;
static Widget top, address, port, key, key_state, message;
/* The menus for the largest size and for the one that the window opens with. */
struct sizes {
    Widget menu, first, item[MAX_SIZES];
    char value[MAX_SIZES][VALUE];
    int count;
    XtCallbackProc chosen;
};
static struct sizes max_sizes, open_sizes;
static const char *usual = "800x600";   /* both, without a line in the file. See find_usual() */
static int monitor_w, monitor_h;
static Widget desktop_colours, own_colours, delay, jpeg, named, downloads, browser_data, keep_cache, cache_caption;
static Widget show_typed;
static Widget folder, folder_caption, browse;   /* where downloads go */
static Widget downloads_caption, data_caption, ping_caption, wait_caption;
/* The first is the one without a line in the file. */
static const char *const ciphers[][2] = {
    { "ChaCha20", "" }, { "None", "none" }
};
#define CIPHERS 2
static Widget cipher_menu, cipher[CIPHERS];

/* The heartbeat: what the menus show, and the seconds in the file. The usual one has no line there. */
struct times {
    int which;
    const char *label[6], *value[6];
    Widget menu, item[6];
};
static struct times pings = { PING, { "1 Second", "2 Seconds", "5 Seconds", "10 Seconds" }, { "", "2", "5", "10" } };
static struct times waits = { WAIT, { "30 Seconds", "1 Minute", "2 Minutes", "5 Minutes", "10 Minutes" },
                              { "30", "", "120", "300", "600" } };
#define MASK "***-***-***"
static int replacing;                   /* the first letters typed over MASK are on their way */
static char typed[VALUE];               /* the key that is being typed, which its field may show as stars */
static const char *problem = "";        /* what is wrong with a field, if anything */
static int loading;                     /* we are changing a field, not the user */

#define HINT "Changes take effect when you click Apply."
#define TOO_OLD "Your server is too old for what is greyed out. Update it, then open the browser once."
#define TOO_NEW "Your server is too new for what is greyed out. Update this client."
static const char *hint = HINT;         /* the bottom line, when there is nothing else to say */

/* These make it look like SGI's own windows, with the user's colour scheme. */
static String fallbacks[] = {
    "*sgiMode: True",
    "*useSchemes: all",
    "*schemeFileList: SgiSpec",
    "*paletteFileList: BaseColorPalette, FontPalette",
    "*keyboardFocusPolicy: explicit",
    "*title: Browser Settings",
    "*iconName: BTTF",
    "*XmToggleButton.highlightThickness: 1",
    "*dragReceiverProtocolStyle: DRAG_NONE",
    NULL
};

/* ---- the file ---- */

static int blank(int c)
{
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static void trim(char *s)
{
    char *from = s, *end = s + strlen(s);

    while (blank(*from))
        from++;
    while (end > from && blank(end[-1]))
        end--;
    memmove(s, from, end - from);
    s[end - from] = 0;
}

/* Which setting a line holds, or -1. */
static int setting_of(const char *line)
{
    int i, n;

    for (i = 0; i < SETTINGS; i++) {
        n = strlen(names[i]);
        if (!strncmp(line, names[i], n) && line[n] == ':')
            return i;
    }
    return -1;
}

static void load(void)                  /* into "saved" */
{
    char line[LINE], *v;
    struct stat st;
    FILE *f = fopen(path, "r");
    int i, exposed = 0;

    memset(saved, 0, sizeof saved);
    if (!f)
        return;
    /* The client refuses a file that others can read. */
    if (!fstat(fileno(f), &st) && st.st_uid == getuid() && (st.st_mode & 077)
        && !chmod(path, 0600))
        exposed = 1;
    server[0] = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "Server:", 7)) {
            trim(line + 7);
            strncpy(server, line + 7, LINE - 1);
        }
        if ((i = setting_of(line)) < 0)
            continue;
        v = line + strlen(names[i]) + 1;
        trim(v);
        strncpy(saved[i], v, VALUE - 1);
    }
    fclose(f);
    if (exposed && saved[KEY][0])
        hint = "Other users could read the key until now. It's safer to make a new one.";
}

/*
 * Replace one line of the file, or remove it if the value is "". The file is
 * read again each time, so a change made elsewhere meanwhile is kept.
 */
static int write_line(int which, const char *value)
{
    char fresh[PATHLEN + 32], line[LINE];
    FILE *in, *out;
    int fd, done = 0, bad, why;

    /* Another window, or "bttf -setup", may be saving too. */
    sprintf(fresh, "%s.%ld", path, (long)getpid());
    unlink(fresh);
    fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        return 0;
    if (!(out = fdopen(fd, "w"))) {
        close(fd);
        return 0;
    }
    if ((in = fopen(path, "r"))) {
        while (fgets(line, sizeof line, in)) {
            if (setting_of(line) != which) {
                fputs(line, out);
                if (!strchr(line, '\n') && feof(in))
                    putc('\n', out);
            } else if (value[0] && !done++)
                fprintf(out, "%s: %s\n", names[which], value);
        }
        bad = ferror(in);
        fclose(in);
    } else {
        bad = errno != ENOENT;
        fprintf(out, "Spec: %d\n", SPEC);
    }
    if (value[0] && !done)
        fprintf(out, "%s: %s\n", names[which], value);
    /* On the disk before the rename, or a power cut could leave an empty file. */
    bad |= ferror(out) || fflush(out) || fsync(fileno(out)) < 0;
    bad |= fclose(out) != 0;
    if (bad || rename(fresh, path) < 0) {
        why = errno;
        unlink(fresh);
        errno = why;
        return 0;
    }
    return 1;
}

/* ---- small Motif helpers ---- */

static void set_label(Widget w, const char *text)
{
    XmString s = XmStringCreateLtoR((char *)text, XmFONTLIST_DEFAULT_TAG);

    XtVaSetValues(w, XmNlabelString, s, NULL);
    XmStringFree(s);
}

/* Labels are bold unless told otherwise here: the scheme beats a resource. */
static void set_font(Widget w, const char *font)
{
    XtVaSetValues(w, XtVaTypedArg, XmNfontList, XmRString, font, strlen(font) + 1, NULL);
}

static void say(const char *text)
{
    int i;

    for (i = 0; i < SETTINGS && !strcmp(now[i], saved[i]); i++)
        ;
    set_label(message, text[0] ? text : problem[0] ? problem
              : i < SETTINGS ? "Click Apply to save your changes." : hint);
}

static void set_field(Widget w, const char *text)
{
    loading = 1;
    XmTextFieldSetString(w, (char *)text);
    loading = 0;
}

static void dialog(unsigned char type, const char *title, const char *text)
{
    static Widget box;
    XmString s = XmStringCreateLtoR((char *)text, XmFONTLIST_DEFAULT_TAG);

    if (!box) {
        box = XmCreateMessageDialog(top, "dialog", NULL, 0);
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_CANCEL_BUTTON));
        XtUnmanageChild(XmMessageBoxGetChild(box, XmDIALOG_HELP_BUTTON));
    }
    XtVaSetValues(XtParent(box), XmNtitle, title, NULL);
    XtVaSetValues(box, XmNdialogType, type, XmNmessageString, s, NULL);
    XmStringFree(s);
    XtManageChild(box);
}

static void show(void);

/* Change one setting in the window. Apply saves it. */
static void change(int which, const char *value)
{
    if (now[which] != value)
        strcpy(now[which], value);
}

/* Save what differs from the file. Return 0, with a message, if that fails. */
static int save(void)
{
    char text[PATHLEN + 100];
    int i;

    for (i = 0; i < SETTINGS; i++) {
        if (!strcmp(now[i], saved[i]))
            continue;
        if (!write_line(i, now[i])) {
            sprintf(text, "Cannot save the settings in\n%s\n%s", path, strerror(errno));
            dialog(XmDIALOG_ERROR, "Browser Settings", text);
            return 0;
        }
        strcpy(saved[i], now[i]);
    }
    return 1;
}

/* ---- the fields ---- */

static void show_key_state(void)
{
    set_label(key_state, !now[KEY][0] ? "Automatic" : strcmp(now[KEY], saved[KEY]) ? "Not saved" : "Saved");
}

static void allow(void);

/* Forget what was typed. The saved key takes its place, or MASK without Show. */
static void refresh_key(int shown)
{
    memset(typed, 0, sizeof typed);
    if (now[KEY][0])
        strcpy(typed, shown ? now[KEY] : MASK);
    set_field(key, typed);
}

/* The folder for downloads: a whole path, or one below the home folder that starts with ~. */
static void take_folder(void)
{
    char text[VALUE + PATHLEN], typed_one[VALUE], parent[VALUE + PATHLEN], *s;
    struct stat st;
    int n;

    s = XmTextFieldGetString(folder);
    n = strlen(s);
    strncpy(typed_one, s, VALUE - 1);
    typed_one[VALUE - 1] = 0;
    XtFree(s);
    trim(typed_one);
    for (s = typed_one; *s && (unsigned char)*s >= ' ' && *s != 127; s++)
        ;
    if (*s || n >= VALUE) {
        problem = "That downloads folder has a line break in it, or is too long.";
        return;
    }
    if (typed_one[0] == '~' && (!typed_one[1] || typed_one[1] == '/'))
        sprintf(text, "%s%s", home, typed_one + 1);
    else
        strcpy(text, typed_one);
    for (n = strlen(text); n > 1 && text[n - 1] == '/'; )
        text[--n] = 0;
    sprintf(parent, "%s/Downloads", home);
    if (!text[0] || !strcmp(text, parent)) {
        change(DOWNLOAD_FOLDER, "");
        return;
    }
    if (text[0] != '/' || n >= VALUE) {
        problem = "The downloads folder starts with / or ~/, such as " DOWNLOADS_HERE ".";
        return;
    }
    /* The client makes the folder itself, but not the ones above it. */
    if (!strcmp(now[DOWNLOADS], "sgi")) {
        strcpy(parent, text);
        if (stat(text, &st) < 0) {
            s = strrchr(parent, '/');
            s[s == parent] = 0;
            if (stat(parent, &st) < 0)
                st.st_mode = 0;
        }
        if (!S_ISDIR(st.st_mode) || access(parent, W_OK | X_OK)) {
            problem = "You can't save files in that downloads folder.";
            return;
        }
    }
    change(DOWNLOAD_FOLDER, text);
}

/* Take over what was typed into the fields. Return 0 if one is wrong. */
static int take_fields(void)
{
    char text[VALUE], *s;
    int i, digits;

    problem = "";

    s = XmTextFieldGetString(address);
    strncpy(text, s, VALUE - 1);
    text[VALUE - 1] = 0;
    XtFree(s);
    trim(text);
    for (i = 0; text[i]; i++)
        if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_", text[i]))
            break;
    if (text[i] || text[0] == '-' || i > 250)
        problem = "The address is a machine's name or number, such as 192.0.2.10.";
    else if (text[0])
        change(HOST, text);
    else if (now[HOST][0])
        problem = "The address is empty.";

    s = XmTextFieldGetString(port);
    strncpy(text, s, VALUE - 1);
    text[VALUE - 1] = 0;
    XtFree(s);
    trim(text);
    digits = strspn(text, "0123456789");
    if (!digits || text[digits] || digits > 5 || atoi(text) < 2 || atoi(text) > 65535)
        problem = "The port is a number from 2 to 65535, usually " DEFAULT_PORT ".";
    else if (strcmp(text, now[PORT][0] ? now[PORT] : DEFAULT_PORT))
        change(PORT, text);

    strcpy(text, typed);
    trim(text);
    /* A line break would add lines of its own to the file, behind the stars. */
    for (i = 0; text[i] >= ' ' && text[i] <= '~'; i++)
        ;
    if (text[i])
        problem = "That key has a line break or an odd character.";
    else if (!strcmp(text, MASK) || !strcmp(text, now[KEY]))
        refresh_key(XmToggleButtonGetState(show_typed));
    else if (strchr(text, '*'))         /* most likely some of MASK, by mistake */
        problem = "A key can't have a * in it.";
    else {
        change(KEY, text);
        refresh_key(XmToggleButtonGetState(show_typed));
        hint = HINT;
        show_key_state();
    }
    memset(text, 0, sizeof text);
    take_folder();
    allow();                            /* the address may be another server's */
    say("");
    return !problem[0];
}

static void field_done(Widget w, XtPointer data, XtPointer call)
{
    take_fields();
}

/* Put what is typed so far in the field, as stars unless Show is on. */
static void redraw_key(XtPointer data, XtIntervalId *id)
{
    char text[VALUE];

    replacing = 0;
    strcpy(text, typed);
    if (!XmToggleButtonGetState(show_typed))
        memset(text, '*', strlen(text));
    set_field(key, text);
    XmTextFieldSetInsertionPosition(key, strlen(text));
    memset(text, 0, sizeof text);
}

/* Keep the key in "typed" and let the field show stars, unless Show is on. */
static void hide_key(Widget w, XtPointer data, XtPointer call)
{
    XmTextVerifyCallbackStruct *v = (XmTextVerifyCallbackStruct *)call;
    int length = strlen(typed), added, i;

    if (loading || v->reason != XmCR_MODIFYING_TEXT_VALUE)
        return;
    added = v->text && v->text->ptr ? v->text->length : 0;
    /* A change to MASK replaces all of it. The field can't be set from in here. */
    if (replacing || (now[KEY][0] && !strcmp(typed, MASK))) {
        v->doit = False;
        if (!replacing) {
            typed[0] = 0;
            replacing = 1;
            XtAppAddTimeOut(XtWidgetToApplicationContext(w), 0, redraw_key, NULL);
        }
        length = strlen(typed);
        if (length + added < VALUE) {
            memcpy(typed + length, v->text ? v->text->ptr : "", added);
            typed[length + added] = 0;
        }
        return;
    }
    if (v->startPos < 0 || v->endPos > length || v->startPos > v->endPos
        || length - (v->endPos - v->startPos) + added >= VALUE) {
        v->doit = False;
        return;
    }
    memmove(typed + v->startPos + added, typed + v->endPos, length - v->endPos + 1);
    for (i = 0; i < added; i++) {
        typed[v->startPos + i] = v->text->ptr[i];
        if (!XmToggleButtonGetState(show_typed))
            v->text->ptr[i] = '*';
    }
}

/* Show the saved key, or what is typed so far. Or hide it again. */
static void show_chosen(Widget w, XtPointer data, XtPointer call)
{
    char text[VALUE];
    XmTextPosition at = XmTextFieldGetInsertionPosition(key);

    if (!typed[0] || !strcmp(typed, MASK) || !strcmp(typed, now[KEY])) {
        refresh_key(((XmToggleButtonCallbackStruct *)call)->set);
        return;
    }
    strcpy(text, typed);
    if (!((XmToggleButtonCallbackStruct *)call)->set)
        memset(text, '*', strlen(text));
    set_field(key, text);
    XmTextFieldSetInsertionPosition(key, at);
    memset(text, 0, sizeof text);
}

/* ---- the choices ---- */

static void show(void);

/* Whether a window of this size is larger than the largest one allowed. */
static int too_large(const char *value)
{
    int w, h, most_w, most_h;

    return strcmp(now[MAX], UNRESTRICTED) && sscanf(value, "%dx%d", &w, &h) == 2
        && sscanf(now[MAX][0] ? now[MAX] : usual, "%dx%d", &most_w, &most_h) == 2
        && (w > most_w || h > most_h);
}

/* The largest size that fits is the largest one allowed. */
static void shrink(void)
{
    if (too_large(now[SIZE][0] ? now[SIZE] : usual))
        change(SIZE, now[MAX][0] ? now[MAX] : usual);
}

static void max_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(MAX, (char *)data);
    shrink();
    show();
}

static void size_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(SIZE, (char *)data);
    shrink();
    show();
}

static void colours_chosen(Widget w, XtPointer data, XtPointer call)
{
    if (((XmToggleButtonCallbackStruct *)call)->set)
        change(COLOURS, w == own_colours ? "no" : "");
    say("");
}

static void delay_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(RESTART, ((XmToggleButtonCallbackStruct *)call)->set ? "no" : "");
    say("");
}

static void jpeg_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(VIEWER, ((XmToggleButtonCallbackStruct *)call)->set ? "" : "-exact");
    say("");
}

static void named_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(NAMED, ((XmToggleButtonCallbackStruct *)call)->set ? "" : "no");
    say("");
}

/* What Apply will do with a setting that needs a restart of the browser. */
static void say_when(const char *first)
{
    char text[200];

    sprintf(text, "%s%s", first, strcmp(now[RESTART], "no") ? "Apply restarts an open browser."
                                                            : "It counts from the browser's next start.");
    say(text);
}

/*
 * Whether the server can do something the way we do it, version "ours" of it, by what it said when the browser was last
 * opened there: "Server: HOST PORT VERSION FEATURE=1,2 ...". Returns 1 if so, 0 if the server is too old for it and -1 if it
 * is too new. For another server, or before the first time, we can't know and say 1.
 */
static int server_has(const char *feature, int ours)
{
    char text[LINE], *word;
    int n = strlen(feature), newer = 0, v;

    strcpy(text, server);
    if (!(word = strtok(text, " ")) || strcmp(word, now[HOST])
        || !(word = strtok(NULL, " ")) || atoi(word) != atoi(now[PORT][0] ? now[PORT] : DEFAULT_PORT)
        || !strtok(NULL, " "))
        return 1;
    while ((word = strtok(NULL, " ")))
        if (!strncmp(word, feature, n) && word[n] == '=')
            for (word += n; word; word = strchr(word + 1, ',')) {
                if ((v = atoi(word + 1)) == ours)
                    return 1;
                newer |= v > ours;
            }
    return newer ? -1 : 0;
}

/* Grey out what makes no difference, or what the server can't do. What is on can still be turned off. */
static void allow(void)
{
    int has_files = server_has("files", 1), has_beat = server_has("heartbeat", 1);
    int files = has_files > 0, beat = has_beat > 0;
    int down = !strcmp(now[DOWNLOADS], "sgi"), data = !strcmp(now[BROWSER_DATA], "sgi");

    XtSetSensitive(downloads, files || down);
    XtSetSensitive(downloads_caption, files || down);
    XtSetSensitive(folder, files && down);
    XtSetSensitive(folder_caption, files && down);
    XtSetSensitive(browse, files && down);
    XtSetSensitive(browser_data, files || data);
    XtSetSensitive(data_caption, files || data);
    XtSetSensitive(keep_cache, files && data);
    XtSetSensitive(cache_caption, files && data);
    XtSetSensitive(pings.menu, beat);
    XtSetSensitive(ping_caption, beat);
    XtSetSensitive(waits.menu, beat);
    XtSetSensitive(wait_caption, beat);
    if (!strcmp(hint, HINT) || !strcmp(hint, TOO_OLD) || !strcmp(hint, TOO_NEW))
        hint = files && beat ? HINT : has_files < 0 || has_beat < 0 ? TOO_NEW : TOO_OLD;
}

/* A click on a folder in the list also selects it for OK. Motif only does that for a double click. */
static void folder_clicked(Widget w, XtPointer box, XtPointer call)
{
    char *s = NULL, *end;

    if (!XmStringGetLtoR(((XmListCallbackStruct *)call)->item, XmFONTLIST_DEFAULT_TAG, &s) || !s)
        return;
    end = strrchr(s, '/');
    if (end && !strcmp(end, "/.."))
        while (end > s && *--end != '/')
            ;
    if (end && (!strcmp(end, "/.") || strchr(end + 1, '/')))
        end[1] = 0;                     /* this folder itself, or the one above */
    XmTextFieldSetString(XmFileSelectionBoxGetChild((Widget)box, XmDIALOG_TEXT), s);
    XtFree(s);
}

/* A folder was chosen in the list of folders. */
static void folder_chosen(Widget w, XtPointer data, XtPointer call)
{
    char *s = NULL;

    XtUnmanageChild(w);
    if (!XmStringGetLtoR(((XmFileSelectionBoxCallbackStruct *)call)->value, XmFONTLIST_DEFAULT_TAG, &s) || !s)
        return;
    set_field(folder, s);
    XtFree(s);
    take_fields();
}

static void folder_left(Widget w, XtPointer data, XtPointer call)
{
    XtUnmanageChild(w);
}

static void choose_folder(Widget w, XtPointer data, XtPointer call)
{
    static Widget box;
    char start[VALUE + PATHLEN];
    struct stat st;
    XmString s;
    Arg args[1];

    if (!box) {
        XtSetArg(args[0], XmNfileTypeMask, XmFILE_DIRECTORY);
        box = XmCreateFileSelectionDialog(top, "folders", args, 1);
        XtVaSetValues(XtParent(box), XmNtitle, "Downloads Folder", NULL);
        XtUnmanageChild(XmFileSelectionBoxGetChild(box, XmDIALOG_HELP_BUTTON));
        /* The other list has the same folders again. */
        XtUnmanageChild(XtParent(XmFileSelectionBoxGetChild(box, XmDIALOG_LIST)));
        XtUnmanageChild(XmFileSelectionBoxGetChild(box, XmDIALOG_LIST_LABEL));
        XtAddCallback(XmFileSelectionBoxGetChild(box, XmDIALOG_DIR_LIST), XmNbrowseSelectionCallback, folder_clicked, box);
        XtAddCallback(box, XmNokCallback, folder_chosen, NULL);
        XtAddCallback(box, XmNcancelCallback, folder_left, NULL);
    }
    strcpy(start, now[DOWNLOAD_FOLDER]);
    if (!start[0] || stat(start, &st) < 0 || !S_ISDIR(st.st_mode))
        strcpy(start, home);
    strcat(start, "/");
    s = XmStringCreateSimple(start);
    XtVaSetValues(box, XmNdirectory, s, NULL);
    XmStringFree(s);
    XtManageChild(box);
}

static void downloads_chosen(Widget w, XtPointer data, XtPointer call)
{
    int on = ((XmToggleButtonCallbackStruct *)call)->set;

    char usual_one[PATHLEN + 20];

    change(DOWNLOADS, on ? "sgi" : "");
    allow();
    /* Most users don't have it yet. take_folder() and the client say what is wrong if this fails. */
    if (on && !now[DOWNLOAD_FOLDER][0]) {
        sprintf(usual_one, "%s/Downloads", home);
        mkdir(usual_one, 0777);
    }
    say_when("");
}

static void data_chosen(Widget w, XtPointer data, XtPointer call)
{
    int on = ((XmToggleButtonCallbackStruct *)call)->set;

    change(BROWSER_DATA, on ? "sgi" : "");
    allow();
    say_when(on ? "Websites will ask you to log in again. " : "The logins on the server come back. ");
}

static void cache_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(KEEP_CACHE, ((XmToggleButtonCallbackStruct *)call)->set ? "" : "no");
    say("");
}

static void cipher_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(ENCRYPTION, (char *)data);
    say("");
}

static void ping_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(PING, (char *)data);
    say("");
}

static void wait_chosen(Widget w, XtPointer data, XtPointer call)
{
    change(WAIT, (char *)data);
    say("");
}

/* A value from elsewhere that isn't in the menu stays in the file, and the menu shows the usual one. */
static void show_times(struct times *of)
{
    int i, at = 0;

    for (i = 0; i < 6 && of->value[i]; i++)
        if (!of->value[i][0] || !strcmp(of->value[i], now[of->which])) {
            at = i;
            if (of->value[i][0] || !now[of->which][0])
                break;
        }
    XtVaSetValues(of->menu, XmNmenuHistory, of->item[at], NULL);
}

static void add_size(struct sizes *of, const char *value)
{
    char label[VALUE + 8], *x;
    XmString s;
    Widget menu;
    int i = of->count;

    if (i == MAX_SIZES)
        return;
    strcpy(of->value[i], value);
    strcpy(label, value);
    if ((x = strchr(label, 'x')))
        sprintf(x, " x %s", strchr(value, 'x') + 1);
    s = XmStringCreateSimple(label);
    XtVaGetValues(of->menu, XmNsubMenuId, &menu, NULL);
    of->item[i] = XtVaCreateManagedWidget("size", xmPushButtonWidgetClass, menu,
                                          XmNlabelString, s, NULL);
    XmStringFree(s);
    XtAddCallback(of->item[i], XmNactivateCallback, of->chosen, of->value[i]);
    of->count++;
}

static void show_size(struct sizes *of, const char *value, const char *first)
{
    Widget item = of->first;
    int i;

    if (strcmp(value, first)) {
        for (i = 0; i < of->count && strcmp(of->value[i], value); i++)
            ;
        if (i == of->count)
            add_size(of, value);        /* one typed into the file by hand */
        if (i < of->count)
            item = of->item[i];
    }
    XtVaSetValues(of->menu, XmNmenuHistory, item, NULL);
}

/* Make the window show what is in "now". */
static void show(void)
{
    int i, own = !strcmp(now[COLOURS], "no");

    set_field(address, now[HOST]);
    set_field(port, now[PORT][0] ? now[PORT] : DEFAULT_PORT);
    refresh_key(XmToggleButtonGetState(show_typed));
    show_key_state();
    show_size(&max_sizes, now[MAX][0] ? now[MAX] : usual, UNRESTRICTED);
    show_size(&open_sizes, now[SIZE][0] ? now[SIZE] : usual, LAST);
    for (i = 0; i < open_sizes.count; i++)
        XtSetSensitive(open_sizes.item[i], !too_large(open_sizes.value[i]));
    XmToggleButtonSetState(desktop_colours, !own, False);
    XmToggleButtonSetState(own_colours, own, False);
    XmToggleButtonSetState(delay, !strcmp(now[RESTART], "no"), False);
    XmToggleButtonSetState(jpeg, strcmp(now[VIEWER], "-exact") != 0, False);
    XmToggleButtonSetState(named, strcmp(now[NAMED], "no") != 0, False);
    XmToggleButtonSetState(downloads, !strcmp(now[DOWNLOADS], "sgi"), False);
    XmToggleButtonSetState(browser_data, !strcmp(now[BROWSER_DATA], "sgi"), False);
    XmToggleButtonSetState(keep_cache, strcmp(now[KEEP_CACHE], "no") != 0, False);
    set_field(folder, now[DOWNLOAD_FOLDER][0] ? now[DOWNLOAD_FOLDER] : DOWNLOADS_HERE);
    allow();
    for (i = CIPHERS - 1; i > 0 && strcmp(ciphers[i][1], now[ENCRYPTION]); i--)
        ;
    XtVaSetValues(cipher_menu, XmNmenuHistory, cipher[i], NULL);
    show_times(&pings);
    show_times(&waits);
    problem = "";
    say("");
}

/* ---- Apply, Cancel, Reset and Help ---- */

static void apply(Widget w, XtPointer data, XtPointer call)
{
    int restart;

    if (!take_fields())
        return;
    restart = strcmp(now[DOWNLOADS], saved[DOWNLOADS]) || strcmp(now[BROWSER_DATA], saved[BROWSER_DATA])
              || (now[DOWNLOADS][0] && strcmp(now[DOWNLOAD_FOLDER], saved[DOWNLOAD_FOLDER]));
    if (!save())
        return;
    show();
    if (restart && strcmp(now[RESTART], "no"))
        say("Saved. An open browser restarts now, and its tabs come back.");
    else
        say("Saved. Max Window Size and Display Encryption apply now, the rest when you reopen the browser.");
}

/* What wasn't applied is forgotten. */
static void close_window(Widget w, XtPointer data, XtPointer call)
{
    exit(0);
}

static Widget factory;

static void reset_now(Widget w, XtPointer data, XtPointer call)
{
    int i, to_factory = XmToggleButtonGetState(factory);

    /* The file may have changed since: compare with what it holds now. */
    load();
    for (i = 0; i < SETTINGS; i++) {
        if (!to_factory)
            change(i, before[i]);
        else
            change(i, i == HOST || i == PORT || i == KEY ? saved[i] : "");
    }
    show();
}

static Widget choice(Widget parent, const char *text)
{
    XmString s = XmStringCreateSimple((char *)text);
    Widget w = XtVaCreateManagedWidget("choice", xmToggleButtonWidgetClass, parent,
                                       XmNlabelString, s, XmNindicatorType, XmONE_OF_MANY, NULL);
    XmStringFree(s);
    return w;
}

static void ask_reset(Widget w, XtPointer data, XtPointer call)
{
    static Widget box, previous;
    Widget radio;
    XmString text, ok, cancel;
    Arg args[3];

    if (!box) {
        text = XmStringCreateSimple("Reset Browser Settings To:");
        ok = XmStringCreateSimple("OK");
        cancel = XmStringCreateSimple("Cancel");
        /* Motif makes these three only if they are here from the start. */
        XtSetArg(args[0], XmNmessageString, text);
        XtSetArg(args[1], XmNokLabelString, ok);
        XtSetArg(args[2], XmNcancelLabelString, cancel);
        box = XmCreateTemplateDialog(top, "reset", args, 3);
        XmStringFree(text);
        XmStringFree(ok);
        XmStringFree(cancel);
        XtVaSetValues(XtParent(box), XmNtitle, "Reset Browser Settings", NULL);
        radio = XmCreateRadioBox(box, "radio", NULL, 0);
        previous = choice(radio, "Previous Settings");
        factory = choice(radio, "Factory Settings (keeps the address and key)");
        XtManageChild(radio);
        XtAddCallback(box, XmNokCallback, reset_now, NULL);
    }
    XmToggleButtonSetState(previous, True, True);
    XtManageChild(box);
}

static void show_help(Widget w, XtPointer data, XtPointer call)
{
    dialog(XmDIALOG_INFORMATION, "Browser Settings Help",
        "These settings are for the browser that runs on another machine.\n"
        "Apply saves your changes. Max Window Size and Display Encryption take effect\n"
        "right away, and the rest the next time you open the browser. Cancel forgets\n"
        "what you haven't applied.\n"
        "\n"
        "Address and Port: where the server runs.\n"
        "\n"
        "Key: leave it empty for a new server, which gives its key to the first computer that\n"
        "asks, for some minutes after its start. Or type the key that the server shows. It is\n"
        "saved where only you can read it. Show lets you see it.\n"
        "\n"
        "Display Encryption: how the picture crosses your network, from the server to here.\n"
        "It has nothing to do with a website's own https. What you type is always encrypted.\n"
        "None is faster on slow machines, but others on your network could see your pages.\n"
        "The padlock in the status bar is red and open then.\n"
        "\n"
        "Connection Heartbeat Interval: how often this SGI and the server ask each other\n"
        "whether they are still there. If the server doesn't answer, the window says so,\n"
        "and connects again by itself.\n"
        "\n"
        "Heartbeat Timeout: the server keeps your pages open this long after it last heard\n"
        "from this SGI. Then it closes the browser, and brings your tabs back the next time.\n"
        "\n"
        "Max Window Size: how large the window can become. The page follows when you\n"
        "resize the window. Larger pages need more memory and send more over the network.\n"
        "\n"
        "Default Window Size: how large the window opens. Last is the size it had when\n"
        "you closed it. It is never larger than Max Window Size.\n"
        "\n"
        "Theming: Same as Desktop sends your colour scheme and menu font.\n"
        "\n"
        "Use JPEG for Moving Pictures: makes video and animation much faster. Text and\n"
        "still pictures are always exact.\n"
        "\n"
        "Enable +BTTF User-Agent: adds BTTF and its version to the browser's name that\n"
        "every website sees. Turn it off to look like any other Chromium, or if a website\n"
        "refuses the browser.\n"
        "\n"
        "Delay Browser Restart for Changes? A new font, new scrollbar colours, the name\n"
        "for websites, and where downloads and browser data go need a restart of the\n"
        "browser. Unless you check this, it restarts by itself: for downloads and data at\n"
        "once, after any download has finished, and for the others the next time you open\n"
        "it. Your tabs come back, but text typed into a page may be lost.\n"
        "\n"
        "The Files settings are experimental.\n"
        "\n"
        "Enable Downloads Folder on SGI: saves downloads on this SGI,\n"
        "in the Downloads Folder. Unless you choose another one, that is Downloads in your\n"
        "home folder, and checking this makes it. They arrive while the browser downloads\n"
        "them. Without it they stay on the server's machine.\n"
        "\n"
        "Keep Browser Data on This SGI: cookies, logins, bookmarks, history\n"
        "and open tabs stay in the folder .bttf in your home folder, not on the server. It\n"
        "starts empty. The browser closes when this SGI disappears from the network, and\n"
        "brings your tabs back the next time.\n"
        "\n"
        "Keep Cache on Server Between Sessions: copies of pictures and other\n"
        "parts of websites stay on the server, so that pages load faster the next time.");
}

/* ---- the window ---- */

/* The line at the bottom explains whatever the mouse is on. */
static void explain(Widget w, XtPointer text, XEvent *event, Boolean *more)
{
    say(event->type == EnterNotify ? (char *)text : "");
}

static void help_for(Widget w, const char *text)
{
    XtAddEventHandler(w, EnterWindowMask | LeaveWindowMask, False, explain, (XtPointer)text);
}

static unsigned long colour(Display *d, const char *name, int light)
{
    XColor c, exact;

    /* A full 8-bit colour map has no room: use black or white. */
    if (XAllocNamedColor(d, DefaultColormap(d, DefaultScreen(d)), (char *)name, &c, &exact))
        return c.pixel;
    return light ? WhitePixel(d, DefaultScreen(d)) : BlackPixel(d, DefaultScreen(d));
}

/* Our own small picture: a browser window with a slider in front of it. */
static void draw_icon(Widget w, XtPointer data, XtPointer call)
{
    static XPoint shadow[] = { {14, 42}, {38, 30}, {47, 35}, {23, 47} };
    static XPoint page[] = { {7, 15}, {33, 2}, {33, 28}, {7, 41} };
    static XPoint bar[] = { {7, 15}, {33, 2}, {33, 8}, {7, 21} };
    static XPoint side[] = { {33, 2}, {37, 4}, {37, 30}, {33, 28} };
    static XPoint foot[] = { {7, 41}, {33, 28}, {37, 30}, {11, 43} };
    static XPoint knob[] = { {25, 31}, {31, 28}, {31, 37}, {25, 40} };
    static GC gc;
    static unsigned long dark, white, grey, blue, red;
    Display *d = XtDisplay(w);
    Window win = XtWindow(w);

    if (!gc) {
        gc = XCreateGC(d, win, 0, NULL);
        dark = colour(d, "gray25", 0);
        white = colour(d, "white", 1);
        grey = colour(d, "gray70", 1);
        blue = colour(d, "royal blue", 0);
        red = colour(d, "firebrick", 0);
    }
#define FILL(p, c) (XSetForeground(d, gc, c), \
                    XFillPolygon(d, win, gc, p, XtNumber(p), Convex, CoordModeOrigin))
    FILL(shadow, dark);
    FILL(foot, dark);
    FILL(side, grey);
    FILL(page, white);
    FILL(bar, blue);
    XSetForeground(d, gc, grey);
    XDrawLine(d, win, gc, 11, 24, 29, 15);
    XDrawLine(d, win, gc, 11, 29, 29, 20);
    XDrawLine(d, win, gc, 11, 34, 22, 28);
    XSetForeground(d, gc, dark);
    XDrawLine(d, win, gc, 16, 41, 44, 27);
    XDrawLine(d, win, gc, 16, 42, 44, 28);
    FILL(knob, red);
    XSetForeground(d, gc, BlackPixel(d, DefaultScreen(d)));
    XDrawLines(d, win, gc, page, XtNumber(page), CoordModeOrigin);
    XDrawLine(d, win, gc, 7, 41, 7, 15);
    XDrawLines(d, win, gc, knob, XtNumber(knob), CoordModeOrigin);
    XDrawLine(d, win, gc, 25, 40, 25, 31);
}

#define ROWS 16
static Widget captions[ROWS];
static int rows;

/* One row: a bold caption, and room for the control after it. */
static Widget row(Widget column, const char *text)
{
    Widget form = XtVaCreateManagedWidget("row", xmFormWidgetClass, column, NULL);
    XmString s = XmStringCreateSimple((char *)text);

    captions[rows] = XtVaCreateManagedWidget("caption", xmLabelWidgetClass, form,
        XmNlabelString, s, XmNalignment, XmALIGNMENT_END,
        XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM, NULL);
    XmStringFree(s);
    rows++;
    return form;
}

/* The captions of some rows get the same width. */
static void line_up(int from, int to)
{
    Dimension width, widest = 0;
    int i;

    for (i = from; i < to; i++) {
        XtVaGetValues(captions[i], XmNwidth, &width, NULL);
        if (width > widest)
            widest = width;
    }
    for (i = from; i < to; i++)
        XtVaSetValues(captions[i], XmNrecomputeSize, False, XmNwidth, widest, NULL);
}

/* One half of the window: groups below each other. */
static Widget side(Widget form, Widget above, Widget left)
{
    Widget w = XtVaCreateManagedWidget("side", xmRowColumnWidgetClass, form,
        XmNspacing, 10, XmNmarginWidth, 0, XmNmarginHeight, 0,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, above, XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 12, NULL);

    if (left)
        XtVaSetValues(w, XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, left, XmNleftOffset, 12,
                      XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 12, NULL);
    return w;
}

/* A titled frame, and the column in it for the rows. */
static Widget group(Widget side, const char *title)
{
    Widget frame = XtVaCreateManagedWidget("group", xmFrameWidgetClass, side,
                                           XmNshadowType, XmSHADOW_ETCHED_IN, NULL);
    XmString s = XmStringCreateSimple((char *)title);

    XtVaCreateManagedWidget("title", xmLabelWidgetClass, frame, XmNlabelString, s,
                            XmNchildType, XmFRAME_TITLE_CHILD, NULL);
    XmStringFree(s);
    return XtVaCreateManagedWidget("column", xmRowColumnWidgetClass, frame,
                                   XmNspacing, 6, XmNmarginWidth, 10, XmNmarginHeight, 8, NULL);
}

static void after(Widget w, Widget left)
{
    XtVaSetValues(w, XmNleftAttachment, XmATTACH_WIDGET, XmNleftWidget, left, XmNleftOffset, 10,
                  XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
}

static Widget field(Widget form, int columns, int most)
{
    Widget w = XtVaCreateManagedWidget("field", xmTextFieldWidgetClass, form,
                                       XmNcolumns, columns, XmNmaxLength, most, NULL);
    after(w, captions[rows - 1]);
    XtAddCallback(w, XmNactivateCallback, field_done, NULL);
    XtAddCallback(w, XmNlosingFocusCallback, field_done, NULL);
    return w;
}

static Widget button(Widget parent, const char *text, XtCallbackProc run, const char *help)
{
    XmString s = XmStringCreateSimple((char *)text);
    Widget w = XtVaCreateManagedWidget("button", xmPushButtonWidgetClass, parent,
                                       XmNlabelString, s, NULL);
    XmStringFree(s);
    XtAddCallback(w, XmNactivateCallback, run, NULL);
    help_for(w, help);
    return w;
}

/* 1280x960, or the largest size that fits on a smaller screen. */
static void find_usual(void)
{
    int i, w, h;

    monitor_size(XtDisplay(top), &monitor_w, &monitor_h);
    for (i = 0; sizes[i]; i++)
        if (sscanf(sizes[i], "%dx%d", &w, &h) == 2 && w <= monitor_w && h <= monitor_h
            && w <= 1280 && h <= 960)
            usual = sizes[i];
}

/* A menu of sizes, with another choice before them. */
static void make_sizes(struct sizes *of, Widget parent, const char *first, char *value,
                       XtCallbackProc chosen, const char *help)
{
    Widget menu = XmCreatePulldownMenu(parent, "sizes", NULL, 0);
    XmString s = XmStringCreateSimple((char *)first);
    Arg args[3];
    int i, w, h;

    of->chosen = chosen;
    of->first = XtVaCreateManagedWidget("size", xmPushButtonWidgetClass, menu, XmNlabelString, s, NULL);
    XmStringFree(s);
    XtAddCallback(of->first, XmNactivateCallback, chosen, value);
    XtSetArg(args[0], XmNsubMenuId, menu);
    XtSetArg(args[1], XmNmarginWidth, 0);
    XtSetArg(args[2], XmNmarginHeight, 0);
    of->menu = XmCreateOptionMenu(parent, "size_menu", args, 3);
    XtUnmanageChild(XmOptionLabelGadget(of->menu));
    after(of->menu, captions[rows - 1]);
    XtManageChild(of->menu);
    for (i = 0; sizes[i]; i++)
        if (sscanf(sizes[i], "%dx%d", &w, &h) == 2 && w <= monitor_w && h <= monitor_h)
            add_size(of, sizes[i]);
    help_for(of->menu, help);
}

static void make_ciphers(Widget parent)
{
    Widget menu = XmCreatePulldownMenu(parent, "ciphers", NULL, 0);
    XmString s;
    Arg args[3];
    int i;

    for (i = 0; i < CIPHERS; i++) {
        s = XmStringCreateSimple((char *)ciphers[i][0]);
        cipher[i] = XtVaCreateManagedWidget("cipher", xmPushButtonWidgetClass, menu, XmNlabelString, s, NULL);
        XmStringFree(s);
        XtAddCallback(cipher[i], XmNactivateCallback, cipher_chosen, (XtPointer)ciphers[i][1]);
    }
    XtSetArg(args[0], XmNsubMenuId, menu);
    XtSetArg(args[1], XmNmarginWidth, 0);
    XtSetArg(args[2], XmNmarginHeight, 0);
    cipher_menu = XmCreateOptionMenu(parent, "cipher_menu", args, 3);
    XtUnmanageChild(XmOptionLabelGadget(cipher_menu));
    after(cipher_menu, captions[rows - 1]);
    XtManageChild(cipher_menu);
    help_for(cipher_menu, "How the picture crosses your network. What you type is always encrypted.");
}

static void make_times(struct times *of, Widget parent, XtCallbackProc chosen, const char *help)
{
    Widget menu = XmCreatePulldownMenu(parent, "times", NULL, 0);
    Arg args[3];
    XmString s;
    int i;

    for (i = 0; i < 6 && of->label[i]; i++) {
        s = XmStringCreateSimple((char *)of->label[i]);
        of->item[i] = XtVaCreateManagedWidget("time", xmPushButtonWidgetClass, menu, XmNlabelString, s, NULL);
        XmStringFree(s);
        XtAddCallback(of->item[i], XmNactivateCallback, chosen, (XtPointer)of->value[i]);
    }
    XtSetArg(args[0], XmNsubMenuId, menu);
    XtSetArg(args[1], XmNmarginWidth, 0);
    XtSetArg(args[2], XmNmarginHeight, 0);
    of->menu = XmCreateOptionMenu(parent, "times_menu", args, 3);
    XtUnmanageChild(XmOptionLabelGadget(of->menu));
    after(of->menu, captions[rows - 1]);
    XtManageChild(of->menu);
    help_for(of->menu, help);
}

static void build(void)
{
    Widget form, head, icon, left, right, column, r, radio, buttons;
    XmString s;
    Arg args[4];
    int n, first_right;

    form = XtVaCreateWidget("form", xmFormWidgetClass, top, NULL);

    head = XtVaCreateManagedWidget("head", xmFormWidgetClass, form,
        XmNtopAttachment, XmATTACH_FORM, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 8, NULL);
    icon = XtVaCreateManagedWidget("icon", xmDrawingAreaWidgetClass, head,
        XmNwidth, 50, XmNheight, 50, XmNborderWidth, 1, XmNtraversalOn, False,
        XmNbackground, colour(XtDisplay(top), "steel blue", 1),
        XmNleftAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(icon, XmNexposeCallback, draw_icon, NULL);
    s = XmStringCreateSimple("Browser Settings");
    after(XtVaCreateManagedWidget("heading", xmLabelWidgetClass, head, XmNlabelString, s, NULL), icon);
    XmStringFree(s);

    find_usual();
    left = side(form, head, NULL);
    right = side(form, head, left);

    column = group(left, "Connection");
    r = row(column, "Address:");
    address = field(r, 24, 250);
    help_for(address, "The machine that runs the browser: its name or number.");

    r = row(column, "Port:");
    port = field(r, 6, 5);
    help_for(port, "The server's settings port, usually " DEFAULT_PORT ".");

    r = row(column, "Key:");
    key = field(r, 24, VALUE - 1);
    XtAddCallback(key, XmNmodifyVerifyCallback, hide_key, NULL);
    help_for(key, "Leave it empty for a new server, which gives its key by itself.");
    key_state = XtVaCreateManagedWidget("key_state", xmLabelWidgetClass, r, NULL);
    set_font(key_state, "SGI_DYNAMIC PlainLabelFont");
    s = XmStringCreateSimple("Show");
    /* Without a place in the Tab order: leaving the field saves the key and empties it. */
    show_typed = XtVaCreateManagedWidget("show_typed", xmToggleButtonWidgetClass, r,
                                         XmNlabelString, s, XmNindicatorType, XmN_OF_MANY,
                                         XmNtraversalOn, False, NULL);
    XmStringFree(s);
    after(show_typed, key);
    XtAddCallback(show_typed, XmNvalueChangedCallback, show_chosen, NULL);
    help_for(show_typed, "Show the saved key, or the one that you are typing.");
    after(key_state, show_typed);

    r = row(column, "Display Encryption:");
    make_ciphers(r);

    r = row(column, "Connection Heartbeat Interval:");
    ping_caption = captions[rows - 1];
    make_times(&pings, r, ping_chosen, "How often this SGI and the server make sure that the other is there.");

    r = row(column, "Heartbeat Timeout:");
    wait_caption = captions[rows - 1];
    make_times(&waits, r, wait_chosen, "How long the server waits for this SGI before it closes the browser.");

    column = group(left, "Display");
    r = row(column, "Max Window Size:");
    make_sizes(&max_sizes, r, "Unrestricted", UNRESTRICTED, max_chosen,
               "How large the browser's window can become.");

    r = row(column, "Default Window Size:");
    make_sizes(&open_sizes, r, "Last", LAST, size_chosen,
               "How large the window opens. Last is the size it had before.");

    r = row(column, "Theming:");
    n = 0;
    XtSetArg(args[n], XmNorientation, XmHORIZONTAL); n++;
    XtSetArg(args[n], XmNpacking, XmPACK_TIGHT); n++;
    XtSetArg(args[n], XmNmarginWidth, 0); n++;
    XtSetArg(args[n], XmNmarginHeight, 0); n++;
    radio = XmCreateRadioBox(r, "radio", args, n);
    after(radio, captions[rows - 1]);
    desktop_colours = choice(radio, "Same as Desktop");
    own_colours = choice(radio, "Browser's Own");
    XtManageChild(radio);
    XtAddCallback(desktop_colours, XmNvalueChangedCallback, colours_chosen, NULL);
    XtAddCallback(own_colours, XmNvalueChangedCallback, colours_chosen, NULL);
    help_for(desktop_colours, "The browser uses your desktop's colour scheme and font.");
    help_for(own_colours, "The browser uses the colours set on its own machine.");

    r = row(column, "Use JPEG for Moving Pictures:");
    s = XmStringCreateSimple(" ");
    jpeg = XtVaCreateManagedWidget("jpeg", xmToggleButtonWidgetClass, r,
                                   XmNlabelString, s, XmNindicatorType, XmN_OF_MANY, NULL);
    XmStringFree(s);
    after(jpeg, captions[rows - 1]);
    XtAddCallback(jpeg, XmNvalueChangedCallback, jpeg_chosen, NULL);
    help_for(jpeg, "Check for faster video. Uncheck for exact pictures.");
    first_right = rows;

    column = group(right, "Browser");
    r = row(column, "Enable +BTTF User-Agent:");
    s = XmStringCreateSimple(" ");
    named = XtVaCreateManagedWidget("named", xmToggleButtonWidgetClass, r,
                                    XmNlabelString, s, XmNindicatorType, XmN_OF_MANY, NULL);
    XmStringFree(s);
    after(named, captions[rows - 1]);
    XtAddCallback(named, XmNvalueChangedCallback, named_chosen, NULL);
    help_for(named, "Check to add BTTF to the browser's name that websites see.");

    r = row(column, "Delay Browser Restart for Changes?");
    s = XmStringCreateSimple(" ");
    delay = XtVaCreateManagedWidget("delay", xmToggleButtonWidgetClass, r,
                                    XmNlabelString, s, XmNindicatorType, XmN_OF_MANY, NULL);
    XmStringFree(s);
    after(delay, captions[rows - 1]);
    XtAddCallback(delay, XmNvalueChangedCallback, delay_chosen, NULL);
    help_for(delay, "Check to let changes that need a restart wait for the browser's next start.");

    column = group(right, "Files (experimental)");
    r = row(column, "Enable Downloads Folder on SGI:");
    s = XmStringCreateSimple(" ");
    downloads = XtVaCreateManagedWidget("downloads", xmToggleButtonWidgetClass, r,
                                        XmNlabelString, s, XmNindicatorType, XmN_OF_MANY, NULL);
    XmStringFree(s);
    downloads_caption = captions[rows - 1];
    after(downloads, downloads_caption);
    XtAddCallback(downloads, XmNvalueChangedCallback, downloads_chosen, NULL);
    help_for(downloads, "Check to save downloads in your Downloads folder here, not on the server.");

    /* Not lined up with the others, or the window gets too wide for a small screen. */
    r = row(column, "Downloads Folder:");
    folder_caption = captions[rows - 1];
    folder = field(r, 18, VALUE - 1);
    s = XmStringCreateSimple("Browse ...");
    browse = XtVaCreateManagedWidget("browse", xmPushButtonWidgetClass, r, XmNlabelString, s,
        XmNnavigationType, XmTAB_GROUP,         /* or Tab comes here before the field */
        XmNrightAttachment, XmATTACH_FORM, XmNtopAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
    XmStringFree(s);
    XtAddCallback(browse, XmNactivateCallback, choose_folder, NULL);
    help_for(browse, "Choose the folder from a list.");
    XtVaSetValues(folder, XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, browse, XmNrightOffset, 10, NULL);
    help_for(folder, "Where downloads go on this SGI. Usually " DOWNLOADS_HERE ", in your home folder.");
    rows--;

    r = row(column, "Keep Browser Data on This SGI:");
    s = XmStringCreateSimple(" ");
    browser_data = XtVaCreateManagedWidget("browserData", xmToggleButtonWidgetClass, r,
                                           XmNlabelString, s, XmNindicatorType, XmN_OF_MANY, NULL);
    XmStringFree(s);
    data_caption = captions[rows - 1];
    after(browser_data, data_caption);
    XtAddCallback(browser_data, XmNvalueChangedCallback, data_chosen, NULL);
    help_for(browser_data, "Check to keep logins, bookmarks, history and tabs here, not on the server.");

    r = row(column, "Keep Cache on Server Between Sessions:");
    cache_caption = captions[rows - 1];
    s = XmStringCreateSimple(" ");
    keep_cache = XtVaCreateManagedWidget("keepCache", xmToggleButtonWidgetClass, r,
                                         XmNlabelString, s, XmNindicatorType, XmN_OF_MANY, NULL);
    XmStringFree(s);
    after(keep_cache, captions[rows - 1]);
    XtAddCallback(keep_cache, XmNvalueChangedCallback, cache_chosen, NULL);
    help_for(keep_cache, "Check to load pages faster next time. Uncheck to leave nothing on the server.");

    line_up(0, first_right);
    line_up(first_right, rows);

    buttons = XtVaCreateManagedWidget("buttons", xmRowColumnWidgetClass, form,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_COLUMN, XmNspacing, 10,
        XmNentryAlignment, XmALIGNMENT_CENTER, XmNmarginWidth, 0,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, left, XmNtopOffset, 14,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 10, NULL);
    button(buttons, "Apply", apply, "Save the settings.");
    button(buttons, "Cancel", close_window, "Close this window and forget changes that are not applied.");
    button(buttons, "Reset ...", ask_reset, "Go back to the previous or factory settings.");
    button(buttons, "Help", show_help, "Show more information about this window.");

    s = XmStringCreateSimple(HINT);
    message = XtVaCreateManagedWidget("message", xmLabelWidgetClass, form,
        XmNlabelString, s, XmNalignment, XmALIGNMENT_BEGINNING, XmNrecomputeSize, False,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, buttons, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 6,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 6,
        XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 4, NULL);
    XmStringFree(s);
    set_font(message, "SGI_DYNAMIC SmallPlainLabelFont");

    show();
    XtManageChild(form);
}

/* ---- the first start ---- */

/*
 * A window that only asks for the server. It lets "bttf -pair" connect, which gets the key and saves both, and shows what
 * went wrong. Only if the server doesn't give its key by itself, there is a field for that too.
 */
#define HOW "The browser runs on a server: a Linux PC or a Mac with Docker.\n" \
            "If you don't have one yet, do this there:\n\n" \
            "1. Download bttf-server.sh from\n" \
            "   https://github.com/littlejackal/irix-bttf/releases\n" \
            "2. Run: sh bttf-server.sh start\n\n" \
            "It shows the address to type here."
#define HOW_LINES 8
#define HOW_WIDE 62

static const char *self;                /* this program */
static Widget key_row, connect_button;
static pid_t connecting = 0;
static char heard[4 * LINE];            /* what "bttf -pair" has printed */

static void say_first(const char *text)
{
    set_label(message, text);
}

static void allow_typing(int on)
{
    XtSetSensitive(address, on);
    XtSetSensitive(key_row, on);
    XtSetSensitive(connect_button, on);
}

static void pair_ended(void)
{
    static const char start[] = "bttf: ";
    char text[4 * LINE], *line, *end;
    int status = 0;

    while (waitpid(connecting, &status, 0) < 0 && errno == EINTR)
        ;
    connecting = 0;
    if (WIFEXITED(status) && !WEXITSTATUS(status))
        exit(0);
    text[0] = 0;
    for (line = heard; line && *line; line = end) {
        if ((end = strchr(line, '\n')))
            *end++ = 0;
        if (strncmp(line, start, sizeof start - 1))
            continue;
        for (line += sizeof start - 1; *line == ' '; line++)
            ;
        if (text[0])
            strcat(text, "\n");
        strcat(text, line);
    }
    allow_typing(1);
    if (WIFEXITED(status) && WEXITSTATUS(status) == NEEDS_KEY)
        XtManageChild(key_row);
    say_first(text[0] ? text : "The connection failed.");
    XmProcessTraversal(XtIsManaged(key_row) ? key : address, XmTRAVERSE_CURRENT);
}

static void hear_pair(XtPointer data, int *fd, XtInputId *id)
{
    int have = strlen(heard), got, from;
    char lost[256];

    if (have < (int)sizeof heard - 1)
        got = read(*fd, heard + have, sizeof heard - 1 - have);
    else
        got = read(*fd, lost, sizeof lost);
    if (got < 0 && errno == EINTR)
        return;
    if (got > 0) {
        if (have < (int)sizeof heard - 1)
            heard[have + got] = 0;
        return;
    }
    from = *fd;                         /* XtRemoveInput frees what fd and id point to */
    XtRemoveInput(*id);
    close(from);
    pair_ended();
}

static void connect_now(XtPointer data, XtIntervalId *id)
{
    char where[VALUE], number[VALUE], text[VALUE + 40], *s, *colon;
    int to[2], from[2], i;

    if (connecting)
        return;
    s = XmTextFieldGetString(address);
    strncpy(where, s, VALUE - 1);
    where[VALUE - 1] = 0;
    XtFree(s);
    trim(where);
    strcpy(number, DEFAULT_PORT);
    if ((colon = strchr(where, ':'))) {
        *colon = 0;
        strcpy(number, colon + 1);
    }
    for (i = 0; where[i]; i++)
        if (!strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_", where[i]))
            break;
    if (!where[0]) {
        say_first("Type the server's name or number.");
        return;
    }
    if (where[i] || where[0] == '-' || i > 250) {
        say_first("The address is a machine's name or number, such as 192.0.2.10.");
        return;
    }
    if (!number[0] || number[strspn(number, "0123456789")] || strlen(number) > 5 || atoi(number) < 2 || atoi(number) > 65535) {
        say_first("The port behind the : is a number from 2 to 65535, usually " DEFAULT_PORT ".");
        return;
    }
    trim(typed);
    for (i = 0; typed[i] >= ' ' && typed[i] <= '~'; i++)
        ;
    if (typed[i]) {
        say_first("That key has a line break or an odd character.");
        return;
    }
    heard[0] = 0;
    if (pipe(to) < 0 || pipe(from) < 0 || (connecting = fork()) < 0) {
        connecting = 0;
        say_first("This SGI can't start another program now.");
        return;
    }
    if (!connecting) {
        dup2(to[0], 0);
        dup2(from[1], 2);
        close(to[0]);
        close(to[1]);
        close(from[0]);
        close(from[1]);
        execl(self, "bttf", "-pair", where, number, (char *)0);
        _exit(1);
    }
    close(to[0]);
    close(from[1]);
    /* Not on the command line, where "ps" shows it. It fits in the pipe. */
    write(to[1], typed, strlen(typed));
    write(to[1], "\n", 1);
    close(to[1]);
    allow_typing(0);
    sprintf(text, "Connecting to %s ...", where);
    say_first(text);
    XtAppAddInput(app, from[0], (XtPointer)XtInputReadMask, hear_pair, NULL);
}

static void give_up(Widget w, XtPointer data, XtPointer call)
{
    if (connecting)
        kill(connecting, SIGTERM);
    exit(0);
}

/* Not from inside the callback: with Connect greyed out, Motif would give the same Return to Cancel. */
static void connect_soon(Widget w, XtPointer data, XtPointer call)
{
    if (!connecting)
        XtAppAddTimeOut(app, 0, connect_now, NULL);
}

/* A field without the settings' checks. Return connects. */
static Widget first_field(Widget r)
{
    Widget w = XtVaCreateManagedWidget("field", xmTextFieldWidgetClass, r, XmNcolumns, 40, XmNmaxLength, VALUE - 1, NULL);

    after(w, captions[rows - 1]);
    XtAddCallback(w, XmNactivateCallback, connect_soon, NULL);
    return w;
}

static void build_first(void)
{
    Widget form, question, column, buttons, how, w;
    Pixel background;
    XmString s;

    form = XtVaCreateWidget("form", xmFormWidgetClass, top, XmNmarginWidth, 12, XmNmarginHeight, 12, NULL);
    s = XmStringCreateSimple("Which server do you want to connect to?");
    question = XtVaCreateManagedWidget("question", xmLabelWidgetClass, form, XmNlabelString, s,
        XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, NULL);
    XmStringFree(s);
    column = XtVaCreateManagedWidget("column", xmRowColumnWidgetClass, form, XmNmarginWidth, 0, XmNspacing, 6,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, question, XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    address = first_field(row(column, "Server:"));
    key_row = row(column, "Key:");
    key = first_field(key_row);
    XtAddCallback(key, XmNmodifyVerifyCallback, hide_key, NULL);
    s = XmStringCreateSimple("Show");
    show_typed = XtVaCreateManagedWidget("show_typed", xmToggleButtonWidgetClass, key_row, XmNlabelString, s,
        XmNindicatorType, XmN_OF_MANY, XmNtraversalOn, False, NULL);
    XmStringFree(s);
    after(show_typed, key);
    XtAddCallback(show_typed, XmNvalueChangedCallback, show_chosen, NULL);
    line_up(0, rows);
    XtUnmanageChild(key_row);

    /* It grows for a longer message, and the window with it. */
    message = XtVaCreateManagedWidget("message", xmLabelWidgetClass, form, XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, column, XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM, NULL);
    set_font(message, "SGI_DYNAMIC PlainLabelFont");
    say_first(" ");

    how = XtVaCreateManagedWidget("column", xmRowColumnWidgetClass, form, XmNmarginWidth, 0, XmNmarginHeight, 0,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, message, XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    column = group(how, "Starting a Server");
    /* Text, not a label, so that it can be selected and copied. It looks like one. */
    XtVaGetValues(form, XmNbackground, &background, NULL);
    w = XtVaCreateManagedWidget("how", xmTextWidgetClass, column, XmNeditMode, XmMULTI_LINE_EDIT, XmNeditable, False,
        XmNcursorPositionVisible, False, XmNtraversalOn, False, XmNrows, HOW_LINES, XmNcolumns, HOW_WIDE, XmNvalue, HOW,
        XmNshadowThickness, 0, XmNhighlightThickness, 0, NULL);
    XtVaSetValues(w, XmNbackground, background, NULL);

    buttons = XtVaCreateManagedWidget("buttons", xmRowColumnWidgetClass, form,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_COLUMN, XmNspacing, 10,
        XmNentryAlignment, XmALIGNMENT_CENTER, XmNmarginWidth, 0,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, how, XmNtopOffset, 14,
        XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
    s = XmStringCreateSimple("Connect");
    connect_button = XtVaCreateManagedWidget("button", xmPushButtonWidgetClass, buttons, XmNlabelString, s, NULL);
    XmStringFree(s);
    XtAddCallback(connect_button, XmNactivateCallback, connect_soon, NULL);
    s = XmStringCreateSimple("Cancel");
    w = XtVaCreateManagedWidget("button", xmPushButtonWidgetClass, buttons, XmNlabelString, s, NULL);
    XmStringFree(s);
    XtAddCallback(w, XmNactivateCallback, give_up, NULL);
    XtVaSetValues(form, XmNdefaultButton, connect_button, XmNinitialFocus, column, NULL);
    XtManageChild(form);
}

static void open_window(int *argc, char **argv, XtCallbackProc closed)
{
    top = XtVaAppInitialize(&app, "BttfSettings", NULL, 0, argc, argv, fallbacks,
                            XmNallowShellResize, True,
                            XmNmwmDecorations, MWM_DECOR_ALL | MWM_DECOR_RESIZEH | MWM_DECOR_MAXIMIZE,
                            XmNmwmFunctions, MWM_FUNC_ALL | MWM_FUNC_RESIZE | MWM_FUNC_MAXIMIZE,
                            XmNdeleteResponse, XmDO_NOTHING, NULL);
    XmAddWMProtocolCallback(top, XmInternAtom(XtDisplay(top), "WM_DELETE_WINDOW", False), closed, NULL);
}

/* "bttf -first PROGRAM", which bttf starts when it knows no server. */
int first_main(int argc, char **argv)
{
    int one = 1;

    self = argv[2];
    open_window(&one, argv, give_up);
    XtVaSetValues(top, XmNtitle, "BTTF : Connect", NULL);
    build_first();
    XtRealizeWidget(top);
    XmProcessTraversal(address, XmTRAVERSE_CURRENT);
    XtAppMainLoop(app);
    return 0;
}

int settings_main(int argc, char **argv)
{
    struct passwd *pw;
    char *h = getenv("HOME");

    if (!h && (pw = getpwuid(getuid())))
        h = pw->pw_dir;
    if (!h || strlen(h) + strlen(CONFIG) + 2 > sizeof path) {
        fprintf(stderr, "bttf-settings: Cannot find your home folder.\n");
        return 1;
    }
    sprintf(path, "%s/%s", h, CONFIG);
    strcpy(home, h);
    load();
    memcpy(now, saved, sizeof now);
    memcpy(before, saved, sizeof before);

    open_window(&argc, argv, close_window);
    build();
    XtRealizeWidget(top);
    XtAppMainLoop(app);
    return 0;
}

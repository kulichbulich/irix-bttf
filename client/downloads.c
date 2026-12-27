/* SPDX-License-Identifier: GPL-2.0-or-later
   Copyright (C) 2026 littlejackal */
/*
 * The window that lists the downloads to this SGI, the running ones and those before. window.c tells it the news.
 *
 * The finished ones are in the file "downloads" beside the settings, which only the user can read. It has a line for
 * each, the newest first: WHEN STATE KB PATH, with WHEN as time() has it and STATE as in files.h.
 *
 * File names come from websites. They are only ever shown, or handed to the File Manager without a shell.
 *
 * The list looks like the one of IRIX's Filesystem Manager: headings above it, and a colour of its own from the user's
 * scheme. It is made of plain labels, so it needs nothing of SGI's. Without schemes it is a shade darker than the rest.
 *
 * Plain C89 and Motif 1.2, like the rest of the client.
 */
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <X11/Intrinsic.h>
#include <X11/Shell.h>
#include <Xm/Xm.h>
#include <Xm/AtomMgr.h>
#include <Xm/DrawingA.h>
#include <Xm/DrawnB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/ScrollBar.h>
#include <Xm/ScrolledW.h>

#include "downloads.h"
#include "files.h"

#ifndef FILE_MANAGER
#define FILE_MANAGER "/usr/sbin/fm"
#endif
#define PATHLEN 1024
#define NAME 304                /* the launcher cuts names at 300 */
#define ROWS 50                 /* the most in the list and in the file */
#define LOOK_AGAIN 10000        /* milliseconds, for files that have been moved or deleted */
#define LIST_COLOR "SGI_DYNAMIC AlternateBackground6"
#define PLAIN "SGI_DYNAMIC PlainLabelFont"
#define BOLD "SGI_DYNAMIC BoldLabelFont"
enum { ICON_W = 38, NAME_W = 230, SIZE_W = 84, STATE_W = 134, DATE_W = 104, GAP = 14 };    /* the columns */
enum { GAUGE_W = 84, GAUGE_H = 8, PERCENT_W = 44, FOLDER_W = 20, FOLDER_H = 15, HEAD_H = 20, MARGIN = 10, SEEN = 8 };
enum { NAMES, SIZES, STATES, DATES, COLUMNS };

static struct download {
    char *path;                 /* where it is, or where it would have gone */
    unsigned int have, total;   /* in KB. "total" is 0 if nobody knows it */
    int state;                  /* FILES_ in files.h */
    int missing;                /* moved or deleted since */
    time_t when;
} list[ROWS];
static int count = 0;

static struct row { Widget row, button, text[COLUMNS], frame, gauge; char said[COLUMNS][NAME + 8]; } rows[ROWS];
static int built = 0;           /* rows that have their widgets */

static Widget parent, shell, view, bar, column, hint, clear, head, heads[COLUMNS];
static char file[PATHLEN + 32], folder[PATHLEN];
static void (*opened)(int open);
static int is_open = 0;
static XtIntervalId looking = 0;
static GC picture_gc, pale_gc, folder_gc;
static Pixel ground;            /* of the list */
static int row_high, name_wide = NAME_W;

/* ---- the list ---- */

static void drop(int i)
{
    free(list[i].path);
    count--;
    memmove(&list[i], &list[i + 1], (count - i) * sizeof list[0]);
}

/* Make room for a new one at the top. Returns 0 without memory for it. */
static int add(const char *path)
{
    char *mine = malloc(strlen(path) + 1);

    if (!mine)
        return 0;
    if (count == ROWS)
        drop(count - 1);
    memmove(&list[1], &list[0], count * sizeof list[0]);
    count++;
    memset(&list[0], 0, sizeof list[0]);
    list[0].path = strcpy(mine, path);
    return 1;
}

static void read_list(void)
{
    char line[PATHLEN + 100];
    long when;
    int state, at;
    unsigned int kb;
    FILE *f = fopen(file, "r");

    if (!f)
        return;
    while (count < ROWS && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        at = 0;
        if (sscanf(line, "%ld %d %u %n", &when, &state, &kb, &at) < 3 || !at || line[at] != '/'
            || state < FILES_SAVED || state > FILES_CANCELLED || !(list[count].path = malloc(strlen(line + at) + 1)))
            continue;
        strcpy(list[count].path, line + at);
        list[count].when = (time_t)when;
        list[count].state = state;
        list[count].have = kb;
        list[count].total = list[count].missing = 0;
        count++;
    }
    fclose(f);
}

/* Put one that has ended at the top of the file. Another window of ours may have added to it, so keep what is there. */
static void save(const struct download *d)
{
    char fresh[PATHLEN + 64], line[PATHLEN + 100];
    FILE *in, *out;
    int fd, n, bad;

    sprintf(fresh, "%s.%ld", file, (long)getpid());
    unlink(fresh);
    fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0 || !(out = fdopen(fd, "w"))) {
        if (fd >= 0)
            close(fd);
        return;
    }
    fprintf(out, "%ld %d %u %s\n", (long)d->when, d->state, d->have, d->path);
    if ((in = fopen(file, "r"))) {
        for (n = 1; n < ROWS && fgets(line, sizeof line, in); n++)
            fputs(line, out);
        fclose(in);
    }
    bad = ferror(out);
    if (fclose(out) || bad || rename(fresh, file) < 0)
        unlink(fresh);
}

static void end(int i, int state)
{
    list[i].state = state;
    list[i].when = time(NULL);
    save(&list[i]);
}

/* ---- the window ---- */

static void say(Widget w, char *said, const char *text)
{
    XmString s;

    if (!strcmp(said, text))
        return;
    strcpy(said, text);
    s = XmStringCreateLtoR((char *)text, XmFONTLIST_DEFAULT_TAG);
    XtVaSetValues(w, XmNlabelString, s, NULL);
    XmStringFree(s);
}

/* The name, without its middle if it is too long. */
static void say_name(struct row *r, const char *path)
{
    const char *name = strrchr(path, '/') + 1;
    char text[NAME + 8];
    XmFontList font;
    XmString s;
    int most = strlen(name), wide;

    if (most > NAME - 1)
        most = NAME - 1;
    XtVaGetValues(r->text[NAMES], XmNfontList, &font, NULL);
    sprintf(text, "%.*s", most, name);
    for (;;) {
        s = XmStringCreateLtoR((char *)text, XmFONTLIST_DEFAULT_TAG);
        wide = XmStringWidth(font, s);
        XmStringFree(s);
        if (wide <= name_wide || most < 16)
            break;
        most -= wide > 2 * name_wide ? 10 : 1;
        sprintf(text, "%.*s...%s", most - 10, name, name + strlen(name) - 10);
    }
    say(r->text[NAMES], r->said[NAMES], text);
}

static char *size_of(unsigned int kb, char text[30])
{
    if (!kb)
        strcpy(text, "under 1 KB");
    else if (kb < 1024)
        sprintf(text, "%u KB", kb);
    else if (kb < 1024 * 1024)
        sprintf(text, "%.1f MB", kb / 1024.0);
    else
        sprintf(text, "%.2f GB", kb / 1048576.0);
    return text;
}

static void draw_gauge(Widget w, XtPointer data, XtPointer call)
{
    struct download *d = &list[(struct row *)data - rows];
    int wide;

    if (!XtIsRealized(w) || (struct row *)data - rows >= count || !d->total)
        return;
    wide = (int)(d->have >= d->total ? GAUGE_W : (double)GAUGE_W * d->have / d->total);
    if (wide > 0)
        XFillRectangle(XtDisplay(w), XtWindow(w), picture_gc, 0, 0, wide, GAUGE_H);
    if (wide < GAUGE_W)
        XClearArea(XtDisplay(w), XtWindow(w), wide, 0, 0, 0, False);
}

/* Our own picture of a folder: a sheet with a tab. */
static void draw_folder(Widget w, XtPointer data, XtPointer call)
{
    static const XPoint shape[] = {
        {0, 14}, {0, 2}, {2, 0}, {7, 0}, {9, 2}, {17, 2}, {17, 5}, {19, 5}, {17, 14}, {0, 14}, {3, 5}, {17, 5}
    };
    XPoint p[XtNumber(shape)];
    Dimension wide, high;
    int i;

    if (!XtIsRealized(w))
        return;
    XtVaGetValues(w, XmNwidth, &wide, XmNheight, &high, NULL);
    for (i = 0; i < (int)XtNumber(shape); i++) {
        p[i].x = shape[i].x + ((int)wide - FOLDER_W) / 2;
        p[i].y = shape[i].y + ((int)high - FOLDER_H) / 2;
    }
    if (XtIsSensitive(w))
        XFillPolygon(XtDisplay(w), XtWindow(w), folder_gc, p, 10, Nonconvex, CoordModeOrigin);
    XDrawLines(XtDisplay(w), XtWindow(w), XtIsSensitive(w) ? picture_gc : pale_gc, p, XtNumber(shape), CoordModeOrigin);
}

/* Show the folder in IRIX's File Manager, with the file selected if it is still there. */
static void open_folder(Widget w, XtPointer data, XtPointer call)
{
    int i = (struct row *)data - rows, fd;
    char where[PATHLEN], *slash;
    struct stat st;
    pid_t pid;

    if (i >= count || list[i].state != FILES_SAVED || strlen(list[i].path) >= sizeof where)
        return;
    strcpy(where, list[i].path);
    slash = strrchr(where, '/');
    if (stat(where, &st) < 0)
        slash[slash == where] = 0;
    if (stat(where, &st) < 0) {
        information("BTTF : Downloads", "That folder is no longer there.");
        return;
    }
    if (access(FILE_MANAGER, X_OK) < 0) {
        information("BTTF : Downloads", "The File Manager, " FILE_MANAGER ", is not on this machine.");
        return;
    }
    if ((pid = fork()) == 0) {
        for (fd = 3; fd < 64; fd++)
            close(fd);
        /* Let init be its parent, so that nobody has to wait for it. */
        if (fork() == 0) {
            if (S_ISDIR(st.st_mode))
                execl(FILE_MANAGER, "fm", where, (char *)0);
            else
                execl(FILE_MANAGER, "fm", "-A", where, (char *)0);
            _exit(127);
        }
        _exit(0);
    }
    while (pid > 0 && waitpid(pid, NULL, 0) < 0 && errno == EINTR)
        ;
}

static Widget label(Widget in, const char *font, int right)
{
    Widget w = XtVaCreateManagedWidget("text", xmLabelWidgetClass, in,
        XmNalignment, right ? XmALIGNMENT_END : XmALIGNMENT_BEGINNING,
        XmNmarginWidth, 0, XmNmarginHeight, 1, XmNrecomputeSize, False, NULL);

    XtVaSetValues(w, XtVaTypedArg, XmNfontList, XmRString, font, strlen(font) + 1, NULL);
    return w;
}

/* A box whose content we place ourselves. */
static Widget area(const char *name, Widget in)
{
    return XtVaCreateManagedWidget((char *)name, xmDrawingAreaWidgetClass, in, XmNmarginWidth, 0, XmNmarginHeight, 0,
                                   XmNresizePolicy, XmRESIZE_NONE, NULL);
}

/* The list's own colour from the user's scheme, or else a shade of the window's. */
static void choose_ground(Widget w)
{
    Pixel plain, fore, top_shade, bottom_shade, darker;
    Colormap colors;

    XtVaGetValues(w, XmNbackground, &plain, XmNcolormap, &colors, NULL);
    XtVaSetValues(w, XtVaTypedArg, XmNbackground, XmRString, LIST_COLOR, sizeof LIST_COLOR, NULL);
    XtVaGetValues(w, XmNbackground, &ground, NULL);
    if (ground == plain) {
        XmGetColors(XtScreen(w), colors, plain, &fore, &top_shade, &bottom_shade, &darker);
        ground = darker;
        XtVaSetValues(w, XmNbackground, ground, NULL);
    }
}

static void make_pens(Widget w)
{
    XColor color, exact;
    XGCValues v;
    Colormap colors;

    XtVaGetValues(w, XmNforeground, &v.foreground, XmNcolormap, &colors, NULL);
    picture_gc = XtGetGC(w, GCForeground, &v);
    v.foreground = XAllocNamedColor(XtDisplay(w), colors, "#e8cf6a", &color, &exact) ? color.pixel
                                                                                : WhitePixelOfScreen(XtScreen(w));
    folder_gc = XtGetGC(w, GCForeground, &v);
    XtVaGetValues(rows[0].button, XmNbottomShadowColor, &v.foreground, NULL);
    pale_gc = XtGetGC(w, GCForeground, &v);
}

static void build_row(struct row *r)
{
    int i;

    r->row = XtVaCreateWidget("row", xmDrawingAreaWidgetClass, column, XmNmarginWidth, 0, XmNmarginHeight, 0,
        XmNresizePolicy, XmRESIZE_NONE, XmNbackground, ground, NULL);
    r->button = XtVaCreateManagedWidget("folder", xmDrawnButtonWidgetClass, r->row, XmNbackground, ground,
        XmNpushButtonEnabled, True, XmNshadowThickness, 0, XmNrecomputeSize, False, NULL);
    XtAddCallback(r->button, XmNexposeCallback, draw_folder, NULL);
    XtAddCallback(r->button, XmNactivateCallback, open_folder, (XtPointer)r);
    for (i = 0; i < COLUMNS; i++) {
        r->text[i] = label(r->row, PLAIN, i == SIZES || i == DATES);
        XtVaSetValues(r->text[i], XmNbackground, ground, NULL);
        strcpy(r->said[i], "?");
    }
    r->frame = XtVaCreateWidget("frame", xmFrameWidgetClass, r->row, XmNshadowType, XmSHADOW_IN, XmNshadowThickness, 1,
        XmNbackground, ground, NULL);
    r->gauge = XtVaCreateManagedWidget("gauge", xmDrawingAreaWidgetClass, r->frame, XmNwidth, GAUGE_W, XmNheight, GAUGE_H,
        XmNmarginWidth, 0, XmNmarginHeight, 0, XmNresizePolicy, XmRESIZE_NONE, XmNbackground, ground, NULL);
    XtAddCallback(r->gauge, XmNexposeCallback, draw_gauge, (XtPointer)r);
    if (!picture_gc)
        make_pens(r->text[NAMES]);
}

/* Put a row's labels, or the headings, into their columns. */
static void place_texts(Widget *text, int gauge, int high)
{
    static const int widths[COLUMNS] = { 0, SIZE_W, STATE_W, DATE_W };
    int i, x = ICON_W, wide;

    for (i = 0; i < COLUMNS; i++) {
        wide = i == NAMES ? name_wide : widths[i];
        XtConfigureWidget(text[i], (Position)x, 0, (Dimension)(i == STATES && gauge ? PERCENT_W : wide), (Dimension)high, 0);
        x += wide + GAP;
    }
}

static void place_row(int i)
{
    struct row *r = &rows[i];
    int gauge = list[i].state == FILES_ARRIVING && list[i].total > 0;

    XtConfigureWidget(r->button, 4, 1, ICON_W - 8, (Dimension)(row_high - 2), 0);
    place_texts(r->text, gauge, row_high);
    XtConfigureWidget(r->frame, (Position)(ICON_W + name_wide + SIZE_W + 2 * GAP + PERCENT_W),
                      (Position)((row_high - GAUGE_H - 2) / 2), GAUGE_W + 2, GAUGE_H + 2, 0);
}

static void show_row(int i)
{
    struct download *d = &list[i];
    struct row *r = &rows[i];
    char text[40];
    struct tm *t;
    int gauge = d->state == FILES_ARRIVING && d->total > 0;

    say_name(r, d->path);
    say(r->text[SIZES], r->said[SIZES], size_of(gauge ? d->total : d->have, text));
    if (gauge)
        sprintf(text, "%.0f%%", 100.0 * d->have / d->total);
    else
        strcpy(text, d->state == FILES_ARRIVING ? "Arriving" : d->state == FILES_FAILED ? "Failed"
                     : d->state == FILES_CANCELLED ? "Stopped" : d->missing ? "Moved or deleted" : "Saved");
    say(r->text[STATES], r->said[STATES], text);
    strcpy(text, " ");
    if (d->state != FILES_ARRIVING && (t = localtime(&d->when)))
        strftime(text, sizeof text, "%b %d, %H:%M", t);
    say(r->text[DATES], r->said[DATES], text);
    /* Grey until there is a file. */
    if (XtIsSensitive(r->button) != (d->state == FILES_SAVED)) {
        XtSetSensitive(r->button, d->state == FILES_SAVED);
        if (XtIsRealized(r->button))
            XClearArea(XtDisplay(shell), XtWindow(r->button), 0, 0, 0, 0, True);
    }
    if (gauge != XtIsManaged(r->frame)) {
        if (gauge)
            XtManageChild(r->frame);
        else
            XtUnmanageChild(r->frame);
        place_row(i);
    }
    draw_gauge(r->gauge, (XtPointer)r, NULL);
}

static void fit_rows(void);

static void show_hint(void)
{
    static char said[NAME + 100];

    say(hint, said, !folder[0] ? "New downloads stay on the server now. Options > Browser Settings\ncan bring them to this SGI."
                    : !count ? "Nothing has been downloaded yet." : "Click a folder icon to see the file in the File Manager.");
}

static void show_all(void)
{
    int i, ended = 0;

    if (!is_open)
        return;
    for (i = 0; i < count; i++) {
        if (i == built)
            build_row(&rows[built++]);
        show_row(i);
        XtManageChild(rows[i].row);
        ended |= list[i].state != FILES_ARRIVING;
    }
    for (; i < built; i++)
        XtUnmanageChild(rows[i].row);
    XtSetSensitive(clear, ended);
    show_hint();
    fit_rows();
}

static void look_for_files(XtPointer data, XtIntervalId *id)
{
    struct stat st;
    int i, missing;

    for (i = 0; i < count; i++) {
        missing = list[i].state == FILES_SAVED && stat(list[i].path, &st) < 0 && errno == ENOENT;
        if (missing != list[i].missing) {
            list[i].missing = missing;
            if (id && i < built)
                show_row(i);
        }
    }
    looking = XtAppAddTimeOut(XtWidgetToApplicationContext(shell), LOOK_AGAIN, look_for_files, NULL);
}

/* The files stay. The browser keeps no list of them: see server/downloads. */
static void clear_list(Widget w, XtPointer data, XtPointer call)
{
    int i;

    unlink(file);
    for (i = count - 1; i >= 0; i--)
        if (list[i].state != FILES_ARRIVING)
            drop(i);
    show_all();
}

static void close_it(Widget w, XtPointer data, XtPointer call)
{
    downloads_close();
}

static Widget button(Widget in, const char *text, XtCallbackProc run)
{
    XmString s = XmStringCreateLtoR((char *)text, XmFONTLIST_DEFAULT_TAG);
    Widget w = XtVaCreateManagedWidget("button", xmPushButtonWidgetClass, in, XmNlabelString, s, NULL);

    XmStringFree(s);
    XtAddCallback(w, XmNactivateCallback, run, NULL);
    return w;
}

/* Beside the browser if there is room, else over its lower right corner. */
static void place(Widget form)
{
    XtWidgetGeometry want;
    Position x, y;
    Dimension wide, high;
    Screen *screen = XtScreen(parent);
    static char where[40];              /* the shell keeps no copy */
    int at_x, at_y;

    XtQueryGeometry(form, NULL, &want);
    XtTranslateCoords(parent, 0, 0, &x, &y);
    XtVaGetValues(parent, XmNwidth, &wide, XmNheight, &high, NULL);
    at_y = y;
    if (x + wide + 24 + want.width <= WidthOfScreen(screen))
        at_x = x + wide + 16;
    else if (x >= want.width + 24)
        at_x = x - want.width - 24;
    else {
        at_x = x + wide - want.width - 32;
        at_y = y + high - want.height - 48;
    }
    if (at_y + want.height + 16 > HeightOfScreen(screen))
        at_y = HeightOfScreen(screen) - want.height - 16;
    sprintf(where, "+%d+%d", at_x < 0 ? 0 : at_x, at_y < 32 ? 0 : at_y - 32);   /* with its title bar */
    XtVaSetValues(shell, XmNgeometry, where, NULL);
}

/* The rows are as wide as the list, and the bar beside them moves them up and down. */
static void fit_rows(void)
{
    Dimension wide, high;
    int at, all, i, names, shown = count < built ? count : built;

    XtVaGetValues(view, XmNwidth, &wide, XmNheight, &high, NULL);
    names = (int)wide - ICON_W - SIZE_W - STATE_W - DATE_W - 4 * GAP;
    if (names < 60)
        names = 60;
    if (names != name_wide) {
        name_wide = names;
        for (i = 0; i < shown; i++)
            say_name(&rows[i], list[i].path);
    }
    place_texts(heads, 0, HEAD_H);
    all = shown * row_high;
    if (all < (int)high)
        all = high;
    XtVaGetValues(bar, XmNvalue, &at, NULL);
    if (at > all - (int)high)
        at = all - high;
    XtVaSetValues(bar, XmNvalue, 0, XmNsliderSize, 1, XmNmaximum, all, NULL);
    XtVaSetValues(bar, XmNsliderSize, (int)high, XmNvalue, at, XmNpageIncrement, (int)high, NULL);
    XtConfigureWidget(column, 0, (Position)-at, wide, (Dimension)all, 0);
    for (i = 0; i < shown; i++) {
        XtConfigureWidget(rows[i].row, 0, (Position)(i * row_high), wide, (Dimension)row_high, 0);
        place_row(i);
    }
}

static void view_resized(Widget w, XtPointer data, XtPointer call)
{
    if (bar && column)
        fit_rows();
}

static void scrolled(Widget w, XtPointer data, XtPointer call)
{
    XtMoveWidget(column, 0, (Position)-((XmScrollBarCallbackStruct *)call)->value);
}

static void build(void)
{
    static const char *const titles[COLUMNS] = { "Name", "Size", "Status", "Date" };
    Widget form, scroll, quit;
    XmFontList font;
    XmString s;
    Pixel plain;
    Dimension wide;
    int i;

    shell = XtVaCreatePopupShell("downloads", topLevelShellWidgetClass, parent, XmNtitle, "BTTF : Downloads",
        XmNiconName, "Downloads", XmNdeleteResponse, XmDO_NOTHING, NULL);
    XmAddWMProtocolCallback(shell, XmInternAtom(XtDisplay(shell), "WM_DELETE_WINDOW", False), close_it, NULL);
    form = XtVaCreateWidget("form", xmFormWidgetClass, shell, XmNmarginWidth, MARGIN, XmNmarginHeight, MARGIN, NULL);
    /* The headings are two pixels further right than the texts below: the list has a shadow around it. */
    head = area("head", form);
    XtVaGetValues(form, XmNbackground, &plain, NULL);
    XtVaSetValues(head, XmNbackground, plain, XmNheight, HEAD_H, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, MARGIN + 2, XmNrightAttachment, XmATTACH_FORM, NULL);
    for (i = 0; i < COLUMNS; i++) {
        heads[i] = label(head, BOLD, i == SIZES || i == DATES);
        s = XmStringCreateSimple((char *)titles[i]);
        XtVaSetValues(heads[i], XmNlabelString, s, XmNbackground, plain, NULL);
        XmStringFree(s);
    }
    scroll = XtVaCreateManagedWidget("scroll", xmScrolledWindowWidgetClass, form,
        XmNscrollingPolicy, XmAPPLICATION_DEFINED, XmNshadowThickness, 2,
        XmNwidth, ICON_W + NAME_W + SIZE_W + STATE_W + DATE_W + 4 * GAP + 26,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, head, XmNtopOffset, 2,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    bar = XtVaCreateManagedWidget("bar", xmScrollBarWidgetClass, scroll, XmNorientation, XmVERTICAL, NULL);
    XtAddCallback(bar, XmNvalueChangedCallback, scrolled, NULL);
    XtAddCallback(bar, XmNdragCallback, scrolled, NULL);
    view = area("view", scroll);
    choose_ground(view);
    column = area("column", view);
    XtVaSetValues(column, XmNbackground, ground, NULL);
    XtAddCallback(view, XmNresizeCallback, view_resized, NULL);
    XmScrolledWindowSetAreas(scroll, NULL, bar, view);
    build_row(&rows[built++]);
    say_name(&rows[0], "/Xy");
    /* As high as a few rows, in the user's own font. */
    XtVaGetValues(rows[0].text[NAMES], XmNfontList, &font, NULL);
    s = XmStringCreateSimple("Xy");
    row_high = XmStringHeight(font, s) + 8;
    XmStringFree(s);
    if (row_high < FOLDER_H + 9)
        row_high = FOLDER_H + 9;
    XtVaSetValues(scroll, XmNheight, SEEN * row_high + 10, NULL);
    XtVaSetValues(bar, XmNincrement, row_high, NULL);
    quit = button(form, "Close", close_it);
    XtVaSetValues(quit, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
    clear = button(form, "Clear History", clear_list);
    XtVaSetValues(clear, XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, quit, XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_FORM, NULL);
    XtVaGetValues(clear, XmNwidth, &wide, NULL);
    XtVaSetValues(quit, XmNrecomputeSize, False, XmNwidth, wide, NULL);
    hint = XtVaCreateManagedWidget("hint", xmLabelWidgetClass, form, XmNalignment, XmALIGNMENT_BEGINNING,
        XmNleftAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, quit,
        XmNbottomOffset, 12, NULL);
    XtVaSetValues(hint, XtVaTypedArg, XmNfontList, XmRString, "SGI_DYNAMIC SmallPlainLabelFont", 32, NULL);
    XtVaSetValues(scroll, XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, hint, XmNbottomOffset, 8, NULL);
    i = is_open;
    is_open = 1;
    show_all();
    is_open = i;
    XtManageChild(form);
    place(form);
}

/* ---- for window.c ---- */

void downloads_setup(Widget top, const char *settings, void (*changed)(int open))
{
    char *slash;

    parent = top;
    opened = changed;
    strcpy(file, settings);
    if ((slash = strrchr(file, '/')))
        strcpy(slash + 1, "downloads");
    read_list();
}

/* Where new ones go, or "" while they stay on the server. */
void downloads_folder(const char *path)
{
    if (strlen(path) < sizeof folder)
        strcpy(folder, path);
    if (is_open)
        show_hint();
}

/* If it opens by itself, the keyboard stays with the browser. */
void downloads_open(int by_itself)
{
    if (is_open) {
        if (!by_itself)
            XRaiseWindow(XtDisplay(shell), XtWindow(shell));
        return;
    }
    if (!shell)
        build();
    is_open = 1;
    XtVaSetValues(shell, XmNinput, by_itself ? False : True, NULL);
    look_for_files(NULL, NULL);
    show_all();
    XtPopup(shell, XtGrabNone);
    opened(1);
}

void downloads_close(void)
{
    if (!is_open)
        return;
    is_open = 0;
    if (looking)
        XtRemoveTimeOut(looking);
    looking = 0;
    XtPopdown(shell);
    opened(0);
}

void downloads_news(const char *name, const char *saved_as, unsigned int have, unsigned int total, int state)
{
    char path[PATHLEN + NAME + 2];
    int i, fresh;

    if (!folder[0] || strchr(name, '/') || strlen(name) >= NAME || strlen(saved_as) >= NAME)
        return;
    for (i = 0; i < count; i++)
        if (list[i].state == FILES_ARRIVING && !strcmp(strrchr(list[i].path, '/') + 1, name))
            break;
    sprintf(path, "%s/%s", folder, name);
    if ((fresh = i == count)) {
        if (!add(path))
            return;
        i = 0;
    }
    list[i].have = have;
    list[i].total = have <= total ? total : 0;
    if (state != FILES_ARRIVING) {
        /* A file with that name may have been there already. */
        if (state == FILES_SAVED && saved_as[0] && strcmp(saved_as, name)) {
            char *mine;

            sprintf(path, "%s/%s", folder, saved_as);
            if ((mine = malloc(strlen(path) + 1))) {
                free(list[i].path);
                list[i].path = strcpy(mine, path);
            }
        }
        end(i, state);
    }
    if (fresh || state != FILES_ARRIVING)
        show_all();
    else if (is_open)
        show_row(i);
    if (fresh && opens_downloads())
        downloads_open(1);
}

/* The browser has closed, or the connection broke: nothing runs any more. */
void downloads_end(int state)
{
    int i, any = 0;

    for (i = 0; i < count; i++)
        if (list[i].state == FILES_ARRIVING) {
            end(i, state);
            any = 1;
        }
    if (any)
        show_all();
}

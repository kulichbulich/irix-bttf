/* Changed for irix-bttf by littlejackal, since 2026-12-23. See ORIGINALS.md in client/viewer. */
/*
 *  Copyright (C) 1999 AT&T Laboratories Cambridge.  All Rights Reserved.
 *
 *  This is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This software is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this software; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307,
 *  USA.
 */

/*
 * selection.c - copying and pasting between the server and this display.
 * Rewritten for BTTF.
 *
 * X has two places for copied text: PRIMARY has what is selected, for the middle
 * button, and CLIPBOARD has what Edit > Copy took. The server says which one its
 * text is for. We offer it at once, not when the mouse leaves, because the text
 * can come later than that. Each place has a copy of its own, so that sending
 * text to the server doesn't empty what we offer.
 *
 * The other way, CheckSelections looks for text that is new here when the mouse
 * or the keyboard comes to the window, and sends the newest. The server puts
 * that in both of its places.
 */

#include <vncviewer.h>

#define PLACES 2
static struct {
  Atom name;			/* PRIMARY, then CLIPBOARD */
  char *ours;			/* the server's text, which we offer */
  Bool waiting;			/* to become the owner */
  Bool own;
  Time time;			/* when its owner took it, as far as we have looked */
  char *seen;			/* its text, if the owner doesn't tell the time */
  Bool isNew;
} place[PLACES];

static Time cutBufferTime = 0L, cutBufferSent = 0L;
static Bool checking = False, checkAgain = False;
static Atom stamp;

#define TIME_LATER(a, b) ((INT32)((a) - (b)) > 0)

static void Look(int i);


static void
CutBufferChange(Widget w, XtPointer ptr, XEvent *ev, Boolean *cont)
{
  if (ev->type == PropertyNotify && ev->xproperty.atom == XA_CUT_BUFFER0 &&
      ev->xproperty.state == PropertyNewValue)
    cutBufferTime = ev->xproperty.time;
}


/*
 * What we offer.
 */

static Boolean
ConvertSelection(Widget w, Atom *selection, Atom *target, Atom *type,
		 XtPointer *value, unsigned long *length, int *format)
{
  int i = *selection == place[0].name ? 0 : 1;
  Atom *targets, *std;
  unsigned long n;

  if (*target == XA_STRING && place[i].ours) {
    *type = XA_STRING;
    *length = strlen(place[i].ours);
    *value = (XtPointer)XtMalloc(*length + 1);
    memcpy((char *)*value, place[i].ours, *length);
    *format = 8;
    return True;
  }
  if (!XmuConvertStandardSelection(w, CurrentTime, selection, target, type,
				   (XPointer *)value, length, format))
    return False;
  if (*target == XInternAtom(dpy, "TARGETS", False)) {	/* add STRING to them */
    std = (Atom *)*value;
    n = *length;
    targets = (Atom *)XtMalloc(sizeof(Atom) * (n + 1));
    targets[0] = XA_STRING;
    memcpy((char *)(targets + 1), (char *)std, sizeof(Atom) * n);
    XtFree((char *)std);
    *value = (XtPointer)targets;
    *length = n + 1;
    *type = XA_ATOM;
    *format = 32;
  }
  return True;
}

static void
LoseSelection(Widget w, Atom *selection)
{
  place[*selection == place[0].name ? 0 : 1].own = False;
}

/* Our own change of a property tells us the X server's time, which owning needs. */
static void
TakeTime(Widget w, XtPointer ptr, XEvent *ev, Boolean *cont)
{
  int i;

  if (ev->type != PropertyNotify || ev->xproperty.atom != stamp)
    return;
  for (i = 0; i < PLACES; i++)
    if (place[i].waiting) {
      place[i].waiting = False;
      if (XtOwnSelection(desktop, place[i].name, ev->xproperty.time, ConvertSelection,
			 LoseSelection, NULL))
	place[i].own = True;
    }
}

/* The server has new text: selected, which goes to PRIMARY, or copied, which goes to both. */
void
TextFromServer(char *text, Bool onlySelected)
{
  int i;

  for (i = 0; i < (onlySelected ? 1 : PLACES); i++) {
    if (place[i].ours)
      XtFree(place[i].ours);
    place[i].ours = XtNewString(text);
    place[i].waiting = True;
  }
  XStoreBytes(dpy, text, strlen(text));	/* for programs that know only this */
  XChangeProperty(dpy, XtWindow(desktop), stamp, XA_STRING, 8, PropModeReplace,
		  (unsigned char *)"", 0);
}


/*
 * What others offer. CheckSelections looks at one place after the other, and
 * then Choose sends the newest text.
 */

static void
SendText(Widget w, XtPointer ptr, Atom *selection, Atom *type, XtPointer value,
	 unsigned long *length, int *format)
{
  if (value && *format == 8 && *length)
    SendClientCutText((char *)value, *length);
  if (value)
    XtFree(value);
}

static void
Choose(void)
{
  int i = -1, len;
  char *text;

  /* Copied text wins, unless something was surely selected after it. */
  if (place[1].isNew)
    i = 1;
  if (place[0].isNew && (i < 0 || (place[0].time && place[1].time &&
				   TIME_LATER(place[0].time, place[1].time))))
    i = 0;
  if (i >= 0)
    XtGetSelectionValue(desktop, place[i].name, XA_STRING, SendText, NULL, CurrentTime);
  else if (cutBufferTime != cutBufferSent && XGetSelectionOwner(dpy, XA_PRIMARY) == None) {
    if ((text = XFetchBytes(dpy, &len))) {
      SendClientCutText(text, len);
      XFree(text);
    }
  }
  cutBufferSent = cutBufferTime;
  checking = False;
  if (checkAgain) {
    checkAgain = False;
    CheckSelections();
  }
}

static void
GotText(Widget w, XtPointer ptr, Atom *selection, Atom *type, XtPointer value,
	unsigned long *length, int *format)
{
  int i = (int)(long)ptr;
  char *text;

  if (value && *format == 8) {
    text = XtMalloc(*length + 1);
    memcpy(text, (char *)value, *length);
    text[*length] = 0;
    place[i].isNew = !place[i].seen || strcmp(place[i].seen, text);
    if (place[i].seen)
      XtFree(place[i].seen);
    place[i].seen = text;
  }
  if (value)
    XtFree(value);
  Look(i + 1);
}

static void
GotTime(Widget w, XtPointer ptr, Atom *selection, Atom *type, XtPointer value,
	unsigned long *length, int *format)
{
  int i = (int)(long)ptr;

  if (value && *format == 32 && *length == 1) {
    Time t = *(unsigned long *)value & 0xffffffff;	/* Xt has a long for each item */
    place[i].isNew = t != place[i].time;
    place[i].time = t;
    XtFree(value);
    Look(i + 1);
    return;
  }
  if (value)
    XtFree(value);
  place[i].time = 0;
  XtGetSelectionValue(desktop, place[i].name, XA_STRING, GotText, ptr, CurrentTime);
}

static void
Look(int i)
{
  while (i < PLACES && (place[i].own || place[i].waiting)) {
    place[i].time = 0;
    if (place[i].seen)		/* the next owner's text is new, whatever it is */
      XtFree(place[i].seen);
    place[i].seen = NULL;
    i++;
  }
  if (i == PLACES)
    Choose();
  else
    XtGetSelectionValue(desktop, place[i].name, XInternAtom(dpy, "TIMESTAMP", False),
			GotTime, (XtPointer)(long)i, CurrentTime);
}

void
CheckSelections(void)
{
  if (checking) {		/* an owner is slow to answer */
    checkAgain = True;
    return;
  }
  checking = True;
  place[0].isNew = place[1].isNew = False;
  Look(0);
}


/*
 * After the widgets have windows.
 */

void
InitialiseSelection()
{
  place[0].name = XA_PRIMARY;
  place[1].name = XInternAtom(dpy, "CLIPBOARD", False);
  stamp = XInternAtom(dpy, "_BTTF_TIME", False);
#if XtSpecificationRelease >= 6
  XtRegisterDrawable(dpy, DefaultRootWindow(dpy), toplevel);
#else
  _XtRegisterWindow(DefaultRootWindow(dpy), toplevel);
#endif
  XSelectInput(dpy, DefaultRootWindow(dpy), PropertyChangeMask);
  XtAddRawEventHandler(toplevel, PropertyChangeMask, False, CutBufferChange, NULL);
  XtAddEventHandler(desktop, PropertyChangeMask, False, TakeTime, NULL);
}


/*
 * The actions, for the mouse coming and going and for the popup.
 */

void
SelectionToVNC(Widget w, XEvent *event, String *params, Cardinal *num_params)
{
  int i;

  if (*num_params && !strcmp(params[0], "always"))
    for (i = 0; i < PLACES; i++) {
      place[i].time = 0;
      if (place[i].seen)
	XtFree(place[i].seen);
      place[i].seen = NULL;
    }
  CheckSelections();
}

void
SelectionFromVNC(Widget w, XEvent *event, String *params, Cardinal *num_params)
{
  if (*num_params && !strcmp(params[0], "always") && serverCutText)
    TextFromServer(serverCutText, False);
}

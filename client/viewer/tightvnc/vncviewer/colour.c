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
 * colour.c - functions to deal with colour - i.e. RFB pixel formats, X visuals
 * and colormaps.  Thanks to Grant McDorman for some of the ideas used here.
 */

#include "vncviewer.h"
#include <limits.h>


#define INVALID_PIXEL 0xffffffff
#define MAX_CMAP_SIZE 256
#define BGR233_SIZE 256
unsigned long BGR233ToPixel[BGR233_SIZE];

Colormap cmap;
Visual *vis;
unsigned int visdepth, visbpp;
Bool allocColorFailed = False;

static int nBGR233ColoursAllocated;

static Bool GetPseudoColorVisualAndCmap(int depth);
static Bool GetTrueColorVisualAndCmap(int depth);
static int GetBPPForDepth(int depth);
static void SetupBGR233Map();
static void AllocateExactBGR233Colours();
static Bool AllocateBGR233Colour(int r, int g, int b);


/*
 * SetVisualAndCmap() deals with the wonderful world of X "visuals" (which are
 * equivalent to the RFB protocol's "pixel format").  Having decided on the
 * best visual, it also creates a colormap if necessary, sets the appropriate
 * resources on the toplevel widget, and sets up the myFormat structure to
 * describe the pixel format in terms that the RFB server will be able to
 * understand.
 *
 * The algorithm for deciding which visual to use is as follows:
 *
 * If forceOwnCmap is true then we try to use a PseudoColor visual - we first
 * see if there's one of the same depth as the RFB server, followed by an 8-bit
 * deep one.
 *
 * If forceTrueColour is true then we try to use a TrueColor visual - if
 * requestedDepth is set then it must be of that depth, otherwise any depth
 * will be used.
 *
 * Otherwise, we use the X server's default visual and colormap.  If this is
 * TrueColor then we just ask the RFB server for this format.  If the default
 * isn't TrueColor, or if useBGR233 is true, then we ask the RFB server for
 * BGR233 pixel format and use a lookup table to translate to the nearest
 * colours provided by the X server.
 */

/* Everything is decoded into a 32-bit picture (blue, green, red from the top).
   A display whose pixels look like that shows the picture as it is. On any
   other display each changed part is converted, with dithering, when it's drawn. */
Bool convertPixels = False;
static CARD16 dither[3][4][4][256];	/* colour, y & 3, x & 3, value */
static unsigned long cube[256];
static unsigned long grey[256];
static Bool useCube = False, useGrey = False;

static void
SetDither(int c, int levels, int step)
{
  static int bayer[4][4] = {{0,8,2,10},{12,4,14,6},{3,11,1,9},{15,7,13,5}};
  int x, y, v;
  for (y = 0; y < 4; y++)
    for (x = 0; x < 4; x++)
      for (v = 0; v < 256; v++)
	dither[c][y][x][v] =
	  (v * (levels - 1) * 32 + (2 * bayer[y][x] + 1) * 255) / (255 * 32) * step;
}

/* n levels of each colour for dithering, and plain greys, so that text and
   window frames aren't dotted. */
static Bool
AllocColours(Colormap cm, int n, int greys)
{
  int i, total = n * n * n + greys;
  XColor c;
  unsigned long cell[256];

  for (i = 0; i < total; i++) {
    if (i < n * n * n) {
      c.red = i / (n * n) * 65535 / (n - 1);
      c.green = i / n % n * 65535 / (n - 1);
      c.blue = i % n * 65535 / (n - 1);
    } else
      c.red = c.green = c.blue = (i - n * n * n) * 65535 / (greys - 1);
    c.flags = DoRed | DoGreen | DoBlue;
    if (!XAllocColor(dpy, cm, &c)) {
      if (i) XFreeColors(dpy, cm, cell, i, 0);
      return False;
    }
    cell[i] = c.pixel;
  }
  for (i = 0; i < n * n * n; i++) cube[i] = cell[i];
  for (i = 0; i < 256 && greys; i++)
    grey[i] = cell[n * n * n + (i * (greys - 1) + 127) / 255];
  useGrey = greys > 0;
  return True;
}

static int
AllocBest(Colormap cm, Bool fixed, int least)
{
  static int try[][2] = {{6,32},{5,32},{4,32},{4,16},{3,16},{2,8},{2,0}};
  int i;
  for (i = 0; i < 7 && try[i][0] >= least; i++)
    if (AllocColours(cm, try[i][0], fixed ? 0 : try[i][1])) return try[i][0];
  return 0;
}

/* Overlay visuals have few colours or a transparent one: leave them alone. */
static Bool
IsOverlay(VisualID id)
{
  static long *list = NULL;
  static unsigned long n = 0;
  static Bool asked = False;
  unsigned long i, left;
  Atom type, a;
  int format;
  if (!asked) {
    asked = True;
    a = XInternAtom(dpy, "SERVER_OVERLAY_VISUALS", True);
    if (a == None ||
	XGetWindowProperty(dpy, DefaultRootWindow(dpy), a, 0, 4000, False, AnyPropertyType, &type,
			   &format, &n, &left, (unsigned char **)&list) != Success || format != 32)
      n = 0;
  }
  for (i = 0; i + 3 < n; i += 4)	/* visual, transparency, value, layer */
    if ((VisualID)list[i] == id && list[i + 3] != 0) return True;
  return False;
}

#define V(p, k) (r[(k)][(p) & 255] + g[(k)][(p) >> 8 & 255] + b[(k)][(p) >> 16 & 255])
#define PIXEL(p, k) (!useCube ? V(p, k) : \
		     useGrey && !(((p) ^ (p) >> 8) & 0xffff) ? grey[(p) & 255] : cube[V(p, k)])

/* Most of a page is flat, so four equal pixels in a row reuse the last answer. */
#define CONVERT_LINE(TYPE) { \
    TYPE *d = (TYPE *)line; \
    TYPE flat[4]; \
    CARD32 last = 0; \
    Bool known = False; \
    for (i = x; i < x + w && (i & 3); i++) d[i] = PIXEL(s[i], i & 3); \
    for (; i + 4 <= x + w; i += 4) { \
      CARD32 p = s[i]; \
      if (p == s[i + 1] && p == s[i + 2] && p == s[i + 3]) { \
	if (!known || p != last) { \
	  flat[0] = PIXEL(p, 0); flat[1] = PIXEL(p, 1); flat[2] = PIXEL(p, 2); flat[3] = PIXEL(p, 3); \
	  last = p; known = True; \
	} \
	d[i] = flat[0]; d[i + 1] = flat[1]; d[i + 2] = flat[2]; d[i + 3] = flat[3]; \
      } else { \
	d[i] = PIXEL(p, 0); p = s[i + 1]; \
	d[i + 1] = PIXEL(p, 1); p = s[i + 2]; \
	d[i + 2] = PIXEL(p, 2); p = s[i + 3]; \
	d[i + 3] = PIXEL(p, 3); \
      } \
    } \
    for (; i < x + w; i++) d[i] = PIXEL(s[i], i & 3); \
  }

void
ConvertRect(XImage *from, XImage *to, int x, int y, int w, int h)
{
  int i, j;
  int rs = ffs(vis->red_mask) - 1, gs = ffs(vis->green_mask) - 1, bs = ffs(vis->blue_mask) - 1;

  for (j = y; j < y + h; j++) {
    CARD32 *s = (CARD32 *)(from->data + j * from->bytes_per_line);
    char *line = to->data + j * to->bytes_per_line;
    CARD16 (*r)[256] = dither[0][j & 3], (*g)[256] = dither[1][j & 3], (*b)[256] = dither[2][j & 3];
    if (to->bits_per_pixel == 8) CONVERT_LINE(CARD8)
    else if (to->bits_per_pixel == 16) CONVERT_LINE(CARD16)
    else if (to->bits_per_pixel != 32) {	/* packed 24-bit pixels */
      for (i = x; i < x + w; i++)
	XPutPixel(to, i, j, (s[i] & 255) << rs | (s[i] >> 8 & 255) << gs | (s[i] >> 16 & 255) << bs);
    } else {
      CARD32 *d = (CARD32 *)line;
      for (i = x; i < x + w; i++)
	d[i] = (s[i] & 255) << rs | (s[i] >> 8 & 255) << gs | (s[i] >> 16 & 255) << bs;
    }
  }
}

/* How good a visual is for us: the most colours first. With 8 bits, a colormap beats TrueColor, as it has
   room for plain greys. */
static int
Score(XVisualInfo *v)
{
  int s;
  if (v->class == TrueColor) {
    if (v->depth < 8 || v->depth > 24) return 0;
    s = v->depth * 4;
  } else if ((v->class == PseudoColor || v->class == StaticColor) && v->depth == 8)
    s = 8 * 4 + (v->class == PseudoColor) * 2;
  else
    return 0;
  if (v->visual == DefaultVisual(dpy, DefaultScreen(dpy))) s += 3;
  return s;
}

void
SetVisualAndCmap()
{
  XVisualInfo tmpl, *v, *best = NULL;
  int i, n;
  Bool own;

  tmpl.screen = DefaultScreen(dpy);
  v = XGetVisualInfo(dpy, VisualScreenMask, &tmpl, &n);
  for (i = 0; i < n; i++) {
    if (appData.requestedDepth && v[i].depth != appData.requestedDepth) continue;
    if (IsOverlay(v[i].visualid)) continue;
    if (Score(&v[i]) && (!best || Score(&v[i]) > Score(best))) best = &v[i];
  }
  if (!best) {
    fprintf(stderr, "No usable display mode with 8 to 24 bits of colour.\n");
    exit(1);
  }
  vis = best->visual;
  visdepth = best->depth;
  visbpp = GetBPPForDepth(visdepth);
  own = vis != DefaultVisual(dpy, DefaultScreen(dpy));
  cmap = own ? XCreateColormap(dpy, DefaultRootWindow(dpy), vis, AllocNone)
    : DefaultColormap(dpy, DefaultScreen(dpy));

  convertPixels = !(best->class == TrueColor && visbpp == 32 && vis->red_mask == 0xff &&
		    vis->green_mask == 0xff00 && vis->blue_mask == 0xff0000);
  if (best->class == TrueColor) {
    SetDither(0, (vis->red_mask >> (ffs(vis->red_mask) - 1)) + 1, vis->red_mask & -vis->red_mask);
    SetDither(1, (vis->green_mask >> (ffs(vis->green_mask) - 1)) + 1, vis->green_mask & -vis->green_mask);
    SetDither(2, (vis->blue_mask >> (ffs(vis->blue_mask) - 1)) + 1, vis->blue_mask & -vis->blue_mask);
    fprintf(stderr, "Display: TrueColor, depth %d%s%s\n", visdepth,
	    own ? ", not the default" : "", convertPixels ? ", converted" : "");
  } else {
    n = AllocBest(cmap, best->class == StaticColor, 4);
    if (!n && best->class == PseudoColor) {	/* the shared colours are used up */
      cmap = XCreateColormap(dpy, DefaultRootWindow(dpy), vis, AllocNone);
      own = True;
      n = AllocBest(cmap, False, 2);
    }
    if (!n) {
      fprintf(stderr, "Can't get enough colours on this display.\n");
      exit(1);
    }
    useCube = True;
    SetDither(0, n, n * n);
    SetDither(1, n, n);
    SetDither(2, n, 1);
    fprintf(stderr, "Display: depth %d, %d dithered colours%s%s\n", visdepth, n * n * n,
	    useGrey ? " and greys" : "",
	    own ? " of our own" : "");
  }
  if (own)
    XtVaSetValues(toplevel, XtNcolormap, cmap, XtNdepth, visdepth, XtNvisual, vis, NULL);
  XFree(v);

  i = 1;
  myFormat.bigEndian = !*(char *)&i;
  myFormat.trueColour = 1;
  if (appData.useBGR233) {	/* 256 colours from the server: less data */
    myFormat.bitsPerPixel = myFormat.depth = 8;
    myFormat.redMax = myFormat.greenMax = 7; myFormat.blueMax = 3;
    myFormat.redShift = 0; myFormat.greenShift = 3; myFormat.blueShift = 6;
    for (i = 0; i < 256; i++)
      BGR233ToPixel[i] = (i & 7) * 255 / 7 | (i >> 3 & 7) * 255 / 7 << 8 | (i >> 6) * 85 << 16;
  } else {
    myFormat.bitsPerPixel = 32; myFormat.depth = 24;
    myFormat.redMax = myFormat.greenMax = myFormat.blueMax = 255;
    myFormat.redShift = 0; myFormat.greenShift = 8; myFormat.blueShift = 16;
  }
}


/*
 * GetPseudoColorVisualAndCmap tries to find a PseudoColor visual of the given
 * depth.  If successful it sets vis, visdepth, cmap and myFormat, and also
 * sets the appropriate resources on the toplevel widget.
 */

static Bool
GetPseudoColorVisualAndCmap(int depth)
{
  XVisualInfo tmpl;
  XVisualInfo *vinfo;
  int nvis;

  tmpl.screen = DefaultScreen(dpy);
  tmpl.depth = depth;
  tmpl.class = PseudoColor;
  tmpl.colormap_size = (1 << depth);

  vinfo = XGetVisualInfo(dpy,
			 VisualScreenMask|VisualDepthMask|
			 VisualClassMask|VisualColormapSizeMask,
			 &tmpl, &nvis);

  if (vinfo) {
    vis = vinfo[0].visual;
    visdepth = vinfo[0].depth;
    XFree(vinfo);
    visbpp = GetBPPForDepth(visdepth);
    myFormat.bitsPerPixel = visbpp;
    myFormat.depth = visdepth;
    myFormat.trueColour = 0;
    myFormat.bigEndian = (ImageByteOrder(dpy) == MSBFirst);
    myFormat.redMax = myFormat.greenMax = myFormat.blueMax = 0;
    myFormat.redShift = myFormat.greenShift = myFormat.blueShift = 0;

    cmap = XCreateColormap(dpy, DefaultRootWindow(dpy), vis, AllocAll);

    XtVaSetValues(toplevel, XtNcolormap, cmap, XtNdepth, visdepth,
		  XtNvisual, vis, NULL);

    if (appData.fullScreen) {
      XInstallColormap(dpy, cmap);
    }

    fprintf(stderr,"Using PseudoColor visual, depth %d.  Pixel format:\n",
	    visdepth);
    PrintPixelFormat(&myFormat);

    return True;
  }

  return False;
}


/*
 * GetTrueColorVisualAndCmap tries to find a TrueColor visual of the given
 * depth.  If successful it sets vis, visdepth, cmap and myFormat, and also
 * sets the appropriate resources on the toplevel widget.
 */

static Bool
GetTrueColorVisualAndCmap(int depth)
{
  XVisualInfo tmpl;
  XVisualInfo *vinfo;
  int nvis;
  int mask = VisualScreenMask|VisualClassMask;

  tmpl.screen = DefaultScreen(dpy);
  tmpl.class = TrueColor;

  if (depth != 0) {
    tmpl.depth = depth;
    mask |= VisualDepthMask;
  }

  vinfo = XGetVisualInfo(dpy, mask, &tmpl, &nvis);

  if (vinfo) {
    vis = vinfo[0].visual;
    visdepth = vinfo[0].depth;
    XFree(vinfo);
    visbpp = GetBPPForDepth(visdepth);
    myFormat.bitsPerPixel = visbpp;
    myFormat.depth = visdepth;
    myFormat.trueColour = 1;
    myFormat.bigEndian = (ImageByteOrder(dpy) == MSBFirst);
    myFormat.redShift = ffs(vis->red_mask) - 1;
    myFormat.greenShift = ffs(vis->green_mask) - 1;
    myFormat.blueShift = ffs(vis->blue_mask) - 1;
    myFormat.redMax = vis->red_mask >> myFormat.redShift;
    myFormat.greenMax = vis->green_mask >> myFormat.greenShift;
    myFormat.blueMax = vis->blue_mask >> myFormat.blueShift;

    cmap = XCreateColormap(dpy, DefaultRootWindow(dpy), vis, AllocNone);

    XtVaSetValues(toplevel, XtNcolormap, cmap, XtNdepth, visdepth,
		  XtNvisual, vis, NULL);

    if (appData.fullScreen) {
      XInstallColormap(dpy, cmap);
    }

    fprintf(stderr,"Using TrueColor visual, depth %d.  Pixel format:\n",
	    visdepth);
    PrintPixelFormat(&myFormat);

    return True;
  }

  return False;
}


/*
 * GetBPPForDepth looks through the "pixmap formats" to find the bits-per-pixel
 * for the given depth.
 */

static int
GetBPPForDepth(int depth)
{
  XPixmapFormatValues *format;
  int nformats;
  int i;
  int bpp;

  format = XListPixmapFormats(dpy, &nformats);

  for (i = 0; i < nformats; i++) {
    if (format[i].depth == depth)
      break;
  }

  if (i == nformats) {
    fprintf(stderr,"no pixmap format for depth %d???\n", depth);
    exit(1);
  }

  bpp = format[i].bits_per_pixel;

  XFree(format);

  if (bpp != 1 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
    fprintf(stderr,"Can't cope with %d bits-per-pixel.  Sorry.\n", bpp);
    exit(1);
  }

  return bpp;
}



/*
 * SetupBGR233Map() sets up the BGR233ToPixel array.
 *
 * It calls AllocateExactBGR233Colours to allocate some exact BGR233 colours
 * (limited by space in the colormap and/or by the value of the nColours
 * resource).  If the number allocated is less than BGR233_SIZE then it fills
 * the rest in using the "nearest" colours available.  How this is done depends
 * on the value of the useSharedColours resource.  If it's false, we use only
 * colours from the exact BGR233 colours we've just allocated.  If it's true,
 * then we also use other clients' "shared" colours available in the colormap.
 */

static void
SetupBGR233Map()
{
  int r, g, b;
  long i;
  unsigned long nearestPixel = 0;
  int cmapSize;
  XColor cmapEntry[MAX_CMAP_SIZE];
  Bool exactBGR233[MAX_CMAP_SIZE];
  Bool shared[MAX_CMAP_SIZE];
  Bool usedAsNearest[MAX_CMAP_SIZE];
  int nSharedUsed = 0;

  if (visdepth > 8) {
    appData.nColours = 256; /* ignore nColours setting for > 8-bit deep */
  }

  for (i = 0; i < BGR233_SIZE; i++) {
    BGR233ToPixel[i] = INVALID_PIXEL;
  }

  AllocateExactBGR233Colours();

  fprintf(stderr,"Got %d exact BGR233 colours out of %d\n",
	  nBGR233ColoursAllocated, appData.nColours);

  if (nBGR233ColoursAllocated < BGR233_SIZE) {

    if (visdepth > 8) { /* shouldn't get here */
      fprintf(stderr,"Error: couldn't allocate BGR233 colours even though "
	      "depth is %d\n", visdepth);
      exit(1);
    }

    cmapSize = (1 << visdepth);

    for (i = 0; i < cmapSize; i++) {
      cmapEntry[i].pixel = i;
      exactBGR233[i] = False;
      shared[i] = False;
      usedAsNearest[i] = False;
    }

    XQueryColors(dpy, cmap, cmapEntry, cmapSize);

    /* mark all our exact BGR233 pixels */

    for (i = 0; i < BGR233_SIZE; i++) {
      if (BGR233ToPixel[i] != INVALID_PIXEL)
	exactBGR233[BGR233ToPixel[i]] = True;
    }

    if (appData.useSharedColours) {

      /* Try to find existing shared colours.  This is harder than it sounds
	 because XQueryColors doesn't tell us whether colours are shared,
	 private or unallocated.  What we do is go through the colormap and for
	 each pixel try to allocate exactly its RGB values.  If this returns a
	 different pixel then it's definitely either a private or unallocated
	 pixel, so no use to us.  If it returns us the same pixel again, then
	 it's likely that it's a shared colour - however, it is possible that
	 it was actually an unallocated pixel, which we've now allocated.  We
	 minimise this possibility by going through the pixels in reverse order
	 - this helps becuse the X server allocates new pixels from the lowest
	 number up, so it should only be a problem for the lowest unallocated
	 pixel.  Got that? */

      for (i = cmapSize-1; i >= 0; i--) {
	if (!exactBGR233[i] &&
	    XAllocColor(dpy, cmap, &cmapEntry[i])) {

	  if (cmapEntry[i].pixel == i) {

	    shared[i] = True; /* probably shared */

	  } else {

	    /* "i" is either unallocated or private.  We have now unnecessarily
	       allocated cmapEntry[i].pixel.  Free it. */

	    XFreeColors(dpy, cmap, &cmapEntry[i].pixel, 1, 0);
	  }
	}
      }
    }

    /* Now fill in the nearest colours */

    for (r = 0; r < 8; r++) {
      for (g = 0; g < 8; g++) {
	for (b = 0; b < 4; b++) {
	  if (BGR233ToPixel[(b<<6) | (g<<3) | r] == INVALID_PIXEL) {

	    unsigned long minDistance = ULONG_MAX;

	    for (i = 0; i < cmapSize; i++) {
	      if (exactBGR233[i] || shared[i]) {
		unsigned long distance
		  = (abs(cmapEntry[i].red - r * 65535 / 7)
		     + abs(cmapEntry[i].green - g * 65535 / 7)
		     + abs(cmapEntry[i].blue - b * 65535 / 3));

		if (distance < minDistance) {
		  minDistance = distance;
		  nearestPixel = i;
		}
	      }
	    }

	    BGR233ToPixel[(b<<6) | (g<<3) | r] = nearestPixel;
	    if (shared[nearestPixel] && !usedAsNearest[nearestPixel])
	      nSharedUsed++;
	    usedAsNearest[nearestPixel] = True;
	  }
	}
      }
    }

    /* Tidy up shared colours which we allocated but aren't going to use */

    for (i = 0; i < cmapSize; i++) {
      if (shared[i] && !usedAsNearest[i]) {
	  XFreeColors(dpy, cmap, (unsigned long *)&i, 1, 0);
      }
    }

    fprintf(stderr,"Using %d existing shared colours\n", nSharedUsed);
  }
}


/*
 * AllocateExactBGR233Colours() attempts to allocate each of the colours in the
 * BGR233 colour cube, stopping when an allocation fails.  The order it does
 * this in is such that we should get a fairly well spread subset of the cube,
 * however many allocations are made.  There's probably a neater algorithm for
 * doing this, but it's not obvious to me anyway.  The way this algorithm works
 * is:
 *
 * At each stage, we introduce a new value for one of the primaries, and
 * allocate all the colours with the new value of that primary and all previous
 * values of the other two primaries.  We start with r=0 as the "new" value
 * for r, and g=0, b=0 as the "previous" values of g and b.  So we get:
 *
 * New primary value   Previous values of other primaries   Colours allocated
 * -----------------   ----------------------------------   -----------------
 * r=0                 g=0       b=0                        r0 g0 b0
 * g=7                 r=0       b=0                        r0 g7 b0
 * b=3                 r=0       g=0,7                      r0 g0 b3
 *                                                          r0 g7 b3
 * r=7                 g=0,7     b=0,3                      r7 g0 b0
 * 		       		 			    r7 g0 b3
 * 							    r7 g7 b0
 *							    r7 g7 b3
 * g=3                 r=0,7     b=0,3                      r0 g3 b0
 *                                                          r0 g3 b3
 *                                                          r7 g3 b0
 *                                                          r7 g3 b3
 * ....etc.
 * */

static void
AllocateExactBGR233Colours()
{
  int rv[] = {0,7,3,5,1,6,2,4};
  int gv[] = {0,7,3,5,1,6,2,4};
  int bv[] = {0,3,1,2};
  int rn = 0;
  int gn = 1;
  int bn = 1;
  int ri, gi, bi;

  nBGR233ColoursAllocated = 0;

  while (1) {
    if (rn == 8)
      break;

    ri = rn;
    for (gi = 0; gi < gn; gi++) {
      for (bi = 0; bi < bn; bi++) {
	if (!AllocateBGR233Colour(rv[ri], gv[gi], bv[bi]))
	  return;
      }
    }
    rn++;

    if (gn == 8)
      break;

    gi = gn;
    for (ri = 0; ri < rn; ri++) {
      for (bi = 0; bi < bn; bi++) {
	if (!AllocateBGR233Colour(rv[ri], gv[gi], bv[bi]))
	  return;
      }
    }
    gn++;

    if (bn < 4) {

      bi = bn;
      for (ri = 0; ri < rn; ri++) {
	for (gi = 0; gi < gn; gi++) {
	  if (!AllocateBGR233Colour(rv[ri], gv[gi], bv[bi]))
	    return;
	}
      }
      bn++;
    }
  }
}


/*
 * AllocateBGR233Colour() attempts to allocate the given BGR233 colour as a
 * shared colormap entry, storing its pixel value in the BGR233ToPixel array.
 * r is from 0 to 7, g from 0 to 7 and b from 0 to 3.  It fails either when the
 * allocation fails or when we would exceed the number of colours specified in
 * the nColours resource.
 */

static Bool
AllocateBGR233Colour(int r, int g, int b)
{
  XColor c;

  if (nBGR233ColoursAllocated >= appData.nColours)
    return False;

  c.red = r * 65535 / 7;
  c.green = g * 65535 / 7;
  c.blue = b * 65535 / 3;

  if (!XAllocColor(dpy, cmap, &c))
    return False;

  BGR233ToPixel[(b<<6) | (g<<3) | r] = c.pixel;

  nBGR233ColoursAllocated++;

  return True;
}

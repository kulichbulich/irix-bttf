/*
 * jpeg_read_picture(): a faster way through libjpeg 6b for video in the browser's window.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Parts come from jdhuff.c, jddctmgr.c, jidctfst.c and jdmerge.c of the Independent JPEG Group's software, changed.
 * Copyright (C) 1991-1998, Thomas G. Lane. Its README has the conditions.
 *
 * MIPS III has no vector instructions, but its registers have 64 bits. Here each holds four 16-bit numbers, so the
 * inverse DCT works on four columns or rows at once and the colour conversion on four pixels. 16x16 pixels at a
 * time go straight into the picture. The pixels are exactly those of JDCT_IFAST without fancy upsampling.
 *
 * A register holds the numbers as one sum, a3 * 2^48 + a2 * 2^32 + a1 * 2^16 + a0. Whole registers can be added and
 * subtracted, even if some of the numbers are negative. Only before shifting or taking the numbers apart, adding
 * BIAS makes them all positive.
 */

#define JPEG_INTERNALS
#include "jinclude.h"
#include "jpeglib.h"
#include "jdhuff.h"

/* After jpeg_read_header(). TRUE: the picture is at out, as 32-bit words with red in the lowest byte, and only
   jpeg_destroy_decompress() is left to do. FALSE: nothing has happened, go on with jpeg_start_decompress(). */
extern boolean jpeg_read_picture JPP((j_decompress_ptr cinfo, char *out, long bytes_per_line));

#if defined(_MIPS_SIM) && _MIPS_SIM == 1	/* -32 has only 32-bit registers */

GLOBAL(boolean)
jpeg_read_picture (j_decompress_ptr cinfo, char *out, long bytes_per_line)
{
  return FALSE;
}

#else

typedef unsigned long long v4;
typedef unsigned int pixel;
typedef union { JCOEF c[DCTSIZE2]; v4 v[DCTSIZE2 / 4]; } coef_block;

typedef struct { v4 r, g, b; } offsets;		/* what the colour adds to the brightness of four pixels */

#define LOOK 10					/* bits that the tables look at */

/* For the next LOOK bits: value << 8 | run << 4 | bits to drop, if the code and the bits of its value are among
   them and the value has at most 7 bits. 0 otherwise. Value 0 with a run below 15 is the end of a block. */
typedef struct {
  boolean valid;
  UINT8 bits[17], huffval[256];			/* what it was made from */
  int symbols;
  INT32 maxcode[18], valoffset[17];		/* as in d_derived_tbl */
  short fast[1 << LOOK];
} tables;

typedef struct {
  struct jpeg_entropy_decoder pub;		/* its insufficient_data: the data ended too early */
  v4 bits;					/* the next bits of the data, from the upper end down */
  int left;					/* how many of them */
  int last_dc[3];
  unsigned int restarts_to_go;
  const tables *dc_table[3], *ac_table[3];
  short scale[3][DCTSIZE2];			/* the quantizers, with the factors of the inverse DCT */
  int used[6];					/* for each block, its coefficients' places (row * 8 + column) ORed */
  coef_block block[6];				/* four of brightness, then blue and red */
} reader;

#define ALL4(x) ((v4) (x) * 0x0001000100010001ULL)

/* A compiler may build each 64-bit constant from several instructions, every time. Loading it takes one.
   The pointer to them is volatile so that the compiler can't know the table. If it does, GCC builds them after all, and
   MIPSpro with -mips4 works out every limit below, needed or not, which takes a third longer on an R10000. */
#define CONSTANTS(X) \
  X(BIAS, ALL4(0x8000)) X(BIAS2, 2 * ALL4(0x8000)) X(BIAS4, 4 * ALL4(0x8000)) \
  X(EVEN, 0x0000FFFF0000FFFFULL) X(ODD, 0xFFFF0000FFFF0000ULL) X(UPPER, 0xFFFFFFFF00000000ULL) \
  X(GREY, ALL4(128 << 5)) X(GREY_1, ALL4(128 << 5) - ALL4(0x8000)) X(GREY_2, ALL4(128 << 5) - 2 * ALL4(0x8000)) \
  X(OUTSIDE, ALL4(0xE000)) X(HIGH, ALL4(0xFF00)) X(LOW, ALL4(0x00FF)) X(ONE, ALL4(1)) X(TO_TOP, ALL4(0x6000)) \
  X(D256, ALL4(256)) X(M106, ALL4(128 * 106)) X(M277, ALL4(0x8000) + ALL4(128 * 21)) \
  X(M362, ALL4(0x8000) + ALL4(128 * 106)) X(M473, 2 * ALL4(0x8000) - ALL4(128 * 39)) \
  X(M669, 3 * ALL4(0x8000) - ALL4(128 * 99)) \
  X(L7, 0x7F7F7F7F7F7F7F7FULL) X(ONE8, 0x0101010101010101ULL) X(H1, 0x8080808080808080ULL)
#define X(name, value) k##name,
enum { CONSTANTS(X) k_count };
#undef X
#define X(name, value) value,
static const v4 values[] = { CONSTANTS(X) 0 };
#undef X
static const v4 *volatile constants = values;
#define K(name) k[k##name]

/* ---- Reading the coefficients ---- */

/* The eight bytes at p, the first one at the upper end */
#if defined(__sgi) || defined(__MIPSEB__) || defined(__BIG_ENDIAN__)
#ifdef __GNUC__
typedef struct { v4 v; } __attribute__((packed, may_alias)) anywhere;
#else
#pragma pack(1)
typedef struct { v4 v; } anywhere;
#pragma pack(0)
#endif
#define EIGHT_BYTES(p) (((const anywhere *) (p))->v)
#else				/* for tests on a PC */
typedef struct { v4 v; } __attribute__((packed, may_alias)) anywhere;
#define EIGHT_BYTES(p) __builtin_bswap64(((const anywhere *) (p))->v)
#endif

/* Not 0 if a byte of w is 0xFF: only then its lower seven bits + 1 reach the upper bit, and that bit is set. */
#define HAS_FF(w) ((((w) & K(L7)) + K(ONE8)) & (w) & K(H1))

static tables cache[2][NUM_HUFF_TBLS];	/* video brings the same tables with every picture */

LOCAL(const tables *)
get_tables (j_decompress_ptr cinfo, boolean dc, int number)
{
  JHUFF_TBL *source = NULL;
  d_derived_tbl *d = NULL;
  tables *t;
  int p, l, i, code, rest;

  if (number >= 0 && number < NUM_HUFF_TBLS)
    source = dc ? cinfo->dc_huff_tbl_ptrs[number] : cinfo->ac_huff_tbl_ptrs[number];
  if (source == NULL) {
    jpeg_make_d_derived_tbl(cinfo, dc, number, &d);	/* reports the error */
    return NULL;
  }
  t = &cache[dc ? 0 : 1][number];	/* only the symbols that have a code count: the rest of huffval is anything */
  if (t->valid && memcmp(t->bits, source->bits, SIZEOF(t->bits)) == 0 &&
      memcmp(t->huffval, source->huffval, t->symbols) == 0)
    return t;

  t->valid = FALSE;
  jpeg_make_d_derived_tbl(cinfo, dc, number, &d);	/* checks the table too */
  MEMCOPY(t->bits, source->bits, SIZEOF(t->bits));
  MEMCOPY(t->huffval, source->huffval, SIZEOF(t->huffval));
  MEMCOPY(t->maxcode, d->maxcode, SIZEOF(t->maxcode));
  MEMCOPY(t->valoffset, d->valoffset, SIZEOF(t->valoffset));
  MEMZERO(t->fast, SIZEOF(t->fast));
  for (t->symbols = 0, l = 1; l <= 16; l++)
    t->symbols += t->bits[l];
  for (p = 0, code = 0, l = 1; l <= LOOK; l++, code <<= 1)
    for (i = 0; i < t->bits[l]; i++, p++, code++) {
      int symbol = t->huffval[p], size = dc ? symbol : symbol & 15, run = dc ? 0 : symbol >> 4;
      if (l + size > LOOK || size > 7)
	continue;
      for (rest = 0; rest < 1 << (LOOK - l); rest++) {
	int value = 0;
	if (size) {
	  value = rest >> (LOOK - l - size);
	  if (value < 1 << (size - 1))
	    value += 1 - (1 << size);
	} else if (run != 15)
	  run = 0;
	t->fast[code << (LOOK - l) | rest] = (short) (value << 8 | run << 4 | (l + size));
      }
    }
  t->valid = TRUE;
  return t;
}

typedef struct {		/* where the reader is in the data */
  v4 bits;
  int left;
  const JOCTET *next, *last;	/* last: from here on fewer than eight bytes are left, or NULL when no more may be taken */
  size_t bytes;
  const JOCTET *next_;	/* where `bytes` was counted */
} place;

/* Byte by byte, as jpeg_fill_bit_buffer() does it: near the end of the data, and where a byte is 0xFF. */
LOCAL(void)
fill_slowly (j_decompress_ptr cinfo, place *at)
{
  struct jpeg_source_mgr *src = cinfo->src;
  const JOCTET *next = at->next;
  size_t bytes = at->bytes;
  v4 bits = at->bits;
  int left = at->left, c;

  if (left < 0) {		/* more bits were used than the data has; they were zero */
    if (! cinfo->entropy->insufficient_data) {
      WARNMS(cinfo, JWRN_HIT_MARKER);
      cinfo->entropy->insufficient_data = TRUE;
    }
    left = 0;
  }
  if (cinfo->unread_marker == 0) {
    while (left <= 56) {
#define NEXT_BYTE \
      if (bytes == 0) { \
	if (! (*src->fill_input_buffer) (cinfo)) \
	  ERREXIT(cinfo, JERR_CANT_SUSPEND); \
	next = src->next_input_byte; bytes = src->bytes_in_buffer; \
      } \
      bytes--; c = GETJOCTET(*next++);
      NEXT_BYTE
      if (c == 0xFF) {
	do {
	  NEXT_BYTE
	} while (c == 0xFF);
	if (c == 0)
	  c = 0xFF;
	else {
	  cinfo->unread_marker = c;
	  break;
	}
      }
      bits |= (v4) c << (56 - left);
      left += 8;
    }
  }
  at->bits = bits; at->left = left; at->next = next; at->bytes = bytes;
  at->last = cinfo->unread_marker == 0 && bytes >= 8 ? next + (bytes - 8) : NULL;
}

/* A code that the table has no entry for, as jpeg_huff_decode() finds it: symbol << 8 | number of bits */
LOCAL(int)
long_code (j_decompress_ptr cinfo, const tables *t, v4 bits)
{
  int l = 1;
  INT32 code = (INT32) (bits >> 63);

  while (code > t->maxcode[l]) {
    l++;
    code = (INT32) (bits >> (64 - l));
  }
  if (l > 16) {
    WARNMS(cinfo, JWRN_HUFF_BAD_CODE);
    return l;
  }
  return t->huffval[(int) (code + t->valoffset[l])] << 8 | l;
}

LOCAL(void)
restart (j_decompress_ptr cinfo, reader *r)
{
  if (r->left > 0)
    cinfo->marker->discarded_bytes += r->left / 8;
  r->bits = 0;
  r->left = 0;
  if (! (*cinfo->marker->read_restart_marker) (cinfo))
    ERREXIT(cinfo, JERR_CANT_SUSPEND);
  r->last_dc[0] = r->last_dc[1] = r->last_dc[2] = 0;
  r->restarts_to_go = cinfo->restart_interval;
  if (cinfo->unread_marker == 0)
    r->pub.insufficient_data = FALSE;
}

/* The next six blocks, already multiplied by the quantizers. They have to be zero before. */
LOCAL(void)
read_blocks (j_decompress_ptr cinfo, reader *r)
{
  const v4 *k = constants;
  register v4 bits, w;
  register int left;
  register const JOCTET *next, *last;
  place at;
  int n;

  if (cinfo->restart_interval) {
    if (r->restarts_to_go == 0)
      restart(cinfo, r);
    r->restarts_to_go--;
  }
  for (n = 0; n < 6; n++)
    r->used[n] = 0;
  if (r->pub.insufficient_data)
    return;

  bits = r->bits; left = r->left;
  next = cinfo->src->next_input_byte; at.bytes = cinfo->src->bytes_in_buffer;
  last = cinfo->unread_marker == 0 && at.bytes >= 8 ? next + (at.bytes - 8) : NULL;

/* At least 32 bits afterwards, unless the data end: the longest code and its value need that many. */
#define FILL \
  if (left < 32) { \
    if (next <= last && (w = EIGHT_BYTES(next), !HAS_FF(w))) { \
      bits |= w >> left; next += (63 - left) >> 3; left |= 56; \
    } else { \
      if (last != NULL) at.bytes -= next - at.next_; \
      at.bits = bits; at.left = left; at.next = next; \
      fill_slowly(cinfo, &at); \
      bits = at.bits; left = at.left; next = at.next; last = at.last; at.next_ = next; \
    } \
  }
#define DROP(n) bits <<= (n); left -= (n);

  at.next_ = next;
  for (n = 0; n < 6; n++) {
    int ci = n < 4 ? 0 : n - 3, used = 0;
    JCOEF *block = r->block[n].c;
    const short *scale = r->scale[ci];
    const tables *dctbl = r->dc_table[ci], *actbl = r->ac_table[ci];
    register int s, i, b, e;

    FILL
    e = dctbl->fast[bits >> (64 - LOOK)];
    b = e & 15;
    if (b) {
      DROP(b)
      s = e >> 8;
    } else {
      s = long_code(cinfo, dctbl, bits);
      b = s & 255; s >>= 8;
      DROP(b)
      if (s) {
	b = (int) (bits >> (64 - s));
	DROP(s)
	s = b < (1 << (s - 1)) ? b - (1 << s) + 1 : b;
      }
    }
    s += r->last_dc[ci];
    r->last_dc[ci] = s;
    block[0] = (JCOEF) ((JCOEF) s * scale[0]);

    for (i = 1; i < DCTSIZE2; i++) {
      FILL
      e = actbl->fast[bits >> (64 - LOOK)];
      b = e & 15;
      if (b) {
	DROP(b)
	s = e >> 8;
	b = (e >> 4) & 15;
	if (s == 0) {
	  if (b != 15)
	    break;		/* the end of the block */
	  i += 15;
	  continue;
	}
	i += b;
      } else {
	s = long_code(cinfo, actbl, bits);
	b = s & 255;
	DROP(b)
	s >>= 8;
	b = s >> 4;
	s &= 15;
	if (s == 0) {
	  if (b != 15)
	    break;
	  i += 15;
	  continue;
	}
	i += b;
	b = (int) (bits >> (64 - s));
	DROP(s)
	s = b < (1 << (s - 1)) ? b - (1 << s) + 1 : b;
      }
      b = jpeg_natural_order[i];	/* has extra entries for an i that is too large */
      used |= b;
      block[b] = (JCOEF) (s * scale[b]);
    }
    r->used[n] = used;
  }

  if (last != NULL)
    at.bytes -= next - at.next_;
  if (left < 0 && ! r->pub.insufficient_data) {
    WARNMS(cinfo, JWRN_HIT_MARKER);
    r->pub.insufficient_data = TRUE;
  }
  r->bits = bits; r->left = left;
  cinfo->src->next_input_byte = next; cinfo->src->bytes_in_buffer = at.bytes;
}

/* ---- The inverse DCT of jidctfst.c for four columns or rows at once ---- */

/*
 * r = x * c / 256, rounded down, for u = x + BIAS; r has no BIAS.
 * x is 256 * h + l with l from 0 to 255, so the result is h * c + l * c / 256. For a c below 256 both products fit into
 * 16 bits, and the four numbers can stay in one register. The larger factors are taken apart first:
 * 277 = 256 + 21, 362 = 256 + 106, 473 = 512 - 39, 669 = 768 - 99. What is subtracted has to be rounded up.
 */
#define X3(x) ((x) + ((x) << 1))
#define X5(x) ((x) + ((x) << 2))
#define X21(x) (X5(x) + ((x) << 4))
#define X39(x) ((X5(x) << 3) - (x))
#define X99(x) (X3(x) + (X3(x) << 5))
#define X106(x) ((X5(x) + (X5(x) << 3) + ((x) << 3)) << 1)
#define PARTS(u) v4 h_ = ((u) >> 8) & K(LOW), l_ = (u) & K(LOW);		/* h has 128 added */
#define DOWN(TIMES) (TIMES(h_) + ((TIMES(l_) >> 8) & K(LOW)))
#define UP(TIMES) (TIMES(h_) + (((TIMES(l_) + K(LOW)) >> 8) & K(LOW)))
#define BY_106(r, u) { PARTS(u) r = DOWN(X106) - K(M106); }			/* 0.414213562 */
#define BY_277(r, u) { PARTS(u) r = DOWN(X21) + (u) - K(M277); }		/* 1.082392200 */
#define BY_362(r, u) { PARTS(u) r = DOWN(X106) + (u) - K(M362); }		/* 1.414213562 */
#define BY_473(r, u) { PARTS(u) r = ((u) << 1) - UP(X39) - K(M473); }		/* 1.847759065 */
#define BY_669N(r, u) { PARTS(u) r = DOWN(X99) - X3(u) + K(M669); }		/* -2.613125930 */
#define BY_669(r, u) { PARTS(u) r = X3(u) - UP(X99) - K(M669); }

/*
 * o0..o7 = the inverse DCT of a0..a7, which have BIAS. IDCT2 and IDCT4 are for when the others are zero.
 * t is a0 with what the results shall have added; t and s of IDCT8 are a0 + a4 and a0 - a4.
 */
#define ODD_END \
    t6 = t12 - t7; t5 = t11 - t6; t4 = t10 + t5; \
    o0 = e0 + t7; o7 = e0 - t7; o1 = e1 + t6; o6 = e1 - t6; \
    o2 = e2 + t5; o5 = e2 - t5; o4 = e3 + t4; o3 = e3 - t4;

#define IDCT2(t) \
  { v4 t4, t5, t6, t7, t10, t11, t12, e0 = t, e1 = e0, e2 = e0, e3 = e0; \
    t7 = a1 - K(BIAS); \
    BY_362(t11, a1) BY_473(t12, a1) BY_277(t10, a1) t10 -= t12; \
    ODD_END }

#define IDCT4(t) \
  { v4 t0 = t, t4, t5, t6, t7, t10, t11, t12, e0, e1, e2, e3, z_ = a2 - K(BIAS); \
    BY_106(t12, a2) \
    e0 = t0 + z_; e3 = t0 - z_; e1 = t0 + t12; e2 = t0 - t12; \
    t7 = a1 + a3 - K(BIAS2); \
    z_ = a1 - a3 + K(BIAS); \
    BY_362(t11, z_) BY_473(t12, z_) \
    BY_277(t10, a1) t10 -= t12; \
    BY_669(z_, a3) t12 += z_; \
    ODD_END }

#define IDCT8(t, s) \
  { v4 t0 = t, t1 = s, t4, t5, t6, t7, t10, t11, t12, e0, e1, e2, e3, z10, z11, z12, z13; \
    t7 = a2 + a6 - K(BIAS2); z10 = a2 - a6 + K(BIAS); \
    BY_362(t12, z10) t12 -= t7; \
    e0 = t0 + t7; e3 = t0 - t7; e1 = t1 + t12; e2 = t1 - t12; \
    z13 = a5 + a3; z10 = a5 - a3; z11 = a1 + a7; z12 = a1 - a7 + K(BIAS); \
    t7 = z11 + z13 - K(BIAS4); \
    z11 = z11 - z13 + K(BIAS); BY_362(t11, z11) \
    z11 = z10 + z12; BY_473(z13, z11) \
    BY_277(t10, z12) t10 -= z13; \
    z10 += K(BIAS); BY_669N(t12, z10) t12 += z13; \
    ODD_END }

/* Rows a..d of four numbers become columns. The upper end of a register is what memory has first on an SGI. */
#define TURN_(a, b, c, d, o3, o2, o1, o0) \
  { v4 b_ = (b) >> 16, d_ = (d) >> 16, h_, l_, H_, L_; \
    h_ = ((((a) >> 16) & K(EVEN)) << 16) | (b_ & K(EVEN)); l_ = (((a) & K(EVEN)) << 16) | ((b) & K(EVEN)); \
    H_ = ((((c) >> 16) & K(EVEN)) << 16) | (d_ & K(EVEN)); L_ = (((c) & K(EVEN)) << 16) | ((d) & K(EVEN)); \
    o3 = (h_ >> 32 << 32) | (H_ >> 32); o1 = (h_ << 32) | (H_ << 32 >> 32); \
    o2 = (l_ >> 32 << 32) | (L_ >> 32); o0 = (l_ << 32) | (L_ << 32 >> 32); }
#if defined(__sgi) || defined(__MIPSEB__) || defined(__BIG_ENDIAN__)
#define FIRST 0			/* the row of the number at the upper end */
#define NEXT bytes_per_line	/* from there to the row of the number below it */
#define TURN(a, b, c, d, w, x, y, z) TURN_(a, b, c, d, w, x, y, z)
#else				/* for tests on a PC */
#define FIRST 3
#define NEXT (-bytes_per_line)
#define TURN(a, b, c, d, w, x, y, z) TURN_(d, c, b, a, z, y, x, w)
#endif

/* Limit x, 32 times a sample, to 0..8191. */
#define LIMIT(x) \
  { v4 f_ = (x) + K(BIAS), m_ = (f_ >> 15) & K(ONE); \
    m_ = (m_ << 16) - m_; f_ = (f_ ^ K(BIAS)) & m_; \
    m_ = ((f_ + K(TO_TOP)) >> 15) & K(ONE); x = f_ | ((m_ << 16) - m_); }

/* Both passes. SINK gets o0..o7, the columns: four rows in each, 32 times too large. */
#define BLOCK_VARS \
  const v4 *k = constants, *in = block->v; \
  int n; \
  v4 a0, a1, a2, a3, a4, a5, a6, a7, o0, o1, o2, o3, o4, o5, o6, o7, work[16], *w = work;
#define IN(n) (in[n] ^ K(BIAS))
#define INVERSE_DCT(SINK) \
  for (;;) {			/* four columns, and the other four if they have coefficients */ \
    a0 = IN(0); a1 = IN(2); \
    if (!(used & 0x30)) IDCT2(a0) \
    else { \
      a2 = IN(4); a3 = IN(6); \
      if (!(used & 0x20)) IDCT4(a0) \
      else { \
	a4 = IN(8); a5 = IN(10); a6 = IN(12); a7 = IN(14); \
	IDCT8(a0 + a4 - K(BIAS), a0 - a4 + K(BIAS)) \
      } \
    } \
    TURN(o0, o1, o2, o3, w[0], w[1], w[2], w[3]) \
    TURN(o4, o5, o6, o7, w[8], w[9], w[10], w[11]) \
    if (!(used & 4) || w != work) break; \
    w += 4; in++; \
  } \
  for (w = work, n = 0; n < 2; n++, w += 8) {	/* four rows, and the other four */ \
    a0 = w[0]; a1 = w[1]; \
    if (!(used & 6)) IDCT2(a0 + K(GREY_1)) \
    else { \
      a2 = w[2]; a3 = w[3]; \
      if (!(used & 4)) IDCT4(a0 + K(GREY_1)) \
      else { \
	a4 = w[4]; a5 = w[5]; a6 = w[6]; a7 = w[7]; \
	IDCT8(a0 + a4 + K(GREY_2), a0 - a4 + K(GREY)) \
      } \
    } \
    if ((o0 | o1 | o2 | o3 | o4 | o5 | o6 | o7) & K(OUTSIDE)) { \
      LIMIT(o0) LIMIT(o1) LIMIT(o2) LIMIT(o3) LIMIT(o4) LIMIT(o5) LIMIT(o6) LIMIT(o7) \
    } \
    SINK \
  }

/* The sample of a block that has only its first coefficient */
LOCAL(unsigned int)
flat (const coef_block *block)
{
  int y = (block->c[0] >> 5) + 128;
  return y < 0 ? 0 : y > 255 ? 255 : y;
}

/* ---- Colours ---- */

/* Upper half: blue or red + 256, twice in 16 bits. Lower half: a share of green * 2^16; both shares have 256 added. */
static v4 blue_table[256], red_table[256];
static int have_tables = 0;

LOCAL(void)
make_tables (void)
{
  int i;
  for (i = 0; i < 256; i++) {
    int x = i - 128;
    v4 b = (v4) (((116130 * x + 32768) >> 16) + 256), r = (v4) (((91881 * x + 32768) >> 16) + 256);
    blue_table[i] = (b << 16 | b) << 32 | (unsigned int) (-22554 * x + 32768 + (128 << 16));
    red_table[i] = (r << 16 | r) << 32 | (unsigned int) (-46802 * x + (128 << 16));
  }
  have_tables = 1;
}

/* Numbers n+1 and n of cb and cr, 32 times a sample, give the offsets for four rows of pixels. */
#define ENTRY(table, x, n) (*(const v4 *) ((const char *) (table) + (((x) >> ((n) * 16 + 2)) & 0x7F8)))
#define OFFSETS(o, cb, cr, n) \
  { v4 b1 = ENTRY(blue_table, cb, n + 1), b0 = ENTRY(blue_table, cb, n), \
      r1 = ENTRY(red_table, cr, n + 1), r0 = ENTRY(red_table, cr, n), g_; \
    (o).b = (b1 & K(UPPER)) + (b0 >> 32) - K(D256); (o).r = (r1 & K(UPPER)) + (r0 >> 32) - K(D256); \
    g_ = ((b1 + r1) << 32) | ((b0 + r0) << 32 >> 32); g_ = (g_ >> 16) & K(EVEN); (o).g = g_ + (g_ << 16) - K(D256); }

#define TO_255(x) \
  { v4 f_ = (x) + K(BIAS), m_ = (f_ >> 15) & K(ONE); \
    m_ = (m_ << 16) - m_; f_ = (f_ ^ K(BIAS)) & m_; \
    m_ = (f_ >> 8) & K(ONE); x = (f_ | ((m_ << 8) - m_)) & K(LOW); }

/* red, green and blue of four pixels, for brightness y */
#define COLOUR(y) \
  red = (y) + q->r; green = (y) + q->g; blue = (y) + q->b; \
  if ((red | green | blue) & K(HIGH)) { TO_255(red) TO_255(green) TO_255(blue) }

/* The columns of a colour block: c[0..7] for the first four rows, c[8..15] for the others */
LOCAL(void)
read_colour (const coef_block *block, int used, v4 *c)
{
  BLOCK_VARS

  if (used == 0) {
    o0 = ALL4(flat(block) << 5);
    for (n = 0; n < 16; n++)
      c[n] = o0;
    return;
  }
#define KEEP c[0] = o0; c[1] = o1; c[2] = o2; c[3] = o3; c[4] = o4; c[5] = o5; c[6] = o6; c[7] = o7; c += 8;
  INVERSE_DCT(KEEP)
}

/* Draw 8x8 pixels. q goes on by step for each two columns, and by eight steps for four rows. */
LOCAL(void)
draw_block (const coef_block *block, int used, char *out, long bytes_per_line, const offsets *q, int step)
{
  BLOCK_VARS
  v4 y, red, green, blue;
  pixel *p3, *p2, *p1, *p0;	/* the rows of the four numbers in a register */
#define ROWS \
  p3 = (pixel *) (out + FIRST * bytes_per_line); p2 = (pixel *) ((char *) p3 + NEXT); \
  p1 = (pixel *) ((char *) p2 + NEXT); p0 = (pixel *) ((char *) p1 + NEXT);

  if (used == 0) {
    pixel p;
    int i;
    y = ALL4(flat(block));
    if (step == 0) {		/* one colour */
      COLOUR(y)
      p = (pixel) ((red & 255) | (green & 255) << 8 | (blue & 255) << 16);
      for (n = 0; n < 8; n++, out += bytes_per_line) {
	p0 = (pixel *) out;
	p0[0] = p; p0[1] = p; p0[2] = p; p0[3] = p; p0[4] = p; p0[5] = p; p0[6] = p; p0[7] = p;
      }
      return;
    }
    for (n = 0; n < 2; n++, q += 4, out += 4 * bytes_per_line) {
      ROWS
      for (i = 0; i < 8; i += 2, q++) {
	COLOUR(y)
	red |= green << 8; red = (red & K(EVEN)) | ((blue << 16) & K(ODD));
	p = (pixel) (red >> 32); p3[i] = p; p3[i+1] = p; p2[i] = p; p2[i+1] = p;
	p = (pixel) red; p1[i] = p; p1[i+1] = p; p0[i] = p; p0[i+1] = p;
      }
    }
    return;
  }

#define COLUMN(o, x) \
  y = ((o) >> 5) & K(LOW); \
  COLOUR(y) \
  red |= green << 8; \
  y = ((red >> 16) & K(EVEN)) | (blue & K(ODD)); red = (red & K(EVEN)) | ((blue << 16) & K(ODD)); \
  p3[x] = (pixel) (y >> 32); p1[x] = (pixel) y; p2[x] = (pixel) (red >> 32); p0[x] = (pixel) red;
#define DRAW \
  { const offsets *row = q; \
    ROWS \
    COLUMN(o0, 0) COLUMN(o1, 1) q += step; COLUMN(o2, 2) COLUMN(o3, 3) q += step; \
    COLUMN(o4, 4) COLUMN(o5, 5) q += step; COLUMN(o6, 6) COLUMN(o7, 7) q = row + 8 * step; \
    out += 4 * bytes_per_line; }
  INVERSE_DCT(DRAW)
}

LOCAL(void)
draw_16x16 (const reader *r, char *out, long bytes_per_line)
{
  const v4 *k = constants;
  offsets q[4][8];		/* for four rows and two columns each */
  int step = 0;

  if ((r->used[4] | r->used[5]) == 0) {
    v4 cb = (v4) (flat(&r->block[4]) << 5) * 0x10001, cr = (v4) (flat(&r->block[5]) << 5) * 0x10001;
    OFFSETS(q[0][0], cb, cr, 0)
  } else {
    v4 cb[16], cr[16];
    int i;
    read_colour(&r->block[4], r->used[4], cb);
    read_colour(&r->block[5], r->used[5], cr);
    for (i = 0; i < 16; i++) {
      offsets *o = &q[i >> 3 << 1][i & 7];
      OFFSETS(o[FIRST ? 8 : 0], cb[i], cr[i], 2)
      OFFSETS(o[FIRST ? 0 : 8], cb[i], cr[i], 0)
    }
    step = 1;
  }
  draw_block(&r->block[0], r->used[0], out, bytes_per_line, q[0], step);
  draw_block(&r->block[1], r->used[1], out + 32, bytes_per_line, q[0] + 4 * step, step);
  out += 8 * bytes_per_line;
  draw_block(&r->block[2], r->used[2], out, bytes_per_line, q[0] + 16 * step, step);
  draw_block(&r->block[3], r->used[3], out + 32, bytes_per_line, q[0] + 20 * step, step);
}

/* ---- The whole picture ---- */

/* The usual kind, with one colour for 2x2 pixels, and all three components together */
LOCAL(boolean)
can_read (j_decompress_ptr cinfo)
{
  int ci;

  if (cinfo->num_components != 3 || cinfo->comps_in_scan != 3 || cinfo->jpeg_color_space != JCS_YCbCr ||
      cinfo->data_precision != 8 || cinfo->progressive_mode || cinfo->arith_code ||
      cinfo->Ss != 0 || cinfo->Se != DCTSIZE2-1 || cinfo->Ah != 0 || cinfo->Al != 0)
    return FALSE;
  for (ci = 0; ci < 3; ci++) {
    jpeg_component_info *c = cinfo->cur_comp_info[ci];
    if (c != &cinfo->comp_info[ci] || c->h_samp_factor != (ci ? 1 : 2) || c->v_samp_factor != (ci ? 1 : 2) ||
	c->quant_tbl_no < 0 || c->quant_tbl_no >= NUM_QUANT_TBLS || cinfo->quant_tbl_ptrs[c->quant_tbl_no] == NULL)
      return FALSE;
  }
  return TRUE;
}

GLOBAL(boolean)
jpeg_read_picture (j_decompress_ptr cinfo, char *out, long bytes_per_line)
{
  static const short factors[DCTSIZE2] = {	/* cos(k * PI / 16) * sqrt(2) for row and column, * 2^14 */
    16384, 22725, 21407, 19266, 16384, 12873,  8867,  4520,
    22725, 31521, 29692, 26722, 22725, 17855, 12299,  6270,
    21407, 29692, 27969, 25172, 21407, 16819, 11585,  5906,
    19266, 26722, 25172, 22654, 19266, 15137, 10426,  5315,
    16384, 22725, 21407, 19266, 16384, 12873,  8867,  4520,
    12873, 17855, 16819, 15137, 12873, 10114,  6967,  3552,
     8867, 12299, 11585, 10426,  8867,  6967,  4799,  2446,
     4520,  6270,  5906,  5315,  4520,  3552,  2446,  1247
  };
  int width = cinfo->image_width, height = cinfo->image_height, x, y, i, ci;
  reader *r;

  if (!can_read(cinfo))
    return FALSE;
  if (!have_tables)
    make_tables();

  r = (reader *) (*cinfo->mem->alloc_small) ((j_common_ptr) cinfo, JPOOL_IMAGE, SIZEOF(reader));
  MEMZERO(r, SIZEOF(reader));
  cinfo->entropy = &r->pub;
  r->restarts_to_go = cinfo->restart_interval;
  for (ci = 0; ci < 3; ci++) {
    jpeg_component_info *c = cinfo->cur_comp_info[ci];
    JQUANT_TBL *quant = cinfo->quant_tbl_ptrs[c->quant_tbl_no];
    r->dc_table[ci] = get_tables(cinfo, TRUE, c->dc_tbl_no);
    r->ac_table[ci] = get_tables(cinfo, FALSE, c->ac_tbl_no);
    for (i = 0; i < DCTSIZE2; i++)
      r->scale[ci][i] = (short) (((INT32) quant->quantval[i] * factors[i] + (1 << 11)) >> 12);
  }

  for (y = 0; y < height; y += 16, out += 16 * bytes_per_line)
    for (x = 0; x < width; x += 16) {
      read_blocks(cinfo, r);
      if (x + 16 <= width && y + 16 <= height)
	draw_16x16(r, out + x * 4, bytes_per_line);
      else {			/* the picture has only a part of it */
	pixel part[16][16];
	int w = width - x < 16 ? width - x : 16, h = height - y < 16 ? height - y : 16;
	draw_16x16(r, (char *) part, (long) SIZEOF(part[0]));
	for (i = 0; i < h; i++)
	  MEMCOPY(out + i * bytes_per_line + x * 4, part[i], w * 4);
      }
      for (i = 0; i < 6; i++) {		/* zero again what was written: the rows, as `used` tells */
	v4 *v = r->block[i].v;
	int used = r->used[i];
	v[0] = 0; v[1] = 0;
	if (used & 0x38) {
	  v[2] = 0; v[3] = 0;
	  if (used & 0x30) {
	    v[4] = 0; v[5] = 0; v[6] = 0; v[7] = 0;
	    if (used & 0x20) {
	      v[8] = 0; v[9] = 0; v[10] = 0; v[11] = 0; v[12] = 0; v[13] = 0; v[14] = 0; v[15] = 0;
	    }
	  }
	}
      }
    }
  return TRUE;
}

#endif

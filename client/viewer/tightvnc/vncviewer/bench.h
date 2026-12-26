/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (C) 2026 littlejackal */
/* Test instrumentation: with VNCSTAT set, prints one line a second while updates arrive:
   unix time, updates, rectangles, bytes read, user+system CPU microseconds */
#include <sys/time.h>
#include <sys/resource.h>
static int bn, brects; extern unsigned long rfbBytes;
static void BenchUpdate(void)
{
  static int on = -1; static double last, lastcpu;
  struct timeval t; struct rusage r; double now, cpu;
  if (on < 0) on = getenv("VNCSTAT") != NULL;
  if (!on) return;
  bn++;
  gettimeofday(&t, NULL); now = t.tv_sec + t.tv_usec / 1e6;
  if (now - last < 1.0) return;
  getrusage(RUSAGE_SELF, &r);
  cpu = r.ru_utime.tv_sec * 1e6 + r.ru_utime.tv_usec + r.ru_stime.tv_sec * 1e6 + r.ru_stime.tv_usec;
  if (last > 0) { fprintf(stderr, "STAT %.2f dt %.3f upd %d rects %d bytes %lu cpu_us %.0f\n", now, now - last, bn, brects, rfbBytes, cpu - lastcpu); fflush(stderr); }
  last = now; lastcpu = cpu; bn = brects = 0; rfbBytes = 0;
}

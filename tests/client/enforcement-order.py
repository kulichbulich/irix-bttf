# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
# usage: enforcement-order.py TIMES, for a minute at most
# In the browser's container: for each time that the orange page shows, for how many ms encryption had been on, or PLAIN.
import os
import sys
import time

from Xlib import X, display

root = display.Display(":1").screen().root
now = os.open("/home/browser/.config/bttf-sites/now", os.O_RDONLY)
since, shown, left, end = None, False, int(sys.argv[1]), time.monotonic() + 60
while left and time.monotonic() < end:
    # The picture first: a byte that changes in between then counts as too late only if it is.
    pixel = root.get_image(500, 600, 1, 1, X.ZPixmap, 0xffffffff).data[:3]
    if os.pread(now, 1, 0) != b"1":
        since = None
    elif since is None:
        since = time.monotonic()
    if pixel == b"\0\x80\xff" and not shown:
        print("PLAIN" if since is None else round((time.monotonic() - since) * 1000) or "PLAIN", flush=True)
        left -= 1
    shown = pixel == b"\0\x80\xff"
    time.sleep(0.001)

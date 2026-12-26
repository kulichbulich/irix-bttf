# Where this source is from

TigerVNC 1.15.0, from https://github.com/TigerVNC/tigervnc/archive/refs/tags/v1.15.0.tar.gz (tag `v1.15.0`). SHA-256 of the archive:
`7f231906801e89f09a212e86701f3df1722e36767d6055a4e619390570548537`. The files are the same as in Debian 13's
`tigervnc_1.15.0+dfsg.orig.tar.xz`. Licence: GPL, version 2 or later: `LICENCE.TXT`.

Left out, because the server doesn't need them: `.github/`, `contrib/`, `doc/`, `java/`, `media/`, `po/`, `release/`,
`tests/`, `vncviewer/` and `win/`.

The X server's source isn't here. It comes from Debian's package `xorg-server-source` at each build, so its security fixes come
with it. TigerVNC's own don't come by themselves any more: before each server release, look at
https://github.com/TigerVNC/tigervnc/releases and https://github.com/TigerVNC/tigervnc/security/advisories.
Checked on 2026-12-24: the only security fix since 1.15.0 is for `x0vncserver`, which we don't build.

## What we changed

Every file that we changed says so in its first line. When you change another one, add the same line. To see all changes, unpack
the original and compare: `diff -ru tigervnc-1.15.0 server/tigervnc`.

| Change | Files in `common/rfb/`, unless they say otherwise |
|---|---|
| Scrolling is sent as a copy | `ComparingUpdateTracker` |
| JPEG only for moving pictures | `EncodeManager` |
| An exact picture when they stop | `VNCSConnectionST` |
| No part of a copy is sent, which left wrong pixels | `UpdateTracker`, `VNCSConnectionST` |
| Two-colour pointers without loose dots | `Cursor` |
| Copied text gets through, marked as copied or only selected | `SMsgWriter`, `unix/xserver/hw/vnc/vncExtInit`, `vncSelection` |
| Many mouse movements can't fill up the input queue. Red Hat's fix, which Debian has too | `unix/xserver/hw/vnc/vncInput` |
| The build skips the parts that we left out | `CMakeLists.txt` |

Debian's other changes aren't needed here: they are for `x0vncserver`, the viewer, starting from inetd, and a password file that
can become unreadable.

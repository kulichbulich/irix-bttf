# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
# Build the viewer and the encrypted connection first, each with its own build-irix.sh. Then, here on the SGI:
# make VIEWER=viewer's-build-folder SECURE=folder-of-secure.o
# -mips3 runs on every machine from the R4000 up, and an O2 or Octane too.
# Keep -O1: at -O2, MIPSpro 7.4.4m gets the signing code wrong.
CC = cc
CFLAGS = -n32 -mips3 -O1 -I$(SECURE)
VIEWER = viewer
SECURE = ../server/secure
LIBS = $(VIEWER)/lib/libviewer.a $(VIEWER)/lib/libjpeg4.a $(VIEWER)/lib/libz.a
OBJECTS = bttf-client.o files.o window.o settings.o sites.o downloads.o
CRYPTO = $(SECURE)/secure.o $(SECURE)/cipher.o $(SECURE)/monocypher.o

bttf: $(OBJECTS) $(CRYPTO) $(LIBS)
	$(CC) $(CFLAGS) -o bttf $(OBJECTS) $(CRYPTO) $(LIBS) -lXm -lXmu -lXt -lXext -lX11 -lm

window.o sites.o: sites.h
bttf-client.o files.o window.o downloads.o: files.h
window.o downloads.o: downloads.h
bttf-client.o window.o settings.o: config.h

clean:
	rm -f bttf $(OBJECTS)

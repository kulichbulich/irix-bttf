#!/bin/sh
# Builds secure.o, cipher.o and monocypher.o on IRIX with MIPSpro, in this folder, and tries them.
# usage: ABI="-n32 -mips3" ./build-irix.sh
# Monocypher is C99. The o32 compilers don't know that, but the C++ one takes it, with two small helps.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -e
ABI=${ABI:-"-n32 -mips3"}
rm -f *.o; cp monocypher/monocypher.? .
case "$ABI" in
-32*)
	mkdir -p compat
	echo '#include <inttypes.h>
#include <stddef.h>' > compat/stdint.h
	# "for (int i..." must end with its loop.
	cc $ABI -O2 -Olimit 5000 -c cipher.c
	for f in secure monocypher; do
		cp $f.c $f.cxx
		CC $ABI -O2 -Olimit 5000 -Icompat '-Dfor=if(0);else for' -c $f.cxx
	done ;;
*)
	# See viewer/build-irix.sh for wrap_around_unsafe.
	c99 $ABI -O2 -OPT:wrap_around_unsafe=off -woff 3968 -c secure.c cipher.c monocypher.c ;;
esac
cc $ABI -o selftest selftest.c secure.o cipher.o monocypher.o
./selftest

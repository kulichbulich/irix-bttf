#!/bin/sh
# Checks the SGI's half of the file connection, on any Unix with a C compiler, Python and OpenSSH's sftp:
# what a good server needs, what a bad one could try, and that a program we didn't write understands it.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
cd "$(dirname "$0")/../.."
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
case $(uname) in Darwin) os=-D_DARWIN_C_SOURCE;; *) os=-D_DEFAULT_SOURCE;; esac
${CC:-cc} -std=c89 -pedantic -Wall -Wextra -Werror -Wno-deprecated-declarations $os -g -fsanitize=address,undefined -fno-sanitize-recover \
	-Iclient -o "$t/files" tests/client/files.c client/files.c
python3 tests/client/files.py "$t/files"

mkdir "$t/down" "$t/data" "$t/down/.ssh" "$t/down/bin"; echo mine > "$t/down/mine"
head -c 3000000 /dev/urandom > "$t/big"
(cd "$t"; sftp -q -b - -D "$t/files $t/down $t/data" > "$t/said" 2>&1 <<X) || { cat "$t/said"; echo "FAIL: sftp"; exit 1; }
put big /browser/big
get /browser/big back
rename /browser/big /browser/large
mkdir /browser/sub
put big /browser/sub/one
ls -l /browser
df /browser
put big /downloads/big.part
rename /downloads/big.part /downloads/big
-put big /downloads/mine
-put big /downloads/.rhosts
-put big /downloads/.ssh/authorized_keys
-put big /downloads/bin/ls
-put big /downloads/note
-rename /downloads/note /downloads/.login
-mkdir /downloads/new
X
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1: $2, not $3"; fail=1; fi; }
same() { cmp -s "$1" "$t/big" && echo same || echo different; }
check "sftp puts and gets" "$(same "$t/back") $(same "$t/data/large") $(same "$t/data/sub/one")" "same same same"
check "sftp makes a download" "$(same "$t/down/big")" same
check "and can't replace the user's file" "$(cat "$t/down/mine")" mine
check "nor make hidden files, or files in folders below" "$(cd "$t/down"; find . | sort | tr '\n' ' ')" ". ./.ssh ./big ./bin ./mine "
[ $fail = 0 ] || cat "$t/said"
exit $fail

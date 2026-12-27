#!/bin/sh
# Prints the inst version of a commit on main: YYMMDDNNN, the day it was merged (UTC) and which merge of that day it was.
# usage: package/inst-version.sh [COMMIT]     (origin/main if left out; it has to be on main itself, not on a branch)
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -e
cd "$(dirname "$0")/.."
commit=$(git rev-parse --verify "${1:-origin/main}^{commit}")
git rev-list --first-parent origin/main | grep -q "^$commit$" || {
	echo "inst-version.sh: $commit is not a commit of main, so it has no inst version." >&2; exit 1; }
days=$(TZ=UTC0 git log --first-parent --format=%cd --date=format-local:%y%m%d "$commit")
day=$(echo "$days" | head -n 1)
printf '%s%03d\n' "$day" "$(echo "$days" | grep -c "^$day$")"

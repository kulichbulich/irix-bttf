#!/bin/sh
# The first SGI gets the key by itself, others don't, and "pair" allows one more.
# usage: tests/client/pair.sh BUILD
# IMAGE names an image to use as it is. BUILD is made by client/viewer/layout.sh. Needs Docker on Linux.
# It needs no display on the SGI's side: the client gets the key before it opens the viewer.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
build=$(cd "$1" && pwd); cd "$(dirname "$0")/../.."; root=$PWD
image=${IMAGE:-bttf-test-server}
[ -n "${IMAGE:-}" ] || docker build -q -t "$image" server >/dev/null
docker build -q -t bttf-test-pair - <<'D' >/dev/null
FROM debian:13-slim
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev libmotif-dev libxaw7-dev libjpeg-dev zlib1g-dev \
	&& rm -rf /var/lib/apt/lists/* && useradd -m sgi
USER sgi
WORKDIR /home/sgi
D
clean() { docker rm -f pt-browser pt-sgi >/dev/null 2>&1 || true; docker volume rm pt-key >/dev/null 2>&1 || true; docker network rm pt-net >/dev/null 2>&1 || true; }
trap clean EXIT
clean; docker network create pt-net >/dev/null
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
greets() { sgi bash -c 'exec 3<>/dev/tcp/pt-browser/5902 && read -r -t 5 x <&3' 2>/dev/null; }
# usage: server [OPTION...]     a new container, with the same volume
server() {
	docker rm -f pt-browser >/dev/null 2>&1 || true
	docker run -d --name pt-browser --user root --network pt-net --init --shm-size=1g --security-opt seccomp="$root/server/seccomp.json" \
		--security-opt no-new-privileges -v pt-key:/var/lib/bttf-server "$@" "$image" about:blank >/dev/null
	for _ in $(seq 40); do ! greets || return 0; sleep 0.5; done; echo "the server doesn't answer" >&2; exit 1
}
new_key() { docker rm -f pt-browser >/dev/null; docker volume rm pt-key >/dev/null; }
sgi() { docker exec pt-sgi "$@"; }
real() { docker exec pt-browser show-key; }
state() { docker exec pt-browser cat /var/lib/bttf-server/paired; }
late() { docker exec pt-browser touch -d '11 minutes ago' /var/lib/bttf-server/paired; }
# An SGI with only the address. It goes on to the viewer, which fails here, so only its first message counts.
sgi_new() { sgi sh -c "mkdir -p $1/.bttf; rm -f $1/.bttf/bttf-client.conf; umask 077; echo 'Host: pt-browser' > $1/.bttf/bttf-client.conf"; }
sgi_start() { sgi sh -c "HOME=/home/sgi/$1 timeout 40 w/bttf -into 1 800x600 2>&1 | head -1"; }
sgi_key() { sgi sed -n 's/^Key: //p' "$1/.bttf/bttf-client.conf"; }
got() { [ "$(sgi_key "$1")" = "$(real)" ] && echo yes || echo "no$(sgi_key "$1" | sed 's/.*/, another/')"; }

docker run -d --name pt-sgi --network pt-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" bttf-test-pair sleep infinity >/dev/null
sgi /repo/tests/client/build.sh
server

echo "--- a save that fails, then two at once"
sgi_new broken; sgi chmod 500 broken/.bttf
check "an SGI that can't save the key says so" "$(sgi_start broken | cut -d. -f1)" "bttf: Cannot write /home/sgi/broken/"
sleep 1
check "and the server still waits" "$(state)" ""
for i in 1 2 3 4 5; do sgi_new "s$i"; done
for i in 1 2 3 4 5; do sgi_start "s$i" > /dev/null & done; wait
check "only one of five gets the key" "$(for i in 1 2 3 4 5; do got "s$i"; done | grep -c yes)" 1
check "the server is paired" "$(state)" paired
for i in 1 2 3 4 5; do [ "$(got s$i)" != yes ] || first=s$i; done
check "only its owner can read the settings" "$(sgi stat -c %a "$first/.bttf/bttf-client.conf")" 600
check "it opens the browser with the key" "$(sgi_start "$first" >/dev/null; docker logs pt-browser 2>&1 | grep -c 'settings for' | sed 's/^[2-9]/more/')" more

echo "--- another one"
sgi_new other
check "is refused" "$(sgi_start other)" "bttf: Another computer already has this server's key."
check "and has no key" "$(sgi_key other)" ""
docker exec pt-browser pair | sed 's/^/pair: /'
check "after \"pair\" it gets the key" "$(sgi_start other >/dev/null; got other)" yes
check "once" "$(state)" paired
sgi_new other; server
check "not after a new container of a paired server" "$(sgi_start other)" "bttf: Another computer already has this server's key."

echo "--- the time"
docker exec pt-browser pair >/dev/null; late
check "says that the time is over" "$(sgi_start other)" "bttf: The time to get this server's key by itself is over."
check "pair status is silent then" "$(docker exec pt-browser pair status)" ""
server -e PAIR_MINUTES=unlimited
check "without a limit it still waits" "$(docker exec pt-browser touch -d '9 days ago' /var/lib/bttf-server/paired; sgi_start other >/dev/null; got other)" yes
server -e PAIR_MINUTES=0
check "0 turns pair off" "$(docker exec pt-browser pair 2>&1)" "PAIR_MINUTES=0 turned this off."
new_key; server -e PAIR_MINUTES=0; sgi_new other
check "also for a new server" "$(sgi_start other)" "bttf: The time to get this server's key by itself is over."
server -e PAIR_MINUTES=20; docker exec pt-browser touch -d '11 minutes ago' /var/lib/bttf-server/paired
check "20 minutes are longer than 10" "$(sgi_start other >/dev/null; got other)" yes

echo "--- with a key"
new_key; server
sgi_new typed; docker exec pt-browser show-key | docker exec -i pt-sgi sh -c 'HOME=/home/sgi/typed w/bttf -setup pt-browser' >/dev/null
sgi_start typed >/dev/null
check "a typed key pairs a new server" "$(state)" paired
docker exec pt-browser rm /var/lib/bttf-server/paired; server
check "a server from before pairing counts as paired" "$(state)" paired
check "the browser's user can't open the state" "$(docker exec -u browser pt-browser sh -c 'cat /var/lib/bttf-server/paired /proc/[0-9]*/fd/4; echo open > /var/lib/bttf-server/paired' 2>/dev/null | grep -c paired || true)$(state)" 0paired
check "no key in the log" "$(docker logs pt-browser 2>&1 | grep -c -F "$(real)" || true)" 0
exit $fail

#!/bin/sh
# A server that can't be reached for a while: the window says so and counts, and connects again by itself.
# usage: tests/client/reconnect.sh BUILD [PICTURES]
# PART=short (the usual), long or stop: a part of it each, so that they can run side by side. Needs root and Docker on Linux.
# BUILD is made by client/viewer/layout.sh. IMAGE names a server image to test, else it is built.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
PART=${PART:-short}; DEAD=60
. "$(dirname "$0")/browser-data-setup.sh"

own() { docker exec -u browser -d -e DISPLAY=:1 "$n-browser" chromium "http://127.0.0.1:8000/$1"; }
address() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$1"; }
net() { nsenter -t "$(docker inspect -f '{{.State.Pid}}' "$n-sgi")" -n "$@"; }
# To a gateway that isn't there, as if a cable had been pulled.
cut_off() { net ip route add "$server" via "${server%.*}.250"; }
join() { net ip route del "$server" via "${server%.*}.250"; }
box() { sgi sh -c 'for w in $(xdotool search --onlyvisible --name "Session Interrupted"); do echo shown; done' | head -1; }
said() { sgi grep '^server: ' all.log | sed 's/[ 0-9]*$//' | tr '\n' ' '; }
browser() { docker exec "$n-browser" sh -c 'pgrep -o -u browser chromium'; }
wait_box() { for _ in $(seq 60); do [ "$(box)" != "$1" ] || return 0; sleep .5; done; return 0; }

sgi sh -c "sed -i '/^BrowserData/d;/^Downloads/d' .bttf/bttf-client.conf; [ '${DATA:-}' = '' ] || echo 'BrowserData: sgi' >> .bttf/bttf-client.conf"
# The long part would take a minute more without this. It also shows that the server does what the client asks.
[ $PART != long ] || sgi sh -c "printf 'HeartbeatPing: 2\nHeartbeatWait: 15\n' >> .bttf/bttf-client.conf"
start all; server=$(address "$n-browser"); same=$(browser)
if [ -n "${DATA:-}" ]; then page once/one; else own once/one; fi
shows "plain one" "a page is open"

if [ "$PART" = short ]; then
	echo "--- a short break"
	cut_off; wait_box shown; check "the window says so" "$(box)" shown; sleep 1; shot silent; join
	wait_box ""; check "and stops saying it" "$(box)" ""
	check "without connecting again" "$(said)" "server: silent server: still "
	shows "plain one" "the page is still there"
	check "in the same browser" "$(browser)" "$same"

	echo "--- a longer one, but the server still has the browser"
	cut_off; sleep 26; join; wait_box ""
	check "it connects again" "$(said) $(box)" "server: silent server: still server: silent server: back  "
	shows "plain one" "the page is still there"
	[ -n "${DATA:-}" ] || check "in the same browser" "$(browser)" "$same"
fi

if [ "$PART" = long ]; then
	echo "--- longer than the server waits"
	cut_off; until_true 160 "! docker top $n-browser -eo pid,args | grep -q '[/]chromium/chromium'" || true
	check "the server has closed the browser" "$(running)" 0
	sleep 12; shot later; join; wait_box ""; sleep 3
	check "the window is back" "$(box)$(sgi pgrep -c -f 'w/bttf$')" 1
	shows "plain one" "and so is the page"
fi

if [ "$PART" = stop ]; then
	echo "--- the server stops, and starts again"
	docker stop -t 3 "$n-browser" >/dev/null; wait_box shown
	check "the window says so" "$(box)" shown; sleep 2; shot stopped
	docker start "$n-browser" >/dev/null; wait_box ""; sleep 3
	check "it connects again" "$(box)$(title | grep -c .)" 1
	sgi xdotool mousemove 700 500; sleep .5; sgi xdotool key ctrl+q; sleep 3
	check "and closes as usual" "$(sgi tail -n 1 all.log)" "exit 0"
	docker stop -t 3 "$n-browser" >/dev/null 2>&1 || true
fi
[ $fail = 0 ] || { docker logs "$n-browser" 2>&1 | grep 'serve-client\|gate' | tail -12; sgi tail -n 15 all.log; }
exit $fail

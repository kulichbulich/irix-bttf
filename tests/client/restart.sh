#!/bin/sh
# Turning downloads and browser data on the SGI on and off while the browser is open: it restarts at once with its
# tabs, or later, as the user chose. usage: tests/client/restart.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. IMAGE names a server image to test, else it is built. Needs Docker on Linux.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
. "$(dirname "$0")/browser-data-setup.sh"

own() { docker exec -u browser -d -e DISPLAY=:1 "$n-browser" chromium "http://127.0.0.1:8000/$1"; }
# Change the file as the settings window does: a new one, renamed.
setting() { sgi sh -c "grep -v '^$1:' .bttf/bttf-client.conf > new; [ -z '$2' ] || echo '$1: $2' >> new; chmod 600 new; mv new .bttf/bttf-client.conf"; }
uses() { docker exec "$n-browser" sh -c 'test -e /dev/shm/bttf-browser && echo sgi || echo server'; }
restarts() { docker logs "$n-browser" 2>&1 | grep -c 'serve-client: opened for'; }
wait_restart() { for _ in $(seq 60); do [ "$(restarts)" -lt "$1" ] || break; sleep .5; done; sleep 3; }

start all
own once/old; shows "plain old" "logged in on the server"

echo "--- browser data turned on, Restart Browser"
setting BrowserData sgi; wait_restart 2
check "the browser uses the SGI's data" "$(uses)" sgi
shows "plain old" "the tab comes along"; shot turned-on
page show; shows "has c= l=undefined i=undefined" "nothing else does"
page once/new; shows "plain new" "logged in on the SGI"

echo "--- and off again"
setting BrowserData ""; wait_restart 3
check "the browser uses the server's data" "$(uses)" server
shows "plain new" "the tab comes along"
own show; shows "has c=old l=old i=old" "the server's logins are back" 
check "the SGI's data is complete" "$(mark)" closed

echo "--- Apply at Next Restart"
setting Restart no; setting BrowserData sgi; sleep 5
check "the browser goes on" "$(uses) $(restarts)" "server 3"
leave; until_true 40 "! docker top $n-browser -eo pid,args | grep -q '[/]chromium/chromium'" || true
start later
check "the next start uses the SGI's data" "$(uses)" sgi
page show; shows "has c=new l=new i=new" "with what was there"

echo "--- downloads turned on while the browser has the SGI's data"
setting Restart ""; setting Downloads sgi; wait_restart 5
check "it has restarted" "$(uses) $(restarts)" "sgi 5"
shows "has c=new l=new i=new" "with its tabs"
[ $fail = 0 ] || { docker logs "$n-browser" 2>&1 | grep 'serve-client\|send-files\|borrow'; sgi sh -c 'tail -n 6 all.log later.log'; }
exit $fail

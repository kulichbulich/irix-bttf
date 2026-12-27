#!/bin/sh
# The client with a server from before the Files settings: it opens the browser without them, and says so.
# usage: tests/client/older-server.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. IMAGE names another old server. Needs Docker on Linux.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
IMAGE=${IMAGE:-ghcr.io/littlejackal/bttf-server:0.6.0}
. "$(dirname "$0")/browser-data-setup.sh"
notice() { sgi sh -c 'xdotool search --onlyvisible --name "^BTTF : " | while read w; do xdotool getwindowname $w; done' | sort -u | tr '\n' ' '; }
files() { sgi sed -i '/^BrowserData/d;/^Downloads/d' .bttf/bttf-client.conf; for line; do sgi sh -c "echo '$line' >> .bttf/bttf-client.conf"; done; }
end() { sgi pkill -f w/bttf || true; sleep 2; }

echo "--- without the Files settings"
start old1; shows Start "opens"; check "says nothing" "$(notice)" ""
check "the client notes that it is old" "$(sgi sed -n 's/^Server: //p' .bttf/bttf-client.conf)" "$n-browser 5902 older"; end
docker exec -d -e DISPLAY=:0 $n-sgi w/bttf -settings; sleep 3; shot old-settings
sgi xdotool mousemove 791 228 click 1; sleep 1; sgi xdotool mousemove 791 294 click 1; sleep 1; sgi xdotool mousemove 617 536 click 1; sleep 1
check "Browser Settings can't turn the Files settings on" "$(sgi grep -c '^Downloads\|^BrowserData' .bttf/bttf-client.conf || true)" 0
sgi pkill -f w/bttf || true; sleep 1

echo "--- downloads"
files "Downloads: sgi"; start old2; shows Start "opens"; check "says so" "$(notice)" "BTTF : Downloads "; end

echo "--- browser data"
files "Downloads: sgi" "BrowserData: sgi"; sgi mkdir -p .bttf/browser/chromium; sgi sh -c 'echo mine > .bttf/browser/chromium/mine'
start old3; shows Start "opens"; check "says so" "$(notice)" "BTTF : Files "; shot older-server
check "the data here stays as it is" "$(sgi sh -c 'cat .bttf/browser/chromium/mine; ls .bttf/browser/chromium')" "mine
mine"

echo "--- turned on while the browser is open"
end; files; start old4; shows Start "opens"
files "BrowserData: sgi"; until_true 40 "docker exec -e DISPLAY=:0 $n-sgi xdotool search --onlyvisible --name '^BTTF : Files'" || true
check "says so" "$(notice)" "BTTF : Files "; shows Start "and the browser is back"; end

echo "--- the server isn't there"
docker stop -t 2 $n-browser >/dev/null; start old5
check "the usual error, and nothing about files" "$(notice)" "BTTF : Error "; shot no-server
exit $fail

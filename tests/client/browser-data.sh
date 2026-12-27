#!/bin/sh
# The browser's data lives on the SGI: the client, the server and a website together, in containers.
# usage: tests/client/browser-data.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. IMAGE names a server image to test, else it is built. Needs Docker on Linux.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
. "$(dirname "$0")/browser-data-setup.sh"

echo "--- turned off: as before"
start off
check "nothing is kept here" "$(sgi sh -c 'ls .bttf')$(left)" bttf-client.conf
sgi pkill -f w/bttf || true; sleep 1; check "Chromium waits a while for it" "$(running | sed 's/^[1-9].*/yes/')" yes

echo "--- turned on"
sgi sh -c 'echo "BrowserData: sgi" >> .bttf/bttf-client.conf'
start on1
shows Start "starts with the start page"
page set/one; shows "set one" "a website stores something"
until_true 24 "docker exec $n-sgi test -f .bttf/browser/chromium/Default/Preferences" || true
check "data arrives while the browser runs" "$(sgi sh -c 'ls .bttf/browser/chromium/Default/Preferences') $(mark)" ".bttf/browser/chromium/Default/Preferences open"
leave
check "nothing private stays on the server, but the cache does" "$(left)" "/home/browser/.cache/bttf-browser/user "
check "it is complete here" "$(mark) $(sgi sh -c 'ls .bttf/browser; ls .bttf/browser/chromium.good/Default | grep -c -x -e Cookies -e History' | tr '\n' ' ')" "closed chromium chromium.good 2 "
check "only the user can read it" "$(sgi sh -c 'stat -c %a .bttf .bttf/browser .bttf/browser/chromium .bttf/browser/chromium/Default/Cookies' | tr '\n' ' ')" "700 700 700 600 "
check "no caches come here" "$(sgi sh -c 'find .bttf | grep -c -i cache || true')" 0
echo "    $(sgi sh -c 'du -sk .bttf/browser/chromium | cut -f1') KB, $(sgi sh -c 'find .bttf/browser/chromium -type f | wc -l') files"

echo "--- a new server, and the same data"
server; sleep 2
start on2
shows Start "starts with the start page"
page show; shows "has c=one l=one i=one" "the website finds all of it"
page set/two; shows "set two" "it stores something else"
sleep 37          # Chromium itself writes cookies only every 30 seconds

echo "--- the client is killed"
sgi pkill -9 -f 'w/bttf'
until_true 30 "docker exec $n-browser sh -c '! test -e /dev/shm/bttf-browser'" || true; sleep 1
check "nothing stays on the server" "$(left)" ""
check "Chromium has closed" "$(running)" 0
start on3
shows "set two" "the next start brings the tabs back"; shot restored
page show; shows "has c=two l=two i=two" "with the newest data"

echo "--- the network breaks"
docker network disconnect $n-net $n-sgi
until_true 60 "docker exec $n-browser sh -c '! test -e /dev/shm/bttf-browser'" || true; sleep 1
check "nothing stays on the server" "$(left)$(running)" 0
docker network connect $n-net $n-sgi; sgi pkill -9 -f 'w/bttf' || true; sleep 1

echo "--- without the cache"
sgi sh -c 'echo "KeepCache: no" >> .bttf/bttf-client.conf'
docker exec $n-browser sh -c 'touch /tmp/started; rm -rf /tmp/*org.chromium*'
start on4; leave; sleep 3
check "not even an ID or an empty folder" "$(docker exec $n-browser sh -c 'find /tmp -name "*org.chromium*"; find /home/browser/.config/chromium -newer /tmp/started -type f 2>/dev/null')" ""
check "and the client says so when it ends" "$(sgi sh -c 'grep -c "Everything that should be gone is gone" on4.log; grep "  Cache" on4.log | tr -s " "' | tr "\n" " ")" "1 bttf: Cache nothing "
check "nothing at all stays on the server" "$(left)$(running)" 0
check "the last changes are here" "$(mark)" closed
[ $fail = 0 ] || { docker logs $n-browser 2>&1 | grep -v 'EncodeM\|Comparing\|ERROR:' | tail -30; sgi sh -c 'tail -n 6 on*.log'; }
exit $fail

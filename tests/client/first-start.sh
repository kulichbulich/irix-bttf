#!/bin/sh
# The first start: BTTF asks for the server, connects, gets the key and opens the browser.
# usage: tests/client/first-start.sh BUILD [PICTURES]
# IMAGE names an image to use as it is. BUILD is made by client/viewer/layout.sh. Needs Docker on Linux.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
build=$(cd "$1" && pwd); pictures=${2:-}; cd "$(dirname "$0")/../.."; root=$PWD
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
image=${IMAGE:-bttf-test-server}
[ -n "${IMAGE:-}" ] || docker build -q -t "$image" server >/dev/null
docker image inspect bttf-test-sgi >/dev/null 2>&1 || { echo "run tests/client/launch.sh first, it makes the stand-in SGI"; exit 1; }
clean() { docker rm -f fs-browser fs-sgi >/dev/null 2>&1 || true; docker volume rm fs-key >/dev/null 2>&1 || true; docker network rm fs-net >/dev/null 2>&1 || true; }
trap clean EXIT
clean; docker network create fs-net >/dev/null
docker run -d --name fs-browser --user root --network fs-net --init --shm-size=1g --memory 2g --memory-swap 2g \
	--security-opt seccomp="$root/server/seccomp.json" --security-opt no-new-privileges -v fs-key:/var/lib/bttf-server \
	"$image" 'data:text/html,<title>Start</title>' >/dev/null
docker run -d --name fs-sgi --network fs-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" bttf-test-sgi \
	sh -c 'Xvfb :0 -screen 0 1600x1200x24 >/dev/null 2>&1 & sleep 1; exec mwm -display :0' >/dev/null
sgi() { docker exec -i -e DISPLAY=:0 fs-sgi "$@"; }
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
shot() { [ -z "$pictures" ] || sgi import -silent -window root png:- > "$pictures/$1.png"; }
asks() { sgi sh -c 'xdotool search --onlyvisible --name "^BTTF : Connect$" | wc -l'; }
high() { sgi sh -c 'xdotool getwindowgeometry --shell $(xdotool search --onlyvisible --name "^BTTF : Connect$") | sed -n s/HEIGHT=//p'; }
opened() { for _ in $(seq 60); do sgi xdotool search --onlyvisible --name '^Start - BTTF$' >/dev/null 2>&1 && { echo yes; return; }; sleep .5; done; echo no; }
start() { docker exec -d -e DISPLAY=:0 fs-sgi sh -c "w/bttf > $1.log 2>&1; echo \"exit \$?\" >> $1.log"; sleep 3; }
enter() { sgi xdotool key --clearmodifiers ctrl+slash; sgi xdotool type "$1"; sgi xdotool key Return; }
settings() { sgi sh -c "sed -n 's/^$1: //p' .bttf/bttf-client.conf" 2>/dev/null || true; }
key() { docker exec fs-browser show-key; }
same_key() { [ "$(settings Key)" = "$(key)" ] && echo yes || echo no; }
end() { sgi pkill -f w/bttf || true; sleep 2; }
sgi /repo/tests/client/build.sh

echo "--- closed without an answer"
start none; check "asks for the server only" "$(asks)" 1; shot first-start
sgi xdotool key Escape; sgi pkill -f 'bttf -first' || true; sleep 1
check "nothing is saved" "$(settings Host)" ""
check "and it ends quietly" "$(sgi tail -1 none.log)" "exit 0"

echo "--- wrong answers"
start one
sgi xdotool key Return; sleep 1; check "an empty answer keeps it open" "$(asks)" 1
enter fs-browser:99999; sleep 1; check "so does a wrong port" "$(asks)" 1; shot first-port
enter fs-browser:81; sleep 3; check "and a machine without a server" "$(asks) $(settings Host)" "1 "; shot first-no-server

echo "--- a new server"
enter fs-browser
check "opens the browser" "$(opened)" yes; shot first-open
check "the window has gone" "$(asks)" 0
check "the server and its key are saved" "$(settings Host) $(settings Port) $(same_key)" "fs-browser 5902 yes"
check "only for the owner" "$(sgi stat -c %a .bttf .bttf/bttf-client.conf | tr '\n' ' ')" "700 600 "
end; start two; check "the next start doesn't ask" "$(opened) $(asks)" "yes 0"; end

echo "--- a server that has given its key away"
sgi rm -r .bttf; start three; before=$(high)
enter fs-browser; sleep 3; shot first-paired
check "it stays open, with a field for the key" "$(asks) $([ "$(high)" -gt "$before" ] && echo larger)" "1 larger"
check "nothing is saved" "$(settings Key)" ""
sgi xdotool type wrong-key-here; sgi xdotool key Return; sleep 3; shot first-wrong-key
check "a wrong key isn't saved" "$(asks) $(settings Key)" "1 "
sgi xdotool key --clearmodifiers ctrl+slash; key | tr -d '\n' | docker exec -i -e DISPLAY=:0 fs-sgi xdotool type --file -; shot first-stars; sgi xdotool key Return
check "the right key opens the browser" "$(opened) $(same_key)" "yes yes"; end

echo "--- after \"pair\", and settings without a server"
sgi sh -c 'printf "Spec: 1\nWarned: yes\n" > .bttf/bttf-client.conf'
docker exec fs-browser pair >/dev/null; start four; check "asks too" "$(asks)" 1
enter fs-browser:5902; check "opens the browser" "$(opened) $(same_key) $(settings Warned)" "yes yes yes"
check "no key in what it printed" "$(sgi sh -c 'cat *.log' | grep -c -F "$(key)" || true)" 0
[ $fail = 0 ] || sgi sh -c 'tail -n 8 one.log three.log four.log'
exit $fail

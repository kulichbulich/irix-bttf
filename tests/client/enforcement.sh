#!/bin/sh
# The list of sites that are always encrypted: button, menu, dialogs, and that encryption is on before such a site shows.
# usage: tests/client/enforcement.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. Screenshots go to PICTURES. Needs Docker on Linux.
# This is Linux's Motif 2.3; the window on an SGI has to be tried there. SCREEN=1024x768x8 tries an Indy's screen.
set -eu
build=$(cd "$1" && pwd); pictures=${2:-}; cd "$(dirname "$0")/../.."; root=$PWD
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
n=${NAME:-en}; image=${IMAGE:-en-browser}; screen=${SCREEN:-1400x1100x24}
[ -n "${IMAGE:-}" ] || docker build -q -t "$image" server >/dev/null
docker build -q -t mw-sgi - <<'D' >/dev/null
FROM debian:13-slim
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev libmotif-dev libxaw7-dev libjpeg-dev zlib1g-dev \
	mwm xvfb xdotool imagemagick x11-utils procps && rm -rf /var/lib/apt/lists/* && useradd -m sgi
USER sgi
WORKDIR /home/sgi
D
t=$(mktemp -d)
clean() { docker rm -f $n-browser $n-sgi >/dev/null 2>&1 || true; docker network rm $n-net >/dev/null 2>&1 || true; }
trap '[ -n "${KEEP:-}" ] || clean; rm -rf "$t"' EXIT
clean; docker network create $n-net >/dev/null
(umask 077; od -An -N16 -tx1 /dev/urandom | tr -d ' \n' > "$t/key"); chmod 755 "$t"
# Two websites inside the browser's container. The keys p and l go to one and the other, and b goes back.
cat > "$t/web.py" <<'P'
import http.server
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        name = "Listed" if "listed" in self.headers["Host"] else "Plain"
        b = ("<title>%s</title><body bgcolor=%s onkeydown=\"k=event.key;u={p:'http://plain.test:8099/',l:'http://www.listed.test:8099/'}[k];"
             "if(u)location=u;if(k=='b')history.back()\">" % (name, "#ff8000" if name == "Listed" else "blue")).encode()
        self.send_response(200); self.send_header("Content-Type", "text/html"); self.send_header("Content-Length", str(len(b)))
        self.send_header("Cache-Control", "max-age=1000"); self.end_headers(); self.wfile.write(b)
http.server.ThreadingHTTPServer(("127.0.0.1", 8099), H).serve_forever()
P
docker run -d --name $n-browser --user root --network $n-net --init --shm-size=1g --memory 1500m --memory-swap 1500m \
	--add-host plain.test:127.0.0.1 --add-host www.listed.test:127.0.0.1 \
	--security-opt seccomp="$root/server/seccomp.json" --security-opt no-new-privileges \
	-v "$t/key:/run/secrets/browser-key:ro" -v "$t/web.py:/web.py:ro" "$image" http://plain.test:8099/ >/dev/null
docker exec -d -u browser $n-browser python3 /web.py
docker run -d --name $n-sgi --network $n-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" mw-sgi \
	sh -c "Xvfb :0 -screen 0 $screen >/dev/null 2>&1 & sleep 1; exec mwm -display :0" >/dev/null

sgi() { docker exec -i -e DISPLAY=:0 $n-sgi "$@"; }
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
shot() { [ -z "$pictures" ] || sgi import -silent -window root png:- > "$pictures/$1.png"; }
window() { sgi sh -c 'xwininfo -root -tree | sed -n "s/.*\"\(.*\)\": (\"'"$1"'\".*)  *\([0-9]*x[0-9]*\)+.*/\1 \2/p" | grep -v " 1x1$"'; }
title() { window bttf | sed -n '1s/ [0-9x]*$//p'; }
press() { for k in "$@"; do sgi xdotool key "$k"; sleep 0.4; done; }
alt() { sgi sh -c "xdotool keydown alt; sleep 0.2; xdotool keydown $1; sleep 0.2; xdotool keyup $1; sleep 0.2; xdotool keyup alt; sleep 0.3"; }
dialogs() { sgi xdotool search --onlyvisible --name "^BTTF : $1\$" 2>/dev/null | wc -l | tr -d ' '; }
sealed() { sgi sh -c 'xprop -id $(xwininfo -root -tree | grep "\"bttf-viewer\"" | grep -v " 1x1+" | awk "{print \$1}") _BTTF_ENCRYPTION' | sed 's/.*= "\(.*\)"/\1/'; }
list() { echo $(sgi sed -n 's/^Enforced: //p' .bttf/bttf-client.conf); }
served() { echo $(docker exec $n-browser cat /home/browser/.config/bttf-sites/list); }
# How often a colour is at the left of the status bar.
left() { sgi sh -c 'import -silent -window $(xdotool search --class BttfClient | tail -1) -gravity southwest -crop 60x26+0+0 -depth 8 -format %c histogram:info:- | grep -c -i "'"$1"'"' || true; }
# A green that is mixed with grey
pale() { sgi sh -c 'import -silent -window $(xdotool search --class BttfClient | tail -1) -gravity southwest -crop 60x26+0+0 -depth 8 txt:-' |
	sed -n 's/^[0-9,]*: (\([0-9]*\),\([0-9]*\),\([0-9]*\).*/\1 \2 \3/p' | awk '$2 > $1 + 40 && $2 > $3 + 40 && $1 > 50 {n = 1} END {print n + 0}'; }
click() { sgi sh -c 'eval $(xdotool getwindowgeometry --shell $(xdotool search --class BttfClient | tail -1)); xdotool mousemove $((X + '"$1"')) $((Y + HEIGHT - 13)) click 1'; sleep "${2:-1.5}"; }
over() { sgi sh -c 'eval $(xdotool getwindowgeometry --shell $(xdotool search --class BttfClient | tail -1)); xdotool mousemove $((X + 500)) $((Y + 500)) click 1'; sleep 0.5; }
page() { over; press "$1"; sleep 2; }
colours=; [ "${screen##*x}" != 24 ] || colours=yes

sgi /repo/tests/client/build.sh
sgi w/bttf -setup $n-browser < "$t/key" >/dev/null
sgi sh -c 'printf "Warned: yes\nEncryption: none\nOther: kept\n" >> .bttf/bttf-client.conf'
docker exec -d -e DISPLAY=:0 $n-sgi sh -c 'w/bttf > log 2>&1; echo "exit $?" >> log'
for _ in $(seq 60); do [ -z "$(window bttf-viewer || true)" ] || break; sleep 1; done; sleep 4
check "a site that isn't listed follows the switch" "$(title), $(sealed)" "Plain - BTTF, 0"
shot plain

echo "--- adding a site"
page l
check "so does the other one, for now" "$(title), $(sealed)" "Listed - BTTF, 0"
click 55; shot add
check "the button opens the dialog" "$(dialogs "Add Site")" 1
press Return; sleep 2; shot listed
check "it adds the whole site" "$(list), $(served)" "*.listed.test, *.listed.test"
check "the picture is encrypted now" "$(sealed)" 1
[ -z "$colours" ] || check "the slider is a paler green" "$(left '#FF0000') $(left '#00B000') $(pale)" "0 0 1"
[ -z "$colours" ] || check "and its padlock is grey" "$(left '#000000')" 0
click 15
check "and a click on the switch does nothing" "$(sealed), $(sgi grep -c '^Encryption: none' .bttf/bttf-client.conf)" "1, 1"
click 55
check "nor on the button" "$(dialogs "Add Site")" 0
over; alt o; press e e; sleep 0.5; shot menu; press Escape Escape Escape Escape
alt o; press e o; sleep 1; press Escape Escape Escape
check "nor in the menu" "$(sealed), $(sgi grep -c '^Encryption: none' .bttf/bttf-client.conf)" "1, 1"

echo "--- going there and back"
page p; sleep 1.5; shot back
check "elsewhere it follows the switch again" "$(title), $(sealed)" "Plain - BTTF, 0"
[ -z "$colours" ] || check "with the slider in red" "$(left '#FF0000')" 1
# The browser's own screen: when does the listed page show, and since when was encryption on?
docker cp "$root/tests/client/enforcement-order.py" $n-browser:/tmp/order.py >/dev/null
docker exec -u browser $n-browser python3 /tmp/order.py 4 > "$t/order" & order=$!
for _ in 1 2 3; do sleep 1; page l; page p; done
page b; wait $order; sed 's/^/   ms before the first picture: /' "$t/order"
check "encryption is on before each first picture" "$(grep -c '^[1-9]' "$t/order") $(grep -c PLAIN "$t/order" || true)" "4 0"
press ctrl+t; sleep 1; sgi xdotool type --delay 40 plain.test:8099; press Return; sleep 3; shot behind
check "a tab behind another keeps it on" "$(title), $(sealed)" "Plain - BTTF, 1"
press ctrl+w; sleep 1
check "and it is in front again" "$(title)" "Listed - BTTF"

echo "--- removing and editing"
over; alt o; press e e; press r; sleep 1; shot remove
check "Remove Site asks first" "$(dialogs "Remove Site"), $(list)" "1, *.listed.test"
press Return; sleep 3
check "and removes it" "$(list), $(served), $(sealed)" ", , 0"
over; alt o; press e e; press e; sleep 1
check "the list opens" "$(dialogs "Edit Enforcement List")" 1
w=$(sgi xdotool search --onlyvisible --name "^BTTF : Edit Enforcement List$" | tail -1)
type_there() { sgi xdotool type --delay 40 "$1"; sleep 0.3; }
type_there "https://WWW.Listed.test:8099/x"; shot edit; press Return; sleep 3
check "it takes a pasted address" "$(list), $(served), $(sealed)" "www.listed.test, www.listed.test, 1"
sgi sh -c 'printf "Enforced: plain.test\nEnforced: not a..site\n" >> .bttf/bttf-client.conf'; sleep 4
check "a line added by hand counts, a bad one doesn't" "$(served)" "www.listed.test plain.test"
check "the other settings are kept" "$(sgi grep -c '^Other: kept\|^Key: \|^Encryption: none' .bttf/bttf-client.conf) $(sgi stat -c %a .bttf/bttf-client.conf)" "3 600"

echo "--- another start"
sgi pkill -f '^bttf' || true; sgi pkill bttf || true; sleep 2
docker exec $n-browser rm -f /home/browser/.config/bttf-sites/list
docker exec -d -e DISPLAY=:0 $n-sgi sh -c 'w/bttf > log2 2>&1'
for _ in $(seq 60); do [ -z "$(window bttf-viewer || true)" ] || break; sleep 1; done; sleep 4
check "the server gets the list again" "$(served), $(sealed)" "www.listed.test plain.test, 1"
check "no site is in the logs" "$(docker logs $n-browser 2>&1 | grep -c 'listed\.test')$(sgi sh -c 'cat log log2 | grep -c "\.test"' || true)" "00"
[ $fail = 0 ] || sgi sh -c 'tail -n 8 log log2'
exit $fail

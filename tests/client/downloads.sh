#!/bin/sh
# Downloads that go to the SGI while the browser receives them: the client, the server and a website together,
# in containers. usage: tests/client/downloads.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. IMAGE names a server image to test, else it is built. Needs Docker on Linux.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
build=$(cd "$1" && pwd); pictures=${2:-}; cd "$(dirname "$0")/../.."; root=$PWD
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
image=${IMAGE:-bttf-test-server}
[ -n "${IMAGE:-}" ] || docker build -q -t "$image" server >/dev/null
docker image inspect bttf-test-sgi >/dev/null 2>&1 || { echo "run tests/client/launch.sh first, it makes the stand-in SGI"; exit 1; }
t=$(mktemp -d)
clean() { docker rm -f dl-browser dl-sgi >/dev/null 2>&1 || true; docker network rm dl-net >/dev/null 2>&1 || true; }
trap 'clean; rm -rf "$t"' EXIT
clean; docker network create dl-net >/dev/null
cat > "$t/site.py" <<'P'
"""/get/NAME?mb=N&rate=MB_A_SECOND is a download, and /go?URL a page that opens it."""
import http.server, socketserver, time, urllib.parse
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        u = urllib.parse.urlsplit(self.path)
        self.send_response(200)
        if u.path == "/go":
            self.send_header("Content-Type", "text/html"); self.end_headers()
            self.wfile.write(b"<meta charset=utf-8><title>Page</title><script>setTimeout(()=>location='%s',1000)</script>" % urllib.parse.unquote(u.query).encode())
            return
        q = dict(urllib.parse.parse_qsl(u.query)); n = int(float(q.get("mb", 1)) * 1048576)
        self.send_header("Content-Type", "application/octet-stream"); self.send_header("Content-Length", str(n))
        self.send_header("Content-Disposition", "attachment; filename*=UTF-8''" + u.path.rpartition("/")[2]); self.end_headers()
        try:
            for i in range(0, n, 65536):
                self.wfile.write((b"%015d\n" % i * 4096)[:min(65536, n - i)]); time.sleep(65536 / 1048576 / float(q.get("rate", 50)))
        except OSError: pass
class S(socketserver.ThreadingMixIn, http.server.HTTPServer): daemon_threads = True
S(("127.0.0.1", 8000), H).serve_forever()
P
docker run -d --name dl-browser --user root --network dl-net --init --shm-size=1g --memory 3g --memory-swap 3g \
	--security-opt seccomp="$root/server/seccomp.json" --security-opt no-new-privileges -e DEAD_SECONDS=15 -v "$t/site.py:/site.py:ro" "$image" about:blank >/dev/null
# In the same container: Chromium holds back downloads from an address that is neither https nor its own machine.
docker exec -d dl-browser python3 /site.py
docker run -d --name dl-sgi --network dl-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" bttf-test-sgi \
	sh -c 'Xvfb :0 -screen 0 1600x1200x24 >/dev/null 2>&1 & sleep 1; exec mwm -display :0' >/dev/null
sgi() { docker exec -i -e DISPLAY=:0 dl-sgi "$@"; }
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
shot() { [ -z "$pictures" ] || sgi import -silent -window root png:- > "$pictures/$1.png"; }
until_true() { for _ in $(seq "$1"); do sh -c "$2" >/dev/null 2>&1 && return; sleep .5; done; return 1; }
files() { sgi sh -c 'ls Downloads 2>/dev/null | tr "\n" " "'; }
wanted() { python3 -c "
import hashlib,sys; n=int(float(sys.argv[1])*1048576); h=hashlib.md5()
for i in range(0,n,65536): h.update((b'%015d\n'%i*4096)[:min(65536,n-i)])
print(h.hexdigest())" "$1"; }
open_page() { docker exec -u browser -d -e DISPLAY=:1 dl-browser chromium "http://127.0.0.1:8000/go?$1"; }
left() { docker exec dl-browser sh -c 'ls -A /dev/shm/bttf-downloads /home/browser/Downloads 2>/dev/null | grep -v : | tr -d "\n"'; }
start() { docker exec -d -e DISPLAY=:0 dl-sgi sh -c "w/bttf > $1.log 2>&1; echo \"exit \$?\" >> $1.log"; until_true 60 "docker exec -e DISPLAY=:0 dl-sgi xdotool search --name 'BTTF\$'"; sleep 4; }

sgi /repo/tests/client/build.sh
docker exec dl-browser show-key | sgi w/bttf -setup dl-browser >/dev/null

echo "--- turned off: as before"
start off
open_page "/get/off.bin?mb=1"
until_true 20 "docker exec dl-browser test -f /home/browser/Downloads/off.bin" || true
check "stays on the server" "$(docker exec dl-browser ls /home/browser/Downloads) $(files)" "off.bin "
check "no connection for files" "$(docker logs dl-browser 2>&1 | grep -c 'bttf-gate: files' || true)" 0
echo "--- the client disappears then"
docker exec -u browser dl-browser touch /home/browser/Downloads/another-browsers.crdownload
open_page "/get/slow-off.bin?mb=200&rate=2"; sleep 4
partial() { docker exec dl-browser sh -c 'ls /home/browser/Downloads | grep -c crdownload'; }
check "a download runs" "$(partial)" 2
sgi pkill -9 -f 'w/bttf' || true
gone() { until_true 80 "! docker top dl-browser -eo pid,args | grep -q '[/]chromium/chromium'" && echo gone || echo runs; }
check "Chromium closes" "$(gone)" gone; sleep 1
check "the unfinished download is deleted, and nothing else" "$(docker exec dl-browser ls /home/browser/Downloads | tr '\n' ' ')" "another-browsers.crdownload off.bin "
start again
check "the next start brings the tabs back" "$(sgi sh -c 'for w in $(xdotool search --name "BTTF$"); do xdotool getwindowname $w; done' | grep -c '^Page')" 1
# Close it as a user does. Else these pages come back too, and start their downloads again.
sgi xdotool mousemove 700 500; sleep .5; sgi xdotool key ctrl+q; sleep .5; sgi xdotool key Return; gone >/dev/null; sleep 1
docker exec dl-browser sh -c 'rm -f /home/browser/Downloads/*'

echo "--- turned on"
sgi sh -c 'rm -rf Downloads; echo "Downloads: sgi" >> .bttf/bttf-client.conf'
start on
check "has a connection for files" "$(docker logs dl-browser 2>&1 | grep -c 'bttf-gate: files')" 1
open_page "/get/first.bin?mb=0.3"
until_true 30 "docker exec dl-sgi test -f Downloads/first.bin" || true
check "downloads go to Downloads, which it makes" "$(sgi sh -c 'md5sum < Downloads/first.bin | cut -c1-32')" "$(wanted 0.3)"
sgi sh -c 'echo "DownloadFolder: /home/sgi/other" >> .bttf/bttf-client.conf'
until_true 60 "[ \$(docker logs dl-browser 2>&1 | grep -c 'bttf-gate: files') = 2 ]" || true
check "another folder restarts the open browser" "$(docker logs dl-browser 2>&1 | grep -c 'bttf-gate: files')" 2; sleep 6
sgi sh -c 'rm -f other/*'; open_page "/get/second.bin?mb=0.3"
until_true 30 "docker exec dl-sgi test -f other/second.bin" || true
check "and downloads go there" "$(sgi sh -c 'md5sum < other/second.bin | cut -c1-32')" "$(wanted 0.3)"
sgi sh -c 'sed -i /^DownloadFolder/d .bttf/bttf-client.conf'
until_true 60 "[ \$(docker logs dl-browser 2>&1 | grep -c 'bttf-gate: files') = 3 ]" || true; sleep 6
sleep 3; sgi sh -c 'rm -f Downloads/*'  # the restarted browser has loaded the last page again
open_page "/get/small%20caf%C3%A9.bin?mb=0.3"
until_true 30 "docker exec dl-sgi sh -c 'ls Downloads/small*.bin'" || true
check "a small file arrives, with its name in Latin-1" "$(sgi sh -c 'ls Downloads | od -An -c | tr -d " \n"')" 'smallcaf351.bin\n'
check "and is whole" "$(sgi sh -c 'cat Downloads/small*.bin | md5sum | cut -c1-32')" "$(wanted 0.3)"
sgi sh -c 'rm Downloads/*; echo mine > Downloads/big.bin'
open_page "/get/big.bin?mb=300&rate=40"
sleep 5; shot arriving
check "arrives while the browser downloads" "$(files)" "big.bin big.bin.part "
most=0; for _ in $(seq 40); do n=$(docker exec dl-browser sh -c 'du -sk /dev/shm/bttf-downloads | cut -f1'); [ "$n" -le "$most" ] || most=$n; [ "$(files)" = "big.bin big.bin.part " ] || break; sleep .3; done
until_true 60 "docker exec dl-sgi test -f 'Downloads/big (1).bin'" || true
check "never replaces the user's file" "$(files)$(sgi cat Downloads/big.bin)" "big (1).bin big.bin mine"
check "a large file is whole" "$(sgi sh -c 'md5sum < "Downloads/big (1).bin" | cut -c1-32')" "$(wanted 300)"
echo "    at most $((most / 1024)) MB in the server's memory"
check "little of it is in the server's memory" "$([ "$most" -gt 0 ] && [ "$most" -lt 40000 ] && echo yes)" yes
sleep 1; shot saved
check "nothing stays on the server" "$(left)" ""

echo "--- several at once, and the SGI stands still for a while"
sgi sh -c 'rm -f Downloads/*'
for u in "one.bin?mb=70&rate=15" "two.bin?mb=50&rate=15" "same.bin?mb=40&rate=15" "same.bin?mb=20&rate=15"; do open_page "/get/$u"; sleep .3; done
until_true 30 "[ \$(docker exec dl-sgi sh -c 'ls Downloads | grep -c part') = 4 ]" || true
check "all arrive at the same time" "$(sgi sh -c 'ls Downloads | grep -c part')" 4
shot several
saver=$(sgi sh -c 'for p in $(pgrep -f "^w/bttf -into"); do [ "$(ps -o pgid= $p | tr -d " ")" != $p ] || [ "$(ps -o ppid= $p | tr -d " ")" = 1 ] || echo $p; done | tail -1')
sgi kill -STOP "$saver"; sleep 6
used() { docker exec dl-browser sh -c 'du -sk /dev/shm/bttf-downloads | cut -f1'; }
before=$(used); sleep 2; after=$(used); echo "    $((after / 1024)) MB wait for the SGI"
check "the browser waits for the SGI" "$([ "$before" = "$after" ] && [ "$after" -gt 10000 ] && [ "$after" -lt 60000 ] && echo yes)" yes
sgi kill -CONT "$saver"
until_true 60 "[ \$(docker exec dl-sgi sh -c 'ls Downloads | grep -c -v part') = 4 ]" || true
sums() { sgi sh -c 'cd Downloads; for f in *; do echo "$(md5sum < "$f" | cut -c1-32)"; done' | sort; }
check "all are whole" "$(sums)" "$(for n in 70 50 40 20; do wanted $n; done | sort)"
check "with names of their own" "$(files)" "one.bin same (1).bin same.bin two.bin "
check "nothing stays on the server" "$(left)" ""

echo "--- closing the window during a download"
open_page "/get/slow.bin?mb=100&rate=2"; sleep 5
sgi xdotool mousemove 700 500; sleep .5; sgi xdotool key ctrl+q; sleep 1; shot question
check "asks first" "$(sgi sh -c 'xdotool search --name "BTTF : Exit" | wc -l')" 1
check "and goes on meanwhile" "$(sgi sh -c 'ls Downloads | grep -c slow.bin.part')" 1

echo "--- the client disappears during a download"
sgi pkill -9 -f 'w/bttf'; until_true 20 "docker exec dl-browser sh -c '! ls -A /dev/shm/bttf-downloads | grep -q .'" || true
check "nothing stays on the server" "$(left)" ""
check "Chromium closes" "$(gone)" gone
[ $fail = 0 ] || { docker logs dl-browser 2>&1 | tail -20; sgi cat on.log; }
exit $fail

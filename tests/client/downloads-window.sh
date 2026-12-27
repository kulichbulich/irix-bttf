#!/bin/sh
# The window that lists the downloads to the SGI: when it opens, its rows, the file with the history, and the File Manager.
# usage: tests/client/downloads-window.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. IMAGE names a server image to test, else it is built. Needs Docker on Linux.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
build=$(cd "$1" && pwd); pictures=${2:-}; cd "$(dirname "$0")/../.."; root=$PWD
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
image=${IMAGE:-bttf-test-server}
[ -n "${IMAGE:-}" ] || docker build -q -t "$image" server >/dev/null
docker image inspect bttf-test-sgi-motif >/dev/null 2>&1 || { echo "run tests/client/settings.sh first, it makes the stand-in SGI"; exit 1; }
t=$(mktemp -d)
clean() { docker rm -f dw-browser dw-sgi >/dev/null 2>&1 || true; docker network rm dw-net >/dev/null 2>&1 || true; }
trap 'clean; rm -rf "$t"' EXIT
clean; docker network create dw-net >/dev/null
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
S(("", 8000), H).serve_forever()
P
docker run -d --name dw-browser --user root --network dw-net --init --shm-size=1g --memory 3g --memory-swap 3g \
	--security-opt seccomp="$root/server/seccomp.json" --security-opt no-new-privileges -v "$t/site.py:/site.py:ro" "$image" about:blank >/dev/null
docker exec -d dw-browser python3 /site.py
docker run -d --name dw-sgi --network dw-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" bttf-test-sgi-motif \
	sh -c 'Xvfb :0 -screen 0 1900x1200x24 >/dev/null 2>&1 & sleep 1; exec mwm -display :0' >/dev/null
# In place of IRIX's File Manager: it notes what it was asked.
docker exec -u root dw-sgi sh -c 'printf "#!/bin/sh\nfor a; do printf \"[%%s]\" \"\$a\"; done >> /tmp/fm.log\necho >> /tmp/fm.log\n" > /usr/sbin/fm; chmod 755 /usr/sbin/fm'
sgi() { docker exec -i -e DISPLAY=:0 dw-sgi "$@"; }
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
shot() { [ -z "$pictures" ] || sgi import -silent -window root png:- > "$pictures/$1.png"; }
until_true() { for _ in $(seq "$1"); do sh -c "$2" >/dev/null 2>&1 && return; sleep .5; done; return 1; }
open_page() { docker exec -u browser -d -e DISPLAY=:1 dw-browser chromium "http://127.0.0.1:8000/go?$1"; }
shows() { sgi sh -c 'xdotool search --onlyvisible --name "^BTTF : Downloads$" | wc -l'; }
history() { sgi sh -c 'cut -d" " -f2,4- .bttf/downloads 2>/dev/null' || true; }
# Click in the window, so many pixels from its left edge or, below 0, from its right and lower ones.
click() {
	eval "$(sgi sh -c 'xdotool getwindowgeometry --shell $(xdotool search --onlyvisible --name "^BTTF : Downloads$" | head -1)' | grep '^[XYWH][A-Z]*=' | grep -v WINDOW)"
	x=$1 y=$2; [ "$x" -ge 0 ] || x=$((WIDTH + x)); [ "$y" -ge 0 ] || y=$((HEIGHT + y))
	sgi xdotool mousemove $((X + x)) $((Y + y)) click 1; sleep 1
}
menu() { sgi xdotool mousemove 500 400 click 1; sleep .5; sgi xdotool key F10; sleep .4; for k in "$@"; do sgi xdotool key "$k"; sleep .3; done; sleep .7; }
start() { docker exec -d -e DISPLAY=:0 dw-sgi sh -c "w/bttf > $1.log 2>&1; echo \"exit \$?\" >> $1.log"; until_true 60 "docker exec -e DISPLAY=:0 dw-sgi xdotool search --name 'BTTF\$'"; sleep 4; }

sgi /repo/tests/client/build.sh >/dev/null 2>&1
docker exec dw-browser show-key | sgi w/bttf -setup dw-browser >/dev/null
sgi sh -c 'echo "Downloads: sgi" >> .bttf/bttf-client.conf'
start one

echo "--- a download starts"
sgi xdotool mousemove 500 500 click 1; sleep .5; before=$(sgi xdotool getwindowfocus)
check "closed at first" "$(shows)" 0
open_page "/get/slow.bin?mb=30&rate=3"
until_true 30 "docker exec -e DISPLAY=:0 dw-sgi xdotool search --onlyvisible --name '^BTTF : Downloads$'" || true
check "opens by itself" "$(shows)" 1; sleep 3; shot downloads-running
check "the keyboard stays with the browser" "$(sgi xdotool getwindowfocus)" "$before"
click 31 46; check "its folder icon does nothing yet" "$(sgi cat /tmp/fm.log 2>/dev/null)" ""
check "a running one isn't in the history" "$(history)" ""
until_true 40 "docker exec dw-sgi test -s .bttf/downloads" || true
check "a finished one is" "$(history)" "1 /home/sgi/Downloads/slow.bin"
check "only the user can read it" "$(sgi stat -c %a .bttf/downloads)" 600
open_page "/get/slow.bin?mb=0.2"; until_true 20 "[ \$(docker exec dw-sgi sh -c 'wc -l < .bttf/downloads') = 2 ]" || true
check "a second one keeps its own name" "$(history | head -1)" "1 /home/sgi/Downloads/slow (1).bin"
sleep 1; shot downloads-saved

echo "--- the folder icon"
click 31 46
check "the File Manager gets the file" "$(sgi cat /tmp/fm.log)" "[-A][/home/sgi/Downloads/slow (1).bin]"
sgi sh -c 'rm "Downloads/slow (1).bin" /tmp/fm.log'; sleep 11; shot downloads-moved
click 31 46
check "or only the folder, if the file is gone" "$(sgi cat /tmp/fm.log)" "[/home/sgi/Downloads]"

echo "--- names from websites"
open_page "/get/%2524%2528touch%2520x%2529%253B%2520-A%2520%2527a%2527%2520a%2520very%2520long%2520name%2520that%2520does%2520not%2520fit%2520in%2520the%2520window%2520at%2520all%2520because%2520it%2520goes%2520on.tar.gz?mb=0.1"
until_true 20 "[ \$(docker exec dw-sgi sh -c 'wc -l < .bttf/downloads') = 3 ]" || true; sleep 1; shot downloads-long
sgi rm -f /tmp/fm.log; click 31 46
name=$(history | head -1 | cut -c3-)
check "are never commands" "$(sgi cat /tmp/fm.log) $(sgi sh -c 'ls x Downloads/x 2>/dev/null')" "[-A][$name] "

echo "--- a website without https"
docker exec -u browser -d -e DISPLAY=:1 dw-browser chromium "http://dw-browser:8000/go?/get/program.exe?mb=0.1"
until_true 20 "docker exec dw-sgi test -f Downloads/program.exe" || true
check "nothing holds a program from there back" "$(sgi ls Downloads/program.exe 2>&1)" Downloads/program.exe

echo "--- closing it"
click -50 -28; check "Close" "$(shows)" 0
menu v d; check "View > Downloads" "$(shows)" 1
check "gives it the keyboard then" "$([ "$(sgi xdotool getwindowfocus)" != "$before" ] && echo yes)" yes
menu v d; check "and closes it" "$(shows)" 0
menu o d; check "the switch is saved" "$(sgi grep -c '^OpenDownloads: no' .bttf/bttf-client.conf)" 1
open_page "/get/quiet.bin?mb=0.1"; until_true 20 "[ \$(docker exec dw-sgi sh -c 'wc -l < .bttf/downloads') = 5 ]" || true; sleep 1
check "then it stays closed" "$(shows)" 0

echo "--- the browser closes during a download"
open_page "/get/stopped.bin?mb=100&rate=2"; sleep 5
sgi xdotool mousemove 700 500 click 1; sleep .5; sgi xdotool key ctrl+q; sleep 1; shot downloads-exit
# Exit, the left one of its two buttons
sgi sh -c 'eval "$(xdotool search --onlyvisible --name "BTTF : Exit" getwindowgeometry --shell)"; xdotool mousemove $((X + 45)) $((Y + HEIGHT - 33)) click 1'
until_true 20 "docker exec dw-sgi grep -q stopped .bttf/downloads" || true
check "it is noted as stopped" "$(history | head -1)" "3 /home/sgi/Downloads/stopped.bin"
until_true 20 "docker exec dw-sgi grep -q 'should be gone' one.log" || true
check "and nothing of it is left on the server" "$(sgi sh -c 'grep "  Downloads\|  Temporary\|gone" one.log' | tr -s ' ')" "bttf: Downloads nothing
bttf: Temporary files nothing
bttf: Everything that should be gone is gone."
sgi pkill -f w/bttf || true; sleep 2

echo "--- the next start"
sgi sh -c 'cp .bttf/downloads h; for i in $(seq 70); do echo "1700000000 1 5 /home/sgi/Downloads/old$i"; done >> .bttf/downloads; printf "nonsense\n1 9 9 /x\n" >> .bttf/downloads'
start two; menu v d; check "has the history" "$(shows)" 1; shot downloads-next
open_page "/get/newest.bin?mb=0.1"; until_true 30 "docker exec dw-sgi grep -q newest .bttf/downloads" || true
check "at most 50 are kept" "$(sgi sh -c 'wc -l < .bttf/downloads')" 50
listed() { docker exec -u browser dw-browser python3 -c "
import shutil, sqlite3, pathlib
h = pathlib.Path.home() / '.config/chromium/Default/History'
for n in ('', '-journal', '-wal'):
    if pathlib.Path(str(h) + n).exists(): shutil.copy(str(h) + n, '/tmp/h' + n)
print(*(r[0].rpartition('/')[2] + ' ' + str(r[1]) for r in sqlite3.connect('/tmp/h').execute('select target_path, state from downloads')))"; }
sleep 14   # Chromium writes changes of its list only every 10 seconds
check "the browser keeps no list of its own" "$(listed)" ""
click -140 -28; check "Clear History deletes the history" "$(history)" ""; shot downloads-cleared
check "and no files" "$(sgi ls Downloads/slow.bin)" Downloads/slow.bin
check "it didn't crash" "$(sgi sh -c 'cat *.log' | grep -ci 'segm\|abort\|X Error' || true)" 0
exit $fail

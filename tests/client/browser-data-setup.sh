# shellcheck shell=sh disable=SC2034,SC2154
# For browser-data.sh and restart.sh: a server, a stand-in SGI and a website, with names of their own.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
build=$(cd "$1" && pwd); pictures=${2:-}; cd "$(dirname "$0")/../.."; root=$PWD
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
image=${IMAGE:-bttf-test-server}
[ -n "${IMAGE:-}" ] || docker build -q -t "$image" server >/dev/null
docker image inspect bttf-test-sgi >/dev/null 2>&1 || { echo "run tests/client/launch.sh first, it makes the stand-in SGI"; exit 1; }
t=$(mktemp -d)
n=bd-$(basename "$0" .sh)${PART:-}
clean() { docker rm -f $n-browser $n-sgi >/dev/null 2>&1 || true; docker network rm $n-net >/dev/null 2>&1 || true; }
trap 'clean; rm -rf "$t"' EXIT
clean; docker network create $n-net >/dev/null
echo ant-bee-cow > "$t/key"; chmod 600 "$t/key"
cat > "$t/site.py" <<'P'
"""/set/X stores X in a cookie, in localStorage and in IndexedDB. /show has what is there as its title.
/once/X stores X and goes on to /plain/X, so that a restored tab doesn't store it again."""
import http.server
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        self.send_response(200); x = self.path.rpartition("/")[2]
        self.send_header("Content-Type", "text/html")
        if self.path.startswith(("/set/", "/once/")): self.send_header("Set-Cookie", f"c={x}; Max-Age=999999; Path=/")
        self.end_headers()
        if self.path.startswith("/plain/"): self.wfile.write(f"<title>plain {x}</title>".encode()); return
        self.wfile.write(("""<title>wait</title><script>
const set = %s, r = indexedDB.open('d', 1);
r.onupgradeneeded = () => r.result.createObjectStore('s');
r.onsuccess = () => {
  const s = r.result.transaction('s', set ? 'readwrite' : 'readonly').objectStore('s');
  if (set) { localStorage.l = set; s.put(set, 'k').onsuccess = () => {
    document.title = 'set ' + set; if (location.pathname.startsWith('/once/')) location.replace('/plain/' + set); }; }
  else s.get('k').onsuccess = e => document.title = 'has ' + (document.cookie || 'c=') + ' l=' + localStorage.l + ' i=' + e.target.result;
};</script>""" % (repr(x) if self.path.startswith(("/set/", "/once/")) else "''")).encode())
http.server.ThreadingHTTPServer(("127.0.0.1", 8000), H).serve_forever()
P
server() {      # a new container every time: nothing in it may matter
	docker rm -f $n-browser >/dev/null 2>&1 || true
	docker run -d --name $n-browser --user root --network $n-net --init --shm-size=1g --memory 3g --memory-swap 3g -e DEAD_SECONDS="${DEAD:-15}" \
		--security-opt seccomp="$root/server/seccomp.json" --security-opt no-new-privileges -v "$t/key:/run/secrets/browser-key:ro" \
		-v "$t/site.py:/site.py:ro" "$image" 'data:text/html,<title>Start</title>' >/dev/null
	docker exec -d $n-browser python3 /site.py
}
server
docker run -d --name $n-sgi --network $n-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" bttf-test-sgi \
	sh -c 'Xvfb :0 -screen 0 1600x1200x24 >/dev/null 2>&1 & sleep 1; exec mwm -display :0' >/dev/null
sgi() { docker exec -i -e DISPLAY=:0 $n-sgi "$@"; }
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
shot() { [ -z "$pictures" ] || sgi import -silent -window root png:- > "$pictures/$1.png"; }
until_true() { for _ in $(seq "$1"); do sh -c "$2" >/dev/null 2>&1 && return; sleep .5; done; return 1; }
title() { sgi sh -c 'for w in $(xdotool search --name "BTTF$"); do xdotool getwindowname $w; done' | sed -n 's/ - BTTF$//p' | head -1; }
page() { docker exec -u browser -d -e DISPLAY=:1 $n-browser chromium --user-data-dir=/dev/shm/bttf-browser "http://127.0.0.1:8000/$1"; }
shows() { for _ in $(seq 40); do [ "$(title)" != "$1" ] || break; sleep .5; done; check "$2" "$(title)" "$1"; }
start() { docker exec -d -e DISPLAY=:0 $n-sgi sh -c "w/bttf > $1.log 2>&1; echo \"exit \$?\" >> $1.log"; for _ in $(seq 60); do [ -z "$(title)" ] || break; sleep .5; done; sleep 2; }
leave() { sgi xdotool mousemove 700 500; sleep .5; sgi xdotool key ctrl+q; until_true 60 "docker exec $n-browser sh -c '! test -e /dev/shm/bttf-browser'" || true; sleep 1; }
left() { docker exec $n-browser sh -c 'ls -d /dev/shm/bttf-browser /home/browser/.cache/bttf-browser/user 2>/dev/null; ls /dev/shm | grep bttf-copy; true' | tr '\n' ' '; }
running() { docker top $n-browser -eo pid,args | grep -c '[/]chromium/chromium' || true; }
mark() { sgi sh -c 'test -e .bttf/browser/chromium/open && echo open || echo closed'; }

sgi /repo/tests/client/build.sh 2>/dev/null
sgi w/bttf -setup $n-browser < "$t/key" >/dev/null


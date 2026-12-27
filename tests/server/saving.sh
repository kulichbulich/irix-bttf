#!/bin/sh
# The user saves in the Downloads folder only, and never sees the server's files: tries every way to a file dialog that we know.
# policies.sh has the addresses.
# usage: tests/server/saving.sh IMAGE [PICTURES]    Needs Docker on Linux, and the stand-in SGI that tests/client/launch.sh makes.
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
set -eu
image=$1 pictures=${2:-}; cd "$(dirname "$0")/../.."
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
docker image inspect bttf-test-sgi >/dev/null 2>&1 || { echo "run tests/client/launch.sh first, it makes the stand-in SGI"; exit 1; }
t=$(mktemp -d); chmod 755 "$t"
clean() { docker rm -f saving-browser saving-screen >/dev/null 2>&1 || true; docker network rm saving-net >/dev/null 2>&1 || true; }
trap 'clean; rm -rf "$t"' EXIT
clean; docker network create saving-net >/dev/null
cat > "$t/site.py" <<'P'
import base64, http.server
PAGE = b"""<title>Page</title><style>*{margin:0}.r{position:absolute;left:0;width:600px;height:80px;display:block;font-size:30px}</style>
<a class=r style=top:0 href=/link.bin>link</a><img class=r style=top:90px src=/picture.png>
<input type=file class=r style=top:180px><input type=file webkitdirectory class=r style=top:270px>
<button class=r style=top:360px onclick="document.title=['showOpenFilePicker','showSaveFilePicker','showDirectoryPicker'].filter(n=>n in window).join()||'no pickers'">pickers</button>
<button class=r style=top:450px onclick="print();document.title='printed'">print</button>"""
PICTURE = base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==")
def pdf():
    out, at = b"%PDF-1.4\n", []
    for i, x in enumerate((b"<</Type/Catalog/Pages 2 0 R>>", b"<</Type/Pages/Kids[3 0 R]/Count 1>>", b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 300 300]>>")):
        at.append(len(out)); out += b"%d 0 obj%s endobj\n" % (i + 1, x)
    return out + b"xref\n0 4\n0000000000 65535 f \n" + b"".join(b"%010d 00000 n \n" % a for a in at) + b"trailer<</Size 4/Root 1 0 R>>\nstartxref\n%d\n%%%%EOF" % len(out)
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        kind, body = {"/picture.png": ("image/png", PICTURE), "/link.bin": ("application/octet-stream", b"x" * 5000),
                      "/paper.pdf": ("application/pdf", pdf())}.get(self.path, ("text/html", PAGE))
        self.send_response(200); self.send_header("Content-Type", kind); self.end_headers(); self.wfile.write(body)
http.server.ThreadingHTTPServer(("127.0.0.1", 8000), H).serve_forever()
P
docker run -d --name saving-screen --network saving-net --init bttf-test-sgi \
	sh -c 'Xvfb :0 -screen 0 1200x900x24 -listen tcp -ac >/dev/null 2>&1 & sleep 1; exec mwm -display :0' >/dev/null
docker run -d --name saving-browser --network saving-net --user browser --init --shm-size=1g --security-opt seccomp=server/seccomp.json \
	--security-opt no-new-privileges -e DISPLAY=saving-screen:0 -v "$t/site.py:/site.py:ro" --entrypoint python3 "$image" /site.py >/dev/null
b() { docker exec saving-browser "$@"; }
# As if the user had chosen another folder, before that was off. The scrollbars come from irix-theme, which doesn't run here.
b sh -c 'mkdir -p ~/Downloads ~/other ~/.config/chromium/Default ~/.config/irix-look/scrollbars
	echo "{\"download\":{\"default_directory\":\"$HOME/other\",\"prompt_for_download\":true}}" > ~/.config/chromium/Default/Preferences
	echo "{\"manifest_version\":3,\"name\":\"Scrollbars\",\"version\":\"1\"}" > ~/.config/irix-look/scrollbars/manifest.json'
x() { docker exec -e DISPLAY=:0 saving-screen xdotool "$@"; }
windows() { docker exec -e DISPLAY=:0 saving-screen sh -c 'for w in $(xdotool search --onlyvisible --name . 2>/dev/null); do xdotool getwindowname $w; done | sort -u'; }
failed=0
ok() { echo "ok: $1"; }
bad() { failed=1; echo "FAIL: $1"; echo "  $2"; }
picture() { [ -z "$pictures" ] || docker exec -e DISPLAY=:0 saving-screen import -silent -window root png:- > "$pictures/$1.png"; }
# No window but the browser's own may be there.
alone() {
	sleep 1.5; picture "$2"; now=$(windows)
	case $now in *Chromium) [ "$(echo "$now" | wc -l)" = 1 ] && ok "$1: no dialog" || bad "$1" "$now";; *) bad "$1" "$now";; esac
	x key Escape; sleep .3
}
# Our entry is UP places from the end of the right-click menu.
saves() { # WHAT FILE X Y UP
	x mousemove "$3" "$4" click 3; sleep .8; picture "menu-$2"
	for i in $(seq "$5"); do x key Up; sleep .2; done
	x key Return
	for i in $(seq 25); do b test -s "/home/browser/Downloads/$2" && break; sleep .2; done
	if b test -s "/home/browser/Downloads/$2"; then ok "$1 is saved in Downloads"; else bad "$1" "$(b ls -A /home/browser/Downloads)"; fi
	x key Escape
}
titled() { for i in $(seq 30); do case $(windows) in *"$1"*) return;; esac; sleep .3; done; bad "waiting for $1" "$(windows)"; return 1; }
go() { x key ctrl+l; x type "$1"; x key Return; }

docker exec -d saving-browser start-chromium http://127.0.0.1:8000/
titled "Page - " || exit 1; sleep 2
saves "a link" link.bin 100 135 2
saves "a picture" picture.png 100 225 2
x key ctrl+s; alone "Ctrl+S" ctrl-s
x key ctrl+o; alone "Ctrl+O" ctrl-o
x key ctrl+p; alone "Ctrl+P" ctrl-p
x mousemove 100 495 click 1; titled "no pickers" && ok "websites see no file pickers"
x mousemove 100 585 click 1; titled "printed" && alone "a website that prints" print
# After an upload, Chromium says in a bar above the page that it isn't allowed, so load the page again without it.
x mousemove 60 300 click 1; alone "a website's upload button" upload
x key ctrl+w; docker exec -d saving-browser start-chromium http://127.0.0.1:8000/; titled "Page - " || exit 1; sleep 2
x mousemove 60 390 click 1; alone "a website's upload button for folders" upload-folder
go http://127.0.0.1:8000/paper.pdf; titled "paper.pdf" || exit 1; sleep 2
saves "a PDF that is open" paper.pdf 700 400 2
others=$(b sh -c 'ls -A ~/other')
[ -z "$others" ] && ok "nothing went to the folder chosen before" || bad "the folder chosen before" "$others"
exit $failed

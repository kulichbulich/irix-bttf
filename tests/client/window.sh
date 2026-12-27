#!/bin/sh
# Opens the browser in its window with menus and a status bar, and uses both.
# usage: tests/client/window.sh BUILD [PICTURES]
# BUILD is made by client/viewer/layout.sh. Screenshots go to PICTURES. Needs Docker on Linux.
# This is Linux's Motif 2.3; the window on an SGI has to be tried there.
# KEEP=1 leaves the containers running. SCREEN=1024x768x8 tries an Indy's screen;
# with NAME=other, that can run at the same time.
set -eu
build=$(cd "$1" && pwd); pictures=${2:-}; cd "$(dirname "$0")/../.."; root=$PWD
[ -z "$pictures" ] || { mkdir -p "$pictures"; pictures=$(cd "$pictures" && pwd); }
n=${NAME:-mw}; image=${IMAGE:-mw-browser}; screen=${SCREEN:-1600x1200x24}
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
page='data:text/html,<title>First page</title><body onkeydown="document.title=event.key+(event.ctrlKey?1:0);if(event.key==`y`){p=open(``,`p`,`width=400,height=300`);p.document.title=`Popup`;p.setTimeout(`opener.document.title=1984`,3000)}"><h1>one</h1>'
long=a-ridiculously-long-name-for-a-server.in-a-far-away-corner.of-the-lab.test
docker run -d --name $n-browser --user root --network $n-net --network-alias $long --init --shm-size=1g --memory 1500m --memory-swap 1500m \
	--security-opt seccomp="$root/server/seccomp.json" --security-opt no-new-privileges \
	-v "$t/key:/run/secrets/browser-key:ro" "$image" "$page" >/dev/null
docker run -d --name $n-sgi --network $n-net --init -v "$build/tuned:/src:ro" -v "$root:/repo:ro" mw-sgi \
	sh -c "Xvfb :0 -screen 0 $screen >/dev/null 2>&1 & sleep 1; exec mwm -display :0" >/dev/null

sgi() { docker exec -i -e DISPLAY=:0 $n-sgi "$@"; }
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
shot() { [ -z "$pictures" ] || sgi import -silent -window root png:- > "$pictures/$1.png"; }
window() { sgi sh -c 'xwininfo -root -tree | sed -n "s/.*\"\(.*\)\": (\"'"$1"'\".*)  *\([0-9]*x[0-9]*\)+.*/\1 \2/p" | grep -v " 1x1$"'; }
title() { window bttf | sed -n '1s/ [0-9x]*$//p'; }
height() { window bttf | sed -n '1s/.*x//p'; }
press() { for k in "$@"; do sgi xdotool key "$k"; sleep 0.5; done; }
# Motif closes a menu again when Alt goes up too soon after the letter.
alt() { sgi sh -c "xdotool keydown alt; sleep 0.2; xdotool keydown $1; sleep 0.2; xdotool keyup $1; sleep 0.2; xdotool keyup alt; sleep 0.3"; }
errors() { sgi sh -c 'xwininfo -root -tree | grep -c "BTTF : Error"' || true; }
start() { docker exec -d -e DISPLAY=:0 $n-sgi sh -c "w/bttf ${2:-} > $1.log 2>&1; echo \"exit \$?\" >> $1.log"
	for _ in $(seq 60); do [ -z "$(window bttf-viewer || true)" ] && [ "$(errors)" = 0 ] || break; sleep 1; done; sleep 3; }

sgi /repo/tests/client/build.sh
check "it doesn't use the Athena widgets" "$(sgi sh -c 'ldd w/bttf | grep -c Xaw' || true)" 0
sgi w/bttf -setup $n-browser < "$t/key" >/dev/null
sgi sh -c 'printf "Warned: yes\nMaxSize: none\nOther: kept\n" >> .bttf/bttf-client.conf'

start first "-label 'testing the label'"
check "the page's title is the window's" "$(title)" "First page - BTTF"
[ "${screen%x*}" != 1600x1200 ] || check "the picture has its full size" "$(window bttf-viewer)" "First page - Chromium 1280x960"
sgi xdotool mousemove --sync $(sgi sh -c 'xdotool search --class bttf-viewer getwindowgeometry | sed -n "s/.*Position: \([0-9]*\),\([0-9]*\).*/\1 \2/p" | head -1' | awk '{print $1+300, $2+400}') click 1
sleep 3; shot connected
press a
check "typing over the picture reaches the page" "$(title)" "a0 - BTTF"
sgi xdotool mousemove 2 2; sleep 0.5
sgi sh -c 'xdotool windowfocus $(xdotool search --name "a0 - BTTF" | head -1)'; sleep 0.5
press b
check "so does typing with the mouse elsewhere" "$(title)" "b0 - BTTF"

echo "--- the pointer leaves the picture"
# Where the browser's pointer is, and whether it is over the browser.
there() { docker exec -i -u browser $n-browser python3 - <<'P'
from Xlib import display
p = display.Display(":1").screen().root.query_pointer()
print(p.root_x, p.root_y, "outside" if p.child and p.child.get_geometry().width == 1 else "inside")
P
}
corner=$(window bttf-viewer | sed 's/.* \([0-9]*\)x.*/\1/' | awk '{print $1 - 1}')
# The last column is its place on the screen. The viewer also has a hidden window of 1x1.
at=$(sgi sh -c 'xwininfo -root -tree | grep "\"bttf-viewer\"" | grep -v " 1x1+" | sed "s/.*+\([0-9]*\)+\([0-9]*\)$/\1 \2/"')
over() { sgi xdotool mousemove $(echo $at | awk -v x=$1 -v y=$2 '{print $1+x, $2+y}'); sleep 0.5; }
over 310 410
check "over the picture, both are in the same place" "$(there)" "310 410 inside"
sgi xdotool mousemove 2 2; sleep 0.5
check "elsewhere, the browser's is outside" "$(there)" "$corner 0 outside"
over 310 410; sgi xdotool mousedown 1; sgi xdotool mousemove 2 2; sleep 0.5
check "but not while a button is down" "$(there)" "0 0 inside"
sgi xdotool mouseup 1; sleep 0.5
check "and again when it is let go" "$(there)" "$corner 0 outside"
over 310 410; press F10; sleep 0.3; press Escape Escape; over 60 20; alt g; sleep 1.5; shot go-menu; press Escape Escape
sgi xdotool mousemove 2 2

echo "--- one window"
windows() { docker exec -i -u browser $n-browser python3 - <<'P'
from Xlib import display
d = display.Display(":1")
print(len(d.screen().root.get_full_property(d.intern_atom("_NET_CLIENT_LIST"), 0).value))
P
}
over 310 410; press ctrl+n; sleep 2
check "Ctrl+N opens a tab instead" "$(windows), $([ "$(title)" != "Control1 - BTTF" ] && echo another page)" "1, another page"
press ctrl+w; sleep 1
# The page saw Ctrl go down.
check "and closing it goes back" "$(title)" "Control1 - BTTF"
press ctrl+shift+n; sleep 2
check "there are no incognito windows" "$(windows), $(title)" "1, N1 - BTTF"
over 310 410; sgi xdotool click 1; press y; sleep 2; shot popup
check "a pop-up is a tab" "$(windows), $(title)" "1, Popup - BTTF"
sleep 2; press ctrl+w; sleep 1
check "and can still talk to its page" "$(title)" "1984 - BTTF"
sgi xdotool mousemove 2 2

echo "--- another size"
# The sizes of the picture here, of the server's screen and of the browser in it.
sizes() { echo "$(window bttf-viewer | sed 's/.* //') $(docker exec -i -u browser $n-browser python3 - <<'P'
from Xlib import display
d = display.Display(":1")
root = d.screen().root
g = root.get_geometry()
w = d.create_resource_object("window", root.get_full_property(d.intern_atom("_NET_CLIENT_LIST"), 0).value[0]).get_geometry()
print(f"{g.width}x{g.height} {w.width}x{w.height}")
P
)"; }
resize() { sgi sh -c "xdotool windowsize \$(xdotool search --class BttfClient | tail -1) $1 $2"; sleep "${3:-3}"; }
# How many pixels differ from the server's own picture.
differ() {
	docker exec -i -u browser $n-browser python3 - <<'P' | docker exec -i $n-sgi sh -c 'cat > server.ppm'
import sys
from Xlib import X, display
root = display.Display(":1").screen().root
g = root.get_geometry()
d = root.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xffffffff).data
o = bytearray(g.width * g.height * 3)
o[0::3], o[1::3], o[2::3] = d[2::4], d[1::4], d[0::4]
sys.stdout.buffer.write(b"P6 %d %d 255\n" % (g.width, g.height) + o)
P
	sgi sh -c 'import -silent -window $(xwininfo -root -tree | grep "\"bttf-viewer\"" | grep -v " 1x1+" | awk "{print \$1}") here.png
		compare -metric AE server.ppm here.png null: 2>&1' || true
}
first=$(window bttf | sed -n '1s/.* //p'); fw=${first%x*}; fh=${first#*x}
pw=$(window bttf-viewer | sed 's/.* \([0-9]*\)x.*/\1/'); ph=$(window bttf-viewer | sed 's/.*x//')
want() { echo "$1x$2 $1x$2 $1x$2"; }
resize $((fw - 200)) $((fh - 100)); shot smaller
check "a smaller window gets a smaller browser" "$(sizes)" "$(want $((pw - 200)) $((ph - 100)))"
[ "${screen##*x}" != 24 ] || check "with an exact picture" "$(differ | sed 's/ .*//')" 0
if [ "${screen%x*}" = 1600x1200 ]; then
	resize $((fw + 150)) $((fh + 77)); shot larger
	check "a larger window gets a larger one" "$(sizes)" "$(want $((pw + 150)) $((ph + 77)))"
	check "with an exact picture too" "$(differ | sed 's/ .*//')" 0
fi
for d in 10 60 120 30 90; do resize $((fw - d)) $((fh - d)) 0.1; done; sleep 3
check "after many changes the last one counts" "$(sizes)" "$(want $((pw - 90)) $((ph - 90)))"
resize 500 400; shot scrolls
check "a very small window scrolls" "$(sizes)" "$(want 640 480)"
resize $fw $fh
check "and it goes back" "$(sizes)" "$(want $pw $ph)"
# The largest picture that the window manager lets the window have.
limits() {
	set -- $(sgi sh -c 'for w in $(xdotool search --class BttfClient); do xprop -id $w WM_NORMAL_HINTS; done' |
		sed -n 's/.*maximum size: \([0-9]*\) by \([0-9]*\).*/\1 \2/p') \
		$(window bttf | sed -n '1s/.* //p' | tr x ' ') $(window bttf-viewer | sed 's/.* //' | tr x ' ')
	echo "$(($1 - $3 + $5))x$(($2 - $4 + $6))"
}
check "the settings can lift the limit" "$(limits)" 8192x8192
maximum() { sgi sed -i "s/^MaxSize.*/MaxSize: $1/" .bttf/bttf-client.conf; sleep 5; }
maximum 900x600; shot limited
check "a smaller maximum shrinks the open window" "$(sizes) $(limits)" "$(want 900 600) 900x600"
maximum none
check "a larger one leaves it as it is" "$(sizes) $(limits)" "$(want 900 600) 8192x8192"
resize $fw $fh

echo "--- menus"
press F10; shot file-menu; press Escape Escape
before=$(height); picture=$(window bttf-viewer | sed 's/.* //'); alt v; shot view-menu
press s; sleep 1
after=$(height); shot no-bar
check "View > Status Bar hides it, and the window shrinks" "$([ "$after" -lt "$before" ] && echo yes)" yes
check "the picture keeps its size" "$(window bttf-viewer | sed 's/.* //')" "$picture"
check "the choice is saved" "$(sgi grep -c '^StatusBar: no$' .bttf/bttf-client.conf || true)" 1
alt e; press a; sleep 1
check "a menu entry reaches the page as a shortcut" "$(title)" "a1 - BTTF"
for e in "e u z1" "e t x1" "e c c1" "e p v1" "v i =1" "v o -1" "v n 01"; do
	set -- $e; alt "$1"; press "$2"; sleep 0.5
	check "menu $1, entry $2" "$(title)" "$3 - BTTF"
done
sgi xdotool mousemove 400 500; sleep 0.3; alt h; shot help-menu
press p; sleep 1; shot product
check "Alt works with the mouse over the picture, and Help answers" "$(sgi sh -c 'xwininfo -root -tree | grep -c "BTTF : Product"')" 1
press Return; sleep 0.5; sgi xdotool mousemove 400 500; press F8; sleep 0.5
check "F8 goes to the page too" "$(title)" "F80 - BTTF"

echo "--- memory"
alt v; press s; sleep 1
figures() { sgi sh -c 'for w in $(xwininfo -root -tree | grep "\"bttf-viewer\"" | grep -v " 1x1+" | sed "s/^ *\(0x[0-9a-f]*\).*/\1/"); do xprop -id $w _BTTF_MEMORY; done' | sed -n 's/.*= "\([0-9]* [0-9]*\) .*"/\1/p'; }
dialogs() { sgi xdotool search --onlyvisible --name "^BTTF : $1\$" 2>/dev/null | wc -l | tr -d ' '; }
# Use memory up to PERCENT of the limit for SECONDS. Linux stops this program first.
fill() { docker exec -i -u browser $n-browser python3 - "$1" "$2" <<'P' || true
import sys, time
open("/proc/self/oom_score_adj", "w").write("1000")
g = lambda n: int(open("/sys/fs/cgroup/memory." + n).read())
held = []
while g("current") < g("max") * int(sys.argv[1]) // 100:
    held.append(b"x" * (20 << 20)); time.sleep(0.02)
time.sleep(float(sys.argv[2]))
P
}
check "the server says how much memory it uses" "$(figures | grep -c '^[0-9][0-9]* 0$')" 1
shot memory-low
check "without a warning" "$(dialogs Memory)" 0
fill 90 3 & sleep 4; shot memory-high; wait $!
check "it warns once the memory is almost full" "$(dialogs Memory)" 1
press Return; sleep 1
check "and the warning goes away" "$(dialogs Memory)" 0
fill 200 1 2>/dev/null; sleep 2; shot memory-out
# Linux itself now and then counts one stopped program twice.
check "a stopped program is counted" "$(figures | sed 's/.* //; s/^[1-9][0-9]*$/yes/')" yes
check "and the window says so" "$(dialogs "Out of Memory")" 1
press Return; sleep 1
sgi xdotool mousemove 400 500; alt o; press m; sleep 0.5
check "the warning can be turned off" "$(sgi grep MemoryWarning .bttf/bttf-client.conf)" "MemoryWarning: no"
fill 90 2
check "and stays away then" "$(dialogs Memory)" 0
sgi xdotool mousemove 400 500; alt o; press m; sleep 0.5; alt v; press s; sleep 1
press ctrl+q; sleep 2
check "Ctrl+Q closes the window" "$(window bttf || true)" ""
check "and the launcher ends well" "$(sgi tail -1 first.log)" "exit 0"
check "the client knows what the server can do" "$(sgi sed -n 's/^Server: [^ ]* 5902 [^ ]* //p' .bttf/bttf-client.conf)" "files=1 heartbeat=1"
check "nothing is left running" "$(sgi sh -c 'pgrep -c "bttf"' || true)" 0

check "the last size is saved" "$(sgi sed -n "s/^LastSize: //p" .bttf/bttf-client.conf)" "${pw}x$ph"
sgi sed -i "/MaxSize/d; s/^LastSize.*/LastSize: 700x600/" .bttf/bttf-client.conf
sgi sh -c 'echo "Size: last" >> .bttf/bttf-client.conf'
start hanging "-geometry +30+40"
check "it can open with the last size" "$(window bttf-viewer | sed "s/.* //")" 700x600
case $screen in 1024x768x*) most=1024x768;; *) most=1280x960;; esac    # never larger than the screen
check "without a setting, it grows no larger than usual" "$(limits)" $most
check "-geometry chooses the place" "$(sgi sh -c 'xwininfo -id $(xdotool search --class BttfClient | tail -1) | sed -n "s/.*-geometry [0-9x]*//p"')" "+30+40"
press ctrl+q; sleep 3

echo "--- a long name and a narrow window"
# The padlock, 11 pixels wide or 22 with the shield, right of the button and inside the window: prints 1 if so.
lock_shows() { sgi sh -c 'id=$(xdotool search --class BttfClient | tail -1); eval $(xdotool getwindowgeometry --shell $id)
	xwininfo -tree -id $id | sed -n "s/.* \(11\|22\)x[0-9]*+[-0-9]*+[-0-9]*  *+\([-0-9]*\)+\([-0-9]*\)$/\1 \2 \3/p" |
	awk -v x=$X -v w=$WIDTH -v y=$Y -v h=$HEIGHT "\$3 > y + h - 30 && \$2 > x + 85 && \$2 + \$1 <= x + w {n++} END {print n + 0}"'; }
narrow() { sgi sh -c 'xdotool windowsize $(xdotool search --class BttfClient | tail -1) '"$1"' 500'; sleep 2; shot "narrow-$1"; }
sgi sed -i "s/^Host: .*/Host: $long/; s/^StatusBar/Was&/" .bttf/bttf-client.conf
start long
check "the padlock shows beside a long name" "$(lock_shows)" 1
for w in 700 500 320; do narrow $w; check "and in a window $w wide" "$(lock_shows)" 1; done
narrow 700; check "and in a wider one again" "$(lock_shows)" 1
press ctrl+q; sleep 3
sgi sed -i "s/^Host: .*/Host: $n-browser/; s/^WasStatusBar/StatusBar/" .bttf/bttf-client.conf
start hanging "-geometry +30+40"
sgi pkill -STOP -f "^bttf-viewer"; press ctrl+q; sleep 4
check "a viewer that hangs ends with the window" "$(sgi pgrep -c bttf || true)" 0

sgi sed -i "/Size/d" .bttf/bttf-client.conf
start second
check "it opens without the status bar" "$(height)" "$after"
alt v; press s; sleep 1
check "the bar comes back" "$(height)" "$before"
check "other lines of the settings are kept" "$(sgi sh -c 'grep -c "^StatusBar" .bttf/bttf-client.conf; grep Other .bttf/bttf-client.conf; stat -c %a .bttf/bttf-client.conf' | tr '\n' ' ')" "0 Other: kept 600 "

echo "--- encryption"
sealed() { sgi sh -c 'xprop -id $(xwininfo -root -tree | grep "\"bttf-viewer\"" | grep -v " 1x1+" | awk "{print \$1}") _BTTF_ENCRYPTION' | sed 's/.*= //'; }
# The red of the open padlock is nowhere else in the status bar.
bar_red() { sgi sh -c 'import -silent -window $(xdotool search --class BttfClient | tail -1) -gravity south -crop x26+0+0 -depth 8 -format %c histogram:info:- | grep -c -i "#FF0000"' || true; }
check "it is on from the start" "$(sealed), red $(bar_red)" '"1", red 0'
check "the padlock is there" "$(shot locked; echo ok)" ok
sgi sh -c 'echo "Encryption: none" >> .bttf/bttf-client.conf'; sleep 3
[ "${screen##*x}" != 24 ] || check "the settings turn it off in the open window" "$(sealed), red $(bar_red)" '"0", red 1'
shot unlocked
over 310 410; press c; sleep 1
check "the browser goes on" "$(title)" "c0 - BTTF"
[ "${screen##*x}" != 24 ] || check "with an exact picture" "$(differ | sed 's/ .*//')" 0
sgi sed -i "/^Encryption/d" .bttf/bttf-client.conf; sleep 3; press d; sleep 1
check "and on again" "$(sealed), red $(bar_red), $(title)" '"1", red 0, d0 - BTTF'
[ "${screen##*x}" != 24 ] || check "still with an exact picture" "$(differ | sed 's/ .*//')" 0
# The switch is at the far left of the status bar.
switch() { sgi sh -c 'eval $(xdotool getwindowgeometry --shell $(xdotool search --class BttfClient | tail -1)); xdotool mousemove $((X + 15)) $((Y + HEIGHT - 13)) click 1'; sleep "${1:-2}"; }
saved() { sgi sed -n 's/^Encryption: //p' .bttf/bttf-client.conf; }
green() { sgi sh -c 'import -silent -window $(xdotool search --class BttfClient | tail -1) -gravity southwest -crop 60x26+0+0 -depth 8 -format %c histogram:info:- | grep -c -i "#00B000"' || true; }
# The padlock beside it, right of the slider's red
lock_red() { sgi sh -c 'import -silent -window $(xdotool search --class BttfClient | tail -1) -gravity southwest -crop 25x26+30+0 -depth 8 -format %c histogram:info:- | grep -c -i "#FF0000"' || true; }
[ "${screen##*x}" != 24 ] || check "the switch is green" "$(green)" 1
switch; shot switched-off
check "the switch turns it off" "$(sealed), $(saved), green $(green)" '"0", none, green 0'
[ "${screen##*x}" != 24 ] || check "and opens the padlock beside it" "$(lock_red)" 1
switch; shot switched-on
check "and on" "$(sealed), $(saved)" '"1", '
check "with a locked padlock" "$(lock_red)" 0
sgi xdotool mousemove 400 500; alt o; press e; shot encryption-menu; press o; sleep 2
check "so does the menu, off" "$(sealed), $(saved)" '"0", none'
alt o; press e o; sleep 2
check "and on" "$(sealed), $(saved)" '"1", '
sgi xdotool mousemove 2 2

alt o; press s; sleep 2; shot settings
check "Options opens the settings" "$(sgi pgrep -c -f bttf-settings || true)" 1
sgi pkill -f bttf-settings || true
docker stop -t 2 $n-browser >/dev/null; sleep 6; shot lost
lost() { sgi sh -c 'xwininfo -root -tree | grep -c "BTTF : Session Interrupted"' || true; }
check "losing the server is shown, and the window stays" "$(lost) $(window bttf | wc -l | tr -d ' ')" "1 1"
sgi pkill bttf || true; sleep 1
start third; sleep 2; shot error
check "so is a server that isn't there" "$(errors)" 1
# A server that greets with another number. The message must name the half to update.
greets() { # NUMBER NAME
	sgi pkill bttf || true; sleep 1
	sgi sed -i "s/^Host:.*/Host: 127.0.0.1/" .bttf/bttf-client.conf
	docker exec -d $n-sgi perl -MIO::Socket::INET -e '
		$s = IO::Socket::INET->new(Listen => 1, LocalPort => 5902, ReuseAddr => 1) or die;
		$c = $s->accept; print $c "WHISPERER $ARGV[0] ", "0" x 32, "\n"; $c->flush; sleep 1' "$1"
	sleep 1; start "$2"; sleep 2; shot "$2"
}
greets 1 oldserver
check "an older server is shown" "$(errors)" 1
check "and named as the one to update" "$(sgi grep -c "server is older\|bttf-server.sh update" oldserver.log)" 2
greets 4 oldclient
check "an older client is shown" "$(errors)" 1
check "and where to get a newer one" "$(sgi grep -c "client is older\|irix-bttf/releases" oldclient.log)" 2
[ $fail = 0 ] || sgi sh -c 'tail -n 8 *.log'
exit $fail

#!/bin/sh
# Checks the launcher's own logic on any Unix with a C compiler and X11 headers.
# usage: tests/client/logic.sh       (set CFLAGS and LDFLAGS to find X11)
set -eu
cd "$(dirname "$0")/../.."; root=$PWD
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
mkdir -p "$t/bin" "$t/home" "$t/schemes/Test"
${CC:-cc} -O1 -w -c -o "$t/secure.o" -Iserver/secure/monocypher server/secure/secure.c
${CC:-cc} -O1 -w -c -o "$t/cipher.o" server/secure/cipher.c
${CC:-cc} -O1 -w -c -o "$t/monocypher.o" server/secure/monocypher/monocypher.c
CFLAGS="${CFLAGS:-} -Iserver/secure"
${CC:-cc} -std=c89 -pedantic -Wall -Wextra -Wno-deprecated-declarations -g -fsanitize=address,undefined \
	-D_DEFAULT_SOURCE -DALONE -Wno-unused-parameter -DSCHEMES="\"$t/schemes\"" ${CFLAGS:-} -o "$t/bin/bttf" client/bttf-client.c client/files.c "$t/secure.o" "$t/cipher.o" "$t/monocypher.o" ${LDFLAGS:-} -lX11
export HOME="$t/home"
fail=0
check() { if [ "$2" = "$3" ]; then echo "ok: $1"; else echo "FAIL: $1"; echo "  got:    $2"; echo "  wanted: $3"; fail=1; fi; }
run() { "$t/bin/bttf" "$@" 2>&1 || true; }

cat > "$t/schemes/Test/BaseColorPalette" <<'P'
! comment
#define TextForeground #010101
#ifdef GAMMA_2_4
#define BasicBackground #242424
#endif
#ifdef GAMMA_1_0
#define BasicBackground   #101010
# define TextFieldBackground #111111
#define Unwanted #ffffff
#else
#define BasicBackground #999999
#endif
#ifdef GAMMA_1_7
#define BasicBackground #171717
#endif
P
check "no scheme" "$(run -colours)" "No colour scheme found. The browser will use its default."
printf '*sgiMode:\ttrue\n*scheme:\tTest\n' > "$HOME/.Sgiresources"
check "takes the GAMMA_1_0 colours" "$(run -colours)" "BasicBackground: #101010
TextForeground: #010101
TextFieldBackground: #111111"
mkdir -p "$t/schemes/Base" "$HOME/.desktop-$(hostname)/schemes/Base"
cat > "$t/schemes/Base/FontPalette" <<'P'
#ifdef USE_SMALL_FONTS
#define ObliqueLabelFont -*-helvetica-bold-o-normal-*-12-*-*-*-*-*-iso8859-1
#else
#define ObliqueLabelFont -*-helvetica-bold-o-normal-*-14-*-*-*-*-*-iso8859-1
#endif
P
check "takes the font from Base" "$(run -colours | tail -1)" "ObliqueLabelFont: -*-helvetica-bold-o-normal-*-14-*-*-*-*-*-iso8859-1"
echo '#define ObliqueLabelFont -*-times-bold-o-normal-*-18-*' > "$HOME/.desktop-$(hostname)/schemes/Base/FontPalette"
printf '#define BasicBackground #222222\n#define ButtonBackground #333333\n' > "$t/schemes/Base/BaseColorPalette"
check "colours the scheme leaves out come from Base" "$(run -colours | grep -i background | head -3 | tr '\n' ' ')" "BasicBackground: #101010 TextFieldBackground: #111111 ButtonBackground: #333333 "
check "the user's own font wins" "$(run -colours | tail -1)" "ObliqueLabelFont: -*-times-bold-o-normal-*-18-*"
printf '*scheme: ../Test\n' > "$HOME/.Sgiresources"
check "a scheme name can't be a path" "$(run -colours)" "No colour scheme found. The browser will use its default."

for g in 5 800x600 800x600+1+1 +1 ++; do run -geometry "$g"; done | sort | uniq -c > "$t/usage"
check "only a place is taken as a place" "$(wc -l < "$t/usage" | tr -d ' ') $(grep -c '5 bttf: usage' "$t/usage")" "1 1"
check "a label comes last" "$(run -label x -geometry +1+1 | grep -c usage) $(run -geometry +1+1 -label x)" "1 bttf: Not set up yet. Run: bttf -settings"
check "not set up" "$(run)" "bttf: Not set up yet. Run: bttf -settings"
check "asks for the server first" "$(DISPLAY=none:9 run)" first
printf 'Port: 5902\n' > "$HOME/.bttf/bttf-client.conf"; chmod 600 "$HOME/.bttf/bttf-client.conf"
check "incomplete settings" "$(run)" "bttf: The settings are incomplete. Run: bttf -settings"
rm "$HOME/.bttf/bttf-client.conf"
echo a-b-c | run -setup example >/dev/null
check "no key" "$(echo | run -setup example)" "Saved in $HOME/.bttf/bttf-client.conf
There is no key. The first start asks the server for it."
check "and it forgets the old one" "$(cat "$HOME/.bttf/bttf-client.conf")" "$(printf 'Host: example\nPort: 5902\nKey: \nSpec: 1')"
check "closing without a key does nothing" "$(run -close 1f)" ""
rm "$HOME/.bttf/bttf-client.conf"
mkdir "$t/short"; echo a-b-c | HOME="$t/short" "$t/bin/bttf" -setup x >/dev/null
check "leaves a short key to the container" "$(sed -n 's/^Key: //p' "$t/short/.bttf/bttf-client.conf")" a-b-c
echo 0123456789abcdef0123 | run -setup example:6000 >/dev/null
check "settings file" "$(cat "$HOME/.bttf/bttf-client.conf")" "Spec: 1
Host: example
Port: 6000
Key: 0123456789abcdef0123"
check "only the owner can read it" "$(ls -l "$HOME/.bttf/bttf-client.conf" | cut -c1-10)" "-rw-------"
echo "Size: 800x600" >> "$HOME/.bttf/bttf-client.conf"
echo fedcba9876543210fedc | run -setup other >/dev/null
check "a second setup keeps other lines" "$(cat "$HOME/.bttf/bttf-client.conf")" "Host: other
Port: 5902
Key: fedcba9876543210fedc
Spec: 1
Size: 800x600"
for bad in "$(printf 'fedcba9876543210\351')" "$(printf 'fedcba98\t76543210')" " fedcba9876543210" "$(printf '%0256d' 1)"; do
	echo "$bad" | run -setup third 2>&1 | grep -c 'Nothing was saved' >> "$t/refused" || true
done
check "refuses long keys, and keys that aren't plain ASCII" "$(tr -d '\n' < "$t/refused"; head -1 "$HOME/.bttf/bttf-client.conf")" "1111Host: other"
mkdir "$t/long"; printf '%0255d\n' 1 | HOME="$t/long" "$t/bin/bttf" -setup x >/dev/null
check "saves the longest key whole" "$(tail -1 "$t/long/.bttf/bttf-client.conf")" "Key: $(printf '%0255d' 1)"
sh -c 'exit' & gone=$!; wait "$gone"
echo secret > "$HOME/.bttf/bttf-client.conf.$gone"; echo mine > "$HOME/.bttf/bttf-client.conf.$$"; echo mine > "$HOME/.bttf/bttf-client.conf.old"
echo fedcba9876543210fedc | run -setup other >/dev/null
check "a save removes what a broken one left" "$(cd "$HOME/.bttf"; ls -d bttf-client.conf.*)" "$(printf 'bttf-client.conf.%s\n' "$$" old)"
rm "$HOME/.bttf/bttf-client.conf.$$" "$HOME/.bttf/bttf-client.conf.old"
check "leaves no temporary files" "$(ls -A "$HOME/.bttf" | grep -c 'bttf-client\.conf\.' || true)" 0
chmod 644 "$HOME/.bttf/bttf-client.conf"
check "refuses a readable key" "$(run)" "bttf: Other users can read the key. In a shell, run: chmod 600 $HOME/.bttf/bttf-client.conf"

# The warning before the first start, with stand-ins for IRIX's dialog and for the display.
cat > "$t/xconfirm" <<X
#!/bin/sh
case "\$*" in *"-icon error"*) exit 0;; esac
echo shown >> "$t/shown"; printf '%s\n' "\$@" > "$t/asked"
answer=\$(cat "$t/answer")
case "\$answer" in broken) exit 255;; gone) rm "$HOME/.bttf/bttf-client.conf"; echo Continue;; *) echo "\$answer";; esac
X
cat > "$t/display.c" <<'C'
#include <stdlib.h>
#include <string.h>
#include <X11/Xlib.h>
Display *XOpenDisplay(const char *name)
{
    static Screen screen;
    _XPrivDisplay d = calloc(1, 4096);
    (void)name;
    if (!strcmp(getenv("DISPLAY"), "none:9")) return NULL;
    screen.width = 1280; screen.height = 1024; d->screens = &screen;
    return (Display *)d;
}
int XCloseDisplay(Display *d) { free(d); return 0; }
Bool XQueryPointer(Display *d, Window w, Window *r, Window *c, int *a, int *b, int *x, int *y, unsigned int *m)
{ (void)d; (void)w; (void)r; (void)c; (void)a; (void)b; (void)x; (void)y; (void)m; return 0; }
C
chmod +x "$t/xconfirm"; mkdir "$t/warn"; touch "$t/shown"
build() { ${CC:-cc} -D_DEFAULT_SOURCE -DALONE -Wno-deprecated-declarations -DXCONFIRM="\"$2\"" ${CFLAGS:-} -o "$1" client/bttf-client.c client/files.c "$t/display.c" "$t/secure.o" "$t/cipher.o" "$t/monocypher.o" ${LDFLAGS:-} -lX11; }
build "$t/warn/bttf" "$t/xconfirm"; build "$t/warn/plain" "$t/no-dialog"
fresh() { printf 'Host: 127.0.0.1\nPort: 9\nEncryption: none\nKey: 0123456789abcdef0123' > "$HOME/.bttf/bttf-client.conf"; chmod 600 "$HOME/.bttf/bttf-client.conf"; }
start() { echo "$1" > "$t/answer"; code=0; DISPLAY=${2:-fake:0} "$t/warn/bttf" >/dev/null 2>"$t/said" || code=$?; echo "$code, shown $(wc -l < "$t/shown" | tr -d ' ') times, saved $(grep -c '^Warned: yes$' "$HOME/.bttf/bttf-client.conf" 2>/dev/null || true)"; }
fresh
check "Cancel stops, and saves nothing" "$(start Cancel)" "0, shown 1 times, saved 0"
check "closing the warning counts as Cancel" "$(start '')" "0, shown 2 times, saved 0"
check "it says what the risk is" "$(grep -c -e unencrypted -e passwords "$t/asked")" 2
check "a warning that can't be shown is an error" "$(start broken)" "1, shown 3 times, saved 0"
check "it says so" "$(cat "$t/said")" "bttf: Cannot show the network warning."
check "no display is an error, without a warning" "$(start Continue none:9)" "1, shown 3 times, saved 0"
check "it says so too" "$(cat "$t/said")" "bttf: Cannot open this SGI's display. Start it from the desktop."
check "Continue is saved, and goes on" "$(start Continue)" "0, shown 4 times, saved 1"
check "it went on to the window" "$(grep -c "^window " "$t/said")" 1
check "the other lines are kept" "$(cat "$HOME/.bttf/bttf-client.conf")" "Warned: yes
Host: 127.0.0.1
Port: 9
Encryption: none
Key: 0123456789abcdef0123"
check "it isn't shown again" "$(start Cancel)" "0, shown 4 times, saved 1"
sed -i.bak '/Encryption/d; /Warned/d' "$HOME/.bttf/bttf-client.conf"; rm "$HOME/.bttf/bttf-client.conf.bak"
check "with encryption there is no warning" "$(start Cancel)" "0, shown 4 times, saved 0"
check "the file is still private" "$(ls -l "$HOME/.bttf/bttf-client.conf" | cut -c1-10)" "-rw-------"
fresh
check "deleted settings aren't made again" "$(start gone; ls "$HOME/.bttf/bttf-client.conf" 2>/dev/null || true)" "1, shown 5 times, saved "
# In a shell, without the dialog. Python makes the terminal.
shell() { fresh; python3 - "$t/warn/plain" "$1" <<'P'; grep -c '^Warned: yes$' "$HOME/.bttf/bttf-client.conf" || true; }
import os, pty, sys
pid, tty = pty.fork()
if not pid:
    os.environ["DISPLAY"] = "fake:0"
    os.execv(sys.argv[1], sys.argv[1:2])
said = b""
while b"(yes or no)" not in said:
    said += os.read(tty, 999)
os.write(tty, sys.argv[2].encode() + b"\n")
try:
    while os.read(tty, 999): pass
except OSError: pass
os.waitpid(pid, 0)
P
check "in a shell, yes is saved" "$(shell yes)" 1
check "in a shell, anything else isn't" "$(shell 'yes?')" 0

# The program finds its own file, also through links.
fresh; echo >> "$HOME/.bttf/bttf-client.conf"; echo "Warned: yes" >> "$HOME/.bttf/bttf-client.conf"
mkdir "$t/links"; ln -s ../warn/bttf "$t/links/relative"; ln -s "$t/warn/bttf" "$t/links/absolute"
itself() { f=$(DISPLAY=fake:0 "$@" 2>&1 | sed -n 's/^window //p'); [ ! -L "$f" ] && cmp -s "$f" "$t/warn/bttf" && echo found; }
check "finds itself through a relative link" "$(itself "$t/links/relative")" found
check "finds itself through an absolute link" "$(itself "$t/links/absolute")" found
check "finds itself through PATH" "$(PATH="$t/links:$PATH" itself relative)" found

# The signature, against Python's, for every length around the block size.
cat > "$t/mac.c" <<'C'
#define main launcher_main
#include "bttf-client.c"
#undef main
int main(void)
{
    char body[301];
    unsigned char sum[32];
    int n, i, k;
    for (k = 16; k <= 80; k += 32)
        for (n = 0; n <= 300; n++) {
            memset(key, 'k', k); key[k] = 0;
            memset(body, 'b', n); body[n] = 0;
            mac("settings", "0123456789abcdef0123456789abcdef", body, sum);
            for (i = 0; i < 32; i++) printf("%02x", sum[i]);
            printf("\n");
        }
    return 0;
}
C
${CC:-cc} -D_DEFAULT_SOURCE -DALONE -Wno-deprecated-declarations -Iclient ${CFLAGS:-} -o "$t/mac" "$t/mac.c" client/files.c "$t/secure.o" "$t/cipher.o" "$t/monocypher.o" ${LDFLAGS:-} -lX11
check "signs messages of every length correctly" "$("$t/mac" | cksum)" "$(python3 - <<'P' | cksum
import hashlib, hmac
for k in (16, 48, 80):
    for n in range(301):
        print(hmac.new(b"k" * k, b"settings 0123456789abcdef0123456789abcdef\n" + b"b" * n, hashlib.sha256).hexdigest())
P
)"
${CC:-cc} -std=c89 -Wall -Wno-deprecated-declarations -g -fsanitize=address,undefined -Iclient -o "$t/sites" tests/client/sites.c client/sites.c
check "understands the sites of the enforcement list" "$("$t/sites" 2>&1)" "sites ok"
# Settings from 0.6.0 and older, and from other versions.
rm -r "$HOME/.bttf"; printf 'Host: old\nKey: abc' > "$HOME/.bttf-client"; chmod 600 "$HOME/.bttf-client"
run -colours >/dev/null; check "only a start copies the old settings" "$(ls -d "$HOME/.bttf" 2>/dev/null || true)" ""
run -settings >/dev/null
check "the settings of 0.6.0 are copied" "$(cat "$HOME/.bttf/bttf-client.conf")" "$(printf 'Spec: 1\nHost: old\nKey: abc')"
check "the old file stays" "$(cat "$HOME/.bttf-client")" "$(printf 'Host: old\nKey: abc')"
check "only the owner can open the folder and the file" "$(ls -ld "$HOME/.bttf" "$HOME/.bttf/bttf-client.conf" | cut -c1-10 | tr '\n' ' ')" "drwx------ -rw------- "
echo "Host: later" >> "$HOME/.bttf-client"; run -settings >/dev/null
check "they are copied only once" "$(grep -c later "$HOME/.bttf/bttf-client.conf" || true)" 0
rm "$HOME/.bttf/bttf-client.conf"; chmod 644 "$HOME/.bttf-client"
check "a key that others could read is still refused" "$(run | cut -c1-34)" "bttf: Other users can read the key"
rm "$HOME/.bttf-client"

other() { printf 'Spec: %s\nHost: 127.0.0.1\nPort: 9\nKey: 0123456789abcdef0123\nSize: 800x600\nWidth: 9' "$1" > "$HOME/.bttf/bttf-client.conf"; chmod 600 "$HOME/.bttf/bttf-client.conf"; }
asked() { : > "$t/shown"; echo "$1" > "$t/answer"; code=0; DISPLAY=fake:0 "$t/warn/bttf" >/dev/null 2>"$t/said" || code=$?; echo "$code, asked $(wc -l < "$t/shown" | tr -d ' '), window $(grep -c '^window ' "$t/said" || true)"; }
for n in 2 0 x; do
	other $n; cp "$HOME/.bttf/bttf-client.conf" "$t/kept"
	check "Quit with spec $n stops" "$(asked Quit)" "0, asked 1, window 0"
	check "so does closing the question" "$(asked '')" "0, asked 1, window 0"
	check "Continue goes on" "$(asked Continue)" "0, asked 1, window 1"
	cmp -s "$HOME/.bttf/bttf-client.conf" "$t/kept" && echo "ok: none of these changes the file" || { echo "FAIL: the file changed"; fail=1; }
done
other 2; asked Quit >/dev/null; check "it says that they are newer" "$(grep -c 'newer version' "$t/asked")" 1
other 0; asked Quit >/dev/null; check "or older" "$(grep -c 'older version' "$t/asked")" 1
other 2; check "Start Fresh goes on" "$(asked 'Start Fresh')" "0, asked 1, window 1"
check "it keeps the address and the key" "$(cat "$HOME/.bttf/bttf-client.conf")" "Spec: 1
Host: 127.0.0.1
Port: 9
Key: 0123456789abcdef0123"
check "and puts the old file aside" "$(cat "$HOME/.bttf/bttf-client.conf.old-1")" "$(cat "$t/kept" | sed 's/^Spec: .*/Spec: 2/')"
check "it doesn't ask again" "$(asked Quit)" "0, asked 0, window 1"
other 2; asked 'Start Fresh' >/dev/null; check "a second one gets another name" "$(ls "$HOME/.bttf" | tr '\n' ' ')" "bttf-client.conf bttf-client.conf.old-1 bttf-client.conf.old-2 "
other 2; check "it doesn't ask twice in one session" "$(BTTF_SPEC=2 asked Quit)" "0, asked 0, window 1"
check "without a desktop or a shell it says what to do" "$("$t/warn/plain" </dev/null 2>&1 | tr '\n' ' ')" "bttf: Your settings are from a newer version of BTTF than this one. Start bttf from the desktop or a shell, to choose what to do. "
other 2; sed -i.bak 's/2/1/;s/^Spec.*//' "$HOME/.bttf/bttf-client.conf"; check "a file without a spec counts as 1" "$(asked Quit)" "0, asked 0, window 1"

exit $fail

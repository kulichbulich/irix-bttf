# The client: open the browser from an SGI

`bttf` is one program for IRIX 6.5, with the window, its settings and a VNC
viewer. It reads your desktop's colours and
menu font, sends them to the server with a window size, and opens the
browser's window when the browser is ready. Closing the window
closes the browser too. Cookies and logins stay.

The server keeps working [without anything on the SGI](theme.md) too: set
`DISPLAY` and leave out the key.

## 1. Start the server

Start it on the Docker host, and show the key that it made for itself, with the
script or with Docker Compose:

    cd server
    ./bttf-server.sh start

    docker compose up -d
    docker exec bttf-server show-key

Both download the ready-made image. To use one address of the host only, put it
after `start`, or in [compose.yaml](../server/compose.yaml). The key is in a volume, so it stays the
same when its container is replaced. The first SGI [gets it by itself](#pairing). To bring your own key, mount a file that
only root can read at `/run/secrets/browser-key`.

The browser opens DuckDuckGo. For another page, put its address after the image's name in `docker run`,
or in `command:` in compose.yaml.

The server has two ports: 5902, and 5903 for [files](#files-on-the-sgi).

`user: root` is only for making and reading the key. The container then gives up
root for good, before it starts the browser or opens a port. Without that, a page
address like `file:///var/lib/bttf-server/key` would show the key.

**Trusted networks only.** The connection is [encrypted](#display-encryption), but nobody
has audited that.

## 2. Set up the SGI

`package/prepare.sh BUILD` lays out everything that the SGI needs. Copy BUILD there, run
`./build-sgi.sh` in it, and start `bttf` from `bin/`. The first time, it asks which
server to connect to, as `HOST` or `HOST:PORT`, connects and gets the key. If the server doesn't give its
key by itself, it asks for the key too. It saves them only once the server has accepted them. In a shell, this does the same without connecting:

    ./bttf -setup HOST
    Key (it is not shown; press Enter to get it from a new server):

For a new server, the address is enough: see [Pairing](#pairing). Otherwise type the key that
`show-key` showed. It is saved in `~/.bttf/bttf-client.conf`, which only
you can read. From then on, run `bttf`.

If you turned [Display Encryption](#display-encryption) off, it warns about that the first time. It opens
the browser only if you choose Continue, and then doesn't ask again.

For an icon that you can double-click, run `install-icon`. It changes only your
own desktop, needs no root, and `install-icon -remove` undoes it.

### The window

![The browser's window on an SGI](browser-window.png)

- The title is the page's, followed by BTTF.
- The status bar shows the browser and the server that runs it (`Chromium @ HOST`),
  how much of its memory the server uses, updates per second, data rate, how pictures arrive (`Exact` or `JPEG`), and the
  picture's size and the display's depth. Its left side is for messages, such as
  "Not connected". View > Status Bar hides it, and the choice is kept. A name over 30 letters is cut. In a
  narrow window the fields on the right leave first, so that the padlock always shows.
- The switch at its far left turns [Display Encryption](#display-encryption) on and off: green is on,
  red is off. So does Options > Display Encryption > Display Encryption On. The button beside it, with a plus
  sign and a shield, adds the open site to the
  [sites that are always encrypted](#sites-that-are-always-encrypted).
- At 80% of the server's memory the bar turns red, and a message suggests closing some tabs. It comes
  once, and again only after the use has been below 70%. Options > Memory Warning turns the message off.
  One huge page can fill the memory in seconds, before a warning helps. Linux then stops a page, and
  a message says so. The figure needs a [memory limit](hardware-requirements.md#memory) on the container.
- The page follows the window's size, a moment after you stop resizing it. Below 640x480 it
  scrolls instead, and it grows no larger than Max Window Size in the
  settings, which is 1280x960 at first.
- Most menu entries press the browser's own shortcut. Alt and a menu's letter,
  F10 and Ctrl+Q belong to the window. All other keys go to the browser.
- File > Exit closes the browser with its window. The next start opens a fresh one: the pages and
  their history are gone, cookies and logins stay. After a lost connection the server keeps the browser
  open for a minute, and the client counts down and connects again by itself. After that the server closes the browser and deletes unfinished downloads,
  and the next start brings the tabs back.
- `bttf -geometry +X+Y` opens the window at that place, in pixels from the top left.
  Without it, the window opens in the middle of the monitor that the pointer is on.
- There is no full screen, because it would need far more network traffic.

The names and order follow SGI's *IRIX Interactive Desktop User Interface
Guidelines* (007-2167). `tests/client/window.sh` tries the window on Linux.

### IRIX 5.3

Untested: IRIX 5.3 needs the o32 build, which `build-sgi.sh` makes too. It builds
and runs on IRIX 6.5. It may still need a stand-in for `__readenv_sigfpe`, which
the 6.5 compiler adds and 5.3 may lack.

## Pairing

A new server gives its key to the first SGI that connects without one, for 10 minutes after the
server starts. So you type only the server's address, and leave the key empty. Until an SGI has the key,
each restart of the server gives another 10 minutes. A server that already had a key before this version
counts as paired.

For one more SGI, or when the time was over, run this on the server's machine, and then open the browser on
the SGI within 10 minutes:

    ./bttf-server.sh pair                 with the script
    docker exec bttf-server pair          with Docker Compose

`PAIR_MINUTES` changes the time, for example `PAIR_MINUTES=30 ./bttf-server.sh start` for a new server.
With `unlimited` it waits until an SGI has paired, and `0` turns pairing off. Typing the key
always works. A key of your own at `/run/secrets/browser-key` counts as paired from the start.

**Known caveat: somebody else could connect first.** While the server waits, it gives the key to whoever
asks first, and neither side can check who the other one is. The key is sent encrypted, so just listening
doesn't reveal it. But someone else on your network could take it before you do, or place a
machine in between. With `unlimited`, that lasts until an SGI has paired. If another computer was first, your
SGI is refused and says so. Then make a new key, which locks the other one out:

    ./bttf-server.sh remove               and then start it again
    docker compose down --volumes         and then docker compose up -d

If you don't trust your network that much, use `PAIR_MINUTES=0` and type the key.

## Display Encryption

This is the encryption between your SGI and the server. It is separate from a website's https, which
Chromium does between the server and the website, whatever you choose here.

**Claude, an AI, wrote most of the encryption from scratch, and nobody has audited it.** AI makes mistakes, and
in encryption they are easy to miss. The cipher follows the published
ChaCha20-Poly1305 specification, [RFC 8439](https://www.rfc-editor.org/rfc/rfc8439). It isn't an audited
library's. It is our own because it is much faster on an SGI. Each build compares its results with those of
[Monocypher](https://monocypher.org), a published library. The key exchange (CPace) and the connection around
it are Claude's too, with the mathematics from Monocypher.
[server/secure/secure.c](../server/secure/secure.c) describes all of it.

What you type is always encrypted. For the picture, Display Encryption in Options > Browser Settings has a choice, which
also applies to a browser that is open:

| Display Encryption | What it is | Padlock in the status bar |
|---|---|---|
| ChaCha20 | the usual one | locked |
| None | the fastest. Others on your network could see your pages, and change what you see | open and red |

### Sites that are always encrypted

With None, you can still have the picture encrypted for some sites, such as your bank's. They are in the enforcement
list. Options > Display Encryption > Enforcement has:

- **Add Site**, for the site that is open. So does the button with the plus sign and the shield, next to the switch.
  It offers the site alone, such as `www.example.com`, or `*.example.com`, which is `example.com` and everything
  below it. You can change that before you click Add.
- **Remove Site**, for the site that is open.
- **Edit Enforcement List**, for all of them.

While a listed site is open in any tab, everything is encrypted. The switch is on then, in paler colours, and a
click does nothing. A shield after the padlock beside the server's name says the same. The server turns encryption on
when Chromium starts to load such a site, before there is anything of it to see. About a second after the last one is
gone, the switch counts again.

- Only the address of the page itself counts. A listed site that is only a frame in another site's page isn't noticed.
- What you type in the address box shows there before the site loads, so that part of the picture isn't encrypted yet.
- The list is in the SGI's settings file and goes to the server each time. No site's name is written to a log.

## Saving files

Everything is saved in the Downloads folder: on the server, or [on the SGI](#files-on-the-sgi) if you turned that on. The browser never shows
the server's files, so Chromium's own "Save as" entries are grey, Ctrl+S does nothing, and websites can't upload files or print.

Right-click has these instead: Save Link, Save Image, Save Video, Save Sound and Save Page to Downloads. Save Page saves the page's text
and layout (HTML) without its pictures, loaded afresh from the website. On an open PDF, it saves the PDF. The PDF's own download button
doesn't work.

## Files on the SGI

**Experimental**, and off until you turn them on in Options > Browser Settings. Without them, downloads, logins and the
cache stay on the server. Turning one on or off needs a restart of the browser. An open browser
restarts at once, after any running download, and its tabs come along. With Delay Browser Restart for Changes? checked, the change waits until the next start.

**Enable Downloads Folder on SGI.** Downloads arrive in `~/Downloads`, or in the Downloads Folder that you choose, while the browser receives them, and little
of them is on the server at any time. An unfinished one is called `NAME.part`. A file that you have already is never
replaced: the new one becomes `NAME (1)`. The server can only add files there, and can't see the others. The status bar shows how far a
download is, and File > Exit asks first while one is running. If the connection breaks, unfinished downloads are deleted.

#### The Downloads window

It opens when a download to the SGI starts, beside the browser if there is room, and leaves the keyboard with the browser. View > Downloads opens
and closes it. Options > Open Downloads Automatically turns the first off.

- It looks like the list in IRIX's Filesystem Manager, in your scheme's colours. Each row has the name, the size, how far it is or how it ended,
  and when. The newest is at the top.
- The folder icon is grey until the file has arrived. Then it opens IRIX's File Manager with the file selected. If the file was moved or deleted
  since, the row says so, and the icon opens the folder.
- The last 50 are kept in `~/.bttf/downloads`, which only you can read. Clear History empties the list. The files stay.
- While downloads go to the SGI, Chromium has no list of its own and no button for them. The button comes back while a download stands still,
  because Chromium may be waiting for an answer there.
- Downloads that stay on the server are not listed.

**Keep Browser Data on This SGI.** Cookies, logins, bookmarks, history, open tabs and what websites store are in
`~/.bttf/browser/chromium`, which only you can open. The server borrows them in memory while the browser is open, and sends changes back every few seconds.

- It starts empty, so websites ask you to log in again, and the data that is on the server already stays there, for when you turn this off again.
- When you close the window, the server sends the last changes and deletes its copy.
- When the SGI disappears from the network for a minute, the server closes the browser and deletes everything of yours, the cache
  too. What changed in the last half minute can be lost. The next start brings the tabs back.
- `~/.bttf/browser/chromium.good` is a copy from the last time that the browser closed. A damaged file is replaced from there.
- Cookies are as good as passwords. Look after `~/.bttf` and its backups as you would after those.
- At most 30 MB of what websites store in databases is kept. The largest are left out.

**Keep Cache on Server Between Sessions.** Copies of pictures and other parts of websites never go to the SGI. This
keeps them on the server for the next start. They are deleted when somebody else's data comes. Turn it off to
leave nothing on the server.

**What is left on the server.** With either setting on, closing the window prints in the shell that `bttf` was started from how much is left
there once the server has cleaned up. The server counts files, and tells no names:

    bttf: Left on the server after this session:
    bttf:   Downloads                  nothing
    bttf:   Browser data               nothing
    bttf:   Temporary files            nothing
    bttf:   Cache                      412 files, 18.3 MB, kept, as set
    bttf:   Server's own browser data  nothing
    bttf: Everything that should be gone is gone.

The last but one is from sessions that keep their browser data on the server. Something marked `SHOULD BE GONE` is a mistake in BTTF. When the
connection was lost, nothing can be printed.

Files go over a connection of their own, encrypted like the rest, to the port after the server's own: 5903. If you publish
the ports yourself, publish both, next to each other. [files.md](files.md) describes the behaviour in every case, and the protocol. Measured with the client on an O2: about 2 MB of a download a second,
and about a second to give back the data at the end.

If the server can't do this, because it is 0.6.0 or its second port isn't open, the browser opens without the Files settings and says so.
Logins, history and downloads of that session stay on the server then, and the data on the SGI isn't touched.

## Settings

Options > Browser Settings opens a window for them, and so does `bttf -settings`.

![The Browser Settings window](browser-settings.png)

Apply saves the changes, and Cancel closes the window and forgets what was not applied. A
saved key shows as `***-***-***`, whatever its length, and typing there replaces it. Emptying the field
forgets the key, and the next start asks the server for [it](#pairing). A
key with a `*` in it is not saved.
Show, next to the key, lets you see the saved key, or a new one while you type it.

The client's settings are in `~/.bttf/bttf-client.conf`, a plain text file. The first start copies them from `~/.bttf-client`, where
0.6.0 and older keep theirs. That file stays as it is, so an older client can still run, with its own settings.

`Spec: 1` in the file says which rules it follows, and a file without that line follows 1. If the number is newer than the client
knows, or too old for it, the client asks before it opens anything, and changes nothing until you choose:

- **Continue** uses what it understands and leaves the rest as it is.
- **Start Fresh** keeps the address and the key, and puts the old file aside as `bttf-client.conf.old-1`.
- **Quit** closes it.


| Line | Needed | What it does |
|---|---|---|
| `Host: 10.0.0.5` | yes | name or address of the Docker host |
| `Key: ...` | no | the key, up to 255 characters. The server decides what is long enough. Without it, the client asks the server for it, and writes this line itself: see [Pairing](#pairing) |
| `Port: 5902` | no | the server's port. The next one is for [files](#files-on-the-sgi) |
| `Encryption: none` | no | Display Encryption, how the picture is sent: `chacha20`, the default, or `none`. A running browser follows a change within a second. What you type is always encrypted |
| `Enforced: *.example.com` | no | a [site that is always encrypted](#sites-that-are-always-encrypted). One line for each, 100 at most |
| `Size: 1024x768` | no | the size the window opens with, 640x480 to 2560x2048, or `last` for the size it had before. Without it: 1280x960. It is always less on a smaller screen, and never more than `MaxSize` |
| `MaxSize: 1024x768` | no | the largest size of the window, or `none` for no limit. Without it: 1280x960, or less on a smaller screen |
| `LastSize: 1200x900` | no | the size the window had when it closed. The client writes this line itself |
| `Colours: no` | no | use the server's own palette instead of the desktop's colours, and the browser's own pointer |
| `Restart: no` | no | don't restart the browser for a new font, scrollbar colours, `NameBTTF` or `Downloads`; they wait for its next start |
| `NameBTTF: no` | no | leave BTTF out of the name that the browser tells websites, its user agent. Without this line it ends in `BTTF/VERSION` |
| `Warned: yes` | no | the user has accepted the network warning. The client adds this line itself |
| `Server: ...` | no | the server that was last opened, its version and [what it can do](capabilities.md). The client writes this line itself |
| `Downloads: sgi` | no | experimental: [downloads come to this SGI](#files-on-the-sgi) |
| `DownloadFolder: /path` | no | Downloads Folder: where they go. Without it: `Downloads` in your home folder. BTTF makes the folder if it isn't there, but not the ones above it |
| `OpenDownloads: no` | no | don't open the [Downloads window](#the-downloads-window) when a download starts. Options > Open Downloads Automatically changes it |
| `BrowserData: sgi` | no | experimental: [the browser's data stays on this SGI](#files-on-the-sgi) |
| `HeartbeatPing: 5` | no | seconds between two checks of the connection, 1 to 10. Without it: 1 |
| `HeartbeatWait: 120` | no | seconds that the server keeps the browser open when the SGI is gone, 10 to 600. Without it: 60 |
| `KeepCache: no` | no | with `BrowserData: sgi`: delete the cache on the server when the browser closes |
| `StatusBar: no` | no | hide the status bar. View > Status Bar changes it |
| `MemoryWarning: no` | no | don't warn when the server's memory is almost full. Options > Memory Warning changes it |
| `Viewer: -exact` | no | never use JPEG, for exact pictures but slower video |

For programs that write this file:

- One `Name: value` on each line, at most 510 characters. Names are
  case-sensitive, and spaces around the value are ignored. If a name is there
  twice, the last one counts.
- There are no comments. Unknown lines are ignored, and `-setup` keeps them, so
  keep them too.
- The file must belong to the user and have mode 600, or the client refuses to
  start. Create a new file with that mode and rename it over the old one, so that
  the key is never readable by others.
- The client reads it at each start, so changes apply the next time. An open window only takes over `MaxSize`, within a second.

Copy and paste works as in other IRIX programs. Text that you select in the browser
is there for the middle mouse button, and Edit > Copy or Ctrl+C also puts it in the
clipboard. The other way, Edit > Paste or Ctrl+V takes the newest text that you
selected or copied elsewhere, at most 1 MB of it. Only Western European letters get through, and only text, no pictures.

The pointer over the browser has the browser's shape, in the colours of IRIX's
own: `normalCursorForeground` and `normalCursorBackground` from the scheme, which
are red and white unless you change them.

`bttf -colours` shows what would be sent. New colours apply each time you
open the browser. A new font or new scrollbar colours need a restart of the
browser. The server does that by itself when you open the window: your tabs come
back, but text typed into a page may be lost. With `Restart: no` those changes
wait until the browser next starts.

Use `-setup HOST:PORT` for a server on other ports.

## How it is protected

- Both sides prove that they know the key before anything else is sent, without
  sending it. So the client also knows that it reached the right server. The exception is
  [pairing](#pairing), when the server gives an SGI the key.
- Everything after that is [encrypted](#display-encryption), with new keys for each connection.
- Each start makes a new VNC password from the key and that number. It works for
  one minute.
- The server's own key is three random words, so that it is easy to type. A recording
  of your network gives nothing to try combinations against. Somebody can only
  try them on the server, one for each connection. For a stronger one, mount your own at
  `/run/secrets/browser-key`, with at least 11 characters.
- The server accepts only `#rrggbb` colours, three font families and sizes
  within limits. It refuses messages over 32 KB and never puts the client's
  text into a command or style sheet.
- The browser runs as another user than the one that can read the key.
- Opening the browser a second time moves it to the new window.

## Scrolling

The image has [our own version of TigerVNC's server](../server/tigervnc/ORIGINALS.md), which
notices when part of the page moved up or down. The SGI then moves the pixels it
already has, and only the new strip crosses the network. To turn it off, add
`-ScrollDetection=0` to the `Xvnc` command in [server/start](../server/start).
`tests/server/scroll-detection.sh` checks it with random scrolls.

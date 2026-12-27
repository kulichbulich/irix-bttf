# Compromises

What BTTF leaves out or does differently from Chromium on a PC, and why. The browser runs on another
machine and the SGI only shows its picture, so some things can't work, or would be slow or unsafe.
Add a line here with each new one.

**When in doubt about windows,** do what Chromium does on a phone, which has one window too, as long as
it suits a mouse, a keyboard and a big screen.

## By choice

| What | Why | Where |
|---|---|---|
| One window. Ctrl+N, Shift+click and pop-up windows open a tab, and tabs can't be torn off | The SGI shows one window. A second one would cover the first, with no way back | [one-window](server/one-window/one-window.js) |
| No incognito windows | They can't be tabs of the ordinary window | [policies.json](server/policies.json) |
| No sign-in to Chromium, and no sync | It isn't needed | policies.json |
| No password manager | The server saves files without a password of its own | policies.json |
| No saved credit cards and addresses | Same reason as the password manager | policies.json |
| No camera, microphone or screen sharing | The server has no camera or microphone, and would share its own screen | policies.json |
| No notifications from websites | They would pop up as small windows over the page | policies.json |
| Websites can't be installed as apps, and there are no extra profiles or guest mode | Each opens a window of its own | policies.json |
| No USB, Bluetooth or serial devices, and no casting | They would be the server's, not the SGI's | policies.json |
| No AI features and no Google Lens | More buttons, which need Google's services | policies.json |
| No promotions, usage reports, feedback or ad topics | Clutter and privacy | policies.json |
| Nothing runs on after the browser closes | Closing the window should really close it | policies.json |
| Moving pictures are sent as JPEG, less sharp until they stop | Exact video is too much for a 100 Mb network. Text stays exact. Options > Browser Settings turns it off | [our changes to TigerVNC](server/tigervnc/ORIGINALS.md#what-we-changed) |
| No warning before a download from a website without https, or of a program | Chromium would wait for an answer to each. IRIX users visit many old websites, and those programs don't run on an SGI. Check what you pass on to a PC | policies.json |
| Chromium has no downloads button and no list while they go to the SGI | View > Downloads has them. The button appears while a download stands still, as Chromium may be asking something there | [downloads](server/downloads/downloads.js) |
| No full screen, in pages or with F11 | Too much network traffic | policies.json |
| The title says BTTF, not Chromium | It is one program to its user. The status bar names the browser | [window.c](client/window.c) |

## Not possible, or not yet

| What | Why |
|---|---|
| Display Encryption isn't from an audited library | Claude wrote it from the published specification, because the published library that we tried takes almost twice the time on an O2. [More about it](docs/client.md#display-encryption) |
| A site on the enforcement list isn't noticed when it is only a frame in another site's page | The list goes by the address of the page. [More about it](docs/client.md#sites-that-are-always-encrypted) |
| A new server gives its key to the first computer that asks, and somebody else on your network could be first | So that you don't have to type the key. It ends after 10 minutes, and [can be turned off](docs/client.md#pairing) |
| No sound | Only the picture is sent |
| No WebGL, so many games and 3D maps don't work | The server has no graphics card to use, and Chromium's replacement in software isn't on |
| A page that needs more memory than the server may use is stopped | Better one page than the whole machine. The limit [can be changed](docs/hardware-requirements.md#memory) |
| Downloads stay on the server, in `/tmp/bttf-downloads` or a folder you choose | Sending them to the SGI is [experimental](docs/client.md#files-on-the-sgi), and off at first |
| With browser data on the SGI, a lost connection can lose the last half minute | Chromium writes cookies only every 30 seconds, and everything on the server is deleted at once |
| With browser data on the SGI, websites that store the most lose what they stored: 30 MB in all is kept | An SGI's disk and network are small. Cookies and logins kept in cookies always stay |
| Websites can't upload files | Chromium sees only the server's files, so its file dialogs are off. Uploads from the SGI may come later |
| "Save as" and "Save link as" are grey, and a PDF's own download button does nothing | They would show the server's folders. Right-click has [entries that save in the Downloads folder](docs/client.md#saving-files) instead |
| No printing, and no saving of a page as a PDF | It would save on the server, through the same dialog |
| Pages of the server's own files (`file://`) are blocked | You would see the server's files, not the SGI's |
| One SGI at a time. A second one takes over | There is one browser on one screen |
| Tabs, the address box and some buttons stay rounded | Chromium draws them itself, and themes can't change that |
| Titles show only Western European letters | IRIX's window titles |

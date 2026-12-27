# Files on the SGI: behaviour and protocol

**Experimental.** For people who work on BTTF, or who want to write another client, server or browser for it. Users find what
they need in [client.md](client.md#files-on-the-sgi). Where this text and the code differ, the code is right.

The browser runs on the server, but should behave like a program that the client started on the SGI. So its downloads and its
data belong on the SGI, and it must not outlive the client. BTTF copies files over a connection of its own. It mounts nothing,
so it needs no NFS, no SSH, no root on the SGI and no extra rights for the container.

## Behaviour

Two settings, both off at first, in `~/.bttf/bttf-client.conf`. `bttf -settings` writes them.

| Line | Effect |
|---|---|
| `Downloads: sgi` | Downloads arrive on the SGI while the browser receives them |
| `DownloadFolder: /path` | Where, instead of `~/Downloads`. Browser Settings makes `~/Downloads` when the user turns downloads on, and the client makes the chosen folder, if it isn't there |
| `BrowserData: sgi` | Cookies, logins, bookmarks, history, open tabs and what websites store are kept in `~/.bttf/browser/chromium` on the SGI |
| `KeepCache: no` | With `BrowserData`, the server also deletes the cache when the browser closes |
| `Restart: no` | A change of the first three lines waits for the browser's next start. Without it, an open browser restarts at once |

### What is where

| | Both off | Downloads on | Browser data on |
|---|---|---|---|
| Finished downloads | on the server | on the SGI only | as set for downloads |
| Cookies, logins, history, tabs | on the server | on the server | on the SGI. The server has a copy in memory while the browser is open |
| Cache | on the server | on the server | on the server, never on the SGI |

The server's own browser data and the SGI's are two separate sets. Turning the setting on starts with an empty set, and turning
it off brings the server's back. Only the open tabs come along.

### When the browser ends

| | Both off | Downloads on | Browser data on |
|---|---|---|---|
| The user closes the window | Chromium closes. Running downloads stop | The client asks first if a download is running. Then its unfinished file is deleted | Chromium closes, the last changes go to the SGI, and the server deletes its copy |
| The client disappears | After a minute without a viewer, Chromium closes and its unfinished downloads are deleted. Cookies, logins and finished downloads stay | The same. What waits in memory is deleted | Chromium closes, and the server deletes its copy and the cache |
| The next start after that | brings the tabs back | brings the tabs back | brings the tabs back |

"Disappears" means that the [heartbeat](#heartbeat) has stopped, and a minute is the usual wait. With browser data on, the server doesn't
wait if the connection for files breaks, as when the client was killed. What Chromium changed in the last half
minute or so can be lost: it writes cookies only every 30 seconds, and the server looks for changes every 5.

### Heartbeat

Every session has one, whatever the settings. The client sends a ping every second, and the server answers each with a pong. Both
settings below are in Browser Settings too.

| Line | Effect |
|---|---|
| `HeartbeatPing: 5` | Connection Heartbeat Interval: seconds between two pings, 1 to 10. Usually 1 |
| `HeartbeatWait: 120` | Heartbeat Timeout: seconds without a ping until the server closes the browser, 10 to 600. Usually 60 |

- **The client hears no pong** for 5 seconds, or for two pings if they are rare: it shows "Session Interrupted" with a countdown to the
  moment when the server closes the browser, and looks for the server all the time. When it is back after a short break, the picture just goes on.
  After a longer one the client connects again by itself, to the same pages if the server still has them, else to the same tabs.
  With browser data on, a new connection always starts the browser again, with the same tabs.
- **The server gets no ping** for the agreed time: it closes the browser, as in the table above.
- **The browser was closed, or another SGI took over:** the server says so, and the client's window closes instead of connecting again.

They agree on the numbers when the client connects, on a connection of its own to the main port. The exchange is like the one for settings, with
"heartbeat" in the MAC, and stays open:

    client: BODY                      "Heartbeat: LAUNCH", and "Ping: SECONDS" and "Wait: SECONDS" if the user has set them
    server: OK heartbeat PING WAIT    what counts: the nearest that it allows, and WAIT at least three times PING
            or: NO taken, NO closed
    client: .                         a ping, every PING seconds
    server: .                         its pong
            or: e                     the session is over

A server without a heartbeat refuses it. The client then looks every 5 seconds whether that server still greets. For a client
without one, the server counts a connected viewer instead.

### Restarting for a changed setting

The open window looks at the settings file every second. If `Downloads` or `BrowserData` changed, and `Restart` isn't `no`, it closes the browser and
starts it again in the same window, after any running download. The new launch names the one before (`Replaces`), so the server
opens the same tabs again. Text that was typed into a page may be lost.

### Limits

- Downloads go one way. The browser can't upload a file from the SGI, and shows no dialog for it.
- Of what websites store in databases, 30 MB is kept. The largest are left out.
- With more than 300 MB in the SGI's set, the browser doesn't start. Files after the first 20,000 are ignored.
- One client at a time. A newer one takes over.
- On an SGI that can't have files over 2 GB, larger downloads fail with "too large".

## Setting up the connection

Files use the port after the server's main one: 5903 with the usual 5902. The client counts on that, so publish both next to
each other. The client makes the connection before it sends its settings, and only if one of the two settings is on.

1. Both sides prove that they know the key and agree on the encryption, exactly as on the main port. See the text at the top of
   [secure.c](../server/secure/secure.c). A client can't pair on this port.
2. The first byte inside the encryption is `f`, for files.
3. The rest is the exchange that also starts the settings, described at the top of [serve-client](../server/serve-client):

       server: WHISPERER 3 NONCE
       client: MAC LENGTH             MAC = HMAC-SHA256(key, "files " NONCE "\n" BODY)
               BODY                   "Name: value" lines
       server: OK files               or: NO reason

4. From then on the roles turn round: **the server asks, and the client answers**, with the messages below.

BODY has these lines:

| Line | Meaning |
|---|---|
| `Launch: ID` | Names this start of the client, up to 32 characters. The settings that follow on the main port have the same one |
| `BrowserData: sgi` | The server may use `/browser` and `/good` |
| `KeepCache: no` | Delete the cache at the end |
| `Replaces: ID` | This launch restarts the browser of that one, so its tabs come along |

The settings on the main port then say `Downloads: sgi` and `BrowserData: sgi` for what is in use, and `Replaces: ID` again. If the
connection for files fails, the browser opens without both, and the client says so. That session's downloads and browser data
stay on the server then, and the data on the SGI isn't touched. [capabilities.md](capabilities.md) describes how the client learns
what a server can do.

Inside the container the gate passes this connection on to port 5905.

## Messages

They are SFTP's, version 3, as in `draft-ietf-secsh-filexfer-02`, without SSH around them. Each has a 4-byte length, a byte for its type, a
4-byte number that the answer repeats, and its contents. Numbers are big-endian. A string is a 4-byte length and its bytes.
The server starts with `INIT` 3, and the client answers `VERSION` 3. Several requests can wait for an answer at once. The server
sends up to 16.

The client answers these:

| Request | Notes |
|---|---|
| `OPEN`, `CLOSE`, `READ`, `WRITE` | At most 32,768 bytes of data in one message, and 16 open files or folders |
| `STAT`, `LSTAT`, `FSTAT` | Neither follows a link |
| `SETSTAT`, `FSETSTAT` | Only the size is changed. The rest is accepted and ignored |
| `OPENDIR`, `READDIR` | Up to 40 names in one answer |
| `REMOVE` | Ordinary files only |
| `MKDIR`, `RMDIR` | Not in `/downloads` |
| `RENAME` | Never replaces a file. Only within one folder of the list below |
| `REALPATH` | |
| `EXTENDED` | The five below |

| Extended request | Contents | Notes |
|---|---|---|
| `posix-rename@openssh.com` | from, to | Replaces a file, but not in `/downloads` |
| `fsync@openssh.com` | handle | |
| `statvfs@openssh.com` | path | Free space. Doesn't say which file system it is |
| `progress@bttf` | name, KB so far, KB in all or 0, state | For the status bar. State 0: arriving, 1: saved, 2: failed, 3: cancelled, 4: the browser's data could not be saved |
| `clean@bttf` | | The browser has ended, and its data on the SGI is complete. The client then copies `/browser` to `/good` |

`READLINK` and `SYMLINK` don't exist, and neither do any that aren't listed: the answer is `UNSUPPORTED`.

### Folders

The server sees these, and nothing else of the SGI:

| Path | On the SGI | Rights |
|---|---|---|
| `/downloads` | the folder for downloads | Make new files, and write, rename or delete those until they have their final name. Files that the user has there are invisible. Hidden names, such as `.rhosts`, and folders below this one are refused, as the user may choose the home folder |
| `/browser` | `~/.bttf/browser/chromium` | Everything |
| `/good` | `~/.bttf/browser/chromium.good` | Everything. The server only reads it |

### Errors

An error is a `STATUS` with SFTP's code and one of these texts. The server counts on `exists`, to try the next name.

| Text | Code | Reason |
|---|---|---|
| `no such file` | 2 | Also a file in `/downloads` that isn't the server's |
| `not allowed` | 3 | A bad path, a link, a device, or no permission |
| `disk full`, `too large`, `exists`, `name too long`, `no such handle` | 4 | |
| `unknown` | 8 | A request that doesn't exist |

A message that is too long or makes no sense ends the connection.

### When the other side is silent

After 10 quiet seconds the server asks for the attributes of `/`. If no answer comes for 60 seconds, it takes the SGI for gone.
The server's `DEAD_SECONDS` changes the 60, which is meant for tests.

## How the server uses it

### Downloads

The text at the top of [send-files](../server/send-files) is the authority.

1. Chromium saves in `/dev/shm/bttf-downloads`, which is memory.
2. The server opens `/downloads/NAME.part` as a new file, and sends each piece as soon as Chromium has written it.
3. When the SGI has a piece, the server frees its memory, so a download of any size needs little.
4. When more than 16 MB wait for the SGI, an extension pauses Chromium's downloads until less than 5 MB wait.
5. At the end the server closes the file and renames it to `NAME`, or `NAME (1)` if there is one.

Names are changed to what IRIX can show: Latin-1, no control characters, no `.` or `-` at the start, at most 200 characters.

### Browser data

The text at the top of [borrow-data](../server/borrow-data) is the authority.

1. **Before the browser starts,** the server reads `/browser` into `/dev/shm/bttf-browser`. It checks every SQLite database, and
   takes a damaged one from `/good`.
2. **While it runs,** the server writes changed files every 5 seconds: first as `NAME.new`, then renamed over `NAME`.
   It copies a database together with its journal, and checks the copy before sending it.
3. **When the browser has closed,** it sends the rest, removes `/browser/open` if the user closed the window, and sends `clean@bttf`.
4. It deletes its copy.

Two files in `/browser` are BTTF's own: `open` exists while a browser uses the data, so that the next start brings the tabs back if
it didn't end well. `id` is a random name for the user. The cache on the server belongs to one `id`, and is deleted when another one comes.

## Security

- Everything on the connection is encrypted and needs the key. BTTF's encryption had no audit.
- **The client doesn't trust the server.** It refuses paths with `..`, control characters or links in them, and everything but ordinary
  files and folders. The server can't read, list, replace or delete the user's files in the folder for downloads.
- **The server doesn't trust the client either.** It checks names, sizes and numbers, and takes only the files that it knows
  a browser to need.
- `~/.bttf` has mode 700. Cookies in it are as good as passwords.
- The server logs no file names and no addresses.

## Another browser

What only Chromium does is in classes with that name. Another browser needs:

| Where | What |
|---|---|
| `Chromium` in `send-files` | `is_final(name)`: whether a download has its final name. `final_name(name)`: what an unfinished one will be called, or `None` |
| `Chromium` in `borrow-data` | `FILES` and `NEVER`: which files to keep. `TABS`: where the open tabs are. `site(name)`: the website that a file belongs to. `order(name)`: which files must be written last |
| An extension | Tells `send-files` about downloads, and pauses, resumes and cancels them. The messages are at the top of `send-files` |
| `start-chromium` | The options for the folders of downloads, data and cache, and for bringing the tabs back |

Its downloads must only ever grow at the end of the file.

## Tests

| Command | Checks |
|---|---|
| `tests/client/files.sh` | The client's half alone, also with OpenSSH's `sftp` |
| `python3 -m unittest discover -s tests/server` | The server's half alone |
| `tests/client/downloads.sh BUILD` | Downloads, a slow SGI, a client that disappears |
| `tests/client/browser-data.sh BUILD` | Browser data, a new server, a broken network |
| `tests/client/restart.sh BUILD` | Changing the settings while the browser is open |
| `PART=short tests/client/reconnect.sh BUILD` | The heartbeat, short and long breaks, and a server that stops. Also with `PART=long` and `PART=stop` |

To look at the client's half by hand, see how `files.sh` connects `sftp -D` to it.

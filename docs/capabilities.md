# Capabilities: what a server can do

The server tells the client what it can do beyond version 0.6.0. Each capability has an API version of its own, so one can
change without the others. Browser Settings greys out what the server can't do.

## The list

| Capability | API version | Since | What it is | Described in |
|---|---|---|---|---|
| `files` | 1 | server 0.7.0 | The second port and its messages, for [downloads and browser data on the SGI](client.md#files-on-the-sgi). Experimental | [files.md](files.md#setting-up-the-connection) |
| `heartbeat` | 1 | server 0.7.0 | A ping and a pong on a connection of its own, and the times that both sides agree on | [files.md](files.md#heartbeat) |

What 0.6.0 could already do has no entry: every server has it.

## How the client learns it

When it opens the browser, the client sends the line `About: yes` with its settings. The server then adds its version and the list
to its answer:

    OK 1280x960 0.7.0 files=1 heartbeat=1

A server that speaks several versions of a capability names them all, as in `files=1,2`. Without `About: yes` the answer is only
`OK 1280x960`, which is also what 0.6.0 and older always say.

The client keeps the answer in the line [`Server:`](client.md#settings) of its settings file, for the server that it last opened:

    Server: HOST PORT VERSION files=1 heartbeat=1

`VERSION` is `older` for a server that didn't say. Help > Product Information shows it as "0.6.0 or older".

## What the client does with it

| The server | Browser Settings |
|---|---|
| has the client's version of the capability | The settings can be changed |
| has only older versions, or none | They are greyed out, with a note that the server is too old |
| has only newer versions | They are greyed out, with a note that the server is too new |
| was never opened, or has another address now | They can be changed, because nobody knows yet |

A Files setting that is already on can still be turned off.

The list is only for Browser Settings and Product Information. To connect, the client tries what is turned on, because the server may
have changed since the last time. Without `files` the browser opens anyway, and the client says that the Files settings
don't count. Without `heartbeat` the client looks every 5 seconds whether the server is still there.

## When a number goes up

- **A new API version** is for a change that an older half can't ignore: a message with another meaning or form, or a new one that the
  other side must answer.
- **No new version** for a change that an older half can ignore, such as a further line in a body, or one that only one half notices.
- **A new capability** is for something new that a client has to know about before it offers it.
- **The protocol number**, the 3 in `WHISPERER 3`, is only for the parts that all of this needs: the greeting, the key and the
  settings. When it goes up, older halves can't connect at all.

A server should keep the older versions of a capability as long as it can, and list them. Both sides use the newest that both know.
Today every capability has only version 1, so the client doesn't say which one it uses. Once there is a second, it has to, and
a client that says nothing means 1.

## Adding or changing one

1. `FEATURES` in [serve-client](../server/serve-client): what the server says.
2. `server_has()` and `allow()` in [settings.c](../client/settings.c): the version that the client speaks, and what is greyed out without it.
3. The table above, and the text that describes the capability.
4. The tests that compare the list: `tests/server/test_serve_client.py` and `tests/client/window.sh`. `tests/client/older-server.sh`
   tries the client with a 0.6.0 server.

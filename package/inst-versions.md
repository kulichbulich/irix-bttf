# inst versions

IRIX's `inst` compares only whole numbers, so each client release also has an inst version: `YYMMDDNNN`, the day its
commit was merged into main (UTC) and which merge of that day it was. [inst-version.sh](inst-version.sh) works it out
in the repo where BTTF is developed. Test builds from a branch have none: their commit identifies them.

| Client | inst version | Released |
|---|---|---|
| 0.7.0 | 261227009 | 2026-12-26 |
| 0.6.0 and before | unlabeled | |

The server runs in Docker and has no inst version.

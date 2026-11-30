# Aimon server

Aimon's own sync server (since 2026-11-30; before that the pet's presence and the 바로가기 slots went through the
owner's z server). It is a Google Apps Script web app in the owner's Google account, separate from z: its own
project (`server/.clasp.json`), its own storage, its own device keys.

- Address (one deployment, moved to each new version, so clients never change):
  `https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec`
- Access: anyone, anonymous (the owner approved making it public on 2026-11-30); every call except `hello`,
  `register` and `pairJoin` needs a device key. It runs as the owner, uses only Script Properties, the script
  cache and the script lock, and needs no OAuth consent.
- Deploy: `tools/deploy_server.sh` (clasp push, move the deployment, then `tools/server_test.py`).
- Test: `python -X utf8 tools/server_test.py` makes two throwaway accounts, checks pairing, presence, documents and
  the long poll (24 checks), and removes them again.
- Inspect the current Windows pet with `python tools/tailmon_call.py get`. The diagnostic reads the locally registered Aimon identity.

## Accounts and devices

No sign-in. The first run of a device calls `register(kind, name)` and gets an account of its own and a device key
(`ak1.` + 64 hex; the server stores only its SHA-256). Another device joins that account with a 6-digit code:

1. A device in the account calls `pairCode()`: `{code, expires}`; the code lives 10 minutes, works once, and a new
   one replaces the old.
2. The new device calls `pairJoin(code, kind, name)` (with its old key if it has one: it then leaves its old
   account) and gets a key for the shared account.

Wrong codes: 30 per 10 minutes for all callers together, then `busy`. New accounts: 30 per minute. `forget(device)`
removes a device (empty = itself); when the last device leaves, the account and its documents are deleted.
Device ids are made by the server: `pc:<12 hex>` or `android:<12 hex>`; the name is the PC's or phone's name.

## Protocol

POST `{"fn": name, "args": [...], "t": key}` (JSON) -> `{"ok": true, "v": ...}` or `{"ok": false, "error": "kind: text"}`.
Error kinds: `auth` (no or unknown key: pair or register again), `invalid_argument`, `not_found`, `busy`, `internal`.
Apps Script answers the POST with a redirect to `script.googleusercontent.com`; clients follow it with GET.

| Function | Args | Returns |
|---|---|---|
| `hello` | | `{server, version, now}` |
| `register` | kind, name | `{key, account, device, name}` |
| `pairJoin` | code, kind, name | `{key, account, device, name}` (`already` when the key is in that account) |
| `pairCode` | | `{code, expires, now}` |
| `whoami` | | `{account, device, kind, name, now, devices: [{device, kind, name, seen, me}]}` |
| `rename` | name | `{name}` |
| `forget` | device | `{forgotten}` |
| `get` | path | `{seq, value, at, by}` (`presence` gives the presence document) |
| `put` | path, value, baseSeq? | `{stored, seq, value, at, by}`; with `baseSeq` only if nobody wrote since |
| `wait` | since, ms (<= 25000) | `{seq, presence, docs: {path: {seq, value, at, by}}, devices}`; `presence` null when nothing changed |
| `claim` | reason, state | presence document + `now` |
| `send` | toKind, state | presence document + `now` |
| `renew` | seq, state | presence document + `now` |
| `presence` | | presence document + `now` |

Documents are per account, 1-32 characters of `a-z 0-9 _ -`, at most 8,000 characters of JSON. In use: `slots`
(`{slots: {"1": "label | target", ...}, updated, by}`, the 바로가기; Windows merges per slot, three-way, against
what it last synced).

### Presence (the pet on one device at a time)

The same rules z's `tailmon/presence` had (2026-11-30): `{ver, owner, kind, name, seq, at, lease, reason, lastPc,
lastPcName, lastAndroid, lastAndroidName, state}`. `claim` = last caller wins (`seq` + 1 when the owner changes,
`reason` `first` when nobody held her); `send` = the holder hands her to the last device of the other kind;
`renew` = the holder extends the 180 s lease (refused for a stale `seq`); `state` is the core's JSON (<= 4 KB,
`tm_core_save_state`). A device that leaves the account frees her at once. Clients: the holder renews every 60 s;
a PC claims on its first input after >= 5 minutes idle, unlock and resume; the phone on unlock; every device
long-polls `wait`.

## Limits and the formal service

Script Properties hold 500 KB (9 KB per value): enough for the owner and a few hundred accounts. Apps Script
allows 30 simultaneous executions per user, so long polls cap the number of online devices at about 25. For the
formal service the same protocol moves to a scalable host with durable per-account storage and a push channel; clients only change the address.

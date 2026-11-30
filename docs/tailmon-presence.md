# Tailmon across devices

v's desktop secretary Tailmon (the cat in `kiiwoom8/v`'s vim.exe) lives on
**one device at a time**: one of the owner's PCs running vim.exe, or the
Android phone (an overlay drawn by the z app). She moves to the device in use.
If she appears on the phone she leaves the PC, and the other way round. The z
database document `tailmon/presence` decides who holds her. Both sides run the
same C core from v, so she behaves the same everywhere.

The server side lives in the z repo: `server/Code.js` (`tailmonClaim`,
`tailmonSend`, `tailmonRenew`, `tailmonGet`, and `dbWait`/`dbSync`/`syncOut_`),
documented in **z's `docs/TAILMON.md`**. This file is the shared protocol plus
what the PC (`vim.exe`) does; keep the protocol half identical to z's copy.

## Shared protocol (identical text in kiiwoom8/v and kiiwoom8/z)

Document `tailmon/presence`: `{ver:1, owner:"pc:<COMPUTERNAME uppercase>"|"android:<12 hex>", kind:"pc"|"android", name, seq (server increments per ownership change), at (server ms), lease (server ms, now+180000), reason:"input"|"unlock"|"send"|"lease"|"first", lastPc, lastAndroid, state:{opaque core blob <=4KB}}`.

Server fns (POST `{"fn":..., "args":[...], "t":<device key>}` like
dbGet/dbWrite; atomic under LockService; each returns the full doc):

- `tailmonClaim(device, kind, name, reason, stateJson)`: last caller wins,
  seq+1, lease reset, sets lastPc/lastAndroid.
- `tailmonSend(fromDevice, toKind, stateJson)`: only if owner==fromDevice ->
  owner = lastPc/lastAndroid of toKind (none -> unchanged), seq+1, reason
  "send".
- `tailmonRenew(device, seq, stateJson)`: only if owner==device && seq matches
  -> lease extended, state stored, else returns doc untouched.
- `tailmonGet()` -> doc or `{ver:1, owner:null}`.

Writes bump the normal change feed so dbWait pollers see them in ~1 s.

Rules: holder renews every 60 s, lease 180 s; every device long-polls dbWait,
plus tailmonGet on start, network return, and every 5 min. PC claims on first
input after >= 5 min no input, session unlock, resume, Tailmon turned on;
Android claims on screen unlock and overlay on. Expired lease -> next claim
trigger anywhere takes her (reason "lease"); idle devices never claim. Losing
device: walk off nearest edge, hide. Winning device: walk in from an edge,
continue from state. Android offline: shows her only while it is the owner by
the last doc it saw.

### What the server does exactly

- **Answer:** `{"ok":true,"v":{...doc..., "now": <server ms>}}`. `v` is the
  document as an **object** (not a JSON string like `dbGet`). `now` is the
  server clock at the answer, so a device judges `lease` without trusting its
  own clock. Errors: `{"ok":false,"error":"invalid_argument: …"}`.
- **`dbWait(since, skip, ep, ms)`** answers like `dbSync`/`dbGet` with `v` a
  **JSON string**: `{"epoch","seq","full"?, "docs":[[path, json|null], …]}`.
  `since=0` returns a full sync (every live document), so a caller that only
  wants the sequence and epoch, or a single path, passes a `skip` regex that
  skips every other path. v uses `^(?!tailmon/presence$).*`.
- **`seq`:** bumped only when the owner changes. A holder claiming again
  (e.g. on unlock while it already holds her) keeps `seq`, so renewals work.
- **Device ids:** `pc:` + 1-63 printable ASCII (vim.exe sends
  `%COMPUTERNAME%` uppercase), `android:` + exactly 12 lowercase hex. `kind`
  must match the prefix.
- **`stateJson`:** empty/null = keep the stored state; a string starting with
  `{` or `[` that parses is stored parsed; over 4096 characters is refused.

## PC behaviour (`vim.exe`, `tailmon_presence.c`)

Active only when all three hold: the z device key file exists,
`[secretary] cross_device = on` (default) and the secretary is enabled. The
device id is `pc:` + `COMPUTERNAME` uppercased, and `name` is the computer
name. Otherwise nothing runs and Tailmon is shown as before.

- **Start:** `tailmonGet`. Owner null -> claim (`first`). Owner this PC ->
  show her. Another device with a live lease -> stay hidden.
- **Claim** (only when not the owner): the first real input after >= 5 min
  without input (`input`), session unlock (`unlock`), resume from sleep
  (`input`), or Tailmon turned on (`first`). If the last doc's owner was
  another device whose lease had run out, the reason is `lease`. An idle PC
  never claims.
- **Holder:** `tailmonRenew` every 60 s with the current state. A reply whose
  owner is another device means she was lost.
- **Watching:** one `dbWait` long-poll loop (its own thread, aborted at
  shutdown by closing its WinINet handles) sees a change within ~1 s; a
  change that touches `tailmon/presence` triggers `tailmonGet`. Also
  `tailmonGet` at start, after errors recover, and every 5 min.
- **Losing** (owner is another device with a live lease):
  `secretary_presence_leave()` — she walks off the nearest edge and hides;
  vim.exe keeps running. **Winning** (owner becomes this PC while hidden):
  `secretary_presence_arrive(state_json_or_NULL)` — she walks in and
  continues from the state. Before the first successful reply, with no key,
  with the setting off, or with the secretary off, she is shown as today.
  Hidden with every call failing for 10 min -> show her again (fail open).
- **`tailmon_presence_send()`** (tray **폰으로 보내기**):
  `tailmonSend(me, "android", state)`. If the reply's owner is still this PC
  (no phone has had her yet), a tray balloon in Korean says so.

Threads: HTTP runs on workers only. A command worker (small queue: claims,
renews, sends, gets) and a long-poll worker; an input-poll worker reads
`GetLastInputInfo` about once a second. Results come back to the UI thread as
`WM_APP_TAILMON_DONE`; every `secretary_presence_*` call happens there.
`WM_APP_TAILMON_EVENT` carries unlock/resume from input.c's power/session
window (posted, never HTTP from the hook).

### Interface to the secretary (`common.h`)

Implemented in `secretary.c` by the lead; `tailmon_presence.c` only calls
them (UI thread):

- `void secretary_presence_leave(void);` — walk off, hide.
- `void secretary_presence_arrive(const char *state_json);` — walk in; the
  state may be NULL.
- `int secretary_presence_state(char *buf, int cap);` — length of a JSON
  object <= cap, 0 if none.
- `BOOL secretary_presence_hidden(void);` — hidden by a leave.

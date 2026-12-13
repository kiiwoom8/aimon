# Aimon server

Aimon's own sync server (since 2026-11-30; before that the pet's presence and the 바로가기 slots went through the
owner's z server). It is a Google Apps Script web app in the owner's Google account, separate from z: its own
project (`server/.clasp.json`), its own storage, its own device keys. Accounts are Google accounts and nothing else
(since 2026-11-30: `register`, `pairJoin` and `pairCode` answer `login:`): a second, tiny web app (`server-login/`,
project "Aimon sign-in") signs the Google address for it. A GET of the same address serves the web page
(`server/web.html`). Not GitHub Pages: Pages serves
only static files, and the server must keep accounts, count exp and long-poll; Apps Script does that for free with
no machine to run.

- Address (one deployment, moved to each new version, so clients never change):
  `https://script.google.com/macros/s/AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow/exec`.
  **The clients' address is the VM's `https://aimon-132-145-120-208.sslip.io/api`** (section "The API on the VM"): the same calls,
  answered by the same files, and the data is in the VM's store since the cutover of 2026-12-04. The Apps Script address is frozen:
  it answers `moved:` to every call but `?hello=1` and the signed operations calls (section "Frozen server").
- Access: anyone, anonymous (the owner approved making it public on 2026-11-30); every call except `hello` and the
  sign-in calls needs a device key of a Google-signed account (a key of an older unsigned account may only call
  `whoami` and `forget`, and signs in to keep its pet). It runs as the owner, uses only Script Properties, the script
  cache and the script lock, and needs no OAuth consent.
- Sign-in page: `https://aimon-132-145-120-208.sslip.io/login.html` (`web/login.html`; `A.GOOGLE_CLIENT_ID` set since
  2026-12-05). The old Apps Script page (runs as the Google user who opens it, scope `userinfo.email` only) stays deployed
  for links already handed out and as the way back (`A.GOOGLE_CLIENT_ID: ''`):
  `https://script.google.com/macros/s/AKfycbytKLFDVf8lfg4mc7qAu3tL1iOmQvhRdsbRYBREpnzQ49c4QyjrSDIiNywo9SsYWzMg/exec`
  (section "Google sign-in").
- Deploy: `tools/deploy_server.sh`: the offline tests, `~/.config/aimon/api-secret.js`, then `tools/deploy_web.sh` (the server
  files, the API host and the page on the VM) and `tools/server_test.py` against the VM. Nothing goes to Apps Script since
  2026-12-04; `AIMON_LOGIN_PUSH=1` also pushes the sign-in page (`server-login/`, clasp) when it changed. Needs `~/.config/aimon/login-secret` (64 hex, the HMAC secret shared by the two projects;
  never in git; copy it from DESKTOP-R80NV8P to deploy from another PC). The admin list `~/.config/aimon/admins`
  (optional, one address a line) goes into `server/secret.js` only, as `ADMIN_HASHES` (section Aimons).
- Test: `python -X utf8 tools/server_test.py` makes throwaway accounts, checks pairing, presence, documents, the long
  poll, Google sign-in (with a made-up address, signed here with the secret), exp, the Aimons (the default Nyamo,
  `select`, the admin functions refused for a non-admin) and the shop (a signed grant, buying with and without enough
  coins, a double submit, `put` refused on the shop documents; about 65 checks, ~3 minutes), and removes them again. It
  posts `text/plain` with its own User-Agent, like the clients.
- Operations (backups, health, reports, export and deletion, the privacy page): section "Operations". `tools/deploy_server.sh`
  also makes `~/.config/aimon/backup-secret` once and writes `BACKUP_SECRET` and `CONTACT_EMAIL` into `server/secret.js`.
- Inspect the current Windows pet with `python tools/tailmon_call.py get`. The diagnostic reads the locally registered Aimon identity.

## Accounts and devices

### Google sign-in (since 2026-11-30)

One Google address = one Aimon account: its pet (presence, state, exp) and its 바로가기. PC: tray "Google 계정으로
로그인..."; phone: Aimon -> "Google 계정으로 로그인".

1. The device calls `loginStart(kind, name)` (with its key if it has one) -> `{nonce, url, expires}`; the nonce (64
   hex, 15 minutes) is the device's secret.
2. It opens `url` (the sign-in page, `?n=nonce&k=kind&d=name&hl=`) in the browser. Google signs the user in; the
   page shows the address and the device's name, and on **연결** the server gets
   `loginDone(nonce, email, ts, sig)`, `sig` = HMAC-SHA256(secret, nonce \n email \n ts). The click is there so a link
   someone else sends cannot put their device into your account.
3. The device long-polls `loginPoll(nonce, ms)` and gets `{key, account, device, name, email}`, or
   `{already: true, ...}` when its own account became the Google account's.

The sign-in page (`url`) is `server/Code.js` `loginUrl_()`: the VM's own page when `A.GOOGLE_CLIENT_ID` is set, else
the Apps Script page `A.LOGIN_URL`; the web page's 로그인 link (`?w=1`, built by `tools/build_web.py`) follows the same
rule. No client holds the address, so setting the client id moves every client at the next `loginStart`.

- **The VM's page** (`web/login.html`, built into `login.html` beside the web page with `A.API_URL` and
  `A.GOOGLE_CLIENT_ID`; Kim 2026-12-05: "if any apps of mine use google script, get rid of that then choose the fastest
  way"): it keeps `n`, `k`, `d`, `hl` in sessionStorage and sends the tab to Google's account chooser (OpenID Connect,
  `response_type=id_token`, `scope=openid email`, `nonce` = `state` = the sign-in's nonce, `prompt=select_account`; no
  Google script). Google comes back to `login.html#id_token=..&state=..`; the token leaves the address at once. A
  device: the address (read from the token, only to show it), the device and [연결]; the click posts
  `{fn: 'loginToken', args: [nonce, idToken]}`. The web page (`?w=1`): a random nonce of the page, the token goes at
  once as `webToken` and the page opens `/#g=..&ts=..&s=..` as before. Texts in Korean, English and Japanese (`hl`).
- **The VM host checks the token** (`web/api/aimon-api.mjs`, answered before the mode, so the server files stay as
  they are): Google's tokeninfo (`https://oauth2.googleapis.com/tokeninfo`) must answer `aud` = the client id, issuer
  `accounts.google.com`, `email_verified`, not expired, `nonce` = the given one; then the host signs the address with
  `LOGIN_SECRET` and runs `loginDone` (a device) or answers `{g, ts, s}` signed `web \n address \n time` (the web page,
  each ID token once). Refusals: `auth:` (any check), `invalid_argument:` (not a token, a bad nonce), `unavailable:` (no
  client id, Google down). Tests: `tools/api_vm_test.mjs` section 7 (a stand-in of tokeninfo).
- **The Google client** (Kim's account, made 2026-12-05): Google Cloud project `aimon-516716` ("aimon"), Google Auth
  Platform app 아이몬, audience External, In production (basic scopes only, so no review); home page
  `https://aimon-132-145-120-208.sslip.io/`, privacy page `.../privacy.html`, authorized domain `sslip.io` (Google took it
  although sslip.io is not on the Public Suffix List); client "aimon web" (Web application), JavaScript origin
  `https://aimon-132-145-120-208.sslip.io`, redirect URI `https://aimon-132-145-120-208.sslip.io/login.html`. Its id is
  `A.GOOGLE_CLIENT_ID` (public; the client secret is not used and kept nowhere). Google's chooser and consent name the
  app "sslip.io", not 아이몬, until a brand verification (Branding -> verify; optional). Should Google ever refuse the domain,
  the page can live on GitHub Pages (`kiiwoom8.github.io`, already authorized for kiiwoom8/chwisik), with `loginUrl_()`,
  `build_web.py` and the client's redirect URI changed to match.
- **The Apps Script page** (`server-login/`, the old page; back in use if `A.GOOGLE_CLIENT_ID` is emptied): it reads the address
  (`Session.getActiveUser`) and posts the signed `loginDone` itself; a fallback link does the same through the server's
  `doGet` (`?ln=`); `?w=1` signs `web \n address \n time` and links to the web page. It keeps working after the switch
  (links from a `loginStart` of the last 15 minutes).

The first sign-in of an address keeps the device's unsigned account (pet, exp, shortcuts and paired devices come
along). An address Aimon knows already: the device moves into that account; when its old account was unsigned and
it was the last device there, the old exp is added and its 바로가기 are kept if the Google account had none.
`whoami` gives `email` and `exp`. Index: Script Property `g:<sha256(address)>` -> account; removed with the account.

### Devices

A device without a key starts the sign-in with `loginStart(kind, name)` and no key; `loginPoll` gives it its key
(`ak1.` + 64 hex; the server stores only its SHA-256). There is no other way into an account (the 6-digit link codes
and unsigned accounts ended on 2026-11-30). `forget(device)` removes a device (empty = itself); when the last device
leaves, the account and its documents are deleted.
Device ids are made by the server: `pc:<12 hex>` or `android:<12 hex>`; the name is the PC's or phone's name.

## Protocol

POST `{"fn": name, "args": [...], "t": key}` (JSON) -> `{"ok": true, "v": ...}` or `{"ok": false, "error": "kind: text"}`.
Error kinds: `auth` (no or unknown key: sign in again), `login` (not a Google account yet: sign in), `invalid_argument`,
`not_found`, `busy`, `internal`.
Apps Script answers the POST with a redirect to `script.googleusercontent.com`; clients follow it with GET.

| Function | Args | Returns |
|---|---|---|
| `hello` | | `{server, version, now}` |
| `loginStart` | kind, name | `{nonce, url, expires, now}` (key optional) |
| `loginDone` | nonce, email, ts, sig | `{email}` (from the sign-in page) |
| `loginPoll` | nonce, ms (<= 25000) | `{pending}` or `{key, account, device, name, email}` (`already` when unchanged) |
| `whoami` | | `{account, device, kind, name, email, exp, now, relay, devices: [{device, kind, name, seen, me, online, bat}]}` (`relay`: the account's relay channel, section Relay; `online` and `bat` `{p, c}`: section Handoff) |
| `rename` | name | `{name}` |
| `forget` | device | `{forgotten}` |
| `get` | path | `{seq, value, at, by}` (`presence` gives the presence document) |
| `put` | path, value, baseSeq? | `{stored, seq, value, at, by}`; with `baseSeq` only if nobody wrote since |
| `wait` | since, ms (<= 25000) | `{seq, presence, docs: {path: {seq, value, at, by}}, devices}`; `presence` null when nothing changed |
| `claim` | reason, state | presence document + `now` |
| `send` | toKind, state, shownMs | presence document + `now` |
| `renew` | seq, state, shownMs | presence document + `now` |
| `presence` | | presence document + `now` |
| `summon` | device (empty = this one) | presence document + `now` (the device of the account becomes the owner) |
| `release` | | presence document + `now` (only the device in `from`: it walked her off its screen) |
| `webCode` | | `{code, url, expires}`: a one-time link (2 minutes) that opens the web page signed in |
| `shop` | | the shop (section Shop): `{coins, paid, currency, coinExp, nextCoin, paidOpen, items, inventory, ledger, now}` |
| `buy` | item, request id, price, opts? | the shop after it plus `bought` and `n` (its ledger entry); `repeat: true` for a request id already done |
| `allocate` | stat, n | `{level, stats, points}`: spends n stat points (the web page's +1 does the same) |
| `aimons` | | the account's Aimons (section Aimons): `{active, admin, max, list, lines?}` |
| `select` | id | switch the active Aimon; the aimons view |
| `adminSet` | id, form | admin only: set (null/'' clears) a pet's fixed form; the aimons view |
| `name` | id, name | free first name of a pet never named; the aimons view |
| `adminAdd` | line, form, name? | admin only: add a pet with a fixed form (or an egg), make it active, free; the aimons view |
| `report` | kind, build, text | `{stored, kept}`: an opt-in crash / perf report; refused while `reports` is off (section Operations) |
| `backupDump`, `backupRestore`, `opsStatus` | ts, ..., sig | the VM's signed backup, restore and status calls (section Operations) |
| `feed` | id? | a meal for pet id (empty = the active one): `{fed, text, recovered, food, pet, aimons}`; costs one 밥 of the stock |
| `battle` | id?, req, claims? | a PvP battle for pet id against a sparring partner: `{result, won, rating, ratingDelta, coins, degenerated, text, pet, pvp}`; `req` a new id of 8-64 of `A-Z a-z 0-9 _ -` per battle (a repeat is answered from the stored battle, never fought again); `claims` must be empty |
| `socialInbox`, `socialWave`, `socialAck`, `achvPending`, `achvSeen`, `tourDone` | | stubs for old PC and phone builds: an empty answer (section "Species ideas", Removed features) |
| `socialSync` | ts, sig | the VM's signed list of live idea ids, so it can delete the pictures of removed ones |
| `noteDraft` | k, text | 쓰던 글 (2026-12-10): the text typed in a composer and not sent, one per account (the one typed last, last write wins), in its own document `notedraft` so a pause in typing never bumps the notes' `seq`; the `notes` view carries it as `draft` `{k, text, at, by}` or `null`; blank text clears it; `noteAdd` clears a draft that is the text just added (or a start of it written by the same device); rate limit `draft`. A device keeps what it last pushed or showed and takes the account's draft into its field only while the field still holds that |
| `notes`, `noteAdd`, `noteSet`, `noteDel`, `noteArc`, `noteImport` | req, text, due, id?, k?, pin?, c? / id, patch / list | 메모 (section "메모"): the account's notes `{now, seq, max, memoText, items}` in two lists (할 일, 메모장); every change names a request id; the answer is the whole view (`feat: 2`, `arc`, items with `pin` and `c`; Keep's features, section "메모") |
| `alarms`, `alarmAdd`, `alarmParse`, `alarmSet`, `alarmDel`, `alarmDone` | one object | 알람 (section "알람"): the account's alarms and timers; every change names a request id (`req`); the answer is the whole view (`alarmParse`: what the words mean) |
| `plusGrant` | email, days, note, ts, sig | `{until}`; no key: signed by the owner (section "아이몬 플러스") |
| `grant` | email, coins, exp, note, ts, sig | `{coins, exp}`; no key: signed by the owner (support, tests; section Shop) |

Documents are per account, 1-32 characters of `a-z 0-9 _ -`, at most 8,000 characters of JSON. In use: `slots`
(`{slots: {"1": "label | target", ... "30": ...}, meta: {"3": [pin, uses]}, updated, by, v}`, the 바로가기, keys 1-30; `v: 2` marks a writer that knows 10-30: a `put` of `slots` without `v >= 2` keeps the stored 10-30, so an old build cannot erase them; `meta` (2026-12-04, `v: 3`) holds each slot's pin flag and use count for the bubbles' order (pinned first, then slot order; the counts do not reorder), and a `put` without `v >= 3` keeps the stored `meta`; Windows merges per slot, three-way, against **Since 2026-12-11 `slots` is only a view** of the first 30 web shortcuts for builds from before the shortcut list (section "바로가기"): the list itself is `links:0..f`, and the 8,000-character refusal is gone.
**A writer of `slots`, `pet` or `modules` puts with the `seq` of the document it merged (2026-12-13):** a `put` without a base number is blind and deletes nothing (`linksFromSlotsPut_`), so the PC (`zsync.c`) sends the `seq` of its `get` and, on `stored: false`, merges again with the newer list instead of overwriting it; the phone (`Account.editSlots`) and the web page (`setSlots`) always did. The PC does the same for `pet` and `modules` (HISTORY 340): there a put without the number is not blind but overwrites a switch another device changed after the get.
what it last synced; the meta follows the slot's content: use counts only grow, a pin changed on this side wins); `pet` (since 2026-11-30: `{roam, play, smooth, react, animate, shift_tap, sound, accent, tsize, lang, hidefs, dodge, aware, night, hungry, theme, bubble, by}`; `bubble` (2026-12-05) is the bubble's layout (말풍선 구성): text, the items in order, comma-separated, a hidden one with a leading `-`, a PC key as `:k` after an item (2026-12-06: one lowercase letter a-z, once, never on `quick`; `note:m`), `''` = the default (`BUBBLE_ITEMS_`: `page` 이 페이지 추가, `edit`, `screen` 다음 화면, `record`, `feed`, `file`, `clip`, `find` 폰 찾기, `note`, and `quick` the quick settings row; an item the text leaves out follows the listed ones in this order; 아이몬 메뉴 and 아이몬 종료 are never in it and always last); only `setPet` writes it (an unknown word, a repeat or over 200 characters is refused) and a device's `bubbleMove` moves one button in it (2026-12-08, a button dragged in the bubble), a device's `put` without it keeps the stored one and a bad copy is replaced by it (`petKeep_`); the PC mirrors it into `[secretary] bubble`, the phone reads it from its cached copy; the six after `lang` (2026-12-04) are switches 0/1 (`hidefs` 전체 화면에서 숨기, `dodge` 커서 피하기, `aware` 주변에 반응, `night` 밤에는 졸려요: on by default; `hungry` 배고픔: off) and the bubble theme `theme` (`default`, `night`, `sakura`, `mint`, `mono`; a theme that is not in the inventory is refused by `setPet` and put back by a device's `put`); a device that does not know them leaves them out and the stored value stays; `sound`, `accent` and `tsize` (2026-12-04) are the bubble's soft sounds 0/1, accent colour 0-5 and text size 0-2 = 100 / 115 / 130 %, the pet's
switches every device follows: 0/1, `animate` also -1 = follow Windows; the PC merges per key, three-way, and on its
first sync with an account takes the account's values (a key its base record lacks also takes the account's value);
the phone uses roam and play, writes a key it changes and keeps the others; the web page changes roam and play through
`setPet`; owner: "always sync everything between environment (pc, moble)". Her size is not in it: it was `size` 1-5
for a few hours on 2026-12-03, then became each device's own (Kim: "set aimon's size change into the device's setting,
rather than whole"): a PC's `[secretary] size`, published in its menu document as `size: {now, cmd}` and changed from
the page with `command` (`cmd` + n - 1, the PC's 크기 items), the phone's prefs through the app; an old `size` left in
the document is ignored); `modules` (since 2026-12-02: `{vim, lock, record, record_hotkey, record_mode, record_audio, record_fps, record_cursor,
by}`, Aimon's modules and the screen recorder's settings (`lock` = the PC's keyboard lock module, since 2026-12-03, default 1, PC-only: the phone ignores it): 0/1 switches, the hotkey as text such as `"Ctrl+Alt+R"`,
the mode `ask` / `screen` / `window` / `aimon` / `audio` (sound only, an .m4a), fps 10-60; every PC merges it per key, three-way, into `[modules]` of
its settings file like `pet`, and the web page's 모듈 tab changes one key at a time through `setModules`; the phone
reads it from the long poll for its bubble's 화면 녹화 (record, record_mode, record_fps, record_audio and the voice keys of 2026-12-12: `record_mic` 0/1 default 1, `record_mic_gain` dB -12..24 default 0, `record_audio_kbps` 96/128/192/256/320 default 192 (the PC's encoder stops at 192), `record_tracks` `mix` | `split` default `mix`, `record_mic_ns` 0/1 default 0 (phone only); the microphone device is each device's own, `record_mic_device` in the PC's `[modules]`, never in the document); the snipping tool 캡처 of the same module (since 2026-12-11; the `record` switch covers it) adds `snip_hotkey` (a hotkey as the others, default `Ctrl+Alt+S`, PC only), `snip_mode` (`rect` | `free` | `window` | `screen`, default `rect`: the mode the tool opens in; the phone has no window and opens `window` as `screen`) and `snip_save` (0/1, default 1: also save a file, the clipboard always); an older PC's put keeps them (`modulesKeep_`), a value outside the list reads as its default; the PC <-> phone tools add `clip`, `clip_hotkey`, `clip_link`, `notif`, `find`, `battery`, `snap`, `snap_hotkey`: section "Handoff")); `m-<kind>-<id>` (a device's menu for the web page: `{kind, items: [{id, t, a?, c?, d?, x?} |
{s: 1} | {t, c?, k: [...]}]}`, id = the command, t = label, a = shortcut, c = checked, d = disabled, x = asks first,
k = submenu; the PC publishes its private command menu as it is when it changes and every 10 minutes); `c-<kind>-<id>` (a web
command for that device: `{item, at, n}`; the device runs it from its long poll, never from the first read after a
start, and only when the item is in its menu and enabled). `stats` changes only through `allocate` and the shop's
respec, `pvp` only on the server; `wallet`, `ledger`, `inventory`, `catalog`, `aimons`, `reports` and `social` are written by the server only (`achv`, `tour` and `inbox` are refused the same way but nothing writes them any more)
(`buy`, `shop`, `grant`, `select`, the admin's `adminSet` / `adminAdd`, the web page's `setReports`): `put` refuses all of them, and devices read
them with `get` or hear of them in `wait`. Since 2026-12-04 `notes` (section "메모"), `alarms` (section "알람"), `days` (the removed 오늘의 기록's old documents: nothing writes or reads them, `put` refuses them) and `plus`
(section "아이몬 플러스") are server documents too. `slots` takes keys 1-60 on an account with 아이몬 플러스 (`v: 4` marks a writer that knows 31-60; a (2026-12-11: no count limit any more; `slots` is the derived view for old builds.)
`put` of anything older keeps the stored 31-60 and drops any above the account's limit; PC and phone know 1-30 today).

### Aimons (since 2026-12-02)

A player owns several Aimons (docs/SPECIES.md 3, 4.1). The server document `aimons`
`{active: '<id>', n: <last number>, list: [{id: 'a<n>', line, start, bank, since, born, fixed?, name?, named?}]}` is written by the
server only: `start` = the stage it began at (a bought egg is 0), `bank` = exp it earned while active before, `since` =
the presence exp when it became active (null while not active), `born` = when it was added, `fixed` = the form id an
admin set (then its stage is that form's), `name` = the player's name for it (1-12 characters, `petName_`: trimmed, one space between words, no control characters), `named` = it was ever named (the free first naming is then used). An account without the document has one Nyamo at stage 2, `start: 2,
bank: 0, since: 0`, so every existing account keeps its pet (its exp = the account's presence exp); the default is never
written until something changes. Species lines live in `assets/species/<line>/species.json`; `Code.js`'s `LINES_` only
lists their stages 0-2 (nyamo, dambi, porong, cogi).

- **Exp, stage, form.** A pet's own exp = `bank` plus (while active) the presence exp it earned since `since`. Its stage
  is the admin's `fixed` form's stage if set, else `max(start, computed)`: 0 while own exp < 30 (30 lit minutes, the
  hatch), then 1 until `level_(own exp).level >= 5`, then 2; its form is the line's stage form. `level`, `into`, `need`
  come from `level_(own exp)`. Stats and stat points stay account-wide.
- **Switching** (select, buying an egg, an admin add) goes through `locked_` + `commit_`: the old active banks its exp
  (`bank += own exp while active`, `since = null`) and the new one gets `since = presence exp`, one change number so
  every device's long poll hears it.
- **View** `aimons` -> `{active, admin, max (8), list: [{id, line, lineName, form, formName, stage, exp, level, into,
  need, hatchLeft (an egg only, minutes), fixed?}], lines: (admin only) {line: {name, forms: [{id, name, stage}]}}}`.
  Each pet also has `name` (its own name or '') and `displayName` (name, else form name, else line name).
  `select(id)` switches and returns it. `whoami` and the web page's `status` carry `aimon: {id, line, form, stage,
  level, name}` (name = displayName) of the active pet so every device knows what to show.
- **Admin** (the owner): `tools/deploy_server.sh` writes `var ADMIN_HASHES = [...]` (SHA-256 hex of each lower-cased,
  trimmed line of `~/.config/aimon/admins`, an optional file; empty otherwise) into `server/secret.js` only, never in
  git. `isAdmin_` hashes the account's address the same way and checks the list (none defined = nobody). `adminSet(id,
  form)` sets (or with null/'' clears) a pet's `fixed` form, which must be a stage 0-2 form of that pet's line.
  `adminAdd(line, form)` adds a pet of any line with `fixed` = form (or an egg when empty), makes it active, free; both
  refuse (auth:) for a non-admin. The web page shows a form dropdown per pet (all its line's forms and 자동) and an
  아이몬 추가 row (with an optional name) for an admin.
- **Naming.** `name(id, name)` gives a pet that was never named (no `name`, no `named`) its first name, free; a second
  call is refused ("이름을 바꾸려면 상점의 이름 변경권이 필요해요"). A pet named at an egg purchase (`buy` opts.name) or
  by `adminAdd(line, form, name)` counts as named. Changing a name is the shop's `rename` item. The web page shows
  every name through its `esc()` helper (`<` and `>` are allowed in a name).


### Presence (the pet on one device at a time)

`{ver, owner, kind, name, seq, at, lease, reason, lastPc, lastPcName, lastAndroid, lastAndroidName, state, from,
fromLease, released, exp, expMs, credAt, ownAt}` plus `now` and `clear` in every answer. `ownAt` = when the owner
itself last claimed or renewed (0 after a hand-over it has not taken yet). `claim` = last caller wins (`seq` + 1
when the owner changes, `reason` `first` when nobody held her); `summon` = the same for a chosen device of the
account (web page, tray, app), refused (`offline:`) for another device that has not called the server within 90 s
(script cache `l:<device>`, written on every call; a phone with its screen off does not call); `send` = the holder
hands her to the last device of the other kind if it runs, else another of that kind that runs, else the last one; `renew` = the
holder extends the 90 s lease (refused for a stale `seq` or while parked); `park` (state, shownMs) = the holder is going
away (PC sleep, lock or display off; phone screen off): it counts as hidden (since 2026-12-03 it keeps her drawn on its
dark screen and removes her if another device claims; since 2026-12-04 only while its long poll answers, and a PC
going to sleep hides her at once), its exp is credited, `lease` = now and `parked` =
true, so the next claim is `clear` at once instead of waiting up to 65 s (Kim 2026-12-02: "as soon as the pc goes sleep
and i turn on the mobile screen, aimon transfers to the mobile and vice versa"); she stays its own until another device
claims, and its own claim takes the lease back. `claim` with `reason` `wake` (a phone screen turning on, or a device in
use that sees a parked or lapsed holder) takes her only when nobody holds a live lease: no owner, a parked one or a
lapsed lease; otherwise nothing changes. `state` is the core's JSON (<= 4 KB, `tm_core_save_state`).
A device that leaves the account frees her at once.
`bubbleMove` (id, ref, after; 2026-12-08, a button of the bubble dragged to another place on a PC or a phone; Kim: "let
users can change button position using drag, just like shortcuts except quit aimon and aimon menu"): button `id` goes just
before button `ref` (just after it when `after` is true) in `pet` `bubble` as stored now, so a 말풍선 구성 change made
meanwhile on the web page or another device stays; hidden buttons, the PC letters, `-quick` and `web:k` are kept
(`bubbleParse_` / `bubbleText_`, the same reading as web.html `bbParse` / `bbText`; the default order writes `''`). Both
ids are buttons of `BUBBLE_ITEMS_` other than `quick` (아이몬 메뉴 and 아이몬 종료 are not in the layout and never move),
else `invalid_argument`. Answers `{bubble}`, the layout now; a change bumps the account's seq, so every device gets the
`pet` document as for any write. The PC (`aimon_bubble_move`) and the phone (`TailmonService.bubbleMove`) show the move at
once and keep the answer, one move at a time in the order they were made; meanwhile they show the layout the server last
confirmed with the moves not answered yet applied, so a failed move leaves out exactly that one (2026-12-09).

`bubbleKey` (id, key; 2026-12-12, a button's letter set in the bubble itself on a PC: right-click the button and press the letter; Kim: "i want to set shortcut of a button in bubble chat directly, along with editing through aimon menu"): button `id` (a button of `BUBBLE_ITEMS_` other than `quick`, or `web` = 아이몬 메뉴) gets the letter `key` (one lowercase a-z, `''` takes it away) in `pet` `bubble` as stored now; a letter another button had goes to this one, the order, hidden buttons and `-quick` stay; else `invalid_argument`. Answers `{bubble}` like `bubbleMove`; the PC (`aimon_bubble_key`) queues it with the moves, in order. A server from before this call answers `not_found: no function bubbleKey`; the PC (`aimon_net.c` `bubble_key_by_put`) then saves the letter as the web editor saves a layout: `get` the `pet` document, give the button its letter in `bubble` (`secretary_bubble_key_text`, the same rule), `put` the document back with `baseSeq` (up to 3 tries when another device wrote it first; `secretary_pet_with_bubble` leaves the other members as they were). `setPet` is not usable from a PC: it takes a web session token, a device has only its key.

`dismiss` (state, shownMs; 2026-12-08, the bubble's **소환 해제**; Kim: "add option for desummoning aimon. when desummon,
summoning icon appears just like when aimon move to another device") = the holder sends her away: its exp is credited and
its state kept, `owner` = null, `seq` + 1, `reason` `dismiss`, no `from` (it hides her as it asks), and `away` = true.
While `away` every `claim` answers the document unchanged, whatever its reason (`first`, `input`, `wake`, `unlock`, `lease`,
even `summon`), and `renew`, `park`, `send` and `parcelReady` change nothing, so no device takes her by itself, a build from
before `away` included; every device shows its summon icon. `summon` (a device's icon or tray, the web page's 내 기기)
ends it (`handTo_` deletes `away`) and she is the summoner's at once, `clear`. Only the holder may dismiss (another
device's call answers unchanged). The web `status` carries `presence.away`. The holder sends no relay `gone`: a device
in use would take her on it. Stored with `owner` null, the document is answered to devices with the pseudo-owner `away`
(never a device id), a live lease and `clear` false (`presenceOut_`): a build from before `away` reads that as "on
another device" instead of free, where its claims, each refused at once, looped. `tools/presence_test.mjs` checks it,
and that every call the PC and the phone send gets through `doPost` (`AUTHED_`: `park` was missing until 2026-12-08).
A dismiss whose answer is lost may still have gone through: the PC keeps her hidden and asks (`g_dismiss_check`, a `get`)
and shows her again with the failure balloon only when the server still names it; the phone's renew does the same. The
devices' "a dismiss is on its way" flag ends with its answer, an account or key change, or after a minute.

Never on two screens (Kim 2026-11-30: "never let aimon appear both on pc and mobile"). Each change of owner records
`from`: the device that may still show her (the old owner if it was clear and claimed or renewed within the last
65 s, else the one the old owner was still waiting for) and `fromLease`: the earlier of its lease end and 65 s after
its last claim or renew (it hides by itself 60 s after that). An owner that never took her is not waited for. `clear` = no `from`, or `from` is the owner, or `from` called `release`
after hiding her on its screen, or `fromLease` passed. The owner shows her only while `clear`. Clients are fail
closed: the holder renews every 30 s, early when less than 20 s of confirmed time is left, and again 5 s after a
failed renew (since 2026-12-01: one lost renew used to walk her off and back), and hides by itself once no reply
confirmed its lease within lease - 30 s, counted from when that request was sent, so an offline holder is gone before `fromLease`; a device that is not
signed in or has no answer yet shows nothing. A device shows her only on its own grant (2026-12-13): an answer naming it the owner, `clear`, and `ownAt` > 0; with `ownAt` 0 (handed to it by `summon` from the web page or another device) it renews first, so `handTo_` waits for it on the next hand-over. Nothing is drawn ahead of a claim, and nothing while the device has no network (docs/tailmon-presence.md "Offline and the grant"). A PC claims on its first input after >= 5 minutes idle, unlock, resume
and its display coming back on (not at the lock screen); the phone on unlock, and `wake` when its screen turns on;
every device long-polls `wait`. `tools/presence_test.mjs` checks park and wake offline (release.yml, deploy).

### The web page

**Own host since 2026-12-03** (Kim: "currently aimon web is running on google app. host this just like z app on vm"):
`https://aimon-132-145-120-208.sslip.io/`, a static page on the Oracle VM `me-usage-live` (the `me` repo's usage
collector host, Tokyo, 1 GB) served by Caddy 2.6 from Ubuntu's archive (`web/Caddyfile`, `/var/www/aimon`), HTTPS from
Let's Encrypt that Caddy renews itself. No Google banner, no Apps Script frame, first byte from Tokyo.
- **Build and deploy:** `tools/build_web.py` turns `server/web.html` into a static `index.html` (fills the sign-in
  address and `community.html`, adds the title, viewport, icons, `manifest.webmanifest` and `window.AIMON_API`) and
  copies `web/static/` beside it; `tools/deploy_web.sh` builds, copies it to the VM over SSH (`~/.ssh/me_usage_oci` or
  `me_usage_oci_book`, `AIMON_VM_KEY`), swaps `index.html` in last and checks the live page's SHA-256.
  `tools/deploy_server.sh` runs it right after the API deploy, so the page never calls a function that is not live.
- **Transport:** the page posts `{fn: "web", args: [session token, fn, args, lang]}` (text/plain, a simple CORS request) to
  the API; `doPost` answers with `webApi`'s `{ok, v}` or `{ok: false, error}`. The page has no Apps Script code path since
  2026-12-04 (`google.script.run` and `google.script.url` are gone; Apps Script is frozen).
- **Speed (2026-12-04; Kim: "maximize aimon's app and its web's speed"):**
  - The first status leaves from a script in `<head>` (`window.AIMON_FIRST`: a stored session, no `#c=` / `#g=`, the language
    chosen as `i18n.html` does) while the browser still reads the page; `start()` takes that answer when it is good for this session
    and language, else asks as before.
  - Freshness: the page keeps one `poll` (seq, 25000) open; the VM host holds it until the account's change number differs from
    `seq` (`status.seq`), and the page then reads the status once (at most a little over once a second in a burst). A status every
    20 s catches what changes without a number (a device's online mark); a hidden page does neither; a server without `poll`
    (`not_found`) gets the status every 5 s as before. The page's own commands keep their follow-up reads.
  - `tools/build_web.py` inlines the font stylesheets (Pretendard from jsDelivr, the Material Symbols subset from Google Fonts),
    fetched at build time, and serves their files as `/fonts/<hash>.woff2` (the icon font preloaded); it fits every form's sit pose
    and reference (`assets/species/<line>/art/<form>/hubs/sit@4x.png`, `reference@4x.png`) as `fitPet` did (cropped to the
    drawing, alpha above 24, a square 1.12 times the longer side) into 256 px WebP `/p/<hash>.webp`, listed in `window.AIMON_PICS`
    (`{"<line>/<form>": {sit, ref}}`); the page takes those first, then GitHub. Caddy keeps `/fonts/*` and `/p/*` a year
    (`immutable`); downloads and fitted pictures are cached in `build/web-cache`.
    The empty-state pictures and the welcome hero (`assets/ui/<name>.png`, from ChatGPT or Gemini, never edited) are scaled to WebP the same way, listed in
    `window.AIMON_ART` (`{name: "/p/..webp"}`); a picture that is missing is left out and the page shows text only. Without Pillow the page takes the pictures from
    GitHub; a font that cannot be fetched keeps its CDN link.
  - Look tokens (Aimon UI 2, 2026-12-12): `server/web.html`'s `:root` is the page's token block; its scales (space, radius, type, elevation, motion) sit between
    `aimon-scales:begin` / `:end`, and `tools/build_web.py` copies that block into `login.html`, the welcome template, `status.html` and the privacy pages at
    `/*@aimon-scales*/` and fails when `studio/studio.html`'s copy differs. The bubble accent and theme are tokens too; `applyAccent` runs from a `<head>` script
    with the look saved in `localStorage.aimonLook`, so no page paints in the default teal first. The values: `docs/DESIGN.md`. Step 2a (2026-12-13) applies the shapes: radius roles, type steps, `--dur-*` motion, button 36/44 px, switch, segmented, toast (`--ink` ground), dialog/sheet, solid header and tab bar, flat skeleton; colours are unchanged.
  - The API's answers are compressed (Caddy `encode zstd gzip`) for a client that asks (browsers, the phone; the PC's WinINet asks
    for neither). The PC's calls already reuse one connection (WinINet's pool, measured 45-54 ms a call after the first).
- **Links:** `webCode` gives `web` (the VM page) beside `url` (the Apps Script page, which apps from before 2026-12-03
  still open); the page's `code` call answers `here` too, the device that asked for the code: the page keeps it
  (`aimonWebHere`) and shows that PC's 설정 → 이 PC card (its build and update state, from the `app` object of its menu
  document `m-<device>`, written by `update.c` `update_menu_json`; 업데이트 확인 = `command` with `app.cmd`; 아이몬 크기 from
  its `size` object, a step = `command` with `size.cmd` + n - 1) and marks it
  in 내 기기; the PC (`AIMON_WEB_PAGE`, `aimon_net.c`) and the phone (`R.string.web_url`) open `web`. The sign-in
  page's `?w=1` sends the signed address to the VM page (`server-login` `AIMON_PAGE`).
- **VM setup** (once, idempotent): `web/vm_setup.sh web/Caddyfile` on the VM (Caddy, iptables 80/443 saved with
  `netfilter-persistent`, `/var/www/aimon` owned by `ubuntu`). The VCN's default security list needs an ingress rule
  TCP 80,443 from 0.0.0.0/0 (OCI console; it allowed only 22 before).
- **Other sites on the VM:** `web/Caddyfile` ends with `import /etc/caddy/sites/*.caddy`; another project puts its own site block there (kiiwoom8/z: `z-132-145-120-208.sslip.io`, its `tools/deploy_vm.sh`), so a deploy of this Caddyfile keeps it.
- **Risks:** the name is the VM's ephemeral public IP through sslip.io: if the instance is stopped and gets a new IP, or
  sslip.io is down, the page is unreachable. A new IP means a new name in `web/Caddyfile`, `server/Code.js`
  `A.WEB_PAGE`, `server-login/Code.js` `AIMON_PAGE`, `common.h` `AIMON_WEB_PAGE` and `AIMON_WEB_HOST` (the relay), `strings.xml` `web_url` and
  `tools/deploy_web.sh`, then a server deploy and a release. Making the IP reserved in OCI removes the first risk.

The old address: `GET` of the API address still serves `web.html` (HtmlService, runs as the owner like the API). It signs in with a
device's one-time code (`#c=`, from `webCode`: the PC opens it in a Chrome / Edge app window, the phone in its 웹 tab)
or through the sign-in page with `?w=1`, which signs `web \n address \n time` and links back with `#g=..&ts=..&s=..`
(5 minutes, once). A first browser sign-in creates a Google-linked account with zero devices. A later device sign-in with the same address joins that account. Either becomes a web session token (`ws1.` + 64 hex, 30 days, Script Property `w:<sha256>`; expired
ones are removed when a new one starts) kept in the page's storage. The page calls `webApi(token, fn, args)` through
`google.script.run`: `status` (level, EXP, coins, stats, points, power, PvP, presence with its `seq`, the relay channel `relay`, devices with their menus),
`allocate` (stat, n), `shop`, `buy` (item, request id, price), `summon` (device; the page then sends the relay `summon`), `command` (device, item),
`setModules` (an object of `modules` keys: checked one by one, a hotkey must hold Ctrl, Alt or Win, only the given
keys are written, so a key no PC wrote yet stays each PC's own), `slots` (-> `{seq, value}`) and `setSlots` (a map of keys "1".."30" to "label | target", baseSeq; takes an optional third argument, the `meta` map, and writes `v: 3`; `{stored: false, seq, value}` when the document changed since baseSeq; refuses a document over 8,000 characters), `setPet` (an object of `roam`, `play`, `sound`, `hidefs`, `dodge`, `aware`, `night`, `hungry` 0/1, `accent` 0-5, `tsize` 0-2, `theme` (an owned one), `bubble` (the layout text): checked Since 2026-12-11 `setSlots` is a per-key diff against the view (it adds, edits and trashes links; it no longer refuses a long document or a key over the account's limit).
one by one, only the given keys are written into `pet`, the PCs' own keys stay; `size` is refused, each device keeps its
own), `aimons` (the account's Aimons), `select` (id),
`adminSet` (id, form) and `name` (id, name), `adminAdd` (line, form, name) for an admin, `setReports` (0/1) and `reportsAsked`,
`exportData`, `deleteAccount` (phrase), `adminOps` for an admin (section Operations), `logout`, `poll` (seq, ms) ->
`{seq, changed}` (the account's change number; held on the VM, section "The API on the VM"); the species-idea calls `setNick`, `ideaList`, `ideaCreate`, `ideaFinish`, `ideaReport`, `ideaDelete` and, for an admin,
`ideaAdmin` and `ideaReview` (section "Species ideas"). `status` also gives `slotsSeq`, `modules`, the
document with the defaults filled in, `petSettings` (`{roam, play, sound, accent, tsize, lang, hidefs, dodge, aware, night, hungry, theme, bubble}` of `pet` with the defaults), `themesOwned` (the theme ids the picker enables) and `aimon`, the active pet (with `hungry: 1` while 배고픔 is on and she has not eaten for 24 hours).
The page has six tabs: 내 아이몬 (`home`), 상점 (`shop`), PvP (`pvp`), 아이디어 (`ideas`; `server/social.html`, section "Species ideas"), 모듈 (`community`), 설정 (`settings`);
`server/notes.html` holds 메모, the 플러스 row of 설정 and the shop's odds table; `server/alarms.html` the 알람 page. 메모 (`#noteCard`), 바로가기 (`#scCard`) and 알람
(`#alarmCard`) are modules (since 2026-12-11): their pages are in the 모듈 tab (`#modSub`), opened by 열기 in their row and left with the 모듈 button, Esc,
Back (`history.pushState`) or the tab; `window.modClose()` leaves one and says whether one was open (for the app's Back). `#s=note`, `#s=shortcuts` (with `&e=<n>`: that
shortcut's dialog) and `#s=alarm` open one; while its module is off they open the list with its row lit. Test: `tools/modules_web_test.py` (Chromium, offline, the alarm page also against the server code through `tools/web_test_api.mjs`, after
`tools/build_web.py`; not in CI). A new icon must be in `icon_names` of the font link in `web.html` (a subset), or it shows as a broken letter.
`#p=<tab>` opens one, so `#c=<code>&p=shop` opens the shop (the PC's 아이몬 계정 -> 상점). The Android app shows this page as its only screen (docs/ANDROID.md) and adds 설정 -> 이 폰 through its AimonApp bridge.
The page shows what the device it runs on can use (Kim 2026-12-03: "on mobile, disable pc options on the aimon web and vice
versa"; `PHONE`: the app, else the browser's client hints, else its user agent): on a phone no PC menus (설정 → 내 기기), no
Vim module and no record hotkey or pointer setting, and 녹화 대상 without 앞에 있는 창; on a PC no phone menus. 내 아이몬 has
no 지금 있는 곳 card since 2026-12-03 (the summon widget shows where she is), and its pet pictures are cropped to the
drawing and centred in their squares (`fitPet`, a canvas; the selection ring is drawn above the picture). Levels: from level L to L+1 takes 30 x L exp; each
level gives 3 stat points (힘 str, 민첩 agi, 지능 int, 체력 vit); power = 10 x level + 3 str + 2 agi + 2 int + 3 vit.
PvP shows a rating (1000) and record; matches are the next step (docs/ROADMAP.md if present).

**Undo (2026-12-04).** A reversible change shows a toast for 6 s with 되돌리기 (`sayUndo`,
a polite live region; the button follows the tabs in the tab order and Ctrl+Z / Cmd+Z outside a text field presses it): a
바로가기 added, edited, deleted, pinned or moved (restored through `setSlots` with the `baseSeq` the page holds), a module or pet
switch, select or hotkey (`setModules` / `setPet` with the previous value), 자동 실행, and a device menu item that was checked
(the same command once more). A purchase, an account deletion and a battle keep their confirm step and have no undo.
Every new string of the page's features is in the `T` table at the top of its script. `scAdopt` and `scSend` set `sc.known`, so a saved list is
not reloaded in a loop until the next status.

### Relay (since 2026-12-03)

Kim 2026-12-03: "increase switching speed between devices (if it feels like immediate, the best)". Every Apps Script
call takes 1.2-1.7 s from Korea (half of it the 302 redirect to googleusercontent), and a summon chains about three of
them (the target's `summon`, the holder hearing it through `wait`, its 360 ms departure and `release`, the target hearing
that): 4-5 s. Apps Script cannot go faster, so the devices of one account also talk through a small relay on the web
page's VM, and act before Apps Script's answers arrive. **This server stays the authority** (who holds her, the lease,
`clear`); the relay only moves the moment a device acts, and a device without it works exactly as before.

- **Program:** `web/relay.py`, Python 3 standard library only (asyncio), `127.0.0.1:8787`, HTTP/1.1 with keep-alive.
  Caddy sends `/relay/*` of `https://aimon-132-145-120-208.sslip.io` to it (`web/Caddyfile`; no new public port). systemd
  unit `web/aimon-relay.service` (`User=ubuntu`, `Restart=always`, `MemoryMax=64M`), program at `/opt/aimon/relay.py`.
  It keeps nothing on disk and logs no channel.
- **Channel:** a random 64-hex secret per account, made on first use by `whoami` (`relay`) and by the web page's `status`
  (`relay`, and `presence.seq`), kept in the account record. The relay knows nothing of accounts: the string is the bearer
  secret, so only a signed-in device and a web session get it. Clients keep it (the phone in its account cache) and read it
  again from `whoami`.
- **Endpoints** (bodies are JSON sent as text/plain; answers `{ok: true, ...}` or `{ok: false, error: "kind: text"}`):
  - `POST /relay/send {ch, m}` -> `{ok, id, now}`: copies `m` with `id` (increasing: one counter, seeded from the clock, so
    an id stays valid when an idle channel is dropped or the relay restarts) and `at` (ms), keeps the last 32 messages per
    channel for 60 s, wakes every waiter.
  - `POST /relay/wait {ch, after, ms}` (`ms` <= 25000) -> `{ok, last, now, msgs}`: at once when messages with `id > after`
    exist, else when one arrives or at the timeout (`msgs` empty). `after: -1` only answers `last`.
  - `GET /relay/ping` -> `{ok: true}`.
  - Limits: body <= 4 KB, a message `m` <= 512 UTF-8 bytes of its compact JSON (the application types of section "Handoff" ride here too; anyone may name a channel: 2,000 x 32 kept stay near 33 MB under
    `MemoryMax=64M`), `ch` exactly 64 lower-case hex, <= 2,000 channels (idle ones are dropped; else 503), <= 20 waiters
    per channel, <= 30 sends per channel per 10 s (429); bad input is a 400 JSON error.
- **Messages** `m` (all carry `by` = the sender's device id or `web`, `k` = a random nonce, `seq` = the presence seq the
  sender knows):
  `{t: 'summon', to}` someone asked this server to bring her to device `to`; `{t: 'gone', to?, re?, parked?, state?}` device `by` has
  just finished hiding her (departed for `to`, answering the summon with nonce `re`, or parked; `state` = its own core state JSON
  object at that moment, only when the whole message stays within 512 bytes); `{t: 'cancel', to, re}` the
  summon failed at this server. The relay itself also sends `{t: 'update', os, v}` (no `by`, no `k`; "Instant updates" below).
- **Rules** (docs/tailmon-presence.md; `tailmon_presence.c`, `TailmonService.java`, `server/web.html`):
  - A target-initiated summon (PC tray / orb, phone widget / bubble / app) sends the relay `summon` and the server's `summon`
    in parallel; a refused or lost server call sends `cancel` (the holder's hold ends; nothing was shown ahead). The web page sends its relay
    `summon` only after the server answered yes (it is not the target and must not move her before the server agreed).
  - The device showing her, hearing a `summon` for another device (not older than its presence seq), walks off at once
    (360 ms), hides, says `gone {to, re, state}` and stays hidden for 15 s while its normal flow (long poll, `release`) follows the
    server. After 15 s, or on a `cancel`, she shows again only through its own renew that confirms its seq.
  - The target draws nothing on a `gone` (2026-12-13): it shows her only on the server's answer naming it the owner with
    `clear` and `ownAt` > 0, about 0.3 s after the tap (the holder's long poll brings the hand-over, it `release`s, the
    target's long poll brings `clear`). Treating `gone` as `clear` would leave `from` on the old holder in `handTo_`, so a
    summon back to it could skip waiting for the device still showing her.
  - Parking (sleep, lock, display off, screen off) sends `gone {parked: true}` after the park; a device in use takes her
    (`wake` claim) without waiting for its long poll. This ends a hold too: a PC hidden for a device's summon (15 s) takes
    her back at once when that same device parks (phone on, then off again within the hold), through the same `wake` claim.
  - A parked holder's Aimon is never drawn ahead of the claim (2026-12-12): the PC sends the `wake` and shows her on its
    answer (a refusal costs nothing on screen; since 2026-12-13 nobody's and lapsed leases are not shown ahead either, PC and phone). A `summon` that finds the PC
    hidden with its `wake` in flight sets the hold at once and says `gone {to, re}` (she is not on this screen), so the
    granted answer cannot draw her.
  - A claim sent from a document that may be stale is a `wake` (PC: nobody's, parked or lapsed holder, the `lease` and `first`
    triggers of 2026-12-12), never a last-caller-wins `lease` / `first`: it cannot take a lease the other device renewed
    meanwhile (the phone's `unlock` claim landed first). Unlock, resume and idle-input claims stay as they were.
  - Every message is accepted once (`by` + `k`), never older than 30 s by the relay's clock, never about an older presence
    than the device applied. A relay message never shows her without a `gone` from the device last known as her holder or a
    presence that said nobody holds her. No secret, no relay, an old build: everything works as before.
- **Clients:** the PC has a relay `wait` thread and a send thread beside the Apps Script `wait` (own kept-alive WinINet
  connections, reconnect after 1, 2, 4 ... 30 s, nothing on the keyboard hook); the phone has the same on
  `HttpURLConnection` (`Relay.java`) while the screen is on and as long as the long poll runs after it goes off.
- **VM setup:** `web/vm_setup.sh web/Caddyfile` installs the program, the unit and the Caddy route (the three files beside
  each other); `tools/deploy_web.sh` copies them on every web deploy, restarts the relay and reloads Caddy only when a file
  changed, and checks `https://.../relay/ping`. Deploy order: the VM first (relay, then the server), then the clients.
- **Tests:** `tools/relay_test.py` (the program over real keep-alive HTTP: send, wait, timeouts, wake-up, limits),
  `tools/relay_rules_test.mjs` (the client rules of two devices and the web page against the real `server/Code.js`, with
  random latencies, lost and late messages and failed calls: never on two screens), `tools/presence_test.mjs` (the channel),
  `tools/server_test.py` (`whoami` gives it).

### Instant updates and staged rollout (since 2026-12-04)

Until now the phone looked for a new build every 15 minutes (Wi-Fi) or 6 hours and the PC every hour. Two changes:

- **The relay watches the releases** (`web/relay.py`, a task inside the relay, so no new unit and `deploy_web.sh` installs it
  with the relay). Once a minute, for everyone and never per device, it reads
  `https://github.com/kiiwoom8/aimon-releases/releases/download/android-latest/version.json` and
  `.../releases/latest/download/Aimon.exe.sha256` (the mirror the devices read first) with `If-None-Match`, in a thread so the
  event loop never waits. The first look after a start only learns the builds; when one changes (the phone's `versionCode`,
  the PC's sha256) it puts `{"t": "update", "os": "android" | "pc", "v": <versionCode | first 16 hex of the sha>}` into every
  live channel (one with a waiter or a message still kept), outside the per-channel send limit, one id for all. A failing
  GitHub, a file that is not a release and a slow answer change nothing; no channel string is logged. The message is about
  60 bytes (the limit is 512). `AIMON_RELAY_WATCH` / `AIMON_RELAY_WATCH_S` replace the addresses and the pause in the tests.
- **Old builds ignore it**, checked in code: the PC's `relay_read` turns an unknown `t` into `rt` 0 and frees it, the phone's
  `relayMessage` returns on the empty `by`/`k`, and nothing else reads the message. A device that is not on its channel at
  that moment finds it among the 32 messages kept for 60 s, else checks at its own timer as before.
- **New devices act on it**: the phone (`TailmonService.relayPoll`) runs `Updater.hinted` on its worker thread (a check outside
  the 15-minute / 1-hour cadence), the PC (`tailmon_presence.c` -> `update_relay_hint`) starts the silent check now. Messages
  for the other OS and ones older than 30 s are ignored.
- **Staged rollout**: CI writes the publish time in ms, `published` in the phone's `version.json` (`android.yml`) and as a third
  word of the PC's `Aimon.exe.sha256` (`<sha256> <commit time> <published ms>`, `release.yml`; an old PC reads the first two).
  An unforced check installs a newer build only once it is an hour old (`Updater.HOLD_MS`, `update.c HOLD_MS`), unless the
  device has **먼저 받기** on or the user pressed 업데이트 확인. A build that waits shows "새 버전이 나왔어요. 한 시간쯤 뒤에
  스스로 설치해요" on the PC card (`held`), and the PC's timer looks again when the hour is over (the phone's next 15-minute check).
  A stamp without a publish time (an old release), a publish time more than 5 minutes ahead of the device's clock and an
  early device never wait.
- **먼저 받기** is the device's own option, default off: the PC's `[secretary] early_update` (tray item, command id 1090, the
  menu document `m-<device>` carries `early: {on, cmd}`), the phone's `update` preference `early` (`AimonApp.setEarly`,
  `state().early`); the web page's 설정 → 이 PC / 이 폰 cards show the switch. Early devices install about a minute after a
  publish (the relay's poll plus the download), the others about an hour after.
- **Tests:** `tools/relay_test.py` (a fake release host: baseline, `If-None-Match` 304, both OSes, every channel, one id,
  idle channels, no repeat, failing host, junk file, recovery, no secret in the log), `tools/relay_rules_test.mjs` (an `update`
  broadcast changes nothing in the presence rules). Not tested: the live GitHub (its `ETag` behaviour through the redirect to the
  asset host), real devices.

### Status page and alerts (since 2026-12-04)

Public launch (docs/LAUNCH.md 6). Two parts, neither holds account data.
- **Status page:** `web/static/status.html`, `https://aimon-132-145-120-208.sslip.io/status.html` (built by
  `tools/build_web.py`, which fills the API address; Caddy serves it and `/status.json` with `no-cache`). The visitor's
  browser checks the web host (it served the page), `/relay/ping`, the API (`POST {fn: 'hello'}`) and `/status.json`, once a
  minute, and shows up / down per piece, and the backup's age.
- **`/status.json`** is the public summary `web/aimon-ops.py` writes with every backup and health run
  (`public_status`): `{"checked": <unix s>, "backup": {"last": <unix s of the last good backup>, "ok": true|false}}`, no
  file names, counts, errors or account data. It lives in `/var/lib/aimon-public` (mode 755, the one folder the ops units
  may write besides their own), and the Caddyfile serves that folder for this one path; the private `/var/lib/aimon` stays
  700. Missing or unreadable = the backup row says "unknown" and nothing alerts. A backup older than 36 hours or
  `ok: false` is down.
- **Alerts:** `server-monitor/Code.js`, its own Apps Script project (so the API project keeps its scopes: `UrlFetchApp`,
  `MailApp` and `ScriptApp` are new OAuth scopes). A time trigger (`setupMonitor`, every 5 minutes) probes `?hello=1` of
  the API, the web page, `/relay/ping` and `/status.json`. A probe is down after two failed runs in a row and up after one
  good run; `MailApp` mails the admin only when the stable state differs from the last mailed one, at most one mail per 30
  minutes and 12 a day (a change that waits is mailed in the next allowed run, with the state of that time). The address is
  Script Property `ADMIN_EMAIL`, else the account that owns the script (the owner is the admin). `tools/monitor_test.mjs`
  checks the logic offline (`step_`; release.yml).
- **Setup (once, by the owner):** `cd server-monitor && npx @google/clasp@2.4.2 create --type standalone --title "Aimon monitor"`
  (writes `.clasp.json` with the script id; commit it like the other two projects'), `clasp push`, open the project in the Apps Script editor, run `testMail`, then
  `setupMonitor`, and approve the scopes. Nothing in `tools/deploy_server.sh` touches it. A change to the probes is a
  `clasp push` of that folder.
- The VM's own health check (`aimon-health.timer`, section "Operations") runs beside this: it logs on the VM and feeds
  the admin view and `/status.json`; the monitor is what mails, from outside the VM, so it still mails when the VM is down.

### Modules: 일정 알림 and 날씨 기분 (since 2026-12-04)

Kim 2026-12-04: two modules, off by default, switched on from the web page's 모듈 tab (`modules.calendar`, `modules.weather`).
Apps Script deliberately has no `UrlFetchApp` (a new OAuth scope would lock every user out until the owner authorises it),
so a small program on the web page's VM does the two outside calls, beside the relay.

- **Program:** `web/agenda.py`, Python 3 standard library only, `127.0.0.1:8788`; Caddy sends `/agenda/*` to it
  (`web/Caddyfile`); unit `web/aimon-agenda.service` (`StateDirectory=aimon-agenda`, `/var/lib/aimon-agenda/tokens.json`,
  mode 600), program at `/opt/aimon/agenda.py`. Bearer = the account's relay channel (the 64-hex secret of "Relay": only a
  signed-in device or web session has it); tokens are stored under its sha256, never the channel.
- **Endpoints** (JSON as text/plain, `{ok: true, ...}` or `{ok: false, error: "kind: text"}`; <= 40 calls a minute per channel):
  - `POST /agenda/state {ch}` -> `{configured, connected}`.
  - `POST /agenda/connect {ch}` -> `{url}`: Google's consent URL (authorization-code flow, `access_type=offline`,
    `prompt=consent`, `include_granted_scopes=true`, scope `calendar.readonly` only: incremental consent, asked only now). The
    web page opens it; Google sends the browser to `GET /agenda/callback`, which stores the refresh token and shows a short
    "연결했어요" page. `POST /agenda/disconnect {ch}` revokes and forgets it.
  - `POST /agenda/events {ch, ack?}` -> `{now, events: [{id, title, start, seen}]}`: the next 5 events (title, start in ms; all-day events
    and declined ones skipped), cached 2 minutes. `ack` = an event key `"<id>@<start>"`: the device that showed the card says
    so, and every device sees `seen: true` after (once per event across the PC and the phone).
  - `POST /agenda/weather {ch, city}` -> `{now, name, temp, kind, mood, text}`: Open-Meteo geocoding then current weather, cached an
    hour per city; `mood` is `rain` (rain, drizzle, snow showers, storm), `clear` (clear sky by day) or empty.
- **바로가기 추천** (`modules.shortcut_tips`, default 1, PC only; `aimon_notes.c`). Shortcuts are web addresses or Claude, so the PC counts only the foreground
  apps of a small table that have one (Slack, Discord, Spotify, Notion, Telegram, Teams, Outlook, Word, Excel, PowerPoint, VS Code, Figma, Zoom, WhatsApp, ChatGPT,
  Claude), once per Korea day, by exe file name, every 3 seconds the same app is in front, in `<settings>.apps` beside the settings file (never uploaded; nothing about any
  other app is kept). An app used on 5 of the last 7 days and not among the shortcuts gets one card at most a week: "<앱>을(를) 바로가기에 넣을까요?" with 넣기 (the first free slot
  through the settings file, which `zsync.c` puts into `slots` as the bubble's "add this page" does) and 괜찮아요 (never again for that app).
- **Account document `modules`** holds `note`, `shortcuts` and `alarm` (0/1, default 1: 메모, 바로가기, 알람) and `alarm_wake` (0/1,
  default 0, PC only) since 2026-12-11; `alarm_slide` (0/1, default 1: the ring is turned off by a slide) since 2026-12-12 (`MOD_KEYS` 26; a build with 25 keys still reads and writes the first 25). A switch only hides its module: `notes`, `slots` and `alarms` are never written for it.
- **Account document `modules`** gains `calendar` 0/1, `calendar_lead` 5/10/15/30, `weather` 0/1, `weather_line` 0/1 (default 1) and
  `weather_city` (text, 1-40 characters). Only the web page sets `weather_city` (and the city is typed there only: no automatic
  location); `put modules` from a device keeps the server's value of `weather_city`, and an old client that sends a
  smaller document never erases a new key (`modulesKeep_`). The PC merges the numbers three-way like the others and mirrors the city
  one way (the account wins); the phone reads them from the long poll.
- **Behaviour:** the device that shows her asks (the PC every 3 minutes, the phone the same; the weather every hour). Within
  `calendar_lead` minutes of a start (and up to a minute after) she shows a card beside her in the bubble's style: "10분 뒤" in the accent
  colour, the title, 닫기; the minutes count down in place. It never shows with the bubble open, goes on a tap, and a card is
  never shown twice for one event. The weather reweights her existing routines and pauses (`tailmon_core.c`
  `tm_core_set_weather`, shared by PC and phone; no new clips): rain more grooming, resting and napping, fewer walks and dashes;
  a clear day more walks and dashes; night is handled as before. `tools/species_sim.c --weather rain|clear` shows the
  difference. The bubble header's weather line is `<city> · <맑음 12°>`.
- **Privacy:** the city you type is sent to Open-Meteo (open-meteo.com) by the Aimon server to get its place and weather; your
  position is never read. With 일정 알림 on, the Aimon server keeps your Google refresh token (read-only calendar) and reads your next
  events' titles and start times to hand them to your own devices; titles are not stored, only cached for 2 minutes in memory.
  연결 해제 on the 모듈 tab (or revoking Aimon in your Google account) ends it.
  계정 삭제 on the web page calls `/agenda/disconnect` first (best effort, never blocks the deletion), which also revokes the token at
  Google; as a backstop `agenda.py` drops and revokes any token not used for 30 days (`used` times in `tokens.json.used`; checked at
  start and every hour).
- **Setup (Kim's steps; the program reads the file again on every call, no restart):**
  1. Open https://console.cloud.google.com/ with the Google account that owns Aimon, create (or pick) a project named Aimon (the
     Google sign-in client of 2026-12-05 lives in project `aimon-516716`, app 아이몬, External, In production: reuse it).
     As of 2026-12-13 this file was never made, so `/agenda/state` answers `configured: false` and 연결 fails.
  2. *APIs & Services -> Library*: enable **Google Calendar API**.
  3. *APIs & Services -> OAuth consent screen* (Google Auth Platform -> Branding / Audience): user type **External**, publishing status
     **Testing**, app name Aimon, support and developer e-mail = Kim's; add the scopes `.../auth/calendar.readonly` and `.../auth/calendar.events` (Data access; 메모's 달력 sync connects with `write: true`, which asks for `calendar.events`); under
     *Test users* add Kim's own Google address (and any tester, <= 100).
  4. *APIs & Services -> Credentials -> Create credentials -> OAuth client ID*: type **Web application**, name Aimon agenda,
     *Authorized redirect URIs* `https://aimon-132-145-120-208.sslip.io/agenda/callback` (exactly). Copy the client ID and secret.
  5. Save them on the PC as `%USERPROFILE%\.config\aimon\google-oauth.json` (never commit it):
     `{"client_id": "...apps.googleusercontent.com", "client_secret": "...", "redirect_uri": "https://aimon-132-145-120-208.sslip.io/agenda/callback"}`.
  6. Run `tools/deploy_web.sh`: it checks the file and installs it as `/etc/aimon/google-oauth.json` (mode 600, owner `ubuntu`, the
     way `backup-secret` goes). Then 모듈 -> 일정 알림 -> 연결 on the web page. Without the file the 연결 button says it is
     not set up yet and the weather works anyway. `web/vm_setup.sh` installs the program and unit on a new VM;
     `tools/deploy_web.sh` copies them on every web deploy and pings `/agenda/ping`.
- **Google verification:** `calendar.readonly` is a *sensitive* scope. While the OAuth consent screen is in Testing only listed test
  users (<= 100) can connect, and their grant expires after 7 days. **A public launch needs Google's OAuth verification for this
  scope** (brand, privacy policy and a demo video; Kim's step), and a domain of Aimon's own rather than the sslip.io host is
  likely required for it.
- **Tests:** `tools/agenda_test.py` (the program against a fake Google and Open-Meteo: connect, callback, events, ack, weather, limits),
  `tools/pet_settings_test.mjs` (module keys, validation, an old PC's put), `tools/species_sim.c --weather`.

### Handoff: clipboard, phone notifications, find my phone, phone battery, send screen (since 2026-12-04)

Kim 2026-12-04, ideas 5-10: everyday tools between the account's PC and phone, each a module of the `modules` document (all off by
default; the web page's 모듈 tab, the tray's 모듈 submenu, `[modules]`). Small payloads ride the relay, big ones the parcels (section
"Parcels"). Code: PC `aimon_handoff.c` (clip, link, notif, find, battery; pure helpers in `aimon_handoff.h`), `aimon_snap.c` (screen
send, the clipboard <-> PNG helpers); phone `Handoff.java`, `NotifyMirror.java` (notification listener), `NotifyActivity.java`,
`ClipActivity.java`.
- **Modules** (`MODULE_DEFAULTS_`): `clip` 0/1, `clip_hotkey` (default `none`; else Ctrl, Alt or Win inside), `clip_link` 0/1 (default 1),
  `notif` 0/1, `find` 0/1, `battery` 0/1, `snap` 0/1, `snap_hotkey` (default `Alt+Shift+S`). The PC merges them like the others
  (`zsync.c`, `MOD_KEYS` 20: a registry record of 12 or fewer numbers is still read); an old PC's whole-document `put` leaves them out
  and `modulesKeep_` keeps the stored ones.
- **Relay message types** (new `t` values of "Relay"; every message also carries `by`, the sending device, and `k`, its nonce; `to` is
  the receiving device, omitted for "every device"; an application type has no `seq`; all <= 512 bytes counted as UTF-8 of the compact
  JSON (`web/relay.py` counts bytes now, not `\u` escapes), the senders keep messages <= 508; a receiver ignores one older than 30 s,
  one not for it and one it has seen):

  | `t` | From -> to | Fields | Meaning |
  |---|---|---|---|
  | `clip` | PC <-> phone -> one device | `x` text, <= 400 bytes UTF-8 | into the receiver's clipboard; one http(s) address also opens (PC, `clip_link`) or gets an 열기 card (phone). Longer text, or an image: a parcel named `aimon-clip-<n>.txt` / `.png` to the other device; the receiver puts it into its clipboard and deletes the file |
  | `notif` | phone -> every device | `a` app label (<= 24 characters), `h` title (<= 60), `x` text (<= 160, cut to what the 512 bytes leave) | a card beside her on a PC, 8 s |
  | `find` | PC -> one phone | `on` 1 = ring up to 30 s, 0 = stop | the phone rings (alarm stream, full volume, vibration, notification) |
  | `finding` | phone -> the asker | `on` 1 it rings, 0 it ended by itself | the PC says nothing answered after 10 s without it |
  | `found` | phone -> the asker | | someone stopped the alarm on the phone: the PC's item is 폰 찾기 again |

  A relay message is never stored: it sits in the relay's memory for up to 60 s, unencrypted (the privacy pages say so). Nothing is sent
  on every copy: `clip` goes out only on a press (the 메모 panel's button, `clip_hotkey`, the phone's 메모 sheet tool, its share target; the bubble item `clip` went 2026-12-12 and `BUBBLE_RETIRED_` drops it from a stored layout).
- **Phone state for the PC:** `whoami`'s `devices[]` now carries `online` (called the server within 90 s: a phone with its screen off does
  not) and `bat` (`{p: percent, c: 1 while charging}` from the device's menu document `m-<device>`, else `null`). The phone writes
  `bat` into that document (`TailmonService.publishMenu`, `Handoff.battery`) on a change of 5 points or plugging, at most every 5
  minutes, also with the screen off; the PC asks `whoami` when its long poll sees an `m-android-*` document change and every 3 minutes
  while `find`, `battery` or `clip` is on. The PC's 폰 찾기 item shows while a phone is `online` or was seen within a day (a lost phone's
  screen is off; the `finding` answer tells whether it heard). The web page's device list shows `menu.bat` while `battery` is on.
- **Listening:** the PC's relay thread always runs; the phone's `Handoff` runs its own long poll (the presence one runs only while the
  screen is on) while `clip` or `find` is on and the pet service runs. Android may pause the network of a dark, idle phone (Doze): 폰
  찾기 is best effort there.
- **Cards:** one at a time beside her, after the schedule card, never with the bubble open; a card that waits 30 s, or she is away,
  becomes a tray balloon (PC) / a notification (phone). PC `handoff_on_timer` (the 3-second presence timer), phone the parcel cards'
  queue (`parcelCards`).
- **Notification access (Play policy):** `NotifyActivity` shows the disclosure (what is read, what is sent, where, what is never read)
  with 동의하고 계속 / 취소 before Android's notification access screen; the module's switch on the phone's web page opens it
  (`AimonApp.notifSetup`) and goes on once `state().notifReady` (consent and access). Only the apps chosen there are sent (none: nothing);
  ongoing, foreground-service, group-summary, progress, Aimon's own and `VISIBILITY_SECRET` notifications are never sent, and while the
  phone is locked a non-public one only as its public version, else not at all.
- **Tests:** `tools/pet_settings_test.mjs` (module defaults, hotkey checks, an old PC's put, `whoami` `online` / `bat`),
  `tools/relay_test.py` (UTF-8 byte size), `tools/handoff_test.c` (`mingw32-make handoff-test`: link detection, cutting at a character,
  the message size; runs in `release.yml`), `node tools/i18n_test.mjs`.

### Exp

`exp` (with `expMs`, the remainder, and `credAt`) lives in the presence document. The holder reports `shownMs`, how
long she was on its lit screen since its last report, with every `renew` and `send`; the server credits at most the
time that really passed since `credAt` and makes 1 exp of every 60,000 ms. Only the holder earns, so two devices never
count the same minute. PC: counted on the 3-second presence timer while this PC holds her, she is not walked off,
the display is on and the session is not locked (`input_screen_on`). Phone: counted every second while the screen
is on and she is on it. A failed renew used to lose that minute; since 2026-12-04 the device keeps it (below).

**Lit time while the server cannot be reached.** The server was already right: `credit_` takes `min(shownMs, now - credAt)` and
`expMs` gives 1 exp per 60,000 ms, so whatever a client reports, the exp never grows faster than the clock (tests: `tools/notes_test.mjs`
"오프라인 경험치": 24 hours claimed after 2 hours credits 120 exp; 40 renews 7 s apart claiming an hour each stay at the clock's rate; 50 s kept
and 90 s sent over 90 s of real time credit 1 exp and keep 30 s). The devices did lose the time of a failed renew, `park` or `send`
(and a restart lost the rest), so now: the PC (`tailmon_presence.c` `shown_keep`) gives a failed command's `shown` back to its
counter, keeps at most 24 hours of it, and writes the unsent part to `<settings>.shown` (device id, milliseconds, time) when it quits
or a command fails; the next start reads it once if it is for this device and under 24 hours old. The phone (`TailmonService`
`keepShown`, `loadShown`) does the same in its per-device cache (`shownMs`, `shownAt`). The time goes out with the next renew of the
device that holds her again. The two devices are never offline-"on screen": she hides within a minute of losing the server (fail
closed, section "Presence"), so what is kept is the lit time of the last, unconfirmed minute or two, plus what a quit left.

## Shop

Kim 2026-12-01: "i will sell in app item for maintaining evo3- on the screen but right now i'm not considering. i
also want to implement in app shop". The base: a soft currency (코인) only the server writes, a price list, purchases
decided on the server, the shop on the web page (both apps open it there), and a switched-off path for paid coins.

- **Documents** (per account, written only by the server, all of one change in one `setProperties` call with one
  new change number, so `wait` delivers them together):
  - `wallet` `{coins, paid, n, expPaid, earned, spent, granted, bought, pvpDay, pvpN, reqs}`: `coins` the balance,
    `paid` the part of it bought with money (0 while paid coins are off), `n` the last ledger number, `expPaid` the
    exp already turned into coins, `reqs` the last 20 purchases as `[request id, item, ledger n]`.
  - `ledger` `{entries: [{n, at, kind, delta, bal, item?, note?, req?, paid?, krw?}]}`: one entry per change of the
    balance, numbered 1, 2, 3 ... per account, never edited; the last 30 are kept (Script Properties hold 9 KB a
    value), so a missing older number is a trimmed one. Kinds: `play` (coins from exp), `buy`, `grant`, later `pvp`
    and `paid`.
  - `inventory` `{items: {}}`: kept items (`food`: a count; `theme-<id>`: 1 for a bought bubble theme; the battle-form item will live here with its end time).
  - `catalog` (`get catalog`): the price list, the same for every account, defined in `server/Code.js` (`CATALOG_`)
    so a price change is a reviewed commit deployed with the server.
- **Earning**: 1 coin per 10 exp (`COIN_EXP`): 6 coins an hour on a lit screen, at most 144 a day, since exp is
  already capped by the clock (section Exp). Exp turns into coins when the account's shop is read or something is
  bought (one `play` entry per visit, not one a minute); `whoami` and the web page's `status` show the balance with
  what is not converted yet. A new wallet starts at exp 0, so exp earned before the shop counts. PvP will add 5 coins
  a win and 1 a loss for the first 10 matches a day, Korea time (`pvpCoins_`, for the match function).
- **Bubble themes** (kind `theme`, 2026-12-04, colours only, no art): `theme-night` 밤하늘 and `theme-sakura` 벚꽃 40 coins, `theme-mint` 민트 and `theme-mono` 모노 30 coins, bought once (`THEMES_`, `themeOwned_`; 기본 is free). The chosen theme is the `pet` setting `theme`; the PC (`secretary.c` `bubble_themes`), the phone (`PetBubble.THEMES`) and the web page (`THEME_ACC`) each hold the palettes. 배고픔: `petView_` adds `fedAt` and `hungry` (`hungryNow_`: 24 hours since `fedAt`, since `born` before the first meal, never an egg); it changes nothing else.
- **Items**: `respec` 능력치 초기화, 30 coins (5 hours on screen): every allocated stat point comes back; refused
  while none is allocated. `egg-dambi` 담비 알 and `egg-nyamo` 냐모 알, 60 coins each (kind `egg`; `egg-porong` 포롱 알 and
  `egg-cogi` 코기 알 are listed `on: false` until their partners' packs ship): a new Aimon of that line
  that hatches after 30 lit minutes and grows to its partner at level 5 (section Aimons); refused at 8 Aimons
  ("아이몬은 최대 8마리까지 키울 수 있어요"); `opts.name` (optional) names the new pet, an invalid one refuses the
  purchase before any charge. `rename` 이름 변경권, 20 coins (`opts` = `{pet, name}`): renames one owned pet and marks it
  named; refused for an unknown pet, an invalid name or the name it already shows ("지금 이름과 같아요"); the shop
  listing only needs one pet. Catalog ver 3. `battle-form` 배틀 모습 유지 (a battle form on the screen for 24 hours):
  listed with `on: false` and no price; `buy` refuses it ("배틀이 열리면 판매해요").
- **Buying** (`buy` item, request id, price, opts): under the script lock the server looks for the request id among the
  wallet's last 20 (found: it answers `repeat: true` with the original ledger number and charges nothing, for a double
  click or a retry after a lost answer), refuses a price that is not the current one, checks the item (on sale, its
  own check, enough coins), converts the pending exp, charges (free coins first, so paid ones stay refundable),
  applies the effect and writes it all at once. A refused purchase writes nothing. The web page makes the request id
  (`w` + 24 hex) when the user confirms and keeps it until the server answers, so a retry after a lost connection is
  the same purchase.
- **Grant** (support, compensation, tests): `grant(email, coins, exp, note, ts, sig)`, `sig` = HMAC-SHA256 of the
  lines `grant`, address, coins, exp, note, ts under the sign-in secret (`~/.config/aimon/login-secret`): coins
  -100,000..100,000 (never below a 0 balance), exp 0..100,000, ts within 5 minutes, each signature once. Ledger kind
  `grant`.
- **Paid coins: off** (`PAID_ON` false; `paidCredit_` refuses). When they open, only the web page sells them, through
  the provider's own checkout (no card data passes through Aimon or the apps): the server makes the order id, the
  provider returns a payment key, the server confirms it with the provider's API and the provider secret (a Script
  Property, never in git; e.g. Toss Payments `POST /v1/payments/confirm` with paymentKey, orderId and amount, Basic
  auth with the secret key, within 10 minutes of the payment), compares the amount with the pack price
  (`PAID_PACKS_`), and `paidCredit_` books it once per order (Script Property `pay:<sha256(provider, order)>`), ledger
  kind `paid`, into `wallet.paid`. That confirmation needs `UrlFetchApp`, which adds the `script.external_request`
  OAuth scope: the owner authorises it once in the Apps Script editor before that deployment, or every call fails.
  The store also has to leave Script Properties first: payment records are kept 5 years (전자상거래법 시행령
  제6조), and deleting an account (`forget` of its last device) must not delete paid records or an unused paid
  balance. Legal steps: docs/SPECIES.md 9.

- **확률형 아이템 (odds).** Korean law (게임산업진흥에 관한 법률 제33조 제2항, 시행령 제19조의2, in force 2024-03-22) requires showing the
  probability of every outcome of a paid item whose kind or effect is decided by chance. No item is random today (an egg's line is
  fixed). A catalog item may carry `odds: [{label, pct}]` (the labels have `shop.<id>.odds.<n>` rows; `catalogLocal_` translates them)
  and the web page shows them as a table under the item (`oddsHtml`, server/notes.html). `tools/notes_test.mjs` fails when an item
  marked `random: true`, or whose `check` / `apply` calls `random_`, `Math.random` or `getRandomValues`, has no odds, odds that do not add
  up to 100, or a row without a label or a probability. The rule stays when payments open: a random item is never sold without its table.

## Operations (since 2026-12-04)

Kim 2026-12-04: "implement all" for the operations ideas: backups and health on the Oracle VM, opt-in reports, the
account's own data export and deletion, a privacy page. Everything stays on Aimon's own server and the VM: no third-party
monitoring, alerting, analytics or crash service, and no alert channel (an external one needs Kim; the status is a file
and the admin view). Code: `server/Ops.js` (the server), `web/aimon-ops.py` (the VM), `aimon_report.c` (PC),
`Reports.java` (phone).

### Backups, restore and health (the VM)

- **Secret.** `BACKUP_SECRET` in `server/secret.js` (never in git): 64 hex from `~/.config/aimon/backup-secret`, which
  `tools/deploy_server.sh` makes once and `tools/deploy_web.sh` installs on the VM as `/etc/aimon/backup-secret` (mode 600,
  owner `ubuntu`). It is not the sign-in secret: the VM can read and restore documents, not grant coins or sign anyone in.
  `CONTACT_EMAIL` (the first address of `~/.config/aimon/admins`) goes into `secret.js` the same way, for the admin view.
- **Signed calls** (public, HMAC-SHA256 over lines, `ts` within 5 minutes, each signature once): `backupDump(ts, sig)`
  with `sig` of `backup\n<ts>` -> `{v, at, count, accounts, props}` (every property of `a:` accounts, `o:` documents
  including `wallet`, `ledger`, `aimons`, `g:` address index, `d:` device-key hashes, `q:`, `pc:`, `pay:`, `cm:`; not web
  sessions `w:` and not reports `r:`); `backupRestore(ts, account, propsJson, sig)` with `sig` of `restore\n<ts>\n<account>\n
  <sha256(propsJson)>` writes only that account's own keys (the server re-checks every key: `a:`, `q:`, `pc:`, `o:<id>:*`,
  `g:` pointing at it, `d:` of its devices), under the script lock, and bumps its change number so devices hear it;
  `opsStatus(ts, text, sig)` with `sig` of `status\n<ts>\n<sha256(text)>` stores the VM's status text (<= 6,000
  characters, JSON) in the property `ops:status`.
- **Program** `web/aimon-ops.py` (Python standard library, `/opt/aimon/aimon-ops.py`), run by systemd timers installed by
  `web/vm_setup.sh` and `tools/deploy_web.sh`: `aimon-backup.timer` daily at 19:10 UTC (04:10 Korea, `Persistent`) runs
  `backup` (3 tries; `/var/backups/aimon/daily/aimon-YYYY-MM-DD.json.gz`, mode 600, plus the week's first as
  `weekly/aimon-YYYY-Www.json.gz`; rotation keeps 14 daily and 8 weekly); `aimon-health.timer` every 5 minutes runs
  `health` (API `hello`, the web page and `privacy.html`, the relay ping; 3 tries 5 s apart each; a failure is logged to
  `/var/lib/aimon/ops.log` with its count of consecutive failures, a recovery is logged too).
- **Status.** Both write `/var/lib/aimon/status.json` (`checks`, `backup`, `backups`, `disk`, `at`; its public summary goes
  to `/var/lib/aimon-public/status.json`, section "Status page and alerts") and push it to the
  server with `opsStatus`; the web page's admin view (설정 -> 운영, shown only for an admin) reads it with `adminOps`.
  A failing API cannot receive the push, so the file stays the truth on the VM: `python3 /opt/aimon/aimon-ops.py status`.
- **Restore.** `aimon-ops.py restore --list`; `restore FILE` is a dry run (what the file holds per account: address,
  devices, documents, coins, ledger entries, and how the live server differs); `restore FILE --account ID` (still a dry
  run) and `--apply` write that account (`--all` for every account in the file). `--apply` first saves the live state as
  `pre-restore/pre-restore-*.json.gz`. It overwrites the documents the backup has and leaves the others.
- **Not covered.** The backups sit on the same VM as the web page: a lost instance loses them (copy `/var/backups/aimon` off the
  VM by hand when it matters). Backups of a deleted account stay until they rotate out (at most 8 weeks): the privacy page says so.

### Opt-in reports

- **Setting.** The document `reports` `{on: 0|1, asked: 0|1}`: written only by the server for the web page's `setReports(on)`
  (which also marks it asked) and `reportsAsked` (the page's one-time question closed without a yes: stays off); `put` of it
  from a device is refused. It is a document of its own, not a key of `pet`, because the PC writes the whole `pet` document
  and would erase an unknown key. Devices read it with `get reports` (`status` of the web page carries `reports`).
  Default off. The web page asks once in a dialog with a plain explanation (설정 -> 진단 보고서 changes it any time).
- **Report.** `report(kind, build, text)` from a device (authed): refused unless `on` is 1; `kind` is `crash`, `perf` or `start` (a session count, below);
  `text` <= 900 characters; stored in the property `r:<account>:<device>` as `{device, kind, name, items: [{at, t, build,
  text}]}`, at most 4,200 characters per device (oldest items go first), at most 150 devices hold reports, 12 reports per
  device per hour, items older than 30 days dropped (on every write, and by an hourly purge). `forget` of a device and
  the account's deletion remove them.
- **What is sent.** PC (`aimon_report.c`): the exception code and place of a crash the run record found at the next start
  (`crash=exception C0000005 at Aimon.exe+0x1234`), kept in `<settings>.report` until the account says yes (dropped unsent when
  it says off), and every 6 hours a frame-time summary from the pet's frame callback (`frames`, `p50`, `p95`, `p99`,
  `over25ms`, `over50ms`, `max`, `gaps`; intervals of 250 ms or more are rests, not slow frames; at least 3,000 frames).
  Phone (`Reports.java`): an uncaught exception's class and the top 6 stack frames (never its message), queued in the app's
  preferences, and the Choreographer's frame intervals the same way. Since 2026-12-04 each program start also sends one
  `start` report (kind `start`, no text; the PC's build is named `1.1.0+<commit time>`, the phone's `1.N`): the server only
  counts it, per build, in the device's record `b` = `{build: [sessions, crashes, last time]}` (newest 12 builds, 30 days;
  a `crash` adds to the crashes of the build that sends it, normally the one that crashed). The worker looks at `get reports` 90 s after start and
  every 6 hours; off or unknown sends nothing. No names, addresses, paths, screens or typed text.
- **Admin view.** `adminOps` (admin only) gives `{ops, reports, builds, accounts, properties, contact, now}`; reports show the
  device name and kind and a six-character account prefix, not an address. `builds` = `{pc: [...], android: [...]}`, computed
  by `reportBuildStats_`: the last 10 builds per platform (ordered by the number the name ends in) with `devices` reporting,
  `sessions`, `crashes` and `free` (crash-free sessions in %, null while a build has no sessions: builds from before the start
  reports only send crashes). The web page's 운영 card shows them as a table per platform; an account or device never appears.
  Only devices with 진단 보고서 on count, so the numbers describe those devices, not every user.

### Export and deletion

- `exportData` (web session) -> everything the server keeps for the account as one object: `account` (id, address,
  created), `devices` (id, kind, name, created, seen), every document under `documents` (`{seq, value, at, by}`: presence,
  slots, pet, modules, stats, wallet, ledger, inventory, aimons, reports, device menus...), `reports`, `webSessions` (a count).
  Device keys and the relay channel are credentials and are left out. The page downloads it as `aimon-my-data-<date>.json`.
- `deleteAccount(phrase)` (web session): the typed phrase must be `계정 삭제`. Under the script lock it removes `a:`, `q:`, `pc:`,
  every `o:<id>:*` document (including the owned Aimons, wallet and ledger), the reports, every device-key record `d:`, every
  web session of the account and the address index `g:`. Every device's next call answers `auth:` (the PC drops its identity
  and asks to sign in again, the phone clears its key and email: both existed for a `forget` of the last device), and the
  long polls end. Left on purpose: `pay:` payment records (retention, "Paid coins"; none exist while paid coins are off)
  and published community modules (public content, shown by a hash of the address, not the address).
- The page's 설정 -> 계정 has 내 데이터 받기 and 계정 삭제 (a dialog that enables 삭제 only after the phrase is typed).

### Privacy page

`web/privacy.html` (Korean, plain) is built by `tools/build_web.py` into `privacy.html` beside the page
(`https://aimon-132-145-120-208.sslip.io/privacy.html`, served by the same Caddy; linked from the sign-in screens of the page and of
the Google sign-in app, from the one-time reports question and from 설정 -> 계정). Its contact is the admin config's address
(`AIMON_CONTACT` or the first line of `~/.config/aimon/admins`, filled in at build time, never in git); without one it says the
address is not set. It lists what is stored (address, devices, pets, coins, settings, sessions, optional reports), why, where,
how long, export and deletion.

### Tests

`tools/ops_test.mjs` (the server code in memory: signed dump, replay and forgery refused, restore of one account only,
reports off / on / cap / limit / expiry, admin-only view, export without credentials, deletion and the other accounts kept),
`tools/ops_vm_test.py` (the VM program against a fake server that checks the signatures: backup, rotation 14 / 8, a failing
API, health outage and recovery, restore dry run and apply with the pre-restore backup), and the live checks at the end of
`tools/server_test.py` (reports, export, deletion with a throwaway account, a forged backup refused, a signed dump when
`backup-secret` is on the PC). `deploy_server.sh` runs the first two.

## 바로가기 (shortcuts; since 2026-12-11, `server/Links.js`, tests `tools/links_test.mjs`)

Order of the owner (2026-12-11): a mobile app or a PC program as a shortcut, each with its icon, a PC-only item invisible on the phone and the other way round,
no limit of 30 items or 8,000 characters, tools for large lists, search, and "add this page" on the phone. Design: team board `cmxix7sf0`, PLAN.md.

**Documents** (all server-only: `SERVER_DOCS_`; a client reads them only through the calls below, and `wait` sends only their `{seq}`, `WAIT_SEQ_ONLY_`):
`links:0` .. `links:f` (`{items}`: the shortcut lives in the bucket of the first hex digit of its id), `linkmeta` (`{folders, reqs, slotmap, sizes, mig}`; every
change writes it, so its seq is the list's change number, `status.linksSeq`), `linkuse` (`{id: [uses, last, rev]}`; a click does not bump the account), and
`licon:<id>` (`{png}`, a 64 px PNG as base64, at most 12,288 characters, 400 icons per account; never in `wait`, fetched by `linkIcons`).
Item `{id: 'l' + 8 hex, label <= 200, kind: web | app | pc, target <= 4096, fold, ord, pin, icon, rev, del, at, by}`: `ord` is a number and a move puts a note
between its neighbours (a folder is renumbered when the gap is under 1e-6); `rev` is the change number that last wrote the item; `del` the time it went to the trash
(30 days, then it is gone with its icon and use count; its tombstone is how the other devices hear of it); `icon` the rev of its icon (0 = none); `by` the device
that added it. Folders `{id: 'f' + 6 hex, name <= 60, p}` up to 300, nested, a loop is refused; deleting one gives its items and folders to its parent.

**Limits.** No limit on the count. A bucket document is at most 1,000,000 bytes (the store allows 1 MiB, `web/api/store.mjs` `LINKS_VALUE_MAX`) and the 16 buckets +
`linkuse` + `linkmeta` together at most 8,000,000 bytes; both are checked before anything is written (`busy: links.bytes`), and a change writes its buckets,
`linkuse`, `linkmeta`, icons, the derived `slots` and the change number `q:` in ONE `setProperties` call, so a refused import leaves nothing behind (not even a new change
number). `linkmeta.sizes` keeps each bucket's size, so the check does not read the other buckets. 연우's fixture (5,000 rows with 920-character addresses, 5.3 MB) fits.

**Visibility and safety.** `web` (an http(s) address or `claude`) is on every device; `app` (an Android package name) only on the phone, which alone may add it;
`pc` (a local path or `shell:AppsFolder\...`, no arguments, no UNC) only on a PC, which alone may add it. The web page adds `web` only. Every other device
never receives the other kinds as something to run. A PC that did not add a program (`by`) asks once, showing the path, before it runs it (client side).

**Calls** (every change carries a request id `req`, 8-64 of `A-Za-z0-9_-`: a repeat is answered with `{repeat: true, items: []}` and never done twice; every one is rate limited, `links`
120 a minute): `links {since, trash, after, limit}` (with since 0 every live item, else what changed after it, a deleted item as its tombstone; `trash: 1` the
trashed ones; items in id order, at most `limit` (1,500, up to 3,000) after the id `after`, `next` = the id to ask after, '' on the last page; answers
`{seq, now, full, trash, items, folders, uses, total, next, slots}`, `slots` = the slot number -> link id of the view for old builds; a page is also at most 600 KB (a PC's WinINet reads 1 MiB), so long addresses make more pages; a page whose seq differs from the first page's means start again), `linkAdd {req, items: [{label, kind, target, fold, pin, icon?}]}` (up to
500; the same kind + target in the same folder is not added twice), `linkSet {req, id (one or a list), patch: {label, target, fold, pin, del: 0}}`, `linkDel {req, ids, purge}`
(to the trash; `purge` on a live link trashes it first, on a trashed one removes it and its icon), `linkMove {req, ids, fold, after, before}` (`before` = the id it lands in front of, wins over `after`; `after` = '' first, null / missing last; `before` in front of itself does nothing, an unknown one is `not_found`), `linkFolder {req, op: add | rename | move | del, ...}`, `linkIcon {req, id, png}`,
`linkIcons {ids}` (up to 60 -> `{icons: {id: png}}`), `linkUsed {id}` (no request id, no bump). The web page's functions of the same names take the session token.

**One order (2026-12-12; Kim: "shortcut sequence not applied").** The canonical order of the live shortcuts is the same on the server (`linksOrder_`), the web page
(`scCanon`), the phone and the PC: pinned first, then the folder's rank (root 0, then the folders in pre-order of `folders`, siblings in the array order, never by name),
then `ord` (a number), then the id (ASCII). What a device shows is that list filtered to its kinds (web + `app` on the phone, web + `pc` on a PC and the page); a row's number
is its place in what the device shows, counted again at every draw (the page: `scNumbers`), never stored. A move stays inside its (pin, folder) group: `linkMove {ids: [id], fold,
before: <the row it lands in front of>}` or `{ids, fold, after: <last row of the group>}`; the page's drag and Alt / arrow keys limit the grip to the group and send it, and
shows the new `ord` (between the two neighbours in the folder's ord order, as the server does) before the answer.

**Old builds.** The first call of an account builds its links from `slots` (1-60, pins, uses) once. Then `slots` is the derived view: the first 30 web links that fit
in 8,600 characters and 8,900 bytes of the stored text (a Korean character is 3 bytes; the link that does not fit stays out of the view) (2026-12-12: no slot is kept for a link: slot k = the k-th of them in the canonical order below, `linkmeta.slotmap` is built again at every change, so a delete, a pin or a move renumbers and there is no gap), written with every change. A `put` / `setSlots` from a build from before is a
per-key diff against that view (a write with the base number it read; one without it never saw the document, so what it does not name stays and only an empty value deletes): a key it removed goes to the trash, a changed line edits its link, a new line adds a web link (after the last one: a slot is a place in the list, not a name). A write without the base number (blind) may carry slot numbers from before a renumbering: a line of it that is a live link's `label | target` already is that link and rewrites nothing. The links and `slots` are written in the one batch under one change number. Nothing a user keeps is lost by an old build; `app`
and `pc` items are not in the view.

**Replies.** A change answers with the items it wrote (`items`); when that is over 600 KB (a whole folder renumbered) it answers `more: true` with none, and the client reads `links {since}` in pages.

**Notes.** `wait` and `status` carry `linksSeq` only; a client keeps its own copy and asks `links {since: its seq}`. `wait` reads a document's seq from the start of
its text (`{"seq":N,`) and parses only what moved.

## 메모 and 아이몬 플러스 (since 2026-12-04)

### 메모 (notes and to-dos)

Server document `notes` `{items: [{id, text, due, done, seen, at, ord, k}], reqs}` (server only: `put` refuses it; `get`, `wait` and the web page read it).
Two lists, `k`: 0 **할 일** (a to-do: `text` 1-10,000 characters, 200 until 2026-12-08; `due` a time in ms or 0, ticked off: `done` the time or 0) and 1 **메모장**
(a note kept long: 1-10,000 characters, never a time, never ticked; a `due` or a `done` for it is ignored). `seen` is the time a device
showed a to-do's card or 0. `ord` is the note's place in its list, 1..n among the open notes (the user's order; a note from before the
order existed sorts after them by time, then as it came). At most 50 notes in each list (done to-dos count), and the stored JSON at
most 200,000 bytes (the VM's store allows this one document 256 KB, `web/api/store.mjs` `NOTES_VALUE_MAX`; every other value keeps the
9 KB of a Script Property, and a notes document over 9 KB cannot go back to Apps Script). A done to-do goes three days after it was
ticked. Code: `server/Notes.js`.
- **Changes** go through `noteAdd(req, text, due, id?, k?)`, `noteSet(req, id, {text?, due?, done?, seen?, after?, k?})` and `noteDel(req, id)`
  (device API, and the web calls of the same names with the session): `req` is a request id of 8-64 of `A-Z a-z 0-9 _ -`, kept (the last
  20) in the document, so a repeat answers `repeat: true` and changes nothing (a retry after a lost answer). `id` is a new note's own
  id (`n` + 8 hex) chosen by the device, so a note written offline can be changed before it reaches the server; an add whose id is
  there already answers as a repeat, a taken or malformed one gets a new id (the answer's `id` names it). A new note goes last in its
  list. `noteDel` takes one id or a list of them (one change and one rate count, ids not there skipped; none there: not found), so the
  web page clears the done to-dos in one request. `after` moves the note right after that open note of its list (`''`: to the top; a note not there: no move); `k` moves it to
  the other list, last there (to 메모장: its time and tick go; both lists take 10,000 characters, so a note always fits; the per-note cap is far past any note: the document's 200,000 bytes are the real bound, refused as `busy:` with `notes.bytes`). The text is checked against the
  list it ends in; rate limit `note`. Merged per item: a call names one item, so a tick on the phone never undoes an edit on the PC. A
  new `due` clears `seen`. Every answer is the whole view `{now, seq, max, text, memoText, items}` (`text` and `memoText` the two lists' limits) (the open to-dos in the user's order, the
  open 메모장 notes in theirs, then the done to-dos, the latest first); `status` carries `notesSeq`.
- **The card.** The device that shows her reads the notes (the PC once a minute and when `wait` hears the document change, the phone every 5
  minutes and from `wait`) and, when a note's time has come (the server's clock, not the device's; not more than 12 hours late), not done and not
  `seen`, shows a card beside her in the 일정 알림 card's place (PC `aimon_notes.c` with `secretary.c`'s card kinds NOTE; phone `TailmonService`
  `notesCards` with `PetBubble.showFile`; to-dos only): the note's text, its time, 완료 (`done`) and 닫기. It tells the server `seen` at once, so the other device and the page
  do not show it again. The bubble's 메모 item opens the notes panel (PC: `aimon_notes.c`'s window; phone: the notes sheet `NoteActivity` / `NoteSheet`); both show the two lists as tabs (할 일 / 메모장), add, tick, edit, delete, move a note to the other list and reorder by drag, through a queue kept on the device (PC `<settings>.notes`, phone `NoteOutbox`): a change made offline shows at once and goes out, in order and with the same request id, when the server can be reached (given up after 30 days, or when the server refuses it: its message is shown).
- **The web page** (모듈 → 메모, `server/notes.html`): a 메모 card with the 할 일 / 메모장 tabs to add (a to-do with an optional time), tick, edit, set a time, move a note to the other list or to the top, reorder by its handle (Alt+Up / Alt+Down on it) and delete; an open to-do whose time passed is marked.
  Built for full lists (50 + 50): the tabs count the open to-dos and the 메모장 notes; a search box shows from 8 notes (`NT_FIND`; every word, both lists, the
  tabs then count matches, matches marked, no handles); a list shows 8 open notes (`NT_FOLD`, never folding away only one or two) and `n개 더 보기` /
  `접기` (kept per list in `localStorage.aimonNoteMore`; a hidden late to-do is named on the button; a note just added shows and glows anyway);
  done to-dos fold under `완료 n개` (`aimonNoteDone`) with `모두 지우기` (one `noteDel` with the list); a 메모장 note shows 4 lines until `전체 보기`
  (measured); each row has one 고치기 button whose panel, under the row at its full width, holds the text, a to-do's time, 저장 / 취소 (Enter, Ctrl+Enter
  in a 메모장 note, Esc), 맨 위로, the other list and 삭제; the head's `지난 일 n개` opens the 할 일 list at the first late to-do; from 10 short of the
  limit the composer says `n/50개 썼어요.`, and a full list disables it with what to do. A ticked to-do stays in its place for 0.9 s. Tick, delete,
  맨 위로 and a move to the other list show 되돌리기 (6 s, Ctrl+Z); a delete is sent when that time is over, at once when another delete comes, or
  when the page is hidden, so an undone delete never reached the server.
- Tests: `tools/notes_test.mjs` (the server); `tools/notes_web_test.py` (the page's composer in Chromium, offline, after
  `tools/build_web.py`: sending, Ctrl+Enter, the mic; not in CI, which has no browser: run it after a composer change).

**Keep's features (2026-12-12, `feat: 2`).** Part A of the Keep project; the view says `feat: 2` and `arc` (the archived count). A client shows
the features below only when the view has `feat >= 2`, because the server goes live days after the apps.
- `pin` (0|1) and `c` (0..11) are on every item of the view, stored only when not 0. `noteAdd(req, text, due, id?, k?, pin?, c?)` and
  `noteSet(..., {pin?, c?})` take them (a `c` outside 0..11 is `invalid_argument`). The open notes of a list sort pinned first, then by
  `ord`; a pin change renumbers the list, so an old client that knows only `ord` shows the same order: **pin** puts the note last among the pinned, **unpin** puts it FIRST among the unpinned (like Keep; a pin pressed by mistake and taken back keeps the place near the top). A drag (`after`) never changes `pin`: the
  list is renumbered by the same sort, so a note dragged out of its group falls back into it.
- Colours are Keep's twelve, the client draws them: 0 none; 1 coral `#faafa8`/`#77172e`; 2 peach `#f39f76`/`#692b17`; 3 sand `#fff8b8`/`#7c4a03`; 4 mint `#e2f6d3`/`#264d3b`;
  5 sage `#b4ddd3`/`#0c625d`; 6 fog `#d4e4ed`/`#256377`; 7 storm `#aeccdc`/`#284255`; 8 dusk `#d3bfdb`/`#472e5b`; 9 blossom `#f6e2dd`/`#6c394f`; 10 clay `#e9e3d4`/`#4b443a`;
  11 chalk `#efeff1`/`#232427` (light / dark).
- The archive is its own document `notesarc` `{items: [{id, text, k, c, at, arc}]}`, the latest archived first (`arc` is when), at most 300 notes
  and 240,000 bytes (`web/api/store.mjs` `valueMax`; server only: `put` refuses it, `wait` reports it by seq only). `notes` keeps its count (`arc`), so a view never
  reads the archive. `noteSet(req, id, {arc: 1})` moves a note there (its pin, time and tick are dropped); `{arc: 0}` on an archived id brings it back, last in its
  list (the usual `busy:` full when the list holds 50; a note that is not archived: `invalid_argument`); any other change to an archived note is not found. A
  full archive refuses one more with `busy:` `notes.arcfull` / `notes.arcbytes`. `noteDel` takes ids of both documents. `noteArc()` (no argument; the web
  call takes only the session) answers `{now, seq, max: 300, items}`; a client asks again when `notes` `seq` moves and `arc` is not 0.
- `noteImport(req, list)` copies notes made elsewhere (the web page's "Keep에서 가져오기"): a list of at most 100 of `{id, text, k, pin, c, arc, at}`. The `id` is
  `n` + 8 hex made by the client from a hash of the note, so a second import adds nothing (an id known to either document is skipped, as is one with no text or a bad id; control
  characters are taken out and a text over 10,000 characters cut). An item with `arc: 1`, or one that finds its list full (50), or the room of the open notes (200,000 bytes, less 2,000: the request id is counted after the size, so a lot never lands on the limit and loses itself; the archive likewise 240,000 - 2,000) used up,
  goes to the archive; `at` is its time (a future one is now). The answer is the view plus `{added, archived, skipped, left}`: placed in a list, placed in the archive, known or not a note,
  and not placed because the archive is full (`left`; the client says so). Notes come in the order given, last in their lists. The request body of the VM is 1100 KB, so a client sends a lot
  smaller than 100 when the notes are long. An import that places nothing changes nothing. Rate limit `note`.
- **The web page (server/notes.html, tools/notes_keep_web_test.py).** Everything below shows only when the view says `feat >= 2`; an older server (or the Apps Script one) shows the page as it was.
  A coloured note's row is filled with the colour and carries its own ink (all 11 keep contrast >= 4.5 in light and dark, the test measures it); the 고치기 panel has the 12 swatches (two rows of
  six, a name each), 체크리스트, 보관 and Keep으로 보내기 (copies the text, opens keep.new). A row has a pin button; pinned notes sit together under 고정됨 (기타 under them). A checklist line
  (`[ ] x`, `[x] x`) is a checkbox in the row: a tap sends `noteSet {text}` with that one line changed; the row says "2/5"; the composers and the editor have a checklist button and Enter on a
  checklist line starts the next one (on an empty one it ends the list). A label is `#word` in the text (letters, digits, `_`, `-`, up to 30, not digits only), drawn in the accent; the chips
  above the list filter by one. The head's menu opens 보관함 (`noteArc`; restore, or delete with 되돌리기) and Keep에서 가져오기: the Takeout's .zip (read in the browser with
  `DecompressionStream`, zip64 too, no library) or its .json files; the dialog says "n notes · n archived · n skipped" (a trashed, empty or unreadable Keep note is skipped; a .json that is no Keep note, such as the Google Photos files of a full Takeout, is not counted at all: Keep's own fields are `isTrashed` / `isArchived`, and when the zip has a `Keep/` folder only it is read), then `noteImport` in lots of
  at most 100 and 800 KB. Keep's JSON becomes a 메모장 note: title and `textContent`, or `listContent` as `[ ] ` / `[x] ` lines; the labels a last line of `#labels` (spaces to `_`); `color`
  DEFAULT, RED, ORANGE, YELLOW, GREEN, TEAL, BLUE, CERULEAN, PURPLE, PINK, BROWN, GRAY -> 0..11; `isPinned`, `isArchived`; `isTrashed` is left out; the id is a hash of the creation time and title.
  The pinned notes come first and the latest edited next, so the 50 of a list are the newest and the older ones go to the archive.

### 알람 (alarms and timers, since 2026-12-11)

Alarm items also carry `hard` (0 normal, 1 until stopped, 2 mission) and `pre` (advance notice in minutes: 0, 15, 30 or 60). Defaults are 0 and 30. Patches that omit these fields preserve them. A hard item has a computed `live` fire time until answered, edited or disabled. A later repeating fire supersedes an earlier one; a late answer to the earlier fire cannot stop it. Automatic and missed responses never acknowledge a hard fire; a missed notice is local. A hard mode 2 stop requires `mission:1`; otherwise the unchanged view reports `stored:false, reason:mission`. Turning it off or deleting it still works. An upcoming notification includes `skipAt` with `skipNext:1`; if that fire is no longer next, the server returns `stored:false, reason:stale` without skipping a later occurrence.

`clock` reads the account clock; `clockSet {req, cities?, sw?}` patches only the supplied fields. `cities` holds up to 20 distinct IANA time zones (or UTC); `sw` is `{on,start,acc,laps}` with times in milliseconds and at most 99 laps. Stopwatch writes include `baseSwRev` from the view. A stale revision returns `stored:false` and the current state; clients reapply the action and retry. Cities changes do not change `swrev`. Request IDs make retries idempotent.

Server document `alarms` `{tz, items, reqs}`, written only by the calls below (`server/Alarms.js`); `status.alarmsSeq` is its `seq`. The server
alone works out when an alarm rings (repeat days, time zone, holidays, a skipped day, 다시 알림); a device rings the times it is given.

- **Item:** `id` (`a` + 8 hex), `kind` `alarm` / `timer`, `label` (0-60), `on`, `t` `HH:MM`, `days` (bit 0 Monday .. bit 6 Sunday, 0 = once), `at` (ms,
  once and timers), `mins` (a timer's length), `dev` `auto` / `phone` / `pc` / `all`, `rise` (grows louder), `hol` (a repeating one rests on public holidays), `snz`
  (다시 알림, 5-30 minutes), `skip` (the one ring left out), `rev` (document `seq` of the last add or edit); kept by the server: `since`, `ack`, `act`, `org`, `snooze`, `autos`.
  At most 30. `tz` is the zone of the device that last added or edited (default `Asia/Seoul`; `UTC` and `Etc/…` are ignored).
- **View** (`alarms` and every change): `{now, seq, tz, max, phone, armed, items: [… + fires]}`. `fires`: the next 16 rings in ms, after those of the last hour
  that nobody answered. `phone` 1 = the account has an Android device; `armed` = the highest `alarmSeq` a phone published in its `m-…` document.
- **Calls** take one object: `alarmAdd {req, text, tz}` or `{req, alarm: {kind, t, days, at, mins, label, dev, rise, hol, snz}}` (+ `id` in the answer); `alarmSet {req, id,
  patch}` (any of those but `kind`, and `on`, `skipNext`); `alarmDel {req, id}`; `alarmParse {text, tz}` -> `{kind, t, days, at, mins, label, hol, next, now}`;
  `alarmDone {req, id, at, act, w?}`, `act` `stop` / `snooze` / `auto` (rang out) / `missed`, `w` the time it was pressed when the answer was kept offline.
- **A change of when it rings** starts it afresh: nothing at or before that moment rings and a pending 다시 알림 goes. `on` = 1 of a past one-time alarm = the next time of `t`; of a timer = again
  with `mins`. A change of `t`, `days` or `hol` clears `skip`.
- **Two devices answering one ring:** stop > snooze > auto = missed; a higher one replaces a lower (a stop ends the other device's 다시 알림), a lower or equal one changes nothing. `stop` may name
  the ring or the first ring of its 다시 알림 chain. Three `auto` in a row snooze, the fourth gives up. Only a device that rang (or would have, 10-60 minutes late) sends `auto` / `missed`.
- **Who rings** (`dev` `auto`): a phone always; a PC when it is in use (input within 10 minutes, not locked), or the account has no phone, or `armed` < `rev` (the phone has not heard of it).
- **Plain words** (`alarmParse_`): Korean, English, Japanese. A length of time alone = a timer. With no am / pm: once = the next time the clock shows it; repeating or with a date = 5-11 in the morning, 12 and 1-4 in the afternoon.
- **Holidays:** `ALARM_HOLIDAYS_` holds 2027 (우주항공청 2027년 월력요항, with substitute days); a year not in it rings every day. Add a year when its 월력요항 comes out (about June).
- **On the PC** (`aimon_alarm.c`): the UI thread rings on its own timer; one worker calls. `<settings>.alarms` keeps the last view and the answers not sent yet, so alarms ring with
  no network and after a restart. Up to 10 minutes late it rings, up to 60 a card says 놓친 알람; a time seen over 20 s late first waits (15 s at most) for one read of the server. A ring
  lasts 3 minutes (a timer 1), then `auto`. The card beside her (the screen's corner while she is elsewhere, a tray balloon with no pet) has 끄기 and 다시 알림 and stays until one of them, the
  ring's end, or a stop elsewhere. `alarm_wake` sets a Windows wake timer for the next ring this PC makes with nobody at it. The bubble item `alarm` opens the PC's own 알람 window (`aimon_clock.c`), which uses the same `alarms` / `alarmAdd` / `alarmSet` / `alarmDel` calls as the web page (알람 추가 sends `alarmAdd {alarm}`, only its timer tab still sends words; a worker of its own, slot 7, each call with a request id).
- **On the web page** (`server/alarms.html`): 알람 추가 (the editor with a new alarm, `alarmAdd {alarm}` at its 저장), the alarm list, and under it a stopwatch and a world clock card that read `clock` and send `clockSet` (the stopwatch with
  `baseSwRev`; laps are cumulative elapsed time). The 모듈 list has the row 밀어서 끄기 (`alarm_slide`, a missing value shows as on). Check: `tools/modules_web_test.py`.
- Tests: `tools/alarms_test.mjs`; `mingw32-make alarm-test`.

### 달력 (the calendar tab of 메모, since 2026-12-11)

Server document `cal` `{items, reqs, tz, sync, gone, g}` (server only: `put` and `get` refuse it; read with `calList`, `wait` and `status` carry only `calSeq`,
like `notes`). Code: `server/Cal.js`; tests: `tools/cal_test.mjs` (the rules, with a fake Google), `tools/cal_cycle_test.mjs` (the host's cycle),
`tools/agenda_test.py` (the Google calls).
- **An event** `{id (e + 8 hex), title (1-200), day (YYYY-MM-DD), t ('' = all day, else HH:MM), mins (length), endDay, rep ('' | day | week | month | year), until,
  ex (days left out of a repeat, at most 100), note (<= 2,000), color, rem (minutes before; -1 none), gid, etag, upd, rev}`. Days and times are wall-clock in the
  document's `tz` (the first writer's; Asia/Seoul when none), so a repeat keeps its hour through a change of summer time. A month or year repeat skips a month
  without that day (31st) the way Google does. Up to 5,000 events, the document under 3 MB; rate limit `cal` (60 a minute for an account).
- **Calls** (device API and the web calls of the same names): `calList(from, to)` answers `{now, seq, tz, from, to, cut, max, n, items, notes, fires, g, sync}`: one row for each
  occurrence in the range (at most 400 days; repeats are expanded by the server, so no client has a repeat rule in it), and `fires`, the reminders
  due in the next 3 days (`at` = start minus `rem`; a reminder of days is found as far ahead as it reaches, up to 4 weeks; at most 20; the phone sets an exact alarm for the next one, `CalRemind`). **The answer is bounded**: at most 4,000 occurrences are gathered (the range is halved until they fit) and the rows stop at 600,000 bytes,
  whole days only; `cut` is the first day not listed (`''`: all listed; a client asks again from `cut`). A note is not in its row: each event's note comes once in
  `notes` `{eventId: note}` (200,000 bytes at most), a repeat's note once, not for every occurrence; a row whose note did not fit has `nn: 1` (a client shows it
  empty and sends a note only when the user edits it). `calOne(id)`, `calAdd(req, ev)`, `calSet(req, id, patch)`, `calDel(req, id | ids, day?)` (`day` = only that occurrence of a repeat: the
  day is added to `ex`; the first day moves the start to the next one), `calParse(text, tz, base?)` (`base` = the day open in the tab, used when the line names no day; the one-line add: "내일 3시 치과", "금요일 18:30 회식", "매주 월 9시 회의", "12월 24일 저녁"
  ... -> the event it makes; nothing is saved until `calAdd`), `calSync(req, mode, tz?)` (`aimon` | `google`). `req` is the same request id as in 메모: a repeat
  answers `repeat: true`. Merged per event, so a tick on the phone never undoes an edit on the PC.
- **The tab's switch**: module key `note_cal` (default 1; `modules` document, PC `[modules] note_cal`) hides only the 달력 tab, never the data.
- **Sync `aimon`** (default) keeps everything in Aimon; nothing needs connecting. **Sync `google`** (the user switches it on after 연결 in the web page's
  설정 / the PC's 달력 tab, which opens `/agenda/connect` with `write: true`: Google's consent for `calendar.events`; the account's `agenda.py` token is
  the same one 일정 알림 uses, widened) keeps the primary calendar in step:
  - **The web page's switch** (`server/notes.html`, `clSyncHtml`; tools/cal_web_test.py). A sliding switch `[Aimon only] (o ) [Google Calendar]` with a status line and dot:
    off (grey, "이 Aimon 계정에만 저장해요"), connecting (pulsing, "열린 창에서 허용해 주세요" and 취소), first sync (pulsing), ok (green, "방금 / n분 전에 동기화했어요", `· 대기 n개`),
    lapsed (amber, "연결이 끊겼어요" and a G 다시 연결 button), error (amber, "곧 다시 해요"). Tapping the ok or error line syncs now (`calSync 'google'` again is "a clean pull";
    taps within 10 s are ignored). Google -> Aimon moves at once with the toast "구글 일정은 그대로 두었어요" + 되돌리기 (`calSync 'google'`; rolled back if refused). Aimon -> Google moves
    at once when the consent exists, else the consent window opens and the thumb moves only when Google really is on; the toast says "일정 n개를 구글 캘린더와 동기화해요" with
    `n` of the `calSync` answer (`{seq, now, id, g, n}`: the events that are not `ro`). A 12 px G (screen-reader label "구글 캘린더에도 있어요") shows on an event row and on its sheet when the
    event has `gid` and the sync is on. Google's own pictures (assets/icons/google/{g,calendar,keep}.png, as given; never redrawn or recoloured) are local data: URIs in `server/gicons.html`
    (`GICON`, `gimg(name, label, size)`; `tools/build_web.py` includes it and puts the G into `web/login.html`, `__GICON_G__`): on the sign-in buttons (the web page's "Google 계정으로 로그인",
    the sign-in page's 다시 로그인) as Google's plain light button, the signed-in account rows, 일정 알림's calendar row (calendar.png: that row is about Google Calendar itself), and
    the Keep으로 보내기 / Keep에서 가져오기 buttons (keep.png).
  - **Who decides.** `Cal.js` decides every rule (`calSyncPlan_(aid)` what to send, `calSyncApply_(aid, answer)` what the answer changes);
    `web/agenda.py` only does Google's I/O (`POST /agenda/gcal`, below); `web/api/cal-cycle.mjs` on the API host joins them: every 5 minutes for every account
    that syncs, and about 5 seconds after any change to its `cal` (one call for a burst of edits; one account never syncs twice at once; what the cycle itself
    writes starts no new round). A document answers `g: {state: off | wait | ok | lapsed | error, last, bad, pending}`.
  - **Ids and retries.** An event of ours becomes Google event `am<id>`, so a retry after a lost answer finds it and never doubles: an insert that meets the id (409) is answered with what Google holds
    (`cur`), written nowhere, and reconciled like a pull (the newer edit wins; a cancelled one is restored by an update with `status: confirmed`).
    Every write is a PATCH or DELETE with `If-Match` (the ETag we hold); never a PUT, so guests, links and reminders added on Google survive.
    **A PATCH carries a title, note or reminder only when it differs from what Google last agreed on** (연우 2026-12-11: a colour change cut a 3,400-character note
    to the 2,000 we hold and dropped an email reminder): every item keeps `gh` = hashes of its title and note and its `rem` as of the last pull or confirmed
    push, and `calGBody_` leaves out a field that still equals it. A new event, or one whose copy was reset (an event revived or made again), carries all three.
    When both sides edited an event and ours is newer, our edit still goes up, but a title, note or reminder we did not touch takes Google's newer value
    (`calSyncApply_`, "ours is newer"). A note Google holds longer than 2,000 characters is marked `nc` (in `calOne`): `calSet` refuses a different note for it
    (`cal.note_cut`), so the cut text is never written back; its other fields stay editable.
    **Switching to `google` again** (after `aimon`) marks for sending only an event Google has not seen (no id) or one edited since (`upd > gsync`); an
    unedited event whose copy is gone from Google is dropped by the full pull, not made again. A 412 means
    somebody changed it there: our etag is dropped, the event is fetched, and the **newer edit wins** (`upd` against Google's `updated`). A delete on one side
    wins only over an event the other side did not change since; a change after a remote delete makes the event again.
    **A delete is a tombstone** in the outbox (`gone`: Google id, etag, time). It never goes out without `If-Match` (the host answers 428 to one without):
    a tombstone with no etag (the event was deleted before its insert was confirmed, `ins`; or the delete got a 412) is first looked up (`get`): the etag
    found is taken (a copy of our own insert is never imported back under a new id), and an edit on Google newer than the delete retires the tombstone and
    brings the event back, an older one lets the delete go on with the fresh etag; found nothing (the host lists it in `missing`: `get` answered 404 or 410), the
    tombstone is forgotten; a lookup that failed keeps it. **Our own write comes back as an echo**: an event whose etag equals the one we hold is our own change
    returned by the sync token, never a remote edit, so a local edit made meanwhile stays pending. Every `calSet` raises the event's `upd` above its last one
    (two edits in one millisecond stay ordered).
  - **Pull.** `/agenda/gcal` lists with the sync token (first time: from a year ago). A 410 (the token expired) rebuilds only the remote snapshot: events
    absent from the full list and unchanged here are deleted here, changed ones are pushed again; local events and the outbox stay.
  - **What is never pushed** (`ro: 1`, kept and shown, marked read-only): an event with a repeat Aimon cannot write back unchanged (INTERVAL > 1, COUNT,
    several BYDAY days, edited single occurrences). A 403 or 400 on a write (a guest's event) is counted in `g.bad` and the change stays local.
  - **Back to `aimon`**: the outbox is dropped and nothing is deleted on Google; the Google ids stay, so switching on again finds the same events.
  - **A lapsed grant** (Google took it back, or the scope was never given): 401 from the agenda service -> `g.state` `lapsed`, the web page and the PC show
    다시 연결; nothing is lost, and the next cycle after reconnecting sends what waited.
- **`web/agenda.py` `/agenda/gcal`** `{ch, tok?, min, ops, get?, l?}` -> `{ok, now, tok, reset, items, results}`. Needs the write grant (`connect {write: true}` asks for
  `calendar.events` instead of `calendar.readonly`; `state` answers `write`; the grant is remembered in `tokens.json.rw`, forgotten with the token). At most 40 ops
  (`put`: PATCH with the etag, else insert with our id; `del`), a body of at most 512 KB (the other routes 2 KB), 20 pages of 250 events. Only whitelisted event
  fields reach Google; ids must be `[a-v0-9]{5,100}`.
- **API host.** `web/api/store.mjs` allows `o:<aid>:cal` 4 MB (`CAL_VALUE_MAX`; notes 256 KB, every other value 9 KB, so a calendar over 9 KB cannot go back to Apps Script).
  `AIMON_AGENDA_URL` (default `http://127.0.0.1:8788`), `AIMON_CAL_EVERY`, `AIMON_CAL_DEBOUNCE` and `AIMON_CAL_CYCLE=0` (off) set the cycle; it runs only in `local` mode.

### 아이몬 플러스 (entitlement plumbing, payments off)

Server document `plus` `{until}` (server only; `wait` hands it to the devices). An account is Plus while `until` is in the future. Code:
`server/Plus.js`. Nothing is sold: the admin grants time with `plusGrant(email, days, note, ts, sig)` (device API without a key; `sig` = HMAC-SHA256 of the
lines `plus`, address, days, note, ts under the sign-in secret, as `grant`; 0-3650 days, adds to what is left, 0 ends it; each signature once) or
the web call `adminPlus(email, days)` (admin only; empty address = the admin's own account). A paid path exists only as `plusPaid_`, which refuses
while `A.PAID_ON` is false and books one order once like `paidCredit_` (the packs have no price yet). `status.plus` = `{on, until, paidOpen, slots,
parcelMB, free: {...}, plus: {...}}`; the page's 설정 row shows the state and has no purchase button while `paidOpen` is false. Plus never touches
PvP or coins (`tools/plus_test.mjs` reads `Battle.js`, `Pvp.js` and the wallet code for it).

One table decides what Plus changes (`LIMITS_`, `limits_(aid)`):

| | free | Plus |
|---|---|---|
| a parcel's size | 50 MB | 1 GB (`parcelBytes`) |
| bytes of parcels a Korea day | 1 GB | 2 GB |
| 바로가기 slots the web editor may fill | no limit | no limit |   (2026-12-11: the old 30 / 60 is gone; section "바로가기")
| a screen recording's length | no limit | no limit (`recMinutes`: neither recorder has a limit, so there is nothing to double; the field waits for one) |

- **Parcels.** `parcelSend` refuses a file over the account's limit ("파일은 50MB까지 …" / "1GB까지"). For a file over 50 MB the ticket carries the
  allowed size: `/parcel/up/<id>?n=&e=&m=<max>&s=` with `s` = HMAC of `parcel-up\n<id>\n<n>\n<e>\nmax\n<m>`. `web/parcel.py` takes `m` as the file's limit only
  when it is signed and at most `AIMON_PARCEL_MAX_PLUS` (1 GB); a ticket without `m` keeps 50 MB; the Caddy route's `max_size` is 1025 MB. The PC and the phone check 1 GB
  before asking; the server's answer is the real limit.
- **Slots.** (2026-12-11) No count limit for anyone; `status.plus.slots` is kept for old pages. The old `slots` document is the derived view of the first 30 web links.
  The PC and the phone keep slots 1-30 as numbered rows and show the rest as extra rows (`zlinks.c`, `Links.java`); the web editor shows everything.
- Tests: `tools/plus_test.mjs`, `tools/parcel_vm_test.py` (the VM's `m` handling).

## Species ideas (since 2026-12-04)

Code: `server/Social.js` (one scope with `Code.js`, `Pvp.js`, `Ops.js`), `web/social.py` (the VM, pictures only) and the web page's
아이디어 tab (`server/social.html`). The server decides everything that crosses accounts; a client never sends an amount, a pet or a
time. Every sentence a user sees is in `SOCIAL_TEXT_` (`Social.js`) or `SOCIAL_STRINGS` (`web.html`).

Friends, visits, gifts, achievements and the first-run tour were built on 2026-12-04 and removed the same day (Kim found them
unneeded). What is left of the social part is the nickname and the ideas.

### The card beside the pet (PC and phone)

Two cards exist: the 일정 알림 schedule card and the received-file (parcel) card (section "Parcels"; PC
`SECRETARY_CARD_FILE` in `secretary.c`, phone `PetBubble.showFile`). **Every card closes by itself** (Kim 2026-12-04: "set time limit so
after that close automatically"): a note after 8 s, a card with a button after 20 s (PC `SECRETARY_NOTE_MS` /
`SECRETARY_NOTE_ACTION_MS` in `common.h`, phone `PetBubble.NOTE_MS` / `NOTE_ACTION_MS`). The countdown runs while she and the card are
on screen and stops while the pointer is over the card (PC); a touch of the card starts it again (phone). A thin accent line along the
card's bottom edge shrinks with the time left. Closing by time is closing by 닫기: the schedule card is not shown again for that event,
and the next waiting card shows. A tap anywhere else on a card closes it. The cards use the one note window and never overlap: the
schedule card goes first and replaces whatever is up, a file card waits while any card is up.

### Nickname and privacy

- `setNick(nick)` (2-12 characters, `@` refused so an address cannot be typed in) answers the ideas view (the same shape as
  `ideaList`). The page sets it in the small 내 닉네임 card at the top of the 아이디어 tab. It only names the account's ideas; an
  idea shows under it (or 익명). Another account never sees an email address, an account id or a key.
- `social` (server only): `{nick, sub: [ms]}`; `sub` is the idea submissions of the last 7 days. Fields an older account's document
  still carries (friends, blocks, invites, counters) are never read and are dropped the next time the document is written.
- `sg:<id>`: one idea `{id, by, nick, name, desc, temper, n, st, ready, at, rev?, rep}` (`st` pending / approved / rejected;
  `rep` = 10-hex hashes of the accounts that reported it). It is in the VM's backups.
- A deleted account leaves its ideas (`socialPurge_`, called by `deleteAccount` and by the last device's `forget`) and rewrites any
  other account's `social` that still names it; the VM drops the pictures at its next sync. `socialSync_` (the VM's sync) also
  deletes expired `si:` invite-code properties left from the removed friends system.
- `exportData` leaves out the raw `social` document and lists `social` as `{nick}` and `ideas` (its own submissions with day-long links
  to their pictures); `web/privacy.html` says what is stored. `get` and `wait` never hand out `social`, and `put` refuses `social`,
  `achv`, `tour` and `inbox` like the shop's documents.

### Removed features, old clients

Old PC and phone builds still poll removed device calls; the server answers them with empty results so they stay quiet:
`socialInbox` -> `{now, visits: [], notes: []}`, `socialAck` -> `{visits: [], notes: [], now}`, `socialWave` -> `{waved: false, ...}`,
`tourDone` -> `{web: 1, hint: 1}`, `achvPending` -> `{items: [], more: 0}`, `achvSeen` -> `{pending: []}`. These page calls are gone: `friends`,
`friendInvite`, `friendJoin`, `friendRemove`, `friendBlock`, `friendUnblock`, `visitSend`, `visitWave`, `noteAck`, `giftSend`, `tourDone`
and `achvSeen` (the normal `not_found: no function ...` answer), and `status` has no `engage` field. `achv`, `tour` and
`inbox` stay in `SERVER_DOCS_` (so `put` refuses them) but nothing writes them. 집중 (focus sessions) was removed earlier the same
day: `focusStart`, `focusStop` and `focusDone` are gone, `petKeep_` drops a `focus` key an old PC still puts, and a stored `focus`
document is never read.

### Ideas (커뮤니티 아이디어)

A signed-in user submits a species idea on the web page: name (24), description (300), temperament (40, optional), up to 3 reference
pictures (PNG or JPEG, **1 MB each**). Nothing here becomes a playable pet: Kim may later turn one into a real species with ChatGPT
art, and the page says so.
- **Flow.** `ideaCreate({name, desc, temper, images})` checks the text, the limits and makes the record (`ready: false`), and answers
  `{id, uploads: [{i, e, s}], maxBytes}`: a ticket per picture, `s` = HMAC-SHA256 under `BACKUP_SECRET` of `idea-up\n<id>\n<i>\n<e>`
  (20 minutes). The page POSTs each picture to the VM (`/social/upload?id=&i=&e=&s=`), then `ideaFinish(id, count)` makes the idea
  ready. An idea that was never finished is dropped after an hour. **3 submissions a week per account** (a rolling 7 days; deleting
  one does not give it back), 6 waiting for review per account, 120 ideas in all.
- **Private until approved.** Only the author and the admin see a pending idea. `ideaAdmin` / `ideaReview(id, approve | reject |
  restore | delete, reason)` are the admin's (the web page's 아이디어 tab, `isAdmin_`); a rejection needs a reason the author sees; an
  author can delete their own idea. Approved ideas appear in the public 커뮤니티 아이디어 list under the author's nickname (or 익명).
- **Reports.** `ideaReport(id)`: one per account (not your own); **3 distinct accounts hide** the idea from the public list (the
  author and the admin still see it, marked hidden); the admin can `restore` (clears the reports) or `delete`.
- **Pictures** are never public links: `ideaList` / `ideaAdmin` / `exportData` hand out `/social/img/<id>/<i>?e=&s=` links the server
  signed (HMAC of `idea-img\n<id>\n<i>\n<e>`; an hour, a day in the export), for approved ideas, the author's own and the admin's.
- **The VM** (`web/social.py`, port 8789, Caddy `/social/*` with a 1.1 MB body cap, unit `web/aimon-social.service`, files in
  `/var/lib/aimon-social/ideas/<id>/<slot>.png|jpg`, mode 700): checks the ticket, takes only a PNG or JPEG **recognised from its bytes**,
  and rebuilds it: a PNG from IHDR, PLTE, tRNS, IDAT, IEND and the colour chunks only (every CRC checked, the image data inflated
  against the size the header promises, so a bomb or a fake is refused), a JPEG from its table, frame and scan segments only, so **EXIF
  (GPS included), XMP, comments and every other application segment are dropped**. At most 4096 x 4096, 1 MB, 3 pictures per idea,
  400 ideas, 150 MB in all, 60 uploads a minute, 12 per idea. It is not decoded or re-compressed (no image library on the VM): the
  picture is the user's, minus its metadata. Pictures are served with `nosniff`, `Content-Security-Policy: default-src 'none'; sandbox`
  and `Cache-Control: private`. Every 10 minutes the VM asks `socialSync` (signed with the same secret) which ids are live and deletes
  the folders of the others (a folder under 30 minutes old stays); a failing server removes nothing. Uploads work from the page's own
  host only (the old Apps Script page cannot reach `/social/`).
- **Admin picture review** shows the pictures through the same signed links.
- **이달의 아이디어** (idea of the month). The admin marks one approved, not hidden idea per Korea month (`ideaMonth(id)`, web call, admin only; an empty id takes the
  mark back; the pick is the property `sgm:<yyyy-mm>`). `ideaList` gives everyone `month: {ym, idea}` (the idea as in the public list, with its nickname) and marks it
  `pick: true` in `pub`; a pick that was reported into hiding, deleted or no longer approved shows nothing; a new month starts with none. `ideaAdmin` also gives the admin
  `month.brief`: `{text, credit, id, name}`, an English brief to paste into ChatGPT (the idea's name, description, temper and picture links as references; the art rules:
  an original design, drawn on the ruler sheet of `tools/aimon_sheet_canvas.py`, Nyamo and Dambi as the style references, nothing drawn in code) and the submitter's
  nickname for credit. A species made from it may carry `credit` (a nickname, at most 12 characters) in its `species.json`; `tools/species_server.mjs` copies it into
  `SPECIES_`, `petView_` gives it as `credit` and the web page shows "아이디어: <nickname>" under the pet's name. No address or account id is in the brief.

### Limits (anti-abuse)

`rateLimit_` kinds (`PVP_.LIMITS`) that remain: `battle`, `feed`, `coins`, `buy`, `socialset` (the nickname), `idea`, `ideareport` and
`parcel`. The durable cap is in the document: ideas a week. Errors are Korean (`busy:` for limits, `invalid_argument:` for the rest).

### Tests

`tools/social_test.mjs` (the real server code in memory, every file of `server/` loaded: the nickname, ideas (limits, review, reports,
deletion, tickets, the idea of the month and its brief), the stubs for old clients, the cleanup of legacy friend fields, export and deletion), `tools/social_vm_test.py`
(the VM program over real HTTP: tickets, PNG and JPEG cleaning, refusals, caps, signed reads, the sync). The other offline tests load
`Social.js` too.

## Battles, degeneration and food (since 2026-12-04)

`server/Pvp.js` (with `Battle.js` and `Species.js`, all one scope in Apps Script; `tools/pvp_test.mjs` is the offline test).
`server/Species.js` is generated from the species files (`node tools/species_server.mjs`; the test fails when it is
out of date) because Apps Script cannot read the repository.
- **`battle(id, req, claims)`** (and the page's `battle`): the server takes the pet from its own `aimons` document and
  builds the fighter from its exp (level), the account's stat points and its `pvp` record; draws the seed; fights a
  sparring partner (same level, same points spread evenly); and writes the outcome (`pvp`, `aimons`, a `pvp` ledger
  entry through `pvpCoins_`) in one commit. `pvp` = `{rating, wins, losses, draws, n, day, dayN, at, reqs, last}`: `last`
  holds the inputs and seed of the last battle, so a repeated request is re-run exactly (the engine is deterministic) and
  any battle can be verified. Elo K 32 against `1000 + 10 x level`. Refused: a result, seed, level, points or form
  from the client ("배틀의 결과와 능력치는 서버가 정해요"), an egg or baby ("파트너가 되어야 배틀할 수 있어요"), a line the
  engine has no moves for yet (Dambi), and impossible server data (stat points above what the levels gave, a record above
  the battles counted).
- **Degeneration** (docs/SPECIES.md 4.3): a battle whose `evolved.a` is above 0 sets `deg: {at, rest, meals, fedAt}` on the
  pet; `petView_` then shows her line's baby (`form`, `stage` 1, `aimon.degen: 1` in `whoami` / `status`) and a `degen`
  object `{meals, mealsNeed, restMs, restNeedMs, restLeftMs, at, form, formName}` (the natural form she returns to). `degenOf_`
  reads it lazily: it is null as soon as `meals >= 3` and `now - rest >= 4 h`, so no timer is needed and every
  device's next read shows the default form; `degenClean_` deletes the stored state at the next write. A battle sets
  `rest = now`. The numbers are `AimonBattle.DEGEN`.
- **Food**: the `food` item (밥, 3 coins, kind `food`, up to 20 in the `inventory`; catalog ver 4). `feed(id)` uses one: a
  meal needs 20 minutes since the pet's last (`DEGEN.MEAL_GAP_MS`; a refusal keeps the food), adds 5 to the pet's own exp
  (`bank`), +5 affection (`fond`: 0-100, starts at 50, falls a point a day, never below 30, never prompts), and counts
  toward a degeneration. Eggs do not eat. The `aimons` view carries `food`, `foodMax`, `mealGapMs`, `now` and per pet
  `fond`, `meals`, `canFeedAt`.
- **Anti-cheat**: (1) a client never sends an outcome; (2) `rateLimit_` (`PVP_.LIMITS`, cache counters): battle 3 a minute /
  20 an hour per account and 3 / 12 per device, meals 6 / 30 and 6 / 20, coin conversions (`shop` that settles exp) 30 a
  minute, purchases 12 / 120 and 10 / 80; the page is the device `web`; (3) battle also keeps a durable gap of 15 s and 60
  battles a Korean day in `pvp` (the cache cannot reset them), and PvP coins stay 10 matches a day; (4) the coin ledger is
  append-only: `commit_` refuses new entries that do not continue the stored ones (number +1, balance + delta), and
  `ledgerCheck_` (numbers consecutive, each balance the one before plus its change, the last equal to the wallet's number
  and coins, no negative) runs before a purchase, a coin conversion or a battle; a failure refuses with "코인 기록을 확인하고
  있어요" and moves no coins. Errors are Korean, kinds `busy:` (limits) and `invalid_argument:`.

## Languages (since 2026-12-04)

docs/I18N.md is the full picture; the server's part:
- **Setting:** the pet setting `lang` (`ko`, `en`, `ja`, `''` = not chosen; `PET_DEFAULTS_`, validated by `petValue_`, kept by `petKeep_` when
  an old PC omits it). `setPet` takes it like the other pet settings; `status.petSettings.lang` shows it.
- **Which language:** `setLang_(aid, hint)` runs for every request: the account's `lang`, else the client's hint (`l` in the body, `webApi`'s
  4th argument, the `hl` parameter of the sign-in fallback link), else Korean. `doPost` sets the hint first and the account's once the device
  is known.
- **Texts:** `server/I18n.js` `MSG_ROWS_` `[id, ko, en, ja]`; `T_(id, vars)` renders a row, `trErr_` turns an error's Korean text into the
  row's text (the kind prefix, and a second `word:` prefix such as `offline:`, never change; Korean stays byte-identical). Food and battle
  texts, rate-limit labels, shop names and descriptions (`catalogLocal_`), species lines and forms
  (`lineName_`, `formName_`), stat and stage names) all come from it (idea texts and nicknames stay as written). `Battle.js` moves, `Species.js` and `species.json` carry `name.ja`.
- **Delete-account phrase:** the server accepts 계정 삭제, Delete account or アカウント削除; the error names the account language's phrase.
- **Clients:** nothing matches a Korean error text any more; they read the `kind` prefix.
- **PC:** `[secretary] lang` (`auto`, `ko`, `en`, `ja`) is the pet key `lang` (`zsync.c` pet key 10, 0 to 3 in the registry record, text on the wire);
  `aimon_post` adds `"l"` to every call and the agenda bodies carry it; the texts are `aimon_text.c`.
- **VM:** `web/agenda.py` answers errors and the weather words in the body's `l`; its consent pages follow `Accept-Language`. The sign-in
  page (`server-login/Code.js`) and `loginStart`'s `url` carry `hl`.
- **Tests:** `node tools/i18n_test.mjs` (tables, placeholders, coverage of every Korean text at a `throw` site and in the web sources),
  `pet_settings_test.mjs` (the setting and the error text per language), `agenda_test.py` (the VM).

## Parcels (since 2026-12-04)

Alarm tones use account-hashed, SHA-256-addressed files under the parcel service `tones/` directory. `alarmToneBegin {k,n,size}` returns `{have:true}` or a signed raw upload URL; a successful POST returns `{ok,bytes,r}`. `alarmToneFinish {k,r}` verifies the receipt, bound to the upload ticket expiry, before listing the file. `alarmToneGet {k}` returns a one-hour download URL and `alarmToneList` returns the account's tones newest first. An alarm's `{k,n,s,e}` tone must name an owned file and a part of at most 180 seconds. Files are at most 40 MiB; mp3, m4a, aac, wav and flac are accepted. The ordinary parcel sweep does not expire tones; the VM tone cycle deletes only tones unused by any alarm for 30 days, and blocks new references while deletion is in flight. The web page's 알람 음악 box (`server/alarms.html`) decodes a picked file for the waveform, the handles and the preview, then sends the bytes once: Begin, one raw POST, Finish with the receipt; `{have:true}` sends nothing. A saved tone is decoded from its `alarmToneGet` URL only when its editor opens. Checks: `tools/alarms_test.mjs`, `tools/parcel_vm_test.py`, `tools/tone_cycle_test.mjs`, `tools/api_vm_test.mjs`, `tools/alarm_tone_web_test.mjs` (the editor's logic, offline), `tools/modules_web_test.py` (the page in a browser), `tools/i18n_test.mjs`.

Kim 2026-12-04: "aimon is synced with any device. using this feature, i want to implement file transfer module (for ex load up
an image to nyamo then send to wanted device, then nyamo delivers that to the device with bag on her)". A file goes from one
device of an account to another, and the pet carries it there. Code: `server/Parcel.js` (one scope with `Code.js`), `web/parcel.py`
(the VM, the bytes), the devices (PC `aimon_parcel.c` with `tailmon_presence.c`'s `parcelReady` command; phone `Parcels.java`,
`ParcelActivity.java` and `TailmonService`; README "파일 보내기", docs/ANDROID.md "Parcels"), the core's `tm_core_parcel`.
- **The bytes never pass through Apps Script.** `parcelSend(to, name, size, mime)` (device API) checks the receiving device (another
  device of the account), the size (1 byte to 50 MB, 1 GB with 아이몬 플러스), the Korea day's 40 parcels / 1 GB (2 GB) and the rate limit `parcel`, cleans the name
  (no path, no `<>:"/\|?*` or control characters, no leading or trailing dots or spaces, no Windows device names, 120 characters
  with the extension kept) and the type, and answers `{id, up, exp, max}`: `up` is the VM's `/parcel/up/<id>?n=<size>&e=&s=` with a
  ticket `HMAC(BACKUP_SECRET, "parcel-up\n<id>\n<size>\n<exp>")` that lasts 30 minutes and binds the size. The device POSTs exactly
  that many bytes. `parcelCancel(id)` drops one whose upload failed.
- **`parcelReady(id, carry, stateJson, shownMs)`** (the sender) makes it takeable and answers the presence document plus `delivery`:
  `moved` when `carry` is set, the sender holds her (not parked) and the receiver runs (`online_`, as `summon`): she is handed to it
  (`handTo_` reason `parcel`, exp credited, the core state handed on) and the presence document names the parcel (`parcel: <id>`;
  the next hand-over removes it); `offline` when the receiver is not running (the parcel waits for it, she stays); `kept` otherwise.
  The sender then shows her walking off with the bag (it is no longer the owner), the receiver shows her arriving with it, and the
  never-on-two-screens rules are the ones of every hand-over (section "Presence").
- **The bag (since 2026-12-10).** Kim: "when i let aimon bag a file, then on pc i summon the aimon still wearing the bag, then the aimon
  put the bag down then file transfer succeeds". What the user sends goes into her bag: `parcelSend('bag', ...)` stores the parcel with
  `bag: 1, to: ''`; `parcelReady` never moves her (`delivery` `bag`). **`presence.bag`** is the number of bagged files not yet got
  (uploading or ready), written only by `bagSync_` after every change of the `parcels` document, so hand-overs, park and 소환 해제 leave it
  alone. Every device wears the bag while it holds her and `presence.bag` is above 0: no event is needed, whichever way she was summoned.
  `parcelInbox` lists, and `parcelGet` hands out, a bagged file only to the device that **holds her** and did not send it; `parcelGot` takes
  it from any device but the sender. The last one got empties the bag and it comes off; a failure leaves it on. `parcelInbox({fresh: 1})` (a
  client's first call) drops that device's own uploads a crash left unfinished; `parcelUnbag()` empties the bag. A full document (12) refuses
  the next file instead of dropping one. A device id as `to` works as before (the clip and screen modules, older builds).
- **The receiver** hears of a parcel through `wait` (the `parcels` document changed) and asks `parcelInbox` (ready parcels for this
  device), `parcelGet(id)` (`{url, name, size, mime, from, exp}`: `/parcel/get/<id>?e=&s=`, a ticket
  `HMAC(BACKUP_SECRET, "parcel-get\n<id>\n<exp>")` of an hour) and, once the file is saved, `parcelGot(id)`; it then POSTs the same
  ticket to `/parcel/del/<id>` so the VM deletes the bytes at once.
- **`parcels` document** (server only; `put` refuses it, `wait` and `get` hand it out like any document of the account):
  `{list: [{id, from, fromName, fromKind, to, toName, name, size, mime, at, exp, st: up | ready | got, ready?, got?}], day, dayN,
  dayBytes}`; at most 12 entries (a waiting one is dropped last), purged on every write: past `exp` (24 hours), an upload never
  confirmed after an hour, a taken one after an hour.
- **The VM** (`web/parcel.py`, 127.0.0.1:8790 behind Caddy `/parcel/*`, `max_size 1025MB`, systemd `aimon-parcel`, `/var/lib/aimon-parcel`
  mode 700): keeps bytes under the random id only (the name and type stay with Apps Script), serves them as an
  `application/octet-stream` attachment with `nosniff`, `no-store` and a sandboxing content security policy, so nothing uploaded
  runs as a page on this host. Limits: 50 MB a file (a Plus ticket names up to 1 GB, section "아이몬 플러스"), 2 GB in all and 2 GB of the disk left free, 30 uploads a minute and 4 at once.
  A sweep every 10 minutes deletes files a day old and uploads that never finished after an hour. No backups (a day's bytes).
- **Tests:** `tools/parcel_test.mjs` (the server code offline: tickets, carried and not, offline receiver, who may do what, names,
  limits, expiry) and `tools/parcel_vm_test.py` (the VM service over HTTP: tickets, exact size, once, download headers, delete,
  limits, sweep); both run in `release.yml`.

## The API on the VM (since 2026-12-04)

Apps Script keeps every account document in Script Properties. Its limits (developers.google.com/apps-script/guides/services/quotas):
500 KB for the whole store, 9 KB a value, 50,000 property reads and writes a day on a consumer account: a few hundred users fill
it. So the API moves to the Oracle VM, with the same code: **`web/api/aimon-api.mjs`** (Node 18, standard library only) runs the
server files (`server/*.js`, never `secret.js`) in a `node:vm` context, as the offline tests do, over a durable store. The clients'
address is `https://aimon-132-145-120-208.sslip.io/api` (`A.API_URL`; PC `AIMON_HOST`/`AIMON_PATH`, phone `api_url`, the
extension's `API` (`extension/config.mjs`), the Mac's `kAimonAPI`, the web page's `window.AIMON_API`, `web/aimon-ops.py`, `web/social.py`, `tools/server_test.py`, `server-login`, `server-monitor`). The
Google sign-in page is on the VM as well since 2026-12-05 (`web/login.html`, `A.GOOGLE_CLIENT_ID`); the Apps Script project
`server-login/` (`LOGIN_URL`) is only the way back (section "Google sign-in").

- **Files.** `web/api/aimon-api.mjs` (HTTP, modes, long polls, signed host calls), `store.mjs` (the store), `gas-env.mjs` (the Apps
  Script services the server files call), `web/aimon-api.service` (systemd: `MemoryMax=160M`, `ProtectSystem=strict`, own
  `StateDirectory`), `web/Caddyfile` (`/api` -> `127.0.0.1:8791`, bodies up to 1 MB). `tools/deploy_web.sh` installs it (program,
  `server/*.js` into `/opt/aimon/server`, unit, secrets) and restarts it only when something changed; `web/vm_setup.sh` does the same on
  a new VM. `ping`: `GET /api/ping` -> `{"ok":true,"mode":...}`.
- **Secrets.** `/etc/aimon/api-secret.js` (mode 600): `LOGIN_SECRET`, `ADMIN_HASHES`, `BACKUP_SECRET`, `CONTACT_EMAIL`, the same text
  `tools/deploy_server.sh` builds for `server/secret.js`. The deploy writes it to `~/.config/aimon/api-secret.js` and
  `deploy_web.sh` copies it (like the backup secret). Without it the service is not installed.
- **Modes**, in `/etc/aimon/api-mode` (`proxy` or `local`; anything else reads as `proxy`):
  - `proxy` (the first deploy): every request goes unchanged (same body, `text/plain`) to the Apps Script address, its 302 followed
    like the clients do, the answer returned (upstream trouble: HTTP 502 with `{"ok":false,"error":"internal: ..."}`). Clients can
    move to the VM address before any data moves.
  - `local`: served from the store. The store is empty until the cutover loads it. **The live mode since the cutover of
    2026-12-04**: a server change reaches the clients through `deploy_web.sh` (which `deploy_server.sh` runs), since Apps Script is
    frozen.
  The mode file is written only by the signed `apiMode` call (below), never by a deploy (`deploy_web.sh` makes it `proxy` once).
- **Answers.** `POST /api` takes the body of Apps Script's `doPost` and answers its text (`application/json`, CORS `*`; the Apps Script sign-in
  page posts from `script.google.com`); `loginToken` / `webToken` (the VM's sign-in page) are answered by the host itself
  (section "Google sign-in"); `GET /api?hello=1` and `?ln=` (the sign-in page's fallback link) as `doGet`; any other GET
  redirects to the web page. Body at most 1 MB (64 KB except a load), a bucket of 150 requests per IP refilled at 40 a second
  (429 `busy:`), keep-alive 65 s. One server call runs at a time (the code is synchronous), so the script lock is a no-op.
- **Store** (`/var/lib/aimon-api`, mode 700): Script Properties as a Map in memory (9 KB a value kept, the 500 KB cap dropped),
  `log.jsonl` (one JSON line per write; a `setProperties` batch is one line, so a commit is atomic; `deleteAllOthers` is one
  `replace` line) and `snapshot.json`. Every line is written as the server code writes; **one fsync after each server call, before the
  answer leaves**, so an answered write is on disk (fewer fsyncs than one per property; the bytes a client saw acknowledged are the
  same). The log is folded into the snapshot (temp file, fsync, rename, then the log is emptied) past 8 MB, at start and on
  SIGTERM. Recovery: snapshot, then the log; a torn last line is ignored and cut off; a corrupt line anywhere else stops the start
  (restore from a backup). A crash between the rename and the emptying is harmless (the lines are absolute, so replaying them over
  the new snapshot gives the same state). The CacheService is a TTL map in memory: sign-ins in progress, rate counters and the "online"
  marks are lost on a restart, as Apps Script may lose them any time.
- **Long polls.** `wait`, `loginPoll` and the page's `poll` (`{fn: 'web', args: [token, 'poll', [seq, ms]]}`; held while it
  answers `changed: false`, woken by the account's `q:<account>`) sleep in a loop in Apps Script. Here the host runs the call with a wait of 0 (the "nothing
  yet" answer comes at once) and waits itself for a change of that account's change number (`q:<account>`, property or cache) or of
  the sign-in's cache entry, at most the time left (re-checked every 10 s), then asks again: the same answers, no thread blocked;
  a write wakes only the waiters of its account. `Utilities.sleep` is a counted no-op (the test asserts none happens). Limits: 20,000
  waiters, 400 per IP; on shutdown every waiter is answered at once.
- **Host calls**, signed with `BACKUP_SECRET` like `server/Ops.js` (HMAC-SHA-256 over the lines joined by `\n`, valid 5 minutes, once),
  answered in both modes: `apiStatus [ts, sig]` (`{mode, keys, accounts, digest, loaded, logBytes, waiters, ...}`; the digest is the
  SHA-256 over the keys sorted by UTF-8 bytes of `key NUL value LF`), `storeLoad [ts, propsJson, sig]` (replaces the store; only in
  `proxy` mode, never a live store; drops `moved`; clears the cache; lines `storeLoad, ts, sha256(propsJson)`),
  `apiMode [ts, mode, force, sig]` (`local` is refused until a `storeLoad` was made, unless `force`; lines `apiMode, ts, mode, 0|1`).
  The server code has the matching signed calls on both Apps Script and the VM (Ops.js "the move"): `moved [ts, url, sig]`,
  `propsDump [ts, sig]` (every property but `moved`) and `propsLoad [ts, propsJson, sig]` (refused unless frozen; replaces every
  property but `moved` in one write).
- **Frozen server.** Script Property `moved` (an address) makes every call but the signed `backupDump`, `backupRestore`,
  `opsStatus`, `propsDump`, `propsLoad`, `moved` answer `{"ok":false,"error":"moved: <address>"}` (`doPost`, `webApi`, which the old
  Apps Script page calls directly, and a GET except `?hello=1`). The flag is read through the cache (one cache read a call).
  Clients: PC and phone treat `moved:` as a failed call with a kind message (no sign-out; only `auth:` signs out), try again
  and, being old builds, update themselves (PC hourly, phone every 15 minutes on Wi-Fi) to the new address.
- **Backups** (`web/aimon-ops.py`): the daily signed dump goes through the same API (`backupDump`) in either mode, and each backup now
  also copies `snapshot.json` + `log.jsonl` as `/var/backups/aimon/api-store/aimon-api-<date>.tar.gz` (14 kept; the pair is read again
  if the snapshot was replaced meanwhile). Restore of a store: stop `aimon-api`, untar into `/var/lib/aimon-api`, start it.
- **Synthetic monitor** (`aimon-ops.py health`, every 5 minutes): an API round trip (`hello` through the public address) and a relay
  round trip (`send`, then `wait` on a throwaway random 64-hex channel through `/relay`), both with their latency in
  `/var/lib/aimon/status.json` (`synthetic`). Alerts: the API failed 3 runs in a row, or the relay round trip failed or took over
  2 s: `health: ALERT ...` in the log (journal), `synthetic.alert` in the status (also pushed to the admin view), `probes.ok: false`
  in the public `/status.json`, which `server-monitor/Code.js` (probe `synthetic`) mails on like the other probes (needs a `clasp
  push` of that folder).
- **Deploy, proxy mode (the first time).** `tools/deploy_server.sh` (tests, Apps Script with the `moved` code, `api-secret.js`, then
  `deploy_web.sh`: Caddy, `aimon-api`, `/api/ping`; its last test goes through `/api`). Clients with the new address work at once
  through the proxy. Check: `curl https://aimon-132-145-120-208.sslip.io/api/ping` says `"mode":"proxy"`.
- **Cutover**, when every client build with the new address is out (`tools/api_cutover.py`, `~/.config/aimon/backup-secret`):
  `python -X utf8 tools/api_cutover.py status`, then `... cutover`. Steps: refuse while a client source of the checkout (`*.c`/`*.h`,
  `extension/`, `macos/`, the phone's Java, `web/` but `web/api/`) still holds the Apps Script address, freeze Apps Script (`moved`), wait 4 s, `propsDump` (saved
  to `~/.config/aimon/api-cutover-dump-<time>.json`, mode 600, keep it), `storeLoad` on the VM, compare key count and digest, `apiMode
  local`, check `hello` and that every account is there. A failure before the switch lifts the freeze again and changes nothing.
  Apps Script keeps answering `?hello=1` and the signed calls (the VM's backups, `propsDump`) after the move.
- **Rollback** (`... rollback`): freezes the VM (`moved`, address = Apps Script), dumps it, loads it into Apps Script (`propsLoad`:
  writes made on the VM since the cutover come back), checks it, switches the VM to `proxy`, unfreezes Apps Script. It needs the store
  to fit Apps Script (600,000 characters of JSON, 500 KB of properties): later on only a forward fix is possible. By hand, if the
  tool is gone: `moved` with an empty address on Apps Script lifts its freeze (its data is the state at the cutover), `apiMode proxy` on
  the VM (writes made on the VM are then not in Apps Script; keep the VM's `snapshot.json` + `log.jsonl`).
- **Not covered / risks.** One VM, one disk: the backups are on it too (copy `/var/backups/aimon` off the VM by hand). The in-memory
  cache and rate counters reset on a restart; a restart is a second or two (a deploy that changes the API restarts it).
- **Tests.** `node tools/api_vm_test.mjs` (release.yml, `deploy_server.sh`): the answers of a scenario of ~40 device and web calls equal the
  in-memory server's; SIGKILL, torn and corrupt log, compaction, the crash between rename and truncate; 100 long polls (answered
  within a second of their write, only the writer's account wakes, the event loop stays free); proxy mode against a local stand-in with a
  302; the limits, the signed host calls; the cutover and rollback end to end against a stand-in Apps Script and the service.
  `tools/server_test.py URL` runs the live checks against any address, e.g. a local service with test secrets.

## Limits and the formal service

Script Properties hold 500 KB (9 KB per value): enough for the owner and a few hundred accounts. Apps Script
allows 30 simultaneous executions per user, so long polls cap the number of online devices at about 25. For the
formal service the same protocol moves to a scalable host with durable per-account storage and a push channel; clients only change the address.

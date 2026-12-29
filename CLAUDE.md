# Aimon

Cross-platform pet with a native Android overlay (docs/ANDROID.md) and a Windows C program (MinGW, Win32 API): vim-style keyboard control of the mouse,
click hints through UI Automation, Alt and bare-key scrolling, text shortcuts.

Before changing code, read `HISTORY.md`: the architecture map, the rules
learned from past bugs (section 5), behaviour not to revert (section 6), and
where each kind of change goes (section 8). `common.h` is the module contract;
`README.md` is the user-facing behaviour.

Rules that past bugs keep coming back to:

- Keep the keyboard hook (`kb_proc`) fast; Windows silently drops a slow hook.
  Never block, call UI Automation or `SendMessage` from it.
- Never inject modifier keys (Shift, Alt); act after the physical key-up.
- Never run UI Automation on the UI thread; create every engine through
  `uia_engine_init`.
- A cancelled or partial scan must not change persistent state.
- Shutdown: `input_stop` before `uia_stop`.
- Never start an exe Windows may not have seen on the UI thread, our own above all: Windows checks such an exe inside
  `CreateProcess` (1-3 minutes here), and after a local build our own path names the new build (2026-12-09: 아이몬 메뉴
  froze her and the guard ended the run; `web_start_thread`).
- A topmost window of ours can sit under ordinary windows with `WS_EX_TOPMOST` still set (Kim 2026-12-08: "not appears
  on desktop 1"): check the z-order (`uia_window_sunk`), never only the flag.
- A hung run's guard writes where its UI thread was (`stuck.c`); the next start logs "the hung run's UI thread was at
  ...": read that line first for a hang. Releases keep the symbol table (`--strip-debug`) for those names.
- Code must build with both MinGW.org GCC 6.3 and mingw-w64 (CI, `-Werror`,
  32 and 64 bit); guard newer constants with `#ifndef`.
- A `vim.exe` that vanished with no Application Error in the event log was
  ended from outside, not crashed (HISTORY phase 27). Quit it with
  `tools/vim_post quit`, never leave it killed; `leave_starters_job` and the
  run record in `main.c` stay.
- A settings reload keeps an open bubble: `secretary_config_changed` redraws it (`refresh_bubble`) and closes it only when
  her size or art changes (Kim 2026-12-06: a bubble opened right after a layout edit closed itself when the change arrived).
  A bubble button's letter is `id:k` in the layout text; every parser (`bubbleLayout_`, `bubbleParse_`, `bubble_layout`,
  `PetBubble.moveLayout`,
  `PetBubble.layoutOrder`, web `bbParse`) reads past it. 아이몬 메뉴's letter is the word `web:k` (never hidden, only with
  its letter; 아이몬 종료 has none; a build before 2026-12-08 skips it).
- The bubble's rows reorder by drag on the PC (`secretary.c` `move_*`, Alt+Up / Down) and the phone (`PetBubble` carry);
  both use one plan (`slot_move_plan` = `ShortcutsActivity.move`): the filled slots stay filled, the shortcuts between
  shift by one with their pin and count; the PC saves every slot in one write (`secretary_save_slots`). Its buttons move
  by drag too, all but 아이몬 메뉴 and 아이몬 종료 (Kim 2026-12-08; `bmove_*`, Alt+arrows; `PetBubble.liftButton`): one
  server call, `bubbleMove`, moves one button in the layout as stored, so a web edit made meanwhile stays.
- The keyboard is never locked without saying so (Kim: "when keyboard is locked ... always show feedback on the screen ...
  always"): `notice.c` `lock_card_sync` keeps a card on every monitor whatever `notices` says, and `input.c` `lock_watch`
  unlocks a keyboard it gets no card for in 2 s. A new way to lock goes through `apply_locked`.
- PC and phone stay in step: a pet option added or changed on the PC (bubble
  item, pet tray item, label, look) gets its Android counterpart in
  `PetBubble.java` / `TailmonService` in the same change (HISTORY section 8,
  "Add or change a pet bubble item"; Kim 2026-11-30).
- A key or setting change also updates `config.c` defaults, parsing and
  template, the help window (`tray.c`), `README.md`, and `HISTORY.md`.
- A state a key, the tray or the web page switches gets a notice that says what is on now and which key switches it back
  (`notice.c`, `NOTICE_*` and `T_NC_*` rows; Kim 2026-12-08: "give feedback ... so they get no confused"), and a key that
  seems to do nothing because of a state says why. Check new ones with `mingw32-make notice-preview`. The touchpad is on by
  default; `Alt+T` turns it off (Kim 2026-12-08).
- Sync everything between PC and phone (Kim 2026-12-01): every setting or
  state a user can change lives in an account document (`slots`, `pet`,
  presence), merged per key, never only in one device's preferences
  (HISTORY section 8, "Add or change a pet setting"). The one exception is her
  size, each device's own (Kim 2026-12-03: "set aimon's size change into the
  device's setting, rather than whole"): PC `[secretary] size`, phone prefs,
  set on the web page's 이 PC / 이 폰 card.
- Aimon is a pet plus modules (Kim 2026-12-02: "set vim as a module of aimon. in aimon web, i can
  activate/deactivate modules freely"): Vim, 키보드 잠금 (`lock`, `input.c`) and 화면 녹화 (`recorder.c`) so far. A module's switch and settings
  live in `[modules]` and the account document `modules`; a new module or module setting touches `config.c`,
  `zsync.c` (`MOD_KEYS`), `server/Code.js` (`MODULE_DEFAULTS_`), `server/web.html` (`MODS`) and the private PC command menu's 모듈
  submenu (HISTORY section 8, "Add a module"). A module's hotkey works while Vim is off or paused (the keyboard lock too).
- The 달력 tab of Aimon Notes (2026-12-11; Kim: "add calendar tab along to-do and notes ..."): Aimon-only since 2026-12-14, with no
  Google Calendar connection anywhere and no 일정 알림 module (Kim: "this is a public service planned. if there's no way, just remove the
  function"; calendar access is a sensitive Google scope, its verification needs a domain we own and sslip.io cannot be verified: HISTORY
  2026-12-14). Bring it back only with a verified domain. Module key `note_cal` (switch only hides the tab, never the data), server
  `server/Cal.js` (every rule: repeats, reminders), a delete is a tombstone, `calList` is bounded (notes once by id). PC `aimon_cal.c`, phone
  `Cal.java` / `CalView.java`, web `notes.html` `cl*` read the same rows; docs/SERVER.md "달력".
- Aimon Studio (`studio/`, 2026-12-06; Kim: "add Aimon tab on z for professional development where i can create new
  aimons, view aimons, analyze animations"): z's Aimon tab loads `studio/studio.html` from this repository through the
  GitHub API (read-only token; `studio/README.md`), so a push to master changes it within a minute and no z deploy is
  needed. It reads species.json, clips.json, the art and the packs' `.clips` timing as they are: a change to those
  formats or to the checks' limits also updates `studio.html`, and so does a change to what it mirrors: the measures of
  `tools/aimon_anim_check.py` (ghost, off-palette, reference height; bump `CHECK_VER`), the paw-blur rule of
  `tools/aimon_playback_check.py`, `server/Battle.js`'s `fighter`/`simulate`/`MOVES`, `species.schema.json` and the job format of
  the me repo's `tools/chatgpt_images.py`; check with `python -X utf8 studio/ui_test.py` (PASS).
  Its orders (새 아이몬, 작업 지시) start Claude Code sessions in this checkout through z's AI tab (`ai/orders`).
- Species, evolution forms and PvP: docs/SPECIES.md and docs/ANIMATION.md. A skeletal rig (docs/RIG.md) was
  built and rejected (Kim 2026-12-03: "terrible").
  Public species are original designs only. Every clip passes
  `tools/aimon_anim_check.py` (the release runs it); battles are decided
  only by `server/Battle.js` on the server.
- Character size comes from the pipeline, never from asking the image tool: every sheet request edits a
  ruler sheet (`tools/aimon_sheet_canvas.py`), and `tools/aimon_head_scale.py fit` sets one head size in every
  drawing after any art change, `place` lays every seam; the checker fails more than 3 % (docs/ANIMATION.md
  4.10; Kim 2026-12-01). Playback is judged on a traced replay (`tools/aimon_playback_check.py`): no pop at a
  clip change, every drawing on the 60 Hz grid (Kim 2026-12-02: "professional quality").
  Clips end on the hub's own drawing, and `tools/aimon_head_steady.py fix` keeps the head one size from drawing to
  drawing (release fails a step above 3.5 %). A form a player can select must have a pack: one that still fails
  those two checks may ship as `preview` in `assets/species/packs.list` (warnings only) rather than not at all; none does
  now (Dambi and Damkong passed 2026-12-03).
- The web page has its own host since 2026-12-03 (the Oracle VM, Caddy; docs/SERVER.md "The web page"):
  `server/web.html` runs only there (POST `{fn: 'web'}`, `window.AIMON_API` from `tools/build_web.py`); no Apps Script
  anywhere a user waits (Kim 2026-12-04: "if it uses google script, never use that and choose the fastest option"):
  `tools/deploy_server.sh` deploys the server files, the API host and the page to the VM (`tools/deploy_web.sh`) and
  nothing to Apps Script. Speed is a feature: no font, picture or script from another server before the page draws
  (build_web.py hosts them), and the page waits on `poll` rather than asking again on a timer.
- Build after every change (Kim 2026-12-04: "always build program after modification"): `python tools/aimon_swap.py`
  for `Aimon.exe` (it renames the running exe to `Aimon.exe.old`, runs `mingw32-make`, lets Windows check the new exe
  while the old one still shows her, then quits the old one cleanly and starts the new one: she is gone under a second,
  where a kill and a start left her off screen 1-2 minutes, the time Windows takes to check every new build before it
  runs; the make runs `-j<cpus>`: a cold build 41 s, not 5 min 37 s, 2026-12-12) and `python tools/build_web.py` for the page; the phone's APK is CI's (no Android SDK on the PCs). Never kill
  Aimon to restart it.
  It shows only the options of the device it runs on (`PHONE`; Kim 2026-12-03). App icons (launcher, `vim.ico`, web)
  come from the ChatGPT picture `assets/icon/aimon-icon.png` through `tools/aimon_icons.py` (`make icon`).
- The API is on the VM since 2026-12-04 (`web/api/aimon-api.mjs` runs `server/*.js` over a durable store; `proxy` mode forwards to Apps
  Script, `local` serves the store; docs/SERVER.md "The API on the VM"). It is `local` since the cutover of 2026-12-04: the data lives on
  the VM and Apps Script is frozen (`moved:`), so server code goes live through `deploy_web.sh` (run by `deploy_server.sh`). Every client
  (PC, phone, extension, Mac, web page) uses `https://aimon-132-145-120-208.sslip.io/api`. The Google sign-in page is the VM's
  `web/login.html` (`server/Code.js` `A.GOOGLE_CLIENT_ID`, set 2026-12-05; the host checks Google's token); the Apps Script
  page `server-login/` is only the way back, with an empty id (docs/SERVER.md "Google sign-in"). Server code stays Apps Script style and sleep-free in its waits; `tools/api_cutover.py`
  moves the data and back; `node tools/api_vm_test.mjs` is part of the release tests.
- Push = live on both platforms: the phone and the PC update themselves from the release (`update.c` hourly, the phone
  every 15 min on Wi-Fi / 1 h on mobile data, and at once when the relay's release watcher announces a build; a build
  installs an hour after its publish unless the device has 먼저 받기 on; the PC installs when idle).
  The PC's update panel is the web page's 설정 → 이 PC (build, last check, 업데이트 확인), as 설정 → 이 폰 is the phone's.
- Her art shows in its own colours on every device and at every hour: no colour filter or tint over it
  (Kim 2026-12-05: "aimons got yellowish"; the night tint was removed, HISTORY section 6).
- Images (characters, sprites, icons, concept art) come only from ChatGPT
  and Gemini, never drawn in code or SVG (Kim 2026-12-01), not even as guides (the Nyamo
  line's code-drawn guides were removed 2026-12-03 as "mess art").
- Visual work as a whole (animation, motion design, art processing, judging
  how it looks) goes to ChatGPT on chatgpt.com (Kim's Plus account, in Chrome),
  never to Codex's image tool (Kim 2026-12-03: "always generate images using
  chatgpt web instead of codex": Codex burns the shared usage, astra most).
  Claude writes the brief, the code and the measurable checks, never draws,
  redraws or retouches a drawing (Kim 2026-12-03: "let chatgpt do the work, as
  you are terrible at visual work"; "you never do artwork. every artworks are
  chatgpt's"). Read `김성휘/Preferences` in the z wiki (`tools/zwiki.py` in the
  `me` repo) before any art work: it is newer than this file.

## Git

Always push finished work to `master` (the default branch; there is no
`main`). Every push to `master` rebuilds `Aimon.exe` and republishes the
rolling `latest` release (`release.yml`), so build-check before pushing; a push that changes only `*.md`, `docs/` or
`studio/` builds nothing. The repository is still public: going private waits on Actions cost, since then every
minute counts against the account's US$12 monthly allowance (HISTORY.md "The repository goes private").
After changes to bundled secretary assets or defaults, verify the released
executable with a fresh settings file and no external artwork.

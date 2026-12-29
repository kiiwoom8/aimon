# vim mouse: development history and lessons

AI 본부 reads the session event `Local\Aimon.KeyboardLocked`. Hold its handle only during keyboard lock so exit also clears the indication.

Read this before changing the code. It records how the program got to its
current shape, which mistakes were already made and fixed, which behaviour
was changed on purpose, and where to make common changes. It covers every
commit on `master` from `0964d95` (2026-03-02) to `8bca056` (2026-11-03): 126
commits, 112 of them non-merge. It also covers the 7 commits of the unrelated
`bakup` branch (2026-02-10 to 2026-02-23), where the program started. Hashes in
backticks are short commit ids; `git show <hash>` gives the full story, and
most commit bodies explain the measured symptom and the root cause.

User-facing behaviour is documented in `README.md`. The module contract is
`common.h`. This file is about *why* the code looks the way it does.

## 1. How to use this file

- Before a change, read section 5 (rules) and section 6 (decisions not to
  revert) for the area you touch. Most bugs in this history came back in a
  new form after a nearby change, not from new code.
- Use section 8 to find every place a change has to go. A key or setting
  touches up to seven places.
- In the same commit as your change, update this file when you fix a bug with
  a lesson in it, change a key binding or default, or finish a piece of work
  left open in section 7. Add a commit-log row (section 4) for each commit.

## 2. Architecture map

Windows-only C (gnu11) on the Unicode Win32 API, built with MinGW. One
process, one instance (mutex `Local\vim_mouse_single_instance`).

| File | Lines | Responsibility | Names worth knowing |
|---|---|---|---|
| `common.h` | 659 | The contract between modules: `WM_APP_*` messages, `Config` (every setting with its default in a comment), every cross-module function. Read it first. | `Config g_cfg`, `Hotkey`, `KMOD_*`, `ClickList`, `FOCUS_*` |
| `labelbox.h` | 95 | Where a label box goes: at its element's top-left corner, inside the monitor, and clear of the boxes already placed (`labels_apart`). Pure geometry shared by `hint.c` and `tools/hint_check.c`, so the checker reports the boxes the overlay draws. | `labelbox_natural`, `labelbox_apart`, `LABEL_PLACE_TRIES` |
| `popupkind.h` | 79 | Whether an owned window above the foreground window counts as an open menu (`popup_open` in `input.c`): pure, so `tools/popup_test.c` checks it in CI. | `popup_kind`, `popup_kind_needs_capture`, `PK_MENU`, `PK_FURNITURE` |
| `latescroll.h` | 142 | The rules for a scroll key without Alt that typed while the focus was not known (2026-12-25): which presses wait for the focus answer and what the answer makes of them (`late_answer` in `input.c`), and when the notice that names Alt shows. Pure, so `tools/latescroll_test.c` checks it in CI. | `ls_end`, `ls_resume`, `ls_press`, `ls_decide`, `bn_press`, `bn_held`, `bn_answer`, `bn_take` |
| `keyhold.h` | 138 | Keys without Alt kept from the app while the focus is being asked for (2026-12-25): the queue of up to 8 presses, what ends the wait (act or type), and the shut gate after a time limit. Pure; `input.c` does the hold and the replay (`hold_start`, `hold_more`, `keys_replay`, `keys_act`). | `kh_push`, `kh_decide`, `kh_replayed`, `kh_gate_open`, `kh_next`, `KH_MS` |
| `autoalt.h` | 299 | Auto Alt (2026-12-26): which spots scroll without Alt although their focus is not known, what teaches and forgets one, and the verdict of the probe after a bare scroll. Pure; `tools/autoalt_test.c` checks it in CI, `tools/autoalt_input_test.c` checks `input.c` with it. | `aa_manual`, `aa_bare`, `aa_held`, `aa_forget`, `aa_drop`, `aa_probe`, `aa_force` |
| `scrollpick.h` | 263 | Which area a redirected wheel or top / bottom jump goes to when the pointer is over nothing that scrolls that way (`uia.c` `scroll_area_answer`, `scroll_end_pick`). Also which child window passes for a scroll bar, for the windows UI Automation gives no area for (`sp_bar_kind`), and whether a standard bar has more than one page to scroll (`sp_range_scrolls`). Pure. | `scrollpick_choose`, `SP_SIDE_REACH`, `SP_DOMINANT_PCT`, `sp_bar_kind`, `SP_BAR_MAX_96`, `sp_range_scrolls` |
| `scrollmark.c` | 308 | The thin frame flashed around the area a scroll was redirected to: one layered click-through no-activate window on the UI thread (`[mouse] scroll_frame`). No UI Automation, no `SendMessage`. | `scrollmark_post`, `scrollmark_on_msg`, `SM_QUIET_MS` |
| `main.c` | 1054 | Entry point, single instance (waits for the old instance after an update), DPI awareness, main window and message routing, settings-file watcher thread, logging, startup and shutdown order, leaving the job of the program that started it, the run record (how the last run ended) and the crash filter (phase 27). | `main`, `main_wnd_proc`, `app_log`, `log_always`, `app_reload_config`, `app_config_written`, `watch_thread_proc`, `dpi_for_monitor`, `leave_starters_job`, `started_by_explorer`, `run_record_start`, `run_record_clear`, `crash_filter`, `crash_note_thread` |
| `aimon_alarm_trace.c` | 312 | The alarms' trail for the morning after (2026-12-27): one line per step in `%LOCALAPPDATA%\Aimon\alarm-trace.log`, queued by any thread and written by one of its own; the default output's volume once a ring sounds. Read by `tools/alarm_trace.py`; docs/SERVER.md "알람". | `alarm_trace`, `alarm_trace_volume`, `alarm_trace_power`, `alarm_trace_flush` |
| `stuck.c` | 426 | Where a hung thread of another Aimon process is, as one line read from outside (ReadProcessMemory): the instruction it stopped at and the return addresses found on its stack, each as module!function+offset (our exe from its COFF symbol table, also under `.old` after a swap; a DLL from its nearest export). The guard takes it before it ends a hung run; `tools/stuck_test.c` checks it. | `stuck_where`, `symbol_at`, `export_at`, `after_call` |
| `config.c` | 2450 | `vim.ini` location (exe folder or `%APPDATA%\vim mouse`), defaults, parsing, warnings, key-name parsing and formatting, default-file template, text-shortcut table (locked) and the `[shortcuts]` rewrite, import and export. | `config_set_defaults`, `config_load`, `config_path`, `process_general` / `process_mouse` / `process_hints`, `apply_*`, `build_default_ini`, `read_text_file`, `shortcuts_save`, `parse_key`, `parse_hotkey`, `parse_clock` |
| `input.c` | 3960 | The single keyboard dispatcher: `WH_KEYBOARD_LL` hook, hotkeys, mouse mode, Alt and bare keys, text-shortcut capture, keyboard lock, Alt withholding for menus, movement and scroll thread, scroll-to-end glides, mode indicator, session and power handling, hook-loss detection, keeping the CapsLock state off, telling the hints about page actions, hiding the pointer outside mouse mode (`WH_MOUSE_LL` hook, pointer thread), putting it back after a hint click, blocking a touch at the screen's top (`touch_top`), the `0 0` jump to the middle of the screen, `Esc` leaving a text field (`esc_unfocus`: armed at the press, sent to the focus worker at the release), a held `j k u d` leaving it (`hold_unfocus`: armed at the press, `OWN_HOLD` holds its repeats back, the scroll starts from the worker's answer), an Alt key of ours leaving it (`alt_unfocus`: the Alt keys at once, the hint hotkey once `hint.c` reports the hints done). | `kb_proc`, `handle_key` / `handle_down` / `handle_up`, `handle_hotkeys`, `binding_action`, `alt_key_action`, `apply_action_down`, `bare_key_ok`, `popup_open`, `alt_should_withhold`, `scroll_press`, `scroll_end_press`, `scroll_end_shift_up`, `movement_thread`, `raw_input_check`, `replace_hook`, `reset_key_state`, `caps_check`, `page_acted_at`, `ptr_update`, `mouse_proc`, `touch_message`, `touch_edge_back`, `touch_raw_check`, `own_move`, `center_key_down`, `alt_center_down`, `center_pointer`, `tap_defer`, `tap_answer`, `unfocus_key_down`, `unfocus_cancel`, `hold_key_down`, `hold_repeat`, `hold_key_up`, `hold_answer`, `hold_cancel`, `alt_unfocus`, `input_thread_proc` |
| `hint.c` | 4462 | The click-hint overlay on the UI thread: element mode (prefix-free labels), grid mode with subgrid, the status bar, queued keys during a scan, prescan adoption, the wait for a browser to catch up (started by the action itself, hints open or not; the scan starts on its first flush where the browser does not animate), live refresh merging, the watch on a browser page still loading (status "Page loading", content reports, one relabel) and on what a page adds while the hints are open (`scan_watch`: the refresh starts on the report), monitor cycling, the grid key, clicks held back until Shift and Ctrl are up, the end of the hints reported to the focus worker (`alt_unfocus`). | `hint_open`, `hint_prepare`, `hint_page_acted`, `hint_flush_done`, `hint_on_elements`, `hint_on_key`, `hint_hotkey_again`, `start_scan`, `begin_scan`, `settle_poke`, `settle_arm`, `settle_begin`, `settle_rebase`, `settle_step`, `settle_answered`, `settle_done`, `settle_early_start`, `settle_blocks`, `scroll_event_proc`, `load_note`, `load_watch`, `content_watch`, `page_watch`, `load_event_proc`, `load_content_in`, `refresh_for_content`, `refresh_answered`, `planned_prefix`, `relabel_all`, `scan_ready`, `adopt_prescan`, `finalize_scan`, `merge_scan`, `alloc_labels`, `replay_queue`, `paint_overlay`, `act_at`, `click_when_free`, `toggle_view`, `place_labels` |
| `uia.c` | 7743 | UI Automation through hand-declared COM vtables. Five MTA workers: the element scan (one thread plus 8 helpers, which search a classic window's parts at the same time; browser windows get a second condition that adds keyboard-focusable elements), the page flush (a hit test on a thread of its own, so a scan never delays it; while the hints are open it also hit tests the watched page through MSAA every 30 ms, `uia_flush_page`), the scroll-target cache, the `g g` / `Shift+g` scroll to the top / bottom and the focus classifier for bare keys (which also moves the focus from a text field to the page on `Esc`, a held `j k u d` and our Alt keys). All engines are created under one lock. | `uia_worker`, `uia_helper`, `scan_root_item`, `scan_split_item`, `scan_titlebar_item`, `scan_window_finish`, `scan_filter`, `scan_window_uia`, `add_unlisted_windows`, `scan_web_window`, `focusable_left_out`, `label_stand_in`, `scan_layout`, `rescue_offscreen`, `filter_containers`, `cover_overlays`, `scan_reject`, `detail_flush`, `click_grid_build`, `slow_check`, `lazy_tree_window`, `uia_chromium_window`, `uia_browser_window`, `uia_page_point`, `page_busy`, `msaa_state`, `uia_flush`, `flush_worker`, `flush_at`, `engine_lock`, `uia_engine_init`, `scroll_worker`, `uia_scroll_aim`, `scroll_end_worker`, `scroll_end_at`, `uia_scroll_end`, `focus_worker`, `focus_classify`, `uia_focus_wait`, `uia_focus_leave_down`, `uia_focus_leave_hold`, `uia_focus_leave_result`, `uia_focus_leave_alt`, `uia_focus_leave_hint`, `uia_focus_leave_hint_done`, `leave_step`, `leave_erase`, `leave_look`, `leave_act`, `leave_page_document`, `leave_tree_document`, `browser_process`, `tree_page_loading`, `no_page_window`, `uia_note_pinch`, `pinch_listed`, `pinch_zoomed`, `pinch_refresh`, `pinch_scan`, `page_window_rect` |
| `tray.c` | 1456 | Tray icon and menu (with the "Schedule shutdown" submenu), balloons, the help window (balanced columns), start-with-Windows Run value and its repair. | `tray_init`, `show_menu`, `append_shutdown_menu`, `tray_on_command`, `build_help_rows`, `help_layout`, `startup_enabled`, `startup_repair`, `run_value_path` |
| `snippet.c` | 1031 | Text-shortcut editor window (tray, "Text shortcuts..."), import and export, and inserting a shortcut's text by clipboard paste (saved and restored) or by typing. | `snippet_editor_open`, `snippet_editor_refresh`, `first_key_taken`, `snippet_insert`, `save_clipboard`, `restore_clipboard`, `paste_text` |
| `update.c` | 483 | Self-update (tray, "Update to latest version"): WinINet download of the latest release's `vim.exe` on a worker, byte comparison with the running exe, rename-then-restart with `--updated`, startup cleanup of `<exe>.old` / `<exe>.new`. | `update_start`, `update_worker`, `download`, `check_download`, `update_on_done`, `install_and_restart`, `update_wait_for_old`, `update_cleanup` |
| `tailmon_core.c`, `tailmon_core.h` | 3068, 354 | Tailmon's portable core (plain C99, no Windows): the whole brain (mood, roles, weighted routine choice, bridges and sequences, the state machine, pointer reactions, commands, hints, farewell), anchor clamping, the choice of picture per refresh, and the VTM3 `motion.bin` player with LZMS as a host callback. All state in one `TmCore`. Also built by the z Android app (NDK), so it includes no other v header except the asset table. The header's comment block is the contract (units, call order, threads, pixel format, frame indices, state JSON, `tm_core_leave` / `tm_core_arrive`). | `tm_core_init`, `tm_core_tick`, `TmFrame`, `TmPlatform`, `tm_core_load_motion`, `tm_motion_paint`, `tm_core_save_state`, `tm_core_load_state`, `tm_core_leave`, `tm_core_arrive` |
| `zsync.c` | 546 | Tailmon's shortcut slots 1-9 shared through the z database (`settings/v-shortcuts`) when the z device key is on the PC: per-slot three-way merge against the last synced copy in the registry, WinINet POST to z's Apps Script on a worker thread, a small JSON reader and writer. | `zsync_start`, `zsync_on_timer`, `zsync_worker`, `zsync_config_changed`, `zsync_on_done`, `zpost`, `jfind`, `jstr` |
| `tailmon_presence.c` | 989 | Tailmon on one device at a time across the owner's PCs and the Android phone: the z document `tailmon/presence` (owner, lease, state) through `tailmonClaim`/`tailmonSend`/`tailmonRenew`/`tailmonGet` and a `dbWait` long poll. Claims when this PC is used after idle / on unlock / resume; renews while it holds her; hides her (`secretary_presence_leave`) when another device has her and arrives her (`secretary_presence_arrive`) when she comes back. HTTP on worker threads, results on the UI thread. Protocol: `docs/tailmon-presence.md`. | `tailmon_presence_start`, `tailmon_presence_on_timer`, `tailmon_presence_event`, `tailmon_presence_send`, `tailmon_presence_on_done`, `cmd_worker`, `wait_worker`, `poll_worker`, `apply_doc`, `wait_post`, `zpost` |
| `shutdown.c` | 1137 | Scheduled shutdown (tray "Schedule shutdown", `shutdown_at`): a one-off from the tray and the next `shutdown_at` day, whichever is first, on wall-clock UTC; one thread timer; the countdown window (Cancel, 10 more minutes, Shut down now); the "At a time or after..." window; `ExitWindowsEx`. Skips a shutdown the computer slept through. | `sd_check`, `next_due`, `clock_next`, `daily_consume`, `schedule_once`, `power_off`, `missed`, `countdown_open`, `parse_when`, `shutdown_next` |
| `touchpad.c` | 366 | The touchpad stays on (`touchpad_off = 0`, the default since 2026-12-08); `touchpad_hotkey`, Alt+T, turns it off while vim mouse runs, not paused and the keyboard not locked, and on again (with `touchpad_off = 1` the other way round, phase 26); back on when paused, locked, quit or the setting changes; after a wake, on and off again (phase 21). Reads the state with `SPI_GETTOUCHPADPARAMETERS`, switches it with an injected Ctrl+Win+F24 once no modifier is held, checks the result on a thread timer (phase 13). Each press, a switch that cannot happen or did not take, and a swipe on the touchpad Alt+T turned off (raw input, page 0x0D usage 0x05) say so in a notice. | `touchpad_update`, `touchpad_toggle`, `touchpad_stop`, `set_goal`, `step`, `tp_state`, `press_toggle`, `raw_follow` |
| `notice.c` | 800 | State notices (2026-12-08): one layered, click-through, top-most card at the bottom of the screen in front that says what a key switched and which key switches it back (`notices`). Any thread posts `WM_APP_NOTICE` (`notice_post`; the hook only posts); the UI thread builds the words from the settings in use, draws with GDI+ (key caps from `[...]` in the text table) and fades it. Pause, lock and the Vim module come from `WM_APP_STATE_CHANGED` (`notice_state_changed`). `tools/notice_preview.c` draws every notice to PNG and fails on a cut card. | `notice_post`, `notice_show`, `notice_words`, `render`, `notice_state_changed` |
| `zoom.c` | 485 | `Alt+=` / `Alt+-` (and `=` / `-` in mouse mode): a two-finger touch pinch around the pointer while the key is held (phase 19). Touch injection declared by hand (`VmTouchInfo`, size checked at compile time) and loaded with `GetProcAddress`; one thread of its own; puts the pointer back after each grip. | `zoom_press`, `zoom_release`, `zoom_cancel`, `zoom_thread`, `pinch`, `grip_place`, `grip_span`, `touch_send`, `pointer_back` |
| `snip.c` | 1330 | The screen snipping tool, the record module's second tool (`snip_hotkey` Ctrl+Alt+S, the 캡처 row of the recorder's menu and the tray's 화면 녹화 submenu): a frozen picture of the whole virtual desktop under one topmost dimmed overlay, a toolbar (사각형 / 자유형 / 창 / 전체 화면, Esc), a worker that crops, masks the lasso, writes the PNG and builds CF_DIB + `PNG`; the card with 열기 / 폴더 (or 폰으로 보내기). Closes itself on Esc, right click, lost focus, a display change, a lock, 2 min idle |
| `recorder.c` | 1545 | The screen recording module (`[modules] record`, `record_hotkey` Ctrl+Alt+R): the choice menu (screen / the window in front / only Tailmon), the REC indicator (left out of captures with `WDA_EXCLUDEFROMCAPTURE`), the capture thread (DXGI Desktop Duplication, GDI fallback, `PrintWindow` for a window behind others, Tailmon's own pictures from `secretary.c` `present` for aimon mode), Media Foundation's sink writer (H.264 + AAC in an MP4) and the WASAPI loopback thread, all declared by hand and loaded at run time. | `recorder_hotkey`, `recorder_start`, `capture_thread`, `grab`, `dup_open`, `dup_grab`, `writer_open`, `audio_open`, `audio_thread`, `recorder_pet_frame`, `recorder_on_done` |
| `version.h` | 12 | The one place to bump the version (numbers and both strings). | `VIM_VERSION_*` |
| `vim.rc`, `vim.manifest`, `vim.ico` | | Resources: icon, manifest (Common Controls v6, per-monitor DPI, supported OS), version info. `vim.ico` is written by `tools/aimon_icons.py` from the ChatGPT picture `assets/icon/aimon-icon.png` and committed. | |
| `vim.uiaccess.manifest`, `tools/uiaccess_setup.ps1` | | The UIAccess build (`make uiaccess`): the manifest with `uiAccess="true"`, and the script that signs the exe with a certificate made on the machine, trusts it, installs the exe under Program Files and restarts vim mouse (phase 11). | `app_has_uiaccess` |
| `tools/uia_probe.c` | 320 | Console tool: lists what the scan finds on the monitor under the cursor (`-v` for every target, `-d` for every element of the active window with what became of it, as `log = 2`; `-n` runs, `-w` seconds before each, `-o` file). Read-only. `make probe`. | |
| `tools/focus_probe.c` | 384 | Console tool: what the keys without Alt would decide (text field, no text field, unknown) for every element that can take the keyboard focus in each visible window, through `uia.c`'s own `focus_element_kind` (`-v` one line per element, `-o` file, `hwnd <hex>` one window). `tree <class prefix>` lists the child windows, focus and caret of every window of a class, `watch <seconds>` the front window's focus window and caret as they change (window functions only). Read-only: no input, no focus change. `make focusprobe`. | |
| `tools/hint_check.c`, `tools/hint_check.mjs` | 1941, 804 | Compares Chrome's DOM clickables (over CDP) with the real scan and reports misses with the drop reason. `make check`, then `node tools/hint_check.mjs [url ...]`. | `g_scan_debug` hook in `uia.c` |
| `tools/ax_sim/` | 364 | Linux check of the element filters: Chromium's real tree for a mock page (headful, AT-SPI) run through `uia.c`'s own `filter_containers`, `cover_overlays`, `rescue_pick` and `target_add`, plus a copy of the focusable-only test. `tools/ax_sim/run.sh <page> [steps]`, `OLD=<rev>` diffs against an older `uia.c`, `INPUT=<file>` replays a saved input (one written from a Windows scan: `pages/google_menu_win.txt`). | `run.sh`, `mk.py`, `conv.py`, `pages/` |
| `tools/late_probe.c`, `tools/late_probe.mjs` | 236, 223 | What a page that is in reports when it adds, shows or moves content: the element's arrival in UI Automation (polled every 10 ms) against the page's own change and every WinEvent of the browser on its page window, optionally with an MSAA hit test every few ms (`--flush`). `--open` is the live test of `scan_watch` through `vim_post` (`--lead=ms` changes the page before the open; with `log = 2` it prints the open's `vim.log` lines in ms from the change). `make lateprobe`, then `node tools/late_probe.mjs`. | |
| `tools/load_probe.c`, `tools/load_probe.mjs`, `tools/vim_post.c` | 117, 118, 130 | How a Chromium page reports its loading: slow local pages (streamed, a slow image, a slow first byte) in a temporary Chrome driven over CDP, with `uia.c`'s `page_busy` and the events `hint.c`'s page watch takes printed against the navigation. `--open` also opens and closes the running vim mouse's hints by message (`vim_post`, which can bring a window to the front and give it back) for a live test with `log = 1`; `vim_post notes` opens or closes the 메모 panel; `vim_post notice <n>` shows state notice n (`NOTICE_*`) and changes nothing else. `make loadprobe`, then `node tools/load_probe.mjs [stream,slowimg,ttfb] [--open]`. | |
| `visscan.h` | 239 | What in a window's picture looks like something to click (icons, pictures, lines of text) as boxes, for `uia.c`'s picture scan of apps that tell UI Automation next to nothing. Pure, so `tools/visscan_test.c` checks it in CI. | `vs_find`, `VS_EDGE_MIN`, `VS_RULE_PX`, `VS_JOIN_X` |
| `tools/visscan_test.c` | 187 | Console check of `visscan.h` on drawn pictures with known answers (16 checks; CI runs it on Linux). `make visscan-test`. | |
| `tools/popup_test.c` | 151 | Console check of `popupkind.h` (23 cases; CI runs it on Linux) and, with `--live [pid]`, every owned popup of a running process with its styles and the verdict. Read-only. `make popup-test`. | |
| `tools/latescroll_test.c` | 122 | Console check of `latescroll.h` (44 checks; CI runs it on Linux): the answer decides, another key, a modifier or another path of the same key ends it, the notice's pair and hold, once per process. `make latescroll-test`. | |
| `tools/keyhold_test.c`, `tools/keyhold_input_test.c` | 123, 304 | Console checks of `keyhold.h` (the rules) and of the hold and replay through `input.c`'s own handlers with the focus answer stubbed. `make keyhold-test`; CI runs the rule test. | |
| `tools/scrollpick_test.c` | 222 | Console check of `scrollpick.h` on made layouts (51 checks; CI runs it). `make scrollpick-test`. | |
| `tools/scrollstop_test.c` | 164 | Console check of the scroll stream itself: `input.c`'s movement thread run for real with `SendInput` kept (nothing reaches Windows), 18 checks on when the wheel starts and stops: a let-go key stops within a frame, a tap's notch is out in 0.1 s, no coast or ease-out. It measures time: by hand on an idle PC, not in CI. `make scrollstop-test`. | |
| `tools/scroll_probe.c` | 372 | Console tool: the scroll areas of each visible window (UI Automation, else the child-window fallback, marked `W`) and what `scrollpick_choose` picks from 5 points. No input, no window messaged. `hwnd <hex> [hidden]`, `-o` file. `make scrollprobe`. | |
| `tools/replay_probe.c` | 436 | Console tool: whether keys a low-level hook held and sent again reach a window before the key that came after them (what `keys_replay` rests on), with its own hook on its own thread and its own window (F13 / F14), only after 30 s without input; it stops at the first real key. Exit 0 = every round in order, 1 = some not, 2 = not measured. `make replayprobe`. | |
| `tools/shutdown_test.c` | 459 | Console check of `shutdown.c` with a fake clock and a fake `ExitWindowsEx` (never shuts down): typed times, `vim.ini` values, daylight saving, sleep, late wake, the one-off against `shutdown_at`. `make shutdown-test`; runs on Windows or under Wine. | |
| `tools/snip_test.c` | 750 | Console check of `snip.c` over a made picture and a hidden overlay window (no screen read, no clipboard, no Pictures folder): the lasso mask, the four modes through the overlay's own mouse and key handling, the worker's crop, mask, CF_DIB and PNG, every way the overlay closes, the card; `mingw32-make snip-test`, `snip-preview` saves the overlay as PNGs in both themes |
| `tools/record_test.c` | 132 | Console check of `recorder.c` alone (stubs for the rest): `record_test <screen|window|aimon> <seconds> [folder] [fps] [noaudio]`, `REC_REPEAT=n` for warm starts; prints the recorder's timing lines; check the MP4 with ffprobe. `make record-test` (CI builds it). | |
| `tools/aimon_icons.py` | 110 | Every app icon from `assets/icon/aimon-icon.png` (ChatGPT, 2026-12-03): the Android adaptive launcher icon, `vim.ico` (16-256, rounded square), `web/static/` (favicon, touch, manifest icons). `make icon`. Replaced the code-drawn `tools/make_icon.c`. | |
| `tools/build_web.py`, `tools/deploy_web.sh`, `web/` | 80, 40 | The web page's own host (docs/SERVER.md "The web page"): `server/web.html` built into a static page, copied to the Oracle VM (Caddy, `web/Caddyfile`, `web/vm_setup.sh`), live check by SHA-256; `deploy_server.sh` runs it after the API. | |

### Threads and how modules talk

| Thread | Owner | Does |
|---|---|---|
| Main / UI | `main.c` | Message loop; the overlay (`hint.c`), tray and help (`tray.c`), editor (`snippet.c`), the scheduled shutdown's timer and windows (`shutdown.c`), the touchpad switch (`touchpad.c`). Everything that touches windows we own. Every `WM_APP_*` message in `common.h` lands here, and so do Chromium's scroll reports (`EVENT_SYSTEM_SCROLLINGSTART`/`END`, an out-of-context WinEvent hook in `hint.c`). |
| Input (highest priority) | `input.c` `input_thread_proc` | Installs the low-level hook (`kb_proc`), WinEvent focus hooks, raw keyboard input (hook-loss check) and the power/session window; owns the mode indicator window. |
| Pinch zoom | `zoom.c` `zoom_thread` | Started and stopped with the input thread. Waits for a zoom key's press (`zoom_press`), then injects the two touch contacts every 8 ms until the release (`ZOOM_FRAME_MS`, the 1 ms timer only while a pinch runs). |
| Pointer | `input.c` `ptr_thread_proc` | `hide_pointer`: swaps the system cursors for blank ones and back (`SetSystemCursor`, `SPI_SETCURSORS`) when the input thread signals. |
| Movement | `input.c` `movement_thread` | Pointer movement, scroll streams, glides. Ticks on a high-resolution waitable timer (1 ms). Polls `uia_scroll_aim` (never waits) and calls `uia_scroll_end`; moves the mode indicator with each pointer move (`indicator_moved`). |
| UIA scan + 8 helpers | `uia.c` `uia_worker`, `uia_helper` | Scans windows in parallel (a classic window's parts too: one queue of work items per scan), merges in completion order, posts cumulative `ClickList`s to the main window (`WM_APP_ELEMENTS`). |
| UIA scroll worker | `uia.c` `scroll_worker` | Per-window cache (8 windows, LRU) of scrollable areas for Alt and bare scrolling, kept warm after a press. |
| UIA scroll-end worker | `uia.c` `scroll_end_worker` | `Shift+g`: `ScrollPattern.SetScrollPercent` to 100 on the scrollable area at a point. Started on first use. |
| UIA focus worker | `uia.c` `focus_worker` | Decides whether the focus is in a text field, after focus and foreground events and polls; the hook reads the cached answer. On `Esc` (`esc_unfocus`) looks at the field at the press and moves the focus to the page after the release; for a held `j k u d` (`hold_unfocus`) looks once the key has been held long enough, takes the typed letter back and moves the focus. For an Alt key of ours (`alt_unfocus`) looks at the press and moves the focus right away; for the hint hotkey keeps the focused element and moves the focus once the hints are done, only if that element still has it. |
| Settings watcher | `main.c` `watch_thread_proc` | Notices `vim.ini` changes and posts `WM_APP_RELOAD_CONFIG`. |
| Update download (on demand) | `update.c` `update_worker` | Downloads `<exe>.new`, compares it with the running exe, posts `WM_APP_UPDATE_DONE`. The swap and restart run on the main thread. |

Flow of a hint open: Alt goes down, so the hook posts
`WM_APP_HINT_PREPARE(1)` and the overlay starts a prescan (`e9f57b1`). The F
key completes the hotkey, so the hook turns key capture on itself and posts
`WM_APP_HINT_OPEN`. The overlay adopts the running scan, and `uia.c` posts
partial and final `ClickList`s. Typed keys arrive as `WM_APP_HINT_KEY`; the
overlay clicks through `mouse_click_at`. Every scroll, click or back /
forward of ours posts `WM_APP_PAGE_ACTED` (once per burst), and a Chromium
window's own scroll report arrives through the WinEvent hook: either starts
the wait for that page to catch up right then (`settle_poke`), hints open
or not, and when it ends the scan runs ahead of the hotkey (`scan_ahead`,
`ahead_start`), so an open that follows adopts a finished scan and shows
its labels at once. A foreground change runs the scan ahead too; a focus
change in the front window or keys that reached the app drop it.

Invariants stated in `common.h` and enforced by history:
- `g_cfg` is written only by the main thread (load and reload); other threads
  only read it.
- UI Automation never runs on the UI thread. Querying our own windows from
  there can deadlock.
- The hook is the only keyboard dispatcher. The old `RegisterHotKey` approach
  (`0964d95`) is gone; every hotkey is matched inside `kb_proc`.
- Shutdown order in `main_wnd_proc` `WM_DESTROY`: watcher, editor, scheduled
  shutdown (`shutdown_stop`), hints, **`input_stop` before `uia_stop`**
  (`4dda943`), the touchpad back on (`touchpad_stop`, after `input_stop` so
  its wait for the quit hotkey's keys blocks no hook), then tray.

## 3. Timeline by phase

### Prehistory: `m.c` on branch `bakup` (2026-02-10 to 2026-02-23)
`37fc028` `b07d5c9` `c3be97f` `8bf3184` `23758b6` `59b091c` `cbdaf8c`

- A separate history with no common ancestor with `master` (fetch it with
  `git fetch origin bakup`). `m.c` grew from 178 lines: CapsLock-on mouse
  movement, then drag (`b07d5c9`) and acceleration (`8bf3184`).
- Three fixes there are the first appearance of problems this history keeps
  meeting. `c3be97f` "fix capslock key misdirection": key-up now *always*
  clears the internal key flags so they cannot get stuck, and drag starts
  only when CapsLock is on. `23758b6` "fix slight movement after release":
  when an axis goes idle, clear its velocity and fractional accumulator, or
  smoothing makes the pointer coast. `cbdaf8c` "not working intermittently":
  a message-only window receives `WM_POWERBROADCAST`, and on resume the hook
  is uninstalled and reinstalled and motion state is reset.
- `0964d95` restarted the history as `vim.c`. Its `.gitignore`, `Makefile`
  and `README.md` are the `bakup` files (the README still names `m.c` and
  `mouse_control_windows.exe`).

### Phase 0: the original single-file program (2026-03-02 to 2026-04-10)
`0964d95` `c03c5e8` `0212997` `8f5d19c`

- One console program, `vim.c` (~1460 lines), with a Makefile and a short
  README. CapsLock *state* meant mouse mode, `hjkl` moved the pointer
  (500 to 1500 px/s over 0.65 s), a fixed 160 x 80 grid overlay opened on
  `Shift+F` through `RegisterHotKey`, and `Ctrl+Alt+Q` quit.
- `c03c5e8` added a watchdog thread that reinstalled a missing hook and
  restarted a dead movement thread. `0212997` added a suspended state on
  session lock and reset motion after long time gaps (sleep or resume).
- `8f5d19c` moved the hint hotkey from `Shift+F` to `Alt+F` "for vim
  compatibility". `Alt+F` has been the hint hotkey since.

### Phase 1: usability overhaul and module split (2026-10-23)
`a267a1e` `0f692d4` `3217713` `fe00e2b` `0ebf562`, merges `a89f753` `8126570`

- `a267a1e` wrote the module contract (`common.h`) and a redesign spec
  (`SPEC.md`) first. Parallel agents then built `hint.c` (`0f692d4`),
  `main.c` and `tray.c` (`3217713`), `input.c` (`fe00e2b`) and `config.c` in
  separate worktrees, merged into branch `usability-overhaul`.
- `0ebf562` integrated the modules with review fixes, deleted `vim.c` and
  `SPEC.md`, and ignored `vim.ini` and `vim.log`. Notable fixes there: the
  hint hotkey is inactive while paused, pausing closes the hints, Esc drops
  key capture inside the hook as a failsafe, and the indicator repaints only
  when it moves or changes.
- Outcome: the contract-first split worked. `common.h` is still the place
  where module boundaries are written down.

### Phase 2: clickable-element hints through UI Automation (2026-10-23 to 2026-10-27)
`43063d0` `64a5805` `c5e5472` `f6cb7d4` `0bb6577` `52e952a` `92bf572` `af50fc5` `72e0cbb`

- `43063d0` extended the contract and `64a5805` added `uia.c`: an MTA worker
  with hand-declared COM vtables (MinGW.org ships no UIAutomation headers).
  It skips covered and cloaked windows, drops occluded elements, scrollbar
  parts, containers and duplicates, and pokes each new foreground window so
  Chromium, Electron and Firefox build their accessibility tree before the
  first scan. `hint.c` gained element mode with Vimium-style prefix-free
  labels and keys queued during the scan. The grid became the fallback.
- `c5e5472`: menus close as soon as they see Alt go down, so while a popup is
  open (or the hints capture keys) the left Alt is withheld and replayed when
  needed.
- `f6cb7d4` made it fast: cheap tests first, parallel window scans, a
  persistent back buffer (opening went from 15 to 50 ms down to ~5 ms), and
  a skip list for slow apps. Movement and scrolling got faster too.
- Accuracy work, driven by real pages: `52e952a` (Google's duplicated inner
  targets), then the measurement tool `92bf572` (`hint_check`), then
  `af50fc5` and `72e0cbb` (actionable cards, clipping to the page Document,
  which list items count as wrappers).

### Phase 3: release pipeline and packaging (2026-10-24 to 2026-10-29)
`60df0e5` (PR merged as `08abd50`) `673be4c` `394b361` `8d7fcde` `4114c5f`

- `60df0e5`: `release.yml` publishes `vim.exe` to a rolling "latest" release
  on every push to `master` and on `v*` tags; `build.bat` builds by
  double-click. It also removed a duplicate `g_cfg` definition that GCC 10+
  refuses to link (`-fno-common`).
- `673be4c`: MSYS2 dropped `mingw-w64-i686-make`, so the release now
  cross-compiles the 32-bit exe on Ubuntu with `gcc-mingw-w64-i686`.
- `394b361`: manifest, version info (`version.h`), embedded icon, and
  `build.yml`, which builds 32-bit and 64-bit with `-Werror` on every branch
  except `master`. `8d7fcde` and `4114c5f` store the large icon sizes as PNG
  (313 KB down to 45 KB).

### Phase 4: Alt scrolling, text shortcuts, keyboard lock (2026-10-28 to 2026-10-29)
`09b7fdb` `f90c515` `5b3d7e4` `faf5234` `54c5551`

- `09b7fdb`: `Alt+hjkl` scrolls anywhere and `Alt+u/d` scrolls fast, reusing
  the mouse-mode keys and the scroll thread. Text shortcuts work by holding
  Alt, typing an abbreviation and releasing Alt; they live in `[shortcuts]`
  and get an editor (`snippet.c`).
- `f90c515`: `Ctrl+Alt+L` keyboard lock; the hook tracks the swallowed
  modifiers itself.
- `5b3d7e4`: Alt scrolling targets the nearest scrollable area through UI
  Automation, and text shortcuts are pasted through the clipboard instead of
  typed. `faf5234`: import and export in the editor. `54c5551`: a MinGW.org
  header gap.

### Phase 5: exact, smooth and fast (2026-10-29)
`56c6e10` `25e734f` `fcdc742` `e9f57b1` `267ab08` `1e8677d` `3615694` `b54285f` `aad1eaa` `7d5de41`

- Measured and fixed: pointer speed was 0.57x to 1.79x of the setting
  (`56c6e10`); one slow window held back every other window's labels
  (`25e734f`); every Alt scroll searched the whole window first (`fcdc742`);
  the scan now starts when Alt goes down (`e9f57b1`, ~4 ms to labels instead
  of 50 to 110 ms).
- Scrolling became a per-frame velocity stream (`3615694`). Scroll-to-end was
  added as `Alt+u u` / `Alt+d d` (`b54285f`) and then made to glide
  (`aad1eaa`). The container filter stopped comparing every pair (`7d5de41`).
- Side effects fixed within the phase: `267ab08` (prescan timing lost
  labels) and `1e8677d` (second hotkey press rescans).

### Phase 6: hardening and review fixes (2026-10-29)
`e04d6a0` `4dda943` `4b04fd5` `80970eb` `4dcbc6f` `6cf94df` `21aa24e` `2eebd25` `4955523` `f0da5fd` `348a968` `729e682` `e987c6a`

- Work done largely by parallel agents in worktrees, merged into
  `element-hints` (merges `8abb770` `cf1fcbf` `e583902` `c4617c9` `8fb609e`
  `8abcd74`). `4dcbc6f` had to gitignore `.claude/worktrees/`.
- Environment robustness: read-only exe folder, settings encodings, Run
  value repair, hook loss, RDP disconnect, quit order, clipboard limits.
- Real-app robustness: Explorer (`348a968`) and Teams (`729e682`, `e987c6a`).

### Phase 7: live hints, bare keys, `g g` (2026-10-30)
`8b0a194` `b9a8d6f` `b474c89` `e51fecb` `27e5efe` `da32599` `7855485` `5ea3a61` `6622ce0` `ba62724` `37b210c` `1c0a83b` `ee4f7fb` `33a979f` `515eb02` `443b135` `17d27bc` `a7a6d9f` `d53e87d` `b7871de` `03cb03e` `1b6a156` `1514be3`, merges `0979ae1` `40657d6` `30f7f62` `735de23`

- `8b0a194`: labels stay current while the overlay is open (`scan_refresh`).
- `b474c89`: **bare keys**. Outside text fields `f h j k l u d , .` work
  without Alt, using a new UIA focus worker. `Alt+h` / `Alt+l` became back
  and forward.
- `e51fecb`: the grid never opens by itself any more.
- The new focus worker broke hint startup about one start in three
  (`27e5efe`), and bare keys were unreliable (`da32599`, `7855485`,
  `5ea3a61`); all three were fixed the same day.
- `6622ce0`: scroll-to-end moved to `g g` / `Shift+g`, and `ba62724` made
  `Shift+g` work in browsers by waiting for Shift to come up. `be52799`
  made it act on press through UI Automation, with that wait as the
  fallback.
- `37b210c` adds diagnostics for the one unresolved bare-key case (section 7).
- `ee4f7fb`: the tray menu updates the program to the latest release
  (`update.c`; the rename-then-restart rule is in section 5).
- `33a979f`: labels already on screen stay put while the hints refresh
  (`keep_labels`), so a label cannot change between reading and typing it.
- `515eb02`: that made Chromium's late reports visible. Labels sat where the
  page had been before a `j`/`k` scroll, and a panel opened by a hint click
  got none. After our own scroll or click in a Chromium window the first
  scan now waits (`scan_settle`), and the first labels leave free codes for
  elements that appear later.
- The account menu still had no labels, and the user said timing was not
  the problem. `443b135`: only an element's own content (the run after it
  in tree order) can make it a container, so panel rows over a dense page
  are no longer dropped as containers of the links behind them. `log = 2`
  now writes what each hint open made of every element of the active
  window, for the next report.
- Asked to find it without a Windows machine, `a7a6d9f` built
  `tools/ax_sim`. It found the container drop on a Google-like page and a
  second fault: page elements under a panel kept labels that clicked the
  panel. `17d27bc` handles dialogs, menus and frames as overlays
  (`cover_overlays`).
- `d53e87d`: `uia_probe -d -n -w` records the `log = 2` lines without a
  key press in the program, so an agent linked to the user's PC can scan
  a menu while it is open. The real account menu's markup, read through
  Claude in Chrome, went into `google.html` `mode=ogs`.
- `b7871de`: that scan, on the user's laptop, found the cause. Chromium
  lists the menu's rows at the right places but calls them all offscreen
  (a stale clip inside its copy of the page), so the scan's condition left
  them out. In a Chromium window, a web dialog or menu that shows almost
  nothing of its own now takes back the offscreen elements inside it
  (`rescue_offscreen`). Confirmed by replaying the laptop's scan in
  `tools/ax_sim`; the labels on screen are still to be seen.
- Asked to make the hints as fast as possible ("even with assembly"),
  measuring first showed that our own code takes under 1 ms of a scan: all
  of it is the apps answering UI Automation. The scan now asks a classic
  window's parts at the same time and leaves out the title bar's system
  menu (`scan_split`): File Explorer about 200 to 105 ms, Character Map
  135 to 60 ms. Chromium answers one question at a time and stays one
  search.
- Asked again for "revolutionary" browser speed, and for the CapsLock state
  to stay off: the wait for Chromium after a scroll (650 ms) was the
  largest delay left in a browser. Chromium's source showed that a UI
  Automation hit test makes the page send its held-back changes at once,
  and that the browser reports each scroll it applies as a WinEvent. The
  settle wait now asks and listens instead of sleeping (section 5), covers
  physical scrolls, and a browser's labels no longer wait for the other
  windows (`browser_first`). `capslock_off` keeps the CapsLock state off
  from the input thread, where the hook cannot see the key.
- Asked to make the program more convenient, the hint overlay got what
  the Alt keys and the status bar could not offer before: `;` switches
  between the labels and the grid while the hints are open (an app whose
  element got no label no longer needs `hint_mode = grid` in `vim.ini`),
  `Alt` + label moves the pointer without clicking, `Ctrl+Shift` + label
  middle-clicks (a link into a new browser tab), and a right, double or
  middle click waits for Shift and Ctrl to come up, since apps read the
  modifier state when the click arrives.
- "Still not fast enough" in Chrome, and "some labels don't appear on
  clickable elements". Reading the open path again showed the wait for
  the page (`77ec7f4`) only ever started when the hotkey came, and that
  for 650 ms after any scroll it also threw the prescan away, so a hotkey
  300 to 650 ms after `j` paid the flush and the whole search after F.
  The wait now starts with the action itself (`hint_page_acted`,
  `settle_poke`), hints open or not, and records when it ended
  (`fresh_tick`), so a later open adopts a normal prescan. For the labels,
  Chromium's source says a `div` whose click handler sits on an ancestor
  (how React attaches every handler) gets no Invoke pattern, only the
  keyboard-focusable state when it has a `tabindex`; browser windows now
  also fetch keyboard-focusable elements (`scan_focusable`) with filters
  against what else Blink calls focusable, checked on Linux with
  `tools/ax_sim` (`focus.html`).

### Phase 8: scheduled shutdown (2026-11-02)
`2d82ade` `2216b2a`

- Asked to "implement scheduling shut off computer", a new module,
  `shutdown.c`. The tray menu's **Schedule shutdown** turns the computer off
  in 15 or 30 minutes, 1 or 2 hours, or at a typed time or wait (`23:30`,
  `90`, `2h`, `1h30`); `shutdown_at` in `vim.ini` does it every day, and a
  cancel from the tray skips one day. A countdown window
  (`shutdown_warning`, 60 s) offers Cancel, 10 more minutes and Shut down
  now, then `ExitWindowsEx` powers off (`shutdown_force` for apps with
  unsaved work). The help window gets no row: it lists keys, and this has
  none. The rules it keeps are in section 5. There was no Windows
  machine, so the schedule got the first automated test here,
  `tools/shutdown_test.c` (a fake clock: sleep, late wake, daylight saving,
  the one-off against `shutdown_at`), and the real `vim.exe` was driven
  under Wine and Xvfb through its tray commands: the dialog with good and
  bad input, the countdown ticking, `Esc`, 10 more minutes, Shut down now
  reaching `ExitWindowsEx`, and both states of the submenu. An independent
  review before the push found six faults, all fixed and given test
  scenarios: `WM_TIMECHANGE` (Windows resyncs the clock on waking) turned
  the sleep check off and dropped a `shutdown_at` just passed; Cancel left
  a one-off typed for `shutdown_at`'s time, which counted down again at
  once; a click could land on Shut down now as the window appeared; 10
  more minutes reopened at once with a 600 s countdown (the range is now
  0-300); the clock set back left the countdown up for an hour; a one-off
  days away dropped every `shutdown_at` day before it for good.

### Phase 9: nothing in the pointer's way (2026-11-03)
`009d671` `03cd1d4` `d8d05b0` `a630c0f`

- Asked for a program that feels natural and smooth, "not laggy", as
  close to built in as possible. The pointer path measured clean on the
  user's machine (section 5, scrolling), so the lag was in what waited: the
  scroll-target lookup on the movement thread, which held back every Alt
  and bare scroll press and froze the pointer with it, and the `MOUSE` pill
  on its 15 ms timer. `uia_scroll_aim` replaces the waiting
  `uia_scroll_target`: the stream starts under the pointer at once and is
  re-aimed when the answer comes; the pill moves with each pointer move.
  Not changed, for lack of evidence: the speeds, the velocity smoothing,
  the per-frame wheel. Still waiting somewhere: `uia_scroll_end` (300 ms,
  `Shift+g` only) and the hook's `uia_focus_wait` (100 ms, only while a
  focus answer is pending).
- "Better, but not satisfied, especially on the navigator (f)." The scan
  itself is quick here (`uia_probe`: a Chrome window of 75 targets in 93
  to 141 ms), so the cost of `f` was everything that only started with the
  key: the wait for the page to catch up after a scroll (about 330 ms),
  then the scan. `scan_ahead` (default 1) runs that scan when the screen
  changes instead: after our scroll, click or back / forward once the page
  has caught up (`settle_done`, `hint_page_acted`), after a scroll the
  browser reported, and 700 ms after another window came to the front
  (`fg_event_proc`, a WinEvent hook of its own, since the input thread's
  focus hooks exist only with `bare_keys`). The result is the prescan of a
  new kind (`PRE_AHEAD`) and is adopted like the Alt prescan, up to 3 s
  old; a list adopted more than 300 ms after its scan is refreshed at once.
  It is dropped, with no new scan, by a focus change inside the front
  window and by keys that reached the app (`ahead_key_passed`, at most one
  post per 200 ms): typing opens and moves things, and the hotkey then
  scans as before. A page action drops it too and a new one follows the
  catch-up wait (or 300 ms later where none applies). The Alt prescan's
  cancel (`HINT_PREPARE_CANCEL`) leaves a scan ahead alone, and an Alt
  press with a young scan ahead starts no second scan.
- "The navigator appears twice (the first one flickering)": the adopted
  scan made the open paint later than before, and the overlay window
  still held the previous open's labels, which Windows composed for a
  frame (section 5: a window shown again shows what it last painted).
  `paint_blank` clears it before it hides.
- "Navigator speed on Chrome is still not satisfying; I use `f` right
  after scrolls, my typing is quite fast." A real session's log (`log = 1`
  turned on for a minute) showed `f` 312 to 422 ms after the last wheel
  tick, while the wait ended at about 350 ms and the scan it started at
  about 500: the wait, not the search, was the delay. Measured here with
  a scratch probe (now `tools/flush_probe.c`: one wheel notch posted to
  Chrome, hit tests at chosen times, `EVENT_SYSTEM_SCROLLINGEND` timed):
  Chrome applied the scroll at once, since Windows' animation effects are
  off on this machine and Chrome's smooth scrolling follows them; it
  reported the scroll 2 ms after the wheel when its 500 ms throttle
  allowed and otherwise on the next hit test, whose report arrives within
  a millisecond of the call returning (a hit test takes 4 to 38 ms); a
  search of the YouTube window took 103 ms and re-reading its 149
  elements' rectangles 14 ms (kept in mind, not used). So the first flush
  goes out 30 ms after the last wheel tick (`SETTLE_INPUT_MS`, was 230),
  from a thread of its own (`flush_worker`: on the scan worker it queued
  behind a scan); its verdict is read when it returns
  (`WM_APP_FLUSH_DONE`, `hint_flush_done`) plus a 15 ms grace
  (`SETTLE_GRACE_MS`, was a 70 ms timer); only a hit test that did not
  reach the page (`flush_at` compares the element's process with the
  window's) proves nothing. With `scan_early` (default 1: when animation
  effects are off; 2 always; 0 never) the first flush that reaches the
  page starts the scan at once (`settle_early_start`: the open's
  `begin_scan`, or `ahead_start_now`; `settle_blocks` lets an open adopt
  it while the wait runs) and the next flush only confirms it; movement
  found after that marks the scan stale (`g_settle_stale`) and
  `settle_done` scans again. A browser-reported scroll now ends its wait
  in 110 to 160 ms with the scan already running; after our own scroll
  the labels are ready about 50 ms plus the search after the last wheel
  tick, before a fast `f` arrives.
- "While not activating CapsLock, disable the mouse pointer so I'm not
  interrupted reading articles; also don't move the pointer to the point I
  clicked with the navigator." Two settings. `hide_pointer` (default 2000
  ms): outside mouse mode every system cursor is swapped for a blank one
  (`SetSystemCursor`, session-wide; `SPI_SETCURSORS` brings the user's
  scheme back), from a pointer thread of its own (`ptr_thread_proc`), so
  neither the hook thread nor the UI waits on the swap or on the cursor
  files; the input thread decides (`ptr_update`, posted through
  `ptr_schedule`, `WM_INPUT_PTR_UPDATE`): never in mouse mode, paused,
  locked or asleep (`s_ptr_away`, restored on suspend and session lock),
  otherwise once the real mouse has been still for `hide_pointer` ms
  (`PTR_TIMER` on the power window). A `WH_MOUSE_LL` hook (`mouse_proc`)
  tells the real mouse from our own input: `SendInput` carries
  `LLMHF_INJECTED`, and a `SetCursorPos` of ours (`own_move`) lands exactly
  on `s_own_x` / `s_own_y`. Leaving mouse mode and a hint click backdate
  the mouse (`ptr_forget_mouse`) so the pointer hides at once. The thread
  restores the cursors before it ends; a crash leaves them blank until the
  next run. `click_return` (default 1): `mouse_click_at` puts the pointer
  back where it was once the clicks are in (same input queue, so the app
  sees the click first), unless mouse mode is on, where the user carries
  on from the element; `Alt` + label and a drag's drop still move it.
  `page_acted_at(PAGE_CLICK, &pt)` now records the click point rather than
  the cursor before the move (the flush asks the browser there).
- "Enter twice for moving the mouse cursor to the center." `key_center`
  (default Enter) twice within `center_tap_ms` (300 ms) puts the pointer in
  the middle of the monitor that holds the active window (the pointer's
  own when there is none; the pointer may be hidden anywhere). Decisions:
  the key is never held back or swallowed, since Enter is every app's key
  and a first press cannot know whether a second follows, so both reach
  the app and only the second has the side effect (`center_key_down`, at
  the two places in `handle_down` where a key goes on to the app or is
  swallowed as a typing key in mouse mode); outside mouse mode it needs
  the focus known to be outside a text field, like the bare keys, read
  when the first press arms it (`s_center_ok`), because that press asks
  the focus again (`focus_key_passed`) and the answer at the second is
  often still pending; nothing waits in the hook, and the move itself runs
  from the input thread's queue (`WM_INPUT_CENTER`, `center_pointer`),
  not from the hook callback; it counts as the real mouse for
  `hide_pointer`, so the pointer shows up where it landed and hides again,
  and the pill follows in mouse mode. A single mouse-mode letter was
  considered and not taken: the user asked for Enter, and a bare letter
  would take a key from apps.

### Phase 10: labels the page hides (2026-11-03)

- "The navigator is not appearing on the `<h3>`" of a Google result (the
  namu.wiki title). `tools/hint_check.mjs --scroll` on the user's query
  showed the link found and labelled, and its label "covered by Group":
  every result block on Google is a target of its own (Invoke through
  `jsaction`), the title link starts at the block's corner, and the two
  labels sat on one spot, the block's on top. What the user saw was one
  label, which clicked the block. `labels_apart`: a label's box is found
  once (`place_labels`, `labelbox.h`), smallest element first, and a box
  that would cover a placed one moves right of it, or below it at the
  monitor's edge. The checker's own layout runs the same code.
- "The navigator doesn't appear on `<label for="selection_all">`" in
  Naver Mail. The browser extension refuses webmail, so Naver's `.blind`
  pattern was rebuilt on a mock page and Chromium's tree read with a
  managed UI Automation dump: the input is a CheckBox of 1x2 px (so "too
  small"), the `<label>` a nameless Group of 25x25 that is not a control
  element, `LabeledBy` null, and a label with plain text is not in the
  tree at all (Chromium prunes it as redundant). `scan_hidden_checkbox`:
  such a box takes the Group next to it (next sibling, previous sibling,
  then the parent for a wrapping label; `label_stand_in`). The walks
  need elements with full references, which the scan cache does not
  carry (section 5), and full references cost about a fifth more per
  scan, so `find_all_window` fetches them only for a window whose last
  scan saw such a box (`full_memory`), and once more at the first sight
  of one, in the same scan.
- "Add shortcut for pause/restart vim navigator", first as `Alt+0 0`,
  then corrected to `Alt+p p`. The pause hotkey existed but was unbound;
  it is now `Alt+P` and, like `g g`, takes two presses within
  `pause_tap_ms` (300 ms), so one Alt+P hit by accident among the other
  Alt letters does nothing. Both presses are swallowed (`Alt+P` is a
  program key now, like `Alt+F`), the tray menu and the help show
  "Alt+P P", and `pause_tap_ms = 0` makes it one press.
- "Instead of shadowing the typed char, remove the typed char of the
  navigators so I can view it more cleanly instead of overlapped big
  boxes": an element label used to stay whole once a character was typed,
  the prefix in `match_fg`, so the remaining labels kept their full boxes.
  `draw_element_label` now drops the typed prefix and draws only what is
  still to type, in a box that shrinks from the right (its place was found
  for the whole label, so it stays clear of its neighbours). The grid still
  shows its typed row letter in `match_fg`.

### Phase 11: system UI above the desktop (2026-11-03)

- "My vim cannot trace system UI (notification, system app etc) with
  navigator." Measured on Windows 11 26300 with scripts around
  `WindowFromPoint`, `GetWindowBand` and the managed UI Automation client:
  the Start menu and Search (`Windows.UI.Core.CoreWindow` windows of
  StartMenuExperienceHost and SearchHost, band 6), the notification centre
  and notification banners (ShellExperienceHost, band 4) live in z-order
  bands above the desktop band that holds every ordinary window, topmost
  ones included. `EnumWindows` does not list them for a process without
  UIAccess, and neither do the UI Automation root's children, so the scan
  never saw them (`log = 2` said "the active window ... is not scanned"
  with the Start menu open) and labelled the windows underneath as if
  nothing covered them. `GetForegroundWindow`, `WindowFromPoint`,
  `GetWindowRect`, `IsWindowVisible` and `ElementFromHandle` all answer for
  them, so `add_unlisted_windows` takes the foreground window the list
  lacks, samples the monitor every 64 px with `WindowFromPoint` (16 ms at
  most for 1920x1080), puts what it finds in front of the listed windows
  ordered by band, and `log = 2` marks them "above the desktop band".
  Checked with `uia_probe -d`: Start 15 targets, Search 1 (its box), the
  notification centre 74, a banner 8, and the banner "covered" while Start
  was open. The Settings app (`ApplicationFrameWindow`) is an ordinary
  window and had 24 labels already.
- The overlay cannot be drawn above those bands from an ordinary process:
  `WindowFromPoint` picked a banner over a topmost test window, and a
  window created with the banner as owner (or re-owned to it afterwards)
  stayed in the desktop band with no owner set. Windows reserves that for
  UIAccess programs (manifest `uiAccess="true"`, signed by a certificate the
  machine trusts, started from Program Files), so `make uiaccess` builds the
  same program with `vim.uiaccess.manifest`, `tools/uiaccess_setup.ps1`
  makes the certificate, signs and installs it (one administrator prompt),
  `app_has_uiaccess` logs the state at start, and the tray update refuses
  to replace that install with the unsigned release. Not yet run on the
  user's machine: the trust step needs the administrator prompt (section 7).
- 2026-11-27, three fixes. (1) The wiki shortcut's address is now `https://z-app-514306.web.app/`
  (new default `2 = Wiki`; the old Apps Script address is read as it). (2) Shortcuts
  vanished on a PC with a fresh `vim.ini`: slots 1-9 are now mirrored to `vim mouse
  shortcuts.ini` in the Google Drive folder (`sync_folder`, `sync_pull` / `sync_push`
  in `config.c`; newer file wins; the pull also writes the slots into `vim.ini` so it
  does not look newer next start). Needs Drive for desktop; a direct Google sign-in
  would need an OAuth client the owner has to create. (3) "Centering is sometimes
  Enter Enter": a `vim.ini` written before `45e8e6c` kept `key_center = Enter`;
  that value is now read as `0`.
- "Change centering shortcut from enter twice into 00." `key_center`
  defaults to `0` (was Enter); a digit also matches its number-pad key
  (`center_key_is`). A `vim.ini` written before keeps `key_center = Enter`
  until edited.
- "00 doesn't work though; make Alt + 00 also work" and "sometimes gg
  doesn't move to the top, I have to retype them": the cause of `29def43`,
  one step further. Right after a hint click the focus answer is pending
  for `FOCUS_CLICK_DELAY_MS` plus the classification, and the *second* tap
  can land inside that too: it typed and only re-armed, so the top needed
  a third and fourth `g`; `0 0` did not even arm, since the first tap
  required a known "no text field". Now the first `0` arms unless the
  focus is known to be a text field, a second tap waits `BARE_WAIT_MS`
  like the bare keys, and a second tap (`g g` or `0 0`) that still typed
  with the answer pending is deferred (`tap_defer`, `DEFER_TOP` /
  `DEFER_CENTER`): the focus worker posts `WM_INPUT_FOCUS_ANSWER` to the
  input thread after every answer (`uia_focus_notify`, `focus_notify`),
  and `tap_answer` acts within `TAP_DEFER_MS` (1 s) when the answer is
  "no text field", the focus window (`focus_hwnd_now`) is still the
  tap's, no other key came (`tap_defer_cancel` in `handle_down` and
  `alt_resolve`) and no menu opened; a text-field answer drops it, so a
  key typed into a text field still never turns into a jump. Hook and
  input thread are one thread, so the state needs no lock. `Alt` +
  `key_center` twice (`alt_center_down`, on both Alt paths) jumps
  anywhere, text fields included, both taps swallowed like the other Alt
  keys; `first_key_taken` warns a text shortcut starting with that key.
  `log = 1` writes why a tap did not jump.
- "Still gg doesn't move to the top, instead some frames up. It often
  occurs at initial try": the taps now registered (the jump started), but
  the page moved a few screens up and stopped. The top was the one
  scroll-to-end still sent on the wheel: 64 full-range wheel deltas glided
  over half a second through Chrome's wheel pipeline (a latched sequence,
  animation retargeting, whatever the page does with wheel events), while
  `Shift+g` has gone through ScrollPattern's `SetScrollPercent` since
  `be52799` without a report. Which step in Chrome dropped the rest was not
  pinned down (`log = 0` on the user's machine); the route was. Now the
  top jump asks UI Automation first too (`uia_scroll_end` with a `top`
  flag: percent 0, "already at the top" chains to the parent like the
  bottom), exact and at once, and the wheel glide is only the fallback
  where it finds nothing to scroll. The movement thread waits for the
  scroll-target lookup before a top jump as it did for the bottom, and the
  deferred `g g` (`tap_answer`) aims like the bare path. `log = 1` writes
  which route the top took. Confirmed by the user: "Yes, works".

### Phase 12: the label alphabet (2026-11-04)

- "When it comes to navigator alphabet combinations, as I know vimium uses
  left hand friendly pattern. I can be wrong so investigate and if there's
  better option for it, apply that." Checked against the sources: Vimium's
  default is `sadfjklewcmpgh` (the home row of both hands first, then
  `e w c m p g h`), Vimium C's `sadjklewcmpgh`, Tridactyl's
  `hjklasdfgyuiopqwertnmzxcvb` (all 26, home row first); the left-hand-only
  set is Surfingkeys' `asdfgqwertzxcvb`, so that the right hand can stay on
  the mouse. Ours was the old program's `abcdefhjklmnopqrstuvwxz`:
  alphabetical, minus `g`, `i` and `y` (they read as `q`, `j` and `v` in
  the label font). The order matters: `build_labels` expands the head of
  the alphabet first, so its first letters begin every two-letter label (on
  a page of 150 elements the first eight are prefixes) and are the
  one-letter labels of a quiet screen, while the tail letters are the
  one-letter labels of a busy page. Alphabetical put `b` and `c`, bottom-row
  keys, among the prefixes. The default is now `asdfhjklqwertuopzxcvbnm`:
  the home row, then the top row, then the bottom row, each in keyboard
  order. The same 23 letters, so the code space (529 two-letter labels) and
  the grid (23 columns at 1080p) are unchanged. A left-hand-only set was
  not taken: both hands are on the keyboard here, and 15 letters would push
  busy pages to three-letter labels and the grid to 15 columns. The user's
  own `vim.ini` names the alphabet explicitly, so it got the new line too
  (the default alone would have changed nothing there).

### Phase 13: the touchpad off while vim mouse runs (2026-11-08)

- "while vim is enabled, disable touchpad". `touchpad_off` (default 1,
  `touchpad.c`): off while vim mouse runs and is not paused; pausing,
  quitting or `touchpad_off = 0` (when it was ours) turn it back on.
  Measured on Windows 11 build 26300: `SPI_GETTOUCHPADPARAMETERS` (24H2)
  reads the Settings toggle (`touchpadEnabled`, bit 3 of the first flags
  word; the Settings registry value `PrecisionTouchPad\Status\Enabled`
  agrees), and `SPI_SETTOUCHPADPARAMETERS` changes tap-to-click but
  silently ignores `touchpadEnabled` with any `fWinIni`. Ctrl+Win+F24, the
  key a laptop's touchpad key sends, flips it (both read back at once). So
  the state is read first and the shortcut pressed only when it differs, in
  one `SendInput` call, only once Shift, Ctrl, Alt and Win are all
  physically up (after `Alt+p p` that is the Alt release; up to 15 s), then
  read again after 600 ms, at most two presses. The goal changes only on
  pause, resume, reload or quit (mouse-mode changes post the same
  `WM_APP_STATE_CHANGED` but leave it), so a touchpad the user switches on
  by hand stays on until the next of those. At quit `touchpad_stop` waits up
  to 2 s for the quit hotkey's keys. Tested live: start (stays off), tray
  Pause (on), resume (off), `touchpad_off = 0` in the test build's ini (on)
  and back to 1 (off), graceful quit (on). A self-update quits then starts,
  so the touchpad flicks on and off once.

### Phase 14: pages still loading (2026-11-08)

- "when browser loading is slow, navigator cannot find clickable elements
  during that". Probed first (`tools/load_probe.c`, `load_probe.mjs`: slow
  local pages in a temporary Chrome, a WinEvent hook on its browser process
  and the document's MSAA state every 100 ms). From the navigation until
  the first content reaches the accessibility tree, the new document says
  `STATE_SYSTEM_BUSY` and has no children (1.5 s on a page streamed
  slowly), so a scan found only the browser's tabs and toolbar; the hints
  showed those, and the page's links came in later through refreshes with
  only the few codes `keep_labels` left free, or the hints closed after
  3 s with nothing. The content arrives as `EVENT_OBJECT_SHOW` of the new
  document's root (`OBJID_CLIENT` on its `Chrome_RenderWidgetHostHWND`);
  later parts reorder it and show each element.
  `IA2_EVENT_DOCUMENT_LOAD_COMPLETE` comes with the load event: a 5 s image
  held it 5 s with all the links on screen at 50 ms, so it only ends the
  watch. A slow first byte keeps the old page, not busy, until the commit:
  labelling it is right.
- `scan_loading` (default 1). The scan asks the foreground window's page
  whether it is busy (`uia.c` `page_busy`: the largest visible page window,
  `WM_GETOBJECT` `OBJID_CLIENT` under a 50 ms timeout, `get_accState`)
  before that window's search starts, and passes it on
  (`ClickList.page_busy`). The open then waits up to 10 s
  (`LOAD_LIMIT_MS`, `scan_hard_limit`) instead of 3, the status bar says
  "Page loading", and `load_watch` hooks `EVENT_OBJECT_SHOW` to
  `EVENT_OBJECT_REORDER` and the IA2 load event of the page window's
  process only, out of context, for as long as it watches; a burst of
  reports (`LOAD_GATHER_MS`) starts a refresh at once (`load_content_in`).
  Labels that went up while it was busy are made afresh by the first full
  refresh that finds it in (`relabel_all`), unless a label key was typed
  (`element_append` clears `g_load_relabel`). Tested live with
  `load_probe.mjs --open`: on the streamed page the hints showed 14
  toolbar labels at once, the content was reported 1.1 s later and 48
  targets were labelled afresh within 100 ms; the slow-image page opened
  at once with its links; the slow first byte labelled the old page.

### Phase 15: Esc leaves a text field (2026-11-08)

- "implement new function: pressing esc disables current text input focus
  entirely". Vimium's `Esc` in insert mode, for the whole browser: after
  typing in a search box the keys without Alt need a click on the page
  first. Measured first in a temporary Chrome (managed UI Automation plus
  CDP for `document.activeElement`): UI Automation `SetFocus` on the page's
  Document element leaves `activeElement` on `<body>` (Blink focuses the
  document element for that action), from an input inside an iframe the
  iframe's Document leaves the frame's `<body>` focused, and from the
  address bar the page Document takes the focus into the page. The Document
  is not what `ElementFromHandle` of `Chrome_RenderWidgetHostHWND` returns
  (a Pane) but that Pane's child, and the address bar has no Document
  above it, so `leave_page_document` takes that route.
- `esc_unfocus` (default 1). `Esc` still reaches the app; the hook never
  holds it back. The hook arms at a plain `Esc` press outside mouse mode
  and the hints (`unfocus_key_down`) unless a menu is open or the focus is
  known to be outside text fields, and the focus worker looks at the field
  at once (`leave_look`): the field and where the focus goes. At the
  release (`handle_up`, `uia_focus_leave_up`) plus `LEAVE_AFTER_MS` (30) it
  checks again that the focus is still in a text field of the same window,
  so an `Esc` that closed a dialog or moved the focus itself is left
  alone, then calls `SetFocus` on the nearest Document above the field (or
  the page's) and asks the focus answer again. Another key before the
  release, a reset, or `Esc` held over `LEAVE_HOLD_MS` (1.5 s) drops it.
  1 is web browsers by process name (`browser_process`: Chrome, Edge,
  Firefox, Brave, Vivaldi, Opera, Whale and others); Electron and WebView2
  apps only with 2, since their editors (VS Code's, Slack's) use `Esc`
  constantly. Native apps are never touched: a dialog or Notepad sends the
  focus straight back to its edit control on `WM_SETFOCUS`, and their
  `Esc` means cancel or close. Tested against the temporary Chrome through
  a scratch harness linked with `uia.c` (the hook ignores injected keys, so
  a sent `Esc` cannot drive it): page input to `<body>`, the expanded
  combobox kept, a link left alone, the iframe input to the frame's body,
  the address bar to the page Document.
- "Works well but on google search, i have to press esc twice". The first
  version gave an `Esc` to an open suggestion list (an expanded combobox,
  or Chromium naming the highlighted option as the focus), so a second
  `Esc` left the field. Measured on the results page in the temporary
  Chrome: a click into Google's search box opens its suggestions every
  time (`aria-expanded="true"`, one listbox shown), while a JS `focus()`
  does not, so every click-then-`Esc` paid two presses. The exception is
  gone: the page still gets the `Esc` first and closes its list, and the
  same press leaves the field (`esc: focus to the page`, `<body>` active).

### Phase 16: the magnet (2026-11-08)

- "when mouse pointer changes to finger (on clickable elements) during
  moving it using capslock (hjkl), slightly stop instead of just passing by
  the element ... like magnetize function of adobe premiere pro. this
  function also should not disrupt smooth usability." `magnet` (default
  200 ms, 0 = off): in `movement_thread`, while a move key is held, a tick
  that finds the cursor turned into the system hand (`cursor_is_hand`:
  `GetCursorInfo` against `LoadCursor(NULL, IDC_HAND)`, one shared handle
  in every process; Chromium, Firefox and Win32 links use it) pauses the
  pointer for that long. The pause only inserts time: the velocity is zero
  and the acceleration's hold time waits, so after it the pointer goes on
  at the speed it came (the velocity smoothing ramps it back in about
  20 ms). What keeps it out of the way: releasing ends it (the pointer
  stays on the element, which is the point), another move key, `Shift` or
  the left button held end it at once, a burst that starts on the hand
  never pauses there, and the next pause needs the cursor seen off the
  hand first (one pause per element entered; adjacent hand areas with no
  arrow between them are one).
- An app shows the hand only after it handled the move, and Chromium hit
  tests in the page on its next frame, so at 2400 px/s the pointer is tens
  of pixels on when the hand shows, past a short link. The thread keeps
  where it put the pointer (`MagTrail`, 256 moves); if the hand goes off
  during the pause (the pointer stands still, so the app caught up and
  found it outside), the time from the last move to that is the app's
  lag, and the pointer goes back to where it was put that long before the
  hand showed (`mag_trail_at`, at most `MAG_MAX_LAG_US`, 100 ms), with
  the pause restarted there. Off the hand for longer than that ends the
  pause. `GetCursorInfo` does not wait (section 5: never wait in the
  movement thread) and is asked only while a move key is held or a pause
  runs. The hook ignores injected keys, so the pause could not be driven
  from a script here; it was built and handed to the user to try.

### Phase 17: hold a scroll key to leave a text field (2026-11-08)

- "let pressing d, j, k, u for long enough disable text input focus. focus
  on usability so the duration must not be too long." `hold_unfocus`
  (default 300 ms, 0-2000, 0 = off): in a text field where `Esc` would
  leave (`leave_look`'s rules: browsers, or web apps with `esc_unfocus =
  2`), the bare scroll keys held that long leave the field like `Esc` and
  then scroll while still held. 300 ms is under Windows' default repeat
  delay (500 ms; the fastest setting is 250) and well over a typing key's
  hold (about 100 ms, rarely past 200).
- Typing never waits. The alternative, holding the letter back until the
  release or the next key, would have delayed every `j k u d` typed in a
  browser and reordered rolled-over keys. So the press types as usual
  (`hold_key_down` on the pass-through path of `handle_down` marks the key
  `OWN_HOLD` and arms the worker with `uia_focus_leave_hold`), and the
  leave takes the letter back: a Backspace in a page, an `Esc` in the
  browser's own UI (the address bar's inline completion would eat a
  Backspace; `Esc` reverts the typing there), sent by the focus worker
  (`leave_erase`) `LEAVE_ERASE_MS` (30) before the `SetFocus`, since
  typed input waits behind the sent messages a UI Automation call arrives
  as. A field whose selection the letter replaced loses that selection;
  undo would need Ctrl, which is never injected.
- The worker looks only once the key has been held long enough
  (`leave_step` returns the time left before `leave_look`), so the look's
  UI Automation calls are not paid on every typed letter; the hook only
  pre-filters by window (`hold_window_ok`: `uia_browser_window` of the
  foreground window, cached). Its repeats are held back while the hold is
  pending (`hold_repeat`), so a key held in Notepad still repeats once the
  worker says "no" (`uia_focus_leave_result` = `LEAVE_NO`). Another key, a
  modifier included (it would make the Backspace Ctrl+Backspace), or the
  release cancels (`hold_cancel`, also in `alt_resolve` and
  `reset_key_state`). On `LEAVE_DONE` the worker posts the focus answer's
  message; `hold_answer` on the input thread starts the key's scroll
  (`scroll_press`, like a bare key) if it is still down, and its release
  stops it and still reaches the app (the app saw the press).
- The Esc and the hold share the worker's leave state (`g_lv_*`, a new
  press replaces the old one); `g_lv_hold_ms` tells them apart, and every
  press now records how it ended (`g_lv_res_seq`, `g_lv_res`). Not tested
  by key injection (the hook ignores injected keys); built and handed to
  the user to try.

### Phase 18: the touchpad works while the keyboard is locked (2026-11-08)

- "while ctrl + alt + l is enabled (keyboard lock), allow touchpad. when
  disabled, return to normal behavior". `touchpad_update`'s goal is on
  while paused or locked (`input_is_locked`); `apply_locked` already posts
  `WM_APP_STATE_CHANGED`, so the lock hotkey and the tray item both reach
  it. Locking: the hotkey's Ctrl and Alt passed through before the lock,
  so `GetAsyncKeyState` sees them and the press waits for their release.
  Unlocking: the lock swallows the chord's Ctrl and Alt, so
  `GetAsyncKeyState` says "up" while they are held; `modifiers_down` now
  also asks `input_modifier_held` (the hook's own `s_down`, read from the
  UI thread; a stale byte only delays the press), so the injected
  Ctrl+Win+F24 still waits for the physical release.

### Phase 19: pinch zoom on the keyboard (2026-11-08)

- "alt+= or - to zoom in and out just like with gathering or spreading
  with touch pad using two fingers on a current mouse pointer in laptop.
  remember, it's different from ctrl + = and -". `Ctrl+=` and `Ctrl` +
  wheel are the browser's page zoom (reflow, kept per site); a touchpad
  pinch is Chromium's pinch zoom (the visual viewport magnified around the
  fingers, no reflow), which no key or wheel message reaches. Windows has
  no way to inject touchpad contacts (`CreateSyntheticPointerDevice` takes
  pen and touch only), so `zoom.c` injects two touch-screen contacts
  (`InjectTouchInput`, Windows 8) either side of the pointer and moves them
  apart or together. Browsers, Photos, Maps and PDF viewers take that as
  their touch pinch; apps without touch gestures get Windows' legacy
  `Ctrl` + wheel.
- Geometry from Chromium's gesture settings (`gesture_configuration`): a
  pinch needs fingers at least 125 DIP apart (`min_scaling_span`) and
  starts only once their spread has changed by 30 (`span_slop`). So the
  near limit is 160 DIP, the far one 640 (or what the monitor leaves,
  along whichever axis has more room), and the first frame jumps the
  slop (32) so the following frames are all zoom. The spread then changes
  by `zoom_speed` percent a second, exponentially, since a pinch
  magnifies by the ratio of the spreads. A tap goes on until the spread
  has changed by `ZOOM_TAP_STEP` (1.25) past the slop; at a limit the
  fingers lift and grip again after 40 ms.
- The hook only records presses (`zoom_press`, `zoom_release`; the last
  press wins, a press of the other key mid-pinch starts its own grip) and
  `reset_key_state` lifts the fingers (`zoom_cancel`). Alt + the key only,
  never as a bare key: the focus check calls a spreadsheet cell "not a
  text field", where `=` starts a formula. Mouse mode takes `=` / `-`
  alone. Excel's `Alt+=` (AutoSum) is lost; `key_zoom_in = none` returns it.
- Touch may move the pointer to the first finger and hide it, so each
  grip ends with an injected absolute move back to where the pointer was;
  the mouse hook now also ignores mouse messages Windows makes from touch
  (`MI_WP_SIGNATURE` in `dwExtraInfo`), so a pinch does not show the hidden
  pointer. Built for 32 and 64 bit; touch injection does not run under
  Wine and the hook ignores injected keys, so it was handed to the user to
  try in a browser.
- "alt + - works well while = doesn't". The key path of the two is the
  same, so the fix covers both ways the press differs. `=` is the `+` key,
  and Alt + Shift + `=` matched nothing (only Alt alone was accepted), so
  it reached the app: `zoom_key_down` now takes Alt with or without Shift,
  checked in `handle_down` before the other Alt keys and in `alt_resolve`,
  and with the default keys also the number pad's `+` / `-`
  (`zoom_key_action`). And zoom in started with the fingers 160 DIP apart,
  near Chromium's 125 DIP minimum for a pinch (a browser may count the
  fingers' size against the spread, a wrong DPI shrinks it), while zoom
  out started at 640: `ZOOM_NEAR_DIP` is now 240 and `ZOOM_FAR_DIP` 800.
  Which of the two it was is not known; with `log = 1` a pinch that ran
  writes "zoom: in at x,y", so a missing line means the key did not match.
- "not work at all": the release with that fix had not been downloaded
  yet (its `vim.exe` showed 0 downloads, and the tray update fetches that
  file), so the report may be of the older build. Since the pinch cannot be
  run here, `log = 1` now traces each step: every press of `=` `-` `+`
  with its modifiers and whether it matched (`zoom_key_down`), each grip's
  start, and each lift with its reason, time, frames and spread
  (`grip_end`); a failed `InjectTouchInput` is logged with its error even
  without `log`. One test then says whether the key, Windows or the app
  stops it.
- "not at all", and that build too had 0 downloads. The version number
  never changes on the rolling release, so nothing showed which build was
  running. The help window's title and `vim.log`'s "main: started" line
  now carry the build's date and time (`__DATE__` / `__TIME__`).
- Tested on the user's PC (Windows 11, Korean input, ASUS laptop) in a
  session there. `tools/zoom_probe` runs `zoom.c` itself without the hook:
  in a separate Chrome window whose page writes `visualViewport.scale`
  into its title, a tap zoomed 1.00 to 1.27 around the pointer, a hold
  went to 4.0 with re-grips, `out` back to 1.00, the pointer stayed put
  and no injection failed. So the pinch was never the problem. A trace at
  the top of `kb_proc` then showed the number pad's `Alt` + `+` / `-` and
  the main row's `Alt+-` zooming, while the main row's `=` with Alt held
  never arrived as `VK_OEM_PLUS`: the Korean layout turns `Alt` + `=` into
  `VK_JUNJA` (0x17, its full-width toggle) on the same scan code 0x0D,
  key-up included. `zoom_layout_vk` (top of `handle_key`, after the lock)
  now takes a key on a zoom key's scan code with another VK as that zoom
  key, only when the zoom will take it (Alt alone or with Shift, not
  paused), so `send_alt_replay` never replays `=` in place of the layout's
  key, and its release while that zoom key is down. `key_zoom_in = none`
  leaves the toggle to the IME. The user confirmed main-row `Alt+=` zooms.

### Phase 20: no magnet on a long hold (2026-11-09)

- "if pressing key is longer than a specific time, skip magnetize because
  it reads as the user wants to move the cursor far from the current
  spot." `magnet_skip` (default 500 ms, 0-5000, 0 = off): in
  `movement_thread`, the hand no longer starts a pause once the longer of
  the two axes' hold times (`holdX`, `holdY`, the acceleration's own) has
  reached it. Those stand still during a pause and go back to zero when an
  axis is released, so it is the time the pointer has been moving on this
  press, pauses not counted, and a tap or a fresh press near a link still
  stops on it. 500 ms is just past `accel_time` (0.45 s, full speed), about
  600 px of travel at the default speeds: a link within that range still
  catches the pointer, a hold that goes on is crossing the screen. A pause
  already running is not cut short (its hold time does not grow). Built
  and handed to the user to try; the hook ignores injected keys, so it
  could not be driven from a script here.

### Phase 21: the touchpad stays off after sleep (2026-11-10)

- "after my laptop sleeping and waking up, touchpad enables even though vim
  is working". The laptop sleeps in Modern Standby (S0 low power idle,
  Kernel-Power 506/507). After a wake the touchpad worked while
  `PrecisionTouchPad\Status\Enabled` still read 0, so `step` saw its goal
  met, and nothing re-checked anyway: the goal had not changed. Most likely
  the device resets in standby and the off setting is not sent to it again.
  Now `input.c`'s power window posts `WM_APP_TOUCHPAD_WAKE` on
  `PBT_APMRESUMEAUTOMATIC` / `PBT_APMRESUMESUSPEND`, on unlock / connect,
  and when `GUID_CONSOLE_DISPLAY_STATE` (registered with
  `RegisterPowerSettingNotification`, looked up at run time) goes from off
  to on, since Modern Standby need not send the APM resume. `touchpad_wake`
  waits `TP_WAKE_DELAY_MS` (2 s) for the device, skips while the lock
  screen is the input desktop (`OpenInputDesktop` fails; the unlock posts
  again), then: reads on, one press off; reads off, `s_resync` presses it
  on, waits `TP_CONFIRM_MS`, and off again, which sends the setting anew.
  Pausing during the "on" half keeps it on; a give-up leaves the goal off.
  A display that only turned off on its timeout re-syncs too (a flash of
  the touchpad icon). Built and handed to the user to try a sleep; the
  re-sync theory is not proven until then.

### Phase 22: a touch on the screen's top edge (2026-11-11)

- "mouse pointer is at the top of the screen frequently even though i
  haven't moved it", then "i think the trigger is closing laptop lid". Not
  vim mouse: a passive watcher (`GetCursorPos` every 20 ms, a
  `WH_MOUSE_LL` hook logging `MI_WP_SIGNATURE` events) caught the pointer
  going to 866,0 and 1005,0 with `GetCursorInfo` reporting
  `CURSOR_SUPPRESSED` (touch or pen), and the hook a touch move, down and
  up all at 1005,0 within 1 ms. The laptop has a Goodix touchscreen (and a
  Wacom pen); a finger on the lid's top edge registers on the screen's top
  pixel row. No Modern Standby enter / exit was near those taps, and two
  lid closes logged with `GUID_LIDSWITCH_STATE_CHANGE` sent no touch, so
  the tap comes from how the lid is held, not from the lid switch or a
  wake. Now `mouse_proc` keeps the pointer's last place from every move not
  made from touch or pen (`s_rest_pt`, ours included) and the point a
  touch went down (`s_touch_down_pt`; not injected, `MI_WP_TOUCH`); at the
  lift it posts `WM_INPUT_TOUCH_EDGE`, and `touch_edge_tap` on the input
  thread moves the pointer back (`own_move`) when the tap went down within
  `TOUCH_EDGE_PX` (16) of its monitor's top and up within `TOUCH_LIFT_PX`
  (48), and the pointer is still where it ended. The first build took only
  row 0 and 1: the user's own test tap on the edge went down at y 6 and up
  at y 22 and was missed, so the band is wider. The tap is not blocked: Chrome reads `WM_POINTER`, which
  a mouse hook cannot stop, so the click on the tab strip still happens.
  The mouse hook is now installed whenever the session is ours, not only
  with `hide_pointer` on. `log = 1` writes "touch: a tap on the screen's top
  edge".

### Phase 23: Alt keys leave a text field (2026-11-12)

- "just like esc, disable input with alt. which means for ex after i use
  alt+f any input focus is disabled". `alt_unfocus` (default 1): vim
  mouse's own Alt keys used where `Esc` would leave a field
  (`leave_look`'s rules: browsers, or web apps with `esc_unfocus = 2`)
  leave it the same way. `input.c` `alt_unfocus` runs after the Alt scroll
  keys, `Alt + g g` / `Shift + g`, the pinch zoom and `Alt + 0 0` (in
  `handle_down` and `alt_resolve`, never for the bare keys), and not where
  the focus is known to be outside text fields; `uia_focus_leave_alt` arms
  the focus worker already released (`LV_ALT`: the app never saw the key,
  so only `LEAVE_AFTER_MS` to wait). Not the text shortcuts (they type into
  the field), `Alt + h` / `l` (the page goes away anyway) or the pause,
  lock and quit hotkeys.
- The hint hotkey leaves once the hints are done, not at the press: a
  blur at the press would close what the field opened (a suggestion list,
  an autocomplete dropdown, a date picker) under the hints, which are often
  opened to pick from it. `uia_focus_leave_hint` at the press (`LV_HINT`):
  the worker looks at once and keeps the focused element
  (`LeaveState.field`). `hint.c` reports the end
  (`uia_focus_leave_hint_done`): `hint_close` without a click (`Esc`, a
  timeout), `act_at` after its click plus `LEAVE_CLICK_MS` (150; the app's
  own focus change goes first), `act_flush` for a click held back for
  Shift or Ctrl, at once for `Alt` + label (a move only) and for an open
  that failed. `leave_act` then leaves only if the focus is still that
  element (`CompareElements`, now typed in the vtable), so a hint click
  into another field (a text box, or a Reply button that focuses an
  editor) keeps it. Hints never reported done leave nothing after
  `LEAVE_HINT_MAX_MS` (60 s). The leave kinds (`LV_ESC`, `LV_HOLD`,
  `LV_ALT`, `LV_HINT`; `g_lv_kind`, `g_lv_after_ms`) name the log lines
  ("alt: ...", "hint: ..."). Not tested by key injection (the hook ignores
  injected keys); built and handed to the user to try.
- "not work in search bar (ctrl+l)". Not the Alt keys: from the address
  bar the leave never found the page (`Esc` there failed the same way).
  `leave_page_document` asked the largest visible
  `Chrome_RenderWidgetHostHWND` for its Document, and the user's Chrome has
  none: only a hidden 44 px one for the toolbar, the page drawn into the
  top-level window. In its UI Automation tree the page Document still sits
  under a Pane of that class name, which no window backs. A Chrome started
  with `--force-renderer-accessibility` (the test profile, so the first
  tests passed) keeps the page window, and so did one started without the
  flag here, so what drops it is not known. Now, without a page window,
  `leave_tree_document` runs two `FindFirstBuildCache` searches, which UI
  Automation does inside Chrome: the tab contents (class
  `MultiContentsView`), then the first Document in it that is not
  offscreen (the other tabs' are). Outside the tab contents are Documents
  that must not be taken: the address bar's search icon (in the toolbar,
  `TopContainerView`) and the suggestion list (`RoundedOmniboxResultsFrame`).
  Without `MultiContentsView` the search runs from the window and asks for
  a focusable Document too (the search icon is not). 60 to 140 ms in the
  user's window; a breadth-first walk element by element found the same
  Document in 400 to 700 ms (3 to 4 ms a step in Chrome's own UI).
  Measured with a scratch harness linked with `uia.c` (the page-window
  lookup forced to find nothing) in a temporary Chrome: `Esc`, `Alt` and
  hint leaves from the address bar all reached the page; the real hook was
  driven with keys carrying a test tag in a test build. `page_busy`,
  `uia_page_point` and `find_page_area` also look for that window and were
  not looked at for a Chrome without it.
- Looked at next, in a temporary Chrome given the user's field trials
  (only the `variations*` keys of their `Local State`; the same Chrome
  without them, with `--force-renderer-accessibility` or with
  `--remote-debugging-port`, keeps the page window, so `load_probe.mjs`
  cannot show this case). Pages opened as new tabs from the command line,
  watched by a copy of `load_probe.c`: (1) `page_busy` reads busy only for
  the first second, while the new tab briefly has a page window, then 0
  although the page loads for seconds more; (2) no `EVENT_OBJECT_SHOW` /
  `REORDER` / `IA2_EVENT_DOCUMENT_LOAD_COMPLETE` for the page arrives at
  all, on any window, so the "Page loading" watch (`load_watch`,
  `load_event_proc`) has nothing to hear: in such a Chrome the hints
  opened on a loading page label what is there and do not wait for the
  rest. (3) `uia_page_point` falls back to the cursor or the window's
  centre as it was written to, so the wait after a scroll still finds a
  point in the page; not changed. The tab area there holds a views
  `WebView` Document (the page's rect) before the page's own Document,
  which `leave_tree_document` then takes; focusing it was not confirmed
  (the last test was cut short by another window taking the front). Not
  fixed yet: the loading watch would need UI Automation events (structure
  changes on the page Document) instead of WinEvents.
- "Rebuild it". UI Automation events do not help either: a probe
  registered for AsyncContentLoaded, LayoutInvalidated, TextChanged,
  LiveRegionChanged, Notification, MenuOpened and structure changes on the
  whole window got only the browser's own UI (the tab and address bar
  text, a child added and removed on the tab's pane), nothing as the page's
  content came in. (A handler whose QueryInterface answers every IID is
  refused with 0x80004021: UIA asks it for IMarshal.) What does show the
  load: the page Document under the tab's Pane named
  `Chrome_RenderWidgetHostHWND` has an empty rect and no children until the
  first content (1.3 s on the streamed page, 2.7 s on the slow first byte);
  its busy state stays off, and the Reload button's name does not change.
  So now: `scan_filter`, for a Chromium window without a visible page
  window (`no_page_window`) whose scan kept no target in the page (the
  largest Document on the monitor, if any was listed), asks
  `tree_page_loading`: `MultiContentsView` by a search, then by walking the
  tab's `Chrome_WidgetWin_1` pane (the shown one has a rect), its
  `Chrome_RenderWidgetHostHWND` Pane and that Pane's Document. An empty
  Document is a page still loading; the window's `ScanResult.page_busy`
  reaches the scan's only for the foreground window. 60 to 170 ms in the
  user's window, paid only by scans with nothing in the page. The flag is
  read after that window's search, not before it as `page_busy` is: content
  that arrives between the two leaves the toolbar's labels (rare: the gap
  is milliseconds). `hint.c` `load_watch` notes a window without a page
  window (`g_load_poll`), and `load_note` then re-arms `TIMER_LOAD_ID`
  every `LOAD_POLL_MS` (250) while the page is busy, so `load_content_in`
  rescans as it does for a report; the live refresh (`scan_refresh`,
  500 ms) would catch the content too, later. Not tested on a loading page
  (the reproduction needs a Chrome that takes the front; the user tests);
  `tree_page_loading` was run on the user's window, read-only: page found,
  not loading. ego lite (`ego.exe`) joins `browser_process`: `Esc` and the
  Alt keys never left a field there. Its agent windows are hidden and their
  tree holds only the frame, so it cannot stand in for the user's Chrome in
  such tests.

### Phase 24: the touchpad off only while the keys steer (2026-11-15)

- "after scrolling using d, u, j and k (incluing scrolling using alt key),
  for 10 secs, return to default touchpad setting (if touchpad was disabled
  at first, leave it. if it was enabled, reenable) instead of current
  behavior of disabling touchpad entirely while this program is working",
  then "it's just kind of disrrupting of touchpad being used while i'm
  using only keyboard. though sometimes using both touchpad and keyboard to
  navigate windows is needed". So the trigger is what a palm on the
  touchpad disturbs, the pointer the keys aim with: every scroll key
  (`scroll_press`: `d` `u` `j` `k`, `h` `l` sideways, `g g` / `Shift + g`,
  Alt scrolling, a hold that left a text field) and the mouse-mode
  pointer-move keys (`move_press`), not clicks, hints or typing.
  `touchpad_off` (still default 1) no longer means "off while vim mouse
  runs": `input.c` `touchpad_note_key` posts `WM_APP_TOUCHPAD_KEY` from the
  hook (a post, at most every 250 ms), `touchpad_key` sets the goal off and
  arms a thread timer; `touchpad_back_ms` (default 10000, 1000 to 600000)
  after the last report the goal goes back. A key still held
  (`input_keys_steering`: `s_move_flags` / `s_scroll_flags`) keeps it off,
  polled every 250 ms, so the time counts from the release; a key read as
  held more than 60 s after its last report is not trusted (those flags are
  cleared only by leaving mouse mode, so a release the hook missed would
  keep it off for good).
- "Leave it if it was off": `s_ours` is set only by our own press (at the
  press, before it flips), and the way back is `GOAL_ON` only when it is
  ours, `GOAL_NONE` otherwise. Pause, lock, quit and `touchpad_off = 0`
  end the window at once.
- Since it now goes off and on all the time, a kill inside the window
  (the build's `Stop-Process`, a crash, a shutdown) would leave a touchpad
  that reads off with nothing to say it was ours, and the new rule would
  leave it off. So `set_ours` keeps the flag in
  `HKCU\Software\vim mouse`, `TouchpadTurnedOff` (written only when it
  changes), and the first `touchpad_update` or `touchpad_key` reads it:
  set, the start turns the touchpad back on.
- `restart` / `begin_goal` now wait out a press made for the previous goal
  (`s_settle`, up to `TP_CONFIRM_MS`): a key right after the "on" press
  would otherwise read the old "off", stop there, and then the press would
  flip it on under an "off" goal. The wake re-sync runs only inside the
  window and only when the touchpad is ours. A goal "off" that gave up (Alt
  held through Alt scrolling for `TP_WAIT_MAX_MS`) or a touchpad switched
  on by hand inside the window is pressed off again at the next key.
- Each switch shows Windows' touchpad icon, now at the first key and 10 s
  after the last. Not tested by key injection (the hook ignores injected
  keys); built, the running `vim.exe` replaced through a graceful quit (the
  old build gives the touchpad back), handed to the user to try.

### Phase 25: the touchpad with mouse mode and hints (2026-11-15)

- "enable touchpad when caps lock is on (mouse is movable using h j k l).
  also, disable the caps lock when move mouse using touchpad
  automatically". "Caps lock on" is mouse mode (`CapsLock` tap), not the
  CapsLock state (`capslock_off` keeps that off). `touchpad_update` ends
  the off window in mouse mode like a pause (`input_mouse_mode_active`;
  entering it posts `WM_APP_STATE_CHANGED`), and `touchpad_note_key` posts
  nothing in mouse mode, so the move keys no longer turn it off at all
  (phase 24's `move_press` call is gone; `input_keys_steering` is the scroll
  flags alone).
- `mouse_exit_px` (default 10, 0 = off, up to 1000): `mouse_proc`'s real
  pointer moves (not injected, not touch, not at `s_own_x` / `s_own_y`) in
  mouse mode go to `mouse_exit_move`, which keeps the first one's point
  (`s_exit_anchor`, reset by every move of ours) and posts
  `WM_INPUT_MOUSE_EXIT` to the input thread once one lands that far away;
  `mouse_exit_leave` calls `leave_mouse_mode` and stamps `s_ptr_phys_tick`
  again, since `leave_mouse_mode` forgets the mouse (`ptr_forget_mouse`)
  and the pointer would hide under the moving finger. The hook cannot tell
  the touchpad from a mouse, so either ends it. Not while `CapsLock` is
  held (mouse mode only while held), a keyboard drag holds the left button,
  a move key is held, or within `MOUSE_EXIT_QUIET_MS` (200) of `own_move`
  (`s_own_tick`): the own-move test compares with the last `SetCursorPos`
  point only, so a key move read after the next one would pass for the
  real mouse, and nothing showed that before (the pointer is shown in mouse
  mode either way).
- "back to default of touchpad after using click elements with
  navigator": `hint.c` `act_at` calls `touchpad_release` after the click
  (or the Alt + label move): the off window ends at once instead of
  `touchpad_back_ms` later. The switch waits for the modifiers in `step`
  as before, so a Shift / Ctrl click held back by `click_when_free` and the
  Ctrl+Win+F24 press each go in one `SendInput` of their own.
- Not tested by key injection; built and handed to the user to try.
- Then "my mistake. disable touchpad while using caps lock": the first
  point was the wrong way round. Mouse mode now keeps the touchpad off for
  as long as it is on (`mouse_mode_off` in `touchpad_update`; the wake
  re-sync counts it too), and leaving mouse mode gives it back at once,
  not `touchpad_back_ms` later: the move keys are the whole of mouse mode,
  and the scroll-key window is still dropped on entering it.
  `touchpad_release` after a hint pick in mouse mode (`f`) changes nothing.
  Each CapsLock tap now shows Windows' touchpad icon twice (off, then on
  at the exit).
- `mouse_exit_px` removed again ("you determine it"): it came from the
  request taken back, with the touchpad off in mouse mode only a USB mouse
  could still trigger it, which nobody asked for, and it put a guess into
  the mouse hook (a move of ours read late passing for the real mouse)
  that could end mouse mode under `h j k l`. `mouse_proc`, `own_move` and
  the input thread's loop are as before phase 25; only the keys end mouse
  mode.

### Phase 26: back to off the whole time, with Alt+T (2026-11-15)

- "return to the first. disable touchpad entirely while vim is working.
  enable/disable using alt + t". Phases 24 and 25 are undone:
  `touchpad.c`, `input.c` (`touchpad_note_key`, `input_keys_steering`),
  `hint.c` (`touchpad_release`), `main.c`, `config.c`
  (`touchpad_back_ms`), `tray.c`, `common.h` and the README are back to
  `f623131`, and the `TouchpadTurnedOff` registry value was deleted from
  the user's machine (with the touchpad off the whole time, the next start
  turns it off anyway; the old rule for a kill applies again).
- `touchpad_hotkey` (default `Alt+T`, `none` = off): `handle_hotkeys`
  posts `WM_APP_TOUCHPAD_TOGGLE` (not while paused; the mask key for its
  Alt like the other Alt hotkeys), `touchpad_toggle` flips `s_flip`, and
  `want_off` (`touchpad_off` XOR `s_flip`) replaces `g_cfg.touchpad_off`
  in `touchpad_update` and the wake check. So `Alt+T` turns the touchpad
  on while vim mouse runs and off at the next press, and with
  `touchpad_off = 0` turns it off instead. Pause and the keyboard lock
  still give it back; resume and unlock follow the flipped state. A reload
  that changes `touchpad_off` drops the flip (`s_cfg_off`); quitting
  forgets it. The press waits in `step` for Alt to come up, as after
  `Alt+p p`. `alt_hotkey_configured` and `snippet.c` `first_key_taken`
  count it (a text shortcut starting with `t` is taken).
- Built; the restart turned the touchpad off (it reads off). Not tested by
  key injection; handed to the user to try `Alt+t`.

### Phase 27: gone without a word (2026-11-16)

- "sometimes the program crashed without warning. improve the entire code
  including speed and efficiency, find the culprit". Nothing in the code
  had faulted: the Application event log (back to July) holds no
  Application Error for `vim.exe`, while five test crashes of a MinGW
  32-bit program made that morning (null write, stack overflow, smashed
  stack, heap overrun, each on a second thread) left one within seconds.
  A process that ends with no such event quit or was ended from outside.
- The culprit was the starter. Every session rebuilt `vim.exe` and started
  it with `Start-Process`, and a process started from a Claude Code session
  sits in a job of the Claude desktop app with
  `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` (flags `0x3C00`; found by
  duplicating the app's job handles and asking `IsProcessInJob`). Windows
  terminates everything in that job when the app exits, restarts or
  updates, which it did on most days (AppXDeploymentServer log: six
  package updates from 11-10 to 11-14, and a forced shutdown at 05:14:28
  on 11-16; the user started `vim.exe` again by hand 67 s later). A
  terminated vim mouse says nothing, and leaves the pointer blank and the
  touchpad off. A `vim.exe` started by Explorer is in a job that ends
  nothing (flags `0x800`).
- `main.c` `leave_starters_job`, first thing in `main`: in a job whose own
  flags allow breakaway, and not started by Explorer
  (`started_by_explorer`, the parent's image name from a Toolhelp
  snapshot), the process starts itself again with
  `CREATE_BREAKAWAY_FROM_JOB` and `--nojob` added to its arguments, and
  ends. Measured: the copy is in no kill-on-close job (breakaway leaves
  every nested job up to the first that forbids it, here the session's
  `0x800` job and the app's `0x3C00` one). `--nojob` given by hand keeps
  it in the job. Where the start fails (the UIAccess build may not start
  itself) it carries on in place. `IsProcessInJob` through
  `GetProcAddress`: MinGW.org's import library lacks it.
- The run record, so an end from outside is never silent again:
  `run_record_start` (after the tray) writes `<settings>.run` next to the
  settings file (`boot=` when Windows started, `since=`), `WM_DESTROY`
  and `WM_ENDSESSION` delete it. One found at startup from this start of
  Windows means the last run did not quit: a line in `vim.log` whatever
  `log` is (`log_always`) and a balloon, "vim mouse was ended last time"
  or "vim mouse crashed last time". `crash_filter`
  (`SetUnhandledExceptionFilter`, chained to MinGW's) hands the exception
  to a thread of its own (a stack overflow leaves the crashed thread no
  stack), which puts the pointer back (`SPI_SETCURSORS`), adds
  `crash=exception C0000005 at vim.exe+0x1234` to the record and writes
  the same to `vim.log`; the crash still reaches Windows Error Reporting.
  `main.c` also logs why it quits (quit hotkey, `WM_CLOSE` from another
  program, the session ending).
- Speed and efficiency, measured before changing anything: the largest
  stack frame is 65 KB (`shortcuts_save`, `-fstack-usage`), the process
  held 47 GDI and 38 USER objects after 22 minutes of use (no leak), and
  it used 3.3% of one core over that time, about 10% while the user
  scrolled: the scan ahead of the hotkey on the scan thread and its 8
  helpers, which is `scan_ahead` doing what it is for. The one cost for
  nothing was `app_log`: with `log = 0` every line was still formatted and
  sent to `OutputDebugString` (an exception raised and caught, then a look
  for a viewer), on the hook thread too. It now returns at once unless
  `log` is on or a debugger is attached. Six delegated read-only audits
  of the modules (opencode) returned no report, so the memory-safety
  check rests on the event log and on spot checks (`handle_key`'s
  `vk > 255` guard, `merge_scan`, the `ClickList` hand-over), not on a
  full read.
- Tested on a test build with its own settings file, the real instance
  quit for the minute: started with `Start-Process`, the copy ran with
  `--nojob` outside the kill-on-close job; killed and started, the "ended
  from outside" line; a remote thread started at address 1, the crash
  line in the record and in `vim.log`, then the "crashed" line at the next
  start; quit and started, nothing. Not tested: a real closing of the
  Claude app with vim mouse started from a session (it would end this
  session), the balloons' look, `WM_ENDSESSION` at a sign-out.

### Phase 28: labels for what a page adds while the hints are open (2026-11-18)

- "some navigators appear late in chrome. i need the fastest reaction".
  Measured first, without touching the user's windows: `tools/late_probe.c`
  and `late_probe.mjs` change a page in a temporary Chrome (a nav added to
  the DOM, `display: none` and `visibility: hidden` lifted, `aria-hidden`
  removed, a `<details>` opened, a fixed nav moved in by `left`, by a
  transform and by a 200 ms transition) and time when UI Automation has the
  element and what the browser reports. Everything but the transform had
  the element in the tree and reported it within about a frame (all within
  the 16 ms resolution of a WinEvent's time): `EVENT_OBJECT_SHOW` and
  `REORDER` (with `IA2_EVENT_TEXT_INSERTED`, 0x11e) on the page window,
  `EVENT_OBJECT_LOCATIONCHANGE` for the moved one. A transform with no
  transition was in the tree as fast but reported nothing; one with a
  transition reached the tree only when the 500 ms location throttle let it
  (469 ms), or at its end (200 ms) with an MSAA hit test every 30 ms. The
  open hints heard none of it: the page watch of phase 14 runs only while
  a page loads, so a nav that appeared after the open waited for the next
  `scan_refresh` (500 ms after the last refresh ended, plus the search).
- `scan_watch` (default 1): an open showing elements over a Chromium page
  watches it from the start (`content_watch` from `start_scan` and
  `adopt_prescan`, the same hooks as `load_watch` through `page_watch`,
  plus `EVENT_OBJECT_LOCATIONCHANGE`) and keeps the hooks for the whole
  open. A report of a page that is in posts `WM_HINT_CONTENT` to the
  overlay, and `load_content_in` starts the refresh on that message
  (`refresh_for_content`), not a timer tick later (a tick is 10 to 16 ms,
  and the first draft paid two: 78 ms from the report to the labels, 31 to
  47 ms without). A refresh whose active window has not answered yet is not
  restarted (`g_refresh_out`): the report is held (`g_content_again`) and
  the next refresh starts when it has (`refresh_answered`), so a page that
  keeps changing cannot starve it. A report during the first scan
  (`g_load_missed`) refreshes once the labels are up, and an open that
  adopts a scan made before the watch started refreshes at once. With
  `log = 1`, "N new labels M ms after the page reported them"
  (`content_answered`); `log = 2` adds a line for every refresh post.
- The live test found the older fault behind "late": the new nav was in
  the refresh (38 elements in) and got no label (`0 new labels`).
  `build_labels` leaves room for late elements by making the first letters
  of the alphabet prefixes, but `alloc_pass` did not know that and handed a
  free prefix out whole as a one-letter label. So the first late elements
  (here the windows merged in after the browser's labels showed) took
  `s`, `d` and `f` and with them 69 codes, and the code was full after
  nine. `build_labels` now records the nodes it expanded (`g_planned`) and
  `alloc_pass` expands them like a shown label's prefix (`planned_prefix`):
  late elements get two-letter codes under them, and a letter the plan
  never expanded is still handed out alone.
- Tested live on the user's machine (log briefly on, the overlay opened by
  message on a maximized temporary Chrome, `late_probe.mjs --open`): an
  inserted nav, a shown nav and an opened `<details>` got their labels 31,
  31 and 47 ms after the browser's report, against the next refresh (up to
  about 600 ms) or never before. No report loop on a page at rest: the
  refreshes themselves make Chrome report nothing. Not covered: a part
  moved in by a transform (no report; the next refresh, see section 7),
  Firefox (no page window to watch), and a background window large enough
  to use up the room before the page's late elements come (seen with an
  800x600 test window over the user's maximized Chrome: 53 of its elements
  merged in first).

### Phase 29: a part that slides in, labelled when it stops (2026-11-18)

- Asked right after phase 28 ("Also speed up menus that slide in by
  animation?": "Yes, do it"). Phase 28 left a part a page moves in by a CSS
  transform to the timed refresh: Chromium keeps a transform's new
  position from UI Automation until its 500 ms location throttle lets it
  out, and only then reports it as a move.
- Measured again, with two more realistic slide-ins in `late_probe.mjs`
  (`offcanvas`: shown and slid in over 300 ms, as Bootstrap's offcanvas
  does; `jsanim`: a script's transform every frame for 300 ms). From the
  page's change to the final position in UI Automation, without and with
  an MSAA hit test every 30 ms: a 200 ms transition 503 and 202 ms; the
  offcanvas 643 and 311 ms (shown at 160 ms mid-slide without, at 30 ms
  still off the page with); the script 499 and 470 ms; an instant
  transform at once both ways, never reported. Every time a position came
  in, `EVENT_OBJECT_LOCATIONCHANGE` came with it (`OBJID_CLIENT`, the
  element's child id), which the watch of phase 28 already turns into a
  refresh: the position only had to be sent.
- `uia_flush_page`: while that watch is on with `scan_flush`
  (`page_watch`, `g_load_flushing`; `load_unhook` stops it), the flush
  thread hit tests the page window every `PAGE_FLUSH_MS` (30), the first
  at once. It goes through MSAA on the page window itself (`page_flush`:
  `WM_GETOBJECT` for `OBJID_CLIENT`, `accHitTest` at the window's middle,
  the object kept between hits), not `flush_at`'s `ElementFromPoint`,
  which would reach the overlay while the hints are open. It has a slot of
  its own beside the settle wait's (`g_fl_page`, `g_fl_every`); the worker
  waits for whichever is due first and posts nothing for it.
  `IAccessibleCaret` became `IAccessibleMsaa`, declared up to
  `accHitTest`, with `msaa_object` shared by `msaa_state`.
- `log = 2` stamps each `vim.log` line to the millisecond (`main.c`
  `stamp_line`), and `late_probe.mjs --open` ends with each open's log
  lines in ms from the page's change; `--lead=ms` changes the page that
  long before the open (a menu button clicked, then the hint key).
- Tested live on the user's machine (log 2 for about 40 s, a maximized
  temporary Chrome): labels 271 ms after a 200 ms transition began (the
  report at 225 ms), 350 ms after a 300 ms offcanvas began (the report of
  its showing at 30 ms found it off the page and labelled nothing; its end
  was reported at 315 ms), and 665 ms for the script (the browser's own
  pace, report at 611 ms). Changed 250 ms before the open, both CSS
  slide-ins were in the first labels: the first hit test goes out with the
  watch, and the browser reported 9 and 16 ms after the open, before the
  scan read the page. On a page at rest no refresh came beyond the timed
  ones.
- Not covered: a part a script moves frame by frame (the browser sends it
  at its own pace whatever is asked) and one moved by a transform with no
  transition and nothing else changing (in the tree at once, never
  reported: the next timed refresh labels it). Both were like that before.

### Phase 30: the magnet's half second is the whole press (2026-11-18)

- "skip magnetize function after pressing h j k l for 0.5 sec after caps
  lock on. if there's another better way of usability, choose that option
  instead." `magnet_skip` (phase 20) already did this on paper, but it
  counted the acceleration's hold time: frozen during a pause and back to
  zero when an axis was released. Over a page full of links, each 200 ms
  pause pushed the cut-off another 200 ms out, so a key held for a second
  or more still stopped on link after link; and turning (`l` held, `j`
  added, `l` let go) started the count again.
- `movement_thread` now times the press itself: `magPressUs` is the tick
  a move key went down with none held (`magPrevKeys`, reset with the rest
  of the burst and after a suspend), and the press lasts until the last
  move key is up, whatever keys change on the way. Once it has run
  `magnet_skip` ms by the clock, pauses included, no pause starts and a
  pause still running ends at once (without the trail's step back), so
  after half a second of holding nothing stands the pointer still. A
  fresh press, a tap and `Shift` work as before; the default stays 500.
- Counting from Caps Lock (mouse mode on) instead was left out: the
  magnet is most use on the last short presses onto a link, which come
  after the long one, and a count from mode on would have turned it off
  for them. Built and handed to the user to try; the hook ignores
  injected keys, so it could not be driven from a script here.

### Phase 31: a touch at the top is blocked, not put back (2026-11-20)

- "while i'm closing the lid, i accidentally touch the upper screen which
  triggers the mouse point to the position. block this behavior" (Galaxy
  Book2 Pro, 1920x1080 Goodix touchscreen), after phase 22's fix had been
  running since 11-12 (the running build of 11-18 had it). Not reproducible
  here (a lid close), and `log = 0` left nothing to read, so the fix covers
  the ways phase 22 could miss: a touch lower than 16 px ("the upper
  screen"), a lift lower than 48 px, and a touch the closing lid cuts off
  so that its lift never comes (phase 22 acted only at the lift).
- `mouse_proc` hands every real touch-made mouse message to
  `touch_message`: a touch begins with its first message, a press, or a
  move `TOUCH_GAP_MS` (1 s) after its last message (a lost lift), and one
  that begins within `touch_top` pixels of its monitor's top (new setting,
  0-1000, default 80, about 12 mm on that screen; 0 = off) has all its
  mouse messages blocked (`return 1`): moves, presses, and a release only
  where its press was blocked. It posts `WM_INPUT_TOUCH_EDGE` (once per
  queued message); `touch_edge_back` on the input thread puts the pointer
  back at `s_rest_pt` if it moved anyway, and again `TOUCH_RECHECK_MS`
  (150 ms) later on a thread timer, in case Windows moved it after the
  hook. Chrome reads `WM_POINTER`, so a tap there still acts; legacy mouse
  apps see nothing. `log = 1` writes "touch: began at x,y" for every touch
  and "blocked" / "pointer back" lines, so a miss can be read next time.
- "same though. i think it's related to chrome bar": Chrome reads its tab
  strip's touches as `WM_POINTER`, so Windows makes no mouse input from
  them and the hook saw nothing (`log = 1` wrote no "touch: began" line),
  yet the pointer still moved there. Now the power window also registers
  the touchscreen as raw input (`register_raw_touch`, HID page 0x0D usage
  0x04, `RIDEV_INPUTSINK`); `raw_input_check` sends HID reports to
  `touch_raw_note`, which starts `TOUCH_TIMER` (15 ms) until no report
  for `TOUCH_QUIET_MS` (300). `touch_raw_check`: the first place a touch
  moves the pointer to (away from `s_rest_pt`) decides it; at the top the
  pointer goes back to `s_rest_pt` at every tick until the touch ends,
  elsewhere it is left alone and becomes the new `s_rest_pt` when the touch
  ends (or the next touch would be judged from the old place). The user's
  test: three touches on Chrome's tab bar and the lid close, pointer moved
  to 1205,3, 1039,37 and 1150,0, each put back ("touch: raw, pointer moved
  to ... (top, putting it back)"). Built with `-Werror` (MinGW.org 6.3).

### Phase 32: typing fast into a box a shortcut opened (2026-11-20)

- "from zendesk, searching macro get inputs (shortcut ctrl+shift+m).
  sometimes, if i focus that and type fast, hjkl works without alt which is
  not intended." The shortcut opens the macro search and the page focuses
  its input a little later; Chromium reports that focus later still (its
  accessibility events are batched), and the window holding the focus
  (`Chrome_RenderWidgetHostHWND`) is the same before and after, so
  `focus_state_run` saw no move. Until the focus event or the next 500 ms
  poll, the cached "no text field" answer from the page stood, and a fast
  `h j k l` scrolled or went back instead of typing.
- `focus_key_passed(vk, mods)`: besides Tab, Enter, Esc and F6 (100 ms as
  before), a key that reaches the app with Ctrl, Alt or Win held, or a
  typed key (`is_typing_key`), while the answer is not "text field",
  forgets the answer through `uia_focus_changed(FOCUS_TYPED_DELAY_MS)`
  (400 ms). The worker asks only once the keys pause that long (each such
  key pushes `g_fx_not_before` on), and `uia_focus_wait` does not wait for
  an ask that cannot start in time, so the bare keys type at once until
  the answer. Inside a known text field nothing is asked. Also from mouse
  mode's Ctrl / Alt / Win pass-through. The cost: after such a key outside
  a text field, a bare key within 0.4 s types instead of acting (section
  5, "Unknown means type the letter"). Built with `-Werror` (MinGW.org
  6.3); not yet tried in Zendesk.

### Phase 33: typing after an Alt shortcut in a popup (2026-11-21)

- An Alt shortcut replayed over a popup bypassed the ordinary focus check.
  A hook test with a cached non-text answer reproduced a missing 400 ms
  refresh for Alt+E and a missing 100 ms refresh for Alt+Tab. The replay
  path now calls the same focus check as a physical shortcut.
- Changing `labelbox.h` now rebuilds both the hint overlay and its layout
  checker. The shutdown test includes `common.h` first so MinGW.org sees
  the same Unicode and Windows API declarations as the application.

### Phase 34: quiet alarms, one ring, a day or every alarm (2026-12-27)

- One order: turning an alarm off for today was too slow. The 30 improvements and their contract are `docs/ALARM_QUIET.md`: one ring left out, a pause of one alarm for days, all alarms off to a date, the same answers offline, the list of rings after a window.
- Tests found, before any release, the phone ring list doubling after a pause was taken back (32 rings for 16: `requiet` merged the rings made while paused with the kept list) and an empty list after a pause longer than the kept list (nothing rang until online). Both are fixed and have `AlarmQuietTest` cases.
- Review found, before any release, a one-time alarm brought back while all alarms were off never ringing again; it now rings once they are back (`e3bfb0c`).
- The server counts a quiet call from its press (`w`), so one sent from an offline phone still silences the ring it was pressed for.
- The alarm page closed at once while the pet was off, though the alarms ring then: the icon's 알람 and a notice's 열기 did nothing. It now needs only the sign-in (`452bbf5`).
- CI's mingw-w64 fails on `format-truncation`, which the local GCC 6.3 never reports: push to a `ci/` branch early, and bound the numbers a short buffer gets.
- Android emulator tests first run in CI: write them early. Four of ours were wrong, not the app: one added the clock offset to a server time, one looked for `skipAt` beside the outbox's `patch` and not in it, one expected a plain space where `clockOf` writes a no-break one, and one touched a row 30 ms after 되돌리기 while the list was drawn again (wait for the change, then find the row anew).
- A view drawn off the screen (`UiShotsTest`) shows a centred one-line text empty until its `onPreDraw` has run: look at a real screenshot (`alarm-real-*` in the ui-shots) before calling a button empty.
- `aimon_swap.py` said "the new build did NOT start" while it ran: it waits for `Aimon.exe.old` to go, the new build tries that delete once, and the file was still held (most likely by the old build's `--alarms` guard). `tools/vim_post alive` (exit code 0) tells whether she runs; the old file could be deleted a minute later.

### Desktop secretary (2026-11-22)

- An opt-in layered Win32 mascot uses local artwork and shortcuts from
  `[secretary]`. A click opens a speech bubble, a drag saves the new position,
  and a right-click calls the existing Vim tray menu at the click point.
- The hint overlay adds the mascot as a native screen target. Hold its drawn
  position while hints are visible and use queued button coordinates so an
  instant `click_return` cannot look like a drag.
- Pass the digits and Escape to the focused speech bubble. Dispatch its
  shortcut after release and use the target application's own fullscreen mode.
  App activation, artwork decoding, and painting stay on the UI thread, outside
  the low-level hook. Settings and reduced motion apply live.
- Include `objbase.h` before `gdiplus.h`. The release runner's MinGW-w64
  headers need the COM property type that the local MinGW.org SDK supplies.
- Kim asked for a character that moves by changing poses. The opt-in sprite
  sheet uses a common drawing origin for idle, bored, grabbed, and clicked
  frames. Dragging applies the grab cycle and releasing lands the character.
  While a click hint is visible, preserve the current frame and hit point.
- The extra sprite sheets add locomotion, rest, and reactions. Travel uses
  varied routes, speeds, and rest times. Planted poses keep a common floor
  line, and the character stops moving near the cursor and during click hints.
- The bubble edits a numbered shortcut, moves between monitors, pauses roaming,
  or returns to the last manual drop point. Saving a slot keeps the other
  assignments and settings. Vim command reactions go through a single
  coalesced hook signal, with painting on the UI thread.
- Keep Tailmon's hint click point in the opaque intersection of the displayed
  poses so the hint remains stable while the character moves. Extra walk and
  attention frames smooth each cycle, and held scroll keys keep animating.
  The nap state discards Vim reactions until the character wakes.
- Normalize the artwork per clip and blend changes from the drawn pose.
  Finish short reactions before playing queued commands. Add intermediate
  frames for the idle, yawn, grab, and click cycles, and use alternating
  front-paw strides in the local walk sheet. Send wheel input through the
  mascot while keeping its click hints, buttons, and drag.
- Tab and Shift+Tab traverse the full shortcut bubble with visible focus.
  Browser shortcuts check the active address and Chromium's open-tab results
  before opening a new tab in the existing browser. The Claude prompt helper
  assembles text locally and opens Claude after an explicit copy.
- Kim clarified that web shortcuts should maximize the browser. Keep the
  existing tab selection, leave any pre-existing full screen, and then use the
  native maximize action. Detailed sheets add more breathing, yawn, grab, and
  click poses. The drawing timer also updates positions in shorter intervals.
- Kim reported that Tailmon looked smaller when grabbed. Match the grab clip
  to the default pose's visible area and leave room for its longer silhouette.
- Kim reported sluggish `d/u/h/j/k/l` over Tailmon and requested a higher
  frame rate. Use an arrow over the character so pointer movement does not
  trigger the link magnet. Resolve the wheel's search window once per press.
  Sample animation every 8 ms on supported Windows and align nearby artwork
  inside a clip before generating intermediate frames.
- Kim clarified that `u/d/j/k` still failed while hovering. Chromium checks
  the window at the wheel coordinates and can discard a forwarded wheel
  message when the mascot covers the page. Make the animation window
  transparent to Win32 hit testing while the mouse hook is available.
  Route button presses against the displayed alpha mask and keep the
  matching release with the press, including a hint click with cursor return.
- Ship the Galaxy Book's eight active Tailmon sheets as executable resources
  so the rolling release and in-app update carry the animation. Fresh settings
  enable Tailmon with the portable Claude shortcut. Existing settings retain
  their enable flag and artwork paths. Restore personal shortcuts separately.
- Kim reported jumps between animations and mismatched size, especially when
  sleeping. Use the currently displayed frame for interrupted transitions. Match
  motion in both directions with face anchors for the original Tailmon sheets.
  Turn into the walk, settle back from either direction, and give the wake and
  landing their own recovery poses. Align the body to the floor and preserve its
  scale through the crouch, curl, and stretch.
- Kim still saw lag and twisting between individual frames and asked for more
  drawings. Bake in-betweens ahead of time for walking, resting, attention,
  grabbing, landing, and handoffs. Play the packaged frames from the animation
  clock. Use the same normalized artwork for the key poses at every monitor scale.
- Kim asked for a cat that behaves naturally instead of following scripts
  (2026-11-23). Commands now start a reaction only while the character sits
  free; others are dropped with no queue, and an event older than 150 ms is
  discarded. Interest falls with repeated commands and returns after 25 s, so
  some commands are ignored. Only a grab stops a playing action; a click opens
  the bubble without a reaction or wake-up. Idle choices use context weights
  with the last choice damped: still, look around, groom, stretch, yawn, walk
  or run, rest, nap. Rest lies down for 15–90 s, then rises or curls up. Naps
  last 2–35 minutes with slow breathing, a rare shift, and a wake-up stretch.
  Grooming, stretching and yawning pause under hints and resume.
- Kim could not reach the controls of **Claude 질문 준비** with mouse mode.
  The keyboard hook passed every key to Vim's own text windows, including the
  mouse-mode key. Pass typing only outside mouse mode and keep the mouse-mode
  key active there.
- Kim still could not select the controls of **Claude 질문 준비**
  (2026-11-23). Click hints skip Vim's own process (UI Automation must not
  query it), so the dialog showed no labels, and Tailmon, a topmost window,
  could cover it and take its clicks. The prompt and the shortcut editor now
  publish their controls as native hint targets (`secretary_dialog_targets`),
  stay topmost only while active, keep the pet from routing presses inside
  them, and keep the pointer visible while in front. Verified on Windows:
  all five prompt controls labelled, dropdown opened by a click over Tailmon.
- The walk sheet draws the hind legs differently from frame to frame (far leg
  pale, dark or missing). No subset of the 16 frames keeps them steady without
  doubling the front-paw jumps, so the flicker needs redrawn frames.

### Tailmon: steady hind legs (2026-11-23)

- Kim asked Tailmon to feel like a living cat and reported the hind legs
  flickering while it walks. walk.png's sixteen cels are not one gait: a
  silhouette scan of the cels found the ground-contact count jump 2 -> 3 -> 4
  -> 2 across cels 6..12, the feet shifting non-monotonically, so cycling all
  sixteen made the baked in-betweens morph between mismatched frames and the
  rear legs flickered while the body bobbed (cel height varies there too).
- Cels 13,14,15,0,1,2,3,4,5 are one contiguous run, in the sheet's own forward
  order, with a constant two-contact topology, the hind foot sliding
  monotonically and near-constant body height. Loop that run FORWARD only
  (`walk_detail_cycle`, indexed by the gait phase) instead of all sixteen.
  Engine-only: the embedded sheets and motion.bin are untouched, so no re-bake
  and no RIFE.
- First attempt ping-ponged the run (13..5..13); Kim reported the legs then
  looked like they walked backwards, because the reverse half plays the gait
  against its drawn direction. Forward only fixed that. The one skipped step,
  cel 5 -> 13 where the dropped swing cels were, is a short cross-fade of
  adjacent key poses rather than a hard cut. Lesson: a curated walk sub-cycle
  must stay in the sheet's forward order; never play gait cels in reverse to
  close a loop.
- Verified by the silhouette scan (the cycle emits only the nine consistent
  cels, never 6..12), a clean `-Werror` build, and a run of the built exe that
  loaded the bundled art and showed the 164x196 mascot window without crashing.
  The engine measures each cel's floor and scale per group, so the curated run
  keeps the floor line and body scale it already had. The flicker that remains
  in the swing (cels 6..12) is drawn into walk.png and would need those cels
  redrawn; Tailmon is a copyrighted character this project does not redraw, so
  owner-supplied corrected walk frames would drop in through the sheet keys.

### Tailmon: exploring and playful scampers (2026-11-23)

- Once the walk read right, Kim asked for more behaviour variety. The idle
  engine (`pick_behaviour`) already weighted walk, groom, rest, nap, look,
  stretch, yawn and still by context; add two more, both re-sequencing the
  existing cels (no new art): explore and scamper.
- Explore is a shorter, deliberate walk that ends by looking around the new
  spot: the walk sets `pet_motion.then_look`, and when it settles `PET_SETTLE`
  starts `PET_LOOK` instead of idling. Scamper is a short dash: `start_walk`
  runs the fast gait over a short distance and does not stop for the pointer.
  `start_walk` branches on `pet_motion.walk_kind` (0 roam, 1 explore, 2
  scamper), set in `pick_behaviour` right before the call.
- Both are weighted modestly and only when roaming is on and the sheets are
  loaded (explore also needs the attention sheet for its look), with the same
  anti-repetition damping as the rest. A new `[secretary] play` setting
  (default 1) gates them; `play = 0` leaves the earlier behaviour set. The
  default, parser and written template are in `config.c`, the help row in
  `tray.c`, the key and example in `README.md`: every new behaviour keeps an
  off switch.
- No drawings were made: explore and scamper only re-order and re-time cels
  Tailmon already ships with.

### Tailmon: both front paws step (2026-11-24)

- After the forward-only walk (d047800) Kim reported the front legs moving
  weirdly. Cause: walk.png's 16 cels are one stride, the far front paw swinging
  forward in cels 1..5 and the near one in 8..11. The 13..5 loop dropped the
  near paw's swing, so it never stepped. At the 5 -> 13 seam, which has no
  prepared in-betweens, the two front paws swapped places in a 40 ms dissolve:
  the near paw jumped about 50 px forward and the far one back, once per loop.
- Loop 13,14,15,0..6,9,10 (`walk_detail_cycle[12]`), still forward only. The
  near paw now steps 176 -> 198 -> 222 -> 232 px (cel 6, lifted 9, lifted 10,
  13). Cels 7, 8 and 11, 12 stay out because their baked in-betweens smear the
  hind legs (seen when rendering motion.bin's 7>8, 8>9 and 10>11 frames). The
  two unprepared seams, 6 -> 9 and 10 -> 13, were smaller than 5 -> 13 in a
  leg-silhouette XOR (front 959 and 805 px against 1291). They cross-fade
  linearly over the whole step (`paint_atlas_pose`: a same-clip walk step
  with no prepared motion blends for `cue.duration - 16` ms, minimum 40 ms,
  instead of a fixed 40 ms).
- `tools/bake_tailmon_motion.py` lists both seams (70-73, 74-77, 7 frames).
  The same day Kim approved installing RIFE NCNN Vulkan 20221029 on the
  desktop PC (`%LOCALAPPDATA%\rife-ncnn-vulkan`). The bake with `--reuse` kept
  all 454 earlier transitions byte-identical and added RIFE in-betweens for
  the two seams. motion.bin went from 17,308,802 to 17,425,220 bytes (budget
  17,450,000) and vim.exe to 33,222,038 bytes (updater limit 32 MiB). The
  whole-step cross-fade remains only as the fallback for a pack without them.
- The first bake attempt would have dropped two sleep transitions (36-38,
  37-38) and cut 36-37 and 38-39 from 7 frames to 3. cbfa6ef had split the
  `sleeping` clip into `sleep_breath` and `sleep_shift`, and the bake script
  still keyed its loop and 7-frame sets on the old name. The script now names
  both clips and lists the breath-to-shift edges, so a bake reproduces the
  shipped pack.
- Verified by decoding motion.bin in Python and replaying both loops as the
  engine plays them (prepared frames per baked pair, cross-fade otherwise):
  the old seam shows the paws swapping in one blended frame, the new one a
  forward step in three hops. The baked seams show the paw moving through
  RIFE in-betweens with no double image. Clean `-Werror` build. A probe
  linked against the built resources found the 70-73 and 74-77 edges (7
  frames each, both directions). The rebuilt vim.exe ran with the 164x196
  Tailmon window visible.

### Tailmon: kept above Chrome's topmost window (2026-11-25)

- Kim: Tailmon missing on virtual desktop 1 but shown on 2 and 3; "chrome
  overrides tailmon". On desktop 1 Chrome's maximized main window carried
  `WS_EX_TOPMOST` (ex style 0x200108; set by Chrome itself, not by vim
  mouse). Windows stacks the most recently raised topmost window first, so
  Chrome sat above the topmost pet window. Tool windows are not tied to a
  virtual desktop, so on 2 and 3, with no topmost Chrome, Tailmon showed.
- `secretary.c` `keep_above_foreign_topmost`, run from `frame()` every
  500 ms while the hints are closed: walks the z-order above the pet
  (`GW_HWNDPREV`) for a visible, uncloaked, unowned, non-tool, non-minimized
  topmost window of another process that overlaps it, and inserts the pet
  (and a visible bubble) just below the window above the highest one. Owned
  popups (Chrome menus, tooltips), the taskbar, windows on other virtual
  desktops (`input_window_cloaked`, now exported from `input.c`) and vim
  mouse's own windows (hint overlay, active dialogs) keep their place. Logs
  once per covering window.
- Verified: a clean `-Werror` build of every file; with the rebuilt exe a
  probe re-raised Chrome above the pet twice and the pet was back on top
  after 550 and 350 ms. `mingw32-make` failed in the agent shell with
  "INTERNAL: readdir"; the same gcc/windres commands run one by one built it.
- Same day, Kim: "tailmon disappears in a sec when i change url while
  browsing (flickers)". A WinEvent probe on Chrome's process showed the cause:
  on every navigation Chrome shows its status bubble ("Loading...", link
  URLs), an owned topmost popup (ex 0x82000a8: topmost, tool window,
  click-through, layered, no-activate), which the first rule skipped as an
  owned popup and which covered the pet for about 500 ms.
- Rule now: also lift her above click-through (`WS_EX_TRANSPARENT`) topmost
  windows, owned or not; clickable owned popups (menus, dropdowns) still stay
  above her. `watch_topmost` hooks SHOW..REORDER, LOCATIONCHANGE and
  FOREGROUND (out of context, own process skipped) so she rises on the event,
  and the frame check runs every 100 ms instead of 500 for z-order changes
  that raise no event. At most 20 raises a second, so a program that also
  forces itself on top cannot start a raise loop.
- Verified: a test popup shaped like the bubble shown over the pet was below
  her again in 0.2-4.6 ms; a bare SetWindowPos z-order change (no event)
  within the 100 ms check; a clickable owned topmost popup stayed above her
  for 3 s. With a 5 ms coverage probe on Chrome during four navigations the
  bubble showed and the pet was never covered (before: covered ~500 ms per
  navigation). vim.exe used 0.33 s CPU over 5 s with the hooks running.
- Same day, Kim: still flickers "sometimes when i shift+g or gg", then
  "between desktop shift (ctrl+win+< >)", "especially to the screen of
  chrome". A 6 ms monitor during Kim's real use (keys, covering windows, the
  pet's style and painted pixels) showed Chrome's main window above the pet
  for 16-90 ms about a dozen times a minute, also with no input: Chrome
  re-raises its topmost window by itself (seen about every 3 s with the log
  on) through a bare z-order change that fires no WinEvent, and switching to
  its desktop uncloaks it, which fires no SHOW and comes after FOREGROUND, while
  it is still cloaked. Not the scroll gesture: g g / Shift+G play reaction cels
  52-55, every edge of which is baked (the scroll sheet is not bundled).
- `watch_topmost` also hooks EVENT_OBJECT_CLOAKED..UNCLOAKED (0x8017-0x8018,
  defined locally for MinGW.org), and `frame()` runs
  `keep_above_foreign_topmost` every frame (8-16 ms) instead of every
  100 ms; it walks only the windows above the pet.
- Verified: with the rebuilt exe and six Ctrl+Win+Left/Right desktop
  switches the monitor never saw the pet covered (before: Chrome over her for
  1.6 s during the same switches with the 100 ms check); vim.exe used 0.52-0.70
  s CPU per 10 s, as before.

### Tailmon: bubble, shortcut tabs, staying on top, frame pacing (2026-11-25)

- Kim: "remove vim 힌트, claude 질문준비 from tailmon". The bubble lists only
  the buttons that apply (`actions`, `action_count`, `action_label`):
  **다음 화면** only with two or more monitors (its single-monitor stand-in
  **Vim 힌트** is gone; `Alt+F` does that), and the Claude prompt helper is
  removed with `secretary_prompt.c` (`SECRETARY_DIALOG_PROMPT`,
  `secretary_open_claude` gone; the shortcut editor is the only Vim dialog).
- Kim: "implement useful function for tailmon. no useless function". New
  **이 페이지 추가**: when Chrome or Edge was in front as the bubble opened and
  a slot is free, `uia_read_browser_page` reads the address bar (https:// put
  back: the bar drops it, and www.) and the active tab's title;
  `secretary_page_result` saves "title up to ` - ` or ` | `" | URL in the
  first free slot (`secretary_save_setting`) and confirms in a balloon. A page
  already in a slot is reported instead; a search or an internal page
  (no dotted host) is refused.
- Kim: "when 바로가기, instead of manually typing url to the search bar,
  directly open the tab from existing opened browser". The lookup typed
  `@tabs` and the URL into the address bar and picked Chromium's "switch to
  this tab" suggestion. `uia.c` now only reads and selects (`find_open_tab`):
  first a window whose address bar shows the page; then, per window, a tab
  (class `Tab` in the `TabStrip`) named after the title remembered for that
  URL (`HKCU\Software\vim mouse\Secretary\Tabs`, written by `learn_title`
  once a shortcut's tab shows the same title twice, 500 ms apart) or after the
  page's address (a page without a title), selected with
  `SelectionItem.Select` and kept only when the address bar then shows the
  page (or, matched by title, its site); otherwise the previous tab is
  selected again. Only then does the window come to the front and maximize;
  with no match the page opens in a new tab of the open browser. The lookup
  starts at once instead of after the old 350 ms wait for the maximize.
- Verified with a harness on an isolated Chrome (temporary profile, minimized
  window, three tabs; nothing typed): the active tab found in 140 ms; a tab by
  its remembered title, named "Example Domain - Memory usage - 18.2 MB",
  selected and confirmed in 200 ms; an untitled page by its address; an
  unknown page reported missing in 60-110 ms. The untitled tab was named
  `google.com/robots.txt` (www. elided, like the address bar), which the first
  version missed.
- Kim: "add transparency to navigator (currently solid yellow) so no
  interruption of seeing screen". `opacity` default 235 -> 150. The overlay is
  one colour-keyed layered window, so the letters fade with the fill; 150 keeps
  them readable. Kim's own `vim.ini` set from 235 to 150.
- Kim: "make tailmon visible instead of intermittent flickering". Chrome's
  maximized main window was topmost again (ex 0x200108) and kept re-raising
  itself; every raise hid her until the next frame. `keep_above_foreign_topmost`
  now makes a maximized topmost `Chrome_WidgetWin_1` window of another process
  an ordinary window (`demote_maximized`: `HWND_NOTOPMOST` with
  `SWP_ASYNCWINDOWPOS`, so a hung browser cannot block the UI thread): above
  her on every frame, and below her in the topmost band four times a second,
  before it can cover her. Raises and demotions share the 20-a-second limit
  (`may_restack`). Other topmost windows and click-through overlays are still
  passed as before. Verified: after the restart Chrome's ex style was 0x200100
  (not topmost) and the taskbar was untouched.
- Kim: "improve code efficiency for less lag". The pet drew a frame every
  8 ms, twice per refresh of the 59 Hz screen, and the compositor showed only
  the second. It now draws one frame per display refresh, 4 ms before the
  vertical blank (`arm_frame_timer`: `DwmGetCompositionTimingInfo`, a 292-byte
  packed `DWM_TIMING_INFO` checked on this machine, period and blank re-read
  every second, 60 Hz without DWM; the one-shot high-resolution timer is
  re-armed by its own callback). Blended frames no longer measure the sprite
  (`ensure_measured` measures on demand for the bubble and the hints;
  `sprite_has_ink` still keeps an empty frame off screen), the hit mask is
  built eight pixels per byte, and the EVENT_OBJECT_LOCATIONCHANGE hook is gone:
  it brought every pointer and caret move in the system to the UI thread.
  `frame_interval` replaces `FRAME_MS` where a frame's length matters (the
  interrupted-blend test, the bridge).
- Measured with temporary frame counters (not committed), each build with a
  fresh settings file on this 60 Hz screen: the old loop ran 1201-1208 frames
  per 10 s, the new one 598-600. An idle frame costs 30-35 us; a drawn frame
  (pose, blend, `UpdateLayeredWindow`, hit mask) about 0.8 ms, and during
  movement and blends the old loop drew up to twice as many of them for the
  same picture. Total CPU samples during Kim's own use (hints open, pages
  scanned) mixed in other work and are not a fair comparison.
- Checked: `-Werror` build of every file and of the CI probe targets with
  MinGW.org GCC 6.3; the rebuilt exe running with Kim's settings.
- Kim (2026-11-26): "texts should not be transparent". One alpha for the
  whole colour-keyed window faded the letters with the fill. The overlay now
  uses per-pixel alpha (`UpdateLayeredWindow`, no `SetLayeredWindowAttributes`,
  which would block it): the drawing code is unchanged and draws into the
  same 32-bit buffers; `present_frame` converts the changed part into a third
  buffer (key colour clear, the label fill and the two status-bar fills at
  `opacity`, everything else opaque) and pushes it; `paint_blank` pushes a
  clear frame. Checked on a screen capture with the hints open: an address
  bar's letters show through a label's fill while the label's letters are
  solid.
- Kim: "designate tailmon shortcut for shift+shift (when on text input,
  alt+shift+shift)". `input.c` `shift_tap_watch` (in `kb_proc`, real keys
  only, nothing swallowed or injected): Shift down and up alone in under
  400 ms, twice, the second up within 400 ms of the first, posts
  `WM_APP_SECRETARY_TOGGLE`; in a text field (`uia_focus_state`) Alt must be
  held through both; any other key or a mouse button starts over; off while
  paused, locked or capturing. `secretary_toggle_bubble` opens the bubble as a
  click does, or closes it. New `[secretary] shift_tap` (default 1). Not
  testable by injection (the watch skips injected keys): Kim tests.
- Kim: "shift+shift again for close that". An open bubble has the focus,
  but `uia_focus_state` still held the app's text field (Vim's own windows
  are never asked), so a plain double Shift was taken as typing. While the
  bubble is open (`secretary_bubble_open`) the text-field rule does not
  apply.
- Kim: still no close. Measured with a diagnostic build that took injected
  keys and logged every step: the toggle opened the bubble, and from then on
  the keyboard hook got no key at all while the bubble was in front (raw
  input arrived, `raw_input_check` reinstalled the hook, still nothing; the
  input thread answered a 50 ms ping and no hook, mouse or focus callback ran
  20 ms or more). A standalone test (a hook on one thread, a window shaped
  like the bubble on another) got every key, so something in vim mouse's own
  setup stops the calls: not yet found. The bubble now closes itself on Shift
  twice from its own WM_KEYDOWN / WM_KEYUP (`bubble_shift_*`), and the hook
  ignores Shift while the bubble has the focus so it cannot reopen it.
  Verified: open and close twice in a row by injected Shift taps. Also: a
  Shift down the hook saw without its release made the next real tap count
  from that old press; a down more than 600 ms after the last one is now a
  new press.
- Cause found (same day, Kim: "investigate"). A standalone program (the
  hook on one thread, its own window in front, F24 taps) got 4 of 4 keys,
  and still 4 of 4 with a mouse hook, HIGHEST priority, focus WinEvents or a
  layered topmost tool window; with the raw keyboard registration
  (`RIDEV_INPUTSINK`, the hook check) on any thread, 1 of 4, every run.
  Windows calls the low-level hook of a process that takes raw keyboard
  input only for the first key while that process's own window is in front.
  So Tailmon's bubble, the help window and Vim's dialogs got no Vim keys, and
  `raw_input_check` took the silence for a dead hook. `raw_keyboard_follow`
  drops the registration while one of our windows is in front and makes it
  again when another program's is: on EVENT_SYSTEM_FOREGROUND (own process
  included, using the event's window, since GetForegroundWindow can still
  name the previous one), on `input_own_window_front` (posted by the bubble
  as it opens: the event did not come when a bubble was shown again) and
  every 250 ms (`RAW_FG_TIMER`). Verified in vim mouse with logging: four
  open/close rounds by Shift taps, the hook saw 8 of 8 Shift releases with
  the bubble in front and no hook was reported removed (before: 0 of 8 and
  a removal each round). The bubble's own Shift handling stays as a
  second line.
- Kim: "always disable sticky keys". New `sticky_keys_off` (default 1):
  `main.c` turns off Sticky Keys and their shortcut (Shift five times, which
  asks to turn them on) at start and on every reload, saved in the profile
  (`SPI_SETSTICKYKEYS`, `SPIF_UPDATEINIFILE`), only when one is on. With
  Shift twice opening Tailmon, Shift is tapped often. Verified: the
  shortcut switched back on (flags 0x1FE) was off again (0x1F2, registry 498)
  after vim.exe started.

### `>>` / `<<` move the browser tab (2026-11-26)

- Kim: "impelement >> and << for browser tab shifting to the right and left
  (move current tab to the right or left)". New `tab_move_tap_ms` (default
  1000, 0-3000; 0 = off; needs `bare_keys`). `input.c`
  `tab_move_key_down`, on `handle_down` right after the pinch zoom: Shift +
  `.` or `,` (no other modifier), a browser in front (`hold_window_ok`), no
  menu (`popup_open`) and the focus answer `FOCUS_OTHER` (the bare keys'
  100 ms wait) swallow the press; the same key again within the window
  posts `WM_INPUT_TAB_MOVE` with the foreground window. Any other key in
  between drops the first tap (`s_tabmv_vk`, also cleared in
  `reset_key_state`). Otherwise `>` and `<` type as before.
- The move is the browser's own Ctrl+Shift+PageDown / PageUp, sent on the
  second press. The first version (`9199a50`) waited until Shift was up, to
  keep section 5's rule against injecting modifiers next to held ones; Kim:
  "why << and >> activate on release instead of pressing? i haven't
  preferred such mechanism ever". Now the input thread (`tab_move_now`, on
  `WM_INPUT_TAB_MOVE` right after the hook) uses the Shift the user is
  holding for the `>` and injects only Ctrl and the page key in one
  `SendInput` call: no injected Shift, so nothing races the physical one,
  and Ctrl only while the hook's key state (`s_down`) has no Ctrl, Alt or
  Win down (else dropped). If Shift is already up (a very quick tap) the
  whole chord goes out. Dropped too when another window came to the front.
  `log = 1` writes a "tab move:" line for each step. Rule for later keys:
  act on the press, never on a release, unless the user asks otherwise.
- Not done in z: a web page cannot move a browser tab, so this lives in
  vim mouse, which already owns the bare keys in browsers. The same day z's
  own `f` labels dropped the letters vim mouse takes bare (`f h j k l u d
  g`): a z label holding one made vim mouse scroll or go back, which closed
  z's labels with nothing clicked ("button not pressed ... have to activate
  f again"). A theory that `click_return`'s `SetCursorPos` overtook the
  hint click's button events was tested and dropped: 900 clicks into a test
  window, old and stamped-absolute methods, all landed on the point.
- Built with MinGW.org GCC 6.3 and `-Werror`. Not yet tried on the user's
  Chrome (the running vim.exe was left alone): update from the tray, then
  `>>` / `<<` on a page.
- Kim: "back to default transparency of v. i cannot read texts properly".
  With the fill at 150 a busy page showed through behind the dark letters.
  `opacity` default 150 -> 235 (the value before 2026-11-25); letters and
  borders stay opaque (per-pixel alpha). Kim's own `vim.ini` 150 -> 235.

### `Esc` leaves a text field in every program (2026-11-28)

- Kim: "not only disable text input focus on browser, make esc to escape
  from input focus from any programs". `esc_unfocus = 3`, the new default
  (range 0-3): browsers move the focus to the page as before, apps on web
  content (Electron, WebView2) the same way as with 2, and every other
  program has its window's keyboard focus cleared (`uia.c` `leave_blank`:
  `AttachThreadInput` to the app's thread, `SetFocus(NULL)`, detach). A
  native window cannot be given a "page": focusing the window itself
  bounces the focus back to its edit control in `WM_SETFOCUS` (phase 15),
  so the focus goes nowhere. The window stays active; Windows hands keys
  to it as `WM_SYSKEYDOWN`, so letters type nothing (an unused one beeps),
  `Tab` does not refocus, a click or switching away and back does.
- `focus_classify` answers `FOCUS_OTHER` while the window Esc cleared
  (`g_lv_blank`) is in front with no focus window and no menu, so the keys
  without Alt work at once (a bare top window says `FOCUS_UNKNOWN`
  otherwise and they would type).
- Same guards as phase 15: armed at the press, acted on after the release
  only if the focus is still in a text field of the same window (an `Esc`
  that closed a dialog or KakaoTalk's chat window does nothing). Never in
  terminals and whole-window editors (`terminal_root`: Windows Terminal,
  the console, PuTTY, mintty, Vim, Emacs), where `Esc` is the program's
  key (Claude Code's interrupt, vim). Only `Esc`: `hold_unfocus` and
  `alt_unfocus` keep level 1's browsers at 3 (`leave_level`), so a held
  `j` or an Alt key in Notepad or VS Code still types / acts as before.
- Kim's `vim.ini` sets no `esc_unfocus`, so the new default applies.

### Tailmon: continuous walks, settling into sleep, and varied idle (2026-11-28)

- Kim reported that the walk, sleep entry, and idle still looked unnatural and
  requested triple the frame density and more randomized idle. The old player
  treated the arriving cel as a reaction target: it limited its blend time,
  held the pose for the rest of its beat, and guessed gait timing from speed
  even while the cat was accelerating. Timed clips now sample a path from
  its source cel across the full authored interval. Walks sample the forward
  gait by distance traveled and cap vertical drift. Scampers use the running
  cels.
- The nap can enter through a full lower-head, loaf, and curl sequence or
  resume from a resting loaf. Slow breathing, a rare shift, and waking share
  the same curled drawing at the seam. Breath tempo and the interval between
  idle accents vary. Blinks, slow blinks, glances and listening take turns
  between breaths. Looking and grooming also have short and long versions.
- The motion bake derives the detailed walk edges from the actual playback
  order. Walk and sleep-entry transitions use 23 prepared in-betweens each
  (previously seven on the main route), and the sleep breath uses 47.
  Retiring unused handoffs keeps the executable within the updater's 32 MiB
  limit. The key drawings and their normalized coordinates are shared with
  the previous build.

### Tailmon: even stride, active dozing and stretch recovery (2026-11-28)

- Kim reported that the walk still limped, dozing still appeared static, and
  a stray pose flashed after stretching. The walk now gives its skipped
  intervals the same travel distance that the original stride allotted them.
  The stance at a stop blends from the visible gait phase.
- Eleven new poses derived from the shipped artwork add a drowsy nod, a
  breathing loaf, weight shifts and tail tuck, a stretch recovery, and three
  idle accents. Both stretch lengths finish on the pose used by idle.
  A resting loaf keeps breathing and completes the cycle before transitioning.
- The embedded VTM3 pack groups compatible indexed frames in LZMS blocks,
  encoding adjacent index planes as deltas. It holds 6,323 distinct visible
  frames, up from 2,058, within the installed updater's 32 MiB limit.
  The player decodes a block at a time and reuses it while sampling motion.
  Custom sheet settings stay compatible, including the optional scroll sheet.

### Tailmon: 24 separate GPT Image animations (2026-11-28)

- Kim clarified that the request was for new behaviors with their own PNGs
  and asked for the drawings to be generated with GPT Image. Twenty-four
  four-drawing sheets supply 24 transparent animation PNGs, including a paw
  wave, ear scratch, side tumble, play bow, and tail chase. The idle player
  mixes these routines with the original gestures between breaths.
- The packer appends the animation frames after the existing VTM3 transitions.
  Old transitions retain their indexed pixels. Each new routine shares the
  bundled sitting endpoint to make its entry and exit meet idle. RIFE can
  leave faint double silhouettes across large pose changes. Such intervals
  carry a clean key drawing along the motion instead.
- Recompress the embedded neutral pose sheet after clearing RGB where alpha
  is zero. This frees about 860 kB inside the executable. The canonical
  source PNG keeps its original bytes. Existing external copies are recognized
  by comparing decoded premultiplied pixels if the file bytes differ.

### Tailmon: drawn bridges and connected actions (2026-11-28)

- Kim asked for bridge animations with more frames and more natural motion.
  GPT Image drew 72 new entry, mid-action, and recovery poses against the
  original endpoint drawings. Each of the 24 clips now has 33 timed frames
  at 33 ms per frame, up from 21 at 50 ms. The new drawings trace the same
  floor and motion path as their neighboring cels.
- An idle routine can lead into one other routine through the shared seated
  pose. After a pair, Tailmon returns to breathing. The VTM3 directory records
  the new cadence and the player also accepts the earlier 50 ms routines.
- The eight embedded PNG sheets use lossless recompression of visible
  pixels to keep the release within the installed updater's size limit.
  External copies of the original sheets still use the bundled motions.

### Tailmon: where the new routines still cut, and no sliding stills (2026-11-28)

- Kim: "newly added motions are mostly awkward". Measured over the 24
  routines: 40 of their 192 intervals (93 of 576 in-betweens) are pose
  changes RIFE cannot follow (it ghosts): lying down, rolling, turning, the
  pounce, the play bow. Ten routines have none (air swat, head tilt, ear
  radar, face wash, giggle, paw shake, paw wave, peekaboo, stargaze, wink);
  the pounce has six, the one-paw stretch five, the belly offer and play bow
  four. Moving the second drawing onto the first before interpolating, then
  halving the gap twice, rescued none of the 40: they need drawn in-betweens.
- The fallback carried each still drawing toward the next by its bounding
  box centre, so lying down or getting up slid a frozen cat sideways before
  it snapped. It now carries the floor contact (what a hop or pounce really
  moves), and an interval whose halfway frame is clean holds the neighbouring
  drawing for a ghosted frame instead of mixing copies with interpolated
  frames (a flicker). Clips with no ghosting are unchanged.
- The image generator refused the first sheet of 40 halfway drawings (its
  safety system, no reason given); they were not retried. With drawn halfway
  poses for those intervals RIFE only has to cover the small steps around
  them, which it does for every interval it already handles.

### Tailmon: drawn halfway poses for the gaps RIFE cannot follow (2026-11-28)

- Kim had GPT Image draw the 40 missing halfway poses from each gap's two
  drawings (`assets/tailmon/midpoints`). The assembler's `--midpoints` makes
  each one the middle of its gap; RIFE draws the quarter steps either side.
- Placed by the bridges' rule (the average box height of the two endpoints),
  several came out 10-20 % smaller than the cat on either side (glove area),
  and one tail-windmill step overlapped its neighbour by 0.13. Each drawing is
  now sized (-15 % to +25 %) and moved (12 px either way) to the placement
  whose smaller overlap with its two neighbours is largest.
- RIFE still ghosts on 37 of the 80 quarter steps, 27 of them from the
  earlier drawing to the halfway pose (doubled face or paws); those hold the
  drawing they leave, so the jump there is half the old one. Steps whose silhouettes overlap less than 0.5 went from 26 to
  21, and the worst step of each of the ten changed routines improved (pounce
  0.32 -> 0.39, tail windmill 0.32 -> 0.42, side tumble 0.41 -> 0.50).

### Tailmon continuity between idle actions (2026-11-28)

- Kim reported that Tailmon's actions still looked laggy and asked to connect
  every motion. GPT Image drew 37 quarter poses to replace the remaining
  repeated samples, plus six poses for the tail-windmill sweep and curl.
  Keep her seated head aligned during the sweep rather than moving the cat
  sideways as the tail extends.
- All 24 actions play at a steady 33 ms per frame. She can chain two to four
  different routines through the same seated drawing, played once at each
  join. The next action retains elapsed time when a display tick arrives late.
- The 24 clips have no remaining identical adjacent samples, down from 37.
  Steps with less than 0.50 silhouette overlap fell from 21 to eight. The
  Windows renderer exercised all 552 ordered distinct pairs in both facing
  directions at 125% and 200% DPI. Older 50 ms routines retain their cadence.

### More Tailmon in-betweens at the same pace (2026-11-28)

- Kim found the previous pass better and requested more in-betweens. GPT Image
  generated 48 drafts. Comparing the drawings in sequence kept 29 across 11
  actions, adding 27 net frame samples. The roll and recovery, pounce takeoff,
  play bow, and sniff received the most detailed changes.
- The player fits the denser routines into their existing duration. It still
  shows the same single seated frame between actions. The longest clip now
  has 39 frames. The original 50 ms packs still play on their original clock.
- Adjacent silhouette overlaps below 0.50 fell from eight to two, and the
  worst overlap rose from 0.407 to 0.492. The Windows test replayed every frame
  and all 552 ordered action pairs facing both ways at 125% and 200% DPI.

### Tailmon playback aligned to the display (2026-11-28)

- Kim still saw stutter in some actions. Fitting all routines into the same
  duration made the longer clips alternate between one and two display
  refreshes per drawing. On the 60 Hz display, the old clock gave 54
  drawings across the routines a single refresh. The new clock holds every
  drawing for two refreshes at 60 Hz and chooses a consistent hold on
  other refresh rates. The longer actions use more time to show all their
  drawings at this cadence.
- During a held refresh, decode the next routine drawing. This gives the
  renderer time to prepare the next compressed block before it needs to
  paint it. The original 50 ms timing and motion-pack format still work.
- GPT Image generated 36 drafts. The 22 selected drawings revise six actions,
  including the bow, roll recovery, stretch, pounce, sniff and tail chase.
  The bow's largest silhouette-centre reversal dropped from 14.4 to
  8.7 pixels, and the roll's dropped from 14.9 to 10.9. Large silhouette
  changes across all clips fell from two to one.
- Replayed all 552 ordered pairs in both orientations at 60, 120 and 144 Hz
  with timing jitter. The playback probe checks that every drawing uses
  the scheduled number of display refreshes.

### Tailmon direct action bridges (2026-11-29)

- Added 100 directed bridges covering all 24 idle actions. Every action has
  at least four outgoing and four incoming bridges. The seven-frame previews
  combine three exit poses, one midpoint, and three entry poses.
- GPT Image produced a midpoint draft for each route. The bridges use 69 new
  drawings and 31 drawings selected from the existing clips. Selection
  compared silhouette overlap and direction of travel across the cut. Across
  the 100 previews, the lowest adjacent silhouette overlap was 0.585.
- During a direct join, the desktop app plays the midpoint at the regular
  display cadence and continues partway into the next action. The renderer
  predecodes across both sides of the join. It can still select the shared
  seated join. The resource stores only the 100 extra midpoints and the
  existing 7,110 packed frames decode to identical pixels.
- Verified all 100 direct joins in both facings and all 552 seated joins at
  60, 120, and 144 Hz. The older 50 ms pack still plays. Keep the 32 MiB
  updater limit in the release check.

### Tailmon bridge drawings 101–200 (2026-11-29)

- Added 100 newly drawn midpoints on 100 additional action pairs. Across both
  batches, each of the 24 actions has eight or more incoming bridges and eight
  or more outgoing bridges.
- The new pose for each join is aligned to its outgoing and incoming frames.
  The individual seven-frame previews retain three drawings on each side.
  Six difficult joins got a second drawing pass. The weakest adjacent
  silhouette overlap rose from 0.467 to 0.598.
- Fit the second batch into the executable by reordering indexed palettes
  before LZMS compression. Palette reordering preserves the pixels and the
  VTM3 motion format. Of 7,216 previous frames, 7,212 decode to identical
  pixels. The four bridges that share a block with the new batch use a
  slightly different palette. The runtime still reads the original 50 ms packs.
- Replayed all 200 direct bridges facing both ways and all 552 seated joins
  at 60, 120, and 144 Hz. The release stays within the 32 MiB update limit.

### Tailmon's white fur (2026-11-29)

- Kim noticed that the new Tailmon drawings looked reddish. Matched the fur
  highlights in both batches of action bridges and throughout the 24 idle
  clips to the original seated drawing. Corrected 197 of 200 bridges and 734
  of 822 idle drawings. The correction preserves transparency, outlines, and
  saturated details such as the pink ears and yellow gloves.
- Updated the PNGs and rebaked the embedded motion pack. Use the fur
  normalization step after placing new drawings so the fur doesn't change
  color at joins between actions.

### Give Tailmon time to settle (2026-11-29)

The idle player previously queued two to four routines at one fixed speed.
The desktop now favors watching and self-care, with slower drawings for quiet
gestures and quicker ones for play. A bout usually ends after one routine.
At most one related follow-up can play. After the final recovery drawing the
idle and roaming schedulers both allow time to settle. Fresh command reactions are at least
three seconds apart and leave an ongoing idle gesture alone.
Check both clocks when
tuning pauses, since roaming can otherwise start on the last frame of a clip.

### Keep Tailmon's face clear during motion (2026-11-29)

Kim saw brief facial distortion during playback. Replaced 37 smeared
intermediate drawings in 12 idle clips with adjacent intact drawings.
Retained each drawing's time slot and rebuilt the embedded motion pack.
Bundled transitions use a whole drawing when a prepared transition is
missing, interrupted, or fails to decode. When reviewing new in-betweens,
check the eyes and mouth at sprite scale. A clean silhouette can still
contain doubled features.

### Tailmon shortcuts shared through z (2026-11-29)

Kim: "tailmon doesn't have 바로가기 menu which i added from another computer",
then "make v itself sync the 바로가기 automatically". The 2026-11-27 Drive
mirror never ran: neither of Kim's PCs has Google Drive for desktop, and no
`vim mouse shortcuts.ini` existed in Drive. New `zsync.c` keeps slots 1-9 in
the z database document `settings/v-shortcuts` whenever the z device key
(`%USERPROFILE%\.config\me\z-device-key`, from z pairing) is on the PC. The
merge works per slot, three-way, against the last synced copy
(`HKCU\Software\vim mouse\Secretary\Sync`): a change on one side wins, a
change on both sides goes to this PC, and a cleared slot stays cleared.
The first sync keeps the filled local slots. WinINet POSTs to z's Apps
Script on a worker thread, and the UI thread compares and saves. Sync runs
3 s after start, 2 s after the slots change on disk (`app_reload_config`),
and every 5 min otherwise. The Drive mirror is kept for other users.
`sync_folder = off` stops both. Verified on the release-equivalent build:
the first sync saved the record, a slot added in `vim.ini` reached z in under
12 s, a slot cleared in z and a Korean label added there arrived after a
restart, and removing the test slot locally left z with exactly the two real
slots. Lesson in section 5.

### The pointer shows while Alt+T has the touchpad on (2026-11-30)

- Kim: "enable mouse cursor when turn on trackpad using alt+t. sometimes
  even after on the cursor is not seen". With the touchpad on by
  `touchpad_hotkey`, `hide_pointer` still blanked the system cursors 2 s
  after the last touchpad move, and Windows itself keeps the pointer hidden
  after a touch or pen input (`CURSOR_SUPPRESSED`) until mouse input comes.
  Now `touchpad_update` sets `s_ptr_shown` (`touchpad_off` and `s_flip`,
  read after `want_off` so a reload that drops the flip hides it again) and
  asks `input_pointer_refresh`; `ptr_update` does not hide while
  `touchpad_shows_pointer()`. When the touchpad reads on with the flag set,
  `step` sends a zero relative move (`pointer_nudge`, injected, so
  `mouse_proc` ignores it), which un-suppresses Windows' pointer.
  `touchpad_stop` clears the flag. Help row and README updated.
- Built with `-Werror`; handed to the user to try `Alt+t` after a touch.

### Tailmon behaves like a cat (2026-11-30)

Kim: "considering cat's behavior, naturalize tailmon's animations using all
assets. improve patterns, naturality". Before this, the 24 drawn routines
were picked by a fixed weight per kind (watch 6, care 5, play 2, display 1)
with no regard to what came before, and a follow-up through a drawn bridge
had a 1-in-8 chance and only to a routine of the same kind: 43 of the 200
drawn bridges could ever play. Rest, nap, walks and gestures came from fixed
weights plus the time since the last Vim command.

- **Mood** (`mood`, `update_mood`, all in `secretary.c`): energy drains
  while she is awake (faster walking or dashing) and returns asleep; play,
  grooming and curiosity build while awake and fall when an action satisfies
  them (`routine_started`, `start_gesture`, `pick_behaviour`); `prey` rises
  while the pointer darts about within ~430 px and decays in ~2 s, `social`
  while it rests within ~240 px. `day_activity` follows local time:
  livelier around 06:30 and 19:00, drowsier around 14:00 and 03:00. Pointer
  movement now counts as user activity (`last_activity`). The rates are tuned
  guesses, checked only in the simulation below.
- **Roles** (`routine_role`): each drawn routine is grooming, stretching,
  settling (knead), orienting (look, listen, sniff), hunting (tail lash, play
  bow, pounce, swat), frisking (hop, tail chase, twirl), rolling, startle or
  social (wink and the tricks). `role_weight` sets how much she wants each
  now; idle routines come from `choose_natural_routine` instead of the kind
  weights (`choose_routine` stays for packs without the 24 routines;
  `routine_kind` still sets the drawing pace).
- **Sequences**: `choose_follow_bridge` may take any of the 200 bridges,
  weighted by `role_affinity` (a watch turns into a hunt, play and a fright
  end in grooming, a stretch in a wash, a roll in a stretch) times the target
  role's weight; chance per role in `chain_chance`, scaled down when tired;
  hunts and frights can run to three routines, the rest to two. The state
  machine chains too: waking -> stretch (drawn or original, `stretch_now`)
  -> yawn or wash; lying down or a nap is often preceded by kneading or a
  turn on the spot (`pre_rest`, carried by `plan.follow` /
  `planned_behaviour`); after a walk she may sniff or look (`arrive`); after
  a dash, play on or groom; put down after a drag, shake a paw, wash or walk
  off (`land_follow_up`); getting up from a loaf, often a stretch.
- **Pointer** (`respond_to_pointer`, `play` gates it): a pointer that jumps
  or darts in within ~170 px can startle her (30 %, at most every 90 s);
  one darting nearby makes her watch and, when playful, stalk or pounce; one
  resting nearby gets a slow blink or a roll (never a silhouette change while
  it is over her). Behind her, she first turns round (`start_face`: the walk's
  turn and settle with no distance). `DO_APPROACH` walks slowly up to a
  pointer that has rested 3 s, stopping 170 px short on her side so it never
  ends up over her. A resting loaf gets up to watch a darting pointer.
- **Plan** (`plan`, `plan_routine`): a behaviour asks the idle player for a
  routine at its next beat (urgent ones cut a breath short); it plays before
  roaming or reactions and is dropped after 6 s if she is busy.
- Accents and breathing follow the mood (`accent_weight`: slow blinks when
  drowsy or friendly, glances and listening when something moves; slower
  breathing and longer still spells when drowsy). Nap length scales with
  sleepiness (x0.55 to x1.27); freshly rested, rest and nap weights drop.
- Verified with `build/tailmon-behaviour-check.c` (not in git; includes
  `secretary.c`, loads the bundled sheets and motion pack, runs 4.75 h of
  scripted pointer use per seed: working, away, pointer parked beside her,
  working). Per 2 h working (seed 81729, 03:00 local): old engine 5 distinct
  bridges, new 13-19; over six seeds at an ordinary hour, routines were 10 %
  hunt/frisk, the rest watching, grooming, stretching, kneading and social;
  about 0.7 walk-ups to the pointer and 2.5 turns toward it per hour; asleep
  about half the time, as before. Every cue in range, the cat inside the work
  area, no plan left pending. Release-equivalent build with `-Werror`
  (MinGW.org GCC 6.3): 32,975,558 bytes, under the 32 MiB updater limit.
- New drawings that would make her more natural are specified, with
  prompts, in `assets/tailmon/wanted/README.md`.

### Tailmon: seated turns, stalking and resting gestures (2026-11-30)

- Generated eight four-pose GPT Image sheets from the bundled seated
  reference. Aligned the floor and character scale, normalized the fur and
  interpolated between the drawings with RIFE. The turn joins opposite
  seated poses. The stalk ends at the crouch already drawn in `pounce`.
- The seated turn keeps her desktop anchor and changes facing at the end.
  The stalk links a watch to the leap, chatter reacts to activity overhead,
  and a cheek rub follows some approaches. Head shakes can follow an ear
  scratch or a carry. Tail wraps precede a rest or nap, lying grooming
  fits in a loaf breath, and the covered eyes replace some sleep shifts.
- Keep the original 24 routine IDs and 200 bridge drawings in the same
  order. New clips are appended on a palette-block boundary. The release
  strips symbols before enforcing the installed updater's 32 MiB limit.
- The full pack rebuild matched byte for byte. A Windows behaviour check
  loaded the bundled art and exercised both seated turn directions, the
  watch-to-pounce join, loaf grooming and the paw-over-eyes shift. The
  stripped MinGW.org GCC 6.3 build was 33,393,678 bytes and displayed
  Tailmon from a fresh settings file.

### Tailmon at 60 images a second (2026-11-30)

Kim: "change the whole animation mechanism of tailmon so i can see this as
60frame smooth movements". The display loop already ran once per refresh,
but the drawings changed only every 2 to 5 refreshes: routines at 48 to 83 ms
a drawing (12 to 20 a second), the walk's 50 ms pack (20), the edges and
handoffs at whatever step the phase reached. A 60 Hz screen showed each
drawing 2 to 5 times, which reads as stepping. Storing 3 to 5 times as many
drawings cannot fit: the stripped exe had 160 KB left under the installed
updater's 32 MiB limit (motion pack 20.6 MB).

- **Per-refresh compositor** (`tween_step`, `secretary.c`, `[secretary]
  smooth`, default 1): `sprite` keeps the drawing the animation chose (hit
  map, measuring, the hint pixel); a second canvas `shown` is what the window
  presents. When a drawing arrives, `shown` eases from the image on screen
  into it, one step per refresh, over the pace of the motion (the longer of
  the last two intervals between drawings, so a 1-then-2-refresh cadence still
  eases). A drawing after a hold longer than 110 ms (`TWEEN_MAX_MS`, a pose
  kept on purpose) eases over 34 ms, so a blink stays quick.
- **No superimposed poses** (`drawing_similarity`): the share of the cat that
  stays opaque and keeps its colour within 48 per channel. Below 80 % (a
  turned head, a new pose with the same outline) a drawing eases over two
  refreshes at most; below 50 % it is shown at once. A silhouette-only test
  missed same-outline pose changes and left four 25-75 % double images in a
  bridge.
- Hints freezing her end a running ease on the drawing (`tween_settle`).
  Non-atlas (still image) secretaries and `animate = 0` present `sprite` as
  before; `smooth = 0` restores the held drawings.
- Verified with `build/tailmon-tween-check.c` (not in git; includes
  `secretary.c`, runs the real paint path at a simulated refresh rate with
  the bundled art, seed 81729): refreshes inside a motion (drawings at most
  110 ms apart) that present a new image, 60 Hz 77-80 % -> 90-92 %; 144 Hz
  40 % -> 84 %. The rest are one-refresh repeats where a motion slows from one
  refresh per drawing to two (unknowable without delaying the picture) and
  drawings identical to the one before. A 60 Hz frame strip of a bridged
  routine checked by eye: the remaining ghost there is in the drawings
  themselves (RIFE), the blend adds at most one 50 % frame where drawings
  differ. Release-equivalent MinGW.org GCC 6.3 build with `-Werror`, stripped
  33,395,726 bytes; fresh settings write `smooth = 1` and show Tailmon;
  installed on the Galaxy Book: 4.4 % of one core while she animates.

### Smooth walking, a larger update cap, current CI actions (2026-11-30)

Kim: "find any improvements for v and apply them".

- **Walking between pixels** (`walk_offset`, `place_subpixel`, part of
  `smooth`). A walk covers 0.6 to 1.2 px a refresh at 60 Hz (cruise 30 to 84
  px/s at 96 dpi), and the window went to the rounded anchor, so she moved in
  uneven 0/1/2 px steps. `advance_walk` now keeps her real position
  (`walk_x`, `walk_y`, `walk_at`); while she walks, `frame` puts the window on
  the pixel at or left of / above it and draws the picture the rest of the
  way in 1/256 px (bilinear, a third canvas `placed`). Measured with
  `build/tailmon-tween-check.c` over 15 simulated minutes: each refresh's
  on-screen step against the walk's own, mean error 0.278 px (worst 0.951)
  -> 0.002 px (worst 0.004); a unit check confirms the shift goes right and
  down. A clamped anchor, a drag, hints or `smooth = 0` place whole pixels as
  before. Turning `smooth` off now repaints the drawing itself at once.
- **Update cap 64 MiB** (`UPDATE_MAX_BYTES`, was 32 MiB). The stripped
  release was 33,453,070 bytes, 100 KB under the old cap, so the next
  drawings would have broken self-update. Installed builds keep their own
  cap, so the release check stays at 32 MiB until every PC runs this build
  or later (section 7).
- **CI on Node 24**: `actions/checkout@v7` and
  `softprops/action-gh-release@v3` (v3.0.0 moved to Node 24 with no input
  changes); the runs warned that Node 20 actions are forced onto Node 24.
- `.gitignore`: `__pycache__/` of the asset tools.

### Tailmon's portable core (2026-11-30)

Kim wants Tailmon on one device at a time across the PCs and the Android
phone (the z app draws her there). Both platforms must run the same cat, so
everything that is not Win32 moved out of `secretary.c` and
`secretary_motion.c` into `tailmon_core.c` / `tailmon_core.h`: the brain, the
state machine, the picture choice per refresh and the VTM3 player. The
functions moved verbatim with a `TmCore *` first argument, and every Win32
query they made (clock, cursor, local time, work area, dpi, refresh, hints,
bubble, editor, held key, locked input) became a `TmPlatform` callback.
`secretary.c` (2060 lines fewer) hosts a `TmCore`, calls `tm_core_tick` once
per refresh and paints the `TmFrame` with the existing compositor.
`secretary_motion.c` is now a thin wrapper: the resource, the cabinet.dll LZMS
callback, and forwarding to `tm_motion_*`.

- `motion.bin` alone draws every picture: its first `TM_POSE_COUNT` frames
  are the poses. Android needs a portable LZMS decoder for the blocks
  (section 7).
- New, used only by the device handoff: `tm_core_leave` (walk off the
  nearest side edge, then `visible = 0` and cheap ticks) and
  `tm_core_arrive(edge)` (walk in from outside that edge). State handoff:
  `tm_core_save_state` / `tm_core_load_state`, a JSON object of at most 4 KB
  (drives, facing, resting/asleep, position as fractions of the work area,
  last routines).
- Verified: a trace harness (in `build/`, not in git) logs, every 16 ms of
  simulated time, the state, anchor, walk position, cue and decoded
  frame(s)/flip. It ran 600,000 ticks per seed (2 h working, 20 min away,
  20 min working, with pointer, commands, a drag and click reactions) for
  seeds 999, 12345 and 81729. The original code, the core driven directly
  and the rewired `secretary.c` were byte-identical on all three. A console
  test loaded the bundled pack without a pointer callback (Android) for
  10 simulated minutes, round-tripped the state (164 bytes), and saw
  `leave` reach `visible = 0` and `arrive` bring her back inside.
  `gcc -std=c99 -pedantic -Werror -c tailmon_core.c` is clean;
  `mingw32-make` with no warnings, 33,587,443 bytes (unstripped).
- Keep `tailmon_core.c`, `tailmon_core.h` and `assets/tailmon/motion.bin` at
  these paths, and keep the core free of `common.h` and `<windows.h>`: z's
  Android CI checks out v at a pinned commit and compiles the core.

### Tailmon on one device at a time (2026-11-30)

Kim: Tailmon should exist on one device at a time across Kim's PCs and the
Android phone ("if the character appears on phone, disappears from pc").
The z repo has the server side (`server/Code.js`
`tailmonClaim`/`tailmonSend`/`tailmonRenew`/`tailmonGet`, `docs/TAILMON.md`).
The PC half is the new `tailmon_presence.c`, plus `cross_device` under
`[secretary]` and **폰으로 보내기** in the bubble and the tray. The
protocol shared with z is in `docs/tailmon-presence.md`.

- The z document `tailmon/presence` names the holder. vim.exe claims when it
  is not the owner and the PC comes back: the first input after >= 5 min
  idle (`GetLastInputInfo`), a session unlock, a resume, or Tailmon turned
  on. An expired lease is claimed at once only if the PC had input in the
  last minute. The holder renews every 60 s with the core's state JSON. An
  idle PC never claims.
- Another device holds her: `secretary_presence_leave` -> `tm_core_leave`,
  she walks off the nearest side edge and the window hides when the core
  reports `visible = 0`. This PC gets her back: `secretary_presence_arrive`
  loads the state and `tm_core_arrive` walks her in. A rebuild of the
  secretary (an art change) while she is away sends her off again. No key,
  `cross_device = 0`, the secretary off, or no answer yet: shown as before.
  Hidden with no answer for 10 min: shown again (fail open).
- Threads: a command worker (claim, renew, send, get), a `dbWait` long-poll
  worker (skip pattern `^(?!tailmon/presence$).*`, so the bootstrap never
  downloads the database; any move of the feed reads the document again),
  and an input-poll worker. Answers reach the UI thread as
  `WM_APP_TAILMON_DONE`. Unlock and resume come from input.c's power window
  as `WM_APP_TAILMON_EVENT`. Shutdown closes the WinINet handles, then waits
  (bounded) before `secretary_shutdown`.
- The handoff walk in the core moves by elapsed time (the same pace at any
  refresh rate) from the exact position, and shows the walk cycle both ways.
- The refactor had left the bubble's 제자리로 and 다음 화면, and display-change
  clamps, moving only `secretary.c`'s mirror of the position. They now hand
  the position to the core (`tm_core_set_position`).
- Two bugs found live: the long poll looked for `docs` from the epoch value
  instead of the answer object, and its wake-up message was posted as a
  failure, so the UI thread dropped it. Changes then waited for the 5 min
  read.
- Verified on the Galaxy Book against the live z server with
  `tools/tailmon_call.py` (the key is never printed): start with no owner ->
  claim `first`; start while `android:000000000000` held her -> leave in 3 s,
  window hidden 6 s later; a PC claim -> arrive within ~4 s of the server
  write, walking in from the right edge; a fake phone claim -> leave about
  6 s after the write. Built with `-Werror` (MinGW.org GCC 6.3). The z
  document still names the fake phone as `lastAndroid` until the real phone
  claims once, so 폰으로 보내기 before that sends her nowhere visible; she comes
  back on the next claim trigger.

### A zlib motion pack for Android (2026-11-30)

`motion.bin` blocks are LZMS (Windows Compression API), which the Android
NDK cannot decode, and porting a third-party LZMS decoder was ruled out.
`tools/repack_tailmon_z.py` decodes every block with cabinet.dll and writes
`assets/tailmon/motion-z.bin`: the same VTM3 header, edge directory, offset
table and frame indices, each block a zlib stream (RFC 1950, level 9) that
Android's decompress callback reads with `uncompress()`. It is Python
(stdlib `zlib` plus `ctypes`, like `bake_tailmon_motion.py`) because
MinGW.org has no zlib and the release CI cross-compiles on Linux, where
cabinet.dll is absent. `bake_tailmon_motion.py` and
`pack_tailmon_routines.py` rerun it whenever they write `motion.bin`. The
release workflow runs `--layout` (headers, directories and block counts
equal) on every push, and `--check` (Windows) compares every decoded block.
The pack is not in `vim.rc`, so vim.exe does not grow.

- 623 blocks: 21,078,431 bytes against 20,593,184 for LZMS (+2.4 %).
  `--check`: 191,547,552 decoded bytes identical. The contract (path, format
  and the `uncompress` callback) is in `tailmon_core.h`.
- The first Android build (z 8f7c396, clang arm64/x86_64) caught
  `walk_at = LONG_MIN` in the core (`fb2a7bb`): `LONG` is `int32_t` there,
  and the 64-bit `LONG_MIN` truncated to 0, so "no walk yet" read as a
  position. It is `INT32_MIN` now (the same value on Windows). The header
  now says the host places the window at `walk_at_x/y`, which follows
  drags, and feeds it back with `tm_core_set_pet_at`.

### The phone's grab, and touch (2026-11-30)

Kim, after the first phone build: "when i grab the character, unlike desktop
in the app grabbing animation is not played". Cause in the core:
`tm_select_picture` reported a held pose as its *key*, and a key carries
`+ TM_POSE_COUNT` (144) when she faces right. The PC never noticed because it
paints held poses from its own atlas by key; Android paints `TmFrame.frame`
from the motion pack, so a right-facing grab drew motion frames 272-279
(an unrelated transition) instead of the grab drawings 128-135.

- `frame` / `frame2` are now always pose drawings (< 144) for held and
  dissolving poses, with the mirror in `mirrored` and the new `mirrored2`
  (the two pictures of a dissolve can face two ways). Routines and drawn
  transitions are unchanged. The PC does not read these fields.
- Touch hosts call the new `tm_core_set_touch(core, slop_px)`: the drag
  threshold becomes the finger's touch slop (the mouse's 5 px at 96 dpi turned
  most phone taps into drags), and once the grab starts (a drag, or a 160 ms
  hold) she is eased in 180 ms to hang from the finger by the scruff (finger at
  her horizontal centre, a fifth down from her top) and follows it there, so
  the grab drawings are not under the finger. A lift without a drag counts as
  a carry (lands where she hangs); a short tap stays a click. Not set = the
  mouse behaviour, byte for byte.
- `tools/core_sim.c`: drives the core like the phone (simulated clock and
  finger; LZMS `motion.bin` on Windows, zlib `motion-z.bin` on Linux) and
  fails unless every held grab tick is painted from its own drawing, facing
  left and right, and with `--touch` she hangs from the finger and a tap with
  5 px of jitter stays a tap. Before the fix: 0 of 45 right-facing grab ticks
  were drawn right. After: 45 of 45 both ways, 36 of 36 lifted ticks on the
  finger. `release.yml` runs it on every push. `--dump DIR [--poses]` writes
  the painted pictures for a look.

### Aimon (2026-11-30)

Kim: v is now **Aimon**, a cross-platform cyber pet (exp and PvP later); the vim
keyboard mouse is its Vim module; Tailmon leaves z. The program is `Aimon.exe`
(`PRODUCT_NAME`; `APP_NAME` "vim mouse" stays for the registry, `%APPDATA%` folder
and Run value). A build started as `vim.exe` (`update_take_new_name`) copies itself
to `Aimon.exe`, moves `vim.ini/.run/.log` to the Aimon names, points Start with
Windows at it, starts it and exits; `Aimon.exe` deletes `vim.exe`. Releases carry
`Aimon.exe` and a `vim.exe` copy for old updaters; updates come from
`kiiwoom8/aimon`. Sync left z: `aimon_net.c` registers the PC on the Aimon server
(docs/SERVER.md; identity in `%APPDATA%\Aimon\device`), `tailmon_presence.c` and
`zsync.c` use it (new sync base `Secretary\AimonSync` keyed by account, so a new
empty account never clears local slots), and `aimon_pair.c` is the 기기 연결 window
(tray menu; bubble 폰 연결 while the account has only this PC).

- Verified on DESKTOP-R80NV8P: the build installed as `vim.exe` renamed itself,
  carried the settings, log, run record and Run value, removed `vim.exe` and
  registered. Lesson: a program started from a Claude desktop session runs in the
  app's MSIX container and its `%APPDATA%` writes land in the app's private copy;
  start it with a one-off scheduled task (`schtasks /Create ... /Run ... /Delete`).

### Standalone Aimon Android (2026-11-30)

The phone app builds the core and motion pack from this checkout. Android passes the platform touch slop, uses each dissolve frame's own mirror flag and reads the core's click result on release. Windows callers can ignore the return value. The account service, six-digit pairing screen and nine browser shortcuts use the Aimon server. Pairing switches the local cache to the new device and late replies are checked against the device that requested them.

Release checks exercise the packaged JNI library in an Android emulator and check each shipped ABI and the exact motion asset. Aimon uses its own signing key and Android download tag so the Windows updater can keep its existing release URL.

Pairing while the overlay is enabled now brings the shared pet to the phone immediately. The release test enters a PC's code in the phone UI, taps the pet over the home screen and checks the outgoing browser URL. The Windows presence diagnostic also uses the Aimon account after z retired its pet endpoints.

### Google accounts, exp, a bigger phone pet, Shift twice anywhere (2026-11-30)

Kim: "create and host aimon server ... get registration and login using google account. shortcuts are also saved to
the account"; "when aimon is on the screen ... it gets 1 exp per 60 secs"; "display on whether pc or phone is also
synced to the account. don't display on both simultaneously"; "let the aimon get bigger on mobile"; "activate
shift+shift without alt even when input is focused".

- Host: the existing Apps Script server, not GitHub Pages (static files only). Google sign-in without a new OAuth
  client: a second Apps Script web app `server-login/` runs as the visiting Google user, reads the address and signs
  it (HMAC, shared secret in `secret.js` made by `tools/deploy_server.sh` from `~/.config/aimon/login-secret`). One
  project cannot do both: a web app's "execute as" is per manifest, and the API must stay anonymous for devices.
  Adding `Session.getActiveUser` to the API project would also have added a scope the owner never granted to the
  running deployment.
- `server/Code.js`: `loginStart` / `loginDone` / `loginPoll`, Google index `g:`, `moveDevice_` (exp and 바로가기
  carried from an unsigned account), `credit_` (exp from `shownMs`, capped by the clock), `whoami` email and exp.
  Presence (one device at a time) and the `slots` document were already per account, so a Google account shares both.
- Windows: tray "Google 계정으로 로그인..." / "Google 계정: ... (바꾸기...)" and a grey "Tailmon EXP n";
  `aimon_net.c` `login_worker`; the identity file's fourth line is the address; `tailmon_presence.c` counts
  on-screen time (`g_shown_ms`, `input_screen_on`: display state and session lock from `input.c`'s power window)
  and sends it with renew and send.
- Android: **Google 계정으로 로그인** (`Account.login`, browser), EXP on the notification and the main screen, the pet
  150 dp instead of 96.
- Shift twice opens the bubble in a text field too (`shift_tap_watch` no longer asks `uia_focus_state`; Alt no
  longer needed).
- Verified: `tools/server_test.py` 35/35 against the live deployment (sign-in with a signed made-up address, forged
  signature refused, a second device lands in the same account, 61 s on screen = 1 exp, never ahead of the clock);
  Windows build links. Not verified here: the real Google page in a browser (needs Kim's sign-in), the APK (CI).
- The first Android CI run failed: the Google section pushed the code button and the result line below the
  emulator's fold, and the test's `finally` then threw on a monitor it had never added, hiding the real failure.
  The result line is now under the title (the page scrolls to it), the test scrolls to what it taps, and
  `removeMonitor` runs only after `addMonitor`. Lesson: cleanup in a test must not throw, or it replaces the
  assertion that failed.

### The account tab and self-updating Android (2026-11-30)

Kim: "when i build any apk, always implement auto update funtion" (a rule for every APK, kept in the wiki
Preferences); "of course aimon has tab for accessing to the server which it hasn't yet".

- Android `Updater.java` (pattern of z's): `version.json` from the public `android-latest` release, SHA-256 and
  package checks, PackageInstaller with `USER_ACTION_NOT_REQUIRED`; anything that needs Kim becomes a notification
  (a background service may not open screens). `android.yml` writes and uploads `version.json`.
- Android tabs 펫 / 계정 (`MainActivity`): the account tab shows the Google address, EXP and the linked devices
  with last-seen times, sign-in, refresh and the codes.
- Windows: the 기기 연결 window became **Aimon 계정** (`aimon_pair.c`): address, EXP, devices (`aimon_who_refresh`,
  whoami), Google sign-in / switch, refresh, and the codes below. The bubble always offers it; the tray item too.
- First self-updating build: 1.10 (`version.json` checked against the published APK: same SHA-256 and size).
- CI lessons from runs 5-9: a static helper called `notify` inside a nested `BroadcastReceiver` resolves to
  `Object.notify` (name helpers so they cannot shadow Object methods); a background result that scrolls the page
  moves a button between the test finding it and tapping it (scroll only for results the user asked for); a
  failure message built eagerly from live views throws `StaleObjectException` and replaces the real result
  (build it only on failure). No local Android toolchain on DESKTOP-R80NV8P, so each slip cost a 5-minute CI run.

### The PC bubble on the phone (2026-11-30)

Kim: "always sync options of pc to app including ui, 위치고정, pc 로 내보내기 etc". A tap on the phone opened a
plain list of buttons; the PC bubble's options were missing.

- `PetBubble.java`: an overlay window beside her, built from real views (so UiAutomator and TalkBack read it)
  with `secretary.c`'s geometry and colours (1 PC pixel = 1 dp), the tail drawn toward her, the 165 ms fade and
  8 px slide. Items in the PC order; `canSend` mirrors `tailmon_presence_can_send` with the presence `lastPc`.
  `FLAG_WATCH_OUTSIDE_TOUCH` closes it; the tap on her that closed it does not reopen it (400 ms).
- Core: `nRoam` (`tm_core_set_flags` with the roam bit) and `nPlace` (`tm_core_set_position`, as the PC's
  제자리로). Home is the last drop (`tailmon` prefs `x`/`y`); roam is prefs `roam`.
- `ShortcutsEditActivity` writes `slots` with `baseSeq`, so a PC edit in between is shown, not overwritten; the
  PC merges per slot (`zsync.c`). `ShareActivity` is the phone's 이 페이지 추가.
- Not on the phone, by design: 다음 화면 (one screen), the keyboard footer.

### Google only, never on two screens, touch, 소환 and the web page (2026-11-30)

Kim: "never let aimon appear both on pc and mobile"; "enable aimon touch on screen in windows. i use galaxybook 2
pro"; "always login and sync with google account (no other method). if not logged, can't use"; "remove 제자리로";
"host a website so i can view my aimon's status ... stat points, pvp ... a button on aimon to the access"; "in the
app, let me summon aimon ... in the pc, i can summon aimon using both tray or web"; "client for mirroring the
hosting web in both android app and windows app which can manage the app and pc's behavior of menus appearing when i
right click the tray".

- Both on screen, causes: every presence path failed open. No key or `cross_device = 0` showed her, "nobody holds
  her" arrived her on every device that read it, the PC showed her before its first answer and again after 10 min
  without one, and a phone screen coming back on kept showing her until the next answer. A new owner also showed
  her at once while the old one was still walking off.
- Fix (server version 2, docs/SERVER.md "Presence"): `from` / `fromLease` / `released` and `clear`; `release` after
  the walk off (`secretary_presence_offscreen` / `tailmon_presence_offscreen`, Android `hide`); lease 90 s, renew 30 s,
  and a local deadline (lease - 30 s from the request's send time) after which a holder hides by itself. Hidden from
  the start; `tm_core_vanish` hides at once (not signed in, rebuilt while away). `cross_device` is read but ignored.
- Google only: `register` / `pairJoin` / `pairCode` answer `login:`; unsigned keys may only `whoami` / `forget`.
  The PC has no register worker; at start without a sign-in the Aimon 계정 window opens. `aimon_pair.c` lost the
  codes and gained 이 PC로 소환 and Aimon 웹. Android: `Account.signedIn`, the 펫 tab is locked until then.
- Touch on Windows: the pet was `WS_EX_TRANSPARENT` whenever the mouse hook ran (2026-11-22, for the scroll keys'
  wheel), so a finger on her reached the app beneath. Now she is click-through only while a wheel from Vim's scroll
  keys passes over her (`secretary_wheel_passthrough` from `wheel_through_pet` on the movement thread, which waits
  up to 40 ms for the style), and touch / pen arrive as `WM_POINTER*` (`GetPointerType` loaded at run time):
  press, drag with a 10 px slop, the core's finger lift (`tm_core_set_touch`), release, a gesture's capture loss.
  `release_pet` takes the click/landing from `tm_core_release`.
- 제자리로 removed (PC bubble, `PetBubble`); `BUBBLE_WEB` / `PetBubble.WEB` "Aimon 웹" in its place.
- The web page (`server/web.html`, GET of the API): level (30 x L exp per level), stat points (3 a level: 힘 민첩 지능
  체력), power, PvP rating and record (matches next), where she is with 여기로 소환 per device, and each device's
  menu. The PC publishes its tray menu (`build_menu` shared with the right-click; `tray_menu_json`) as `m-pc-<id>`,
  and runs `c-pc-<id>` commands through `tray_remote_command` (only an enabled item of the current menu; Quit, Lock
  keyboard and shutdown ask first on the page). The phone publishes `m-android-<id>`. Clients: the PC opens the
  page in a Chrome / Edge `--app` window with a one-time code (`aimon_web_open`), the phone in `WebActivity`.
  Browsers sign in through the sign-in page's `?w=1`.
- Verified: `tools/server_test.py` 37/37 against the live deployment (register and codes refused, handoff with
  `from` / `release` / `clear`, `summon`, stats refused for devices, `webCode`, a menu document, slots, the long
  poll, exp). The Windows build compiles with `-Werror` (MinGW.org GCC 6.3). On BOOK-EMQEHUPDHA a restarted build
  stayed hidden while the old instance's lease ran, then claimed her; the web page opened signed in from a
  `webCode` link (level, EXP, devices, the PC's 20-item tray menu with its submenu), and a web click on Mouse mode
  reached the PC through the long poll (`aimon: web command 1002`) and the menu was published again. First try
  found a bug: the put path rode in the 16-byte `reason` field and was cut to `m-pc-4e63eded78` (now 40 bytes).
  Not verified here: touch by hand. The first Android CI run compiled and failed one step: Material buttons show
  their text in capitals ("GOOGLE 계정으로 로그인"), so `By.text` with the mixed-case label found nothing; the test
  matches the Korean part with `textContains`. Lesson: find Material buttons by a part their caps cannot change.
- Lessons: a presence that "degrades to showing her" breaks the one rule that matters; fail closed. Click-through
  for one input kind (the wheel) silently takes every other input kind (touch) with it.

### Held still, she jumped to the screen's corner (2026-11-30)

Kim: "on pc, when i hold the character, it moves in a weird position". `frame()` paints a pet that is pressed
but not yet dragged at `press_at`; the portable-core refactor moved the press into `tm_core_press` and nothing
set `secretary.c`'s own `press_at` any more, so a hold (the grab drawings start after 160 ms) painted her at
0,0. `press_pet` sets it again (`pet_at` at the press). Lesson: when state moves into the core, grep the host
for every reader of the old copy.

### Grabbed asleep, she jumped away from the cursor (2026-11-30)

Kim: "when aimon is sleeping and i grab them, the position is not on the spot". The core starts a drag
from its own `press_at = pet_at`, but the PC never called `tm_core_set_pet_at` (only Android's JNI did),
so the core's `pet_at` stayed where she was last placed or dropped; once she had walked off and napped,
the first drag moved her from that old spot. `frame()` now feeds every painted top-left back, and
`press_pet` once more before `tm_core_press`. The header's "if never called it stays equal to the anchor"
was wrong and is corrected. Lesson: every host must honour the core's feed-back calls, not only the one
it was written for.

### Everything synced, shortcuts reuse what is open, and the base for a public roster (2026-12-01)

Kim: "1. always sync everything between environment (pc, moble). 2. in mobile, unlike pc, shortcut always opens
new tab instead of existing app. 3. i'm going to run this service to the public. add a lot of Aimons, evolution
forms for pvp, etc. set bases for that, especially for animations. animations should be natural and smooth, not
slop or awkward. you set needed templates, standards."
- **Sync**: the pet switches were per device (only the 바로가기 synced). New account document `pet` (roam, play,
  smooth, react, animate, shift_tap): `zsync.c` merges it per key, three-way, beside the slots (base in the same
  registry key, value `pet`); the first sync with an account takes the account's values. `config.c`'s writer is
  now `save_secretary_line` (`secretary_save_flag` for any switch). The long poll wakes the sync for `pet` too.
  The phone follows `roam`/`play` from its long poll (boot read included) through `TailmonBrain.flags` (JNI
  `nFlags`, was `nRoam`) and writes `pet` when 이동 멈춤 / 자유 이동 changes, keeping the PC-only keys.
- **Phone shortcuts**: `ShortcutsActivity.open` tries the app that owns the link (`FLAG_ACTIVITY_REQUIRE_NON_BROWSER`,
  Android 10: the only app whose link filter names the host), else the browser with
  `Browser.EXTRA_APPLICATION_ID` = package + `.slot<n>`, which Chromium browsers use to reload that slot's own tab
  instead of adding one. The sign-in page still opens a fresh tab (`openBrowser` without an id).
- **Roster base**: `docs/SPECIES.md` (original designs only, stages, budgets, evolution rules, stats, PvP),
  `docs/ANIMATION.md` (37 standard clips over 5 hub poses, canvas/pivot per stage, timing, motion rules, the
  production pipeline), `assets/species/` (`clips.json`, `species.schema.json`, an original template line with
  its art brief), `tools/aimon_anim_check.py` (the quality gate, also a release step), `server/Battle.js` +
  `tools/battle_test.mjs` (deterministic server-side battles whose event log names the clips to play).
- Validator calibration on the bundled routines: drawn frames 0-6.4 % see-through inside the body, the doubles
  Kim reported 8.3-11.4 % (limit 7 %); step pop ratio 2.2 median, 3.8 on the two that stuttered (limit 3.5).
- Lesson: "PC and phone in step" covers state, not only menus: every setting a user can change is an account
  document, merged per key, never a device-local preference.

### The first original line, six stages and battle evolution (2026-12-01)

Kim: "design it" (the first original starter), then mid-work: "just like digimon, start from egg -> evo1 -> evo2.
evo2 is the default character displayed in the screen. in battle, it can evolves to evo3, evo4, evo5" and "your image
generation is terrible. always use chatgpt and gemini for that".
- `assets/species/nyamo/`: nine forms (egg, baby, the partner Nyamo, two branches of three battle forms), stats inside
  the stage budgets, 11 new moves in `server/Battle.js`, concept guides (`concept/draw.py`, `lineup.png`) and an art
  brief per form. A dark cat with a forehead crescent reads as an existing anime character: the crescent moved to the
  tail tuft and the moon branch's chest disc.
- Stages 0-5 (`clips.json` `stages`: canvas, pivot, height range, clip roles); the egg clips; a line `status`
  (only `released` lines fail on missing clips).
- `Battle.js`: `partner()` and in-battle evolution (gauge 130/170, 800 + 800 ms pause, HP fraction + 10 %); the
  line's special moves tuned (9/15/18/24) so the branches meet at 44-58 %; test 11 checks unlock levels, the apex
  win condition, branch balance and that evo5 is reached by 30-95 % of level-60 fighters (71 %).
- Lessons: art is generated with ChatGPT and Gemini, never drawn in code (the code-drawn concept is only a guide).
  Check a new design against existing characters before it spreads into briefs and data.

### The shop: coins, a ledger and a respec (2026-12-01)

Kim: "i will sell in app item for maintaining evo3- on the screen but right now i'm not considering. i also want to
implement in app shop".
- **Server** (`server/Code.js` section "shop", docs/SERVER.md "Shop"): `wallet`, `ledger` (numbered entries, the
  last 30 kept) and `inventory` documents only the server writes; the price list `CATALOG_`, served as `get catalog`;
  `shop`, `buy` (item, request id, price: a known request id is answered as a repeat and not charged, a changed price
  is refused, the item's check, the charge and the effect are written in one `setProperties` call by `commit_`, and
  a refused purchase writes nothing), `allocate` for devices (the web page's +1 shares `allocate_`), and `grant`
  (coins and exp, signed with the sign-in secret, each signature once: support and the tests). `put` refuses
  `wallet`, `ledger`, `inventory` and `catalog`. Coins: 1 per 10 exp, turned into coins when the shop is read (one
  `play` entry per visit; exp from before the shop counts); PvP 5 a win, 1 a loss for 10 matches a day is ready for
  the match function (`pvpCoins_`). Items: 능력치 초기화 (30 coins, refused while no point is allocated); 배틀 모습
  유지 listed with `on: false`. Paid coins: `PAID_ON` false; `paidCredit_` books a confirmed payment once per order
  into `wallet.paid` (free coins are spent first so paid ones stay refundable).
- **Clients**: the web page's 상점 card (balance, items with the reason one cannot be bought, a confirm, the request
  id kept until the server answers, 코인 내역) and `#c=..&p=shop`; the PC's Aimon 계정 window shows the coins and has
  상점 (`aimon_web_open_at("shop")`), the phone's 계정 tab the same (`WebActivity` extra `page`). The bubbles keep
  Aimon 웹, which reaches the same page, so both bubbles stay as they were. `WebActivity` got a `WebChromeClient`:
  without one the WebView shows no `confirm()` dialog and answers no, so on the phone the shop's question, and since
  2026-11-30 the page's Quit / shutdown items, could never go ahead.
- **Law** (docs/SPECIES.md 9.1, checked against law.go.kr and the ministries on 2026-12-01): business registration,
  the mail-order report and its exemption, withdrawal and refunds for digital content (전자상거래법 제17조 제2항 제5호
  and 제6항), records for 5 years, a GRAC rating (GitHub Releases is not a self-rating store), probability disclosure
  and, since 2025-08-01, damages up to 3 times (게임산업법 제33조의2), no cash-out (제32조 제1항 제7호), coins outside
  전자금융거래법's prepaid means while they buy only Aimon's items. Corrected the earlier line that a Play app must use
  Play Billing: Korean users may be offered alternative billing, and Aimon's APK is not on Play.
- **Incident**: version 6 locked every visitor of the API out for about 10 minutes (an "access denied" page, 403, for
  GET and POST; phones and PCs could not reach the server). Cause: Apps Script infers the OAuth scopes from the
  source text, comments included, and the paid-coins comment named the URL fetch service, so the new version needed
  a scope the owner had never granted. The live deployment went back to version 5; the comment was reworded (version
  7); `tools/deploy_server.sh` now refuses a server file that names a service the API has no scope for, and waits
  until a moved deployment answers before it tests (a deployment moved to a new version answered 403 for one to four
  minutes). Version 7 was tested on a throwaway deployment before the live one moved.
- Also seen on 2026-12-01: Apps Script refused POSTs sent as `application/json` or with Python's default
  `Python-urllib` User-Agent (403, same deployment, same minute as `text/plain` with another agent passing). The
  clients already post `text/plain` with their own agents; `tools/server_test.py` now does too.
- Verified: `server/Code.js` in node with mocked Apps Script services (30 checks: refusals write nothing, a double
  submit charges once, the ledger trims at 30 and stays under 9 KB, `forget` removes the shop documents); live
  `tools/server_test.py` 55/55 on a throwaway deployment of version 7 and again on the live one; the Windows build
  compiles with `-Werror` (MinGW.org GCC 6.3) and links. The live page, opened with a throwaway account's one-time
  link and `&p=shop`, scrolled to the shop card and showed 33 coins, the respec at 30, the battle form as 준비 중 and
  the coin history (+30 grant, +3 play), and the button asked "능력치 초기화을(를) 30 코인에 살까요?". Not verified by
  hand: a purchase clicked on the page (the browser pane answers every confirm() with no) and the phone's 상점
  button (the Android CI builds the app and runs its UI tests).
- Lessons: Apps Script reads comments for scopes, so a server file never names a service it does not use; test a
  new server version on a throwaway deployment before moving the live one, because a bad version is an outage for
  every device at once.

### She walked off and back, and once stayed invisible (2026-12-01)

Kim: "currently aimon not visible. also, aimon frequently walk ouside screen then return which is weird".
- Walk-offs: the holder renewed every 30 s and showed her only until 60 s after its last confirmed renew was sent,
  with no retry. One failed or slow renew left the next one landing just after the window closed, so she walked
  off (fail closed) and back on the next answer. Now (`tailmon_presence.c`, `TailmonService`): a renew goes out
  early when less than 20 s is left and 5 s after a failed one, one at a time on the PC.
- Invisible: the PC ran an `Aimon.exe` built at 22:57 from another session's uncommitted work (before 77ae692);
  it ran as a second device id (`pc:35e0351a33e8`) while `%APPDATA%\Aimon\device` held `pc:4e63eded7854`. Quit
  with `tools/vim_post quit`, rebuilt from master, restarted: she claimed and arrived in 100 s. The stale device stays
  in the account's list until forgotten.
- Lessons: a fail-closed lease needs retries inside its window, not one attempt per window. Never leave Kim running
  a build made from uncommitted work; restart into master after such work lands.

### Nyamo's clips in bulk: what the checker got wrong, and RIFE (2026-12-01)

A Sonnet worker made 27 ChatGPT sheets (the plan in `art/nyamo/clips.plan.json`); 23 of its 28 clips failed. Reviewed:
identity was fine everywhere, so the standard was partly wrong. Fixed: six clips labelled planted move their feet by
nature (turn, stretch, react_tap, skill, faint, hit_light; battle_enter later); the colour test compared colour
proportions, which any new pose changes, and is now off-palette pixels (0-0.9 % on all clips); the planted 6 % jump
limit was applied to hops and runs (moving clips 9 %; the accepted cat routines reach 10 % at p90); the drawing cap
now follows the 33 ms cadence so in-betweens fit; the start-at-pivot test only for clips that start standing; run is
a loop between walks. Real faults fixed in assembly: RIFE in-betweens where a drawing jumps (`--refine`, ghosts
measured at 1x and dropped), whole-clip shifts off the cell edge, `top` anchoring for being lifted and put down,
scaling from any hub. 32 of 37 pass; attack_heavy, guard, hit_heavy, faint and victory have jumps inside ChatGPT's
sheets and are redone with more drawings. Lesson: review a delegated batch for metric faults before redoing art; a
check that fails good art is a bug.

### Nyamo in the app (2026-12-01)

Kim: "Put Nyamo in the app". The brain stays (states, walks, holds, presence); species mode picks the pictures from a
form's clips (`tm_core_load_species`; `tools/aimon_pack_species.py` writes the VTM3 pack and the clip table). Moving
between hubs only through drawn transitions; activities once per state; `grab_start` cuts in at once.
`tools/species_sim.c` (release step): 6 simulated hours, 0 cut clips, 0 pose pops, every hub. The first run found two
data faults the checker could not: the walk loop was labelled stand -> stand (112 pops at walk_start / walk_stop), and
without the cat's art flags the brain never walked or lay down (species mode now sets them). PC: the exe embeds
`NYAMO_PACK` / `NYAMO_CLIPS`; the cat's 32.8 MB of sheets and pack left it (the stripped exe was 31.9 MiB against the
installed updater's 32 MiB cap; now 5.4 MB). Phone: `nyamo-z.vtm`, `nyamo.clips`, a square 170 dp window. Seen on the
PC after a rebuild (asleep, from the saved state). Lesson: run the brain on new art headless for hours before a person
sees it; data labels (hubs) break motion as surely as drawings.

### Nyamo's Windows handoff and grab size (2026-12-01)

Kim reported that Nyamo frequently left the PC screen and came back in the grab pose, and looked smaller when
held. The handoff bypassed species mode and sent the old cat's frame numbers to Nyamo's pack. Transfers now
select Nyamo's walk facing the correct edge. A missed Windows lease confirmation hides her at her current
position and a renewal for the same owner and sequence reveals her there. The actual ownership change still
walks her between devices. A full presence queue no longer leaves a renew marked as pending. The worker drains
queued commands before sleeping so that requests sharing one wake-up cannot strand a renewal.

The standing and dangling drawings differ in silhouette. The hanging hub is now 12% larger in each dimension,
with room for the tail and the sway. Lift and landing meet the same standing and hanging drawings and fit each
in-between inside the frame before compositing. The lesson is to check grab size, shared drawings and the frame
edges together. The species simulator checks both transfer directions and recovery at the same anchor.

### Nyamo's size across animations (2026-12-01)

Kim still saw size changes between animations and asked to catch and fix them on every update. The run was sized
to standing height while Nyamo was crouched. It started 13% larger than her walk by solid silhouette scale, and
the fitter shifted the tail after it had already been clipped. Fit the original run drawings to the walk cycle
at one scale, preserve the rise and fall of the stride, and place the entire drawing before compositing.
Check each clip against its starting and ending poses, including the high-resolution frames shipped to both apps.
Review head and torso scale in motion because silhouette area changes with pose.

Kim still saw a larger pet at rest. Standing idle had 3% more solid-pixel linear size than the walk, the
seated idle was 6.8% taller than the walk's typical longest span, and the sleep silhouette was 5.2% wider.
The authored checks had compared those clips to their own hub poses. The packer now fits the resting hubs
to the same walk using solid-pixel size and longest span, with the ground pivot fixed through the bridges.
Both release jobs check all three resting loops after packing so an outdated or oversized sprite cannot ship.

### At least 1,000 animation images per Aimon (2026-12-01)

Kim set a minimum of 1,000 animation images per Aimon. Nyamo's 32 clips now have 1,101 frames, with
1,057 distinct images before palette encoding. RIFE v4.6 filled the gaps between approved drawings.
The fitter keeps the original timing and resting scale and rejects broken in-betweens. Both release
jobs count the packed images. Android can sample the denser motion at up to 60 fps.

The denser pack exposed an older packing error: the last block contained extra padding, while the
runtime expects only the remaining drawings. The fitter now writes a short final block, and validation
decodes every block and paints every frame before running the species simulation at 60 Hz.

### She fell behind every window after a system app or a reboot (2026-12-01)

Kim: "aimon not over any programs after executing system app, reboot". The live pet window had ex style
0x08080080: `WS_EX_TOPMOST` was gone, so every ordinary window covered her, and nothing ever set it back.
`keep_above_foreign_topmost` put her right below the window above the cover (`GW_HWNDPREV`). That window
can belong to a higher z-order band: TabTip's IME windows (band 2) and Explorer's ForegroundStaging and
IME windows (band 16) sit at the top of the list from sign-in and after Start, Task View or the touch
keyboard. Measured on Windows 11 26300 with a topmost test window: inserting it after a band-2 window
(the call failed) or a band-16 window (it succeeded) made it an ordinary window both times. Now
`insert_after` takes the nearest topmost window above the cover in her own band (`uia_window_band`, the
GetWindowBand lookup shared with uia.c), else `HWND_TOPMOST`, and `restore_topmost` puts her and the
bubble back in the topmost band on the next frame or event if she lost it any other way (logged at most
every 10 s, inside the 20-a-second restack limit). Verified on the running build: an outside
`HWND_NOTOPMOST` on her was undone within 10 ms.

### One head size in every animation (2026-12-01)

Kim: sizes kept differing between animations however often ChatGPT was asked to fix them, and the service is
going public, so every future generation must follow the fix. Cause: each clip is its own generation, image
tools keep no pixel scale between generations, and the pipeline fitted body outline and height, which change with
the pose. Measured on the near eye's height (the head's most rigid part), the art that passed the old checks
had the sleeping head 8 % larger than the standing reference, the walk 5 % and the hanging pose 6.5 % smaller,
and the run 8 % larger than the walk. The packer's rest-to-walk outline fit made it worse.
`tools/aimon_head_scale.py` now sets the size:
- Stand is the truth.
- Hubs with neutral eyes and own-pose cycles (walk, run) are fitted by eye height.
- Lie and ready are fitted through their joining clips.
- Transitions match their hubs by outline at both ends and ease between them.
- Every drawing is rescaled about the pivot at sub-pixel placement.
The checker fails anything more than 3 % off, and the packer no longer rescales. The pack check compares the
packed pixels with the art. Generation side: `tools/aimon_sheet_canvas.py` makes the ruler sheet (approved poses
already in the first and last cells) that every sheet request edits, and `--scale ruler` cuts it. Hub renders
are fitted by eye. The hanging pose at the true size is 155 px tall in a 160 px canvas, so Nyamo's body_height
went from 120 to 116 (stage range 112-128) in the same single resample. Every hub and clip is now within 0.5 %,
walk and run within 1.6 % (one pixel of eye height at 4x). Rounding each drawing's placement to whole pixels made
`blink` pop (4.9x its median step), hence sub-pixel placement. `grab_start` got two RIFE in-betweens for the
wider lift, and refine now keeps a clip's length down to 17 ms per drawing.

### Smooth changes between animations (2026-12-02)

Kim: "gaps animations are also unnatural. they seem to be stutter rather than smooth transition", "it's an public
service ... you should achieve professional quality". A replay of the brain at 60 Hz (`species_sim --trace`,
judged by the new `tools/aimon_playback_check.py`) found four causes:
- Uneven cadence: pack durations of 20/25/37 ms showed drawings for 1, 2 and 3 refreshes in turn, 21,208 of 94,599
  in an hour, and the walk cycle's last drawing was held 100 ms every 0.8 s (its loop seam never got
  in-betweens). Now every clip is on the 60 Hz grid with in-betweens at exactly k/n of each gap (seams included),
  and the core samples mid-refresh: 0 of 615,668 drawings off the grid.
- Pops at clip changes, 7-15 % of body height: clips were anchored one by one, so the lie drawing sat 16 % and sit
  7-8 % away from where their clips put her. `aimon_head_scale.py place` registers every seam and solves the hub
  positions; bridges into the walk cycle start or end on its own first drawing.
- Walks ended mid-stride, so the body jumped 9-15 % into walk_stop. The walk and run cycles now follow the distance
  walked at the walk's cruise speed, and the stop is moved to a cycle end (`sp_elapsed`, `sp_aligned_stop`).
- Facing flips: `turn` played when the brain already faced the new way and the next clip flipped her back (32 of
  69 turns), and a walk decided during look_around started facing the new way without a turn. Now her facing on
  screen changes only through the drawn turn, inserted at the standing hub whenever the brain wants the other way
  (off screen at an edge she just faces the brain's way).
Result on a 3-hour replay: worst clip change 3.1 % of body height (was 14.3 %), no facing flip, no backwards walk,
every drawing on the grid; 1,710 distinct images, pack 14.4 MB.
Walk <-> run changed between two different drawn poses (outline 6 % apart, head equal); fixed by drawn bridges,
see the next entry.

### Drawn gait changes: run_start and run_stop (2026-12-02)

Kim approved generating the missing art ("Yes, generate them"). The ChatGPT sheets were requests to edit ruler
sheets (`aimon_sheet_canvas.py`), with the approved first and last poses already drawn. Gemini got the same
prompt; its walk came back with two drawings facing right, a 20 % larger second row and its watermark, so it was
rejected (`aimon_key_white.py` now keys its white background). The first `run_start` had 4 drawings, and its bound
fell 15 px onto the gathered pose in one drawing; RIFE could only ghost that gap. The redrawn 6-drawing sheet adds
the landing and passes. The core plays the bridges whenever she changes gait, at the cycle seam: walk <-> run
joins now move the body 0.9-1.3 % of its height (were 5.5-6.2 %, outline 7-8 %). Two tool fixes came with it:
- Cycle hubs are sized by their first drawing, the one bridges join. Sizing by the cycle's median made `fit` and
  `place` undo each other by 1.8 %.
- A bridge end becomes the cycle's own drawing only if the two are the same pose (silhouette IoU >= 0.8).
Also generated: a cleaner walk cycle (ChatGPT), shipped on Kim's pick ("Ship new walk"). By eye it measured 4.9 %
off the old walk while its outline matched the ruler cell; the head fit enlarged it 4.9 % and its bridges ease 3.1 %
into it. In the replay its body step per refresh is 0.31 % of body height at the median (old 0.38 %) and 0.93 % at
the 95th percentile (old 1.05 %); joins 0.6-1.1 %.

### Back to the idle drawing without a size change; one head size per drawing (2026-12-02)

Kim: "still switching between other animations and default idle image is stuttering (size is different)", then
"between frames, it's head suddenly gets bigger or small". Three causes:
- Every clip that starts or ends standing had its own drawing of the standing pose. These matched the idle drawing
  in outline area (the only thing the checks compared) but were 4-7 % wider and 1-4 % taller, with a 3-8 % smaller
  head. Each return to idle changed her shape (look_around -> idle 7.9 %, react_tap 6.4 %, stand_up 4.5 %).
  `place` now ends every clip on the hub's own drawing when the end is meant as that pose (IoU >= 0.75, same
  eyes). It keeps a swap only if the clip still passes its art check. The playback check now also compares width
  and height at every clip change (3 %).
- Inside clips, each sheet cell is drawn at a slightly different scale. `tools/aimon_head_steady.py` chains the
  head ratio between neighbouring drawings by line-art matching and eases every drawing onto the line between the
  two hub drawings. Head steps went from 3.2-3.8 % (sit_down, stand_up, stretch, land, battle_enter) to 1.1-1.7 %.
  The release fails a step above 3.5 %; happy keeps 3.3 % in mid-jump, because steadying it would break its
  body-centre limit.
- The eye-height ruler can mislead: other generations drew larger eyes in smaller heads (sit: same eyes, head
  about 8 % smaller). Across poses it stays the hub ruler; within clips the head itself is measured.
Redrawn with ChatGPT from ruler sheets:
- blink: the idle drawing itself with only the eyelids edited (`tools/aimon_eye_edit.py`); the old blink's body
  was 4 % narrower.
- lie_down (get_up is its reverse), with the exact sit and lie drawings at its ends. It uses the new contact
  `settle`, because the front paws must step forward between those two poses; the old clip only passed by ending
  away from the lie drawing.
- wake: now a sleepy stir that starts and ends on the exact lie drawing; before, it ended awake and the next
  clip started asleep.
Result on a 3-hour replay: every idle join 0.9 % (the breath itself), lie/sit joins 0-2.4 % (were 3.9-4.6 %), worst
jump 1.7 % (was 3.1 %); 1,707 distinct images.
The release replay (64-bit Linux) then failed walk -> walk_stop 69 times at drawings 23-27 of 41: there the stop
did not land on the stride seam, though it did on Windows. The core no longer trusts that arithmetic. When she
stops off the seam, the walk or run cycle plays on, on the clock, to its seam before the bridge (`finishing` in
`tm_species_picture`); with the alignment disabled on purpose, the 3-hour replay still passes. A short press while
walking now brakes her to a stride end instead of halting.

### Modules: Vim on and off, and screen recording (2026-12-02)

Kim: "set vim as a moedule of aimon. in aimon web, i can activate/deactivate modules freely. also, add screen
recording module on the web. shortcut is ctrl+alt+r and it's editable. it can record screen, window, and only aimon
with user's choice".
- **Modules**: `[modules]` in the settings (`vim`, `record` and the recorder's settings), the account document
  `modules` merged per key, three-way, by `zsync.c` like `pet` (`MOD_KEYS`, `format_mods`, `mods_value`,
  `mods_save` through the new `config_save_value`, which adds the section to an older file; base in the registry
  value `modules`), the long poll wakes the sync for it, the web page's 모듈 card writes it through `setModules`
  (server-side checks; only the changed keys, so a key no PC wrote yet stays each PC's own), the tray's 모듈 submenu
  (`IDM_MOD_VIM`, `IDM_MOD_REC`) and therefore the web's mirror of the PC menu. Measured on BOOK-EMQEHUPDHA: a
  `put` of `vim: 0` reached the PC in about 10 s ("1 module setting(s) from the Aimon account", "the Vim module is
  off", `[modules] vim = 0` appended, the republished menu without Vim's items); the tray switch back pushed `vim: 1`.
- **Vim off** = `input.c` `s_vim_off`: every former reader of `s_paused` reads `vim_idle()` (paused or off), so the
  keys pass, the pointer shows and the touchpad and CapsLock are left alone through the paths a pause already took;
  `handle_hotkeys` matches the record hotkey first and then nothing of Vim; `input_vim_apply` (on `WM_INPUT_CONFIG`,
  and before the hook exists) ends mouse mode, the hints, a lock and pending keys. Not Vim: the pet's Shift twice
  still reads the real pause only. The touchscreen-top block is Vim's (off with it, kept while paused, as before).
  Sticky Keys are left alone while Vim is off. `input_is_paused` answers paused-or-off for the touchpad and the
  tray; `input_vim_on` tells them apart (the icon is not grey for Vim off, the tooltip says "Vim off").
- **Recorder** (`recorder.c`, README "Screen recording"): screen, window, aimon; H.264 + AAC MP4 to
  `Videos\Aimon`; the REC label; a saved-file balloon that opens the folder (`tray_balloon_record`,
  `NIN_BALLOONUSERCLICK`); tray submenu 화면 녹화 (`IDM_REC_*`) and stop item, so the web page can start and stop it.
  Measured (1920 x 1080, hardware H.264 encoder): GDI `BitBlt` of the screen 20-25 ms a frame (26.5 fps for a 30 fps
  recording) -> DXGI Desktop Duplication 4-6 ms (29.8 fps at 30, 56 at 60 after `timeBeginPeriod(1)` on the capture
  thread); a full-screen window through `PrintWindow(PW_RENDERFULLCONTENT)` 41 ms (15 fps) -> cut out of the
  duplicated monitor while it is in front, 6 ms; first frame 1.25-1.4 s after the start -> 0.36-0.9 s by opening
  the sound device (0.4-0.6 s) on its own thread beside the encoder (0.4-0.65 s). Recorded frames against
  simultaneous `gdigrab` screenshots: mean difference 0.3-0.7 of 255 upright (23-90 flipped). Aimon mode with the
  real Nyamo: one clean cut-out on #00FF00; video 3.83 s, sound 3.82 s. Sound was checked only as silence (nothing
  played during the tests).
- Not verified here: the physical `Ctrl+Alt+R` press and its menu (the hook ignores injected keys; the tray
  commands ran the same `recorder_start`), sound with something playing, Windows before 10 2004 (the REC label
  and Tailmon would show in captures), the web card (the server deploy was left to Kim).
- Lessons: a bulk rename of a flag's readers must skip the helper that reads it (`vim_idle` called itself: a stack
  overflow at start, C00000FD in the run record). Screen capture through GDI costs a whole frame budget at 1080p;
  use Desktop Duplication and keep GDI as the fallback. `SetWindowDisplayAffinity` works only on windows of the
  calling process (error 5 from the harness on the real pet).

### Off screen for good, and a 소환 that did nothing (2026-12-02)

Kim: "aimon goes off screen and never return even when i click 이 곳에서 소환". Three causes, all fixed:
- **The core never re-read the screen.** Since the brain moved into `tailmon_core.c` (`2cab719`), the work area and
  the desktop were read once, in `tm_start_life`. After a display change (sleep, a new resolution or scale, a monitor
  unplugged) she roamed the old area: in a replay with a 2560 px monitor swapped for 1920 px she stayed off screen for
  all 3 simulated minutes. `tm_refresh_bounds` reads both on every tick; when the work area changes she is clamped
  into it (a walk whose goal may now lie outside is stopped). The same reaches Android (`nWork` on a turn).
- **A summon to a device that is off.** The web listed every device of the account, and this PC appears twice under
  one name: Aimon started by an agent inside the Claude desktop app reads a packaged copy of `%APPDATA%` and is its
  own device (`pc:4e6…` beside the real `pc:35e0…`). A summon to the copy walked her off the live screen, and the
  live PC then waited for the copy (never running) until its lease ended. The server now marks a device online
  while it called within 90 s (`online_`, script cache `l:<device>`, set on every call); the web and `summon` refuse
  a device that is off, and the page shows 켜짐 / 꺼짐 and the id's end for two devices of one name. `send` takes
  the last device of that kind if it runs, else another of that kind that runs.
- **Nobody waits for a holder that cannot be showing her.** `handTo_` waits for the old owner only until
  `SHOWN_MAX` (65 s) after its own last claim or renew (`ownAt`, set by `presenceWrite_` when the caller is the
  owner, 0 after a hand-over): a fail-closed holder hides by itself 60 s after that, and one that never took her
  is not waited for at all. A phone whose screen went off is waited for at most 65 s after its last renew (was the
  full 90 s lease).
- **소환 on the PC that holds her.** It was greyed out whenever this PC held her and thought she was shown, so a pet
  off every monitor could not be called. It is always there now; on the holding PC it walks her back in from the
  nearest edge of the monitor under the pointer when the middle of her window is on no monitor
  (`secretary_presence_recall`). `tm_core_resume_here` also ends a walk off that was still running.
- Checked: MinGW 6.3 build with `-Werror`; the replay above against the old and new core; `handTo_` / `clear_`
  cases under Node with stubbed Apps Script services (live holder waited for until `ownAt` + 65 s, the copy that
  never took her not waited for, a silent phone not waited for, old documents without `ownAt` still wait).
- Lesson: anything a platform callback reports can change while the program runs; a core that caches it must
  refresh it, and a test should change it mid-run.

### Several Aimons: eggs in the shop, hatching, admin forms (2026-12-02)

Goal: a player owns several Aimons; a new one is bought as an egg in the shop, hatches and grows on screen; the admin
(the owner) can add any Aimon and set any form directly.
- **Server** (`server/Code.js`): the server-only document `aimons` `{active, n, list: [{id: 'a<n>', line, start, bank,
  since, born, fixed?}]}`, added to `SERVER_DOCS_` so `put` refuses it. `aimonsOf_` returns the stored document or, for
  an account without one, a default single Nyamo at stage 2 with `since: 0` (so its exp is the account's presence exp
  and no existing account loses its pet); the default is never written until something changes. A pet's own exp =
  `bank` + (while active) the presence exp earned since `since`; its stage is `fixed`'s stage if the admin set one, else
  `max(start, computed)` (0 < 30 exp, 1 until level 5, then 2). Switching (`select`, an egg, an admin add) goes through
  `locked_` + `commit_`: the old pet banks its exp and the new one starts from the presence exp, one change number.
  `LINES_` holds the nyamo and dambi stages 0-2 (data stays in `assets/species/`). The shop gained kind `egg`
  (`egg-dambi`, `egg-nyamo`, 60 coins; `CATALOG_.ver` 2), refused at `AIMON_MAX` 8; `buy_` delivers it through
  `EFFECTS_` like an instant item. API `aimons` / `select` / `adminSet` / `adminAdd` (devices and the web page),
  `whoami` and `status` carry the active pet as `aimon: {id, line, form, stage, level}`.
- **Admin**: `isAdmin_` compares `hash_(email)` (lower-cased, trimmed) with `ADMIN_HASHES`; `tools/deploy_server.sh`
  writes that array into `server/secret.js` from the hashes of `~/.config/aimon/admins` (optional file). No address is in
  git.
- **Web page**: a 내 아이몬 card (name, stage, level, EXP bar, egg countdown, the active one marked, 데려오기), the egg
  items buy through the shop's existing flow and refresh the card, and for an admin a form dropdown per pet (자동 + its
  line's forms) and an 아이몬 추가 row.
- Why: the shop and evolution needed pets you actually raise; the per-pet exp in `bank`/`since` keeps the account's one
  presence clock but lets each Aimon grow on its own. Not built here: the egg and baby clips on screen (docs/SPECIES.md
  8), several pets on screen at once (only the active one shows), and per-pet stats (still account-wide).
- Checked under Node with Apps Script stubbed (`aimonsOf_`, `petExp_`, `petStage_`, `setActive_`, `aimonsView_`,
  `adminSet_`, `isAdmin_`): the default view, an egg added and banked, the hatch and level-5 thresholds, a fixed form,
  switching back, admin detection and the wrong-line refusal. `tools/server_test.py` gained the default-view, select
  and non-admin-refusal checks. The live deploy was left to the owner.

### The active Aimon on every device: packs on demand (2026-12-02)

Kim: "each device shows the ACTIVE Aimon's current form." Until now the PC embedded Nyamo's `NYAMO_PACK`, and the
phone bundled `nyamo-z.vtm`, so a bought Dambi, an egg that hatched and a pet that evolved all still showed Nyamo.
The server already said which pet was active: `whoami` and the web page's `status` return `aimon: {id, line, form,
stage, level}` and the server-written `aimons` document changes on a purchase, a switch, a hatch or an admin form
(the `wait` long poll hears it).

What changed: a pack on demand. Nyamo's stays bundled; any other form's pack is fetched once from the rolling
`latest` release (`<form>.vtm` + `<form>.clips` on the PC, `<form>-z.vtm` + `<form>.clips` on the phone) with
`packs.json` carrying each file's sha256, stage and line (`tools/aimon_packs_manifest.py` writes it from
`assets/species/packs.list`; the release uploads the committed packs). The SHA-256 is checked before a temp file is
renamed into the cache (`%APPDATA%\Aimon\packs`, `filesDir/packs`); a failure keeps the current pet and retries at
most every 10 minutes. A form with no pack falls back to the nearest form of its line at or below stage 2 that has
one (damkong -> dambi), else Nyamo, logged. When the active form changes and its pack is ready the species swaps in
place: `tm_core_load_species` and the pack reader reload, the brain (position, facing, presence) stays, the stand hub
starts, the old pack is freed, and the window moves by the pivot (the canvas differs per stage: 112/128/160).

Where: PC `aimon_packs.c` (new; worker download, SHA-256, manifest, fallback, the swap handoff), `secretary.c`
(`secretary_set_active_form` / `secretary_apply_pack`, keep the applied pack across a DPI rebuild),
`secretary_motion.c` (`open_species_file`, already there), `aimon_net.c` (`aimon_form_refresh`, `whoami`'s
`aimon`), `tailmon_presence.c` (re-read the form on start, on the `aimons` document, and as exp moves so a hatch
or evolve is seen), `main.c` (start/stop, `WM_APP_PACK_DONE`, `PACK_TIMER`), `vim.rc` (unchanged: Nyamo still
bundled). Phone `AimonPacks.java` (new), `TailmonBrain.java` (packs as byte arrays; `swap`), `tailmon_jni.c`
(`nCreate`/`nSwap` take the bytes; the core keeps its own copy), `TailmonService.java` (form read on the net thread,
swap on the main thread). Release `release.yml` writes and uploads `packs.json` and the pack files; the form list is
`assets/species/packs.list`.

Lessons: the SHA-256 must be a self-contained implementation on the PC (MinGW.org 6.3 cannot rely on Bcrypt's
one-call hash, which is Windows 10+), and the fallback must prefer the highest stage at or below 2, not the first
entry. Never fetch or decode a pack on the keyboard hook or the UI thread; the download is a worker and the swap is
one short call on the UI thread. Re-reading the form only when exp or the `aimons` document moves keeps the hatches
and evolutions prompt without polling `whoami` every few seconds.
Review fix: the PC painted every form into the same 184 px cell, so an egg (112 px canvas) or a baby (128) would have
shown as large as the partner; the cell now scales with the form's canvas (`form_canvas`) and is rebuilt on a stage
change. Art tools: `aimon_anim_check.py` skips the head-size test for eggs (no eyes), and a plan clip may set
`order` to skip a cell the image tool drew wrong (Dambi's turn).

### Dambi: the second line, egg to partner (2026-12-02)

Kim: "this is new aimon, dambi. referencing nyamo, generate all needed animations using chatgpt". Kim's own drawing
(a peach-pink fawn with two ribbon-like looping horns) is the stand reference; ChatGPT drew everything else from
ruler sheets: Dambi's hubs and 34 clip sheets, her egg (담비 알) and her baby 담콩 (Damkong) with its hubs and 23
sheets. Sonnet browser workers ran the ChatGPT tabs; DeepSeek was tried for the checker grind and retired by Kim
("never use deepseek") after one job ran over 6 hours.
- Result: `dambi` passes every check with all 37 clips (pack 1,896 distinct images); `damkong` passes with its life
  clips except run, run_start and run_stop, which need sheets (1,543 images); `dambi-egg` passes but has 201
  distinct images, under the 1,000 minimum, so it is not packed. `packs.list` ships dambi and damkong; until the egg
  ships, an egg falls back to the line's partner on screen.
- Head ruler: Dambi's dark maroon iris touches her dark lashes. The first band (hue 325-355, val 0.2) took the lashes
  in and measured the same eye 15 % apart between resamples, so `fit` oscillated (+3.6 % then -6.5 %). The iris
  core (hue 335-350, sat 0.5, val 0.28) holds within 1.5 %. The run hides the eyes behind swept ears and horns and is
  sized through its bridges (`expression_hubs`).
- Image faults handled without redrawing: speckled cut-out edges (alpha kept only inside the solid mask), one sheet
  on white (keyed), `turn` drawn twice without the final mirror (its last cell is the mirrored first, drawing 4 that
  turned back is skipped: plan `order`), the run sitting 40 px too far left for the horns (shifted, seams re-placed).
- Tools: `aimon_eye_edit.py --min-iou` (her thin horn loops put a true eyelid edit at 0.894 overlap),
  `aimon_align_front.py` (planted clips whose cells sit a pixel apart), `aimon_build_plan.py` (plan `order`,
  `no_refine`, `align_front`, `--sway`/`--breath` derived commands, forms without a head ruler), `aimon_head_scale.py
  place` refuses an end swap that adds a new kind of failure. The release replays and checks every pack in
  `packs.list`, not only Nyamo's.
- Eggs (Kim: "exempt eggs"): stage 0 is exempt from the 1,000-image minimum (`aimon_pack_species.py`,
  `aimon_pack_count.py`), and the egg ships (201 images). The core had no egg handling: it refused a clip table
  without `idle_breath`, and the brain would have slid an egg around the screen. Egg mode (`egg_idle` as the
  standing loop, roaming off even across `tm_core_set_art`, `egg_wobble` on a tap or now and then, missing poses
  fall back to the standing loop); `species_sim` checks an egg for its standing loop instead of walks and
  handoffs; the release skips the head check for forms without a head ruler.
- Lessons: pick a head-ruler band that measures the same eye the same at three resample scales before fitting; an
  image tool will not mirror a pose on request, so mirror the approved drawing; a stage-0 egg cannot reach 1,000
  distinct images with three short clips (open question to Kim).

### Kim's Command list: a short pet menu, teleport, module community, fast switching (2026-12-02)

Kim's six requests from the z front page, delivered together (an earlier session had started items 1-3):
- **Right-click menu** (Kim: "move these into aimon web's private settings. the only menus remaining ... summoning
  aimon, opening web and quit"): right-clicking her or the tray icon shows only **Aimon 이 PC로 소환**, **Aimon 웹 열기**
  and **종료** (`tray_show_menu`). The full menu (`build_settings_menu`) is still built, published as `m-pc-<id>`
  and run from Aimon 웹 → 개인 설정 → 내 기기, which validates every command against it.
- **Teleport** (Kim: "add new animation of teleporting just like maplestory pets ... for faster transition"): the
  walk off one edge and in from the other is gone. One 360 ms timeline each way (`TM_TELEPORT_FX_MS`): an original
  light effect from ChatGPT (sparkles, a spiral, a column of light, a burst; 12 drawings, `assets/effects/teleport`,
  `tools/aimon_fx_sheet.py`) is drawn over her while her body fades in place under the column at its own drawing and
  size (docs/ANIMATION.md 6). Leaving plays it forwards, arriving backwards, so a reversal mid-way continues from
  the same picture. It is an effect, not a form: the 1,000-image minimum does not apply. PC: `compose_teleport`
  fades the premultiplied body into a canvas and draws the strip over it, presented at full opacity; phone: the
  same strip over the bitmap (`TailmonBrain.draw`). The release time no longer depends on the distance to an edge
  (the walk took up to several seconds on a wide screen).
- **Module community** (Kim: "any user can create/release their own module ... need community function and more
  modern ui"): Aimon 웹 has three tabs (내 Aimon, 모듈 커뮤니티, 개인 설정). Anyone signed in with Google publishes
  modules made of up to six declarative actions (HTTPS link, timer, counter; no code runs), with a public creator
  name; releases are immutable and versioned, installs are pinned per account, an update keeps the matching
  widgets' state, the catalog is searchable and sorts by 최신 / 인기 (install counts, `cm:installs`) / 내가 만든 모듈
  (`server/Community.js`, `server/community.html`, `tools/community_test.mjs`).
- **Still while the bubble is open** (Kim: "don't let aimon move around as bubble appearing on different position
  seems weird"): the core already stopped new behaviours on the PC; the phone never told it (`bubble_open` was NULL
  in the JNI). Now both do, a walk brakes to its stride seam (8-69 px in `species_sim`) with the bubble following
  her, and then she stays put (checked for 60 s). 2026-12-03 (Kim: "when bubble chat is opened, don't let aimons
  move around"): the brake was still moving her, so an open bubble now halts the walk on the spot (`advance_pet`
  PET_WALK goes straight to PET_SETTLE; species mode plays the stride out in place to its seam, as any stop off the
  seam does) and ends a turn before the walk it leads into. `species_sim` fails on any pixel of movement.
- **Back closes the bubble on the phone**: the bubble window is focusable (with `FLAG_NOT_TOUCH_MODAL`, so touches
  outside still reach the app below and close it) and handles `KEYCODE_BACK`.
- **Fast switching** (Kim: "as soon as the pc goes sleep and i turn on the mobile screen, aimon transfers to the
  mobile and vice versa"): before, a sleeping PC kept its lease and the phone waited up to 65 s. New server call
  `park`: the holder that goes away hides her and gives up its lease at once (PC: `TP_EV_AWAY` on sleep, lock and
  display off; phone: screen off). New claim reason `wake`: a phone screen turning on takes her only from nobody (no
  owner, parked or lapsed), so it never steals her from a PC in use; a PC in use or waking takes her as soon as the
  phone parks. The PC claims again when its display comes back on (not at the lock screen) and 소환 on a parked PC
  claims. `tools/presence_test.mjs` checks it offline; the release and `deploy_server.sh` run it.
- Release unblocked: every release since `183ca5e` failed the playback check on dambi, damkong and dambi-egg (pops
  up to 13 %), so Dambi never reached users and this change could not ship either. `packs.list` holds the Dambi
  forms back (commented, with the reason) until they pass; clients fall back to Nyamo as they did. HANDOFF.md lists
  the failing seams.
- Android CI was red since `8a28d5f` (`Account.signedIn(this)` inside an anonymous Runnable); fixed.
- Deployed with the earlier unpublished server change (device 켜짐/꺼짐, summon only to a running device, `f6b1a83`).
- Lessons: a host callback left NULL silently disables a core rule on that platform (bubble_open on Android): when
  a rule lives in the core, check every host passes its input. A lease is a fail-safe, not a handoff: a device that
  knows it is leaving should say so (`park`) instead of letting the lease run out.

**Back from a dark screen with the teleport; the widget behind maximized windows (2026-12-03).** Kim: "when i
turn on my mobile screen, show teleport effect when aimon appears instead of just appearing". A park (phone screen
off; PC sleep, lock or display off) marked the hide as a lease hide, so the claim that took her back with the same
`seq` resumed her in place without the effect. Now a park never does that: the phone teleports her in on the first
showing after its screen was off (`fromDark` in `TailmonService.arrive`), the PC on the first showing after a park
(`g_lease_hidden` stays FALSE). Only a lease that lapsed while the screen stayed lit still resumes in place. Kim: "i
don't see widget from pc when aimon is on my phone": with the taskbar on auto-hide the work area is the whole
monitor, so every maximized window counted as full screen and `fullscreen_in_front` hid the widget; a maximized
window (`IsZoomed`) no longer counts. Kim's "aimons still walking outside screen instead of teleporting" was this
PC still running a build from before the teleport (22:08, the teleport landed at 22:45) that also predates the silent
update, so it never updated itself; it was replaced by hand once. Lessons: a full-screen test by rectangle must
exclude maximized windows (auto-hide taskbar); a PC build older than the silent update must be replaced once by
hand.
Then Kim: "even when my mobile and pc screen is off, the summoning icon should be there (appearing timing is too
late after turning on the screen)": the phone hid the widget with the screen (`screenOn` in `refreshWidget`) and
showed it again only after `ACTION_SCREEN_ON` plus its fade, and the park's answer never refreshed it. Now it stays
up on a dark screen (a dark screen without her = this phone parked her) and every presence answer refreshes it. The
PC widget had no screen-off rule (parked counts as elsewhere), so it already stayed.

**The fastest switch; she stays on a dark screen; the home-screen widget (2026-12-03).** Kim: "i need the fastest
switch between pc an mobile. also, widget doesn't show just like other widget apps on android neither. and if
possible, as same as the widget, instead of summoning after screen on, remains there as if it were there even when
screen is off. of course, exp should not be gained when screen is off". No server change (a deploy from this PC
would have dropped the admins: `~/.config/aimon/admins` is missing here).
- **She stays on a dark screen.** A park no longer hides her: the phone (screen off) and the PC (sleep, lock, display
  off) park at the server, which counts her as gone (another device takes her at once, `from` = none), but keep her
  drawn (phone `parkedHere`, PC `g_parked` without `secretary_presence_leave`). Screen on again: she carries on
  where she is (`resumeHere`) and `wake` takes the lease back. Another device took her meanwhile: she is removed
  (in the dark when the long poll told it, else she teleports out at screen on). The phone keeps its long poll in
  the dark while she is parked there and for 10 minutes after screen off (`pollAllowed`). Fail closed spares a
  parked pet only while its screen is dark or locked; back on screen the claim has 10 s to confirm her. No exp while
  parked (PC: `!g_parked` in the count; phone: counted only on a lit screen as before).
- **Faster hand-over.** The PC takes a parked or free Aimon on any input (`TP_EV_TOUCH`, `wake`, at most every 3 s),
  not only the first after 5 minutes idle (she used to stay away after a phone parked her unless the PC had input in
  the last minute). A device in use shows a free Aimon at once, ahead of its claim (`show_ahead` / `showAhead`, when
  the doc is fresh: just received, or the long poll answered in the last 35 s); the answer confirms her, a refusal
  sends her out, no confirmation in 10 s hides her. The PC applies the presence that the long poll's answer carries
  instead of asking for it again (one round trip less on every hand-over). The old holder releases when its teleport
  out starts, not when it ends. Both clients drop an answer the server wrote before the last applied one (`now`): the
  phone compared leases instead, which dropped every park (its lease is now, earlier than the renew's), so a PC that
  parked her stayed live on the phone and the phone took her only after a screen on.
- **Home-screen widget** (`HomeWidget.java`, `res/layout/aimon_home_widget.xml`): Aimon 소환 in the launcher's widget
  list, like other widget apps; her standing drawing on the orb's dark glass, 이 폰으로 소환 / 여기 있어요; a tap
  summons her (`TailmonService.summon`). The floating orb not showing on the phone: `apply` never refreshed it, so
  after a service start it waited for another event (fixed in the previous change).
- Lessons: order answers by the server's clock, never by a field a legitimate change can lower (a park's lease); a
  long poll that already carries the document should be applied, not followed by a read; keep the server untouched
  when the deploying PC lacks a file the deploy writes (admins).

**Dambi's egg on screen (2026-12-02).** Kim: "even after calling dambi egg, nyamo remains to the screen and the egg
not visible". The published `packs.json` held only `nyamo` (the egg was held back for egg_idle -> egg_wobble 4.6 %,
limit 3.5 %), so `aimon_packs.c` fell back to Nyamo. The cause was the art: egg_idle's 4x cells 1, 2, 3 and 5 sat
3-4 px left of cell 0 at the base, so the "rock" slid the egg sideways (the plan says the base never leaves the
ground) and a loop cut mid-rock popped into the upright wobble. The cells were put back on cell 0's base, egg_wobble's
first and last 4x drawings became idle cell 0 (both are the approved stand), the egg was repacked and ships again:
worst seam 2.6 %. Lesson: the 1x planted check reads a single contact pixel and passed this slide; when a playback
seam fails on a loop that can be cut anywhere, measure the base of every drawn cell at 4x before touching the core.

### The rig: one drawing in parts instead of every frame drawn (2026-12-02..03)

Kim plans 150 Aimons before public release, 10,000 images each, aiming at a public service on the scale of
Pokemon and Digimon ("build the based hard"). Measured on Nyamo: 256 ChatGPT drawings -> 1,707 distinct images
(85 % RIFE), 29 MB; 10,000 that way is ~1,500 drawings and ~170 MB per Aimon (~25 GB for 150), and every drawing
is another head-size pop to fix (Dambi fails the playback check at 1,900). Kim approved building a 2D skeletal rig
prototype on Nyamo ("Yes, build it"). docs/RIG.md is the standard; nothing in the shipped app plays rigs yet.
- `aimon_rig.c/.h`: AIRG v1 loader (every count, index and float validated; 400 fuzzed files, no crash), clip
  sampling (Catmull-Rom smooth keys), crossfade from any pose into any clip, procedural breath, look-at,
  ear/tail springs and noise, linear-blend skinned meshes rasterized seam-free into premultiplied BGRA (the
  `tm_motion_paint` format). No malloc in step/render. `tools/rig_render.c` renders sequences; `tools/rig_test.sh`.
- `tools/aimon_rig_build.py`: ChatGPT parts sheet (`rig/nyamo/source/`, prompt kept) + `reference@4x.png` ->
  rig. Parts registered by palette agreement + outline alignment inside body-plan windows; regions snapped to the
  drawing's outlines; hidden fill only under the parts a part joins (JOINS); limbs from the ChatGPT drawing.
  `tools/aimon_rig_motion.py`: the quad_small idle, walk (lateral-sequence gait), look_around.
- `tools/aimon_rig_check.py` (gate) and `tools/aimon_rig_compare.py` (side-by-side video against the pack).
- Nyamo result: 20 bones, 11 attachments, 810 triangles; 1-minute random replay = 3,686 refreshes, all 3,686
  distinct images (10,000 in under 3 minutes of play), worst refresh-to-refresh change 2.2 %, 18 refreshes over
  the crack limit (thin gaps between the swinging front legs). Render 0.88 ms per frame at 160 px, 1.99 ms at
  320 px (was 64 ms before the banded fixed-point rasterizer and coarser meshes). Rig file 936 KB uncompressed
  against 15 MB for the form's zlib pack.
- Lessons (each was a visible fault on the way):
  - Registering a small part inside a flat area scores high on colour alone (torso fitted at half size): add
    outline alignment and search only where the body plan puts the part; keep legs off legs already placed.
  - Cutting overlapping limbs from a three-quarter drawing carries the neighbours' outlines (dark streaks when the
    legs move): take limbs whole from the parts drawing.
  - Hidden fill must go only under the parts a part joins: a tail's fill under the ear showed as a speck when the
    ear sprang; and every joint needs the part behind under the front part's soft edge or it cracks.
  - A coarse mesh reaches past its drawing; an atlas crop smaller than the mesh samples the neighbour's pixels.
  - Judge cracks against the drawing's own gaps (Nyamo's chin/back and leg gaps: 51 px at 1x), not against zero.
- Rejected by Kim on the comparison video (2026-12-03): "no it's terrible. let chatgpt do the work, as you are
  terrible at visual work". Front legs read weaker than the drawn pack and the cut-out moves looked puppet-like.
  Lesson: Claude does not judge or design the look; visual work goes to ChatGPT (Codex) and Claude keeps to the
  brief, code and checks (CLAUDE.md).

### Motion from Gemini video: first and last frame clips (2026-12-03)

Kim's point: one drawn image per frame is the best quality, but drawing 10,000 per Aimon does not scale. Test on
Kim's free Google Flow account (owner: "instead of api, use my gemini account free tier for test first"; Kim agreed
to Flow's privacy notice and confirmed the rights to Nyamo's images): Omni 1.2, Frames to Video, 720p, 8 s, 24
credits each. Clip 1, stand -> stand idle look-around: 192/192 distinct frames, background white throughout, feet on
one pixel row, area 98-102 % of the drawing, frame change median 2.1 % (max 7.0 %), ends within 5/255 of the
drawing. Clip 2, walk contact -> walk contact in place: 192/192 distinct, centre within 15 px, no detached parts,
area 92-100 %, change median 6.5 % (max 9.5 %), frame 177 matches frame 1 (IoU 0.99), so 1-176 loop. Kim: "wow
perfect! go with it". docs/ANIMATION.md 8 records the method and prompt rules. Codex's redraw of Nyamo's walk and
idle (uncommitted, backup .tmp/codex-wip) is superseded and was taken out of the working tree. Kim: no money, free
only, "first, let's finish nyamo's work". Built `tools/aimon_video_clip.py` (import, hub ends, toe planting, 60 Hz
timing, canvas check), the clips.json `video` rule and its use in aimon_anim_check, and Nyamo's queue (30 clips,
127 s: about 381 credits at 720p, 8 days of free Flow, 3,048 frames). Neither test take ships: imported as
look_around, clip 1 passed every check after planting except the canvas edge (tail past the right edge in 25
frames); the walk take leaves it in 60. Lesson: a video model moves the tail wider than drawn clips; keep it close
in the prompt and let the importer reject takes that leave the canvas.

### The selected Aimon shows, every switch teleports, a summon widget, names, silent PC updates (2026-12-03)

Kim, four requests: "switching aimon doesn't update to the selected aimon both on mobile and pc"; "make every aimons
to teleports with effect when switching between pc and phone"; "leave small modern designed widget on the screen when
not on the screen, then pressing them to summon aimon both on pc and mobile"; "implement name change function (when
buying or getting aimon, and buying name change item)".
- **Why the selected Aimon did not show.** Kim's account had Nyamo (active) and a Dambi egg that had hatched into
  Damkong. Damkong and Dambi were held back from `packs.list` (seam pops), so both clients fell back to the line's only
  packed form, the egg: selecting Damkong showed an egg. Both forms now ship as `preview` (packs.list third word):
  `species_sim` and the art checks still block, the playback-seam and head-step checks print warnings for them only
  (local replay: damkong 13.0 % at sleep_loop <-> sleep_shift, head step 4.3 % in stand_up; dambi 10.5 % at
  sleep_loop -> get_up). HANDOFF.md keeps the seams to fix.
- **A stale download could win** (PC `aimon_packs.c`): switching back to Nyamo while another form downloaded applied
  Nyamo at once, then the finished download put the other form on screen; and `secretary_set_active_form` skipped the
  request when the form on screen matched, so nothing cancelled it. Now every result carries the request it answers
  and only the latest lands; a form shown as its line's fallback looks for its own pack again after 30 minutes.
- **Phone size per stage.** `TailmonBrain.swap` kept the partner's height for every form, so an egg or a baby was
  drawn as large as the partner (the PC scales its cell with the canvas since 8a28d5f). Her height now follows the
  canvas (egg 112, baby 128, partner 160 of 170 dp) and the window moves by the pivot so her feet stay put
  (`nMove`). The JNI paint buffers grow when a larger form comes in (`cap`); before, a swap to a larger form would
  have overrun them.
- **Every switch teleports.** The core gained `tm_core_morph_out` / `tm_core_morph_ready` / `tm_core_morph_in` /
  `tm_core_morphing`: the device-handoff timeline played around a pack swap on one device, held faded out (not gone,
  she stays on this device) while the host loads the new pack, then in on the same anchor. A leave or vanish during
  it cancels it (the host then swaps without the effect). PC: `secretary_apply_pack` keeps a copy of the pack and
  `frame()` swaps it once ready (`swap_step`); phone: `beginSwap` / `stepSwap` in the frame loop and before an
  arrival. `tools/species_sim.c` now runs the device teleport for eggs too and a morph check for every shipped form
  (nyamo, dambi-egg, damkong, dambi all pass).
- **Summon widget** (`aimon_widget.c`, `SummonWidget.java`): while she is not on this device (`tailmon_presence_elsewhere`:
  signed in, a server answer seen, another owner or parked, nothing of her on screen; phone: the same from the
  presence document), a 50 px orb on the side edge: dark violet glass, a violet-to-teal ring, the active form's
  standing drawing (`tm_core_still_frame`, `secretary_still_picture`, `nStill`: her own pack, no drawn art), a soft
  shadow; hover lights the ring and slides out "이 PC로 소환" (phone: "이 폰으로 소환" for 2.6 s when it appears); a
  press shrinks it and sends a ring outwards, then summons. Drag moves it; it settles on the nearer side edge, stored
  per device (registry `Widget`, phone prefs `wx`/`wy`). The PC hides it behind a full-screen window and leaves it out
  of captures (`WDA_EXCLUDEFROMCAPTURE`). Rendered offline at 150 % on light and dark backgrounds before shipping.
- **Silent PC update** (`update.c`): the PC never updated by itself, and its update item had moved into the private
  settings, so this laptop still ran a build from before the teleport (22:08 vs `efbaa30` at 22:45). Now 2 minutes
  after start and every 3 hours it reads the release's `Aimon.exe.sha256` (`<sha256> <commit time>`, release.yml),
  downloads only when that names another exe from a newer commit than this build (`AIMON_BUILD_TIME`, Makefile;
  `update.o` is rebuilt every build so the stamp is current), verifies the hash, and installs once the PC has been
  idle a minute and no recording runs. A local build from the same or a newer commit is kept.
- **Names** (server, web): every pet has an optional `name` (1-12 code points, no control characters); views carry
  `name` and `displayName`, `whoami`/`status` the display name. An egg is named at purchase (`buy` opts `{name}`;
  a bad name refuses the purchase before any coin moves), `adminAdd` takes a name, a never-named pet gets its first
  name free (`name` API), and the shop's **이름 변경권** (`rename`, 20 coins, catalog ver 3) renames one pet in the
  same commit as the charge. The web page uses one dialog for all three and its hero picture follows the active pet.
  `tools/aimon_name_test.mjs` (30 checks) runs in the release and before every deploy.
- Admin: the live server answered `admin: false` for Kim. `deploy_server.sh` writes `ADMIN_HASHES` from
  `~/.config/aimon/admins`, which this PC does not have, so the last deploy from here wrote an empty list. The script
  now warns when the file is missing.
- Lessons: a quality gate that holds a selectable form back must not leave the player with another form; ship it
  marked and fix the art. A cancellable request needs its answer tagged with the request, or a late answer wins.
  Push = live needs a self-update on every platform: a PC that only updates by a menu item falls days behind.

**Claude-drawn Nyamo art removed (2026-12-03).** Kim: "remove unnecessary files such as byeolbada, beyolnyang
which are mess art", then "nyamong is terrible as it was generated by claude. also fix this" and "egg too". Removed:
the code-drawn `reference.png` / `reference@4x.png` of every Nyamo form except Nyamo itself (nyamo-egg, nyamong,
dalmaru, byeolnyang, dalbawi, eunhanyang, wolgung, byeolbada), the `concept/` SVGs, `lineup.png` and `draw.py` that
drew them. Kept: each form's `brief.md` (the prompts for ChatGPT and Gemini) and `briefs.py`. None of it shipped
(`packs.list` ships Nyamo's own art only). `aimon_anim_check.py` lists a missing reference as to do for a concept
line and fails it only for a released line or a form that has clips, so the release check still passes. The egg's
and Nyamong's new designs come from ChatGPT (Codex), built on Nyamo's approved art; Kim picks.
- Lesson: code-drawn stand-ins outlive their purpose and read as the design; leave a form with no picture until
  ChatGPT or Gemini draws one.

### The evolution effect (2026-12-03)

Kim: "add awesome evolution effect for aimon"; during the work: "as you know, on image generating, always chatgpt".
- Before: a hatch (egg -> baby after 30 lit minutes) or a baby reaching level 5 reached the screen as an ordinary
  form switch, the 360 ms teleport.
- Now the core plays an evolution (`tm_core_evolve_out`, `evolve_tick`, docs/ANIMATION.md 7): 1.5 s of her frozen
  drawing turning into a white silhouette in faster and faster pulses (1.5 -> 9 Hz) while light gathers round her
  into a cocoon and a flash; held white while the host swaps the pack; then 1.4 s in which the new form, white,
  grows from the old form's height to its own about its ground point and gets its colour back under a shockwave
  ring and falling sparkles. `TmFrame` gained `fx_sheet`, `white`, `scale`, `scale_ox`, `scale_oy`; the PC draws
  them in `compose_effect` (was `compose_teleport`), the phone in `TailmonBrain.draw` (a `ColorMatrix` tint, a scaled
  destination rect; JNI tick array 5 -> 10).
- Evolution vs switch: whoami's `aimon.id` is now read on the PC too (`AimonResult.pet`); the same id at a higher
  stage than the previous read is an evolution, anything else a switch. One evolution per growth (the flag is
  spent by the next pack swap, shown or not).
- Art: one ChatGPT web sheet (4x4, light on black), then one edit: the flash and burst cells (9-12) touched the
  cell edges (edge brightness up to 93/255), which on screen would be a hard square; the edit keeps every edge
  below 1. Gemini could not check it (no API key on this PC); the edges were measured.
- Checks: `species_sim` `check_evolve` (7 white pulses, 16 drawings, same anchor, held at the flash while the pack
  loads, white only falls and size only grows on the way in, a leave mid-evolution ends gone); full PC build with
  `-Werror`; a 60 fps preview render of Damkong -> Dambi from the real drawings with the core's timeline.

**Nyamong and Nyamo's egg redesigned by ChatGPT (2026-12-03).** Codex (`codex exec --image`) drew three candidates
each from Nyamo's approved stand pose, with none of Claude's old descriptions; Kim picked 1 and 1: Nyamong is Nyamo as
a big-headed kitten (ruff, three star freckles, crescent tail tuft), the egg a teal shell with a cream crescent rising
from the base and two gold stars. `aimon_fit_reference.py` made them the references (`source/chatgpt-stand.png`;
Nyamong 80 px tall on 128, the egg 64 on 112). `briefs.py` identity blocks, hub poses and `egg_hatch` (the crack
now runs along the crescent's edge) follow the picks. Clips still to do.

### Dambi and Damkong lose `preview`: the seams fixed (2026-12-03)

Task from the session that shipped them as `preview`: pass the playback-seam and head-step checks without the flag.
Measured on 3-hour replays (`species_sim`, seeds 4242 and others) before: damkong 20 kinds of clip change over the
limits (worst 13.0 %), dambi 10 (worst 10.6 %, shape 35.6 %). After: damkong worst 1.8 %, dambi worst 3.4 % (limit
3.5 %), both with 0 drawings off the grid, head steps all under 3.5 %, art check and pack scale clean. Causes:
- **Hub loops were never laid on their hub drawing.** `aimon_head_scale.py place` moved `idle_sit` and `sleep_loop`
  with their hub but never measured them: Damkong's `sleep_loop` sat 12.7 % and `idle_sit` 5.7 % of body height beside the
  lie and sit drawings (pure sideways offsets), popping at every sit and lie clip. `place` now registers each hub loop
  on its hub drawing and `seams` fails one that is off (also for the release's art check).
- **Ends that were the pose drawn again.** Damkong's sit_down, stand_up, turn, stretch, happy, lie_down and get_up ends
  and Dambi's yawn, wave and wake ends were the hub pose with the lids a little low (iris height 0.78-0.84 of the hub's);
  the same-pose test (0.85-1.18) refused the hub drawing, leaving 3.6-7.6 % width pops. Test now 0.75-1.33;
  `place --force-ends clip:first|last` for the rest, then `aimon_align_front.py`.
- **Head steps the matcher misreads.** Damkong stand_up 4.3 % and stretch 3.7 % (the matcher reads a lowering head
  about 4 % small per step, conf 0.45-0.55): `aimon_head_steady.py fix` now also spreads the change over neighbours and
  nudges the drawings next to a failing step (<= 4 % total); `--force` for a planted foot a pixel off. stand_up 1.5 %,
  stretch 2.3 %, lie_down 6.2 % -> 1.5 %.
- **Sleep went through the battle stance.** The core's hub path search (`sp_path_first`) took stand -> ready -> lie
  (battle_enter, faint) to sleep for a form with battle clips (Dambi: 38 `faint` per 3 h), because that path ties with
  sit_down -> lie_down and its clips come first in the table. The ready hub is now used only by a path that starts or
  ends there. This showed that Dambi's lie_down and get_up had never played: their source sheet carried an opaque
  pink-grey shadow around every drawing and the characters at about 40 % size (seams 26-55 %).
- **Walk bridges.** Dambi's walk_start last and walk_stop first drawings, and Damkong's walk_start last drawing, were
  other stride poses than the walk cycle's first drawing (outline IoU 0.49-0.70). They are redrawn (plan: `last: walk`,
  `first: walk`); the old plan left the bridge's far end open. One stop in 66 (seed 4242) left the cycle at its
  last stride drawing because the closing in-between was skipped by the sampling and popped 3.4 %: the core now shows
  the cycle's closing drawing once before the bridge (`close_cycle`). Dambi's run_start / run_stop still end on their
  own poses: those gait changes stay a warning of the playback check, not a failure.
- **Art.** Redrawn by ChatGPT's image tool (Codex), not by Claude: Dambi lie_down (get_up is its reverse), walk_start,
  walk_stop, Damkong walk_start; the sheets came back with a faint pink glow (alpha 1-99) around each drawing, removed
  by the new `tools/aimon_sheet_clean.py` (deletes pixels outside the outline, draws nothing). Packs: dambi 1,889
  distinct images, damkong 1,534.
- **Mistake and lesson.** The four sheets were made with Codex's image tool because this repo's CLAUDE.md still said
  "Codex", while the wiki (`김성휘/Preferences`, 2026-12-03) says images come from chatgpt.com, never Codex (Kim: "always
  generate images using chatgpt web instead of codex": Codex burns the shared ChatGPT Plus usage, astra most). The
  session had read only the hook's digest, not the Preferences page. CLAUDE.md now says ChatGPT web and "read the wiki
  before art work". Redraws from here go through chatgpt.com in Chrome.
- Lessons: a seam failing at 13 % can be a plain offset: measure each end against the hub drawing (offset, IoU, eyes)
  before asking for art; a hub path search over every clip lets a rare pose (battle) hide broken everyday clips; a
  head-step matcher that reads every step the same way is bias, not a size change: check the eye height and the head width
  of the same drawings before scaling anything.

**Nyamo's walk: no blurred paws (2026-12-03).** Kim: "why is nyamo's walking animation broken", then "look at that
blurred foot". The art checks, `species_sim` and the playback check all passed; a 60 Hz capture of her window on the
PC during real walks showed two causes:
- **RIFE smears in the pack.** The walk is 8 drawn keys and 33 RIFE in-betweens. Where a paw swings far between two
  keys (key 7 -> key 0: 19 % of the outline changes; key 3 -> key 4: 22 %) RIFE fades it into a see-through smear
  with no outline: drawings 38-40 had 19-26 % of the paw ink see-through against 4-5 % on the keys, and 39 was held
  50 ms. The in-between filter measured softness over the whole body (`soft_edge`), where the paws are too small to
  count. `paw_blur` (`aimon_anim_check.py`) measures the lowest quarter of the body at the pack's resolution;
  `aimon_dense_motion.py` drops an in-between more than 13 points (`checks.paw_blur_margin`) above the blurrier of
  its two drawings, and `aimon_playback_check.py` fails a packed drawing 13 points above its clip's crisp drawings
  (25th percentile) in the walk and run cycles and reports it elsewhere (bridges included). At 10 points the
  old pack failed on 19 drawings in 9 clips (walk 23, 38-40; run 8; walk_start 4-5; stretch 11-14; happy 24-25;
  grab_start 4; land 2; skill 8-11), but the rebuild then also dropped the faint mid-stride in-betweens (RIFE's raw
  output reads about 1.25x the packed value): the walk got five holds per stride, up to 100 ms.
- **A dropped in-between shows the nearest drawing.** The packer held the drawing before a dropped in-between, so a
  gap that lost all five (key 7 -> key 0) froze on key 7 for 100 ms and the walk ended there: walk -> walk_stop
  popped 2.3 % with a 2.1 % size change. Now each dropped refresh shows the drawing nearest in time (key 7 for
  4 refreshes, key 0 for 2), the stride changes pose mid-gap, and the walk ends on key 0.
- **Nyamo repacked**: walk 37 drawings (was 41; worst paw 13.6 %, was 25.5 %; longest hold 67 ms, as before), run 18
  (19), walk_start 8 (10), land 12 (13); 1,699 distinct images. `species_sim` 3 h: 0 jumps, 0 pops; playback OK
  (worst seam 1.7 %); pack scale, count, head steps and the art check pass. Reported, still in the approved art:
  grab_start 4 (25.2 %, a drawing of the clip) and skill 10 (22.2 %, RIFE next to skill's blurry drawing 3).
- **Dambi and Damkong repacked the same way** (they had just lost `preview`, so the check gates them): Damkong's walk
  had four smeared in-betweens (22 %; now 37 drawings, was 45, longest hold 50 ms), Dambi walk 43 (44, longest hold
  50 ms, was 83), run 21 (22), walk_stop 9 (11), guard 16 (17). Both pass every release check (Dambi's worst seam
  3.4 %, unchanged). Reported: Dambi run_stop 1-3 and attack_heavy 22, Damkong walk_stop 1-2 (22-30 %). The strict
  failure covers the walk and run cycles only: bridges are short and their smears sit in the drawn art.
- **The PC cross-faded the drawings.** `tween_step` eased each new drawing in at the pace of the last two
  intervals, so the drawing after every hold came up as a 50 % double: two whole cats after the 67 ms hold, two
  paws after the 50 ms ones, 6 refreshes per 0.8 s stride. A species pack is already one drawing per refresh; the
  PC now shows it as drawn, like the phone (`smooth` still places a walk by sub-pixels; the old Tailmon sheets
  still ease).
Left (section 7): the walk still holds 50-67 ms at key 3 -> 4 and key 7 -> 0 and shows faint RIFE ghost lines
mid-swing (drawings 3-4, 14-15, 19, 32: 10-14 %); drawn halfway poses from ChatGPT for those two gaps would let
RIFE fill both halves cleanly. The art's smeared paws (grab_start drawing 3, skill drawing 3, stretch drawing 2,
happy drawing 12: 22-30 % in the art itself) need ChatGPT redraws.

### Ten requests: bubble exit, widget menu, size, phone recording, 아이몬, the web page (2026-12-03)

Kim, in one message: "1. implement exit aimon on bubble chat 2. long press of circle widget (aimon is on another
device) equals to right clicking tray 3. add setting of aimon's size with 5 stages 4. remove pc로 보내기 and 모바일로
보내기 from bubble chat 5. equalize width of menus of bubble chat (currently left side is longer) 6. implement screen
recording on mobile just like on pc 7. separate 상점 and pvp tab from 내 aimon 8. in korean environment, translate
Aimon into 아이몬 9. in aimon web, i see 데려오는 중... and stuck on this phrase. fix 10. modernize aimon web ui. it's
too ai slop".
- **Bubble** (`secretary.c`, `PetBubble.java`): 아이몬 종료 (PC: `WM_APP_QUIT`, her farewell first; phone: the pet
  off, as 끄기) and, for parity with the phone, 화면 녹화 / 녹화 중지 on the PC too while the module is on (the window
  in front when the bubble opened is the one a window recording takes). 폰으로 보내기 / PC로 보내기 left the bubble (the
  tray's full menu, the notification and the web page's device menus keep them).
- **"Left side is longer"**: both bubbles had five buttons (PC: 편집, 이동, 폰으로 보내기, 웹, 계정 on one monitor; phone:
  편집, 이동, PC로 보내기, 웹, 계정), so the left column had one more. The widths were already equal (100 + 6 + 100 in a
  206 content box). Now an odd last button spans the row (`action_rect`, the phone's `alone`) and labels are centred.
- **Widget long press** (`aimon_widget.c`, `SummonWidget.java`): held 500 ms without dragging (the phone: the system
  long-press time) opens the tray's three items; the release that follows does nothing. PC: also a right-click; the
  menu runs through `WM_APP_SECRETARY_MENU` like a right-click on her. Phone: a small card beside the orb in the orb's
  colours (이 폰으로 소환, 아이몬 웹 열기, 아이몬 종료), closed by a tap outside or Back.
- **Size** (`[secretary] size`, account `pet.size`, 1-5 = 60/80/100/125/150 %): the PC scales the species cell in
  `draw_sprite` and `resize_pet` redraws it live with the ground point kept (as a form swap does); the phone's
  `TailmonBrain.resize` swaps the same pack in at the new height. `zsync.c` got a seventh key: `pet_value` reads 1-5 for
  it, `pet_parse_list` accepts the six-value base records written before, and a key missing from the base record takes
  the account's value (else a PC updated after the web page set a size would push its default 3 back).
  `secretary_save_flag` now writes the number. Web: 설정 → 아이몬 → 크기 (five steps), with 자유 이동 and 놀이, through the
  new `setPet` (only the keys given; the PCs' own keys stay) and `status.petSettings`.
- **Phone recording** (`ScreenRecorder.java`, `RecordActivity.java`, written by a Sonnet worker, reviewed): the bubble's
  화면 녹화 reads the account's `modules` (now stored from the long poll, `Account.storeModules`). Screen: consent, then
  MediaProjection into H.264; 아이몬만: her drawing on #00FF00 at her screen position, painted by `TailmonService` at
  `record_fps` (no consent unless sound is on); sound: AudioPlaybackCapture into AAC; MP4 into Movies/Aimon through
  MediaStore. Review fixes before shipping: an empty `modules` document read as "module off" (the server default is on);
  the muxer's descriptor opened write-only (`rw` now: the MP4 writer seeks back); a capture that delivers nothing while
  nothing plays would never start the muxer (no audio format) and lose the whole video, and a blocking read could hold
  the stop past the 5 s join, which deletes the file: reads are non-blocking now and a gap over 100 ms is filled with
  silence, so the sound track always runs in step with the picture.
- **아이몬**: every Korean string that said Aimon says 아이몬 (PC menus, balloons, the pair window, the phone's screens,
  notifications and updater, the server's Korean errors, the sign-in page, the web page). Names the system shows follow
  the phone's language (`values/strings.xml` Aimon, `values-ko` 아이몬: launcher, web screen, share target, widget);
  English text (the PC help window, `Aimon.ini` comments, file names, Movies/Aimon) keeps Aimon.
- **데려오는 중…**: `select` succeeded, but its handler only redrew the list and never replaced the message, so the
  status line kept saying 데려오는 중… for good. Messages are now a toast that hides after 3 s (a "…" progress message
  after 15 s at most), and 데려오기 ends with "데려왔어요. 곧 화면에 나타나요." and a status refresh.
- **Web page** (`server/web.html`, `server/community.html`): five tabs (내 아이몬, 상점, PvP, 모듈, 설정; `#p=<tab>`), a
  bottom tab bar under 760 px, neutral surfaces with one teal accent instead of the purple gradient hero, Pretendard and
  Material Symbols icons, a shimmer while loading instead of "불러오는 중" text, devices with 소환 on 내 아이몬 and their
  menus on 설정, the community and the built-in modules together on 모듈, each pet's own picture in the list. Checked
  with a local harness (mocked `google.script.run`) at 375 px and desktop, dark and light, no console errors. One bug
  found that way: the header's `backdrop-filter` made it the containing block of the fixed tab bar, which then sat at the
  top on phones; the header is plain below 760 px.
- Lessons: a progress message needs an end on every path; one with no timeout is a stuck screen waiting to happen. A
  "fixed" element inside a parent with `backdrop-filter` (or `transform`, `filter`) is fixed to that parent. Adding a key
  to a three-way merge needs a rule for base records that predate it. A capture source that may deliver nothing (system
  sound while silent) must not gate a muxer that waits for every track.

### The app is the web page; the notification loses its buttons (2026-12-03)

Kim: "aimon has same size even when i set the size the smallest in the setting in a mobile", then "also combine aimon
app and web", "make the web is the only display when i open the app", "also remove notification (containing pc 로
보내기 and 종료), as widget will replace that".
- **The size**: the PC applied it (`Aimon.ini` `size = 1` a minute after the web change, her window 110 x 110 =
  60 % of 184); the phone still ran the APK from before the size setting (`Updater` looks hourly but downloads at most
  every 6 h), so it had nothing to apply. 업데이트 확인 in the app forces the check.
- **App = web** (`MainActivity`): the 펫 / 계정 / 웹 screens and `WebActivity` are gone; the activity is one WebView
  (`singleTask`, so the launcher, bubble, widget and notification reach the same page) showing the web page signed
  in with a `webCode` code, or its sign-in card when signed out. A small page of the app's own covers the load and a
  failure (다시 시도). The bridge `AimonApp` (`MainActivity.Bridge`, `@JavascriptInterface`, public for WebView's
  reflection): `state()`, `login()`, `setPet(on)`, `summon()`, `editShortcuts()`, `checkUpdate()`, `retry()`. The page
  (`server/web.html`) shows 설정 → 이 폰 from it and hides the web session's 로그아웃 card; its sign-in card's button
  calls `login()` (Google sign-in cannot run inside a WebView); a session the server refuses is renewed with
  `retry()` (twice per tab at most, then the sign-in card).
- **One-way calls**: Apps Script serves the page inside cross-origin frames (`*.googleusercontent.com` in
  `script.google.com`), and `evaluateJavascript` reaches only the top frame, so the app never calls the page: the page
  reads `state()` every second, and a tab to open (`view`) or a line to show (`message`) is handed over once there.
- **Notification**: Android requires one for the pet's foreground service; it now has no actions (PC로 보내기, 폰으로
  소환 and 끄기 went to the widget and the bubble) and lives in a new channel `pet` at IMPORTANCE_MIN (a channel's
  importance cannot be lowered after it exists, so `tailmon` is deleted), silent, `FOREGROUND_SERVICE_DEFERRED`.
- **Tests**: `PairingTest` (live, emulator) checks the bridge instead of native buttons: signed out, the pet switch is
  refused, no pet shows, and `login()` sends the live server's sign-in page to the browser. The page's app mode was
  checked in the local harness with a fake `AimonApp` (설정 → 이 폰, the switch, update, 편집, tab hand-off, messages;
  a browser without the bridge still shows the 계정 card), no console errors.
- **Crash caught by CI** (`483e4de`): `MainActivity` asked `getWindow().getInsetsController()` for dark bar icons
  before `setContentView`, when the decor view does not exist yet: a NullPointerException at every launch.
  `PairingTest` failed on it, so the release step never published that APK. The bar style is now set after
  `setContentView` through the decor view.
- Lessons: an app shell around an Apps Script page can only be called from the page (cross-origin frames); design the
  bridge as page-polled state plus one-shot hand-offs. Lowering a notification's importance needs a new channel id.
  Window insets and bar appearance need the decor view: set them after `setContentView`.

### The PC's update panel: 설정 → 이 PC (2026-12-03)

Kim: "implement auto update and update panel on pc too just like mobile". The PC already updated itself (silent
update, earlier the same day) but nothing showed it: the phone has 설정 → 이 폰 (version, what the updater found,
업데이트 확인), the PC only an English "Update to latest version" in its private menu that downloaded the whole exe
to compare it and opened a message box on failure.
- **State** (`update.c`): every check leaves a state (`checking`, `downloading`, `ready`, `current`, `local` = a local
  build newer than the release, `nocheck`, `failed`, `updated` after a restart, `uiaccess`), its time and a Korean line;
  `update_menu_json` appends them as `app` {ver, build, chk, cmd, st, upd} to the menu document the PC already
  publishes (`tray_menu_json`, compared every 3 s), so the web page sees a change within seconds.
- **업데이트 확인** (the menu item, was "Update to latest version"): the same stamp check as the silent one, now; a newer
  release is downloaded, verified against the stamp's hash and installed at once, a silent update waiting for idle
  installs at once (**새 버전 지금 설치**), a press during a silent check takes that check over. Up to date = no
  download (the old item fetched 16 MB to find that out). Failures are a balloon and the card's line, never a modal box
  (the item can now be run from another device). Error texts are Korean.
- **Hourly**: the silent check runs every hour (3 h before), as the phone looks hourly; it reads an ~80-byte stamp.
- **The page** (`server/web.html`): 설정 → 이 PC for the PC the page was opened from: the server's `code` answers
  `here`, the device whose `webCode` code it was (`webCode` already stored it); the page keeps it in `aimonWebHere`.
  The card: 아이몬 <ver> with the build time, the line and "N분 전 확인", 업데이트 확인 / 지금 설치 (greyed while the PC
  checks, or when its Aimon is off). 내 기기 marks 이 PC / 이 폰 and shows each PC's build time. A PC build from before
  this publishes no `app`; its item 1011 still updates it from the card.
- Checked: `update.c`, `tray.c`, `main.c`, `tailmon_presence.c` compile with `-Wall -Wextra -Werror` (MinGW.org GCC
  6.3); the built page against a local fake API: the card, 업데이트 확인 -> `command ['pc:…', 1011]`, 확인 중… greyed,
  then 최신 버전이에요 · 방금 확인; 내 기기 marks 이 PC and the builds; no console errors.
  `tools/pet_settings_test.mjs` checks `code` -> `here`, the `app` object through `status`, and the 1011 command.

### Size per device, a size-change effect, out of the way while typing (2026-12-03)

Kim: "1. add effect on aimon size change 2. set aimon's size change into the device's setting, rather than whole
3. on mobile, disable aimon with effect on typing, reappear with termination of typing. make this smoothly".
- **Per device**: the size (1-5) left the account's `pet` document, where it had gone the same morning. PC:
  `[secretary] size` only (`zsync.c` back to six keys; a base record written with the seventh number still parses and
  ignores it), a 크기 submenu in the private PC menu (`IDM_SIZE_1`..+4, `set_size` writes the file and reloads), and
  `size: {now, cmd}` in the menu document (`tray_menu_json`). Phone: prefs `size` (`TailmonService.size`, seeded once
  from the account's old `pet.size` so nobody's pet jumps), `setSize` from the bridge (`AimonApp.setSize`, `state().size`).
  Server: `PET_DEFAULTS_` is roam and play; `setPet` refuses `size`. Page: 아이몬 크기 moved from the account-wide
  아이몬 card into 설정 → 이 PC (a `command` with `size.cmd` + n - 1; the choice stays pressed until the PC's menu
  document says so, 15 s at most; greyed while that PC's Aimon is off) and 설정 → 이 폰 (the bridge, at once). Builds
  from before publish no `size` / have no `setSize`: no row.
- **Effect** (`secretary.c` `start_resize`, `resize_fx_*`; `TailmonBrain.resize`): the body grows or shrinks about her
  ground point with ease-out-back (constant 2.2, about 15 % of the change past the target) over 460 ms under a white
  pulse (120 -> 0 over 320 ms). Growing redraws the cell / swaps the pack at the new size first and starts the body at
  the size it showed; shrinking plays inside the old, larger cell and redraws it smaller when the body is there, so the
  body never leaves its window and the effect's last frame is the new cell's first. A change during the effect starts
  from the size on screen. The PC's `compose_effect` takes scales up to 1300 for the overshoot. Animation off or off
  screen: at once.
- **Typing** (`KeyboardWatch.java`, `TailmonBrain.typing`, `TailmonService.typingChanged` / `passThrough`): the
  service gets the keyboard from an invisible overlay column of its own (insets on Android 11+, the frame shrinking on
  every version, measured against its own tallest so it fails toward "not typing"). She shrinks to 55 % and fades
  (150 ms since 2026-12-09), then her window takes no touches and has window alpha 0, and her frames stop; back with a
  bounce (300 ms).
  The bubble closes, the orb fades out and back, the recording painter skips her, and a leave while hidden ends at once.
- Checked: `secretary.c`, `tray.c`, `zsync.c`, `config.c` with `-Wall -Wextra -Werror` (MinGW.org GCC 6.3) and a full
  link; `tools/pet_settings_test.mjs` (27 checks: `size` refused, the PC's `size` object through `status`, the 크기
  command, an item the PC does not offer refused) and the other server tests; the page against stubs in a local
  browser (이 PC row and command 1035, the pending choice, greyed when off, no row without `size`, 이 폰 through the
  bridge). Android has no local compiler: CI builds it and runs `PetTest.sizeChangeAndTypingPlayTheirEffects` and
  `KeyboardTest` (the watch against a real keyboard on the API 34 emulator).
- Lessons: a setting that depends on the screen (size) belongs to the device even under "sync everything"; ask which
  kind a new setting is before putting it in an account document. An overlay that should let touches through needs
  window alpha at most 0.8 as well as `FLAG_NOT_TOUCHABLE` on Android 12+, or the touch is dropped.
- **The first watch saw nothing** (CI run 54 on cb6a7fe): `KeyboardTest` had the keyboard up (the activity's own insets
  said so) but the column never reported it. A `FLAG_NOT_FOCUSABLE` overlay is Z-ordered above the keyboard, and a
  window above the keyboard gets no keyboard insets and no resize. The column now also has `FLAG_ALT_FOCUSABLE_IM`,
  which puts a non-focusable window behind the keyboard (it may become the keyboard's layering target; the focused app
  stays the input target): `KeyboardTest` checks the watch sees it and that the text field keeps the keyboard's input
  (`InputMethodManager.isActive`). The emulator then died and the failure dump waited "for device" until the run was
  cancelled by hand: the dump has `timeout 60` and the job `timeout-minutes: 40`. Lesson: a platform behaviour Claude
  cannot run here (no Android SDK on the PC) gets a real-device test in the same push, and the test is what decides.

### The public release mirror, so this repository can go private (2026-12-03)

- Kim asked to make kiiwoom8/aimon private. Every download is anonymous from this repository's Releases (the PC's
  silent update, the phone's update, the form packs on both, the web page's pet pictures from raw.githubusercontent
  and the install links), and a private repository's release files need a GitHub login, so going private now would
  stop every installed copy from updating, for good.
- The public repository kiiwoom8/aimon-releases (created 2026-12-03) now gets every release: `tools/mirror_release.sh`
  runs at the end of `release.yml` (`latest` or the `v*` tag: Aimon.exe, its stamp, build.bat, the zip, the packs;
  not vim.exe, whose updaters know only this repository) and `android.yml` (`android-latest`: Aimon.apk,
  version.json), and copies the web page's pet pictures (`species/<line>/art/<form>/hubs/sit@4x.png`,
  `reference@4x.png`) into its `main`. It needs the Actions secret `RELEASES_TOKEN` (a fine-grained token for
  aimon-releases only, Contents read and write); without it the step warns and skips, with it a failure fails the run.
- Clients read aimon-releases first and fall back to this repository: `AIMON_RELEASE_BASES` in `common.h` (`update.c`
  reads the stamp from the first host that answers and the exe from the same host; `aimon_packs.c` `release_get`),
  `Updater.BASES` (version.json and Aimon.apk from the same host) and `AimonPacks.BASES` on the phone, `RAWS` in
  `server/web.html` (`petUrls` lists the new pictures first). Every file is checked against its sha256, so a stale
  mirror cannot install the wrong file.
- Live 2026-12-03: Kim created the token (fine-grained, aimon-releases only, Contents read and write, no expiry: an expired token after going private would silently stop every update) and the secret; the re-run of ee67a37 published Aimon.exe (same sha256 as its stamp), the stamp, the zip, the packs, android-latest Aimon.apk and version.json and the pet pictures there, all 200 without a login. The download links (README, docs/ANDROID.md, docs/SPECIES.md, build.bat, the release notes) now point at aimon-releases.
- Going private is safe only once every PC and phone runs a build with the fallback: an older build knows only this
  repository's URLs. Going private also moves Actions to the plan's private-repository minutes.

### The Aimon icon in the tray, start with the device (2026-12-03)

Kim: "change pc and its tray icon as same with mobile icon"; "on both pc and phone, implement as start app".
- **Tray icon** (`tray.c` `create_icon`): the code-drawn rounded square with a white mouse pointer (three colours by
  state) is gone. The tray shows the exe's own icon (`vim.ico`, the ChatGPT picture `assets/icon/aimon-icon.png`
  through `tools/aimon_icons.py`, the same picture as the Android launcher icon) at the small-icon size. The state is
  read from the picture, not drawn over it: mouse mode adds a blue dot (#2D7FF9) with a white ring in the lower right
  corner; pause and the keyboard lock make it grey (luminance, lightened) at 55 % opacity. The bitmap comes from
  `GetIconInfo` + `GetDIBits` (straight alpha, BGRA in memory) and goes back through `CreateIconIndirect` with the
  icon's own mask; any failure falls back to the plain icon.
- **Start with Windows on by default** (`startup_default` in `tray_init`): `Aimon.exe` (only that file name, so test
  builds never register) writes its Run value (`vim mouse`) at start unless the user turned it off: in Aimon
  (`StartupOff = 1` under `HKCU\Software\vim mouse`, written by the toggle) or in Task Manager / Settings → Apps →
  Startup (`Explorer\StartupApproved\Run`, first byte odd = disabled), or another copy's Run value is there.
  (Since 2026-12-13, row 341, it is the sign-in task "Aimon", the Run value only its fallback: never both, a second start shows only "already running".)
  `startup_enabled` now also reads Windows' own switch, so the item is unchecked when Task Manager disabled it, and
  turning it on in Aimon deletes that entry. The item is **Windows 시작 시 자동 실행**; the menu document carries
  `boot: {on, cmd}` (`tray_menu_json`) and the page's 설정 → 이 PC shows it as a switch (`bootRow`, `command` with
  `boot.cmd`, the switch held until the PC's menu says so, 15 s at most).
- **Phone**: prefs `boot` (default on, `TailmonService.bootStart`), `TailmonBoot` skips `BOOT_COMPLETED` when it is
  off (an update's `MY_PACKAGE_REPLACED` still restarts her); `AimonApp.setBoot` and `state().boot`; 설정 → 이 폰 →
  **폰을 켜면 자동 실행**. An app without `setBoot` shows no row.
- Also: the page's icon font lacked `aspect_ratio` (the size row's icon showed as a clipped word); added with
  `power_settings_new`.
- Checked: the PC build with `-Wall -Wextra` (MinGW.org GCC 6.3), no warnings; the page's inline script `node --check`.
  Not checked here: the tray icon's look on a real taskbar (the running copy was not replaced), Java (CI compiles it).

### 키보드 잠금, a module of its own (2026-12-03)

Kim: "separate vim and keyboard lock module". The keyboard lock (`lock_hotkey`, default Ctrl+Alt+L, Lock keyboard in
the menus) no longer belongs to Vim.
- `[modules] lock` (default 1, so nothing changes for current users) is its own switch: a key of the account document
  `modules` (`zsync.c` `MOD_KEYS` 8 with `lock` last; a base record of seven numbers still reads, and the account's
  value wins for the new key: `mod_base` `PET_UNSET` skips the local-change rule), `MODULE_DEFAULTS_` and
  `moduleValue_` in `server/Code.js`, the web page's 모듈 tab (`MODS`, PC-only; on a phone it was hidden until 2026-12-11) and the PC's 모듈
  submenu (`IDM_MOD_LOCK` 1036).
- On: the hotkey locks and unlocks whether Vim is on, paused or off (`handle_hotkeys` checks it before the Vim-off
  return, as the record hotkey). Off: the hotkey reaches the apps, `input_set_locked(TRUE)` is refused (tray, web
  commands), and switching it off while locked unlocks at once (`input_vim_apply`, run on every settings reload).
  Switching Vim off no longer unlocks. The menu's Lock keyboard item, the help window's row and the Alt-withhold rule
  (`alt_hotkey_configured`) follow the module, not Vim. The phone ignores the key.
- Checked: PC build `-Wall -Wextra` clean; `node --check` of `Code.js` and the page; `tools/build_web.py`;
  `tools/pet_settings_test.mjs` (27 checks). Not checked: real keyboard behaviour with Vim off or paused.

- 2026-12-11, Kim: "add keyboard lock module ... it was there but from some point disappeared". Nothing in the source
  removed it: the module, its default and Ctrl+Alt+L are all here, and this PC's Aimon.ini has `lock = 1`. Why Kim does
  not see it is not known (not tried on the running app). One absence found: a phone's 모듈 page hid every PC-only module;
  키보드 잠금 now shows there as PC-only with its switch (`MODS` entry with `pc` and `phone`).
  `mingw32-make lock-test` (`tools/lock_test.c`, 24 checks) drives the key through `handle_key`: either modifier first,
  over a menu, Vim paused or off, after the Windows lock screen, module off. It sends no key; CI does not run it.
  From the source only: an injected key cannot test the shortcut, because `handle_key` returns at `LLKHF_INJECTED`. From
  the log of the book PC: Aimon hung twice on 2026-12-10, was ended by its guard, and its last line is "quitting" at 04:58;
  whether it runs since is not known (the log says nothing on a normal start while `log = 0`).
- Lessons: a switch that is hidden where it does not apply reads as removed; the list keeps the row and says where it
  works. A hook that ignores injected keys is tested by calling its handler or by a real key press, never by SendInput.

### 30 shortcuts, scrolling lists, one modern editor on the web page (2026-12-03)

Kim: "modernize edit shortcut menu"; "increase shortcuts limit. let the list scrollable".
- **30 slots** everywhere (`SECRETARY_SLOTS` 30), still one `slots` document with keys "1".."30"; the PC bubble's 1-9
  keys open the first nine. `Config` grew to about 200 KB, so every copy of it is static or global, never on the
  stack (`app_reload_config`, `build_default_ini`, tests). The Drive-folder copy writes `format = 2`; a copy without it
  keeps this PC's slots 10-30.
- **Old builds cannot wipe 10-30**: new clients write `v: 2`; the server's `put` on `slots` without it keeps the stored
  keys 10-30 (then checks the 8,000-character limit again). The PC checks the size before sending; a server refusal is
  logged once with a Korean balloon, the local slots stay, and it retries only after the slots change (FNV hash).
- **Scrolling**: the PC bubble shows 8 rows (`SECRETARY_BUBBLE_ROWS`) and scrolls with the wheel, a mouse or finger
  drag (WM_POINTER), arrows / Home / End / PgUp / PgDn (input.c passes them to the bubble), eased, clipped, a slim bar;
  the phone bubble puts more than 8 rows into a ScrollView 8 rows high.
- **One editor** (`server/web.html`, 설정 → 바로가기): favicon or letter avatar, name, target, a pointer-event drag
  handle (also Up / Down keys), 1-9 badges, a dialog (이름, 주소, 삭제 with a second press), + 추가, n / 30 and the room
  left in the 8,000 characters; lazy saving (shown at once, sent after 400 ms with 저장 중…; a baseSeq refusal reloads
  and says so, an open dialog keeps its text). Server `webApi` `slots` / `setSlots` (labels <= 79 without `|`,
  targets `claude` or http(s) <= 2,047), `status.slotsSeq`. The PC (`aimon_web_open_at`) and the phone
  (`openApp("settings", "shortcuts")`, the `section` hand-off) open that card from their bubbles' 바로가기 편집.
  `secretary_editor.c` and `ShortcutsEditActivity` are gone (with input.c's pass-through for the PC editor window).
  The first web save numbers the list 1..n, so a gap (slots 1, 3, 5) closes up.
- Checked: PC build `-Wall -Wextra -Werror` clean; `tools/slots_test.c` (33), `tools/shutdown_test.c` (95),
  `tools/shortcuts_test.mjs` (60), `tools/pet_settings_test.mjs` (27); the built page against the real `Code.js` in
  memory in a browser: the card, editing a name, dragging a row (both saved with `v: 2`), no console errors.
  Not checked here: the PC bubble's scrolling on screen, the phone (Java compiles in CI).

### Fast device switching through a relay (2026-12-03)

Kim: "increase switching speed between devices (if it feels like immediate, the best)". Every Apps Script call takes
1.2-1.7 s from Korea (measured; about half is the 302 to googleusercontent), and a summon chained about three (the
target's `summon`, the holder hearing it and calling `release`, the target hearing that): 4-5 s.
- **Relay** (`web/relay.py`, standard library asyncio on 127.0.0.1:8787, systemd unit `aimon-relay`, Caddy `/relay/*`
  on the web page's host, installed by `web/vm_setup.sh` and `tools/deploy_web.sh`): `send` / `wait` (long poll, 25 s)
  / `ping`; per channel the last 32 messages for 60 s; limits 2,000 channels, 20 waiters and 30 sends per 10 s per
  channel, 600 connections, a message <= 512 bytes (memory bound near 33 MB under `MemoryMax=64M`, since anyone may
  name a channel). The channel is a per-account random secret (`relaySecret_`, 64 hex in the account record) that
  `whoami` and the web `status` return as `relay`; the relay knows no accounts and logs no channel.
- **Rules** (Apps Script stays the authority): a device that summons her to itself (PC orb / 이 PC로 소환, phone widget /
  bubble / app) sends the relay `summon` and the server's `summon` in parallel; the holder walks off at once and says
  `gone {to, re}`; the target shows her ahead of the server, whose presence then only confirms; a refused summon sends
  `cancel` and undoes the early show. The web page sends its relay `summon` only after the server said yes (it is not
  the target). Parking also sends `gone {parked}`. Never on two screens: `gone` is believed only from the device last
  known as holder (or when she was known free), for a seq not older than the one applied, once per nonce, within 30 s,
  and not for a summon that already failed (`re`); a holder that hid stays hidden 15 s and shows again only through a
  renew confirming its seq; an early show without the server's confirmation ends after 10 s; a stale long-poll answer
  is ignored while she is shown ahead. No secret, an old build or the relay down: everything works as before.
- PC: `tailmon_presence.c` relay wait and send threads (own kept-alive WinINet connections, registered for shutdown,
  backoff 1-30 s, results to the UI thread, nothing on the keyboard hook). Phone: `Relay.java` + `TailmonService`
  (HttpURLConnection keep-alive, the existing poller's generation and `pollAllowed()`).
- Checked: `tools/relay_test.py` (27 checks); `tools/relay_rules_test.mjs`, 5,000 random runs of two devices and the
  web page against the real `server/Code.js` with random latency, lost and late messages, failed calls, parking and web
  summons, each with and without the relay: never on two screens, the server's owner shows her after a quiet minute,
  a model hand-over of about 0.34 s against 2.6 s through the server alone; presence, battle, community and settings
  tests; PC build `-Werror` clean. Not checked: real devices, the VM install, Java (CI).
- Lesson: the simulation found two races review had missed (a late `gone` after a failed summon, a stale `gone` after
  `cancel`): rules between devices get a randomized simulation against the real server code before they ship.

### Android CI: the keyboard test's field launches again (2026-12-03)

- The `Aimon Android` run after the relay merge failed only in `KeyboardTest.watchSeesTheKeyboardComeAndGo`: "Could
  not launch activity". Its text-field activity was declared in `src/androidTest/AndroidManifest.xml`, which merges
  into the test APK, while the test started it in the app's own process. It is now `TestFieldActivity` in
  `android/app/src/debug/` (its own manifest, not exported), so it ships only in the debug APK the tests run against
  and never in a release; the androidTest manifest is gone.
- Lesson: an activity a test starts in the app under test belongs to the app's `debug` source set, not the androidTest
  manifest.

### A modern bubble, and menus that follow dark mode (2026-12-04)

Kim: "1. modernize chat bubble and it's behavior 2. improve every ui reactions and styles". The bubble was a lavender
card with a hard offset shadow, a flat triangle tail outside the border, purple number badges and one state for
everything (the keyboard focus box, drawn on the first row even after a click); a click fired on the button-up wherever
it landed, and it stayed light on Kim's dark desktop.
- **Look** (`secretary.c` draw_bubble, `PetBubble.java`, same geometry: 96-dpi px on the PC = dp on the phone): the web
  page's colours (`server/web.html` :root and its dark block), light or dark as Windows apps are
  (`AppsUseLightTheme`) or the phone's night mode; a ten-ring soft shadow (phone: `setShadowLayer`); the card and a
  curved tail drawn as one outline, so the 1 px border runs round the tail; rows with the web editor's letter avatar
  (same hue formula, `hsl(hue 42% 44%)`) and a keycap with the number for slots 1-9; a divider; buttons as neutral
  chips, 아이몬 종료 in the warning colour, 바로가기 편집 the accent button while the list is empty, a breathing red dot
  beside 녹화 중지; an empty-state panel; on the PC a footer of keycaps (Tab 이동, Enter 선택, Esc 닫기).
- **Behaviour (PC)**: hover lights the item under the mouse (fading in over 110 ms) and moves the keyboard's starting
  point there; a press shows (the item sinks 1.5 px, accent tint) and fires only when released over the same item; the
  focus ring shows only after a key (`:focus-visible`; Shift twice opens with it on the first item); Enter/Space press
  the highlighted item visibly and fire on key-up (with nothing highlighted, the first press only shows the focus); a
  flick of the list glides on; the list's edges fade where rows go on; the bubble pops out of the tail's tip (scale
  0.86 -> 1 with a small overshoot, 200 ms) and shrinks back into it (130 ms; a shortcut starts after it,
  `BUBBLE_CLOSE_MS`). Fonts are made once per dpi (the bubble redraws while a highlight fades in).
- **Behaviour (phone)**: the same pop and shrink curves; a ripple in the accent colour, the item sinks to 97 % while
  pressed and springs back, a haptic tick on the tap; the scrolling list fades at its edges with a slim thumb.
- **Menus**: the tray, right-click and recorder menus follow Windows' dark or light mode: `main.c` allow_dark_menus
  calls uxtheme's SetPreferredAppMode(AllowDark) and FlushMenuThemes (ordinals 135/136, Windows 10 1903+).
- **Checked**: MinGW.org GCC 6.3 with `-Werror`; `tools/bubble_preview.c` (`mingw32-make bubble-preview`) includes
  `secretary.c` and draws the bubble's states to PNGs (light hover and press, dark focus, a scrolled list of 11, the
  empty list, the opening frame; 96 and 144 dpi): checked by eye. Not seen live: she was on the phone and presence did
  not bring her to the PC during the test, so hover and press on screen, the dark menus and the phone bubble (CI
  builds it; no Android SDK on the PC) were reasoned from source.
- Lesson: a pressable item needs four states drawn apart (rest, hover, pressed, keyboard focus), and a click fires
  only on a release over the item the press started on.
### The bubble grows up (2026-12-04)

Kim: "implement all" for the ideas list after the modern bubble. Work of one batch; geometry and look as in the section
above. Per commit:
- **Data** (`config.c`, `zsync.c`, `server/Code.js`, `server/web.html`): the `slots` document gains `meta` `{"3": [pin, uses]}` (`v: 3`; `slotsKeep_` keeps it for older writers), written with the slots because the web editor renumbers the list; the PC keeps them in the registry (`SlotMeta`, `slotmeta_*`) and merges per slot against the content (use counts only grow, a pin changed here wins). `pet` gains `sound`, `accent`, `tsize` (nine keys; an older base record lacks them, so the account wins on a first sync). The web page applies the accent through CSS custom properties and has a pin toggle per row; `&e=<slot>` opens a slot's dialog. `tools/shortcuts_test.mjs`, `tools/pet_settings_test.mjs` extended.
- **PC bubble** (`secretary.c`): `make_theme`/`build_theme` (dark or light, accent, High Contrast = system colours and outlines), fonts scaled 100/115/130 % (footer hints fixed), `bubble_motion` (animate and Windows' client-area animations) instead of `animate` in the bubble, `icon_for` (Claude's AppsFolder icon through `SHGetFileInfo`; web shortcuts: Google's favicon service as the web editor, PNG in `%APPDATA%\Aimon\icons`, a WinINet thread, `WM_SECRETARY_ICON`), `build_rows` (pinned, then use count, then slot; narrowed by the typed filter, Korean IME composition read through imm32 loaded at run time), the list room fixed per opening (`list_slots`) so a filter, a delete or a pin never resizes the window, the row menu (`row_menu`, 500 ms `HOLD_TIMER`, right-click, menu key) and `delete_slot` / `undo_delete`, `quick_action` (the bubble's own writes keep it open: `bubble_writes` in `secretary_config_changed`), item numbers in picture order (rows, quick settings, buttons, row menu, undo), `bubble_sound` (three generated tones, `PlaySoundW` from memory).
- Lesson: every config reload closed the bubble (`secretary_config_changed` dismisses it), so a quick switch needs the bubble's own writes marked, not a second code path.
- **Card menus** (`secretary.c` `secretary_card_menu` / `card_run`): walks an HMENU (text, `\taccel`, checked, grayed, separators, `&x` mnemonics, submenus) and draws it as a layered card in the bubble's theme (dark or light, accent, High Contrast), hover, press and keyboard focus (Up/Down/Home/End/Enter/Right/Left/Esc, mnemonic keys), a short fade unless Windows' animations are off, a submenu opens as a second card beside the first, an outside click, Esc or another window in front closes all. A modal message loop, so the pet and the hooks go on. `tray_show_menu` and `recorder_hotkey` use it; GDI+ is started for the moment when the pet is off, and `TrackPopupMenu` stays as the fallback. `allow_dark_menus` stays for any native menu left. Not drawn here: the big tray HMENU that `menu_level_json` reads for the web page, it is data only.
- **Drop on her** (`secretary.c` `PetDrop`, `drop_link`, `drop_register`): `OleInitialize` on the UI thread and `RegisterDragDrop` on the pet window; a web address (the browser's `UniformResourceLocatorW`, text, or an internet shortcut `.url` file) dropped on her goes into the first free slot, labelled with the site's name (`page_label`, no title is known), saved through `secretary_save_setting` and `app_config_written` like the Chrome add-page button, so it syncs. The cursor shows the link effect only when a slot is free. Other files are refused with a note: a shortcut is a web address or Claude (`secretary_shortcut_valid`, the `slots` document and the phone), so a file path would not survive the sync.
- Lesson: the task said "link or file", but the shortcut format has no file kind; adding one would break old PCs, the server and the phone at once, so only links are taken and the note says why.
- **Phone bubble** (`PetBubble.java`, `FavIcons.java`, `Account.editSlots`, `ShortcutsActivity.slots`, `TailmonService.bubbleHost`): the rows in the PC's order (pinned, then the most used, from the `slots` document's `meta`, cached as `slotsMeta`), each with the site's favicon (Google's service as the web editor, `files/icons/<host>.png`, fetched on a pool thread, the letter avatar until it is there), the slot's number as its keycap (the PC's digit keys open slots), a pin mark; a search field above eight shortcuts (`TailmonService.typingChanged` ignores the keyboard while `searching()`); long-press a row for 편집 (the web editor at that shortcut: `edit` extra, `&e=`, and `AimonApp.state().edit`) / 고정 / 삭제 and 실행 취소 for eight seconds; the quick settings (자유 이동 and 놀이 chips, five size steps; the size stays this phone's); soft tones (`AudioTrack` from generated PCM, setting `sound`), accent presets and text size 100 / 115 / 130 % from the `pet` document; nothing animates while `ANIMATOR_DURATION_SCALE` is 0. A use, a pin, a deletion and its undo are written to the account (`Account.editSlots`: the cache at once, then `put` with the seq the phone had, on a conflict the other device's list is taken and the change applied again). Not compiled here: the sandbox has no Android SDK, CI builds it.
- Lesson: no Android SDK on this PC, so the phone code is only read through, not built; the first CI build is its compile check.
- **Width follows the text size** (`secretary.c` `CARD_W`, `PetBubble.java` `W`/`CARD_W`/`ITEM_W`): the card is 232 dp x 1, 1.15, 1.3 wide, so the fixed labels (자유 이동, 이 페이지 추가, 바로가기 편집) no longer truncate at 115 / 130 %; shortcut names still ellipsize. Lesson: scaling the fonts without the card cut the button labels.
- **Hints on the bubble** (`secretary.c` `bubble_targets`, called from `secretary_dialog_targets`, which `hint.c` `include_dialogs` already asks for the process's own windows): UI Automation skips Aimon's own process, so the open bubble hands over its boxes (rows inside the list's window, the open row's three menu buttons, the quick settings, the buttons, 실행 취소) as click targets, centre of each box, clipped to the monitor; the click goes through the bubble's normal mouse path. Not done: an IAccessible / UI Automation provider for screen readers on the bubble, and none of this was run against the live hint overlay here (the running Aimon was not touched).

### Away, back and across monitors (2026-12-04)

Kim asked for an ideas list to be implemented ("implement all"); this is the pet-behaviour part.

- **Away and back (PC and phone)**: the core has `tm_core_user_away(away)`. Away: the next behaviour choice is a nap
  (`pick_behaviour` forces `DO_NAP`, `wait_to_roam` shortens its pause to 1.5 s, the nap and the rest do not end by
  themselves, `PET_NAP` ends only on the user's return). Back: the nap wakes at its next breath seam (a rest gets up), and
  `greet_now` plays the menu reaction (species `happy`, the clip a tap on the menu uses) once; a greeting not shown within
  20 s is dropped. The PC (`secretary.c user_away_step`, every 500 ms on the UI thread) calls it for a locked session
  (`input_session_away`), a display that is off (`input_screen_on`) and 5 minutes without input (`GetLastInputInfo`, the
  presence code's `TP_IDLE_CLAIM_MS`); no hook is involved.
- **Across monitors**: `tm_core_set_neighbors(mask)` (the PC updates it every second from the monitor layout:
  `neighbor_screen`, the work area beyond that edge with the most vertical overlap) lets roaming pick `DO_CROSS` (weight 4): a
  walk (kind 5) to the edge facing the neighbour; `arrive` then reports it (`tm_core_take_cross`, only with roaming on) and
  `secretary.c monitor_step` plays the teleport (`tm_core_leave`), sets her down on the other screen at the same fraction of
  its height (`move_to_neighbor`, `tm_core_arrive(0 or 1)`, DPI change handled by `update_monitor`). Screens that touch and
  screens that do not take the same path (the teleport effect). The phone has no neighbours.
- **Checked**: MinGW.org GCC 6.3 `-Werror`; `tools/away_sim.c` (12 seeds: asleep within 2 minutes of going away and still
  asleep after 20, woke and greeted exactly once on return; 6 seeds walked to an edge within 2 hours, none without
  neighbours); `species_sim` and `core_sim` still pass. Not seen live on a second monitor: this PC has one.
- Design note: the core must not guess "away" from the pointer alone (the pointer stays still while someone reads); the host
  says it, and the greeting waits for the nap's breath seam instead of cutting the lying drawing.

### The phone: battery mode, away and back, and the widget (2026-12-04)

- **Battery mode**: `TailmonService.updatePower` (battery, plug and saver broadcasts, read again when the setting changes)
  sets `savingPower` while the setting is on, no charger is plugged in and the phone is on battery saver or under 20 %; the
  Choreographer callback then draws every 30 ms (about 30 fps) instead of every 16 ms. The setting is the phone's own pref
  `saver` (default on), shown in 설정 → 이 폰 (`saverRow` in `web.html`, `Bridge.setBatterySaver`, `state().saver`; the
  Material Symbols subset gained `battery_saver`). A dark screen already stopped the loop; `doFrame` now also stops it.
- **Away and back**: the loop is off while the screen is dark, so the core cannot nap meanwhile: `tm_core_user_back(ms)`
  (JNI `nBack`) is told the dark time on screen-on when she is parked here: under 30 s nothing, then one greeting, from
  2 minutes she is put into deep sleep first (`start_nap` with its lying-down clip already played) and wakes at the next
  breath seam. `away_sim` covers it.
- **Home-screen widget**: `HomeWidget.refresh(state, name, level, into, need, ...)`; layout with name, `ProgressBar`
  (`aimon_exp_bar.xml`, shapes only) and a two-line state label. State from `TailmonService.homeState` (present: 여기 있어요 /
  자고 있어요 from `tm_core_sleeping`; elsewhere: the presence doc's holder, `homeWhere`), refreshed on the one-second beat
  while she is here (the key is compared first, so an unchanged line costs nothing). Level and bar: whoami `aimon.exp`
  (`activePet_` in `server/Code.js` now returns `exp`, `into`, `need`; deploy the server for the bar) plus the exp delta of
  the long poll's presence document, the same level formula as `level_`. `SummonWidget` (the orb) is unchanged.
- **Checked**: not built here (no Android SDK; CI builds it and runs the emulator tests on this push); the JavaScript of
  `web.html` and `Code.js` parse; `away_sim` covers `tm_core_user_back`.
### Operations: backups, health, opt-in reports, export and deletion, a privacy page (2026-12-04)

Kim: "implement all" for the operations ideas. Server `server/Ops.js`, VM `web/aimon-ops.py` + four systemd units,
`aimon_report.c` (PC), `Reports.java` (phone), the web page's 설정 and `web/privacy.html`; the design is in docs/SERVER.md
"Operations".

- **Backups**: a daily signed dump of every account document, the ledger and the records around them from the Apps Script
  authority to the VM's disk (14 daily, 8 weekly), a restore with a dry run (`--apply` saves the live state first) that
  writes one account's own keys only (the server checks every key again), a 5-minute health check of the API, the web
  page and the relay with 3 tries each, and a status file pushed to the server for the admin view. A secret of its own
  (`BACKUP_SECRET`), so the VM cannot grant coins or sign anyone in.
- **Reports**: the account document `reports` (`on`, `asked`), written only by the web page; the PC's crash line from the
  run record and its frame-time buckets, the phone's uncaught exception (class and top frames, never the message) and its
  Choreographer intervals go to `report` only while it is on; 900 characters an item, 4,200 a device, 30 days.
- **Account**: 내 데이터 받기 (one JSON, no credentials) and 계정 삭제 (typed phrase; every key of the account, its
  sessions and device records go, every device's next call is `auth:`, which both clients already handle).
- **Privacy page** beside the web page, contact from the admin config at build time.
- Checked: `tools/ops_test.mjs` (41 checks, server code in memory), `tools/ops_vm_test.py` (the VM program against a fake
  signed server), `server_test.py` live checks, MinGW GCC 6.3 `-Werror`; the phone code was reasoned from source (no Android
  SDK on this PC; CI builds it).
- Lesson: a setting the PC does not know must not live in a document the PC writes whole. `put pet` from `zsync.c` replaces the
  document, so a `reports` key in `pet` would have been erased on the PC's next sync; `reports` is a document of its own
  (found by reading `zsync.c` before writing the server side, not shipped broken).

### Launch packaging: signing, Store, Play, winget, status page (2026-12-04)

Kim approved code signing, Microsoft Store / Google Play / winget listings, a public status page and server alerts. Research and Kim's own steps: `docs/LAUNCH.md`.
- **Findings:** Azure Artifact Signing is open to organizations in Korea but to individuals only in the US and Canada, so Kim needs an IV/OV certificate with cloud signing (SSL.com eSigner, about $129 a year) or the Store's free MSIX signing; since 2026 certificate keys must be in hardware (no PFX) and last at most 460 days; EV no longer skips SmartScreen. Store registration for individuals is free (since 2025-09-10); Play is $25 and a personal account needs a closed test of 12 testers for 14 days; Play requires target API 36 since 2026-08-31 (the app is on 34: blocks Play, not done here).
- **release.yml** is three jobs: `build` (tests, `Aimon.exe`, the Store flavour `Aimon-store.exe`, packs) -> `sign` on Windows, only once a signing or Store variable exists (`AZURE_SIGN_ACCOUNT`, `ESIGNER`, `STORE_IDENTITY_NAME`), so today's releases take no Windows runner and `publish` uses the unsigned exe; sparse checkouts of the ~600 MB tree in `sign` and `publish` (Azure Artifact Signing or SSL.com eSigner, each skipped without its secrets; a signed exe must verify valid and timestamped; the Store MSIX when the `STORE_*` variables exist) -> `publish` (the update stamp `Aimon.exe.sha256` is computed on the signed exe, release, mirror, winget manifest of a `v*` tag). Without secrets the release is the unsigned file as before.
- **Store flavour:** `make EXTRA_CFLAGS=-DAIMON_STORE`: `update.c` never checks or installs (`UST_STORE`, "store" on the web page's 이 PC card with the button greyed); `tools/check_store_build.py` fails a build where the define did not take. MSIX: `packaging/msix/` (`make_msix.ps1`, `AppxManifest.xml.in`, logos resized from the ChatGPT icon).
- **Play flavour:** `play` build type (`BuildConfig.SELF_UPDATE` false: `Updater.check` returns at once, `MainActivity` skips the install-permission flow; `src/play/AndroidManifest.xml` removes `REQUEST_INSTALL_PACKAGES` and `UPDATE_PACKAGES_WITHOUT_USER_ACTION`); `android.yml` builds `bundlePlay` after the release and signs it with the upload key when `PLAY_UPLOAD_*` secrets exist.
- **winget:** `tools/winget_manifest.py` (portable exe, schema 1.6.0) from a tag's signed `Aimon.exe`; artifact `winget-manifest`.
- **Listings:** `packaging/store/` (Korean and English texts, privacy answers matching `docs/SERVER.md`).
- **Status page and alerts:** `web/static/status.html` (browser-side probes of the web host, relay, API and `/status.json`), `server-monitor/` (own Apps Script project: probes every 5 minutes, mails the admin on a state change only, rate-limited; `tools/monitor_test.mjs`). `web/aimon-ops.py` (the VM's backup and health runs) also writes that public summary to `/var/lib/aimon-public/status.json` (times and up/down only), which the Caddyfile serves for `/status.json`; the private `/var/lib/aimon` stays 700 (`tools/ops_vm_test.py` checks the summary).
- Not tried: the MSIX under the Store, the Play bundle build (no Android SDK on the PC), the signing steps (no certificate yet). Open: target API 36 and `StartupTask` in the Store build (account deletion and the privacy page came with the operations commits; the store answers link them) (`docs/LAUNCH.md` 7).
- Lesson: a CI step that needs a secret must be skipped by a condition on the secret (job-level `env`, step `if`), never fail; and anything that signs must verify what it signed.

### PvP degeneration, food and battle anti-cheat (2026-12-04)

Kim: "when it comes to pvp, when aimon performs huge evolution during battle for power up, it consumes aimon's power so it
returns to baby just like digimon. after degeneration, after enough eating and rest return to the default form." No match
function existed yet (only `pvpCoins_` waiting for one), so the batch built the server's `battle` call first.
- **Server** (`server/Pvp.js`, `Species.js`, `Battle.js`, `Code.js`; docs/SERVER.md "Battles, degeneration and food",
  docs/SPECIES.md 4.3): `battle(id, req, claims)` takes only a pet and a request id, builds the fighter from the server's
  own documents, draws the seed, fights a sparring partner and writes the outcome; `Battle.js` counts battle evolutions
  (`result.evolved`) and builds a degenerated fighter as the baby (`partner(..., degenerated)`, numbers in `DEGEN`). A pet
  that evolved is `deg` on the owned Aimon and shows the line's baby until 3 meals and 4 hours without a battle (read
  lazily, no timer). `food` (밥, 3 coins) is stock in the inventory and `feed` eats one (exp, affection with a floor).
  `Species.js` is generated from the species files because Apps Script cannot read the repository.
- **Anti-cheat**: a result, seed, level, points or form from a client is refused; `rateLimit_` per account and device for
  battles, meals, coin conversions and purchases, plus a durable gap and day count for battles; `commit_` refuses ledger
  entries that do not continue the stored ones, `ledgerCheck_` runs before coins move. `tools/pvp_test.mjs` (171+ checks)
  covers each; the six other offline server tests load the new files too, and `aimon_name_test.mjs` now gives its coins a
  ledger entry (the check found its direct wallet edit, as it should).
- Lesson: a rule that holds on the server needs the server to own every input. The first draft of "rate limits" counted
  refused calls against the window and a refused battle (too soon) used up a slot; the durable gap is now checked before
  the window, so a refusal costs nothing.

### Dambi's Korean names, and the server deploy's secret line (2026-12-04)

- `assets/species/dambi/species.json` held her four Korean names double-encoded (UTF-8 read as Windows-1252 and saved
  again: "담비" stored as "ë‹´ë¹„"); the PvP work's generated `server/Species.js` copied them. Decoded back; `git grep` finds
  no other text like it.
- `tools/deploy_server.sh`: the `tr -d` sets for the backup secret and the admin contact had a literal line break in them
  and failed with "expected 64 hex digits" before any upload; now the escapes `' \r\n'`.
- `tools/pvp_test.mjs` and `tools/ops_test.mjs` load every server file (each branch's test lacked the other's file once both were on `master`); CI's server tests now run them and `tools/ops_vm_test.py`, and `deploy_server.sh` runs `pvp_test`.
- Lesson: a file written by a tool on Windows is checked for mojibake (`git grep -n "ë‹\|ì•"`) before it is committed;
  Korean text that reads as Latin letters with accents is the sign.

### Undo, tour, focus sessions and achievements (2026-12-04)

Kim 2026-12-04 ("implement all"): undo on the web page, a first-run tour, focus sessions with a streak, achievements.
- **Server (`server/Engage.js`):** `focusStart` / `focusStop` / `focusDone` (the server checks its own start for account + device,
  3 s slack, 0.4 exp a minute, 60 exp a Korean day, the streak by Korean days), 18 achievements computed from its own data
  (`achv` document, small coins through the ledger, `achvPending` / `achvSeen` for the device card), `tour` document (`web`, `hint`).
  Clients never send amounts; `rateLimit_` kinds `focus` and `tour`. `pet` gains `focus` (15 / 25 / 50, kept when a PC puts without it).
- **Web page:** 6 s 되돌리기 toast (aria-live, Ctrl+Z) for shortcut add / edit / delete / pin / move, module and pet switches, a
  checked device menu item; tour (5 steps, skippable, replay in 설정); 집중 card, streak, today's minutes, achievements list.
- **PC and phone:** 집중 bubble item, header timer, tray tip (PC), hint card on the first summon, achievement note cards; she settles
  through `tm_core_set_focus` (shared core: rest and sit weighted up, walking and exploring nearly off).
- **Checked:** server tests (`engage_test.mjs` 119 and the others), web page in a browser against the real server code, PC build
  `-Werror`, `bubble-preview` (header timer), `core_sim`. Not checked: the phone (Java, CI only), a deployed server, real days
  of streaks, settling near a window (she settles in place).
- Lesson: a reward is the server's decision from its own record of the start; the client only asks and shows.

### 일정 알림 and 날씨 기분 modules (2026-12-04)

Kim 2026-12-04 approved two modules, off by default, switched on from the web page's 모듈 tab.
- **Why a VM program:** Apps Script has no `UrlFetchApp` on purpose (a new scope locks every user out until the owner
  authorises it), so `web/agenda.py` (port 8788, Caddy `/agenda/*`, bearer = the relay channel) does Google Calendar
  (authorization-code flow, `calendar.readonly` only, asked when the module is switched on) and Open-Meteo (geocoding + current
  weather, cached an hour per city).
- **Documents:** `modules` gains `calendar`, `calendar_lead`, `weather`, `weather_line`, `weather_city`; `modulesKeep_` in
  `server/Code.js` stops an old client wiping them and a device setting the city; the PC's `zsync.c` base lists of 7, 8 and 12
  numbers keep older registries merging; the city is mirrored one way.
- **PC:** `tailmon_presence.c` agenda worker (WinINet, the holder only), `secretary.c` note card (own layered window in the bubble's
  GDI+ style) and the header's weather line, tray items; **phone:** `PetBubble.showNote`, `TailmonService` agenda block, `Relay.agenda`,
  `TailmonBrain.weather`. Weather mood is one function in the shared core (`tm_core_set_weather`): reweights existing routines and
  pauses; `species_sim --weather` shows rain groom +17 %, walk -35 %.
- **Checked:** `agenda_test.py` (37), `pet_settings_test.mjs` (41), PC build `-Werror`, `species_sim` rain and clear, `core_sim`,
  `shutdown_test`, `slots_test`, `bubble-preview` builds. Not checked: real Google consent (needs Kim's OAuth client), the VM
  install, the phone (Java: CI only), the card on screen.
- **Token hygiene:** 계정 삭제 on the web page calls `/agenda/disconnect` first (revokes at Google); `agenda.py` drops and revokes tokens unused for 30 days (hourly); `deploy_web.sh` installs `~/.config/aimon/google-oauth.json` on the VM like `backup-secret`.
- **Kim's steps:** make the OAuth client and save `~/.config/aimon/google-oauth.json` on the PC (docs/SERVER.md "Modules"); Google's OAuth verification of `calendar.readonly` before a
  public launch (docs/SERVER.md "Modules").
- Lesson: a module that needs an outside service goes on the VM, never into Apps Script's scopes; the default is off and the
  scope is asked only at the switch.

### Friends, visits, gifts and community ideas (2026-12-04)

Kim 2026-12-04: "implement all" (the social ideas). Docs/SERVER.md "Friends, visits, gifts and ideas".
- **Server:** `server/Social.js` (one scope with the other server files; every offline test now loads it). Documents `social` and
  `inbox` are server-only (`SERVER_DOCS_`; `get` and `wait` never hand out `social`); a friend is named by an opaque per-viewer `fid`;
  nicknames refuse `@`; invites are one-time codes of 48 hours (no search by address); a block looks like a dead code; visits (active pet,
  10 minutes, 3 a day, a card with her name, form and level and her still picture), gifts (food only, 3 a day, within the 20 cap, both
  inventories through `commit_`, a request id makes a retry the same gift, no coin ever moves), ideas (3 a week, review, reports hide at
  3 accounts). `deleteAccount` and the last device's `forget` call `socialPurge_`; `exportData` lists `ideas` and a `social` summary (nicknames and counts; the raw `social` and `inbox` documents name other accounts and are left out).
- **VM:** `web/social.py` (port 8789, Caddy `/social/*`, `aimon-social.service`) takes the pictures: HMAC tickets from the server,
  PNG and JPEG recognised from bytes and rebuilt without metadata (EXIF and GPS gone), 1 MB, 4096 px, 3 per idea, 150 MB, a signed
  sync deletes the pictures of removed ideas. Installed by `web/vm_setup.sh` and `tools/deploy_web.sh`.
- **PC and phone:** the card beside her shows a friend's visit (the still picture from the public mirror in a box, "<닉네임>의 <이름>", "놀러 왔어요", "Lv. N · M분 더 있어요", a 손 흔들기 button) and notes from friends (`secretary.c` card kinds and `petpic_*` cache, `tailmon_presence.c` `social_worker` / `social_ui`, `PetBubble.showCard`, `TailmonService.social()`, `Social.java`); `tools/bubble_preview.c` has shots of them.
- **Checked:** `social_test.mjs` (141), `social_vm_test.py`, the other nine offline server tests with `Social.js` loaded.
- Lesson: anything an account gives another account goes through one server function that names the other side by a per-viewer
  hash, never by account id or address, and a number a client could send is never read.

### English and Japanese (2026-12-04)

Kim 2026-12-04: "implement all" (languages). Korean stays the default and the source; docs/I18N.md has the glossary, the review notes and
what is not translated.
- **One account setting:** the pet setting `lang` (`ko`/`en`/`ja`, `''` = follow each device's language), synced like `accent`; chosen in the
  web page's 설정 → 언어. The server keeps it when an old PC writes the setting without it.
- **Server:** `server/I18n.js` (rows `[id, ko, en, ja]`, `T_`, `trErr_`); errors keep their `kind:` prefix and Korean stays byte-identical;
  friend notes are rebuilt in the reader's language when read; the delete-account phrase is accepted in all three. `web/agenda.py`
  and the sign-in page (`server-login/Code.js`, `hl`) follow a language hint. `species.json` and the 18 moves carry `ja`. A form, line or shop item with no row
  yet keeps its Korean name (`Tor_`), never its id; `i18n_test.mjs` checks every one in `LINES_` and `CATALOG_` has its rows (lead's review).
- **Web page:** one table per language (`server/i18n.html`) keyed by the Korean text; a DOM walker translates fixed texts, `t()` the ones
  with a part that changes, `Intl` the dates and numbers, `<html lang>` follows. Privacy policy in three files.
- **Checked:** `tools/i18n_test.mjs` (new, in CI), all ten offline node tests, the four VM python tests; the web page in a browser at 360 and
  1280 px in English and Japanese on a local mock (every tab: no Korean left, no horizontal overflow; a battle, the shop and friends ran).
  Not checked: the Apps Script and VM deploys, the real sign-in page, the live PC UI on a screen, the phone (no Android SDK here).
- **PC:** `aimon_text.c` (one table `[id][ko, en, ja]`, `TX` / `TX8`), `[secretary] lang` and pet key `lang` (`zsync.c`, text on the wire),
  the `l` hint in every server and agenda call; the bubble, tray, cards, balloons, update, recording, account dialog and widget use it.
  `text96_fit` shrinks a label that does not fit (down to 66 %) before it trims; the header title and the footer keys adapt.
  Checked: `-Werror` build, `bubble-preview` at ko / en / ja, light and dark, text sizes 0 and 2, 100 and 150 % (PNGs viewed), `i18n_test.mjs` (231 rows, printf parts, no Hangul left in the sources). Not checked: the live tray and dialogs on a screen.
  `shutdown-test` and `slots-test` did not link on master (`config.c` calls `zsync_config_changed`): a stub in each test tool, as for `app_log`; both build and pass (95 and 33 checks).
- **Phone:** `res/values` English (the fallback) with `values-ko` and `values-ja` (names, share, widget); every other text a row of `Tx.java` (`Tx.t`), the language from the account's cached `lang` (`Tx.init`, also on `storePet` / `applyPet`, which rebuild the notification and widget), the hint `l` in `AimonApi` and `Relay.agenda`; `PetBubble.fit` shrinks labels. 148 rows. Checked: `i18n_test.mjs` (rows, format parts, no Hangul in the Java sources, the resource files); nothing compiled or run: no Android SDK here, CI builds it.
- Lesson: a Korean text a client matches on is a protocol; matching moved to the `kind` prefix. A page that translates by walking the DOM
  needs a layout that survives a text twice as long (`white-space: nowrap` on the brand and tabs, `minmax(0,1fr)` grids, wrapping rows).
- **The release broke once:** `tools/check_store_build.py` told the Store flavour by its update line, and that line moved into
  `aimon_text.c`, which both flavours compile, so the check failed the normal build (run 47180754017; nothing was published). Now `update.c`
  has a marker of its own under `#ifdef AIMON_STORE` (`g_store_marker`) and the check looks for it; both flavours built with `-Werror` and
  checked locally, also the other way round.
- Lesson: a check that recognises a build by a user-facing text breaks when that text moves; mark a build flavour with a string that
  exists only for the check. A branch that changes C sources gets both flavours built before it lands, not only the normal one.

### Dambi's neck straightened (2026-12-04)

Kim: "dambi's neck is always twisted, not straight to the front. it's uncomfortable to see. fix all". The approved stand
(Kim's own pose, 2026-12-02) had the body in three-quarter view facing the viewer's left and the head turned to the
viewer's right, chin up and rolled 15-20 degrees (ChatGPT's judgement; no Gemini key on this PC); sit, lie and hang
copied it, and every clip sheet was drawn from those four. Ready already had its head in line with the battle crouch.
Damkong's head turns the body's way, so Damkong is unchanged.
- **Art** (chatgpt.com, Kim's Plus account; Sonnet workers drove the tabs): the stand is an edit of the old one that
  only turns the head (`source/chatgpt-stand.png`); sit, lie and hang are edits of the old hub renders (the lie is
  compact, horns resting back: its forward horn loop left the canvas once fitted). Then every sheet that shows those
  poses, each a new chat with its ruler sheet, the plan's hubs and the old sheet as the motion reference: all plan clips
  except attack_light, attack_heavy, skill, guard, hit_light and hit_heavy (their drawings are the ready pose's),
  plus blink, and the derived clips again. Checked by head close-ups of every clip: happy and look_around came back
  with the face turned to the viewer's right and were drawn again; look_around plays cells 1-3, 2, 7-10 (the look up
  turned right twice). victory's middle drawings celebrate toward the viewer, between the battle stance and the stand.
- **Walk**: the head edit drew the 8-drawing cycle as near-identical pairs, so drawing 8 -> 1 was twice the median
  step; its RIFE in-between smeared the hooves (32 % of the paw ink see-through in the pack, crisp drawings 10.5 %).
  The released walk's legs moved the same way (legs-only seam 1.82 against 1.89 now); its twisted head jittered from
  drawing to drawing and hid it. Now 9 drawings in a 3x3 sheet, the ninth drawn by ChatGPT between 8 and 1 (loop seam
  1.17, no RIFE in the art). Two edits that kept the old legs drew pairs again; a 5x2 redraw with both in-betweens
  drew the head 25 % small.
- **Rule**: the brief's identity block and hub poses and the plan's template say the head faces the body's way, the neck
  straight and in line with the body, the head level, the eyes looking where the body faces.
- **Sizes**: lie and ready keep their drawn size (`head_ruler.pin`): the lie_down and battle_enter sheets drew those
  ends 10-15 % larger in the head than the stand, which the chained fit had copied. The lie is fitted by the old lie's
  lower body (`aimon_fit_reference.py --like`), ready is the approved drawing.
- **Tools**:
  - `aimon_key_white.py --holes` also keys the white areas the outline closes (the horn loops).
  - `aimon_assemble_clip.py --refine --seam` (plan `refine_seam`) puts an in-between from a cycle's last drawing back
    to its first (run).
  - `aimon_assemble_clip.py --hub-ends` (plan `hub_ends`) starts and ends a clip on the drawings of the hubs
    `clips.json` names for it (a cycle's first drawing, turn's last mirrored), with the drawn copies eased onto their
    outlines and front hooves and RIFE between. The redrawn sheets' end cells were too far from the hubs for `place`
    to swap them (horn loops 5-9 % lower; 6-8 % off in shape), a pop at every clip change: the first replay failed
    with 22 pops, worst 5.7 % of body height. Used on happy, stretch, victory, groom, look_around, turn, sit_down
    (and stand_up), yawn, lie_down (and get_up) and the four walk and run bridges; walk_start and run_start without
    refine (`no_refine`) to stay inside their drawing counts.
  - `aimon_head_scale.py`: lie is always sized through its clips (the new lie's hooves matched the iris colour and
    blew it up 25 %); a planted clip that starts and ends on one hub takes one sideways shift (easing slid guard's
    planted feet 2 px, more on every run).
- **Checked**: `aimon_anim_check.py` PASSED (no FAIL or ERROR; every seam on its hub); pack `dambi-z.vtm` 1,998 distinct images in 2,011 frames, 39 clips match the art, `aimon_pack_scale.py` PASSED; 3 h replay (`species_sim`) and `aimon_playback_check.py` OK: 51 kinds of clip change, worst jump 1.4 % of body height (5.7 % and 22 failing pops before the hub ends), 616,841 clock-played drawings, 0 off the grid; warnings only for paws in run_stop drawing 3, attack_heavy 23 and victory 20-21 (bridges, not the walk or run); `aimon_head_steady.py check` OK (32 clips, worst head step 2.2 % in lie_down, limit 3.5 %). Not checked: the pet on a real screen
- Lesson: approve a stand only when the muzzle, chest and eyes point the same way, with the neck straight and the head
  level: every hub and clip is drawn from it, so a twist there is a redraw of the whole form. Look at every returned
  sheet's faces before cutting it: the template's head rule did not stop two of 26 sheets turning the face. And a
  metric that passed can rest on a flaw: the old walk's loop seam passed only because its twisted head moved.

### 아주 크게 on the phone did nothing (2026-12-04)

Kim: "on mobile, when i choose the biggest size of aimon, nothing happens. we need a fix for this. if exceeds the limit, need
feedback and at least the option should not be there. do it smart".
- **Cause:** the shared core refuses a frame side over `MAX_FRAME_SIDE` (640 px). The phone's window is 170 dp x the step's
  percent: 670 px at 150 % on a 2.625x screen (1080p), 765 px at 3x. `nSwap` failed, `TailmonBrain.resize` gave up silently,
  and the stored 5 made the next start's `nCreate` fail too, so she came back as the still picture. The PC clamps its cell to
  512 px (`MAX_ATLAS_SIZE`) and never hit it.
- **Fix:** `MAX_FRAME_SIDE` 1024 (`TailmonBrain.MAX_SIDE` mirrors it; the PC's own clamp is unchanged). `TailmonBrain.window`
  never asks the core for more. `TailmonService.sizeMax` = the largest step whose window fits 1024 px and 80 % of the
  screen's short side for the form showing (measured at start, on a form change and on a configuration change, e.g. a
  foldable's other screen); the bubble's 크기 row and the page's 설정 → 이 폰 (`state().sizeMax`) offer only those steps
  ("이 화면에 맞는 크기만 보여요" when some are hidden); a stored larger step shows at `sizeMax` and stays stored; `setSize`
  of a larger step is refused with a toast naming the largest ("이 화면에는 너무 커요. 크기 N까지 고를 수 있어요."), and the
  page then says so instead of "update the app".
- Checked: `tailmon_core.c` with `-Wall -Wextra -Werror` (GCC 6.3), `tools/i18n_test.mjs`. Not checked here: the Java (no
  Android compiler on this PC; CI builds it), a real phone.
- Lesson: a limit deep in shared code must reach the UI that offers the choice; a refused change must say so, never
  silently keep the old state while storing the new one.

### 집중 removed, 아이몬 메뉴, cards close by themselves (2026-12-04)

Three requests of Kim's in one go. "remove 집중 from aimon entirely. i don't know the usefulness of this"; "remove 아이몬 계정
from bubble chat. it's duplicate to 아이몬 웹. also, change the name from 아이몬 웹 to 아이몬 메뉴"; "when achievement alert or
other alert appears, it never closes until i click 닫기. set time limit so after that close automatically".
- **집중 gone** (the day-old focus sessions): the bubble item, header and tray timer, `focus_mood`, `focus_min`, the pet key
  `focus` (`zsync.c` has 10 pet keys again), `tm_core_set_focus` and its weights with the JNI call, `PetBubble` kind and header timer,
  the `TailmonService` section, the server's `focusStart` / `focusStop` / `focusDone` in both APIs, the `focus` document, the pet
  setting, `rateLimit_` kind `focus`, `status.engage.focus`, the four focus achievements (14 left), the web page's 집중 card and 설정
  row, every string in the three languages; the hint and achievement cards stay. Old traces stay harmless: a PC from before still
  `put`s `pet` with `focus` (`petKeep_` drops it, the put succeeds), an old `vim.ini` line `focus_min` is ignored without a warning,
  an old registry base record of the pet keys (the focus minutes sat before `lang`) is read by value (a number above 3 where the
  language goes is the focus minutes), a stored achievement id that no longer exists is skipped in `achvDoc_` / pending / list,
  and old clients calling `focusStart` get the normal `not_found: no function` answer.
- **Bubble:** 아이몬 계정 left it on both platforms (the tray's account window stays); the odd last button still spans the row.
  Every user-visible 아이몬 웹 is 아이몬 메뉴 now (English "Aimon menu", Japanese "アイモンメニュー", particles fixed): bubble,
  tray, widget, pair window, balloons, phone strings, web page, agenda pages, status page, store listing, ini comments.
  Code comments may still say "web page".
- **Cards close by themselves:** a note (achievement, hint, friend's note) after 8 s, a card with a button (visit, schedule) after
  20 s; named constants `SECRETARY_NOTE_MS` / `SECRETARY_NOTE_ACTION_MS` (`common.h`) and `PetBubble.NOTE_MS` /
  `NOTE_ACTION_MS`. The PC counts only while she and the card are on screen and stops while the pointer is over the card; the phone
  starts again on a touch. A thin accent line along the bottom edge shrinks. The end is `secretary_note_hide()` / `hideNote()`, what
  a click does, so the owners (`social_ui`, the agenda card, the engage queue) see the card gone: visit not shown again, `socialAck`,
  the next card. The phone's old 14 s engage-only timer (`engNoteAt`) went. The page's 친구 tab presses a note's 닫기 after 8 s
  on screen (not while hovered, focused or the tab is hidden).
- **Checked:** every `tools/*_test.mjs` (engage 83 checks now covers the removed calls, an old `pet` put with `focus` and a stored
  removed achievement; i18n 3,215); PC objects with `-Werror` (MinGW.org 6.3); `mingw32-make bubble-preview` (the odd five-button
  list and the cards with the line looked at); the Android Java was read twice, not built (no compiler here; CI builds it).
- Lesson: when a synced setting is removed, the documents and records written before it are still read by every older
  build: drop the key where it is written (the server's put), read old records by what they hold, and skip stored ids that no
  longer exist wherever a list is read. A bulk rename of a label must leave quoted requests alone (Kim's
  words say 아이몬 웹) and so the comments and scripts that say "web page". A card that waits for 닫기 forever is a bug in the card:
  its owners already watch "is it still shown", so closing by time needs no new message.

### Parcels: Nyamo carries a file to another device (2026-12-04)

Kim: "aimon is synced with any device. using this feature, i want to impelement file transfer module (for ex load up an image
to nyamo then send to wanted device, then nyamo delivers that to the device with bag on her which means need new animations)".
- **Server** (`server/Parcel.js`, docs/SERVER.md "Parcels"): `parcelSend`, `parcelReady`, `parcelCancel`, `parcelInbox`,
  `parcelGet`, `parcelGot`; the `parcels` document (server only); rate limit `parcel`; 50 MB a file, 40 files and 1 GB a Korea
  day, a day to take it. `parcelReady` with `carry` hands her to the receiving device (`handTo_` reason `parcel`, the presence
  document names the parcel) when it runs; otherwise the file waits for it.
- **VM** (`web/parcel.py`, `aimon-parcel.service`, Caddy `/parcel/*`): the bytes, under signed tickets from the server, kept
  until taken or a day; served only as downloads. Deployed by `tools/deploy_web.sh`.
- **Core**: `tm_core_parcel` phase 1 (she stops, puts the bag on and holds it; the leave teleports her out with it) and phase 2
  on arrival (she takes it off). A form without `bag_on` / `bag_off` clips plays happy (an egg egg_wobble): no form has the
  clips yet, so Nyamo is happy for now. `tools/species_sim.c` checks both phases.
- **PC** (`aimon_parcel.c`): drop files on her or the bubble's 파일 보내기 (a picker, up to 10 files); one other device takes
  them at once, several are a menu beside her. Received files go to Downloads\Aimon (never overwriting, marked as downloaded,
  never opened), a card says so with 폴더에서 보기, or a tray balloon when she is elsewhere.
- **Phone** (`Parcels.java`, `ParcelActivity.java`, `TailmonService`): the share sheet (아이몬으로 보내기; a share always asks
  for the device, since any app may start the activity) and the bubble's 파일 보내기; received files go to Download/Aimon with
  a card (열기) or a notification; an installer is only saved.
- Privacy pages (three languages): sent files and how long they stay.
- Checked: `tools/parcel_test.mjs` (58) and `tools/parcel_vm_test.py` (both in release.yml), every server test, i18n 3,388,
  every PC source with `-Werror` (MinGW.org GCC 6.3) and the link, `species_sim` PASSED, the bubble preview (the new item and
  the file card). Not checked: mingw-w64 (CI builds it), the Java (CI builds it), a real transfer between two devices.
- Art: a design of Nyamo with a brown satchel and a gold star clasp was drawn in ChatGPT for Kim to approve (the identity
  block allows no props, so the bag is Kim's call); the `bag_on` / `bag_off` clips follow from it through the ruler sheets.
- Lesson: bulk bytes never go through Apps Script (6 MB requests, 30 executions): the server signs short tickets and the VM
  holds the bytes. An exported share target must not act without a tap: any app can start it.
- First push failed CI twice: `species_sim` with the egg pack (the egg rested on its lie hub, which has no way to stand, so the
  core skipped the bag clip and the idle loop ran on: a skipped delivery clip now counts as played and the picture holds while
  the bag is on), and `Intent.setClipData` chained in ParcelActivity (it returns void). Lesson: run `species_sim` on every
  pack in packs.list as release.yml does (no argument is Nyamo alone), and check the return type of every chained Android
  call when no compiler is at hand.

### Names on a phone's 내 아이몬; one Aimon after a sleep; Nyamo's bag clips (2026-12-04)

Kim: "on mobile, aimon's names are not displayed properly" (a phone showed "N..." and "D." with Lv. and 5 on two lines),
"when file transfer, add animation of wearing bag, taking down bag", and "my pc was asleep. i was using my phone with aimon
summoned. when i opened my laptop, aimon was asleep on pc while she was still on my phone. of course right after some sec
disappeared on pc but it's not immersive. if possible, strictly take only 1 aimon on one device".
- **Web page** (`server/web.html`, 내 아이몬): a pet's row lets its buttons (밥 주기, 이름 짓기, 데려오기) wrap to a line of
  their own, right-aligned, when they would leave the name and level less than 150 px; a wide card keeps one line. Checked
  with the page's CSS and the row's markup at 360 px (the names whole) and 900 px (unchanged).
- **One Aimon after a sleep** (`tailmon_presence.c` `parked_unheard` / `hide_parked`, `input.c` `TP_EV_SUSPEND`,
  `TailmonService`): a parked device kept her drawn in the dark (2026-12-03) and learned only from its long poll that
  another device took her; a sleeping PC hears nothing, so the opened laptop showed her asleep until the wake claim's
  refusal sent her out. She now stays drawn in the dark only while the device hears the account: a PC going to sleep
  (`PBT_APMSUSPEND`) parks and hides her at once, and a parked device whose long poll has not answered for 35 s
  (`TP_FRESH_MS` / `FRESH_MS`: Modern Standby freezing the PC, Doze, no network) hides her in the dark (the PC's 3 s
  timer, the phone's 1 s count) or on the first event of the wake, before the claim. The claim's answer brings her back
  with the teleport when nobody took her. Display off and lock with the network up keep her drawn as before.
  Checked: `tailmon_presence.c` and `input.c` with `-Werror` (MinGW.org GCC 6.3); the Java read, not built (CI builds it).
  Not checked: a real sleep and wake with the phone holding her.
- Lesson: a device may keep showing her on a dark screen only while it can still be told she left; tie every
  "stays drawn" to the channel that would remove her (the long poll's last answer), not to the screen state.
- **Bag clips** (docs/ANIMATION.md 5.5): clips.json gains the optional category `parcel` with `bag_on` (stand -> `bag`)
  and `bag_off` (`bag` -> stand) and the hub pose `bag`; the schema and `aimon_fit_reference.py --hub` accept it;
  `aimon_pack_species.py` packs `bag` as `stand` (`CORE_HUB`; the core's graph has six hubs and an older core skips a
  clip with an unknown hub). Nyamo has both clips, so a delivery shows her putting the satchel on before she leaves and
  taking it off when she arrives instead of a hop. Her `bag` hub is a ChatGPT edit of her stand that adds the approved
  satchel (`source/bag-design.png`) and nothing else. `bag_on` is one 5x2 ChatGPT sheet on the ruler canvas, played as
  drawings 1-6, 9 and 10 at 120 ms (960 ms; ChatGPT drew motion lines into 7 and 8). `bag_off` is `bag_on` played
  backwards (`aimon_assemble_clip.py --reverse ... --ms same`, new: the source's own durations reversed). Every sheet
  went to ChatGPT for review before it was built: the first bag_on sheet turned her head back over her shoulder and
  moved the satchel in jumps, and both drawn bag_off sheets failed (the first turned her head back too; the second set
  the satchel down in front of her paws and then dropped it from sight). The prompts now keep her head facing left
  throughout. Played backwards, the satchel leaves by the path it came, behind her front legs.
- **A prop is not an eye** (`aimon_head_scale.py` `eye_regions`, used by `aimon_head_steady.py`; species.json
  `head_ruler.prop`): the satchel's brown lies inside Nyamo's amber iris band, so the head ruler measured the satchel as
  her larger eye (171 px where hers is 150). A colour shape wider than `aspect` times its height and at least
  `min_height` of the drawing tall is now set aside (Nyamo: 1.3 and 0.06; an eye is taller than wide). Global
  saturation cuts changed 132 existing drawings and a per-shape median cut 20, so neither was used; this rule changes
  none of the 329 (eyes and head boxes measured the same).
- **A build of named clips rewrites only those** (`aimon_build_plan.py` passes `--only` to the head fit and the head
  steadying): a `bag_on` build had re-steadied the whole form and moved 19 settled clips by up to a few thousand pixels
  a drawing (restored).
- **The checker tests an optional clip a form has** (`aimon_anim_check.py`): `bag_on` and `bag_off` are in no stage's
  roles, so the checker skipped them and only the packer would have dropped a failing one, silently.
- Checked: `aimon_anim_check.py` PASSED on both lines (bag_on and bag_off ok); `aimon_head_scale.py check` and `seams`
  OK; `aimon_head_steady.py check` (worst step 1.5 %); the pack (`--rife-cache`): 36 clips, 1,780 distinct images,
  `aimon_pack_count.py` and `aimon_pack_scale.py` OK; `species_sim` 3 hours PASSED with its delivery (bag on, held still,
  teleported out with it, bag off after arriving); `aimon_playback_check.py` OK (no blurred paw in the bag clips; the
  grab_start and skill warnings are older). Not checked: a real delivery between Kim's PC and phone.
- Lesson: this entry's first version and Nyamo's brief said the approved satchel design "drew a larger head for its
  body" (height / eye 6.64 against the stand's 7.25). That was the satchel measured as an eye: with the prop rule the
  design is 7.22. When a measurement disagrees with what the picture shows, look at what the ruler measured before
  explaining it by the drawing.
- Lesson: a sprite sheet can look right as a grid and still play wrong (a head that flips sides between two cells);
  ask ChatGPT to review every sheet as an animation, cell to cell, before building it.

### Achievements, the first-run tour and friends removed; Android CI in parallel jobs (2026-12-04)

Kim: "remove achievement system, first run tour and friends system from aimon which is unneeded" and "android build seems
to take so long. find the fastest way of building and running on github".
- **Removed:** achievements (`server/Engage.js`, `ACHV_`, `achvSync_` after battles, meals, module changes and renews, the
  web page's 업적 card, the PC and phone note cards; `aimon_engage.c` deleted), the first-run tour (the page's five coach
  marks, 설정 → 처음 안내, and the first-summon hint card on PC and phone), and friends (the 친구 tab, invite codes and
  `#f=` links, remove and block, visits and waves, food gifts, friend notes, the visit card beside the pet with its
  picture cache: `petpic_*` in `secretary.c`, `social_worker` in `tailmon_presence.c`, `Social.java`). The web page has
  six tabs. The undo toast stays.
- **Kept:** species ideas and the nickname on them; the nickname moved to a 내 닉네임 card on the 아이디어 tab (`setNick`
  answers the ideas view). `server/Social.js` keeps only the nickname and ideas; `social` is `{nick, sub}`.
- **Old builds and old data:** PCs update within an hour and phones within hours, so the device calls an old build polls
  (`socialInbox`, `socialAck`, `socialWave`, `tourDone`, `achvPending`, `achvSeen`) stay in `API_` as answers with
  nothing to show. The `achv`, `tour` and `inbox` documents and old friend fields in `social` are left where they are
  (nothing reads them; deleting account data is the owner's call): `social` loses its friend fields the next time it is
  written, an account deletion rewrites every other `social` that still names the deleted account (one scan of the
  store in `socialPurge_`), and the VM's `socialSync` deletes expired invite codes. Coins already earned from
  achievements stay in the wallets.
- **Phone updates:** the service looks every 15 minutes; `Updater.check` reads `version.json` at most every 15 minutes
  on an unmetered network and every 6 hours on mobile data (before: 6 hours always, so a push took up to 6 hours to
  reach a phone on Wi-Fi). The PC already checks every hour.
- **Android CI** (`android.yml`, docs/ANDROID.md "CI"): one serial job of about 5.5 minutes (run 74: checkout 36 s,
  sprite checks 29 s, Gradle 65 s, emulator cold boot and tests 144 s, Play bundle 18 s, cache upload 12 s), 10 minutes
  when a run waited for the one before it (`cancel-in-progress: false` on the whole workflow). Now four jobs: `test`
  (sparse checkout, about 45 MB of the 650; debug and test APKs for x86_64 only, `-Paimon.abi`; the emulator boots from
  a cached snapshot instead of a cold boot; the test step reuses the build's Gradle daemon), `release` (one Gradle run
  for the APK and the Play bundle, both signed), `pack` (the sprite checks) side by side, then `publish`. A newer push
  cancels the older run's build, test and pack jobs; a running publish is never cancelled (job-level concurrency).
  Gradle's build cache is on.
- **Checked:** the twelve offline server tests (`social_test.mjs` rewritten: nickname, ideas, the stubs, the removed web
  calls, old friend fields dropped, the deletion scan, expired invite codes; 104 checks), `i18n_test.mjs` (2,698),
  the PC build and `bubble-preview` with `-Werror` (MinGW.org GCC 6.3, 32 bit), the web page built with
  `tools/build_web.py` and every inline script parsed, the workflows parsed as YAML. Not checked here: the Android build
  (no SDK on this PC; CI builds it) and the new CI's timing (the first run after the push).
- Lesson: a removed feature's device calls outlive it in every build that has not updated yet; keep them as empty
  answers in `API_` and write down which builds still call them, instead of letting old clients log errors every poll.
- **First run of the new CI** (run 75, the one that took the emulator snapshot): 5 min 1 s; `test` 4 min 22 s (checkout 7 s
  instead of 36, build 49 s, snapshot 2 min 3 s once, boot from it and the tests 49 s instead of 144), `release` 1 min 39 s,
  `pack` 1 min 5 s, `publish` 32 s. Without the snapshot step a run is about 2 min 50 s.
- Lesson: this work was done in `me/.repos/aimon` (the `me` repo's read-only sync clone) instead of `C:\Users\kiiwo\v`, the
  checkout that runs the installed Aimon; `v` was pulled afterwards. Read the project's wiki page (its checkout line) before
  picking a working copy.
- Lesson: `docs/SERVER.md` carried a git conflict marker (`>>>>>>> 438f32c`) since the friends merge; check
  `git diff --cached | grep -E '^\+(<<<<<<<|=======$|>>>>>>>)'` before every commit that followed a conflict.

### Porong and Cogi: the third and fourth lines (2026-12-04)

Kim: "here are new aimons. implement them", with two drawings: a cream fairy mouse with big pink ears, rainbow eyes,
pastel butterfly wings and a blossom on one ear and at her tail tip (sitting), and a wind-up tin puppy of riveted
silver-grey plates with teal ear tips, glowing cyan square eyes, gold gears, a gold wind-up key and four wheels for paws.
Names chosen here (Kim can rename): **포롱 Porong** (포롱포롱, the flutter of small wings; egg 포롱 알, baby 포콩 Pokong) and
**코기 Cogi** (cog + puppy; egg 코기 알, baby 코콩 Kokong), Japanese ポロン / ポコン, コギ / ココン.
- **Data**: `assets/species/porong/` and `assets/species/cogi/` (Dambi's form layout, status `concept`, `starter`); the
  clip lists stay empty until clips exist (a listed clip makes the checker demand the reference and head ruler).
- **Stats** (stage budget `hp / 2 + total = 40`): Porong hp 36, str 4 agi 7 int 7 vit 4, growth 3.8 / 0.6 0.9 1.1 0.6
  (a quick int fighter); Cogi hp 44, str 6 agi 3 int 4 vit 5, growth 4.4 / 1.0 0.5 0.6 1.1 (a sturdy str fighter).
  Partners as fixed fighters, even points, 2,000 seeds, levels 5 / 15 / 30 / 60: Porong-Nyamo 55.5 / 55.4 / 57.3 / 54.5 %,
  Cogi-Nyamo 45.6 / 59.0 / 54.8 / 45.4 %, Porong-Cogi 40.5 / 44.3 / 54.1 / 59.5 % (rule: no form above 60 %). Cogi's
  first spread (int 3, vit 6) won 28 % at level 5 (his special move runs on int); a physical gear toss won 76-91 %.
  With battle evolution, Nyamo (who has battle forms) beats both from level 15; their battle forms are later work.
- **Server**: `LINES_` (adminAdd and adminSet know them), moves `petal_flick`, `rainbow_dust`, `wing_veil`, `bolt_bump`,
  `gear_toss`, `tin_guard` in `Battle.js` (the numbers of Nyamo's partner moves), `Species.js` regenerated, the eggs
  `egg-porong` / `egg-cogi` in the catalog `on: false` with `soon` (a bought egg would show Nyamo until a pack of its
  line ships), `CATALOG_.ver` 5, names in `I18n.js`. Tests: `pvp_test.mjs` (both lines battle, never evolve, degenerate
  to their babies), `aimon_name_test.mjs` (catalog 5).
- **Art**: Cogi's stand is Kim's drawing (`art/cogi/source/kim-stand.png`) at body_height 112: the pose is 1.3 times as
  wide as tall and its far ear reaches 3 px from the canvas edge (at 116 it touched the edge). Head ruler: the cyan eyes
  (val 0.85 keeps the darker teal panels out). Porong's drawing is a sitting pose: it becomes her `sit` hub and ChatGPT
  draws her stand from it. Every other drawing (hubs, clip sheets, the eggs, the babies) comes from ChatGPT; see
  HANDOFF.md.

### The 30 service ideas (2026-12-04)

Kim: "implement them all" (the 30 ideas of the previous entry's reply). Six workers built them in parallel worktrees
(`wt/w1`..`wt/w6`), merged on `ci/all`, built and tested there by CI before `master`. Per area:
- **The API on the VM (#1, #21; docs/SERVER.md "The API on the VM").** `web/api/aimon-api.mjs` runs the same `server/*.js`
  in Node 18 with Apps Script shims and a durable store (`store.mjs`: an fsynced JSON-line log plus snapshots in
  /var/lib/aimon-api; no 500 KB cap); long polls wait in the host, never in `Utilities.sleep` (it throws there). Modes:
  `proxy` (forwards to Apps Script; the first deploy) and `local`. `tools/api_cutover.py` freezes Apps Script (`moved`),
  dumps every property (`propsDump`), loads the VM (`storeLoad`), switches it to local, verifies; `rollback` reverses it.
  Every client now calls https://aimon-132-145-120-208.sslip.io/api; a `moved:` answer is shown kindly, never a sign-out.
  `aimon-ops.py`'s health check probes the API and a relay round trip every 5 minutes (alert: 3 API failures in a row or
  a relay round trip over 2 s) and backs up the store.
- **Updates (#2, #3, #19, #20).** The relay watches the mirror's `version.json` and `Aimon.exe.sha256` once a minute and
  puts `{"t":"update"}` into every live channel (old builds ignore it); a build installs an hour after `published` unless
  the device has 먼저 받기 (per device, 설정 → 이 PC / 이 폰) or the user pressed 업데이트 확인. The APK no longer carries
  Nyamo's pack (downloaded like the other species; the debug build keeps it for the emulator tests): about 5 MB, so the
  phone checks hourly on mobile data. Reports gained a `start` kind per program start: the admin 운영 card shows
  crash-free sessions per build and platform.
- **PC <-> phone (#5-#10; docs/SERVER.md "Handoff").** Modules `clip` (클립보드 보내기, with `clip_link` for links),
  `notif` (알림 보기: NotificationListenerService with a disclosure and an app allow list), `find` (폰 찾기: the alarm stream
  at full volume up to 30 s), `battery` (폰 배터리 in `m-<device>`), `snap` (화면 보내기: Windows' snipping, then a parcel).
  All off by default; relay messages counted in UTF-8 bytes now (Korean was over-counted).
- **Notes and more (#11, #12, #16, #18, #22, #25, #26).** 메모 (`notes` document, `server/Notes.js`, web card, PC window,
  phone activity, due cards), 바로가기 추천 (17 known web apps by exe name: shortcuts can only be https addresses),
  오늘의 기록 (`days`, 14 days), 이달의 아이디어 with a ChatGPT brief for the admin and `credit` in species.json, offline
  exp (the time of a failed renew is kept up to 24 h and across a restart; the server already credited only real elapsed
  time), the odds guard (`odds` on catalog items, test fails a random item without it), 아이몬 플러스 plumbing
  (`server/Plus.js`, `plus` document, 1 GB parcels via a signed size in the ticket, 60 shortcut slots on the server; no
  purchase while `A.PAID_ON` is off).
- **The pet (#4, #13, #14, #15, #17, #27).** `aimon_aware.c` / `Aware.java`: hide in full screen, presentation mode and
  screen sharing (`hidefs`), step away from the caret (`dodge`, PC), music / CPU / finished downloads (`aware`), a night
  tint and sleepier nights (`night`), a hungry mood after 24 h without a meal (`hungry`, off by default; mood only), and
  bubble themes bought with coins (`theme`; 밤하늘, 벚꽃, 민트, 모노). The core's `tm_core_set_ambient` / `tm_core_cheer`
  only reweight clips she has.
- **New places (#28, #29, #30).** /welcome (three languages, the mirror's pictures, a demo video slot), a Manifest V3
  extension (`extension/`: tailmon_core.c as WebAssembly with its own inflate, the page's session read from the page's
  tab only while a sign-in is pending), and a minimal macOS app (`macos/`: menu-bar app, the pet window, sign-in and
  presence; no Vim, recorder or parcels). New workflows `extension.yml` and `macos.yml`.
- **Owner's steps (not code):** code signing (#23), Microsoft Store (#24), payments for Plus (#26), Chrome Web Store
  ($5) and Apple notarization ($99/year), the demo video (#28), Play's notification-access declaration (#7).
- **Checked:** the merged tree builds with `-Werror` (MinGW.org GCC 6.3) with its C tests (handoff 45, aware, notes core
  92, slots, bubble preview); 16 Node server tests (api_vm 147, notes 77, plus 68, social 135, i18n 3,235, ...) and 5
  Python VM tests pass; `ci/all` ran the Android, extension, macOS and build-check workflows before `master`. Not
  checked: real devices, real full-screen / screen-sharing apps, a real Mac or browser, the live VM until the deploy.
- Lesson: parallel workers each took "the next free" number for shared enumerations (tray ids 1090, card kinds 2-3, the
  relay worker slot 3, module record index 12); the merge renumbered them (tray 1090-1095, cards 1-6, slots 3 and 4,
  module keys to 21). When briefing parallel workers, give each its own id ranges and slots up front.
- Lesson: one worker's test reached the live Apps Script through a proxy-mode default before it was fixed (only
  `hello` and a refused sign-in). A test's upstream must default to a dead local address, never a live URL.
- Lesson: release run 269 failed `api_vm_test`'s "woken promptly" check: it timed 50 waiters from the first of 50 fsynced
  writes, so a slow CI disk counted against them. Time a check from the event it is about (each wait from its own write).

### Porong ships; Cogi's clips in progress (2026-12-04)

The partners' art for Kim's two new Aimons (section "Porong and Cogi: the third and fourth lines").
- **Production**: every partner sheet came from Kim's ChatGPT in one afternoon: two Sonnet browser workers, one
  chatgpt.com tab each, 31 jobs each from `tools/aimon_sheet_jobs.py` (ruler sheet, attached hubs, the plan's prompt),
  images saved through `tools/aimon_image_inbox.py` (a localhost receiver; chatgpt.com's CSP blocks fetches to
  localhost, so a popup on the receiver's origin carries each image). 62 sheets in about 50 minutes; then ChatGPT Plus
  stopped ("You're out of image creations for now. Try again tomorrow at 8:15 AM") after about 75 images that day,
  before both blink edits.
- **Porong**: 31 clips pass and ship in `packs.list` (1,698 distinct images; 3-hour replay PASSED; playback OK with the
  two gait-change warnings Dambi had before her bridges). Held back for redraws: react_tap (the hop 22.9 px in one step,
  limit 10.4), wave (8.2 px, limit 7.0), sleep_shift (the cells put the paws 15 px apart), skill (13.6 px at a pose
  change), guard (10.5 px); not drawn yet: blink, run_start, run_stop. Fixes that passed: RIFE steps (lie_down,
  battle_enter 0.03; grab_start 0.08; happy 0.05), skipped cells (walk_start 1,3,4; walk_stop 1,2,4), attack_heavy
  anchored by centroid (its head fit had left the canvas, which also blocked every seam placement), run without RIFE
  (its seam in-betweens smeared the paws: 23-25 % see-through against 6.5 %), wake on its hub's own end drawings (2.6 %
  size pop against the sleeping loop).
- **Cogi**: the sit hub moved 4 px left (whole pixels) so its front wheel meets the stand's (sit_down slid 7 px);
  stretch is 158 px long and does not fit the 160 px canvas (a compact redraw is queued); the rest is being fixed.
- **Eggs and babies**: designs from ChatGPT fitted as references (`art/<egg>/source/chatgpt-stand.png`, the babies'
  head rulers copied from their partners'); plans written; their sheets wait for ChatGPT's daily limit.
- Lesson: Python in the Claude desktop sandbox cannot see `%LOCALAPPDATA%\rife-ncnn-vulkan`, so every `--refine` step
  failed quietly inside the builds until a finisher noticed; set `RIFE` to a copy it can read and check that a build
  prints "in-between(s) added by RIFE".

### Cogi ships (2026-12-04)

Cogi's partner joins `packs.list`: 30 clips, 1,646 distinct images; 3-hour replay PASSED (0 jumps, 0 pops), playback
OK (worst jump 1.8 % outside gait changes; the two run gait-change warnings Porong and Dambi have), head steps and
pack scale OK.
- **Fixes that passed** (a Sonnet finisher, all through the plan and the tools):
  - Skipped cells:
    - turn 1,2,4,5,6 (the narrow front view jumped 16 % in area)
    - lie_down 1-6,8 (the long chin-down drawing touched the edge); get_up follows
    - groom without cell 10 (the head shake touched the edge)
    - happy without its crouch cell
    - react_tap 1,2,3,4,8 (the head-turn cells touched the left margin once laid on the hubs)
    - walk_start 1,4 (90 ms, no RIFE); walk_stop 1,3,4
  - Anchors:
    - centroid: groom, happy, hit_heavy, attack_heavy, lie_down
    - contact: walk_start, walk_stop, battle_enter
  - `align_front` for groom.
  - battle_enter ends on its hubs (its seam was 7.9 % off).
  - run takes RIFE steps of 0.06 (14 drawings against 6-13).
- **Held back for redraws** (each clip's plan `detail` now ends with the fix sentence, so `tools/aimon_sheet_jobs.py`
  writes the redraw prompt):
  - stretch is 158 px long in a 160 px canvas.
  - wave: the bow touches the left edge, and the centre jumps 13 px.
  - faint: the sheet came back washed out, alpha 135 over a light ground; its last drawing is 64 % see-through.
  - attack_light, skill and guard lunge wider than the cell. Their files stay out of `art/cogi/clips`: left in,
    they stop `place` for the whole form.
- **Not drawn yet:** blink, run_start and run_stop. Porong's held-back clips got the same plan sentences.

### The extension and the Mac app on the VM address (2026-12-04)

Kim agreed to the API cutover once the PC and phone had updated (PC release 271, phone 1.79, both on the VM address).
Before it, a search for the Apps Script address found two clients still calling it: the browser extension
(`extension/config.mjs` `API`) and the Mac app (`macos/AimonNet.m` `kAimonAPI`). Their workers in "The 30 service
ideas" had copied `A.WEB_URL` while another worker moved the API, and the extension's test pinned `API` to `WEB_URL`.
After the cutover both would have answered only `moved:`. Fix: both use `A.API_URL`, the test pins that, the extension
(1.0.1) no longer asks for the `script.google.com` and `script.googleusercontent.com` hosts, and `tools/api_cutover.py
cutover` refuses while any client source of the checkout still holds the Apps Script address (`stale_clients`).

**The cutover** ran once CI had published the fixed extension (1.0.1) and Mac zips. `api_cutover.py cutover` froze Apps
Script, dumped 128 properties (7 accounts), loaded them into the VM store with the same key count and digest, and switched
the VM to `local`; the dump is kept in `~/.config/aimon/` on DESKTOP-R80NV8P. After it: Apps Script answers `moved:`,
`/api/ping` says `local`, the live `server_test.py` passed through the VM (0 failures), and a manual run of the VM's
backup wrote both the account dump and the store archive. The PC and the phone show online again (the load clears
the online marks) and hold long polls on the VM. The second laptop (BOOK-EMQEHUPDHA, offline for 11 hours) gets
`moved:` until its hourly update check installs release 271 or later.

### 오늘의 기록 removed; the page and the deploy without Apps Script, made fast (2026-12-04)

Kim: "remove today's log from aimon which is not needed" and "maximize aimon's app and its web's speed. if it uses google
script, never use that and choose the fastest option".

- **오늘의 기록 (the day log) is gone**: `dayAdd_` and its four writers (the lit time in `presenceWrite_`, a meal, a battle, a
  taken parcel), `daysView_` and `status.days`, the 내 아이몬 card, its strings, its test (now a check that nothing writes or shows
  it). A renew that credits time writes one property less. Old `days` documents stay where they are, like `achv` and `tour`
  (`put` still refuses them); nothing reads them.
- **Measured before** (the live page in Chrome, signed in): warm load first paint 124 ms; cold load waited on three other servers
  before drawing (the Pretendard stylesheet on jsDelivr, the icon stylesheet on Google Fonts, the fonts on gstatic); the pet
  pictures came from raw.githubusercontent.com (100-335 KB PNGs each, kept 5 minutes) and were cropped on a canvas in the page; the
  page asked for the whole status (9 KB) every 5 s, so a change on a device showed up to 5 s late; the first status left only
  after the browser had read the whole 300 KB page. The PC's WinINet calls already reuse one connection (a probe: 267 ms for the
  first call, 45-54 ms after, with or without a shared session handle), so `aimon_post` is unchanged.
- **Fonts and pictures from the page's own host** (`tools/build_web.py`): the two font stylesheets are fetched at build time,
  inlined, their 93 font files served as `/fonts/<hash>.woff2` (the icon font preloaded); every form's sit pose and reference are
  fitted at build time the way `fitPet` did (cropped to the drawing, a square with 12 % air) into 256 px WebP files
  `/p/<hash>.webp` (9-22 KB), listed in `window.AIMON_PICS`; the page takes them first and skips `fitPet` for them, GitHub after
  (a form newer than the last web deploy). Both are kept a year (`immutable`, the name is the content's hash). Downloads and
  fitted pictures are cached in `build/web-cache`; without Pillow the page takes the pictures from GitHub, and a font that cannot
  be fetched keeps its CDN link.
- **The first status leaves from `<head>`** (`window.AIMON_FIRST`): with a stored session and no code in the address, `start()`
  uses that answer (locally: the status left at 117 ms, before DOMContentLoaded at 136 ms).
- **A poll instead of the 5 s status** (server `WEB_.poll`, the VM host holds it like a device's `wait`): the page keeps one poll
  open; the VM answers it when the account's change number moves, and the page reads the status once (locally: rendered 13 ms
  after a device's write; ten writes in a second gave three reads). `status` carries `seq`. A status every 20 s still catches a
  device that went offline; a hidden page does neither; a server without `poll` gets the old 5 s.
- **No Apps Script in the page**: `google.script.run`, `google.script.url` and the `GAS` branches in `web.html` and `social.html`
  are gone (Apps Script is frozen since the cutover). The API's answers are compressed (zstd or gzip) for clients that ask.
- **The server deploy is VM-only**: `tools/deploy_server.sh` no longer pushes `server/` to Apps Script nor waits up to 10 minutes
  for the moved deployment; the sign-in page (`server-login/`, still Apps Script) is pushed only with `AIMON_LOGIN_PUSH=1`.
- **Left:** the Google sign-in page is still an Apps Script project (`server-login/`); replacing it needs a Google OAuth client
  for the VM host (Kim's approval: a credential). The status monitor (`server-monitor/`) is Apps Script too and touches no user.
- **Mistake:** the first build still had `GAS` in `server/social.html` (an included file), and the page stopped at a
  ReferenceError; the local run of the built page caught it before any commit. Lesson in section 5.

### The Google sign-in page on the VM, waiting for its client id (2026-12-05)

Kim 2026-12-05: "if any apps of mine use google script, get rid of that then choose the fastest way", then "Go" on the plan.
The sign-in page was the last Apps Script page a user waits on: it answered in 1.2-1.5 s before Google's own sign-in, a
static page on the VM in 0.15-0.34 s (measured from Kim's PC).

- **`web/login.html`** (built by `tools/build_web.py` into `login.html` beside the web page): OpenID Connect redirect to
  Google's account chooser (`response_type=id_token`, `nonce` = the sign-in's nonce), back with `#id_token`, which leaves the
  address at once; a device sees the address, the device and [연결] as before; the web page's sign-in goes straight through.
  Korean, English and Japanese, the old page's texts.
- **The VM host checks the token** (`aimon-api.mjs` `loginToken` / `webToken`): Google's tokeninfo (client, issuer, verified
  address, not expired, nonce), then it signs the address with `LOGIN_SECRET` exactly as the Apps Script page did, so
  `loginDone`, `loginPoll` and the web page's `google` are unchanged.
- **Off until the client id is set**: `server/Code.js` `loginUrl_()` gives the VM's page only with `A.GOOGLE_CLIENT_ID`;
  until then every client still gets the Apps Script page. The client is Kim's to make (Google Cloud project `aimon`, docs/SERVER.md
  "Google sign-in"); then one line and a deploy move every client, since none holds the address.
- **Checked:** `tools/api_vm_test.mjs` 176 checks (section 7, 21 new: another client's token, a token for another sign-in, an
  unverified address, expired, another issuer, a token Google refuses, not a token, a bad nonce, the good one waking
  `loginPoll` at once, `webToken` signed like the old page and taken once, Google down, no client id). The built page in a
  browser against a local host and a stand-in of Google: the device flow (address and device shown, 연결 -> the device's poll
  got its key), the web flow (lands on `/#g=..&ts=..&s=..`), a refused token (Sign in again), a cancelled Google sign-in.
- **Not checked:** the real Google redirect (needs the client id), a phone's browser.

### The sign-in page switched to the VM (2026-12-05)

Kim: "you do the thing or open the page for that", then "Yes, agree" (Google's API Services User Data Policy, on his
account). Claude made the Google client in Kim's Chrome: project `aimon-516716`, app 아이몬 (External, In production),
authorized domain `sslip.io` (accepted, the risk the plan named did not happen), Web client "aimon web" with the VM's origin
and `login.html` as its redirect URI.

- **`A.GOOGLE_CLIENT_ID` set** in `server/Code.js`: `loginStart` and the web page's 로그인 link give the VM's `login.html`.
  The Apps Script page stays deployed for links of the last 15 minutes and as the way back (an empty id).
- **The host reads the client id per call** (`aimon-api.mjs` `clientId()`), as `loginUrl_()` does: a test that empties it
  sees both sides at once.
- **Checked:** `tools/api_vm_test.mjs` 178 checks (section 7: `loginStart` gives the VM's page with the id, the Apps Script
  page without it); the deploy's `server_test.py` against the VM; the live `loginStart` gives `.../login.html` (0.16 s).
  One real sign-in from Kim's PC (his "Yes, sign in"): `login.html?w=1` -> Google's chooser -> consent (the address only)
  -> the web page signed in to his account. Google names the app "sslip.io" on its screens, not 아이몬: it shows the name
  only after a brand verification.
- **Not checked:** a phone's browser, and the device flow (연결) with the real Google.

### No colour tint on the pet (2026-12-05)

Kim: "aimons got yellowish from the screen both on mobile and pc. fix this". The cause was 밤에는 어둡게 (`night`, on by default, W5 of 2026-12-04): from 21:00 to 06:00 the PC scaled her pixels
to red 95 %, green 87 %, blue 76 % (`secretary.c` `night_tinted`) and the phone put the same factors in the paint's
`ColorMatrixColorFilter` (`TailmonBrain.tint`). Blue cut most reads as yellow on every art; Kim saw it at 2 am.

- **The tint is gone on both platforms**: `night_tinted`, `night_level_now`, `aware_night_level`, `aware_night_factors`
  (PC), `Aware.nightLevel` / `nightNow` / `nightFactors`, `TailmonBrain.night` and `Aware.Host.repaint` (phone). The phone's
  colour filter is only the white pulse again. The Mac app and the extension never had one.
- **The switch keeps its key and its yawns**: `night` / `night_tint` still sets `TM_AMB_NIGHT` (more yawns and naps from
  midnight to 5 am); its label is 밤에는 졸려요 (en "Sleepy at night", ja "夜は眠たげに") on the web page, with the docs.
- **Checked:** `-Werror` build of the changed C files, `Aimon.exe`, `aware_test` (34 checks; the night ones removed), the
  web page built and `i18n_test` (3,337 checks). The phone's Java is checked by CI only (no Android SDK on the PCs).

### Shortcut order, typing in mouse mode, and an Aimon that comes back (2026-12-05)

Four reports from Kim on one day.

- **Bubble order** ("on shortcut wiki is on the first, not second, though in aimon web it's placed in second"): the PC
  bubble and the phone sorted pinned first, then by use count (`slotmeta_used`), so a shortcut used more than the one
  above it jumped ahead while the web editor kept its drag order. Now pinned first, then slot order, on the PC
  (`secretary.c` `row_order`), the phone (`ShortcutsActivity`) and the web page; use counts are still kept and synced.
- **The stuck MOUSE pill** ("mouse text appeare (capslock on) but i couldn't move anything and even after terminating
  aimon, it the text remained so i had to reboot"). No log existed; two causes fit and both are handled. (1) A window
  running as administrator in front: Windows keeps a normal process's hook from seeing keys there and drops its injected
  ones. The input thread now reads the foreground's integrity level (`admin_front_follow`): mouse mode off, the pointer
  shown, the hook not counted as lost, one balloon (`T_ADMIN_*`). (2) A wedged input thread (it owns the hook, the pill
  and the CapsLock check): the main thread pings it every second (`input_watchdog_tick`); 6 s without an answer starts
  `Aimon.exe --recover <s>` and quits (`input_stalled`), ended after 15 s if the stuck thread holds the quit up. What
  outlives a killed Aimon (`hide_pointer`'s blank system cursors, `touchpad_off`) is put back by a guard process per run
  (`--guard`, started through `--guard-launch` so it is outside Aimon's process tree), which the run record tells whether
  the touchpad was off by us (`touchpad=1`, `pid=`).
- **Aimon disappearing** ("sometimes aimon disappears from pc"): the log had three ends from outside (12-02, 12-03) and
  the event log a stack overflow (12-02 05:18, a build no longer at hand) and Windows closing her as hung (12-02 05:51).
  The guard now starts her again (`--revived <n>`, at most 3 in a row for runs under 10 minutes, not while Windows shuts
  down, not when a new Aimon is starting) and records the exit code. One hang cause found: Windows checks a never-seen
  exe 38-53 s inside `CreateProcess` on Kim's PC (every release is one), and `install_and_restart` made that call on the
  main thread, freezing her. The download thread now starts the new exe once (`--probe`, `probe_new_exe`); the install's
  start is then instant, and a download that does not start is not installed.
- **Typing in mouse mode** ("while capslock is opened, i cannot type. when i right click something using capslock on and
  then press v for save image, not works. disable capslock when i type"): mouse mode swallowed every unbound typing key,
  and `v` is the drag toggle. Now a typing key mouse mode does not use ends it and types, and with a menu open
  (`popup_open`) every typing key goes to the menu and ends mouse mode; `Esc` closes the menu and keeps it. Held
  CapsLock keeps the old swallow.
- **Checked:** `-Werror` build of the changed C files and `Aimon.exe`; `i18n_test` (3,341), `shortcuts_test` (66).
  Live: the admin case with an elevated Task Manager (pill hidden, balloon; Ctrl+Win+F24 refused there, so no touchpad
  goal); End task on Aimon: cursors and touchpad back, Aimon again 3 s later with `revived=1` and the exit code in the log;
  the input thread suspended: the watchdog at 6 s, the new Aimon up 5 s later (a minute when the exe was never seen, which
  found the `CreateProcess` wait); `--probe` 52.8 s on a new exe, 0.0 s after. Not checked: the menu and typing keys
  (the hook ignores injected keys, so only real typing tests them) and the phone's sort (CI only).

### 말풍선 구성: the bubble's buttons in the user's order (2026-12-05)

Kim: "let user edit aimon's bubble chat except aimon menu and quit aimon. implement this professionally".

- **The setting:** the account's `pet` key `bubble` (`server/Code.js` `BUBBLE_ITEMS_`, `bubbleLayout_`): the items in
  order, comma-separated, `-` = hidden, `''` = the default; `quick` is the quick settings row. 아이몬 메뉴 and 아이몬 종료
  are not in it and always come last. Only `setPet` writes it; `petKeep_` keeps it through a PC's whole-document `put`.
  An item the text leaves out follows the listed ones in the default order, so an item added later shows by itself.
- **PC:** `zsync.c` mirrors it into `[secretary] bubble` (like `weather_city`, never pushed); `secretary.c`
  `bubble_layout` reads it and `bubble_button_now` holds the old availability rules, plus a hidden 녹화 중지 / 폰 찾기 still
  showing while a recording runs or the phone rings; `quick_shown` drops the quick settings row from the drawing, the
  item numbering and the click hints. `tools/bubble_preview.c` renders a custom layout and an all-hidden one.
- **Phone:** `PetBubble.layoutOrder` / `kinds` (`Host.layout`, from `Account.pet`); PC-only items skipped.
- **Web:** 설정 → 말풍선 구성 (`#bbCard`): switches, drag handles (pointer, and Up / Down on a handle; the drag frame is
  shared with the shortcut list, `dragFrame`), locked 아이몬 메뉴 / 아이몬 종료 rows, 기본값으로, a picture of the bubble on a PC
  or a phone, 되돌리기; changes are drawn at once and sent one at a time (the newest waits and replaces any other waiting).
  `?s=bubble` opens it. The icon font's subset also lacked nine icons the 아이몬 card used (palette, language, ...): added.
- **Checked:** `pet_settings_test` (107, with set, trim, refusals, a PC `put` without it, a bad and a good device copy,
  reset), `i18n_test` (3,405), `shortcuts_test` (66); `-Werror` build of `secretary.c`, `config.c`, `zsync.c` and
  `Aimon.exe`; the preview tool's renders; the built page in a browser with the server call stubbed (Korean and English,
  light and dark, 1100 px and 390 px: toggles, two changes in a row sent as one after the first, Up / Down, a mouse drag,
  되돌리기, 기본값으로, the phone picture). Not checked: the server on the VM (not deployed in this session: the deploy
  was held for Kim), the PC reading the account's value, and the phone (CI only).

### The PC kept hiding her, and a working Aimon restarted itself (2026-12-05)

Kim: "aimon is not stable on pc. crash, aimon not appears on screen etc. maximize stablility of the program".

- **She hid in place every minute or two (the cause of "not on screen").** `vim.log` had `tailmon: send 12002` every
  ~25 s and `no confirmed lease, hiding in place` between them, while the VM answered the same call in 47 ms from
  another process. WinINet outside Internet Explorer allows 2 connections per HTTP/1.1 server for the whole process
  (`INTERNET_OPTION_MAX_CONNS_PER_SERVER` read 2 on Kim's PC). Since the API cutover (2026-12-04) the presence `wait`
  and the relay `wait` go to the same host as everything else and each holds its connection up to 25 s, so renew,
  claim, the menu `put`, zsync and the module calls queued until their own 20 s timeout (ERROR_INTERNET_TIMEOUT); a
  lost renew is retried 5 s later, hence the 25 s beat, and two lost renews end the confirmed lease. Before the
  cutover `wait` went to Apps Script, a different host. Measured with a probe (two 8 s requests and a quick one in one
  process): the quick one finished at 9.1 s with the default, 1.3 s with 16. `main.c` `net_raise_connection_cap` sets
  16 (1.1 and 1.0 servers) before any thread opens a connection. A failed presence call now names itself in the log
  (`tailmon: renew failed: send 12002`).
- **Back in seconds after a start.** A start whose last run's lease had under 30 s left found her ours but unconfirmed
  and showed her only at the first renew, 30 s later. While she is ours, hidden and unconfirmed (not parked, not held
  for a summon), the renew now goes out at once and then every 5 s (`TP_RENEW_RETRY_MS`): she showed 6 s after a start.
- **Input watchdog without false alarms.** It sent one ping and waited for that very answer; a thread message is
  dropped by any modal loop on the thread, so one lost ping read as a 6 s stall and restarted a working Aimon. Now a
  ping goes out every second and any change of the answer counts. A real stall logs where the input thread was
  (`input_stall_where`: its instruction pointer as module+offset, read from the image's export name without the
  loader lock, and the first 8 return addresses into Aimon.exe's code on a copy of its stack, taken while it is
  suspended) and the build time, so the next one names the function (`nm -n Aimon.exe`).
- **A hung Aimon is ended and started again.** Windows ends a hung program only when the user clicks it, so a stuck
  UI thread left a frozen pet. The guard now asks the main window every 5 s (`WM_NULL`, `SMTO_ABORTIFHUNG`) and after
  12 checks in a row without an answer (about 60 s; checks, so a sleep adds nothing) ends the run with `0xCFFFFFFE`
  and starts her again as for any other end ("hung (no message taken for about 60 s), ended" in the next start's line).
- **What the log's other ends were:** `exit code 1 after 18 s` (taskkill) and `0xFFFFFFFF after 1840 s` (PowerShell
  `Stop-Process`) were sessions replacing a local build; the event log's stack overflow (12-02) was a `modules-rec`
  worktree build.
- **Checked:** `main.c`, `input.c`, `tailmon_presence.c` with `-Werror` and `Aimon.exe` (MinGW.org 6.3, 32 bit); the probe
  above; Kim's PC with `log = 1`: before, `send 12002` every ~25 s and the pet window hidden while Aimon ran; on the new
  builds (05:37-05:45) no failed call, the pet window visible, "arrive from renew" 6 s after a start. Not checked: the 64-bit mingw-w64 build (CI), a real input stall or UI
  hang (none happened; the code paths were read, not run).

### The navigator ends mouse mode (2026-12-05)

Kim: "when i turn on navigator (f), disable capslock on on vim module".

- `f` in mouse mode (`ACT_HINTS`) and the hint hotkey (`hint_hotkey_fire`: `Alt+f`, bare `f`) call `leave_mouse_mode`
  before the hints open, so the MOUSE pill goes, the pointer hides and a hint click puts it back (`click_return`).
  Before, mouse mode stayed on and the pointer stayed on the clicked element.
- **Checked:** `Aimon.exe` built with `-Werror`. Not checked live: the hook ignores injected keys, so only a real `f`
  tests it.

### The phone's 메모 becomes a notes sheet (2026-12-05)

Kim: "improve aimon note taking ui from bubble chat on mobile".

- **Before:** the bubble's 메모 opened a system `AlertDialog` under the legacy `Theme.Translucent.NoTitleBar` (old-style
  widgets): one single-line field, a second field for a typed time ("15:30", "30분 뒤"), no list, a toast, and closed after
  each note. Notes could be seen, ticked or deleted only on the web page.
- **Now:** `NoteSheet` (held by `NoteActivity`, theme `AimonSheet`): a bottom sheet in the bubble's colours and text size
  with the account's notes (check circle, time label, a passed one in the warning colour, done ones under 완료), tap to
  edit (only what changed is sent), 삭제 with 실행 취소 for 5 s (`noteDel` after that), reminder chips plus the system time
  picker instead of a typed time, a multi-line field and a round send button; it stays open, scrolls to the new note,
  keeps an unsent note as a draft, closes by a tap beside it, Back or a drag of the handle, and redraws when the PC or the
  web page changes a note (`Notes.remember` from every answer and the service's long poll). `Notes.parseTime` and its
  strings went (the PC keeps its typed time, `nc_parse_time`).
- **Kept:** request ids kept until the server answers, now per change and with the first try's time, so a retry of
  "30분 뒤" is the same note and the same time; the due card (`TailmonService.notesCards`) is unchanged.
- **Checked:** `i18n_test` (3,448); `NoteSheetTest` and the build on CI. Not checked: a real phone (no device or Android
  SDK on this PC), so the keyboard resize, the time picker's look and the drag were reasoned from the code.

### The PC's 메모 becomes a notes panel (2026-12-05)

Kim: "on aimon taking note ui is too old on a pc unlike on a mobile".

- **Before:** the bubble's 메모 on the PC opened a plain Win32 dialog (`COLOR_BTNFACE`, two bordered edit boxes: the note and a typed
  time, 추가 / 닫기 buttons), a balloon "메모를 추가했어요" and it closed after each note; no list.
- **Now:** `aimon_notes.c` opens a panel of its own beside her (or on the monitor under the pointer): not layered (real EDIT
  controls, Korean IME), 380 x 520 (wider with the text size), Win 11 rounded corners and border (DWM, loaded dynamically; a
  drawn 1 px border on Win 10), per-monitor DPI, drawn with GDI+ into a back buffer in the bubble's colours (`secretary_palette`
  is the bubble's theme without touching an open bubble's) and its font. The phone sheet's features: the list (check circles,
  time labels, a passed time in the warning colour, 완료 section, skeleton rows while loading, hover trash button, a scroll
  thumb), the 5-second undo bar (Ctrl+Z too), the composer (edit bar, wrapping reminder chips, 시간 선택 as an inline field that
  takes "15:30" or "30분 뒤" through `nc_parse_time`, a text pill growing to five lines with its placeholder, count from 170,
  round send button) and a fade-out highlight on a new note. Changes are optimistic: a new note is a "저장 중" row, an edit, a
  tick or a delete shows at once, all from the retrying queue (`rows_rebuild` draws the worker's notes with the queued jobs on
  top; the answer's view replaces them); a refusal ("invalid_argument", "busy", "not_found") or a given-up retry takes the
  change back and puts the text back in the field with the server's words. Keyboard: the panel opens with the list showing and
  no caret; the first key (or Enter, Tab) moves into the field, Up from its first line goes to the notes (Enter edits, Space
  ticks, Delete deletes), Tab goes to the chips. The panel registers as `SECRETARY_DIALOG_NOTES` (presses never reach the pet;
  topmost only while active), closes when it loses the focus, and `notes_targets` gives the navigator its circles, rows, chips
  and buttons. The worker polls while the panel is open and wakes it with `WM_APP` messages. `nc_chip_due`, `nc_when`,
  `nc_morning_due` and the order key are in `aimon_notes_core.h`; `T_NT_*` strings are the phone's words.
- **Kept:** the due card and 바로가기 추천 (`note_card` still waits while the panel is open), request ids per change, the server
  API, the final-failure balloon for a tick or a delete that never went through.
- **Checked:** `mingw32-make EXTRA_CFLAGS=-Werror aimon_notes.o secretary.o aimon_text.o hint.o notes-preview` with no warning,
  `notes_core_test` (115 checks), `i18n_test` (3,466), and `tools/notes_preview.exe` PNGs of every state in ko, en and ja (no overlap
  or clipping by its own measurements). Text is grey-antialiased as in the bubble (ClearType fringes colour on OLED panels such
  as Kim's laptop). Live on this PC (Windows 11, signed in): `tools/vim_post notes` (`WM_APP_NOTES_OPEN`, the bubble's 메모 by
  message) opened it beside her as the foreground window, it read the account's notes (empty) and a second `notes` closed it.
  Kim tested it live: Korean typed straight into the unfocused panel (first jamo kept), add with 30분 뒤, tick, delete with
  실행 취소, and navigator hints on the panel all work. Not checked: a DPI change while open, Windows 10.

### The phone's notification says how to hide it (2026-12-05)

Kim: "get rid of aimon on this phone notification if possible and needed. we always have widget appearing on screen".

- **Cannot go from code:** Android raises a foreground service's channel at IMPORTANCE_MIN or NONE to LOW
  (`NotificationManagerService.enqueueNotificationInternal`, since 8.1, still in AOSP main), so the 2026-12-03 `pet`
  channel at MIN never was "minimized with no status-bar icon". Dropping the foreground service would not help: Android
  then posts its own "아이몬 is displaying over other apps" (`AlertWindowNotification`, hidden by SystemUI only while
  the app's own foreground notification shows) and may stop her with the screen off (폰 찾기, 폰 배터리, the PC's 소환).
- **Can go by the user, once:** a channel the user switched off stays off (the raise skips a user-locked importance
  once a foreground notification has shown), and she runs on. The line is now 눌러서 이 알림 끄기 · 아이몬은 계속
  움직여요 and its tap opens the channel's switch (`ACTION_CHANNEL_NOTIFICATION_SETTINGS`); a problem line still opens
  the app. Where she is and her EXP left the line (the widgets show them; `N_NONE`, `N_PHONE`, `N_DEV` removed), so it is
  posted again only when its line changes, and it is no longer ongoing: Android 13+ lets it be swiped away until Aimon starts again.
- **Arrivals on their own channel:** files and clipboard texts that come while she is away used the `pet` channel;
  they moved to `arrival` (받은 파일과 클립보드), so switching `pet` off loses nothing. `pet` is created at LOW, what
  Android made it anyway.
- **Checked:** `i18n_test` (3,445); the build is CI's (no device or Android SDK on this PC). On Kim's Galaxy S10 5G
  (SM-G977N) the old build's notification, switched off by a long press, went away and Android posted no line of its
  own in its place.

### KakaoTalk's banner is not a menu; quitting in seconds; a release audit (2026-12-06)

Kim: "when i open pc kakao talk, capslock on mouse moving is not working. along with that, investigate vim bugs or problems
as many as possible,then apply those on your own. make the module professional and release level production"

- **KakaoTalk:** its main window keeps a 390x100 banner shown above it the whole time (`EVA_Window_Dblclk`, `WS_POPUP`,
  ex-style 0, owned by the main window), and its chat windows draw their own frames (`WS_POPUP | WS_THICKFRAME |
  WS_SYSMENU`, no caption). `window_is_popup` took every owned caption-less `WS_POPUP` for an open menu, so with
  KakaoTalk in front `popup_open` was always TRUE: a mouse-mode key went to KakaoTalk and ended mouse mode (the
  `1424561` branch), Alt was withheld and the bare keys were off. The rules moved to `popupkind.h` (pure): a menu is
  Chromium's or `#32768`, or carries `WS_EX_TOPMOST`, `WS_EX_NOACTIVATE` or `WS_EX_TOOLWINDOW`, or holds its thread's
  mouse capture; a sizing border or a system menu makes it part of the window. `tools/popup_test.c` checks 23 cases
  (KakaoTalk, Win32, Chrome, WinForms, WPF, Qt, hand-made dropdowns) in CI and `--live [pid]` lists a process's popups
  with the verdict: KakaoTalk's banner reads "part of the window".
- **Quitting:** the guard ended two quitting runs as hung (vim.log 2026-12-05 05:43, 2026-12-06 00:08) and one quit
  took 35 s. Each quit step is timed now (`QUIT_STEP`: one over 1.5 s gets a vim.log line) and a deadline thread ends a
  quit still running after 12 s (27 s while a recording finishes), with the cursors, the touchpad and the tray icon put
  back and the run record cleared, so the guard does not count it as a hang. Its first catch was `presence`:
  `tailmon_presence_stop` joined up to 11 workers one after another with their own timeouts (31 s in all), so one
  thread that did not take the stop held every later wait. Parcel, handoff and notes are told to stop before any wait,
  all joins share one 3.5 s deadline (`join_threads`), a thread still running is named in vim.log and the locks, events
  and buffers it may use are kept, and the handoff worker's 5 s gap sleep ends on the stop.
- **Audit fixes** (three Sonnet workers took `uia.c`, `hint.c` and `config.c` / `snippet.c` / `touchpad.c`; their
  changes were reviewed here, two narrowed):
  - `input.c`: after a hook loss (`replace_hook`) every held key, move and scroll is let go (a mouse mode turned on with
    a CapsLock tap stays on); a hook install that failed at resume is retried by the raw-input check (the keyboard went
    without a hook, silently); a wake onto the lock screen stays suspended until the unlock; the foreground watch, and
    with it the administrator-window check, runs when raw input could not be registered; `alt_resolve` ends pending
    `g g` / `> >` taps and with `capslock_off` swallows Alt+CapsLock (its replay turned CapsLock on); a second held
    scroll key no longer takes over a running hold scroll (the first key's release never stopped it); `kb_proc` takes
    Korean's `Alt`+`=` (`VK_JUNJA`) as `=` for autorepeat and the pet's reaction; the pill stays put when
    `GetCursorPos` fails.
  - `main.c`: a reload that changes the alphabet, the grid or the refresh settings closes open hints first; a shortcut
    pasted just before quitting gives the clipboard back at quit (`snippet_shutdown`).
  - `uia.c`: no slow-window check on a lazy tree; no MSAA hit test, state read or `SetFocus(NULL)` into a hung app
    (none has a timeout); a `g g` its caller gave up on is not scrolled late; the blanked list view holds only while
    the same process owns the handle; `browser_process` no longer caches by pid (pids are reused).
  - `hint.c`: a display change drops the cached overlay rect; a scroll in a classic window drops a stale ahead scan;
    `finalize_scan`'s timer cannot underflow; a click held back for modifiers is dropped when the hints open again;
    the prefix bound counts characters, not bytes.
  - `config.c`: the warnings buffer keeps its terminator; a shortcut's length is checked after unescaping; `OemPlus` /
    `OemMinus` are accepted names (read only: the tray and help still say `=` / `-`).
  - `snippet.c`: the clipboard restore retries for 2 s while another program holds the clipboard.
  - `touchpad.c`: after Aimon gave up (presses that did not take, a modifier held), a later update tries again at most
    every 30 s (the worker's version also overrode a touchpad Kim switched in Settings, and pressed Ctrl+Win+F24 on
    every state change where the press never takes); no presses into an administrator window.
  - The log is `vim.log`: the crash balloon and README said `Aimon.log`, and the updater renamed `vim.log` to a name
    nothing writes (its carry-over removed).
- **Checked:** every changed file with `-Werror` (gcc 6.3); `popup_test` (23), `notes_core_test` (115),
  `shutdown_test` (95), `slots_test` (33); the build ran on this PC and quit in under 1 s after 90 s up, no step over 1.5 s (the build before: 35 s, or hung).
  Kim tested it live: CapsLock mouse mode works with KakaoTalk in front.

### KakaoTalk gets labels from its picture; quitting, second part (2026-12-06)

Kim, after the fix above: "capslock fixed, no label on the app".

- **Why none:** KakaoTalk's EVA framework draws its own controls. UI Automation lists 3 elements in its main window,
  all in the ad at the bottom (`tools/uia_probe hwnd 0005011A`); the friend and chat lists, the sidebar tabs and the
  toolbar buttons are pixels to it, so Alt+F had nothing to label there.
- **Labels from the picture:** `vis_scan_window` (uia.c) runs after a window's UI Automation scan when that window
  listed at most `SLOW_SCAN_TARGETS` (4) elements: an app with a standard title bar lists more from the title bar alone,
  so only self-drawn apps get here; browsers (their tree fills in later), the desktop, the taskbar and terminals are left
  out. `PrintWindow` (`PW_RENDERFULLCONTENT`) renders the window alone, covered or not and without the hint overlay, on
  a thread of its own with a 400 ms limit (it has no timeout; a hung app is skipped first). `visscan.h` (pure) finds
  the boxes: colour edges, straight runs of 48 px and the window's margin taken out as rules and frames, edges joined
  5 px across and 2 px down (letters into a line, strokes into an icon), boxes over a quarter of the picture dropped;
  lengths scale with the monitor's dpi; a picture over 4 Mpx is read at half size. A box on a target UI Automation gave
  (the ad) or under another window is dropped; the rest are targets clicked in their middle (`Ctrl` + label double
  clicks: a KakaoTalk chat opens). What the capture did not paint is pre-filled magenta and makes no edge; a
  DPI-unaware app painting at its own smaller size has its boxes scaled up.
- **Measured:** on KakaoTalk (392x502) the capture took 30 ms and the boxes 1 ms; 36 boxes: the sidebar tabs, the
  title bar's minimise and close, the toolbar's search, new chat and settings, and each chat row's picture, name,
  preview, time and unread count. Live (`vim_post front 0x0005011A`, `vim_post open`, `log = 2`): "picture of window
  0005011A (392x502): 36 boxes, 36 kept, 31 ms", the hints 156 ms after the hotkey.
- **Quitting, second part:** the joins against one deadline did not end the hang: the quit at 00:47 sat in `presence`
  past 12 s again and `join_threads` named no thread, so the time went before the joins, in `InternetCloseHandle` on the
  UI thread under `g_h_cs` (it can wait for a call still running on the handle). The presence and parcel handles are
  taken under the lock and closed on a thread of their own, and `app_quit_step` names the part of `presence` running
  (connections, telling the workers, workers, parcel, handoff, notes, saving) in the deadline's line.
- **Tools:** `uia_probe hwnd <hex>` scans one window as if nothing covered it; `vim_post front 0x<hwnd>` brings any
  window to the front; `tools/visscan_test.c` (16 checks on drawn pictures) runs in CI; `bubble_preview.c` has stubs for
  `join_threads` and `app_quit_step` (the first commit broke its link).
- **Checked:** every changed file with `-Werror`; `visscan_test` (16), `popup_test` (23); `bubble-preview`, `probe`,
  `check`, `flushprobe`, `loadprobe`, `lateprobe` build; the build quit in 1 s after 90 s up and in under 1 s
  after 5 min (the build before hung after 4 min). Kim tested it live: labels on KakaoTalk's chat rows and sidebar icons, and `Ctrl` + a row's label opened the chat.
  Not checked: a scaled DPI-unaware app (this PC is 96 dpi).

### Twenty animation fixes: the brain in step with the drawings (2026-12-06)

Kim: "suggest 20 improvements for aimon animations, then apply those. do it smart". Measured first: `species_sim`
traces of every shipped form, read by a playback check that learnt two new faults, then fixed in the core (rules in
docs/ANIMATION.md 5.6).

- **Measured before (1 simulated hour per form, the old build):** besides the drags, the window slid under a standing
  drawing (Porong 17 px under `turn`, Cogi 24 px under `turn` and 5 px under `look_around`, Nyamo and Dambi 30-36 px
  in one snap after a drop past the edge); 23-33 sit-and-rise twitches an hour (`sit_down` and `stand_up` within
  300 ms), 2-4 wakes that fell asleep again, 1-3 false starts (`walk_start` then `walk_stop`); `idle_sit` lasted a
  median 2-7 refreshes because every wait stood her up; the brain's 32 routines never showed; a tap on a sleeping or
  lying pet showed nothing; the egg-to-baby evolution never played `egg_hatch`.
- **The twenty:** routines drawn with the nearest clip and a cool-down; state lengths from the drawn clips; the walk
  waits for its drawing; a turn on the spot without a walk; no stop inside `walk_start`; seated waits; no pose undone
  within 1.5 s; seated after a seated gesture, standing after a standing one; a tap drops a waiting gesture and waits a
  third of a second after a fresh sit; the wake goes on to the get-up; blinks, glances and stirs only at the loop's
  seam, at per-form rates; taps answered asleep (a stir) and lying awake (up); a held egg wobbles throughout;
  `egg_hatch` plays in the evolution's out part (`tm_core_evolve_out_ms`); a drop past the edge hops back inside over
  200 ms (`tm_drop_step`); `wake` -> `get_up` only where the drawings meet, measured from the pack (`sp_wake_clip`);
  PC pace scaled by size (`secretary.c` `core_dpi`); and the checks: slides and bounces in
  `tools/aimon_playback_check.py`, a pointer that darts about and rests beside her, a held column and the brain's
  state in `tools/species_sim.c` traces, the hatch timeline in `check_evolve`.
- **Tried and dropped:** a seated `wave` for a tap (Dambi's wave starts 15 % wider than her sitting loop: a pop);
  pacing the walk by the drawn stride (the measured stride was unreliable: overlap 0.2-0.3 between drawings).
- **Measured after:** every form 0 slides and 0 bounces in the release gate (3 h each) and in four more seeds and the
  night/hungry/react ambient (48 form-hours); `idle_sit` median 700-1,300 refreshes; pops none new (Nyamo's
  `wake` -> `get_up` 3.6 % seam is avoided at run time). Tailmon unaffected: `core_sim` (both facings, touch) and
  `away_sim` pass.
- **Started again:** a second start of Aimon shows the "already running" note only; it opened the shortcut list too
  (Kim, the same day: "also remove vim shortcuts list when executing aimon"). The tray menu and the help key still
  open the list.

### Starting faster: Windows' check of a new build, the offline retry (2026-12-06)

Kim: "also improve execution time of aimon. if think needed, add modern loading screen etc. of course use chatgpt if
need any assets".

- **Measured a start (log = 2):** a known exe reads its settings 0.36 s after the start command, runs its message loop
  at 0.55 s, and the server's answer ("this PC holds her", then her arrival) comes at 0.95 s. Nothing there needs a
  loading screen.
- **What is slow is the first start of a new build:** Windows checks a program it has never seen inside
  `CreateProcess`, before any of its code runs. Never-seen copies of the real build took 58-67 s with or without the
  bundled Nyamo pack (2.7 and 18.6 MB alike), 118 s once; a tiny program 0.5 s at 0.04 and 17 MB alike; the same bytes
  again 0.1 s. So it is the program's content, not its size, and a loading screen cannot help: the process does not
  exist yet. Restarting a local build with a kill and a start left her off screen that long (twice today), and the
  self-update's probe gave up after 120 s, which would have failed every update on a slow day.
- **Changes:** `tools/aimon_swap.py` builds, renames the running exe, lets Windows check the new one with `--probe`
  while the old one still shows her, quits the old one (`vim_post quit`) and starts the new one: started 0.6 s after
  the old one quit, after a 118 s check with her on screen. The repo's CLAUDE.md now says to restart that way, never
  with a kill. `update.c` `PROBE_WAIT_MS` 120 s -> 10 min. The presence long poll retries an offline error after 2, 4
  and 8 s, then every 15 s (`TP_RETRY_FIRST_MS`): a start at sign-in often comes before the network, and with a fixed
  15 s she showed up to 15 s after it came up.
- **Not done:** a loading screen (nothing to cover: 1 s when known, and Windows holds an unknown exe before it can draw
  anything); signing the exe, which would likely end the first-start check, needs a certificate (Kim's decision).
- **Checked:** `update.c`, `tailmon_presence.c` with `-Werror`; the swap twice on Kim's PC. Not checked: a start at
  sign-in without network (the retry path was read, not run).

### The repository goes private: updates ready, Actions cost is the blocker (2026-12-06)

Kim: "find a way of setting aimon repo as private, as it's a service i want to release public in the future for
monetization while keeping auto update".
- **Updates were already ready** (the public mirror, "The public release mirror" above): since the release of
  2026-12-05 17:37 UTC the mirror's `Aimon.exe.sha256` and `version.json` were fetched (PCs and phones checking) and
  this repository's copies 0 times, `vim.exe` 0 times: no running device asks this repository any more.
- **Actions minutes:** a private repository draws on the plan's monthly compute allowance (GitHub Free: US$12, about
  2,000 Linux minutes at $0.006; macOS $0.062; artifacts 500 MB; caches 10 GB per repository, separate). Measured over
  the last 28 days: about 2,150 Linux-equivalent minutes a month, so just over. The build job (241 Release runs, ~6.5
  min each) was most of it, and 6 of those minutes were the species animation check.
- **Changes:** `release.yml` (1) builds nothing for a push that changes only `*.md`, `docs/` or `studio/` (55 of 356
  commits in those 28 days; a tag always builds); (2) keeps the animation check's pass in the Actions cache under the
  hash of everything it reads (`assets/species/**`, `tools/aimon_*.py`, `tools/repack_tailmon_z.py` (imported),
  `tools/species_sim.c`, `tailmon_core.[ch]`, `assets/tailmon/handoffs/table.h` (included), this workflow; a third of
  the building commits touched one): the same inputs are not checked again, any change to them runs the full check, so the gate
  is unchanged; (3) the ~170 MB build artifact lives a day and `publish` deletes it once the release and the mirror are
  out (36 of them, 6.2 GB, were alive: 12 times the private allowance). The extension and macOS zips live a day (the
  release holds them). Expected: about US$5.4 a month for this repository. The allowance is shared by every private
  repository of the account: z, hq, digimon and sinjeong-calculator used about $5 a month, so about $10.4 of $12.
- **If the allowance runs out** GitHub stops the runs until the month resets (no payment method on file): releases
  stop, so updates stop. The `me` repo's z usage card GitHub Actions estimates the month from the job timings.
- **Not flipped yet.** December's pace made it clear the allowance cannot carry this repository: z and hq alone spent
  US$1.4-1.5 a day on Dec 4-5 (on course for the whole $12 by about Dec 9), and this repository's CI cost $1.2-3.9 a day
  before the cuts (about 40 % of that after). Going private now would stop the releases, and so the updates, within
  days. It needs Kim's choice: a self-hosted runner on the PCs (free; WSL2 for Linux parity, which needs Kim's admin
  approval once per PC; Android emulator and macOS jobs stay on GitHub) or a paid allowance (GitHub Pro US$4 a month
  gives $18, plus pay-as-you-go above it). The mirror, the clients and the CI cuts are ready either way; the switch
  itself is `gh repo edit kiiwoom8/aimon --visibility private --accept-visibility-change-consequences`, then check a
  release run publishes and the mirror's files answer without a login.

### Aimon Studio: z's Aimon tab (2026-12-06)

Kim: "add Aimon tab on z for professional development where i can create new aimons, view aimons, analyze animations
etc. whether create separate repos for it or not or combine into aimon project, you determine".
- **Where:** in this repository (`studio/`), not a separate one: the studio reads this repository's formats (species.json,
  clips.json, the art APNGs, the packs' `.clips`), so a format change and its studio change land in one commit. z (kiiwoom8/z)
  holds only the loader: its shell reads `studio/studio.html` from GitHub with a read-only fine-grained token kept in z
  (doc `aimon/studio`), caches it, and runs it as a z app (z docs/ARCHITECTURE.md "The Aimon tab"). Not on the VM: z's
  CI install takes a fixed list of files and ~900 MB of art does not belong on a 1 GB VM; GitHub serves every blob by sha,
  which the studio caches forever.
- **Views:** 도감 (lines, forms in evolution order, 출시 / 미리보기 / 제작 중 / 컨셉 from packs.list, clip progress against
  clips.json's stage set, palette, totals), form pages (clips by category, hubs, source sheets, plan, brief, commits),
  분석 (its own APNG decoder; player with onion skin, mirror, pivot, ground line and box; per-drawing metrics measured as
  `tools/aimon_anim_check.py` does, charts with clips.json's limits, a Korean 판정 list, the pack's on-screen timing from
  `<form>.clips` judged on the 60 Hz grid (the art clip's own ms are authoring times the pack build re-times), 비교 for the
  seam between two clips), 새 아이몬 (a brief that becomes a 새 세션 order on a PC with this checkout, the 7-step pipeline),
  and 작업 지시 on any form or clip (the 판정 lines go into the order). A push that changes `studio.html` reloads the open tab.
- **Not checked live:** the token flow against real GitHub (the z smoke test mocks GitHub; `studio/dev.py` emulates it
  from this checkout's HEAD); the 401/403 and truncated-tree paths; the offline second visit.
- **Found by it:** Porong's and Cogi's species.json held their Korean and Japanese names double-encoded (UTF-8 read as
  Windows-1252 and saved again: "ì½”ê¸°" for 코기), and `server/Species.js` copied them. Users never saw it (the names on
  screen come from `server/I18n.js`), but every tool reading species.json did. Fixed both files (16 strings), regenerated
  `server/Species.js` (deployed with the next server deploy; nothing user-facing changes), and `tools/species_server.mjs`
  now fails when a ko name has no Hangul or a ja name no kana or kanji (CI runs it through `tools/pvp_test.mjs`).
- **Fixed (same day):** in z the 분석 and 새 아이몬 links (and every dex tile, form tab and the brand) loaded z itself inside
  the tab: z runs the page as an `about:srcdoc` frame, where `href="#/x"` resolves against z's URL. One click handler now
  routes every `#` link through `location.hash` (a same-document jump in `about:srcdoc`). `dev.py`'s z stub loads the page
  by `srcdoc` like z (with an absolute `api`: `location.origin` is `"null"` there) and `ui_test.py` clicks the links.
- **17 tools (same day;** Kim: "implement at least 10 useful tools for that"**):** 분석 judges the 1x clip file, the one
  `aimon_anim_check.py` judges (the player still shows `@4x`), and adds 전체 검사 (a form or a whole line in one table,
  one order for every failing clip, results cached by blob sha + `CHECK_VER` + limits), four checks measured as the release
  does (반투명 = ghost, 발 번짐 = `aimon_playback_check.py`'s paw blur, 색 이탈 = off-palette against the reference, 기준 높이)
  and 잡티 (studio-only specks), 보기 overlays, 자 · 픽셀, 그림 띠, 내보내기 (PNG, sheet, CSV), 이어 재생 (2-4 clips chained,
  seam numbers per joint; shares the seam math with 비교) and 이전 버전 비교 (`/contents/<path>?ref=`; `dev.py` emulates it).
  On Dambi's walk the page's max ghost, off-palette and paw blur equal Python's (0.0002, 0.0033, 0.1871). 새 아이몬 keeps a
  draft and adds 이름 · ID 검사 (a bad or taken id blocks the order), 색 도우미 (colours from the attached pictures, CIEDE2000
  distance to every line; < 10 flagged, a guess to tune), 크기 비교, 스탯 설계 · 모의 전투 (`server/Battle.js` in the page,
  2,000 seeds at level 15 against every real partner, 40-60 %; the page's 1027 wins against Nyamo equal Node's), species.json
  초안 (validated against `species.schema.json`, attached), 제작량 예상 (1 sheet per clip from ANIMATION.md 8, x1.3 retries
  a guess, 75 images a day) and ChatGPT 작업 JSON (4 concept variants for the me repo's `chatgpt_images.py`, attached).
  Built by two parallel workers in separate worktrees; the merge needed one fix (both defined a `.tbl` class).
  Found on the way: Dambi's partner moves (`hoof_tap`, `ribbon_glow`, `ribbon_wrap`) are not in `Battle.js` `MOVES`, so
  Dambi cannot battle yet (`e.noBattle`, as `pvp_test.mjs` expects); the mock battle uses Nyamo's moves for her and says so.

### The bubble stays open when a change arrives; a letter for each button (2026-12-06)

Kim: "when i edit aimon bubble layout, applying is slow so when i immediately open bubble it's closed which is not a good user
experience. also, let me set shortcuts (a,b,c...) to buttons".

- **Cause:** a layout edited on the web page reached the PC through the presence long poll (`zsync_kick`), a 2 s timer, the
  sync worker's calls and the settings write; the reload that followed (and the settings watcher's second one, after our own
  write) ended in `secretary_config_changed`, which dismissed any open bubble. A bubble opened in those seconds closed under
  the hand, and the new layout showed only the next time.
- **Fix, the wait:** `zsync_kick` (the server says the account's document moved) waits 300 ms instead of 2 s
  (`ZSYNC_KICK_MS`; a change made on this PC still waits 2 s so edits in a row go out together; a kick during a sync is
  remembered as a kick, `g_again_kick`).
- **Fix, the close:** `secretary_config_changed` closes the bubble only when her art or size changes (she moves); otherwise
  `refresh_bubble` draws it again from the settings as they are: `open_bubble` became `build_bubble(keyboard, refresh)`,
  the same card in the same place with the typed filter and the focus kept, new rows and buttons, no opening animation,
  sound or new focus; the window in front is the one remembered at opening (`bubble_front`). The bubble's own writes
  (`bubble_writes`) still keep it open as before.
- **Letters:** a layout word may end in `:k` (`note:m,-feed:f,edit`), one lowercase letter a-z, a letter on one button, never
  on `quick` (`server/Code.js` `bubbleLayout_` refuses anything else; the PC and the page drop a bad or repeated one and keep
  the button). Web: a key box on every row of 설정 → 말풍선 구성 (`e.code`, so a Korean keyboard mode still gives the
  letter; a letter another button has moves here, with 되돌리기), keycaps in the picture of the PC bubble. PC: the button
  draws a keycap (`draw_button`); typing the letter as the FIRST key presses it (`key_action`, `key_up_press` on the key's
  release, `WM_CHAR` skips it so it never enters the filter); once something is in the filter or an IME composition, letters
  filter as before. With an IME on (Korean) the key arrives as `VK_PROCESSKEY`: the scan code names the key, the jamo it
  started is cancelled (`ime_cancel`). A modifier held, or Shift with the letter, types as before. The phone reads past
  `:k` (`PetBubble.layoutOrder`) and has no keyboard use for it. A build from before this treats `note:m` as an unknown
  word, so the button follows in the default order until it updates.
- **Checked:** `pet_settings_test` (121), `i18n_test` (3,480), `shortcuts_test` (66), `api_vm_test` (178); `-Werror` build of
  `secretary.c` and a full `Aimon.exe` build; `tools/bubble_preview.c` renders `layout-keys` and now checks the refresh (22
  checks: new buttons and letters, filter and focus kept, a shorter card, a repeated letter, closed stays closed,
  `key_action`). Not checked live: the keys and the in-place redraw in a real bubble (typing into it would have meant
  injecting input on Kim's PC; the Korean-IME path is from the documented message flow only) and the phone's Java (CI only).

### "GitHub answered 404" on an update: the stamp goes up last (2026-12-06)

Kim: "github answered 404 on update", minutes after two pushes.

- **Cause:** a publish replaces the release's files in no fixed order: softprops uploads in parallel and `gh release upload
  --clobber` (the mirror) deletes and uploads each file in turn, so for 1-9 s `Aimon.exe` is missing while the new
  `Aimon.exe.sha256` is already there (the assets' `updated_at` of one run: stamp 20:12:16, `Aimon.exe` 20:12:17). The relay
  (`web/relay.py`) watches the mirror's stamp once a minute and tells every PC to check at once, and a check Kim started with
  업데이트 확인 reads the stamp first too: a PC that read the new stamp and then asked for `Aimon.exe` in that gap got 404
  (`T_U_GH_STATUS`). The urls answer 200 again seconds later, so it is never there to see afterwards.
- **Fix, the order:** `release.yml` leaves the stamp out of the softprops files and uploads it in its own step after them
  (`Publish the stamp last`); `tools/mirror_release.sh` uploads every `*.sha256` in a second `gh release upload` after the
  other files. A PC (or the relay) that sees the new stamp finds the new `Aimon.exe` already there, on both hosts.
- **Fix, the client:** `update.c` asks for the stamp and for `Aimon.exe` on the host that answered first and then the other,
  and after a 404 from both waits 8 s and asks again, 3 rounds, before reporting it (`UPDATE_RETRY_ROUNDS`); the downloaded file
  is still checked against the stamp's hash, so either host is safe.
- **Checked:** `update.c` with `-Wall -Wextra -Werror`; `bash -n tools/mirror_release.sh`; the workflow parses as YAML. The publish
  job itself only runs in CI: the first push after this shows whether `gh release upload` finds the release (the `gh` call
  has `-R`; the job has `contents: write`). Not testable here: the 404 gap (it lasts seconds) and the retry.

### Art production day 1: new sheets, Cogi attack_light ships (2026-12-06)

Kim: "generate needed images through chatgpt." 14 ChatGPT sheets (Nyamo attack_heavy, guard x2, hit_heavy, faint, victory;
Cogi attack_light, skill x2, guard, stretch, wave), two tabs at a time through the image inbox. Cogi's attack_light passes
the check, the seams and the 3 h replay (worst jump 1.8 %) and is packed (31 clips). The rest is kept as sheets: Nyamo's
five battle sheets sit 36 px (4x) right of the `ready` hub and `place` answers by moving the hubs onto them (so they are not
listed in `art.clips`); Cogi's skill leaves the canvas margin and guard is 14 % too big. Two plan bugs fixed: the grids of
Nyamo attack_heavy and every guard (a 3x2 grid for nine listed poses). Details and the next steps: HANDOFF.md.

### 메모: offline, two lists, the user's order; faster hiding; 아이몬 메뉴 in Aimon's own window (2026-12-07)

Kim: "1. on pc, when i open aimon note, it's not focused on input in default ... 2. ... no internet connection ... temporarily
save locally and when connected, automatically sync that offline note 3. ... aimon disappears when i activate vim navigator,
though the reactions ... is too slow ... same with behaviors such as holding alt+tab 4. ... on pc i can open multiple web.
replace this with own client or something. do it smart", and mid-task: "also let me change sequence of aimon note with drag.
also, individual with current checking notes, it'd be good to have long term memo separately".

- **Focus.** `panel_open` puts the caret in the text field (it opened on the list with no caret, 2026-12-05); Up from the
  field's first line still walks the notes.
- **Offline notes (PC).** The worker's job queue is kept in `<settings>.notes` (`Aimon.notes`, text: one job a line, the
  text in hex; written through a `.tmp` and a rename under `g_file_cs`) and read back at start, so a note made offline
  survives a restart. A new note carries its own id (`n` + 8 hex, `noteAdd`'s new `id`), so a later edit, tick, move or
  delete of it can be queued before the server has it; the server's answer remaps a taken id in the queued jobs. Network
  failures retry for 30 days (was: given up after 20 tries 15 s apart, 5 minutes); only a refusal takes a change back. The head reads
  오프라인 · 이 PC에 보관 중 while jobs wait. **Phone:** `NoteOutbox` (the app's storage) does the same, applied on top of
  the last list (`NoteOutbox.apply`).
- **Two lists and the user's order (server, PC, web, phone).** `k` 0 할 일 (200 characters, a time, ticked) and 1 메모장
  (1,000 characters, no time, never ticked), 50 each; `ord` per list. `noteSet` takes `after` (move after that open note of
  the list, `''` to the top) and `k` (to the other list, last there; the text is checked against the list it ends in). The
  VM store allows the notes document 256 KB (`web/api/store.mjs` `NOTES_VALUE_MAX`; every other value keeps 9 KB), so the
  document cap is 200,000 bytes. PC: tabs in the head (Ctrl+Tab, Ctrl+PgUp / PgDn), drag a note (6 px to start; the card
  lifts with a shadow and the rows ease aside at 15 ms steps; Esc or a lost capture cancels), Alt+Up / Alt+Down, the edit
  bar's 메모장으로 / 할 일로 (`JOB_MOVE`, `JOB_KIND`); `rows_rebuild` waits while a drag is on. Web: the 할 일 / 메모장 control
  (`aimonNoteTab` in localStorage), drag by the handle (pointer events), Alt+Arrow on it, a list that arrives mid-drag
  waits. Phone: tabs and long-press drag in `NoteSheet`. Due cards are for to-dos only.
- **Faster hiding.** `aimon_aware.c` looks at the foreground window every 50 ms (was 500 ms with two looks in a row):
  Windows' switchers (`XamlExplorerHostIslandWindow`, `MultitaskingViewFrame`, `TaskSwitcherWnd`) hide her after 2 looks
  and free her after 1; any other full-screen window after 6 and 3. **Why the hints sent her away:** while the hint layer
  (a window of Aimon's own covering the monitor) is up, `SHQueryUserNotificationState` says QUNS_BUSY, which counted as
  "full screen"; QUNS_BUSY now counts only with no monitor-sized window of this process up (nor within 1.5 s of one) and
  no full-screen foreground window, so the hints, the recorder's frame and the zoom leave her where she is.
- **아이몬 메뉴 in Aimon's own window** (`aimon_web.c`). The menu opened as a Chrome / Edge `--app` window, a new one per
  click (`cd8506a` raised an open one by its title, which breaks when the page's title changes). Now `Aimon.exe --web --lang
  N` is a second process with one window (`AimonWebWindow`) hosting Microsoft Edge WebView2: the main process starts it,
  and the web worker hands it the signed-in address by `WM_COPYDATA` (`0x4E415657`, zeroed after use); a second open
  raises it. Close hides it (reopens at once, the page as left), 10 minutes hidden quits it. The page's own links stay
  in it (`AIMON_WEB_PAGE`, `about:`, `data:`); Google's sign-in pages are never shown: the window asks the main process
  (`WM_APP_WEB_CODE`) for a fresh one-time address, at most every 30 s; any other address and every new window go to the
  default browser. No status bar, no DevTools, Ctrl+W hides; place and size in `HKCU\Software\vim mouse\Web`; the
  dark background before the first paint; follows a DPI change. `WebView2Loader.dll` (x86, 1.0.4370.26, BSD-3, `assets/webview2/`)
  is inside `Aimon.exe` (RCDATA `WEBVIEW2LOADER`) and is written to `%LOCALAPPDATA%\Aimon` on first use; the browser data
  is `%LOCALAPPDATA%\Aimon\WebView2`. A sign-out (`aimon_identity_changed`) quits the window. Without the runtime (and in the
  64-bit build, whose loader is not bundled) it falls back to the `--app` window. `tools/vim_post web` opens it as the tray does.
- **Checked:** `node tools/notes_test.mjs` (two lists, order, `after`, `k`, full lists of the longest notes),
  `tools/api_vm_test.mjs`, `tools/i18n_test.mjs`, `make aware-test`; `make notes-preview` (98 pictures: the tabs, the 메모장
  list and composer, the edit bar's kind button, a lifted drag card); the build with `-Werror`. Live on Kim's PC: the
  panel opens with the caret in the field; the menu opens one window with the page signed in, a second open raises it
  (one web process); she stays on screen through a hint session. Not checked: holding Alt+Tab (it would mean injecting
  keys), the close-to-hide and the 10-minute quit, the drag by hand, the phone's Java (CI only), the 64-bit fallback.

### 메모 on the web page when the lists fill up (2026-12-07)

Kim: "consider the case of increasing notes in aimon web. focus on usability and ui design". With 50 to-dos and 50 메모장 notes
the card drew every note at full height (about 70 px a to-do with its 시간 정하기 line, a 1,000-character note in full), buried
능력치 and 내 아이몬 under some 3,000 px, had no search, kept done to-dos among the open ones, said nothing until the 51st note
was refused, and deleted at one click with no undo.

- **The card stays short** (`server/notes.html`, `NT_FOLD`, `NT_FIND`, `NT_WARN`): 8 open notes and `n개 더 보기` / `접기`
  (never to hide only one or two; per list in `localStorage.aimonNoteMore`; a late to-do below the fold is named on the button;
  a note just added shows and glows anyway); done to-dos under `완료 n개` (closed by default, `aimonNoteDone`) with
  `모두 지우기` and the 3-day rule; a 메모장 note 4 lines until `전체 보기` (shown only when it overflows); a row is one line:
  the tick, the text, a time chip only when set, one 고치기 pencil (quiet until hover on a mouse) and the handle.
- **Finding:** tab counts for both lists; from 8 notes a search box (every word, both lists, the tabs count matches, matches
  marked, the other list's matches one click away); the head's `지난 일 n개` opens 할 일 at the first late to-do.
- **One panel per note** under the row at its full width (inside the text column it clipped the time on a phone): the text
  (to-dos are now editable on the web too), the time and 시간 지우기, 저장 / 취소 (Enter; Ctrl+Enter in a 메모장 note; Esc;
  Korean input's Enter while composing is left alone), 맨 위로, 메모장으로 / 할 일로, 삭제. A save sends only what changed (the
  time compared to the minute, so a time with seconds from a device is not resent and its card not shown again); a redraw
  keeps what is typed. A 메모장 editor fits its text and the row shows only the first line meanwhile.
- **Undo:** tick, delete, 맨 위로 and a move to the other list show 되돌리기 (6 s, Ctrl+Z). A delete hides the row at once and
  is sent when that time is over, when another delete comes, or when the page is hidden. A ticked to-do stays in place for 0.9 s,
  then goes to 완료 and the keyboard goes on with the row that took its place.
- **Full lists:** from 10 short of 50 the composer says `n/50개 썼어요.` (and that done to-dos go in 3 days); at 50 it is disabled
  and says to delete notes.
- **Server:** `noteDel` takes a list of ids (one change, one rate count: 모두 지우기 of 35 done to-dos would have met the
  30-a-minute limit as single calls). A drop places the note next to the row it lands by, so rows folded away between are no
  trouble.
- **Checked:** `node tools/notes_test.mjs` (93, the list delete), `tools/i18n_test.mjs` (20 new rows; now also parses every page
  script), `tools/api_vm_test.mjs` (178). In Chrome against a local API (`startApi` in local mode on a temp store, a signed test
  account, 44 to-dos and 30 메모장 notes): fold and unfold with focus, search and marks, edit and save to the server, Enter /
  Ctrl+Enter / Esc, a redraw while typing, tick in place and undo, delete and undo and the deferred send, two deletes in a row,
  모두 지우기 in one request, 맨 위로 and undo, a move to 할 일 and undo, the late chip, Alt+Down past the fold, an add below the
  fold, a full list, a real mouse drag on the handle; 390 px and 820 px wide. Not checked: a phone's touch drag on this page,
  Korean IME composition (reasoned from `isComposing`), the PC's WebView2 window.

### Reorder 바로가기 by dragging them in the bubble; a letter for 아이몬 메뉴 (2026-12-08)

Kim: "let me change 바로가기 menus sequence with drag on aimon bubble chat directly. also, allow me to set shortcut for aimon
menu button either (currently impossible. leave quit aimon as it is)".

- **The plan of a move** (`secretary.c` `slot_move_plan`, the phone's `ShortcutsActivity.move`): the shortcut goes just before
  (or after) the row it lands on; the filled slots stay the filled ones (a gap stays a gap, the keys 1-9 keep naming places),
  the shortcuts between the two shift by one with their pin and use count, every other slot stays, so the account's merge per
  slot (`zsync.c`) sees only the slots that moved. Pinned rows move among the pinned ones and the others among the others (the
  list is pinned first: crossing would have needed a pin change nobody asked for).
- **PC.** A mouse press on a row that moves 6 px carries it (a finger or a pen: the 500 ms hold first, then a move; the
  hold's menu gives way); the carried row is a lifted card (shadow, outline) that follows the pointer inside its group, the
  others ease aside (`row_shift`, `move_tick` each frame), the list scrolls within 24 px of its edges, and the drop saves.
  `Esc` or a lost capture puts it back; `Alt+Up` / `Alt+Down` (`WM_SYSKEYDOWN`, as in the notes panel) move the focused row.
  A drop saves every slot in one write of `Aimon.ini` and the sync folder copy (`config.c` `secretary_save_slots`; slot by
  slot would write both up to 30 times and leave the copy half moved), moves the pins and counts (`slotmeta_reorder`) and
  reloads with `bubble_writes`, so the bubble stays open and the zsync goes out. A refresh from the account during a carry
  puts the row back first (`move_reset` in `build_bubble`). While letters are typed the rows do not move and the mouse
  scrolls the list as before; otherwise a mouse drag on a row is a carry, not a scroll (the wheel, the keys and a finger
  still scroll).
- **Phone.** `PetBubble`: a long press lifts the row (elevation, outline, 1.02 scale; the scroller lets go of the finger);
  moving carries it (the others slide aside, a tick at each new place, a long list scrolls at its edges); let go without
  moving and 편집 / 고정 / 삭제 open as before. `Host.move` -> `Account.editSlots` with `ShortcutsActivity.move`, which finds
  the two shortcuts by their text, so the retry after another device's write moves the same two. Not while the search narrows
  the list or 실행 취소 is in it.
- **아이몬 메뉴's letter.** The layout word `web:k` (`server/Code.js` `bubbleLayout_`: only with a letter, never `-web`, a
  letter once); its place in the text does not matter, the button stays second to last and shown. PC `bubble_layout` gives it
  as `*web_key` to the 아이몬 메뉴 button (keycap, `key_action`); web: a key box on the locked 아이몬 메뉴 row (`bbKeyBox`,
  `keys.web`, written last by `bbText`), and the PC picture shows its keycap; the phone skips the word (no keyboard). 아이몬
  종료 stays without one, as asked. A build from before this skips `web:k` as an unknown word.
- **Checked:** `tools/bubble_preview.c` (the move plan: before, after, to the top and the end, no-ops, gaps kept; 아이몬 메뉴's
  letter: alone, taken, hidden, repeated, upper case, the button and `key_action`; renders `light-carry`, `dark-carry` and
  `layout-web-key` at 96 and 144 dpi, looked at); `pet_settings_test` (132: `web:k` set, eight refusals), `i18n_test`
  (3,574), `shortcuts_test` (66), `api_vm_test` (178), `notes_test` (93); the page's `bbParse` / `bbText` with `web:k` in node
  (9); `-Werror` builds of `secretary.c`, `config.c` and the preview; `Aimon.exe` built and swapped in. Not checked: the drag by
  hand on the PC (it needs input injected on Kim's PC), the phone's Java (no SDK here: CI builds it), the page in a browser.

### Notices: say what a key switched; the touchpad on by default; mouse mode in a dropdown (2026-12-08)

Kim: "set trackpad on as default for vim unlike the current. in aimon vim, let user get feed from their current settings
so they get no confused. for example, if alt+t pressed, give feedback that they have to alt+t again for turn it on again.
same with capslock on, or other functions. focus on user convenience, liability and no confusion using this service. also,
when i'm selecting options in a box (for example model selection from ai 본부), i cannot move mouse using capslock on. fix
this. along with those, improve it's real usage in a various ways".

- **The touchpad on by default.** `touchpad_off` defaults to 0 and `Alt+T` now turns the touchpad off while vim mouse runs
  (and on again). Settings files are written whole from the template, so every existing one said `touchpad_off = 1`:
  `config_migrate_touchpad` (main.c, once after the first load; never the tests) rewrites a 1 to 0 once and marks it done in
  `HKCU\Software\vim mouse` `TouchpadOnDefault`, so a 1 written later stays. `config_save_value` now rewrites a key's line
  where it stands, under its comment (it used to move it under the section header and leave the comment behind); duplicates
  still go, a missing key still lands after the header. The pointer shows the whole time only while the hotkey has turned
  the touchpad on (`s_hotkey_on`), so the default state hides it after `hide_pointer` ms as before.
- **Notices** (`notice.c`, `notices = 1`): a dark card at the bottom centre of the monitor of the window in front, 112 px
  above the work area's bottom (clear of Windows' touchpad and volume flyouts, which Ctrl+Win+F24 itself shows), with an on /
  off switch or an amber warning dot, a title and a hint whose keys are drawn as key caps, built from the configured hotkeys.
  Fade 110 ms in with an 8 px rise (none with animations off), 1.5-4.5 s hold by length (+1.5 s for a warning), 220 ms
  out; a newer notice replaces the one showing at once. Never activated, `WS_EX_TRANSPARENT`; it shows in screenshots and
  recordings (a user's picture of a confusing moment should show what it said). Ko / en
  / ja rows `T_NC_*`; the lock's Korean texts (the ko column held English) fixed. Sources: the input thread posts mouse mode
  on (a CapsLock tap at its release, the tray; never a held CapsLock), off with the reason (`leave_mouse_mode_why`: CapsLock,
  `i`, `Esc`, a typed key, a key to an open menu, an administrator window), `v`'s drag on and off, and reminders: a key while
  locked (2.5 s apart), a Vim key while paused (CapsLock, Alt + a Vim key, the hint hotkey; 4 s apart; not with the Vim module
  off, a choice for good), `Shift+CapsLock` with `capslock_off` (3 s apart). `notice_state_changed` on `WM_APP_STATE_CHANGED`
  says pause / resume, lock / unlock and the Vim module on / off from any source (hotkey, tray, PC menu, web page), against a
  baseline taken at start. `touchpad.c`: each `Alt+T` (the goal at once; the switch still waits for Alt to come up),
  `NOTICE_TOUCHPAD_NONE` where there is no state to switch (no flip then), `NOTICE_TOUCHPAD_FAIL` when `step` gives up. With
  notices on, the lock's balloon is not shown (since 2026-12-29 the lock has its own standing card).
- **A touch on a touchpad Alt+T turned off** (`raw_follow`): while it is off that way (not `touchpad_off = 1`, where a palm
  is the reason), a message-only window takes the touchpad's raw input (HID page 0x0D, usage 0x05, `RIDEV_INPUTSINK`); a
  touch of 350 ms and 20 reports, no key within 1.5 s (`input_last_key_tick`), at most every 15 s, brings
  `NOTICE_TOUCHPAD_TOUCHED`. Whether Windows still sends reports of a switched-off precision touchpad is not known: if not,
  nothing happens.
- **Mouse mode in a dropdown.** Chrome's `<select>` list is an owned `Chrome_WidgetWin_1` popup, so `popup_open` counts it
  as a menu, and the 2026-12-05 rule sent every typing key there: `j` ended mouse mode and jumped to an option starting with
  j. Now the move keys always steer, and a move key in an open menu, or mouse mode turned on over one (`caps_key_up`), makes
  it `s_menu_steer`: there every mouse-mode key works (`a` picks, `u` / `d` scroll the list) until a click (`a`, `s`, `m`
  clear it, so a menu a right click opens is a new one) or mouse mode ends; unbound keys still go to the menu. `s` then `v`
  still picks "Save image as"; Chrome's link-menu `k` ("Save link as") is a move key now.
- **The pill** says 마우스 / 드래그 (マウス / ドラッグ) in the user's language, in a face that has the letters.
- **Checked:** `tools/notice_preview.c` (new, `mingw32-make notice-preview`): all 21 notices in ko / en / ja at 96 and 144
  dpi, 630 checks (words, drawing, no card cut short, PNG written), the cards looked at (Claude's own look: no Gemini key on
  this PC); `slots_test` (39, 6 new: `config_save_value` in place, duplicates, a commented-out copy, a new key, a new
  section); `shutdown_test` (95); `i18n_test` (3,611); `-Werror` builds with MinGW.org GCC 6.3; `Aimon.exe` swapped in, Kim's
  `Aimon.ini` moved to `touchpad_off = 0` on its own line and Windows reports the touchpad on. `tools/vim_post notice <n>`
  shows one card on the live app (not run here: the session was not allowed to). Not checked: the card on screen, the keys by hand (the hook ignores injected keys), the dropdown in AI 본부,
  the swipe on a switched-off touchpad, mingw-w64 (CI).

### Notices at once: no fade-in, the fonts loaded early, drawn cards kept (2026-12-08)

Kim: "vim user feedback is too slow. make vim 5 times faster". Measured on the notice code itself (a hidden desktop, the
real `notice.c` linked with every module): the UI thread answers in 0.35 ms (median of 400 `WM_NULL`s to the live app),
drawing a card takes 3-7 ms, but the card took 122-165 ms from `notice_show` to full strength (avg of 6 after 1.5 s idle;
max 290 ms with the PC busy): the 110 ms fade-in and 8 px rise ran on a 15 ms timer that Windows fires every 15.6-31 ms.
The first card of a run also loaded GDI+ and the fonts: 35-73 ms, once 1.1 s.

- **No fade-in.** `render` draws the card at full strength in its place while the window is hidden, and `notice_show`
  only shows it (`PH_IN`, the rise and `ease_out` are gone). The fade-out is 120 ms (was 220); the hold is as it was.
- **Kept cards** (`CARDS` = 8, `Card`): a card is keyed by its look, title, hint, the monitor's dpi and room; one seen
  before is only shown with `UpdateLayeredWindow` from its own DIB (the oldest slot goes; the window keeps its own copy of what it
  shows). Words, hotkeys, language and monitor are in the key, so a settings change draws anew.
- **Fonts early** (`notice_warm`, main.c after the start's `notice_state_changed`): 2 s after start the first cards a user
  meets (mouse mode on and off, the touchpad off and on) are drawn and never shown; `g_mouse_on_count` is put back, so the
  first shown mouse cards still name the keys.
- **Pause, lock and the Vim module first:** `WM_APP_STATE_CHANGED` runs `notice_state_changed` before the pet, the tray and
  the touchpad catch up.
- **Result** (same probe): a kept card 1.3-1.5 ms from the call to full strength (max 3.6), a new one 2.6-6.1 ms, the old
  code 122 ms: about 80 times faster, 20 times for a card not drawn before. `tools/notice_preview.c` saves `g_card` (126
  PNGs identical to the drawing before the cache, 630 checks pass); `-Werror` builds of `notice.c` and `main.c` with
  MinGW.org GCC 6.3; the app links. Not checked: the new build in the live app (the session could not quit and restart it;
  it arrives by the self-update), a heavily loaded PC with the cache, mingw-w64 (CI).

### `>` and `<` stay YouTube's on YouTube (2026-12-08)

Kim: "i cannot use > and < for speed change on youtube because of vim. fix this smart". The `> >` / `< <` tab move
swallowed every `>` and `<` outside text fields in a browser, so YouTube's Shift+. / Shift+, (playback speed) never
arrived. New `tab_move_skip` (default `YouTube`): window title parts, `|` between them, any case; where the window in
front has one, `tab_move_key_down` passes `>` and `<` to the page before it asks for the focus. The title is
`GetWindowTextW` on the foreground window (another process's caption: no message sent, safe in the hook); Chrome and Edge
put the active tab's title, with "- YouTube", in it, YouTube Music included. Not by delaying the first `>` and replaying
it: Kim rejected key timing that waits (2026-11-26), and every speed step would lag by `tab_move_tap_ms`.
Checked: `-Werror` builds of `input.c`, `config.c`, `tray.c` with MinGW.org GCC 6.3; the matcher on 8 titles and lists
(spaces, empty parts, Korean title, case). Not checked: the keys by hand on YouTube (the hook ignores injected keys).

### She stays above ordinary windows; a hung run says where it was stuck (2026-12-08)

Kim: "aimon crashes a lot / not appears on desktop 1 currently". Two causes, both seen on the live app.

- **Under ordinary windows with the topmost flag on.** She was running and shown (`IsWindowVisible`, not cloaked, at
  554,723) but 63rd in the z-order, under Chrome (YouTube) and a terminal, with `WS_EX_TOPMOST` still set: Windows had
  put her there (how is not known; a virtual desktop switch is the likeliest, desktops 2 and 3 have no maximized window
  over her spot). `restore_topmost` only looked at the flag and `keep_above_foreign_topmost` only at topmost windows above
  her, so nothing noticed, for good. New `uia_window_sunk` (uia.c): the flag on but a shown window without it, in her
  z-order band, above her. `restore_topmost` lifts her (`HWND_TOPMOST`) and the shown bubble when either is sunk;
  the summon orb's `check` does the same for the orb. Measured on the stuck window from outside before the change:
  `SetWindowPos(HWND_TOPMOST)` moved her from 63rd (33 ordinary windows above) to 14th (none). Inserting a test window
  after an ordinary window clears its flag, and after a band-16 window does nothing: neither makes this state.
- **Hung runs say where.** The run since 03:39 stopped taking messages at about 05:29 and its guard ended it after a
  minute (vim.log: "hung (no message taken for about 60 s), ended after 6612 s"); the hang began as a session's
  `aimon_swap.py` asked it to quit, but no quit line followed, and nothing said where it was. Now the guard reads the
  hung UI thread before ending it (`stuck_where`, new `stuck.c`: registers and 32 KB of stack through ReadProcessMemory,
  return addresses checked against the call instruction before them, names from the exe's symbol table and the DLLs'
  exports), writes `stuck=` into the run record, and the next start logs "main: the hung run's UI thread was at ...".
  release.yml strips debug data only (`--strip-debug`), so a release keeps the names (+~170 KB of 18.6 MB). The guard's line is no
  longer cut at 95 characters (it lost "started Aimon again").
- **The quit deadline starts at the quit request** (`app_quit_begin`: the quit hotkey, the tray's 종료, `WM_DESTROY`), not
  only at `WM_DESTROY`: the farewell runs before it, and a thread stuck there had only the guard's minute. Its line no
  longer waits for the log's lock (`log_unless_locked`, 1 s), which the stuck thread may hold.

Checked: `tools/stuck_test.c` (13 checks: a thread of its own in `WaitForSingleObject` named
`ntdll.dll!NtWaitForSingleObject < KERNELBASE.dll!WaitForSingleObjectEx < ... < stuck_test_waiter < waiter_thread`, a
child process whose exe was renamed to `.old` with another file in its place, a 32-byte buffer, a missing thread; a
`--strip-debug` copy passes too); `-Werror` builds of every changed file with MinGW.org GCC 6.3; the build swapped in.
Not checked: mingw-w64 x86_64 (CI build.yml), a real hang (none since), what put her under the windows.

### 소환 해제: send her away until a 소환 (2026-12-08)

Kim: "add option for desummoning aimon. when desummon, summoning icon appears just like when aimon move to another
device. i think desummoning button would be best to be in bubble chat". The bubble is the right place: it opens on her,
so the button is there exactly while she is on that device, and it sits in 말풍선 구성 like every other button (`dismiss`;
placed, hidden and lettered as the others; a build from before it skips the word).

- **Why not park or an empty owner.** Either leaves her free, and every device takes a free Aimon by itself: the PC on
  its next key (`TP_EV_TOUCH` / `wake`), on start (`first`), on unlock; the phone when its screen turns on and on every
  answer that shows nobody (`claim("first")`). She would be back within seconds (미나미's review, board `cmxe3ndl0`:
  tailmon_presence.c 2092 / 2545, TailmonService 1183 / 615).
- **The server holds the rule** (`API_.dismiss`, docs/SERVER.md "Presence"): only the holder may; `owner` = null, `seq` + 1,
  no `from`, `away` = true, her state and lit time kept. While `away` every `claim` answers unchanged whatever its reason,
  so an old PC or phone build cannot take her either; `renew`, `park`, `send` and `parcelReady` change nothing; `summon`
  (`handTo_`) ends it and she is the summoner's at once, `clear`.
- **Clients.** PC `tailmon_presence_dismiss` and phone `dismissHere` send `dismiss`, teleport her out at once and hide her
  as for a relay summon until the answer (a renew in flight does not bring her back); no relay `gone` (a device in use
  would take her on it). The answer's `away` makes the doc not free (`free_doc`, `free`): not takeable, no show-ahead, no
  `first` / `lease` / `wake` claim. A failed call (offline) shows her again and says so (`T_PR_DISMISS_FAIL`,
  `TOAST_DISMISS_FAIL`). The summon orb shows on every device as when she is elsewhere; a 소환 anywhere ends it.
- **Feedback** (CLAUDE.md: a state the user switches says what is on and how back): the PC's notice `NOTICE_DISMISSED`
  (소환 해제 · 소환 아이콘을 누르면 돌아와요), the phone's toast, the web page's 내 기기 line 소환 해제했어요. 기기를 골라 소환하세요.
- **`tools/android_javac.sh`**: no PC had a Java compiler, so CI was the only check of the phone's code (rows 173, 259:
  "already defined"). It fetches JDK 17, `android.jar` (platform 34) and androidx.core once into
  `%LOCALAPPDATA%\aimon-javac` and compiles every source against stub `R` / `BuildConfig` (javac only: no resources,
  no dex). Paths go to javac as `C:/...` (`cygpath -m`): Git Bash's `/c/...` reached it as `\c\...`, "file not found".
  Since row 275 it compiles the emulator tests too: an interface method added in `src/main` and missing from a test's
  stub failed only on CI.
- `tools/notice_preview.c` gets the `app_quit_begin` stub `tray.o` has needed since the quit deadline moved (it no longer
  linked) and the new notice's name.

**미나미's review (board `cmxe3ndl0` #10-#11), fixed in the next commit.** The apps could not use it: `doPost` refuses a
function `AUTHED_` does not list, and neither `dismiss` nor `park` was (park never was: no park reached the server since
2026-12-02; both are listed now, and `presence_test.mjs` sends every name the PC and the phone call through `doPost`). A
build from before `away` read the away document (no owner) as free and claimed her in a loop, each refusal answered at
once: answers now name the pseudo-owner `away` with a live lease (`presenceOut_`), which every build reads as "on another
device" (the stored document keeps owner null). An answer of the dismiss's own millisecond with a lower seq is old news
now (PC `apply_doc`, phone `apply`), and while the dismiss is queued or on its way nothing shows her (`g_dismissing`,
`dismissing`), not only for the hold's 15 s.

Checked: `tools/presence_test.mjs` (the holder only, ten claims of five reasons from both devices refused, renew, park,
send and a second dismiss change nothing, six hours later still away, `status_` says so, a 소환 from either device ends it
with the state kept, an ordinary hand-over afterwards), `pet_settings_test.mjs` (135), every release Node test,
`i18n_test.mjs` (3628; the log lines are English), `-Werror` builds of the PC with MinGW.org GCC 6.3,
`bubble-preview` (22 checks) and `notice-preview` (660, the new card read), `tools/android_javac.sh` (33 files).
Not checked: mingw-w64 (CI), the phone on a device, the build swapped in on Kim's PC (a running process held
`Aimon.exe.old`, and process inspection was refused; the PC takes the release by itself).

### The phone's menu waits for 다른 앱 위에 표시 (2026-12-08)

Kim: "when show the pet over other apps option is disabled in mobile, aimon and it's summoning icon doesn't appear, though
users can get confused because of this (why aimon not appeared!) so, when this option is disabled, block the aimon menu
access. when access without that option disabled, first let them enable this option. implement this smart."

- **Where.** In the page (`web.html` `renderGate`), not a native screen: the page already reads `AimonApp.state()` every
  second, so it unblocks the moment the permission and the pet are both on, it goes live with a server deploy (an app
  from before this change gets it too: it only needs `canDraw` and `setPet`), and it is translated like the rest. While
  gated, `body.gated` hides the tabs, the coin pill, the boot skeleton, the sign-in card and the menu; one card says that
  neither she nor the summon icon can appear, with steps for Android's screen (Android 11 and later show a list there,
  so the step says to pick 아이몬) and one button. With the permission but the pet off (아이몬 종료), the button is
  아이몬 켜기 and nothing else opens.
- **Smart return.** `askOverlay` now also watches the permission's app op (`watchOverlay`, `AppOpsManager.startWatchingMode`);
  when it turns on (`Settings.canDrawOverlays` trails the op for a moment: looked at up to six times, 250 ms apart) the
  pet goes on and `MainActivity` starts itself again (singleTask: back on top; allowed from the background once the app
  holds the permission). `onResume` asks the page to read the app at once (`appTick`), so there is no second of stale gate.
  A phone with no overlay screen gets the app's own settings page, and a toast if it has neither (it used to crash on
  `ActivityNotFoundException`).
- **Never a dead end.** `canAsk` (state) is false on an Android Go phone (`ActivityManager.isLowRamDevice`), which can
  never grant the permission: no gate there, and the old switch. 설정 → 이 폰's switch is a status row with **끄기** now,
  which asks first (off locks the menu until she is on again) and points to 소환 해제 for hiding her for a while.

Checked: a throwaway Playwright run of the built page under a fake `AimonApp` (ko, en: permission off, pet off, an app
without `canAsk`: gate shown, tabs hidden, the button calls `setPet(true)`, the gate goes within a tick once both are on;
Android Go and signed out: no gate; the English card has no Korean left), `i18n_test.mjs`, `tools/android_javac.sh`.
Not checked: on a phone (the return from Android's screen, OEM settings screens), the emulator tests (CI).

Review fixes (미나미, board #16-#17, the same day): the smart return asked for the notification permission from behind and
then started `MainActivity` again, which closed Android's dialog at once, and nothing asked again, so a new user never got
the notification permission: now the pet goes on (`turnOn`) and the question waits for `onResume`. On Android 15 (13 for
some settings) an APK installed from a browser gets the overlay switch greyed as a restricted setting, which left a gated
menu with no way out: back without the permission, the gate adds that step and **앱 정보 열기** (`state().missed`,
`openAppInfo`). The line when the gate opens said she was on the phone's screen, untrue while she is on a PC or 소환 해제:
"이제 이 폰에 아이몬이 나올 수 있어요". On 소환 해제: the "dismiss on its way" flag could outlive its call (a key or account
change drops the call's answer; the PC's queue drops a command without a key), keeping her hidden until a restart: it is
reset with the hold at those points and lapses after a minute; a dismiss whose answer was lost no longer shows her again
at once with a failure balloon (the server may have taken it): the PC asks (`g_dismiss_check`) and only a presence that
still names this PC brings her back with the balloon. Checked: the gate Playwright run with `missed` (ko, en, an app
without `openAppInfo`), a `-Werror` build, `tools/android_javac.sh`, `presence_test.mjs`, `i18n_test.mjs`.

### 메모 stays on a click elsewhere; a 할 일 takes 1,000 characters (2026-12-08)

Kim: "when taking the note from aimon, don't let the ui disappears when i click outside of the note ui. also, remove 200
char limit of note taking" (AI 본부 협업 board `cmxe4yuo5`, item 7).

- **The PC's panel stays.** It was a flyout: `WM_ACTIVATE` posted `WM_CLOSE` when it went inactive (`g_flyout`, which only
  `tools/notes_preview.c` turned off). Now a click on another window leaves it open, the draft, an edit in progress and
  the list's scroll with it, and above ordinary windows (`secretary_dialog_state(..., TRUE)` on every activation change:
  dropping it to `HWND_NOTOPMOST` would hide it under the window clicked, which reads as the same disappearance, and a
  second 메모 would then close a panel the user cannot see). Esc, its × and a second 메모 still close it. Coming back, the
  focus returns where it was (`g_focus_keep`, saved at `WA_INACTIVE`; the text field when there was none), since the
  panel returns 0 from `WM_ACTIVATE` and `DefWindowProc` never sets it. The time field still closes on its own
  `WM_KILLFOCUS` (a pick left half done is nothing picked).
- **The phone's sheet stays too** (PC and phone in step): a tap beside it only puts the keyboard away; 닫기, Back, a drag
  down or leaving the app close it.
- **No 200-character cap.** First 1,000 (as 메모장; `ff86c4f`), then, after 미나미's review on the board ("1001자에서 다시
  막힙니다": a cap of 1,000 is still a cap), 10,000 for both lists: far past any note (about five pages), so the bound a
  user can meet is the account's notes document (200,000 bytes; about 66,000 Korean characters in all), which refuses with
  its own words (`notes.bytes`) while every client keeps the typed text. Not unlimited, because one request is at most
  64 KB (`smallMax`; ~20,000 Korean characters) and the PC keeps fixed buffers: `NT_MEMO` 10000 makes its static lists
  about 11 MB of address space, touched only as far as notes are there. Server `NOTES_.TEXT` / `MEMO_TEXT` 10000 (the view
  carries `text` beside `memoText`), PC `NT_TEXT` = `NT_MEMO` and the offline file read up to 16 MB (was 4 MB: full lists
  and a full queue of 10,000-character changes come to about 10 MB, and a file over the cap was dropped whole), phone
  `LIMIT_TODO` / `LIMIT_MEMO` 10000 (count from 9900), web `maxlength` from the view. Moving a long 메모 to 할 일 is no
  longer refused. The web page folds any note past 4 lines (전체 보기, to-dos too) and edits a to-do longer than a line in a
  box of several lines (Ctrl+Enter saves there, as in 메모장).
- **A web bug the check found.** With one note's 고치기 panel open, 고치기 on another note opened its panel with the first
  note's typed text (`ntDraw` keeps what is being typed across a redraw, but did not ask whose panel it was), and 저장
  wrote it over the second note. The editor now carries `data-nt-for` and a redraw restores the text only into that
  note's panel.
- `tools/notes_preview.c` gets the `app_quit_begin` stub `tray.o` needs (it no longer linked, as `notice_preview` before
  `4301b12`).

Checked: `node tools/notes_test.mjs` (98: a 10,000-character to-do fits, 10,001 refused, a 300-character 메모 becomes a
to-do, the view's `text`; six notes of 10,000 Korean characters fill the document and the seventh is refused with
`notes.bytes`, changing nothing), `i18n_test`, `api_vm_test`, `pet_settings_test`; `-Werror` builds of `aimon_notes.o`,
`notes-preview` (every state drawn, 0 warnings, and the new `long_text_check`: the field's limit is 10,000, 10,000 Hangul
go in and come back whole, a note and a queued add of that length survive `notes_save` / `notes_load`); a throwaway
Playwright run of the built page with fake notes and no network (a 3,200-character to-do folds to 87 px with 전체 보기, a
short one shows none, the composers take 10,000, the long one edits in a textarea that keeps typing over a redraw, the
next 고치기 shows its own text); `tools/android_javac.sh`; the server deployed (`tools/deploy_server.sh`, live
`server_test.py` PASS) and the live page read back. The build swapped in on this PC (`tools/aimon_swap.py`) and tried
live (a probe that clicked only the panel's empty header, a drag area, and a window of its own, the pointer put back each
time): header clicked, the panel is in front with the caret in its text field; a click on the other window leaves it
open, visible, topmost and above that window; clicked again, the caret is back in the field (`g_focus_keep`); a second
메모 closes it. Not checked: the phone on a device.

### The bubble's buttons move by drag (2026-12-08)

Kim: "also, let users can change button position using drag, just like shortcuts except quit aimon and aimon menu"
(AI 본부 board `cmxe3ndl0`).

- **PC (`secretary.c` `bmove_*`).** A press on a button of 말풍선 구성 and a move of 6 px (a finger or a pen: a 500 ms hold,
  `BMOVE_TIMER`) lifts it out of the grid (the carried row's shadow); it follows the pointer over the buttons that move and
  would land on the place whose middle is nearest its own; the ones it passes slide one place back (`bmove_tick`, the rows'
  easing). Let go, `bubble_move_send` writes the layout with the button moved (`bubble_layout_move`: hidden buttons, letters,
  `-quick` and `web:k` kept), shows it at once (`bubble_moved`, read by `build_bubble` in place of `[secretary] bubble`)
  and, signed in, calls the server (`aimon_bubble_move` -> `bubbleMove`); the answer is saved into `[secretary] bubble`
  (`secretary_bubble_moved`; an answer to an older move changes nothing). Without an account the layout is this PC's own
  and is saved at once. Esc or a lost capture puts it back. **Alt+Left / Alt+Right** move the focused button one place,
  **Alt+Up / Alt+Down** one row (on a row they still move the row). `build_bubble` ends a carry when the buttons change
  under it (a sync, a module); after a move every button eases from where it was drawn (`bmove_settle`).
- **Phone (`PetBubble`).** The buttons are in a box of their own (`renderButtons`); a long press lifts one
  (`liftButton`, its row raised so it is drawn over the others), a move carries it (`trackButton`, a tick at each new
  place) and the release drops it (`dropButton`): `Host.moveButton` puts `moveLayout`'s text into the cached `pet` copy at
  once (so a `putPet` from the quick chips meanwhile sends the new layout, not the old one it read) and calls `bubbleMove`;
  the answer is kept, a failure puts the old text back with a toast (`B_MOVE_FAIL`).
- **Server (`bubbleMove`).** A device sends one move, not a layout: the button goes before (after) another in the layout
  as stored when the call arrives (`bubbleParse_` / `bubbleText_`, web.html's reading), so a 말풍선 구성 edit on the web page
  in the meantime is kept; `AUTHED_` lists it (the lesson of `dismiss`/`park`).
- 아이몬 메뉴 and 아이몬 종료 never move (they are not in the layout; always the last two).

Checked: `tools/pet_settings_test.mjs` (146: the moves keep hidden buttons, letters, `-quick` and `web:k`; back to the
default order writes `''`; a move of `web`, `quit`, `quick`, itself or an unknown id is refused), `tools/presence_test.mjs`
(every device call is routed), `mingw32-make bubble-preview` (124: `bubble_layout_move`, the movable range, the others
settle one place back, 아이몬 종료 stays; a picture of a carried button), the phone's `moveLayout` run against the server's
answers (a throwaway class with the method's text, PASS), `tools/android_javac.sh`, a `-Werror` build. Not checked: a
drag by hand on a PC or a phone.

### 메모: what was typed stays; one key to save on every device; voice (2026-12-08)

Kim: "currently note taking using aimon seems a bit not that convenient but don't know why exactly (especially using that
function with bubble chat). why both on pc and mobile. improve the usability. my goal is to make this service public" and
"it would be better to take note with voice either. if possible, implement this" (board `cmxe3ndl0`). 미나미's audit
(board #4, #6) counted the actions (PC: 메모, Enter, Esc; phone: 메모, send, ×; web: 4) and found why it felt worse than
that: typed text got lost, and the keyboard had no way to save.

- **Why, and what changed.** (1) The web composer cleared its field when the server answered, whatever was in it: the next
  note, typed while the first was in flight, was lost (reproduced by 미나미). It is cleared now only if it still holds
  what was sent (`notes.html`). (2) The phone ended the sheet when the user left the app (home, another app) and kept only a
  new note's draft: a change to a note in progress was lost. It is kept (`noteEdit`, only when its text changed) and comes
  back in the composer (`NoteSheet.resumeEditing`, held until the list is known; a note gone meanwhile leaves its text as a
  new note); 닫기 still lets it go. (The PC's panel closing on a click elsewhere was the same loss; 아윤
  fixed it the same day, `ff86c4f`.) (3) The phone's field was multi-line, so the keyboard showed Enter and no Send: in
  할 일 the action key is Send now, and a hardware keyboard's Enter adds too (`applyInputMode`; 메모장 and a to-do with
  line breaks keep Enter). (4) The web 메모장
  composer had no key to add (Enter is a line break): Ctrl+Enter, as in its 고치기 panel. (5) "Write one and go" took a
  second key on the PC: **Ctrl+Enter** adds and closes the panel (`do_send` returns whether it went to the queue).
  The last list is already remembered on all three (web `aimonNoteTab`, PC `g_tab_saved`, phone `noteTab`).
- **Voice.** Phone: a 🎤 button (the system's emoji, as the bubble's pin) opens the system's speech recognizer
  (`RecognizerIntent`, no permission of our own; the manifest's `<queries>` so Android 11+ finds it) in the app's language
  and puts what it heard at the caret; the sheet stays while the recognizer is in front (`listening`). Web: a mic button
  where the browser has speech recognition (Chrome, Edge), live results after what is typed, a second press stops; not in
  the phone app (its sheet has its own) or the PC's WebView2 window (it names the API but has no service). PC panel: no
  recognizer of our own (SAPI's desktop dictation has no Korean, WinRT's needs a packaged app) and no key injection (the
  keyboard rules: never inject modifiers): its placeholder says **Win+H**, Windows' voice typing, which types into the field.

Checked: a throwaway Playwright run of the built page with `call` stubbed (the text typed meanwhile stays and the sent one is
cleared, in both lists; Enter alone does not add a 메모장 note, Ctrl+Enter does; the mic shows only with speech
recognition, writes "buy milk and eggs" after "buy", stops on a second press, goes when the service is refused, not in the
phone app), `mingw32-make notes-preview` (0 warnings; the placeholder fits), a `-Werror` build, `tools/android_javac.sh`,
`i18n_test.mjs`, `notes_test.mjs`. Not checked: on a phone (the recognizer's screen, the Send key on Gboard / Samsung), Win+H
by hand.

CI's Android build failed on that commit: `NoteSheetTest` gives the sheet an anonymous `NoteSheet.Listener`, which lacked
the two new methods, and `tools/android_javac.sh` compiled only `src/main`. The test's stub has them now, and the test
checks the new behaviour (the mic shows when a recognizer answers; 할 일's action key is Send and 메모장's is not; `heard`
puts the words after the text at the caret; `resumeEditing` brings an edit back with its text, and nothing for a note no
longer there). `android_javac.sh` compiles the emulator tests too (`src/androidTest` with `src/debug`, the variant they run
on, against junit 4.13.2 and the androidx.test libraries of `build.gradle.kts`, fetched once): run on the pushed test file
it fails with CI's error.

The next run (`9d883b5`) failed in the emulator step, and the reason could not be read here: a job's log needs a GitHub
sign-in even in a public repository, while a check run's annotations do not. Read against the code, every new assertion
holds; the step also failed once on `ea2ab27` and passed on the next push with no test change. Since then the failure
branch of that step runs `tools/ci_junit_errors.py`, which turns each failed test (from the JUnit results) and the app's
first `FATAL EXCEPTION` (from the streamed logcat) into an error annotation, or says that neither exists (the emulator or
the runner died). Reading the same code found one gap: `NoteSheet.failed` (a note deleted elsewhere during its edit) ended
the edit without `applyInputMode`, so after a to-do with line breaks Enter stayed a line break in 할 일. That run (`f7a3b00`)
failed too and showed no annotation: the JUnit XML printed before it ends mid-line, so the script now starts on a new line,
and the workflow runs when the script changes. The next run (`535df58`, the same Android code as `f7a3b00`) passed every
emulator test: the two failures were not the code's, and what failed them is unknown.

미나미's review (board #27) found two more, both low. (1) Web: dictation wrote `base + transcript` into the field on every
result, so a note added while it listened came back with the late final result (inviting a second add), and text typed
while it listened was replaced. A send now aborts it, and a result finds the field as dictation last wrote it (`shown`)
or ends dictation and writes nothing. (2) Phone: `onStop` returned at once while the recognizer was in front, so the
draft and the edit were saved only in memory; it saves them on every stop now and skips only the finish, and the
recognizer's answer drops the saved edit. The throwaway browser check became `tools/notes_web_test.py` (19 checks; the
four new ones fail on the page before the fix).

미나미's review of the button drag (board #30) found one medium and three low, all from one premise: each move was its own
call with a snapshot of the layout taken at the drag. Phone (medium): two quick moves that both failed put the first
back (its snapshot was the second's "before"), and the next `putPet` stored that unsaved order. PC: each move started its
own thread, so the server could apply two the other way round and the PC kept an answer that lacked one; an answer that
came while another button was carried was never redrawn; closing the bubble mid-carry left the carry set, so a release
during the close could still send the move. Now both keep the layout the server last confirmed and the moves not
answered yet, in order, send them one at a time (the phone's `net` thread already did; the PC sends the next on each
answer, `bmove_send_first`, at most 8 waiting), and show the confirmed layout with the waiting moves applied, so a
failed move leaves out exactly that move. `secretary_dismiss` calls `bmove_reset` (the lines `build_bubble` had), and
`bmove_drop` always redraws. `tools/bubble_preview.c` checks closing mid-carry and the answers (another move's changes
nothing, a failure sends the next and shows the rest on the confirmed layout, the last ends the wait); it renames
`aimon_bubble_move` to a recorder, since the real one would move a button in this PC's signed-in account. Those checks
use the new state, so they cannot run on the old code. The phone's side is checked by javac only.

### 아이몬 메뉴 no longer freezes her after a local build (2026-12-09)

Kim: "currently aimon stuck on this pc. find the prob and fix".

- **What happened.** The run since 22:16 stopped taking messages at about 03:31, and its guard ended it at 03:32:14
  ("hung (no message taken for about 60 s), ended after 18960 s") and started her again. The guard's line: "the hung
  run's UI thread was at ntdll.dll!NtCreateUserProcess+0xC < KERNELBASE.dll!CreateProcessInternalW+0x2723 < " and nine
  more DLL calls, most of them stale values in CreateProcessInternalW's large frame (`ucrtbase!__stdio_common_vswprintf`
  among them). A session had built a new Aimon.exe at 03:27 with the running file renamed to Aimon.exe.old, and
  `GetModuleFileName` still names Aimon.exe. Two process starts of ours run on the UI thread while Aimon runs:
  `web_client_start` (아이몬 메뉴: `_snwprintf` of the command line, then `CreateProcessW` of Aimon.exe `--web`) and
  `input_stalled` (which logs a line first; there was none). Windows checks an exe it has not seen inside
  `CreateProcess`: that night 177 s (`aimon_swap.py`'s probe), 163 s (an `ls` of a fresh copy), 117 s and 97 s (the web
  start of fresh copies), all longer than the guard's minute. So 아이몬 메뉴 opened after the build froze her until the
  guard ended her. Inferred, not read: the guard's line held no function of ours. Its ten places all went to DLL calls.
  Not the cause: yesterday's `lstrcpynA` change in `aimon_notes.c` (`bf46f7a`), a bounded copy of a note id.
- **The start on its own thread.** `web_client_start` hands the `CreateProcess` to `web_start_thread` and returns.
  `web_worker` (aimon_net.c) waits for that start (up to 5 minutes, `WEB_START_WAIT_MS`) before it asks for the
  one-time code, which lasts 2 minutes (`WEB_CODE_TTL`). After 3 s of waiting it shows a balloon that says Windows is
  checking the new build (`T_N_WEB_WAIT`). `web_client_deliver` waits for the start too, and a start over 3 s is logged
  with its time. `input_stalled` starts its 15 s deadline before its `CreateProcess`, so a fresh build there costs
  15 s, not the guard's minute.
- **The guard's line names our function.** `stuck_where` lists at most 4 DLL calls, then only our exe's ("..." where
  DLL ones were left out), up to 12 calls.

Checked: `-Werror` builds of the changed files and of Aimon.exe (MinGW.org GCC 6.3, 32 bit), swapped in;
`mingw32-make stuck-test` (13 of 13; the child's line now shows `...` between its frames); `i18n_test.mjs`. Live, with
the running build's file renamed and a fresh copy (one byte appended) at Aimon.exe: `vim_post web` (as the tray). The
log said "web: the window's process took 97219 ms to start". Her main window answered 507 of 507 `WM_NULL` pings sent
200 ms apart over those 98 s (slowest 125 ms), and the page arrived in Aimon's own window, not the Chrome fallback.
A first run (117 s) found her UI thread in `GetMessage` during the wait. Not checked: mingw-w64 (CI), the balloon by
eye, `input_stalled` (no stall), the new line on a real hang.

### The phone hides her at once for the keyboard and full screen (2026-12-09)

Kim: "In mobile aimon react to keyboard appearance or full screen (when they fade) slowly rather than immediately. Fix that".

- **Where the time went.** Full screen (`Aware`): the probe window heard the bars at once, but only the 500 ms beat
  looked, and it wanted two looks in a row: 0.5-1 s each way (the PC dropped the same scheme for 50 ms looks in "Faster
  hiding" above; the phone kept it). Keyboard (`KeyboardWatch`): 90 ms of quiet before the fade, 260 ms before the
  return. Then the fade itself (200 ms) and the bounce back (360 ms).
- **Now.** `Aware` decides in the probe's own callbacks (insets on Android 11+, system UI visibility on 10): the bar
  hidden for 100 ms (`FS_IN_MS`, so a bar that blinks while an app starts is not full screen) fades her, the bar back
  shows her at once; the beat only adds and drops the window and catches a missed callback. `KeyboardWatch` reports
  "typing" at once and "done" after 80 ms with the keyboard still down (`DOWN_MS`: two fields in a row keep her
  hidden). Fade 150 ms, bounce 300 ms (`TailmonBrain.TYPE_OUT_MS` / `TYPE_IN_MS`).
- Not the cause: the web page (`server/web.html`) has no `visualViewport` handler, `dvh` or height transition.

Checked: reasoned from source only; Android has no local compiler here, CI builds it and runs `KeyboardTest` (the watch
against the API 34 emulator's keyboard) and `PetTest` (the fade ends within its 260 ms sleep). Not checked: a real phone
(none on adb).

### Alt+- no longer drags sideways beside a window's edge (2026-12-10)

Kim: "on aimon vim, when capslock on, i want to zoom out using alt+- but unlike zoom in, sometimes mouse cursor goes to
left then drag horizontally instead of zooming out."

- **Cause (reasoned, not caught live).** A touch belongs to the window it lands on. Zoom out starts with the fingers at
  the far limit (800 DIP apart), so with the pointer within 400 DIP of its window's edge (a snapped half, a side by
  side layout, a small window) the left finger landed on the neighbour. Windows moved the pointer to that finger and the
  neighbour took one finger closing in as a horizontal drag. Zoom in starts 240 DIP apart, close to the pointer, and the
  touches stay with the window they began in, so it never met it. Mouse mode (Caps Lock) is only where the pointer is
  steered; the key path was checked: `-` in mouse mode and `Alt` + `-` reach the same `zoom_key_down`, a repeat is
  swallowed (`OWN_MOVE`), and the pinch runs on its own thread, so no other binding fires on the press.
- **Now.** `grip_place` lays the fingers out inside the window under the pointer (`WindowFromPoint`, `GA_ROOT`, its
  rectangle cut to the monitor) with the same rules as for the monitor (`grip_place_in`): the axis with more room, the
  far limit shrinking to fit, the middle moving inward only when too tight. A window too small for a pinch, or none,
  falls back to the monitor. `log = 1` says which: "inside the window" or "window too small or unknown".
- **Review fixes (아윤, same day).** (1) The window is the first visible top-level window under the pointer that is not ours,
  found down the z-order from `WindowFromPoint` (`window_under`): in mouse mode (Caps Lock) the MOUSE pill, the pet or the
  hint overlay lies over the pointer, and a box the size of the pill would have fallen back to the monitor, which is exactly
  the owner's case. Click-through (`WS_EX_TRANSPARENT`), cloaked and minimised windows are skipped too. (2) The box is DWM's
  extended frame bounds, not `GetWindowRect`, which includes the invisible resize borders (a finger there grabs the edge).
  (3) The box starts a caption height (40 DIP) lower, so no finger lands on a title bar or a browser's tab strip, and the
  fingers lie side by side whenever that fits a pinch (`need`), above and below only when it does not. `make zoom-test` has
  an "Aimon window" over a window, a narrow tall window (vertical, none in the strip) and the default pid rule.
- Checked: `make zoom-test` (`tools/zoom_geom_test.c`: the layout against synthetic rectangles, and against a window of
  its own found under a point). Not checked: the owner's repro (the pinch is injected touch; it was not run on windows
  that are not ours). If it still happens, set `log = 1` and read `vim.log` for the "zoom: out at" line.

### 메모: Tab from the field into the notes, and typing is saved as it goes (2026-12-10)

Kim: "on aimon notes, auto save typing contents. also, let me select notes using tab and shift+tab from input box which is
currently impossible".

- **Tab (PC panel).** In the field Tab went to the time chips (`focus_tools`), so the notes were reachable only with Up
  from the first line. Now Tab from the field selects the first note (`focus_row(0)`; 메모장 and an empty 할 일 list have
  no note or no chips and fall through as before), in the list Tab is the next note and Shift+Tab the previous, and
  past either end the focus is back in the field; Enter edits, Esc returns (both were there). Shift+Tab from the field is
  still the chips. No tab character is typed (`g_eat_char`), and an IME's Tab arrives as `VK_PROCESSKEY`, so a
  composition is never interrupted. The web page keeps the browser's own Tab order (field, time, mic, 추가, then the notes):
  taking Tab there would lock the keyboard out of the time and mic buttons.
- **Draft (PC).** The new note typed and not sent was kept only in memory (`g_draft`, for the next opening). It is now
  written to the notes file as `draft <hex>` 500 ms after the last keystroke (`NP_TM_DRAFT`, `draft_commit`, also when the
  panel closes) and read back at the start, for the signed-in account only (the file is per account). An edit of a note
  that was typed and not saved is kept too (`edraft <note id> <hex>`; the new note put aside stays in `draft`) and the
  panel opens with that note in edit again; if the note is gone its text becomes the new note when that is empty. Sending,
  Esc on an edit and an emptied field leave none. No note is made from a draft: it is text beside the list.
- **Web page.** `noteText` / `memoText` are kept in `localStorage` (`aimonNoteDraft` / `aimonMemoDraft`) 500 ms after the
  last key and when the page is hidden, restored in an empty field at load, cleared by a sent note (`ntAdded`'s clear).
- **Phone.** `onStop` already kept the draft and the edit; `NoteSheet.Listener.typing()` (default method, 500 ms after the
  last key) now does the same while typing, so a killed process loses at most half a second.
- **Review round (아윤).** Shift+Tab from the field selects the LAST note (both keys from the box); after the last note
  Tab reaches the time chips (PC) or the composer's own controls (web: time, mic, 추가; Shift+Tab before the first note
  goes back to the field), so nothing is out of the keyboard's reach.
- **Draft on every device** (the owner switches devices often). `noteDraft(k, text)` (`server/Notes.js`, the web page's
  `WEB_`, the device API; limit `draft`): ONE draft per account, the one typed last, last write wins, in its own
  document `notedraft` so a pause in typing never bumps `seq` (no device reloads its list for it). The `notes` view
  carries it as `draft` (`{k, text, at, by}` or null). `noteAdd` clears a draft that is the text just added, or a start of
  it written by the same device (a note sent within the 500 ms before its last words went up). Each client keeps
  `synced`, the draft text it last pushed or showed, and takes the account's draft into its field only while the field is
  empty or still holds `synced`, so what is typed here is never overwritten (3-way, no clocks); a sent note counts as
  synced until the server's answer has cleared the draft, so an older draft read first is not put back. PC: `draft_push`
  (the worker, between changes), `draft_pull` (on every view), `dsync` in the notes file; web: `ntDraftSave` /
  `ntDraftPull`; phone: `NoteActivity.pushDraft` / `pullDraft`, `Notes.remoteDraft`. A device learns of a draft when it
  reads the list (opening the panel, the page, the sheet; the PC every minute while its panel is open), not live.
  Edits of existing notes are not synced. **Deploy:** the server part is `server/*.js` on the VM:
  `tools/deploy_server.sh` (offline tests, then `deploy_web.sh` over SSH to the VM). It was not run here (SSH to the VM
  needs the owner's OK); until it is, the clients' `noteDraft` calls fail quietly (an unknown function) and drafts stay
  local; nothing else changes. `tools/notes_test.mjs` (116 checks) covers the server.

Checked: `tools/notes_preview.exe` runs 34 checks on the real panel (Tab / Shift+Tab walk, the ends, Enter, Esc, the
IME key, the empty list, the draft file written only after the pause and gone when emptied, an edit kept through closing
and coming back, a cancelled edit leaving none; they drive the panel with window messages, no keys are injected);
`tools/notes_web_test.py` (52 checks); `tools/android_javac.sh` (PASS); `-Werror`-style build of
`aimon_notes.c` clean. Not checked: a real Korean IME composition (the key arrives as `VK_PROCESSKEY` by Windows'
contract), the phone, and the other device.

### Hints after an Alt+= / Alt+- zoom match the page again (2026-12-10)

Kim: "when zoom in, vim navigator doesn't match to the elements either (after alt+ or -)".

- **Cause (measured by 오아 on a test Chrome, 13 cases: 1.0x to 3.0x, corners, panned, wide, nested, iframe, focus).** After a
  pinch Chrome keeps answering the page's OLD element rects (scale 1) until the page's root is sent to accessibility again.
  A rescan alone, or `SetScrollPercent` to the percent it already has, changes nothing, so the hints rescanned after every
  zoom (`page_acted(PAGE_SCROLL)` has done that since phase 19) still drew at the old places.
- **Fix.** `IUIAutomationScrollItemPattern::ScrollIntoView` (pattern 10017, slot 3) on the page's root Document makes every
  rect right within 1 to 2 px: the call returns at once, the Document's rect changes about 3 ms later, and in all 13 cases
  nothing scrolled and focus and selection stayed. `zoom.c` notes the window the pinch is in (`Grip.win`, the box's own window)
  at the start of each grip and at its end (`uia_note_pinch`: a table of 8 windows with a counter each, so a scan that ran
  mid-pinch, the ahead scan `page_acted` schedules at the key press, cannot use up the note). Every scan of a window
  (`scan_window_uia`, `scan_root_item`, on the scan worker, never the hook or UI thread) runs `pinch_scan` first: a window in the
  table is nudged (`pinch_refresh`: the root Document from `leave_page_document`, its rect, ScrollIntoView, then the rect every
  2 ms until it changes, at most 30 ms) when it was noted since its last scan OR the page is still zoomed (`pinch_zoomed`: the
  Document's rect is larger than the page window's, `page_window_rect`, by more than 4 px), because panning a zoomed page (wheel,
  Alt+j/k) makes every rect stale again and nothing notes it. A window at scale 1 and not noted leaves the table.
- **Review round (오아, live Chrome).** The first version did nothing: `leave_page_document` was given the engine's `cache`, whose
  elements carry no live reference (`AutomationElementMode_None`), so `get_CurrentBoundingRectangle` and `GetCurrentPatternAs`
  returned E_FAIL; with `full_cache` every label is right. Every step that cannot run is now logged with its HRESULT (`log = 1`).
  Loop worry, measured: a nudge raises no SHOW / REORDER / LOCATIONCHANGE event on the page (0, where a DOM change raised 3), so
  nudging on every scan of a zoomed page does not loop through `hint.c`'s rescan.
- **Setting** `pinch_refresh` (1; `config.c` default, parse and template, README). `log = 1` writes "scan: pinch nudge on
  <hwnd>, root changed|unchanged after N ms".
- **Live check:** `tools/uia_probe hwnd <hex> -v -1 -p` notes a pinch on that window before each scan (`uia_note_pinch`), so the
  nudge runs and its log line shows; the same command without `-p` is the before.
- **Checked:** build with `-Wall -Wextra`, `make zoom-test`, and the probes that include `uia.c` / `zoom.c` compile. Not
  checked: live (오아 verifies on Chrome).

### 메모: the text field starts as one line and grows with the text (2026-12-10)

Kim: "when i mean easy to take a note, increasing box size when text gets longer rather than initial big box in aimon.
increase note usability further, especially on mobile".

- **Before.** The PC panel and the phone sheet opened the field at 4 lines (8 in 메모장) the moment it had the caret
  (2026-12-09: "if sight is too shallow too inconvenient"), so a one-line note started in a big empty box. The web page's
  할 일 field was a one-line `<input>` (a long to-do could not be read while written) and its 메모장 field a fixed 2 rows.
- **Now (PC, phone, web).** One line while empty, one more per line of text. The cap stays as 2026-12-09 set it: 5 lines
  (메모장 8) while waiting, about 45 % of the panel / the room above the keyboard while the caret is there, then it
  scrolls. PC: `field_lines_min` is 1 (the line count already came from `EM_GETLINECOUNT`); phone: `applyFieldSize` no
  longer raises `minLines` on focus. Web: both composers are `<textarea class="nt-field" rows="1">` refitted by `ntGrow`
  on every write of `.value` (typed, a draft, a send, dictation) and on a width change (rotation, the tab shown), capped at
  45 % of the screen. The web 고치기 panel opens at the note's own height (`ntGrow`; the `rows` formula went).
- **Phone sheet flow.** One 46 dp button slot beside the field (`applySlot`): the mic while there is nothing to send, the send
  button once there is text or a note is edited (without a recognizer the send button stays, dimmed until there is text).
  The reminder chips show only with text, an edit or a chosen time (`chip`). The title row (N_TITLE, count, 닫기) is hidden
  while the keyboard is up (`applyTitle`: the field has the caret and the sheet's window is under 80 % of the screen); the
  handle and the tabs stay. After dictation the mic stays beside send until the field is emptied (`spoke`, set in `heard()`), so
  a second burst needs no deleting. Web on a touch screen: 16 px text (no focus zoom), 44 px fields and buttons.
- **Web composer on a phone (<= 560 px).** Idle it is one row, 41 px: the field and one button (the mic while the field is empty
  and the browser can listen, else 추가; with text 추가, the mic back only while dictating). The time is a second row only while
  the form has the focus (`:focus-within`, so moving from the field to the time keeps it), text or a time (`ntSlot` sets
  `has-text`, `has-due`, `dictating` on the forms, also when the value is set by a draft, the calendar or a send). Before it was
  three stacked rows with a full-width 추가. `notes_web_test.py` has a `phone` block at 360 px (idle height, the slot in each state).
- **Web on a phone.** The 할 일 field takes the full width with the time and 추가 under it; buttons are 44 px tall on a
  touch screen; 추가 does not take the keyboard down (touch `pointerdown` is not defaulted), so notes can follow each
  other. Enter sends a 할 일 (Shift+Enter is a line break; the touch keyboard's key says 보내기, as the one-line input
  and the phone sheet's Send key did), and 추가 sends too. 메모장 keeps Enter = line break, Ctrl+Enter = send.
- **Checked:** `tools/notes_web_test.py` (a `grow` block: one line, set text of four lines, the cap, cleared, a typed line
  break, Enter sends) and a 390 px screenshot of the composer; `gcc -fsyntax-only -Wall -Werror aimon_notes.c`. Not
  checked: the PC panel and the phone sheet running (no device or build run here).

### 파일 보내기 is her bag: a 소환 carries the file (2026-12-10)

Kim: "in aimon, sendfile works weird. change the mechanism that when i let aimon bag a file, then on pc i summon the aimon still
wearing the bag, then the aimon put the bag down then file transfer succeeds."
- **Cause of "weird":** `parcelReady` handed her to the other device by itself the moment the upload ended; when that device was silent
  the bag just came off and the file landed there without her; a share asked for a device first. Nothing tied the file to a 소환.
- **Now:** the bag is account state (`presence.bag`, docs/SERVER.md "The bag"), not an event. Files go into it, she stays wearing it, and
  whichever device she is summoned to shows her arriving with it, fetches the files after she was seen with it (2.3 s), and only then
  does it come off and the card show. PC `parcel_sync`, phone `parcelSync`: the one place each that puts it on and takes it off.
- **Core:** `tm_core_parcel` phase 3 (worn at once); the bag now survives a leave, an arrival, a drag (it froze in the hang drawing
  before) and a form switch. A form without `bag_on` hops and lives on instead of freezing.
- **Safety:** the VM's bytes are deleted only after `parcelGot` was taken; saved ids are kept on disk (PC `<settings>.parcels`, phone
  pref `pcGot`), so a restart never saves a file twice, and a saved file whose `parcelGot` was lost is told again (the PC never did: the bag
  would have stuck); 404 / 410 from the VM drops the entry, 403 no longer does.
- A share from another app (`ACTION_SEND` / `SEND_MULTIPLE`) first shows the file name(s) with [가방에 넣기] / [취소] before any server call (2026-12-04 lesson: an exported share target must not act without a tap); the bubble's 파일 보내기 stays tap-free after the picker. `parcelReady` stops retrying after 60 minutes or on `auth:` / `no key`; `g_gone` tracks 12 ids so multiple missing files drop together.
- Checked: `parcel_test` (96), `presence_test`, `api_vm_test`, i18n, `species_sim` for all six forms, `-Werror` (GCC 6.3),
  `android_javac.sh`. **Not checked:** a real transfer between a phone and a PC; mingw-w64 (CI).

### Every shipped form's animations checked and repaired (2026-12-10)

Kim: "using aimon tool, fix every aimons' animations". Measured first: Aimon Studio's 전체 검사 and every release gate on the
six shipped forms, then every packed clip by eye. All gates passed and no shipped clip had a Studio error, so what
was wrong is what no gate failed on:

- **Smeared paws, two causes.** (1) `densify()` (the pack's in-betweens) compared a RIFE drawing's paws only with its two
  neighbours, so two slightly soft keys let a smear through; it now also has to meet the clip's crisp 25th percentile,
  the playback check's own rule. (2) `aimon_assemble_clip.py --refine` baked such drawings into the art; the new
  `tools/aimon_drop_smear.py` drops them (both scales, the clip's length kept). Nyamo, Dambi, Damkong, Porong and Cogi
  repacked: the playback check's blurred-paw warnings went from 8 to 0.
- **Ghosted heads (Cogi)** in attack_light, hit_heavy, happy, lie_down, get_up and walk_start: those in-betweens dropped.
- **Motions built but never shipped, now in the packs:** Porong sleep_shift, guard, react_tap, skill (35 clips); Cogi faint
  (its sheet re-keyed: a background box had stayed) and stretch (33 clips).
- **Cogi's run cycle starts on another drawing** (the pose nearest the walk): the jump at walk <-> run 6.5-7.2 % -> 3.2-3.8 %.
- **Tried and dropped:** Porong's run scaled 1.7 % (the head grew past 3 %); Nyamo's happy without its drawing 13 (the body
  jumps 19 px); both waves (the lifted front paw fails the planted-toe check).
- **Not faults:** Porong's "specks" are whisker tips, Nyamo's in hit_light and react_tap are drawn motion lines
  (`tools/aimon_despeck.py` lists specks; look before removing).
- **Left, needs new drawings:** see HANDOFF.md.

### 2026-12-11: 메모, 바로가기 and 알람 are modules (plumbing, PC switches, web pages)

Kim: "set note and shortcuts of aimon into module, which removes note from my aimon menu. also, add alarm module which has useful features."

- 메모 left 내 아이몬 and 바로가기 left 설정: both cards moved, ids unchanged, into the 모듈 tab as pages of their modules (`modOpen` in `web.html`).
- **A switch hides, it never writes.** `notes` and `slots` are untouched by a module going off, on the PC, the phone and the page. With 바로가기 off the PC
  keeps the slots in memory and only shows no rows (`list_shown` in `secretary.c`), so nothing empty is ever synced.
- `zsync.c` reads an older 21-number `modules` record with the four new keys unset, so the account's value wins.
- The alarm page (`server/alarms.html`) asks `alarmParse` through `rpc`, not `call`: a half-typed text is no error to show. A delete reaches the server after
  its undo time, as a note's. An editor sends only what changed.
- **Mistake caught by the picture:** new icons (`alarm`, `link`, `arrow_back`) showed as a stray letter, because the icon font is a subset named in the
  font link. Rule: a new icon goes into `icon_names`; `tools/modules_web_test.py` checks the 모듈 tab's.
- `lockLibrary` (a community change on its way) locked every control of the 모듈 tab; it now locks `#modHome` only, so a note being written is left alone.

### Android: the alarm module, and notes and shortcuts as modules (2026-12-11)

The phone half of 오아's module design (team 협업 cmxija5re; the server `Alarms.js`, the PC and the web page are 시영's and 라다's).
`Alarms`, `AlarmReceiver`, `AlarmRing`, `AlarmActivity` (docs/ANDROID.md "알람"), the bubble item `alarm` after `note`
(`PetBubble.ALARM`, `ITEMS`, `kinds`), the Host switches `noteOn` / `shortcutsOn` / `alarmOn`, the module-off guards in
`NoteActivity`, `ShareActivity` and the service, `MainActivity` sections `note` / `alarm` / `shortcuts` and Back closing a
module page, `TailmonBoot` setting AlarmManager before its pet gate. Manifest: `USE_FULL_SCREEN_INTENT`, `WAKE_LOCK`,
`FOREGROUND_SERVICE_MEDIA_PLAYBACK`, `AlarmActivity` (showWhenLocked, turnScreenOn), `AlarmRing` (mediaPlayback),
`AlarmReceiver` (TIME_SET, TIMEZONE_CHANGED); the Play manifest removes `USE_FULL_SCREEN_INTENT`.

- **Found on the way: the phone's menu items never reached the web page.** `TailmonService.publishMenu` built the `menu`
  object and then published the presence document (`doc`, which it also changed: `doc.put("bat", ...)`) since the battery
  line of `3b23266` (2026-12-04). It publishes `menu` now, with `bat` and `alarmSeq`. Rule: after adding a field to a
  document, read the line that serialises it, not the one that builds it.
- **Checked:** `tools/android_javac.sh` (names and types of all 37 files), `tools/i18n_test.mjs`, `tools/pet_settings_test.mjs`.
  **Not checked:** nothing ran on a device or the emulator: the ring, AlarmManager in Doze, the full-screen intent over the
  lock screen and the foreground-service start from the alarm broadcast are reasoned from the documentation. Test on the
  phone: an alarm 2 minutes ahead with the screen off and the pet off; 끄기 on the PC while it rings; airplane mode, 다시 알림,
  then network back; reboot with an alarm set.
- **Review (지현) found five things that stopped any ring; all fixed:** `setAlarmClock` is an exact alarm and targetSdk 34 needs
  `SCHEDULE_EXACT_ALARM` (<= 32) or `USE_EXACT_ALARM` (33+) or it throws SecurityException, which `schedule` only logged
  (the first comment said no permission was needed: written from memory, not from the API reference); `alarmSeq` was
  published although nothing was set (now 0, and an inexact fallback rings); nothing read the view when the app was open
  with the pet off; `flush` removed index 0 blindly (now by `req`, one flush at a time); a plain read overwrote a local
  snooze while answers waited (a read is now kept and the waiting answers are put onto it again, once each; a first fix that kept no read while any answer waited would have held new alarms back for a day). `AlarmTest` (emulator: the next alarm clock is ours, it rings, 끄기 is kept in the outbox, no
  network: `Alarms.offline`) now fails when the permission is missing. Play build: no `USE_EXACT_ALARM`, `SCHEDULE_EXACT_ALARM`
  without `maxSdkVersion` (오아's decision). Rule: a permission or API-level claim is checked against the reference page, not recalled.
- **CI (2026-12-11):** `AlarmTest` passes on the API 34 emulator: the alarm rings through AlarmManager, the receiver and the
  foreground service. The job still failed, and so did `fe07f48` without any of this: the emulator dies during
  `PairingTest`, about 5 s after the app's WebView opens. Nothing said so, for two reasons: the sparse checkout had no `tools/`,
  so `ci_junit_errors.py` was never there, and the failure's message is empty then, which GitHub drops. Both fixed. The emulator
  runs with `-gpu swangle` now: with `swiftshader_indirect` 8 of 9 runs died that day (a cold boot and a WebView without
  its GPU among them); both runs with `swangle` passed, and one with an older emulator (36.1.9). Few runs: if it dies again, pin the emulator.
- **Lessons:** a ring that depends on the pet service is no alarm: scheduling lives in a manifest receiver and the kept view.
  A notification-only fallback rings when Android refuses the foreground service. `Tx.t` with a ternary inside hides rows
  from `i18n_test`: write `cond ? Tx.t("A") : Tx.t("B")`.

### Android and web: editing alarms on the phone, upcoming notice, never-ending ring, clocks (2026-12-12)

Kim asked for: editing alarms on the phone without 아이몬 메뉴, a notice before an alarm, an alarm that never ends for a sleeper, a stopwatch and a
world clock, and alarms that ring with Aimon closed. Design memo: team cmxix7sf0 (아윤). Server fields `hard`, `pre`, `live`, `clock`
are 지우's (`server/Alarms.js`); this half is `ClockActivity` / `ClockSheet`, `AlarmRing`, `AlarmActivity`, `Alarms` and `server/alarms.html`.

- **S1, the web editor's 알람 방식 and 미리 알림 selects** (not for timers). `pre` shows as "{n}분 전에" (not "{n}분 전": that row is "ago" in English).
  An existing alarm without `pre` shows 30, the server's default; only a changed field is sent, a new alarm sends both.
- **S2, the phone's own alarm sheet** (`ClockActivity`, `ClockSheet`, `ClockAlarms`, `ClockUi`, `Alarms.change/applyLocal/nextRing`). The bubble's 알람
  no longer opens the web page (`TailmonService` `case PetBubble.ALARM`); the sheet has a 웹 link for what it has no control for. Edits are optimistic:
  `ClockActivity` lays the unanswered changes over `Alarms.cached` and takes one off when the server refuses it. `Alarms.Item` now reads `hol`, `hard`,
  `pre`, `at`, `live`, `skip`, `mins` (it ignored them before). No device ran it; `ClockSheetTest` and `tools/android_javac.sh` are its checks.
- **S3, the timer, stopwatch and world clock tabs** (`ClockTimers`, `ClockStopwatch`, `ClockWorld`, `ClockState`, `ClockComposer`). The stopwatch follows the
  contract after the review of b3df7f7: every `clockSet` with `sw` sends `baseSwRev`, a `stored:false` answer is applied again once more (up to 4 tries) on the
  state it carries, and a press that cannot be saved says why. A lap holds the total elapsed at the press (cumulative); the PC and the web page must read it
  the same way (the server only stores the numbers). A rolled-back change still shows the reason and nothing is dropped silently.
- **S4, hard alarms ring until answered** (`Alarms.times`, `AlarmRing`, `AlarmActivity`, `AlarmMission`). The server's `fires` hold only the last hour, so a hard ring
  goes by `live`; a hard fire is not marked handled when it starts, so a ring the system killed (or a reboot) starts again from the plan, and `schedule`
  reads the view every two minutes while one goes. No `auto` / `missed` is ever sent for a hard item. Hard 2 stops only after three sums (stop with
  `mission: 1`); a stop that comes any other way opens the screen. A hard fire over 24 hours old is not started: a local 놓친 알람 per (id, at) and 끄기 in the list.
  Rule kept: starting has a limit, continuing none. Open: one ring at a time, so a second alarm waits while a hard one rings.
- **S5, the upcoming notice** (`Alarms.upcoming/showUpcoming/skipNotice`, `AlarmReceiver`). One wake for the next notice (exact since review fix 2); no notice for timers, `pre` 0 or a 다시 알림
  time; 이번만 건너뛰기 sends `skipNext` with `skipAt` (the server now refuses it as `stale` when the alarm
  moved on, so a late tap cannot skip the wrong ring). `pre` is the only off switch (per alarm); the server default 30 means every alarm gets a notice until set to 끔.
- **밀어서 끄기** (the owner's order, 2026-12-11: "Add slide to turn off alarm either"; `AlarmSlide`, setting `alarm_slide` default 1). The ringing screen's 끄기
  is a slide track (85 % or a fast fling past half; a short drag springs back; only a touch on the knob drags; a button for TalkBack). Hard 2: the slide only
  opens the sums. The notification's 끄기 is unchanged. Setting off = the tap. The setting itself lives on the server, the PC and the web page's 모듈 list.
- **S6, the web page's stopwatch and world clock** (`server/alarms.html`, two cards under the alarm list; `ck*`). Same contract as the phone (`ClockState`): the
  stopwatch is the account's `{on, start, acc, laps}` with `swrev`; a press shows at once, goes out as `clockSet` with `baseSwRev`, a `stored:false` answer is
  applied again on the state it carries (4 tries, the same request id), a refused or lost press is taken back with the next read. Laps are the cumulative
  elapsed time (the list shows each lap's own part and the total). Cities: up to 20, searched by name in the browser's own list of zones (IANA names, shown as the
  city part; `UTC` too), the typed text comes back when the add was lost. The row of 밀어서 끄기 sits under 알람 in 기본 모듈 (default on when the account
  has no value; a small preview of the track, or the plain button when off), for the phone and the PC page alike. `tools/modules_web_test.py` `clocks` is the check.
- **S7, alarms ring before the first unlock after a reboot** (`AlarmBoot`, `LOCKED_BOOT_COMPLETED`). Until the first unlock Android keeps credential storage shut, so the account's prefs and cache threw and nothing was rung. The alarm receiver, ring and activity are `directBootAware`; `AlarmBoot` keeps a copy of the view in device-protected storage (times, labels, `alarm_slide`, language, what rang: no key, no address, no device id) written at every `Alarms.schedule` after an unlock and when the modules or pet change. While locked `Account.prefs` / `cache` return that file, so all alarm code reads and writes the same keys there. Android 15 refuses a `mediaPlayback` service started from a boot broadcast: the boot broadcast only sets AlarmManager (a fire already due is set one second ahead) and the ring starts from that alarm's callback. Locked: no network, no upcoming notice, the system's default alarm tone if the chosen one is not readable yet; the answers (끄기, 다시 알림) wait in the copy and are merged into the account's outbox at the first `schedule` after the unlock. Only `AlarmBootTest` checks it, and it only compiled: nothing ran on a device (a real reboot test is still to do).
- **Review fix 1, 밀어서 끄기 after a hard 2 slide**: the track kept `fired` after a slide that only opened the sums, so when the sums were gone (a lost mission, the ring's time or hard level changed, the screen turned back on) it was dead to touch and TalkBack on a ring that never ends. `AlarmSlide.reset()` runs whenever `refresh()` shows the track, and `AlarmRing`'s poll calls `changed()` when the fire's time or hard level moved. `AlarmSlideTest.aTrackThatReportedWorksAgainAfterReset`; compiled, not run.
- **Review fix 2, the upcoming notice**: (a) it was lost whenever a `schedule` ran between its time and the late wake (`upcoming()` dropped a past notice time and `schedule` cancelled the wake): an unshown notice now stays pending until 30 s before the ring (woken a second ahead; this covers a boot inside the window; an alarm made inside its own window gets its notice at once), and the wake is `setExactAndAllowWhileIdle` when `canScheduleExactAlarms()`; (b) one notification id for all: the notice is posted with the alarm's id as the tag (`alarmsNoticeShown` is a list), its 이번만 건너뛰기 / 열기 intents carry the alarm in their data so they are unique, and a ring takes down only its own alarm's notice (`noticeDone(app, id)`); (c) the notice text is the clock time and the name only (the row `AL_UPCOMING_TEXT` is gone). `AlarmTest` has the cases; compiled, not run.
- **Review fix 3, whose change it is**: `Alarms.change`, `skipNotice`, `flush`, `fetch` and `ClockState`'s queue took the account when the worker ran, so after a sign-out and sign-in an edit could land on the other account and an answer of A be stored in B's cache. Each now captures `Account.current` when queued, sends with `Alarms.call(c, owner, ...)` and stores with `store(c, owner, v)` (`Account.owns` checks key and device, as `storeSlots` checks the device). A `stored: false` answer (`stale`, `mission`) shows as a refusal (`Alarms.notStored`) instead of success; `repeat: true` with no `stored` is none. `AlarmTest.anAnswerBelongsToTheAccountThatAsked`; compiled, not run.
- **Review fix 4, the open clock sheet goes stale**: `ClockActivity` read the clock once in `onCreate`, so a start / lap / stop on the PC never reached an open sheet. It now reads `clock` every 5 s while in front (`clockPoll`; skipped while a press of this phone waits), and again within a second of `onResume`. No wait document carries the clock, so this is the light poll. Compiled, not run.
- **Review fix 5, the web alarm page took the focus**: `alShow` focused `#alarmText` on the PC at open, against the rule that no field focuses itself. Removed; `modules_web_test.py` `clocks` checks that no input is focused after the page opens.

### 2026-12-11: alarms ring on the PC (`aimon_alarm.c`) and what the server decides (`server/Alarms.js`)

- **The server alone computes when an alarm rings** and hands out absolute times, so no device has repeat days, holidays or time zones in it. The PC keeps
  the last list on disk and answers itself first (`apply_done`), then tells the server; a list read while an answer waits gets that answer done to it.
- **A time seen late asks first.** A PC that wakes or starts after the ring would otherwise sound one stopped on the phone an hour ago: over 20 s late it waits for one read (15 s at most).
- **The sound is a loop made in code.** `PlaySoundW` has one voice: a bubble tone would end the alarm, so `bubble_sound` is silent while one rings.
- **The ring's card is put back every second**, because the bubble, the full-screen rule and other cards all hide `note`; other cards wait while it is up.
- Words: "3시 15분 전" is a quarter to three, "10분 전" alone is refused; 오후 12시 10분 전 is 11:50.
- Rule: a time rule is tested with a made clock (`tools/alarm_test.c` replaces `GetTickCount`, the system time and the server). Not heard on a real speaker or woken from a real sleep yet.

### 2026-12-11: zlinks.c review fixes (연우's three PC blockers, and a crash the new test found)

- **A name over 79 units** (`wide()`): `MultiByteToWideChar` into the 80-unit label failed for a longer name and left an empty, dead row. It converts into a 1024-unit buffer and cuts at 79, never between the halves of a surrogate pair.
- **An account switch** (`zlinks_reset`, called from `aimon_identity_changed` with `new_account`): the list on show and the change number (`g_seq`) were the other account's, so a pull "unchanged since A's number" kept A's rows. `g_gen` is bumped; a job carries the generation it was asked in (`Job.gen` -> `Result.gen`), `pull` starts over when `g_seq_gen` is older, and `zlinks_on_done` drops a list of an older generation.
- **A long list** (`pull`): `n` was cut to `ZLINK_MAX` before `cands_free(c, n)`, so the labels and targets of the rest leaked; it frees `total`.
- **A crash in `zlinks_on_done`**: after the list moved to `g_list` (`r->list = NULL`), the final `free_list(r->list, r->n)` walked a NULL list with `n > 0`. `r->n = 0` now. Found by `tools/zlinks_test.c` (`mingw32-make zlinks-test`, 11 checks); nothing was run against a server.

### 2026-12-11: the shortcut list has no limit (`server/Links.js`; server part, clients follow)

Owner's order: an app or a PC program as a shortcut with its icon, each kind visible only on its own device, no 30 items / 8,000 characters, tools for large lists, search, "add this page" on the phone.
- **The list is its own set of server documents** (`links:0..f`, `linkmeta`, `linkuse`, `licon:<id>`), not the `slots` document. `slots` stays, as a view of the first 30 web links
  (8,600 characters at most), so a PC, phone or extension from before this keeps reading and writing it: its `put` is a per-key diff and what it removes goes to the
  trash (30 days), never lost. `slots` is built from nothing the first time and left untouched until a change (a read does not rewrite it).
- **One change is one write.** Buckets (1 MB each), `linkuse`, `linkmeta`, the icons, the derived `slots` and the change number go into ONE `setProperties` call, after the
  bucket sizes and the 8 MB account total are checked (`linkmeta.sizes`), so a refused import leaves nothing behind, not even a new change number (연우, board #59: 5,000 rows
  with 920-character addresses were refused by a 256 KB bucket). `wait` reads a document's seq from the first characters of its text and sends only the seq of these documents.
- **Reads are paged** (`links {since, trash, after, limit}`, 1,500 items a page in id order): a full load of 10,000 items was one 8 MB answer.
- Rule: a server-only list that grows with the user has a size guard per document AND per account, checked before the write, and is written in one batch.
- **Pages and replies are bounded in bytes too** (600 KB: a PC's WinINet reads 1 MiB; 1,500 addresses of 920 characters are several pages; a reply over it says `more: true` and the client reads
  the delta in pages). The derived `slots` is trimmed by its stored bytes (a Korean character is 3; the document may be 9,216) and is written in the same batch and under the same change number
  as the links, also for an old build's put. A put without the base number it read never saw the document: what it does not name stays (연우, board #124).
- **The web editor** (`server/web.html`, 모듈 → 바로가기, `tools/shortcuts_web_test.py`, 39 checks against the real server code in a browser): the list is read in pages and followed by `status.linksSeq`; every change is
  one call under a request id (a lost answer is repeated with the same id, never done twice); search over name, address, folder and Korean initials; kind filter of this device's kinds; nested folders with a way
  bar; five sorts (kept on the page); select many to move or delete; trash (30 days); import of a bookmarks file, JSON or CSV with folders; export; drag or Alt+arrows only in "my order" without a search.
  Rows past 100 are drawn on scroll. The Plus text no longer names a shortcut count. Phone and PC parts follow in their own commits.
- **The PC** (`zlinks.c`, `secretary.c`): the numbered slots (1-30, `zsync.c`, the `slots` document) stay as they were; `zlinks.c` keeps the account's other shortcuts: this PC's `pc` programs and the web links past slot 30 (not in the server's slot map), 300 at most, pinned first, then programs, then the list order. The bubble draws them as rows 31 and up (`row_extra`, `row_label`, `row_target`; `rows[]` is `ROW_MAX` = 30 + 300 long), with the number keys, search, pin, delete and 실행 취소 of the slots; an extra row cannot be dragged (the web editor orders them) and 편집 opens the web editor. The list is read on a worker thread (`links` pages, a restart when the change number moved between pages, a one-item check first) when the timer or a presence wake-up (`linkmeta`, `links:x` in `docs`) says so; a change (add, pin, delete, restore) is one call under a request id, then a forced read, and its answer reaches the UI thread as `WM_APP_ZSYNC_DONE` with `ZLINKS_DONE_WPARAM`. The tray's **프로그램 바로가기 추가...** opens a file picker (`.exe`, `.lnk`) on a thread; the program's icon is cut out of the shell (`SHGetFileInfo`, or the `shell:AppsFolder` item for a store app), made 64 px PNG through GDI+ and sent with `linkIcon`; the bubble's own icons come from the shell on a thread (key `p-<hash of the path>`). A program starts on a worker thread (the UI thread never starts an exe Windows may not have seen) with the program's folder as its working directory, no arguments; the target must be a drive path or `shell:AppsFolder\...`. A program another PC added asks once (`MessageBox`, the answer is kept in `HKCU\Software\vim mouse\Secretary\ProgramOK` by link id) before it starts. 이 페이지 추가 puts the page in the list past slot 30 instead of failing. `tools/bubble_preview.c` draws four extra rows (`light-extra-*`, `zlinks_set_for_test`).
- **연우's #170 fixes** (`server/Links.js`, `server/web.html`): `linkmeta.purgeSeq` is the change number of the last time an item left for good (a purge or the 30-day prune); `links(since)` answers `full: true` when `since` is older, so a device that slept through a purge drops the item (before: an empty delta, the dead shortcut stayed). A request id is kept with the folder it made (`req|folder` in `reqs`), and its repeat names that folder (the import's lost answer used to put a folder's links at the top level). A put without the base number deletes nothing, an explicit empty value included (#147); the web editor asks once before it empties the trash and says when only the first page was listed, and drops only a browser's own root folder from a bookmarks file (`SC_BM_ROOTS`). `links_test` 152, `shortcuts_web_test` 41.
- Not on a PC bubble: search over more than the 300 kept links (the web page and the phone search the whole list); the program icon is the shell's 32 px large icon, scaled to 64.
- **The phone** (`Links.java`, `AppPickActivity`, `AddPageActivity`, `ShortcutsActivity`, `PetBubble`, `TailmonService`): `Links` keeps a file cache of the account's web and app links
  (`files/links-<device>.json`, up to 20,000; `pc` items are never kept) and syncs by `links(since)` in pages; the presence poll's `linkmeta` / `links:0` wakes a sync. The numbered slots 1-30
  stay as they were; the other links are **extra rows** 31+ (apps first, pins first, at most 300 in the bubble; the full list is the web editor's). An extra row is pinned, opened, deleted
  and restored through `Links.*` (`TailmonService` maps the row to its link id with `Links.rowId`), never dragged. **앱 추가** (the Shortcuts screen and the web editor's button through
  `AimonApp.pickApp`) lists the launchable apps with their icons and a search (Korean initials too); a tap adds `kind app`, target = package name, icon = the launcher icon as a 64 px PNG,
  under a request id. An app opens by its launch intent, else its Play page, else the toast 설치된 앱이 아니에요 (an app of another phone shows only as a row that says so). **이 페이지 추가**
  (a bubble item `page`, `PetBubble.PAGE`, `AddPageActivity.start`) adds the address of the page open in the browser: Android offers an app no other way than an **opt-in accessibility
  service** (아윤's order, PLAN section 3): `PageAddressService` subscribes to no event (no `accessibilityEventTypes`), the system shows it only the browsers of `packageNames`
  in `res/xml/aimon_page_service.xml` (checked again in the class), and `read()` looks once, when the button is pressed, for the address bar by its resource id (else the one editable
  text that looks like an address) and returns `https://...`; nothing is kept, logged or sent but that address (`ShareActivity.addWeb`: no limit, the same address twice is refused). It is read
  before any window of ours comes up, and the application windows are searched because her bubble may be the active one. The first press (service off) opens `PageAccessActivity` (what is
  read and what is not, the Android 13 "Allow restricted settings" step for a sideloaded build, 접근성 설정 열기 / 나중에); 나중에 adds the copied address (`AddPageActivity.startClipboard`,
  read in front like `ClipActivity`) and asks again after a week. **The Google Play build has no service** (`src/play/AndroidManifest.xml` removes it, `BuildConfig.PAGE_ACCESS` false): copied
  address and Share → Aimon (`ShareActivity.addWeb`) only. Not run on a device: how each browser names its address bar, and whether Chrome's bar gives the full address or the host only,
  are from memory and need a phone to confirm.
- Not run on a device: all of the phone part (the app list, icons, the extra rows, the clipboard read, the share path); `tools/android_javac.sh` passes (names and types only) and CI builds the APK.
- Not on a device yet: the PC bubble (the file picker, the icons, a program starting, the other-PC question were compiled and drawn in `bubble_preview`, never run live) and the phone are the next commits; checked only by offline node tests (`links_test.mjs`, 142 checks; shortcuts, plus, api_vm adapted) and the web page in a headless browser.
### 2026-12-11: the calendar (`server/Cal.js`), its Google sync (`web/agenda.py` `/agenda/gcal`, `web/api/cal-cycle.mjs`)

- **The server expands repeats and keeps every sync rule**; a client draws a month from `calList` rows and holds no repeat or Google logic. Days and times are
  wall-clock in the document's `tz`, not UTC offsets: a weekly 07:00 stays 07:00 across summer time.
- **Google ids are made from ours** (`am` + id) so a retry after a lost answer cannot double an event; writes are PATCH with `If-Match`, never PUT (a PUT
  drops what Google added: guests, meet links). A 412 drops our etag and the newer edit wins. Switching back to Aimon-only deletes nothing on Google.
- **A 410 sync token rebuilds only the remote snapshot.** Events absent from the fresh full list and unchanged here are deleted here; local events and
  the outbox are never thrown away for a failed or partial answer (`calSyncApply_` changes only what the answer decides).
- **Complex repeats are imported read-only** (`ro`), not flattened: INTERVAL > 1, COUNT, several BYDAY days and edited occurrences would change meaning when written back.
- **Where the glue lives**: the host (`cal-cycle.mjs`) ignores changes it makes itself while applying an answer (otherwise every answer would start another round), and does one
  account at a time (a debounce of 5 s, a tick of 5 min). Rule: test the glue with a stand-in agenda service, the rules with a fake Google (`cal_test.mjs`).
- Only reasoned or run against fakes: no real Google account was used (agenda.py's real Google responses are modelled from the API documentation).
- **The phone's 달력 tab (2026-12-11, `Cal.java`, `CalView.java`, `NoteSheet`, `NoteActivity.browse`, `TailmonService`):** a third tab of the notes sheet, shown while `modules.note_cal` is not 0. The phone draws what `calList` answers (one read for the 6 visible weeks) and holds no repeat or Google rule; the one-line add is `calParse` then `calAdd` with its own request id and an optimistic row, a delete waits 6 s for 실행 취소, the long poll's `cal` document makes the open tab read again. `CalView` is made only when the tab is first shown, because `NoteSheetTest` finds the sheet's one text field by looking for the first `EditText`; `NoteSheet.Listener.browse` is a `default` method for the same reason (its test stub names every method). Google consent: the phone has no in-app agenda connect, so the tab asks `/agenda/connect` (`write: true`), opens the URL in the system browser (NoteActivity stays alive meanwhile) and polls `/agenda/state` (`Cal.watchConnect`); `Relay.call` hides the service's error text behind "HTTP nnn". The undo word is the phone's 실행 취소 (the spec said 되돌리기). No outbox: an offline call shows the refusal and keeps the text. Only reasoned: `tools/android_javac.sh` passes (names and types) and `node tools/i18n_test.mjs` finds every `CAL_*` row used with ko, en and ja; no device ran the layout, the pickers, TalkBack or the consent flow.

### 2026-12-11: the phone's calendar reminders (`CalRemind.java`) and `calFires_` that reaches a long reminder

- **What**: `calList.fires` -> an exact alarm per fire (the next one only, set again after each), a notification (channel `cal_remind`, tap opens the 달력 tab on the day), her card when she is up (`TailmonService.calCards`, the to-do's `showFile` path), re-set on the `cal` change, service start, boot/update, clock change, app open; hourly read and one 90 s before the fire. Off with 메모 or 달력 off.
- **Why it is built so**: the editor promises 알림, and nothing reminded for an Aimon-only event; a reminder must not need the pet (the long poll runs only while she is up), so the alarm and its receiver stand alone, with the list kept in the account's cache. 일정 알림 would announce a Google event a second time: the two share `calKeys` / `agKeys` (start minute + title). A fire more than 30 min late is dropped (Google does not remind for a time already past).
- **Server**: `calFires_` searched starts only up to today+3, so a reminder of 4-28 days was listed only when the start was 3 days away, days after it was due; it now searches `3 + ceil(rem/1440)` days per event (cal_test: 3 new checks).
- **Checked**: `cal_test` 209, `cal_cycle_test` 29, i18n 5043, `android_javac.sh` PASS. Only reasoned: alarms, notification, card and tap on a phone, Doze, the 일정 알림 dedupe.

### 2026-12-11: the PC's 달력 tab (`aimon_cal.c`, hooks in `aimon_notes.c`, `tailmon_presence.c`) and the bounded calendar list

- **What**: a child window `AimonCalPane` over the 메모 panel's body, the same rows as the web and phone: month, day list, one-line add through `calParse`, row editor, delete with 6 s undo (`Ctrl+Z`), sync row (Aimon only / Google through `/agenda/connect {write:true}`). `g_tab` stays 0/1 (to-do, notes); the calendar is `g_cal_tab` with `tab_count()` / `cur_tab()` / `tab_label()`; a saved panel remembers `tab 2`. One worker on `tailmon_call` slot 6 (`TP_PARCEL_SLOTS` 7; the quit aborts it); the `cal` document wakes the tab through `cal_wake()` in `tailmon_presence.c`.
- **Why it is built so**: the UI thread decides, the network never runs there; a change is an overlay (added, edited, hidden row) with ONE request id, replaced by the server's answer and the list after it; a refusal or a lost connection takes it back and puts the typed text back. No offline queue (unlike 메모): the server alone decides repeats, Google and the limits.
- **The list is bounded** (`server/Cal.js` `calView_`, Kim's blockers from 아윤): 4,000 occurrences, 600 KB of rows (whole days), `cut` = the first day not listed; a note is not in its row but once in `notes` by event id (200 KB), a row left out has `nn:1`; each client reads `notes[id]` (`item_read(p, it, notes)` on the PC, `Cal.parse`, web `clRender`) and an edit sends a note only when it changed, so a left-out note is never overwritten.
- **Sync races** (`3ad240d`, `544339f`): see docs/SERVER.md "Sync `google`": tombstones, `If-Match` on every write, 409 newer-wins, own-echo rule, `missing` for lookups that found nothing.
- **Checked**: `tools/notes_preview.c` `cal_tab_check` (0 failed, 0 warnings), `notes_core_test` 128, `mingw32-make` links `Aimon.exe` in a worktree, `-Wall -Wextra -Werror` syntax pass on the touched files (GCC 6.3; no 64-bit compiler here). Only reasoned, never run on a PC: the Google consent flow, editor and delete/undo with a real server, DPI switching, a delete in the undo window lost when the app quits.

### 2026-12-11: the PC's calendar reminder cards (`aimon_calrem.c`)

- **What**: `calList`'s `fires` (`server/Cal.js` `calFires_`: events and reminders in the next 3 days) become her card on the PC at the reminder time: the event's title, "N분 뒤" or "지금", the time (or 종일), button 열기 = the 메모 panel on the 달력 tab at that event's day (`notes_open_day` -> `cal_pane_goto`). New card kind `SECRETARY_CARD_EVENT` (`common.h`), click routed in `secretary.c` beside the alarm's.
- **Built so**: no new thread or connection: `calrem_poll` runs on the notes worker (slot 4, once a minute while she is here and 메모 + 달력 탭 are on and the account is signed in; slot 7 is the clock window's); `calrem_on_timer` (UI thread, from `notes_on_timer`) picks the due fire. Due = reminder time reached and not more than a minute past the start, by the server's clock (`now` of the answer minus this PC's). Nothing shows while another card, the bubble, the 메모 panel or a ringing alarm is up.
- **Once per event + start, across a restart**: the shown keys `id@start` (64, oldest out) are in `<ini>.calrem`; a repeat's next day has a new start and so a new card. The server keeps no flag for events (the to-do due card has `seen`), so the file is the memory; a reminder missed by more than a minute is never announced late.
- **One card with 일정 알림**: both register (start minute, trimmed case-folded title) when they show (`calrem_card_mark`) and skip an event already registered (`calrem_card_seen`, in `tailmon_presence.c` `agenda_ui`). The same event is one card whichever comes first.
- **Checked**: `mingw32-make calrem-test` (`tools/calrem_test.c`, made clock and server answer; 50 checks: parse, timing, once, restart, the two-way dedupe, modules off, 열기), `alarm-test` 122, `notes-preview` links, `Aimon.exe` builds with `-Werror`. Not run on a PC with a real server and a real event.

### 2026-12-11: 캡처, the snipping tool of 화면 녹화: its three module keys and the web page's rows (`Code.js`, `web.html`)

The owner asked for a snipping tool in the screen-record module (rectangle, free, window, entire screen). The `record` switch covers it (off: nothing of it shows or runs).
Keys of `modules`: `snip_hotkey` (default `Ctrl+Alt+S`), `snip_mode` (`rect|free|window|screen`, default `rect`), `snip_save` (default 1), added at the end of `MOD_KEYS` after
`note_cal` (a client that does not know them keeps working; `modulesKeep_` keeps them when an older PC puts the document). The web page's 화면 녹화 card has the 캡처 row
(단축키 on the PC only, 캡처 방식, 파일로도 저장); the phone's list has no 창. Tests: `pet_settings_test.mjs`, `modules_web_test.py` (`snip`), `i18n_test.mjs`.

### 2026-12-11: the PC's screen snipping tool (`snip.c`)

Kim's order (the team board, #319): a snipping tool in the record module, on the PC and the phone (the phone is 슬기's, the server and web page 원영's).

- **What**: `snip_hotkey` (default Ctrl+Alt+S; `input.c` only posts `WM_APP_SNIP_HOTKEY`, so it works while Vim is off), a 캡처 row in the recorder's choice menu and in the tray's 화면 녹화 submenu. It copies the whole virtual desktop (every monitor, negative coordinates, physical pixels) into one picture first, then one topmost overlay shows it dimmed with a toolbar at the top centre of the pointer's monitor: 1 사각형 (drag, live size label), 2 자유형 (lasso, closed on release; outside is transparent in the PNG and white in CF_DIB), 3 창 (the top-level window under the pointer is lit: z-order walk, not minimised, not DWM-cloaked, not a click-through layer, not ours; a click takes it through `PrintWindow(PW_RENDERFULLCONTENT)`, else the frozen crop, e.g. a hung window or an all-black answer), 4 전체 화면 (click or Enter = the monitor under the pointer, Shift = all). Keys 1-4 switch the mode; the start mode is `snip_mode` (`rect|free|window|screen`, synced). `snip_save = 1` keeps the file in `Pictures\Aimon\Aimon <date> <time>.png`, else a temp file is read and deleted.
- **The result**: clipboard (CF_DIB and the registered `PNG` format) and her card `캡처했어요 · Ctrl+V로 붙여넣어요` with 열기 and 폴더, or 폰으로 보내기 and 열기 when 화면 보내기 is on and a phone is paired (`parcel_send_path`; a card holds two actions). With no pet on screen a balloon.
- **Rules it keeps**: it can never trap the owner: Esc (the key message AND a `GetAsyncKeyState` poll every 50 ms, so it works with no keyboard focus; an Esc already down at opening is ignored), right click (also mid-drag), losing focus (only once it had it), a display change, a lock / logoff / disconnect (`WTSRegisterSessionNotification`), the foreground moving to another window, 2 minutes without input, the module switched off, quitting (`snip_shutdown`, before the recorder). A `WM_DPICHANGED` on opening never closes it (it spans monitors of different density). Nothing runs in `kb_proc`; no PNG work on the UI thread (the worker owns the picture, the lasso mask and the files; the UI thread only puts the two blocks on the clipboard); the focus is taken with one empty mouse event, never a key (no modifier injected).
- **Shared, not copied**: `window_frame` and `monitor_rect` (recorder.c) are no longer static; the PNG writer is `snap_argb_png` in aimon_snap.c (GDI+, straight alpha).
- **Keys**: `snip_hotkey`, `snip_mode`, `snip_save` in `[modules]` (`config.c`), `zsync.c` `MOD_KEYS` 30 (27 before; `MOD_KEYS_V7` reads the older base record), server `MODULE_DEFAULTS_` (원영).
- **Not done on purpose**: no notice for the hotkey while the record module is off: the key then passes through to the program in front (taking Ctrl+Alt+S for a module that is off would steal it). The bubble's 화면 녹화 with a fixed `record_mode` (not `ask`) still starts a recording straight away: the 캡처 row exists in the ask menu, the tray submenu and on the hotkey.
- **Checked**: `mingw32-make snip-test` (`tools/snip_test.c`, 113 checks (129 with the previews), 0 failed: lasso mask, DIB, PNG round trip with alpha, the four modes through the overlay's own handlers, worker output, every way out, the card's buttons, balloon without a pet), `snip-preview` PNGs in both themes at 100 % and 150 % read by eye, `-Werror` build, `alarm-test` 167, `calrem-test` 50, `zlinks-test` 11, `slots-test` 39, `i18n_test` 5126. **Not run on a real screen**: the screen copy, `SetForegroundWindow` after the hotkey, `PrintWindow` on a real window, several monitors of different density, the real clipboard and the real Pictures folder.

### 2026-12-11: Google keeps what the calendar cannot show (`Cal.js` `gh`)

A pulled event keeps only 2,000 characters of its note, 200 of its title and one reminder, and every PATCH sent all three: a colour change cut a 3,400
character note and dropped an email reminder or turned the default reminders into a 10-minute popup; switching `google` -> `aimon` -> `google` marked every
item unsent (`gsync = 0`), so the same happened to all of them and an event deleted on Google meanwhile was made again. Now the item keeps `gh` (hashes of title and
note, the `rem`) as of the last agreement and the PATCH leaves out a field that still equals it; the switch marks only items with no Google id or edited since.
Follow-up (연우 #301): when ours is newer the untouched title/note/reminder takes Google's newer value; a note cut to 2,000 is read-only (`nc`, `cal.note_cut`).
Rule: a write to a system that holds more than we show sends only what the user changed. Tests: `cal_test.mjs` "Google keeps what this calendar cannot show".

### 2026-12-11: the web page's 달력 tab (`server/notes.html` `cl*`, `tools/cal_web_test.py`)

- **What**: the 메모 card's third tab (module `note_cal`, row under 메모 in 모듈): month grid, picked day's list (events, then to-dos due that day), one-line add through `calParse` with the picked day
  as base, the 고치기 panel, deletes with 되돌리기 and the repeat choice, the sync row (Google consent through `agendaCall('connect', {write: true})`, the state in words, 다시 연결). `calSeq` in the poll reloads the
  list. Names are `cl*` / `CL_*`: `nt.cal` / `ntCalDraw` is the unrelated due-date mini calendar.
- **Why it is built so**: the page holds no repeat or Google logic (the server expands; rows carry `base`, `first`, `ro`, `gid`); a delete is sent when its 6 s are over (flushed on pagehide), so 되돌리기 never races
  the server; each add has its own request id and event id, so a retry cannot double it; a refused add puts the typed line back; a `calParse` that cannot read a line becomes an all-day event titled with the line,
  as the PC and phone do. A draw while the 고치기 panel is open keeps its caret and typed values (`clRedraw`), and a poll that moves while it is open only marks the list stale.
- **Rules kept**: no font or script from elsewhere; every word has ko/en/ja rows in `server/i18n.html` (`tools/i18n_test.mjs` finds none missing on the web side); the 시작 label became 시작 시각 so the ja row reads right.
- **Checked**: `tools/cal_web_test.py` (offline Chromium, transport and agenda service faked: tab on/off, grid, keys, add and refusal, panel, delete and undo, repeat choice, poll, sync states: 54 checks),
  `notes_web_test.py` (67) and `modules_web_test.py` (102) still pass. Only reasoned: the look on a phone-width screen beyond the 420 px test viewport, a real Google consent and a real sync round.
### 2026-12-11: the PC's 알람 window (`aimon_clock.c`)

- **The bubble's 알람 opens a window of its own** (beside her, like 메모) instead of the web page: one text line adds ("내일 7시 반 기상"), and each row edits in
  place: time and name by a click (an EDIT over the row), seven day circles, 강한 알람, 미리 알림, 다시 알림, the switch, 삭제 with a 되돌리기 bar (the delete is sent after 5 s, so undo sends nothing).
- **Optimistic, from one queue.** Rows are the server's last list with the queued jobs applied (`rows_rebuild`); one worker (`tailmon_call` slot 7) sends the
  jobs in order, each with a request id, and reads `alarms` every 15 s while the window is open. A refusal takes the change back and puts the typed words back with the server's reason; a
  connection that stays down for 60 s does the same. A row still waiting for the server's answer to its add (`PEND_NEW`) cannot be edited; a row with only a change on its way can.
- **Layout is one typed hit list** (`Hit`, rebuilt by `layout()`): paint and mouse both read it, so they cannot disagree.
- **The 타이머 tab** (tabs stand in the header row; the strip shows what exists): six quick chips (1 3 5 10 15 30 minutes, as the phone), a countdown per timer from the
  server's clock (`g_off` = the view's `now` minus this PC's, so a wrong PC clock does not shift it; one tick a second repaints only the list), 취소 (with 되돌리기, like 삭제). A bare number
  in the field is minutes ("20", "7.5"), anything else is words for the server ("20분 라면"). A quick timer is `alarmAdd {alarm:{kind:'timer', mins}}`, no words.
  `ClItem.mins` is a double (a timer may be 90 s). A row the server has not answered shows on the tab where it was typed.
- **The 스톱워치 tab** has no field. The stopwatch is one state `{on, start, acc, laps}` on the server (`clock`, `clockSet`, `swrev`), elapsed = `acc` + (running ? server now - `start` : 0), so the
  phone, the web page and this window show the same time and none of them has to stay open. A press is an action (start / stop / lap / reset) with the server time of the press, worked
  out on the server's latest state (`sw_step`) and sent with `baseSwRev`; `stored:false` means another device pressed first: the same press is worked out once more on the returned state
  (`do_sw`, 3 tries, then 'busy' is said, never a silent drop). The window shows the press at once (queued `CJ_SW`, `g_swv`); the digits repaint every 30 ms only while it runs and the tab is shown
  (`CL_TM_FRAME`). Laps are cumulative times (99 at most; the 100th says why nothing happened), shown newest first with the split, the best one green and the worst red from three laps on.
- **Mistake (2026-12-11, 연우's review): the header's controls could not be pressed, and a switch of account kept the last account's data.** `WM_NCHITTEST` answered `HTCAPTION` for the whole header, where the tabs, the timer's chips and the stopwatch's buttons sit, so a press dragged the window; the tests sent `WM_LBUTTONDOWN` straight to the window and never asked where a real click goes. Rule: `click_at` in `tools/clock_preview.c` asserts `WM_NCHITTEST == HTCLIENT` first, and the caption is only where `hit_at()` finds nothing. `aimon_identity_changed` did not reach the window: A's list showed under B, a change queued under A was sent as B, and A's stopwatch could overwrite B's. Now `clock_identity_changed()` clears the view, queue, refusals, stopwatch and cities and bumps `g_gen`; an answer asked for before it (`g_wgen`) and a refusal of an earlier job are dropped. Rule: a module that keeps the account's data in memory is reset from `aimon_identity_changed`.
- **Another device's change reaches the open window**: `alarm_wake()` (aimon_alarm.c, called when the account's `alarms` document changed) also calls `clock_wake()`, so the window reads the list again at once instead of at its 15 s poll.
- **The 세계 시계 tab** shows this PC's time and the account's cities (`clock.cities`: up to 20 distinct IANA zones, in the user's order, the same list on the phone and the web page). A change is one
  `clockSet {req, cities}` of the whole list with no `baseSwRev` (cities never conflict with the stopwatch; the last write wins), queued like every other change (`CJ_CITIES`: the last queued list is what shows).
  The field is a search: city start first, then id, then the zone's own name in the window's language; a result already in the list is not offered; Enter or a click adds, 삭제 takes one off; a 21st says why not.
  Times come from the PC's clock and Windows' own ICU (`icu.dll`, loaded the way `iana_zone` does: offset of a zone at a moment, the zone list, the names); the day against here and the hours from here are
  worked out from the two offsets. Without `icu.dll` the clocks show `--:--` and the search offers a short list; the cities are kept all the same. The face follows the system's 24-hour setting.
  A list is written only after the first `clock` answer was read (a list written before could drop the others). `tools/clock_preview.c` (`mingw32-make clock-test`) clicks every control and checks the queue; it saves PNGs. Not run against the real server or on a phone.

### 2026-12-13: navigator labels never hide each other (`labelbox.h`, `hint.c`)

Kim: "on aimon navigator, give transparency or implement other method for distinguishing each elements when each labels are
override. i cannot [see] the one behind another". Transparency alone could not help: the fills are already at `opacity`
per pixel (`present_frame`), but a later label's box was drawn over the earlier one's letters in the buffer before that,
so the letters under it were gone, and `labelbox_apart` let a box cover up to a quarter of another (half a letter of a
two-letter label) and gave up after 8 moves. Now `labelbox_covered` counts any shared pixel, `LABEL_PLACE_TRIES` is 16,
and the paint draws every box and outline first, then every label's letters (`LABEL_BOX`, `LABEL_TEXT`): where no room
is left to move a box, both labels' letters still show over the boxes. `labels_apart = 0` still puts every label at its
corner (letters still on top). PC only: the phone has no navigator.

### 2026-12-12: 클립보드 보내기 moves into 메모; the bubble item `clip` is gone (`aimon_notes.c`, `NoteSheet.java`, `secretary.c`, `PetBubble.java`, `server/Code.js`)

Kim: "merge 'transfer the copied clipboard' into note from aimon". The module is unchanged (`clip`, `clip_hotkey`, `clip_link`, the relay message, the parcel for long text and pictures, the received card): only where it is pressed moved. PC: a two-sheets button inside the composer's pill, left of the checklist button (`L.clipb`, `H_CLIPB`; shown while the module is on and signed in, hidden on the 달력 tab) calls `handoff_clip_send`. Phone: a 클립보드 보내기 tool in `NoteSheet`'s tools row (`Listener.canClip` / `sendClip`) starts `ClipActivity` (`NoteActivity.sending` keeps the sheet while it is in front). Removed: `BUBBLE_CLIP` and its bubble item on the PC, `PetBubble.CLIP` / `clipOn` / the `B_CLIP` text (now `NT_CLIP`), the `clip` word of `BUBBLE_ITEMS_` and the page's `BB` / `BB_IDS`. `server/Code.js` `BUBBLE_RETIRED_` accepts `clip` in a layout an older client still sends and drops it, so no stored layout fails. Sharing text to Aimon (the share sheet's 클립보드로) and `clip_hotkey` stay.

### 2026-12-13: 클립보드 보내기 moves into 파일 보내기; the 메모 button is gone (`aimon_parcel.c`, `aimon_notes.c`, `ParcelActivity.java`, `NoteSheet.java`)

Kim: "merge send clipboard into send file". Only where it is pressed moved again, as on 2026-12-12; the `clip` module (`clip_hotkey`, `clip_link`, the relay for short text, the parcel for long text and pictures, the received card, the phone's Share -> 클립보드로 보내기) is unchanged. While the module is on and the account signed in, the bubble's 파일 보내기 opens a card first: empty bag [파일 고르기] [클립보드 보내기], files in the bag [파일 더 담기] [클립보드 보내기] [가방 비우기]; with the module off it is what it was (the file dialog / picker at once, or the two-item bag card). PC: `bag_menu` (`T_PC_PICK`, the clip item `T_MOD_CLIP` calls `handoff_clip_send`); the composer's two-sheets button (`L.clipb`, `H_CLIPB`) is gone. Phone: `ParcelActivity.bagMenu` (`P_PICK`, the clip item `NT_CLIP` starts `ClipActivity`, which takes the focus in its own task, then the card's activity finishes); `NoteSheet`'s clip tool and `NoteActivity.canClip` / `sendClip` are gone. A recreated `ParcelActivity` whose picker was up (`picking`, saved in the instance state) waits for the picker's answer instead of showing the card over it (before, a recreate with files in the bag did). Web page: the module's texts say 파일 보내기. Checked: `-Werror` build (GCC 6.3 here), `handoff-test` 45, `notes-data-test` 74, i18n 5640, `android_javac.sh`, `overflow_web_test.py` 156. Not run: the menus by hand with a phone.

### 2026-12-13: C stays C: the Rust conversion weighed and declined; memory checks in CI instead (`memcheck.yml`, `tools/ci_memcheck.sh`)

Kim: "... convert aimon from c to rust. if anticipated not to have advantage for that, give me the fair reason". Weighed
read-only (윤정; 오아 checked every citation; 협업 board c26fb011d1 #9-#12). No conversion, full or module by module, for now.

- **What Rust would have prevented:** 2 of section 5's 171 rules are memory or lifetime bugs ("Shut down users before
  providers", `4dda943`; the uninitialised `g_file_cs` of a preview). All of HISTORY and 897 commits name 9 of the class
  (also `a69d3db` zlinks NULL list and leak, `a8bbe25` `tone_parse` double free, the 2026-12-05 audit's config.c and
  hint.c bounds, `fb2a7bb` `LONG_MIN`, the phone's JNI paint buffers, `vim_idle` calling itself); none is recorded as a
  crash of a released build. Every stability report had another cause (phase 27's job object, WinINet's 2 connections,
  `CreateProcess` on the UI thread, the sunk topmost window), and a Rust Aimon would have had each.
- **Cost:** 85,221 lines of C and 13,094 of test programs; `tailmon_core.c` is also built into the phone app and CI's
  native sims; the root C files changed by +27,154 / -2,567 lines in the week before; section 6's 102 rows and
  section 5's rules are mostly checked by hand on live apps.
- **Toolchain:** the release is 32-bit MinGW. Rust's `i686-pc-windows-gnu` is Tier 2 since 1.88, without host tools
  since 1.100, without a maintainer, and wants Binutils 2.44 / GCC 14.2 / mingw-w64 12 at least; the PCs build with
  MinGW.org GCC 6.3 and Binutils 2.28. Not measured: a real link of a Rust library with GCC 6.3 (no Rust on the PC).
  Exe size, the time Windows takes to check a new exe and `stuck.c`'s symbol table are not arguments either way.
- **The answer changes when** the opt-in crash line (`aimon_report.c`) shows access violations in our own code on
  released builds, when the release goes 64-bit for another reason (`x86_64-pc-windows-gnu` is Tier 1), or for a new
  self-contained part with untrusted input and no Win32 UI (write that one in Rust from the start).
- **Instead:** two advisory jobs in their own workflow, `memcheck.yml` (continue-on-error; a separate workflow, so a
  release never waits on it), both through `tools/ci_memcheck.sh`, findings as annotations. `sanitize` runs on a push
  to `master` that changes `*.c`, `*.h`, `tools/*.c`, the script, the workflow or `packs.list`, and by hand: it builds
  and runs the native-gcc tests (core, away and species sims, notes, popup, picture scan, handoff) with
  `-fsanitize=address,undefined`. `analyze` runs weekly (Monday 03:23 in Korea) and by hand, never per push (up to
  40 minutes): it compiles every root `*.c` once with mingw-w64's `-fanalyzer` (32 bit), listing by kind and naming
  free / bounds / NULL / uninitialised findings first. A real finding gets its own fix; analyzer noise is listed, not
  fixed. Not in `build.yml`: that one skips `master`, where every change here goes, so the jobs would never have run
  (오아's review).
- Checked: the script's syntax and its reporting against stand-in `gcc` / `make` (a finding, a build failure, a clean
  run). Not run: the jobs themselves (no Linux gcc, sanitizers or `-fanalyzer` on the PC; GCC 6.3 has neither) and no
  YAML parse of the workflow (no parser on the PC); the push that adds them starts the first `sanitize` run, which is
  the check.
- First `sanitize` run (on `f493841`): no AddressSanitizer or UBSan error in any test. LeakSanitizer reported only
  memory the sims still held at exit: the core after `tm_core_destroy` (the phone, the extension and `secretary.c` free
  it after the call; the sims did not) and their pack, pixel and clip buffers (core sim 3 blocks, away sim 21, species
  sim 6 per pack). The three sims now free everything before they return (row 345), so a leak report is a real one.

### 2026-12-13: 지금 끄기 on the upcoming-alarm notice, 되돌리기, the next ring named (`aimon_alarm.c`, `aimon_clock.c`, `Alarms.java`, `TailmonService.java`, `ClockAlarms.java`)

Kim: "implement turn off now when aimon alarm is comming (30m left). when i choose to turn it off with the notification, skip
the day while keeping the schedule. implement it smart". The notice `pre` minutes before a ring (default 30) and its skip
existed since 2026-12-12 (이번만 건너뛰기, `alarmSet {patch:{skipNext:1, skipAt}}`); what changed is how it reads and what it
says after. The server is unchanged: `alarmPatch_` already clears the skip on `skipNext:0` and keeps a one-time alarm's
`at` on `on:1` while it is ahead.

- **The button** is 지금 끄기 (Turn off now / 今すぐオフ) on the PC card, the phone notification and the phone's pet card,
  which had only 열기 before (a tap on the card itself still opens the alarm page).
- **What it did** is said once the server took it, never before: a repeating alarm "<time> <name> 알람을 껐어요" with
  "다음 알람: 내일 21:00" (오늘, 내일, the weekday, M/D a week or more on: the first fire after the skipped one in the answered
  view); a one-time alarm is switched off (`on:0`) and says so ("한 번만 울리는 알람이라 꺼 두었어요"). `stored:false` (that ring
  was no longer the next) keeps its old wording.
- **되돌리기** on that card and notification sends `skipNext:0` (repeating) or `on:1` (one-time). It is offered only while the
  ring is more than 30 s ahead (the PC card shows it above 33 s and closes 30 s before the ring), so it never does nothing.
  PC: jobs `unskip` / `reon` in the `.alarms` queue, so it survives no network and a restart; phone:
  `AlarmReceiver.UNSKIP` on a `goAsync` thread, refused at 30 s or less (`UNSKIP_LATE_MS`).
- **The lists** show the left-out ring: the PC 알람 window "· 다음 한 번 꺼짐" with a 되돌리기 chip (`H_SKIP`, `PM_UNSKIP`),
  the phone's `ClockAlarms` the same; the web page had 다음 한 번 건너뜀 / 건너뛰기 취소 already.
- **Turned off elsewhere**: the PC's card closes when its ring leaves the alarm's `fires` (`alarm_step`,
  `secretary_pre_card_hide`); the phone already dropped its notification and pet card that way.
- **Mistake (Makefile)**: `BUBBLE_PREVIEW_OBJS` was defined below the alarm, calrem, snip and zlinks test rules. make expands a
  rule's prerequisites as it reads it, so those tests had no object prerequisites, and `make -j` linked `alarm_test` with
  the old `aimon_alarm.o` against the new text table: it crashed in `ring_sub` while the worker's clean build passed.
  `Aimon.exe` was not affected (its link waits for every object). Moved to the top; rule in section 5.
- **Checks**: PC `alarm-test` 221/0, `clock-test` 325/0 (with its overlap check), `alarm-sched-test` PASS, i18n 5661,
  a `-Werror` rebuild of the changed files, `aimon_swap.py`; phone `android_javac.sh` PASS (77 files, 20 tests). Not run: a
  real ring on either device, the card at the largest text size, the phone build on a device; the server side is reasoned
  from `alarmPatch_`.

### 2026-12-14: no Google Calendar connection: the 달력's Google sync and the 일정 알림 module are gone (server, web page, VM, PC, phone)

Kim: "on aimon note, i cannot connect to google". The cause: the VM never had a Google OAuth client for the calendar
(`/agenda/state` answered `configured:false`), so 구글 연결 could not start. Asked whether to create one in the Cloud project, Kim:
"this is a public service planned. if there's no way, just remove the function". There is no way on this host:

- **Calendar access is a sensitive scope.** A public app with it needs Google's brand verification (2-3 business days) and
  sensitive-scope verification (about 10 business days)
  ([sensitive-scope verification](https://developers.google.com/identity/protocols/oauth2/production-readiness/sensitive-scope-verification),
  updated 2026-11-18; [FAQ](https://support.google.com/cloud/answer/13463817)). Unverified, a published app shows the unverified-app
  screen and has a lifetime cap of 100 users per project.
- **Verification needs a domain we own**: the home page, the privacy policy and the redirect URI on a domain verified in Search
  Console ([brand verification](https://support.google.com/cloud/answer/13464321),
  [policy compliance](https://developers.google.com/identity/protocols/oauth2/production-readiness/policy-compliance)).
  `sslip.io` is not on the Public Suffix List (checked 2026-12-14), so the domain to verify would be sslip.io itself.

**What went** (one change on every surface): the 달력's Aimon만 / 구글 캘린더 switch, 구글 연결 and its status line, the G on events,
Ctrl+G (PC), the read-only repeats imported from Google (`ro`, 84d2010); the 일정 알림 module (`calendar`, `calendar_lead`: a card before the
next Google Calendar event) with its web row, PC tray item and phone poll; the one-card rule shared by 일정 알림 and the 달력 reminders
(`calrem_card_seen` / `_mark`, `CalRemind`); the server's sync plan (`Cal.js`), `web/api/cal-cycle.mjs`, `/agenda/gcal`,
`/agenda/state`, `/agenda/connect` and `/agenda/events` (`web/agenda.py` is weather and ping now), `tools/cal_cycle_test.mjs`; the
PC's Google icon drawing (`aimon_draw_icon`, `aimon_google_icons.h`, `tools/google_icons_h.py`) and the phone's (`GoogleIcon`,
`SyncSwitch`, the three drawables). The privacy pages and the welcome text no longer list schedule alerts.

**What stays**: the 달력's own events, repeats, reminders and device sync; Google *sign-in* (`web/login.html`, non-sensitive scopes);
날씨 기분 (`/agenda/weather`, `/agenda/ping`); the web page's Google icons (`server/gicons.html`) on sign-in and Keep.

**Old builds keep working**: a `modules` write carrying a `calendar*` key stores the other keys and drops it (`moduleGone_`); a
stored `sync: 'google'` reads as Aimon only and old Google fields fall away on the next write; an old build's `calSync` is answered
as a no-op (it only sets `tz`); its `/agenda/*` calendar calls get a 404 and it shows no card. The PC reads a `[modules]` base
record written with the two calendar numbers at 8 and 9 (`MOD_KEYS_V9` and the older counts, `parse_old_mods`); `config.c` drops
`calendar*` keys from an old settings file without a warning. No deploy step deletes data on the VM (docs/SERVER.md "Modules").

To bring it back: a domain of our own for the web page and the API, verified in Search Console, then brand and sensitive-scope
verification before the switch shows to anyone but test users.

- **Checks**: server `cal_test` 115, `pet_settings_test` 212, `notes_test` 188, `api_vm_test` 178, `agenda_test` ALL OK,
  `cal_web_test` 49, `modules_web_test` 145, `notes_web_test` 67, i18n 5497, `build_web.py`; PC `aimon_swap.py` (GCC 6.3, no warning),
  `calrem_test` 44, `clock-test` 325, `notes-preview` 0 failed, `notice-preview` 930, the alarm, slots, handoff, snap, lock,
  zlinks and shutdown tests; phone `android_javac.sh` PASS (75 files, 20 tests). Not run: the PC's reading of an old base record and
  an old settings file (read through only), a phone build on a device, an old build against the new server.

### 2026-12-14: 오늘 끄기: every alarm quiet until the next 0:00 (`server/Alarms.js`, `aimon_alarm.c`, `aimon_clock.c`, `server/alarms.html`, `Alarms.java`, `ClockAlarms.java`)

Kim: "add turn off for today in aimon alarm on both notification and its core. keep the current turn off alarm with bubble
chat. it's also good. when turned off for today, of course notification and the core should be applied either". 지금 끄기
(one ring, the repeat stays) is unchanged; 오늘 끄기 sits beside it and switches the whole account's alarms off for the
rest of the local day.

- **One state, on the server**: the `alarms` document holds windows `off: [{from, until}]`; `alarmOff {req, on:1}` opens
  one from now to the next 0:00 in the zone the call sends (`alarmDay_` + `alarmMs_`; not stored as the account's zone, as an
  edit's is, so a phone on a trip moves no alarm: review finding), `on:0` (다시 켜기)
  ends the open one now. `alarmFires_` and `alarmLive_` leave out every `alarm` fire inside a window (timers ring), so the
  ring schedule, the upcoming notice and the cards of every device go quiet with no rule of their own, and 0:00 needs no
  write and no device awake. The view's `off` is the open window's end (0 = none).
- **Why windows, not one flag**: a single `{from, until}` stretched by a second 오늘 끄기 would also cover a hard alarm that
  rang between 다시 켜기 and it, and `alarmLive_` would drop that ring from under the ringing device. Each window covers
  only its own span. A window stays an hour past its end (as long as a late fire is listed); when a write drops it, every
  alarm's `since` takes its end, so a hard alarm's `live` (no time limit) never brings back a silenced ring (a mutation test
  removing that step fails). At most 8 windows.
- **Phone**: the upcoming notification and the pet card have 오늘 끄기 beside 지금 끄기 (only while the ring is today and
  alarms are on, `Alarms.offAllowed`); `AlarmReceiver` `OFF` / `ON` on a `goAsync` thread call `Alarms.offToday`; the
  answer says "오늘은 알람이 모두 꺼졌어요 · 0:00에 다시 울려요" with 되돌리기. The 알람 sheet has a 오늘 끄기 chip and, while it
  is on, the bar "오늘은 알람이 꺼져 있어요 · 0:00에 다시 켜져요" with 다시 켜기.
- **PC**: the upcoming card has 오늘 끄기 beside 지금 끄기 (a second card button, `secretary.c` `button2`), only for a ring before
  the next local 0:00; it queues an `offday` job (`onday` for 다시 켜기) in the `.alarms` queue, so it survives no network and a
  restart, and applies it at once (the day's alarm fires leave the PC's copy until the server's answer). A queued `offday`
  whose day ended while it waited is refused, never sent, so it cannot switch the next day off. The answer card says
  "모든 알람을 오늘 껐어요 · 0:00에 다시 울려요" with 되돌리기. The 알람 window has a 오늘 끄기 chip and, while it is on, the bar
  "오늘은 알람이 꺼져 있어요 · 0:00에 다시 켜져요" with 다시 켜기; it redraws when 0:00 comes or another device switches it.
- **Web page**: the alarm card has the same chip and bar (`server/alarms.html` `alOffBar`, the WEB `alarmOff`, keyed on
  `view.off`; the page's tick redraws at 0:00). Every text is the same on the three (the PC's `T_AL_OFFDAY*` match the
  phone's `AL_OFF_*`).
- **Checks**: `node tools/alarms_test.mjs` 264 (windows, 0:00 in the alarm zone and in a travelling device's own zone with the account's zone kept, timers untouched, the `since` hand-off), `tools/alarm_test.exe` 247 (the PC's `offday` / `onday` queue, a stale `offday` refused), `clock-test` 329, `alarm-sched-test`, `android_javac.sh` (75 files, 20 tests), `i18n_test.mjs` 5535, `modules_web_test.py` 156, `api_vm_test.mjs` 178; the build with `-Werror`. Not run: a real ring on a phone or the PC.


### 2026-12-14: 클립보드 보내기 is no module: always in 파일 보내기 (`zsync.c`, `aimon_parcel.c`, `aimon_handoff.c`, `server/Code.js`, `server/web.html`, `Handoff.java`, `ParcelActivity.java`)

Kim: "in send a file, let me choose between send a clipboard and send a file. remove send clipboard from modules tab because it
belongs to send a file". Since 2026-12-13 the 파일 보내기 card offered 클립보드 보내기 only while the `clip` module was on; now the
switch is gone and the card always asks (PC `bag_menu`, phone `ParcelActivity.bagMenu`): 파일 고르기 / 클립보드 보내기, with files in
the bag 파일 더 담기 / 클립보드 보내기 / 가방 비우기. `clip_hotkey` and `clip_link` stay, on the web page's 설정 → 아이몬 → 파일 보내기
(PC only); the 모듈 tab, the PC's 모듈 submenu and `[modules]` lose `clip` (an old `clip=` line is ignored).

- **Old builds**: the server answers `clip: 1` always (`MODULE_DEFAULTS_`, no value accepted) and `moduleGone_` drops a write of
  it, a stored 0 included, so a PC or phone not yet updated finds it on and an old web page's switch changes nothing.
- **The PC's module record** (`zsync.c`, the base of the three-way merge): `MOD_KEYS` 33 -> 32; a 33-number record
  (`MOD_KEYS_V10`) is read with `clip` (10) dropped, the older ones with `calendar` (8, 9) and `clip` (12) dropped; the key
  orders were checked against `1fe1a5a` and `a270c0c^`.
- **Listening**: the phone's `Handoff` long poll and the PC's 3-minute `whoami` now run whenever signed in (before, only while
  `clip`, `find` or `battery` was on, all off by default), since a clip can come at any time.
- **Checks**: `pet_settings_test.mjs` 213 (`clip` answers 1, a 0 or 2 from a page or an old PC is dropped), `handoff-test` 45, `modules_web_test.py` 156 (no `clip` row in 모듈), `android_javac.sh`, `api_vm_test.mjs` 178; the PC's old-record readers were checked by reading the key orders, not by a test.

### 2026-12-12: Keep's parts in 메모, the calendar's Aimon / Google switch, Google's own icons, no text over text (server, web page, PC, phone)

Kim's order (2026-12-12): "make calendar google sync ui more smart. switch between aimon only and google ... always add google icon", "don't let crash happens like screenshot" (texts drawn over each other), "if possible, let me sync to google keep with aimon. also if there are useful elements from google keep, implement that". Built by 아윤's team (히메키 server and web page, 지우 PC, 사나 phone), contract in one memo.

- **Keep cannot be synced**: Google's [Keep API](https://developers.google.com/workspace/keep/api/guides) is for Workspace domains run by an admin; a personal account has no way in except a full-account token, which we do not ask for. So Keep's parts come to 메모 instead, plus copying: the web page reads a Takeout export (.zip, zip64 too, or its .json files; ids are hashes, so a second import adds nothing), the phone shares both ways, the web page and the PC copy the text and open keep.new.
- **메모 (feat 2)**: `pin` (pinned first under 고정됨; pin = last among the pinned), `c` (Keep's 12 colours, light and dark, ink contrast >= 4.5), checklist lines (`[ ] ` / `[x] ` in the text: no new field, every client keeps them), `#labels` as filter chips, 보관함 (`notesarc`, 300 notes / 240,000 bytes; restore, delete with 되돌리기), `noteImport` (lots of 100). The view says `feat: 2` and `arc`; **a client shows the new parts only when the view says `feat >= 2`**, so this PC / phone release runs against today's server unchanged, and an old client sees the same order (the list is renumbered after a pin change).
- **The PC's 메모 panel** has the same parts: a note's menu (⋯, right click or the menu key: 고정, 보관, Keep으로 보내기, 삭제, with the 12 colours on top; in 보관함: 복원), the 보관함 view, checklist boxes, `#label` chips with a filter, and the composer's checklist button. Its colour names are a table of text ids that the compiler checks against `NC_COLORS`: written as `T_NT_COLOR_0 + n`, the ids were invisible to `tools/i18n_test.mjs`, which failed them as unused. The first master push failed the Release's Linux run of `tools/notes_core_test.c` twice (`_wcsnicmp`, new in the label code, had no Linux name; then `pow` in the colours' ink contrast needed `-lm`, which the Release's command lacked): the `ci/` branch's Build check does not run that test, so **a change to `aimon_notes_core.h` is tried with the Linux line of `release.yml` before master** (WSL or a `ci/` run of the Release steps).
- **달력's sync switch** (web, PC, phone the same): [Aimon] Aimon만 <-> [G] 구글 캘린더, the thumb moves only when Google really is on, one status line with a dot (off / connecting + 취소 / first sync / synced n min ago (tap = sync now, 10 s guard) / lapsed + [G 다시 연결] / failed); off at once with 되돌리기; Ctrl+G on the PC. The 12 px G on events that are on Google while the sync is on.
- **Google's own icons** (`assets/icons/google/{g,keep,calendar}.png`, as Google gives them, never redrawn or recoloured): web page as data: URIs (`server/gicons.html`), PC as bytes (`aimon_google_icons.h`, made by `tools/google_icons_h.py`: the PC checkouts leave *.png out), phone as drawables. On every Google sign-in button, the account row, 일정 알림's calendar row, the switch, Keep send / import.
- **Mistake: texts over each other.** The web page's segmented pill had a fixed height and `nowrap` labels ("Night sky" / "Cherry blossom" spilled at phone width); the PC timer's two empty-state lines were placed at fixed offsets and met at larger text; PC and phone boxes were sized in window units (`S()`) while the text grows with the text-size setting. Now the pill wraps, the PC lays a block out by measured heights, and a text box grows with the text size (`ST()`).
  Rule: **every text box is sized from the text at the largest text size, and a test measures it**: `tools/overflow_web_test.py` (every control, ko/en/ja, 320-1000 px), the PC previews' trace check (`aimon_draw_trace`: a label wider than its box or two texts whose ink meets is a failure; `clock-test`, `notes-preview` at 100/150/200 % and text 130 %), the phone's `NoteSheetFitTest` / `LayoutCheck` (ko/en/ja, text sizes 0 and 2, 320-412 dp, 760 and 400 dp high: in a low window the list goes first, then tools and colours scroll sideways, then the tabs give way while editing; the month title falls back to the short month).
- **Live 2026-12-12**: `tools/deploy_server.sh` (7b2c995a; its `api_vm_test.mjs` event-loop check failed once on a loaded PC and passed when run again); the live page equals a fresh `build_web.py`, and a throwaway `@test.invalid` device saw `feat: 2`, a pinned coloured note and 보관함 on the VM. Not run against a real Google account.

### 2026-12-12: one shortcut order everywhere; a row's number is its place (server, web page, PC, phone)

Kim: "Shortcut sequence not applied. Also, I also want to be possible to change the sequence of shortcuts through bubble chat using
drag. Automatic reasigning numbers too on both mobile and pc" (a phone screenshot: the web page's 내 순서 had Firefox first, the bubble
had it last and without a number, and the numbers began at 2).
- **Why the order did not apply:** three orders. The web page's 내 순서 sorted by `ord` alone and its drag changed only `ord`
  (`linkMove_`); the bubbles sorted pinned first, then by SLOT number, and `linksDerive_` kept a link in its slot forever (a deleted one
  left a gap: the numbers began at 2); apps (phone) and programs (PC) were extra rows after every web link. A web drag therefore never
  reached a bubble. Also the phone read `ord` as an int (a move gives 1.5), and a bubble drag rewrote the slots' texts, which the server
  applied by swapping label and target between link ids (icons and use counts stayed with the wrong shortcut).
- **The one order** (server `linksOrder_`, web page, PC `row_order` + `zlinks.c`, phone `Links.canonical`): pinned first; then the
  folder's place in the tree's pre-order walk, siblings in the order of the `folders` array (never by name: no locale differences
  between JS, Java and C; a folder whose parent is missing is a top-level one, a link whose folder is missing is at the top level);
  then `ord` (a double); then the id (plain code-unit compare). Apps and programs sit among the web links.
- **Numbers are places:** a row's number is its place in this device's list (web + app on a phone, web + pc on a PC), worked out at
  every draw, so a move, an add, a delete, a pin or a sync renumbers by itself and there is no gap. A typed filter does not renumber.
  The PC's keys 1-9 open the rows numbered 1-9. The PC's and the phone's numbers can differ once apps or programs are in the list.
  The `slots` view old builds read is derived the same way: slot k = the k-th web link in the order, no longer sticky (no gaps).
- **A drag moves the link:** every row moves by drag inside its group (the same pin and the same folder) on both bubbles, as one
  `linkMove` call under a request id, shown at once with an `ord` between the two neighbours; the PC sends `after` (the row before the
  drop, '' for the group's first), the phone `before` (the row it lands in front of) or `after` at the end; the server takes both.
  Signed out (no list) the old slot plan (`slot_move_plan`, `ShortcutsActivity.move`) is the fallback, numbered by place too.
  A synced pin now redraws an open PC bubble (`zsync.c`).
- **Writes without a base number:** every PC build puts `slots` without one on each pin, use or add (`zsync.c`), and the server used
  to apply each changed line to the link its slot number named. Once a move renumbers the view, a stale put would have written one
  shortcut's text into another (icons, uses and folder left on the wrong id; 연우's review). Now a changed line equal to a live web
  link's `label | target` is that link: no text is edited, and the line's pin and use count go to it. Left as before: a stale line
  with NEW text still edits the link now in that slot.
- **Checked:** `mingw32-make` (no warnings), `tools/bubble_preview.c` (shared order: interleaving, folders, pins, moves, numbers after a
  delete, the fallback; 195 checks), `tools/zlinks_test.c`, `tools/android_javac.sh` (with `ShortcutOrderTest`), `tools/links_test.mjs`
  (176), `tools/shortcuts_test.mjs` (blind puts after a renumbering), `tools/api_vm_test.mjs`, `tools/i18n_test.mjs`,
  `tools/pet_settings_test.mjs`, `tools/shortcuts_web_test.py` (the web page's order, numbers and group-limited drag).
  Not run on a phone or against the live server from a PC bubble; the APK is CI's.

### 2026-12-12: turning the phone on brings her to the phone, as fast as turning it off sends her away (`TailmonService.java`, `tailmon_presence.c`)

The owner: "when i turn off my phone, aimon is summoned to pc. then, also when i turn on my phone, let this summon to my
phone either. of course the speed is the most important priority".
- **Cause.** The phone already claimed on unlock (`claim("unlock")`, last caller wins), but only through the server: a failed
  call was never retried, and right after the screen turns on the network is often still cold, so she stayed on the PC; when
  it worked it took the slow path (claim -> the PC's long poll -> leave -> `release` -> the phone's long poll, 1.5-3 s).
- **Now: the relay summon, the lane a tap on the summon orb already used.** On unlock (`USER_PRESENT`; at `SCREEN_ON` when
  there is no lock screen) the phone sends the relay `summon {to: itself}` and the server `claim("unlock")` in parallel (a
  claim, not `summon`: 소환 해제 still keeps her away). The holder walks off at once and answers `gone`, now with `state`
  (her core state, when the message stays within the relay's 512 bytes), so she carries on where the PC left her rather than
  from the last 30 s renew. A screen lit behind the lock screen only warms up (long poll, relay poll, presence read): the
  overlay cannot show there, and a notification lighting the screen must not pull her off a PC in use.
- **The phone's take** (`wakeOnScreen`, `attemptWake`): presence calls run on their own thread (`presenceNet`), so a slow
  request never holds the take back; it retries at 0.5 / 1 / 2 / 4 s for up to 15 s and when a network comes back; a screen
  that goes dark again cancels it (`wakeGen`: a queued claim of a cancelled take never runs, its relay summons are cancelled,
  and an arrival it showed ahead of an answer leaves). Parked here and confirmed by a live long poll since the screen went off
  (a no-change answer counts), she carries on in place at once; free elsewhere on a fresh document, she shows at once; both
  still run the take, so a PC that took her in the last instant hears the summon and walks off. Otherwise she shows on the
  holder's `gone` or the server's clear answer.
- **The PC** (`relay_on_msg`, `apply_doc`): it no longer draws her ahead of its claim when a parked holder lets her go (the
  phone's screen-off `gone {parked}` or a free document of a parked owner): the `wake` claim's answer shows her, one round
  trip (~0.1 s) later, so a phone turned off and on within a second cannot leave her on both screens. A phone summon that
  finds the PC hidden with that `wake` still in flight holds it (the granted answer cannot draw her) and answers `gone` at
  once; that hold ends only on a live holder's newer document, the summoner's cancel or park, or 15 s.
- **Measured** from this PC to the VM: relay one way ~50 ms, a warm round trip ~95 ms, a cold TLS connection plus a send
  ~320 ms. The hand-over is relay summon + `gone` (~0.15-0.2 s warm, ~0.34 s in 연우's replay vs ~2.5 s before); the PC's
  360 ms teleport out runs beside it.
- **Races fixed** (연우's replays against the real server handlers):
  - Claims made because a document said she was free (PC `lease` / `first`, phone `first`) were last caller wins: one sent
    on a stale parked-phone document landed after the phone's unlock claim and took her back. They are `wake` now (taken
    only from nobody, a parked holder or a lapsed lease).
  - A PC showing her ahead of its own claim walks off on a summon too; a `wake` answer that beat the phone's relay summon by
    one seq no longer makes the PC drop it (the device it took her from, kept across the `from`-less S -> S+1 step a parked
    holder leaves).
  - Phone on, then off within the PC's 15 s hold: the phone's park ends the hold and the PC asks the server (`wake`) at
    once, without redrawing her on a park that may be older than a newer screen-on.
  - The phone's relay parked `gone` usually reaches the PC before the server's document of that park: a hold set meanwhile
    is not ended by that (free) document.
- **Also (the owner, same day): the phone's touches and menus.** "when aimon touch is disabled on mobile, give the feedback
  ... make all ui related to aimon as same or similar to its own modern ui ... implement functions as same as pc with mobile".
  A tap that does nothing now says why for up to 1.5 s in a card beside her (she is leaving, the keyboard is up, fullscreen, or
  she yields to taps outside her), and the card goes when she leaves or the screen turns off. The phone's choosers (화면 녹화,
  파일 보내기, page access, the clock, note and calendar pickers) are Aimon cards in the bubble's colours (`PetCard`), not
  system dialogs, and the 화면 녹화 menu has the PC's order: the recording choices first, 캡처 last.
- **Checked:** `mingw32-make` with no warnings, the swap build, 연우's `-Werror` and presence tests, `tools/android_javac.sh`,
  i18n. **Not checked:** a real phone against a PC (the timings are measured on this PC's link and replayed, not on a phone);
  the APK is CI's.

### Every shipped form's empty clips drawn and packed (2026-12-12)

Order (AI 본부 협업 cmxjx70oi): "generate and complete empty animations of currently existing aimons". Scope: the clips the
six shipped forms of `assets/species/packs.list` were missing, 18 in all; the eggs, babies and stage 3-5 battle forms of the
other lines are new forms with no clips at all, not gaps.

- **In the packs now:** Nyamo attack_heavy, hit_heavy, faint, guard, victory; Damkong run, run_start, run_stop (these six
  built by an uncommitted 12-10 session, checked and committed); Porong blink, run_start, run_stop, wave; Cogi blink,
  run_start, run_stop, guard, skill, wave. Every pack dense (>= 1,000 distinct images); every release gate passed on the
  committed packs, re-run by a reviewer in a clean checkout before each merge.
- **Sheets:** ChatGPT web, `chatgpt_hq.py ask --mode image --attach` with the job folder's ruler canvas and hub drawings.
  The upload sometimes does not arrive and ChatGPT answers that the ruler sheet is missing; asking again 10-15 minutes later
  worked every time.
- **Blink sheets** come back on a flat near-white background: `aimon_key_white.py` before `aimon_eye_edit.py`.
- **Cogi's wave is a nod with waving ears**, all four wheels at the first drawing's pixels. Three takes that raised a front
  wheel (named near, far, or by its place) all lifted the leftmost ground wheel; the planted check pins the front-most ground
  pixel, and Cogi's next wheel stands ~25 px behind, so no anchor fixed it (13.8-27 px). Measure every cell's ground
  contacts before building a planted clip.
- **Nyamo's victory has no hop:** both takes with the hop moved the body 8-12 % of a cell per drawing at the push-off and the
  landing (body-centre limit); the chin, tail, head and ears carry the joy (27 drawings, 1,280 ms).
- **`aimon_build_plan.py` skips the plan's `align_front` when clips are named:** run `aimon_align_front.py <species> <form>
  wave` for that clip alone (naming another clip rewrites shipped ones).
- **Plan changes:** Cogi skill anchor `centroid` (its rearing drawings), Cogi guard and wave `hub_ends`, Porong run_stop
  `refine_max_step` 0.09, Nyamo guard `order` 2-9 (the sheet's own copy of the stance read 4.1 % smaller in the head
  check: the ears flatten) and 0.05 instead of `no_refine`.

### 2026-12-15: the phone's 알람 sheet: 저장 under an open alarm, a picked sound file comes back to the sheet (`ClockActivity.java`, `ClockAlarms.java`)

Kim, with a screenshot of an alarm open in the phone's sheet: "from this, the bottom button should be save instead of add new
alarm", "when i choose default sound -> choose file then choose a wav file, i'm forced to go home screen", and a wish to choose
a section of a song.

- **The home screen.** `ClockActivity.onStop` ends the sheet whenever it is left (home, another app, the screen off). The
  system's file picker (`ACTION_OPEN_DOCUMENT`, started for a result) covers the sheet, so the sheet ended under it; when the
  picker closed, the sheet's task (`taskAffinity` `.clock`) was empty and Android showed the home screen. The section editor
  that follows a pick (`AlarmToneEditor`, 2026-12-12) was therefore never reached on a phone: to the owner the feature did
  not exist. Now `picking` is set before the picker starts and cleared in `onActivityResult`; `onStop` still sends what
  waits (`sheet.flush`) but ends nothing while it is set (`endsOnStop`). The alarm's id is kept in `onSaveInstanceState`,
  so a sheet Android ended under the picker (a 40 MiB file, low memory) still takes the result; the owner on that path is
  `Account.current`, never written to the bundle (another account's view has no such alarm id, and the `item == null` guard
  drops the file).
- **저장.** With an alarm's row open the bottom button reads 저장 (`NT_SAVE`) instead of 알람 추가: it sends the typed name,
  hides the keyboard and closes the row. Every change is still sent as it is made (no draft, nothing to discard); with no
  row open the button is 알람 추가 as before, so a second alarm is added after 저장.
- **알람 소리's menu** has 구간 다시 고르기 (`CK_TONE_PART`) first when the alarm has a sound of its own: the saved file is
  fetched (`AlarmToneUpload.existing`) and the editor opens on it; 저장한 소리 uses the same helper (`openSaved`). While a
  picked or saved file is copied and hashed a 소리를 준비하는 중… toast shows (`CK_TONE_PREP`).
- Tests: `ClockSheetTest.pageDrawsEveryState` (알람 추가 with no row open, 저장 with one; a tap closes the row and asks for
  no time), `sheetEndsOnStopUnlessThePickerIsOpen`. `tools/android_javac.sh` passes; the picker's return itself is not run
  on a phone or an emulator (it needs the system's picker).
- **The section editor** (the third request: "selecting custom section of a song"). The part of a sound an alarm rings was
  already stored and rung (`tone {k, n, s, e}`, 2026-12-12); what a phone lacked was a way in (above) and an editor a thumb
  can use: the old dialog had two typed `m:ss.d` fields and two sliders of 1000 steps (0.24 s a step on a 4-minute song).
  Now (`AlarmToneEditor`, `AlarmToneWave`, `AlarmToneRange`): the waveform (64 bins, 96 dp, the bubble's colours) carries
  two handles to drag (a touch takes the nearer one; the strip is the touch target; 12 dp inset so a handle at 0 or at the
  end is whole), under it `−0.1` / `+0.1` buttons per handle (held = repeat; the TalkBack path), the line 구간 m:ss.d
  (최대 3:00), and 미리 듣기 is a play / 정지 toggle with a playhead; a moved handle stops it. The rules are one pure class
  (`AlarmToneRange`: 0.1 s to 3 min, 0.1 s steps, the last step lands on the file's end exactly, a part over 3 minutes
  drags the other handle along, a handle pushed onto the other pushes it), so no path can send what the server refuses
  (`Alarms.TonePart.parse`). 구간 다시 고르기 opens it on the alarm's saved part. 확인 shows 올리는 중…, and a failure stays in
  the dialog. Storage, the server and the ring path are unchanged: old alarms and the PC need nothing.
- **CI's first run of this push failed on a test from the day before** (`ClockSheetTest.tabsShareOneHeight`, written on a
  PC with no emulator and never pushed: "bottom control pinned on tab 0 expected:<376.0> but was:<364.0>"). The layout
  was right; the test forgot 알람 추가's 12 dp bottom margin. Fixed in the test (`a2a2631`); `publish` waits for `test`, so
  no phone got a build from the failed run.
- Checked: `tools/android_javac.sh` (76 files, 21 tests compile), `AlarmToneRangeTest` on the PC's JVM (6 tests: a boundary
  table and every drag / nudge path over 13 lengths), CI's emulator for the sheet tests. The editor's dialog, the drag and
  the preview are not run on a phone or an emulator: Kim's phone is the first. A second, independent read of the three
  files found no crash, leak or way to save a bad part, and four small things, fixed in `cf693c1`: a preview started
  during the upload hid 올리는 중… (미리 듣기 is off while it runs), the preview began at the sync frame before the chosen
  start (`seekTo(ms, SEEK_CLOSEST)`), a player error said nothing, a nudge button disabled under a finger kept its
  pressed look.
- **The editor's push failed the PC's Release** (`e0d5315`; the phone's build passed): `tools/i18n_test.mjs`, one of
  Release's server logic tests, reads the phone's text table and found four rows "used nowhere": the old editor's
  `CK_TONE_START` / `CK_TONE_END`, left behind, and the new `CK_TONE_FROM` / `CK_TONE_TO`, read through a variable
  (`Tx.t(row[0])`) where the test looks for `Tx.t("ID"`. No PC build was lost (the push changed nothing of the PC's;
  `latest` kept the build before). Fixed in `c09be7f`: the two old rows removed, the two new ones read with their ids.

### 2026-12-21: a left click kept a steered menu no more: the second `a` of a double click in KakaoTalk ended mouse mode (`input.c`, `tools/menu_steer_test.c`, `tools/popup_test.c`)

- Kim: "when double click kakaotalk chat room using capslock on (aa) with aimon vim, caps lock gets off". "Caps lock" here is mouse
  mode (a CapsLock tap; the real CapsLock state stays off by `capslock_off`). Mouse mode on, `a a` opens a chat room, mouse mode ends.
- **Cause, from the source (not reproduced live: KakaoTalk on the dev PC was logged out, "logged in on another device", and logging in
  would end Kim's session):** any window `popup_open` takes for an open menu is adopted as `s_menu_steer` when mouse mode comes on
  over it (`caps_key_up`) or a move key runs. `ACT_LEFT` then cleared `s_menu_steer` ("the click picks from it"), so the second `a`
  of a double click found the window unsteered, took it for a new menu, ended mouse mode with NOTICE_MOUSE_MENU and typed the `a`
  into the app: no double click. The same end came when the double click opened a chat window with a popup over it, on the next
  key that is not a move key. Every KakaoTalk window listed with `popup_test --live` reads as part of the window or not a popup, so
  the window that counts as a menu is one that exists only for a moment; the log (below) names it the next time.
- **Fix:** (1) a left click keeps `s_menu_steer` while `popup_open` names the same window afterwards; a menu the click opens is
  another window, so its keys still win; right and middle click still clear it (`s` then `v` picks "Save image as", 2026-12-05).
  (2) The menu path clears it when no popup is open, so the same window opening again is a new menu. (3) `s_click_root`: a left click
  remembers the front top-level window; a popup over another window afterwards is one the click did not open, so it is steered
  (as when mouse mode comes on over a menu) instead of ending mouse mode. Right, middle click and leaving mouse mode clear it.
  Review by 원영 (read-only) found three things, fixed in the same change: a popup that took the foreground is its own root
  (`GetAncestor(GA_ROOT)` stops at an owned window), so `menu_host` steps to its owner's root before comparing, except for a window
  that is the click's own root; the steer applies only to the window the click brought to the front (`s_click_to`, the first other
  window the keys after the click meet), and any other front change (a third window, back to the first, an Alt / Ctrl / Win chord,
  a real mouse click in `mouse_proc`) forgets the click, so a menu opened by other means is never steered by it; a key mouse mode
  has no use for, and Esc, steer nothing (they were logged as steered and as ended in one key).
- **The log:** the line "mouse mode: off, a key went to the open menu: ..." (mouse mode ended) and, new, "mouse mode: stays, a popup over the window a left click brought to the front is steered: ..." now always carry the window's class,
  styles, owner and the foreground's menu-mode flags and capture (it was logged only with `log = 1` and named no window). The hook
  reads them into `s_menu_log` and posts `WM_INPUT_LOG_MENU`; the input thread writes the file, never the hook.
  `popup_test --watch <pid> <ms>` prints every 20 ms each change of the foreground window, its menu-mode flags, capture and the
  process's windows above it with `popup_kind`'s verdict. If the window turns up in `vim.log`, add it as a `popup_test.c` case.
- **Checked:** `mingw32-make` (-Werror), `menu-steer-test` (`tools/menu_steer_test.c`, input.c's key handling with `popup_open` and
  the front window stubbed: a double click over a steered popup, over a window the click brought to the front, right click then `v`,
  a new popup over the same window, a steered window that closed, a move key, an activating popup, a third window, back to the first,
  a chord, an unbound key, Esc; 26 checks, and it fails with either part of the fix
  taken out), `lock-test` (38), `popup-test`. Not run on a live KakaoTalk chat; Kim's PC is the first.

### 2026-12-24: an alarm opened for editing is shown, not left below the screen: web, phone and PC (`server/web.html`, `server/alarms.html`, `ClockAlarms.java`, `aimon_clock.c`)

- Kim: "in aimon alarm and note, subtle inconveniences occur. for example, when setting or editing alarm after clicking edit i
  have to drag down manually as the menu appears below current screen. other than that, unlike other apps those two have
  subtle deficit for easy using and ux. find them all and fix". This entry is the alarm editor; the rest of the order (알람 and
  메모) has its own entries under this date.
- **Measured before** (the built page with 12 alarms, Playwright; phone size = 390x760, where the header ends at y=57 and the
  tab bar starts at 696): a row or 알람 추가 pressed, the editor's top was at y=0, under the header (the 시각 field at 25), the
  editor 975-1010 px tall and 저장 at y=931-965, below the screen. At 900x900 저장 was at 917-952. PC window: `clock-test`'s new
  check fails on the old source (a row opened at the list's bottom edge stays cut off). Phone sheet, from the source only: the
  opened row's editor is added under the row and nothing scrolls, so a row in the lower half opens below the fold.
- **Cause:** on the page, `scrollIntoView({ block: 'nearest' })` takes an element under a sticky header or a fixed tab bar for
  "in view", and the editor was taller than the screen because 알람 음악 (file, waveform, two sliders) stood open for every
  alarm. On the phone and the PC nothing scrolled to the opened row at all; the notes panel did (`ensure_visible`).
- **Fix:**
  - `server/web.html`: `html { scroll-padding-top:72px }` and, under 760 px, `scroll-padding-bottom` = the tab bar + 8 px + the
    safe area. Every `scrollIntoView` and every focus on the page now clears both bars, so the per-card `scroll-margin-top` of
    `#bbCard` and the module rows is gone.
  - `server/alarms.html`: 알람 음악 is a `<details>`, open only when the alarm has its own music (저장 opens it when the reason
    it refuses is inside); the 저장 / 취소 row is sticky at the bottom of the view (above the tab bar on a phone) and the fields
    have `scroll-margin-bottom:64px` so a focused one is not under it; `alEdit` scrolls to the editor's top when it is taller
    than the view, else the least scroll that shows it whole.
  - Phone, `ClockAlarms.reveal`: the row a tap opened, or the new alarm's row, is scrolled to once it is laid out (the least
    scroll; its top when it is taller than the list). When the keyboard shortens the list, the name being typed stays above it.
  - PC, `aimon_clock.c`: `g_reveal` names the row just opened and `layout()` scrolls it into view the same way.
- **Measured after** (same page, same sizes): phone, the editor from 107-141 to 688 and 저장 at 636, between the header and the
  tab bar; 900x900, 저장 at 834-862.
- **Checked:** `modules_web_test` 168 (new `alarm_reveal`: a row low on a long list and 알람 추가, at 390x760 and 900x900),
  `overflow_web_test` 156, `notes_web_test` 67, `cal_web_test` 49, `notes_keep_web_test` 208; `mingw32-make clock-test` 0
  problems (the new check fails with `aimon_clock.c`'s part taken out); `tools/android_javac.sh` compiles (76 files, 21 tests).
  The phone's `ClockSheetTest.openedRowIsScrolledIntoView` runs only on CI's emulator (Aimon Android passed on this push).
  Reviewed by 원영 (read-only).

### 2026-12-24: alarms keep a changed editor, say when they ring and show the saved row: web, phone and PC (`server/alarms.html`, `ClockAlarms.java`, `ClockActivity.java`, `ClockUi.java`, `aimon_clock.c`)

- The same order as the entry above ("find them all and fix"). These were found by reading the three clients against one
  list of ten points: what opens is shown, 저장 is in reach, focus, the list stays put, keys, nothing typed is lost, feedback,
  touch size, loading and failure states, the same on every client. Kim named none of them one by one.
- **Nothing typed is lost (web):** the editor's fields go to the server only with 저장, so tapping another alarm, 알람 추가
  again or another page dropped a changed form without a word. Now a changed form that can be saved is saved first
  (`alSave(then, leave)`), one that cannot stays open with its reason, and an untouched new alarm is not made. 취소 and Esc
  are the only ways to discard. The phone and the PC send each change as it is made and had nothing to lose.
- **When it rings:** after a new alarm, a saved time or days, or a switch turned on, each client says how long until the
  server's next ring ("7시간 12분 뒤에 울려요": web `alSayRing`, phone `ClockAlarms.ringsIn` in a toast, PC `rings_text` as a
  line above the bottom bar for 4 s). Nothing for off, a timer, a skipped ring or 오늘 끄기. The PC now reads each row's `fires`.
- **The saved row is shown:** a save can move the row in the sort. Web `alSeen`, phone `seenId`, PC `g_flash` and `on_view`:
  the least scroll that shows it and one flash of the accent. The PC no longer jumps to the end of the list when a new alarm
  is saved; the answer shows the row where it sorts. An opened row that the sort moved is revealed again.
- **Keys (PC):** Esc goes back one step: the new-alarm card, the opened alarm, then the window (`escape_key`). It closed the
  window with an alarm open.
- **Touch size:** on the phone the day chips and the 시각 chip (36 dp), the option chips (`ClockUi` segments, 34), the timer's
  quick chips (40), 삭제 and 접기 are 44 dp; the row's switch is drawn 30 dp high and touched 44. On the page the day chips
  (38 px) and the 알람 음악 header are 44 px at phone width or with a coarse pointer.
- **A failed first load:** the phone's four tabs show 다시 시도 (`ClockUi.retry`, `Listener.reload`) where they only said it
  failed; the PC says "불러오지 못했어요. 다시 시도하는 중이에요" (it asks again by itself) where it said 불러오는 중 for ever.
- **Review (원영, read-only), fixed before the push:** the 44 px media rule stood before the 36 px base rule and lost to it;
  the timers' 다시 시도 was never reached (`timers.loadFailed()` not called); the phone picked the new alarm by its time (two
  may share one; now by the ids it did not have before) and passed over a ring seconds ahead; `closeEditor` cleared no
  `revealId`; a tone attached to an open PC row grew it below the fold. The lead's own check found `clock-test` running 322
  checks where it ran 332: section 5, "A fix that changes how many checks a test runs".
- **Checked:** `modules_web_test` 175, `overflow_web_test` 156, `node tools/i18n_test.mjs` 5563, `mingw32-make clock-test`
  355 checks and 0 problems, `mingw32-make` (-Werror), `tools/android_javac.sh` compiles; the new `ClockSheetTest` cases run
  on CI's emulator (Aimon Android passed on that push, f8569c8).

### 2026-12-24: notes and 달력 keep a changed edit, 저장 stays on screen and the edited row stays in view: web, phone and PC (`server/notes.html`, `NoteSheet.java`, `CalView.java`, `aimon_notes.c`, `aimon_cal.c`)

- The notes half of the same order ("in aimon alarm and note, subtle inconveniences occur ... find them all and fix"),
  read against the same ten points as the alarms.
- **Measured on the page (Playwright, a to-do just above the tab bar, 고치기):** at 390x760 (tab bar from 696) the panel
  opened at 622..885, all of it under the tab bar or below the screen, 저장 at 825. At 900x900 the last row's panel ran
  769..922 with 저장 at 912. Now 417..688 with 저장 at 628, and 739..900 with 저장 at 890.
- **Cause:** the panel is drawn under its row and nothing scrolled but the browser's own focus scroll, which goes as far as
  the text field and never as far as 저장. The 달력 editor (850 px on the page, over 600 dp on the phone) had 저장 at its end.
- **What opens is shown, 저장 is in reach:** web `ntReveal` (the least scroll; a panel taller than the view from its top;
  the page's scroll padding from the alarm work clears the header and the tab bar), the 저장 / 취소 row is sticky
  (`.nt-edit > .nt-edit-bar:last-child`, above the tab bar on a phone) and a focused field clears it
  (`scroll-margin-bottom`). A phone does not put the caret in a field by itself: the keyboard would cover the panel that
  was just shown. 달력: the phone's `CalView.pin` holds the buttons at the bottom of the scrolling view while the editor
  reaches below it, the PC draws 삭제 / 취소 / 저장 at the panel's bottom outside the list (`editor_foot`). Phone notes:
  `reveal` / `revealNow` / `revealY` keep the edited or just saved row whole in view while the keyboard comes up, and no
  longer pull a visible row to the top. PC notes: `ensure_visible` in `start_edit`.
- **Nothing typed is lost:** another note's pencil, the same pencil again, a tab, a day or month, the search, a label,
  보관함, 맨 위로, Back and closing all dropped a changed edit without a word. They now save as 저장 does: web `ntCommit`,
  `clEdCommit` and `ntLeave` (from `web.html` `modShow`, when the 메모 page is left), phone `commitEditing` and
  `CalView.commit`, PC `commit_edit`, `editor_commit` and `cal_pane_leave`. An emptied note saves nothing. A change that
  cannot be saved (too long, a time in the past, no title) keeps the editor open with its reason. 취소 and Esc are the only
  ways to discard, and Esc works from anywhere in the page's panel. A redraw from the server neither saves nor closes: what
  was typed stays and an untouched field follows the server (`nt.base`).
- **A save that fails gives the text back:** web `nt.lost` / `cl.lost`, phone `CalView.lost`, PC `g_lost`: that note's or
  event's editor has what was typed again, at once or at its next 고치기 when another editor is open.
- **Feedback:** the page's 맨 위로 shows the row where it went (least scroll and one flash).
- **Touch size:** on a touch screen the page's tabs, labels, fold, grip, day cells, colour swatches and the search field are
  44 px (the search field's text 16 px: a smaller one makes an iPhone zoom the page); the tick circle and a row's chips keep
  their look and take 44 px of touch (`::after`). On the phone 닫기, the tabs, the edit bar, the time chips, the tools, the
  labels and the colour dots are 44 dp (`tall()` insets a pill's background so it looks as before). Left small on purpose:
  the checklist boxes inside a note (26 px, 30 dp): 44 would double a checklist's height.
- **A failed first load:** the page's notes and 달력 and the phone's notes offer 다시 불러오기 / 다시 시도; the PC already
  asks again every 15 s.
- **Review (원영, read-only), fixed before the push:** the focus given after the reveal scrolled it back on a phone
  (`preventScroll`); a panel taller than the view was aligned 'nearest' and hid its first fields (now from its top); a
  focused bottom field went under the pinned 저장 row.
- **A false failure on the way:** `modules_web_test` "failed" in the builder's worktree after a rebase onto the alarm
  commits: section 5, "A web test runs on a page built after the last edit".
- **Checked:** on a fresh build `notes_web_test` 92, `cal_web_test` 63, `notes_keep_web_test` 208, `overflow_web_test` 156,
  `modules_web_test` 175; `node tools/i18n_test.mjs` 5564; `mingw32-make` (-Werror), `notes-preview` 0 failed,
  `notes-data-test` 74, `clock-test` 355; `tools/android_javac.sh` compiles, `NoteSheetTest`'s new cases run on CI's
  emulator. The new checks were seen to fail without the fix: the page's on the old `notes.html` (10 failures), the PC's
  with `commit_edit` made to drop (5 leave checks, 4 달력 tab checks).

### 2026-12-25: a scroll key without Alt that typed still scrolls, and a notice names Alt where the app never says (`input.c`, `latescroll.h`, `notice.c`, `tools/focus_probe.c`)

- Kim: "in many cases, when i use aimon vim i should use alt when scroll even though no focus on text input. in this case,
  user should get a feedback for this or auto alt apply". Chosen: the scroll applies by itself wherever Aimon can know, and
  a notice only where it cannot. No new setting.
- **Cause, read in the code:** the keys without Alt act only on `FOCUS_OTHER` ("Unknown means type the letter"). With no
  text field in focus the answer is still not `FOCUS_OTHER` in two ways.
  1. *It is being asked again* (150 ms after a click, 100 ms after Tab / Enter / Esc / F6, 400 ms after a shortcut or a
     typed key). A `j` pressed then types, which is the rule. But `focus_key_passed` took that typed `j` for "a typed key
     outside a known text field" and forgot the answer for another 400 ms, so every further tap restarted the wait: `j j j`
     right after a click never scrolled until the keys paused for about half a second. And the autorepeat of a key that
     typed on its first press passes without asking again (`handle_key`'s repeat branch, `OWN_PASS`), so a held `j` typed
     for the whole hold. Alt was the only thing that worked at once.
  2. *The app never says* (a settled `FOCUS_UNKNOWN`), and nothing told the user.
- **Measured (2026-12-25, `tools/focus_probe.exe`, new, read-only):** it runs `focus_element_kind` on every
  keyboard-focusable element of each open window. KakaoTalk's `EVA_Window` and `EVA_Window_Dblclk` are one Pane (50033)
  with nothing inside: unknown, with a real message box behind that pane. A Chrome window (190 focusable elements): the
  page is a read-only Document and its 31 buttons, 144 links and 10 tabs are all "no text field", the address bar and a
  search combobox are text, one bare pane is unknown. `ApplicationFrameWindow`: unknown. That day's total: 187 no text
  field, 2 text, 5 unknown. So a browser's answer is right once it arrives (way 1, the timing) and KakaoTalk is way 2.
- **Way 1 heals itself (the answer decides, as `tap_defer` does for `g g`):** a `j` `k` `u` `d` without Alt that typed only
  because the focus was not known (`s_bare_asked`) leaves the ask that is on its way alone and is remembered (`s_late`:
  the key, its presses up to 5, the first tick, the focus window). When the answer comes (`late_answer`, on
  `WM_INPUT_FOCUS_ANSWER`) and says no text field, within `TAP_DEFER_MS` and in the same focus window, the released
  presses scroll as one press whose minimum is that many notches (`s_scroll_taps`: several presses in a row would restart
  the stream and scroll one notch), and a key still down takes the scroll over through `OWN_HOLD` (its repeats are
  swallowed, its release reaches the app, which saw it go down; an armed `hold_unfocus` leave is cancelled). A text field,
  another key, a modifier, a moved focus, a menu, mouse mode, the hints or an answer later than a second drops it and the
  letter stays typed as before. Only these four keys: `f` `g` `h` `l` `,` `.` and every other key still make the answer
  old, since a letter that reaches the app as its own hotkey can open a text field (Gmail's `l` and `f`).
- **Way 2 gets a notice** (`NOTICE_BARE_UNKNOWN`: "Scroll here with Alt", "Can't tell if this is a text field, so j typed
  · Alt + J scrolls"). Unknown is not turned into "no text field" (section 6: KakaoTalk types to search and to chat, games,
  remote desktops) and there is no app list. The notice shows when the same scroll key is pressed again 0.5 to 3 s after
  its last press with no other key in between, or is held 0.5 s, while the answer has stayed unknown; once per process per
  run (`BareNote`, the last 16) and 10 s apart. The rule is that narrow because on the Korean layout `d j k u` are ㅇ ㅓ ㅏ
  ㅕ: typing in KakaoTalk presses them all the time (a fast "ㅇㅇ" is under 0.5 s), and counted per window the notice would
  have come back in every chat window.
- **Review (지현 and the lead, read-only), fixed before the push:**
  1. The answer's message is handled right after the hook returns. A second press of the same key that waited for that
     answer in `bare_key_ok` and scrolled by itself (`OWN_MOVE`) was therefore still down when `late_answer` ran, and its
     `scroll_release` stopped a held `j` after one notch. The pending state is now taken at the top of `handle_down`
     (`ls_end`) and put back only when that press typed unknown again (`ls_resume`).
  2. A modifier pressed after the typed `j` (Ctrl on the way to `Ctrl+F`) left it pending: the late wheel would have
     zoomed the page. A modifier clears it, and `late_answer` does nothing while one is held.
  3. Two presses that each typed while the answer was only pending (click, `j`, click, `j`) counted as "pressed again",
     in Chrome, where nothing is wrong. A known answer now clears the notice's state: it needs an answer that stayed
     unknown.
  4. The tap count is taken at every press the movement thread sees and cleared with the key state, so it cannot stay
     for a later press.
- **Accepted:** a second press that scrolls by itself drops the first press's missed notch (joining it would count a
  notch twice with `smooth_scroll = 0`); a lone `j` typed right after a shortcut, before its box takes the focus, can
  scroll one notch when the answer says no text field.
- **Checked:** `mingw32-make latescroll-test` (44 checks; CI runs it on every push), `popup-test` 23,
  `notice-preview` 0 failed with the new card looked at in Korean and English, `mingw32-make` (GCC 6.3) and CI's mingw-w64
  build with `-Werror`. **Not checked by hand:** the hook ignores injected keys (`LLKHF_INJECTED`), so no test can press
  `j`; the timing above is read from the source and Kim's keyboard is the first real run. With `log = 1`, `vim.log` has
  the lines "bare keys: a scroll key typed, the focus is not known ..." and "late scroll: ...".

### 2026-12-25: a key waits for the focus answer instead of typing, and a scroll that finds nothing under the pointer picks the window's main area (`keyhold.h`, `scrollpick.h`, `scrollmark.c`, `input.c`, `uia.c`)

- Kim: "still i have to manually press alt for scroll and move to top or bottom on aimon vim where mouse cursor cannot
  detect scrollable tab and there's no feedback or auto detect for it. implement the most advanced tech for achieving the
  smooth experience. sometimes when i'm on korean language, at the left top the letter i typed appears instead of doing
  proper functions". Team job: scroll target (사나), held keys and KakaoTalk (히메키), design and merge (시리), review
  (지현).
- **Cause, read in the code (scroll target):** the wheel left the pointer only for an area in line with it or at most 64 px
  beside it (`scroll_area_answer`). From a side panel, a title bar or a pane that says it does not scroll, it stayed on a
  dead spot, and nothing said so. `g g` / `Shift+g` started only at the element under the pointer, and a window that
  reports no scroll area had no fallback.
- **Cause, read in the code (the letter at the top left):** a key without Alt acts only on `FOCUS_OTHER`. While the answer
  was pending (150 ms after a click, 100 ms after Tab / Enter / Esc / F6, 400 ms after a shortcut or a typed key) the key
  went to the app. With Hangul on and no caret, the IME draws the composing jamo at the screen's top left. The late
  scroll (below) scrolled only after the letter had gone.
- **Target (`scrollpick.h`, pure):** pointer inside an area scrolling that way: stay (as before). Else the nearest one in
  line or within 64 px (as before). Else, new, the largest one scrolling that way if it covers at least 40 % of the window
  (Chrome's side panel to the page, Explorer's details pane to the file list); a smaller one stays at the pointer, for
  Teams (section 5). Where no area is reported at all and the pointer is outside the client rectangle (title bar,
  border), the middle of the client area. `uia_scroll_end` tries the pointer's chain first, then the same pick
  (`scroll_end_pick`, `SetScrollPercent`).
- **Feedback (`scrollmark.c`):** a redirected scroll or jump flashes a frame in her accent colour around the area (about
  450 ms; the same area again only after 8 s of quiet, `SM_QUIET_MS`, a guess). `[mouse] scroll_frame = 0` turns it off.
- **Smoother stop (`smooth_scroll = 1`):** a released held key coasts (tau 50 ms, at most 60 wheel units, over by 200 ms);
  a tap let go before its notch is out eases out and still sends exactly its minimum. **Taken out the same evening**
  (the next entry): Kim did not want it.
- **Held keys (`keyhold.h`):** after its 0.1 s wait the hook keeps an unmodified bare key while the answer is still to
  come, at most 250 ms (`[mouse] bare_hold_ms`, default `KH_MS`) and 8 presses. No text field: it acts (`j k u d` with the taps counted, `f g h l , .`
  as fresh presses). Anything else types the queue in order with one `SendInput` and lets the event in hand follow. After
  a time limit nothing more is held in that window until an answer settles, and a window that stayed unknown is never
  held.
- **KakaoTalk:** UI Automation sees one bare Pane, so its lists stayed unknown. Its text boxes are real `Edit` /
  `RICHEDIT50W` windows, already text by class; a focus in one of its `EVA_` / `_EVA_` windows under an `EVA_Window*` top
  window, with no caret, is now "no text field" (`kakao_drawn_focus`). A web view inside it is asked as before.
- **Measured:** `focus_probe tree EVA_` on the running KakaoTalk marks its 22 `EVA` windows and none of the `Edit` ones;
  its search boxes are `Edit`. The chat input's class (`RICHEDIT50W`) is from public automation code, not measured. The
  `watch` run observed nothing.
- **Review (지현 and 시리), fixed before the push:** a key pressed after hints, mouse mode or a pause came is no longer
  queued behind the held ones; a tap count is set only for a press that will scroll; a key the app gets after all keeps
  its scan code and count; an unknown focus settles once, after the last retry; nothing waits behind the hint key and it
  waits behind none; our own process is never asked by the scroll target or the jump.
- **Checked:** `keyhold-test` (60 rule checks, 33 through `input.c`'s handlers), `scrollpick-test` 29, `latescroll-test`
  44, `lock-test` 38, `menu-steer` 26, GCC 6.3 with `-Werror`. **Only reasoned, not run:** the live Korean IME on typed-again
  keys, the order of `SendInput` from inside the hook, UI Automation's real pending and settle timing, typing on a focused
  KakaoTalk list. The hook ignores injected keys, so Kim's keyboard is the first real run; with `log = 1`, `vim.log` has
  "bare keys: held while the focus is asked for", "... the held keys act" and "... held keys typed (reason)".
- **Child windows where UI Automation gives no area (`uia.c` `scroll_collect_win32`, `scrollpick.h` `sp_bar_kind`):**
  `scroll_probe` found 0 UI Automation scroll areas in KakaoTalk, so a redirect had nothing to pick there. When the
  list comes back empty the scroll worker now reads the window's child windows: `WS_VSCROLL` / `WS_HSCROLL`, or a
  visible direct child with "scroll" in its class that is bar-shaped (at most 40 px thick at 96 dpi, at least half
  the parent's length). A `WS_VSCROLL` / `WS_HSCROLL` child counts only while its bar's range is longer than one
  page (`GetScrollInfo` with `SB_VERT` / `SB_HORZ`, `sp_range_scrolls`), so an empty multi-line input box, as in a
  KakaoTalk chat room, is not picked over the message list (the review's case; reasoned, not tried on a real chat
  room). No message is sent to the app; it is a guess from styles and shapes. The pick rule is the same. It feeds
  the wheel's target (so `g g` / `Shift+g` reach it on the wheel), not `scroll_end_pick`.
- **Hold length (`[mouse] bare_hold_ms`, default 250, 50-500, 0 = never hold):** the 250 ms is a guess nobody has
  measured live, so it is a setting; `vim.log`'s "held keys typed (no answer in time)" is what says it is too short.
  Ini only, like `scroll_frame` (no account sync, web page or tray).
- **Probes:** `tools/scroll_probe` (`make scrollprobe`), measured: KakaoTalk's hidden main window 000104CC gives
  only the shown tab's 325x524 list (67.7 % of the window) in 0.5 ms; Chrome gives 2 areas, the largest 85.1 %, with
  `FindAll` at 36.6 ms against the 300 ms `g g` budget. The wheel, `g g` and `G` on a shown KakaoTalk were not tried.
  `tools/replay_probe` (`make replayprobe`) has **not run to the end**: the PC was locked on 2026-12-25 (no
  foreground window), so it exited 2, "not measured". Run it on an unlocked, idle PC; its header comment describes
  its two paths (the held keys sent again from inside the hook call, and from a posted message while the next key
  arrives); in both the window must get the held key first.
- **One local build was quarantined by Microsoft Defender, not by a fault of ours:** the build of 19:25 (the first
  with this work) was flagged `Behavior:Win32/Execution.A!ml` at 19:27 and removed with both tasks at 19:29, which
  the next start reported as "ended from outside". The new code starts no program and writes no task or registry
  value (`git diff 4077572` adds no such call); the later builds ran clean, and six watched quits of the final build
  cleared the record and ended with exit code 0. Section 5 ("Ended from outside with no guard text") and section 7.
- **The strict build was run by hand, and three older lines failed it:** `build.yml` (`-Werror`, mingw-w64, 32 and
  64 bit) skips `master`, so the release's run (32 bit, no `-Werror`) was the only compile CI had made of this work.
  The pushed commit went to a branch `ci-check-64bit` to run it: every file of this work compiled, and
  `aimon_tone.c` (the upload's size), `aimon_clock.c` (a tone's part) and `aimon_alarm.c` (the retry key) from
  2026-12-14 and 2026-12-24 did not. They are fixed with the same bytes written (`8236f86`; `clock-test` 355,
  `alarm-test` 247), the check passed on both and the branch is deleted. Section 5, "The strict build runs only when
  someone asks for it".

### 2026-12-25: the scroll's coast and tap ease-out are taken out again (`input.c`, `tools/scrollstop_test.c`)

- Kim, the same evening: "currently scrolling with aimom vim makes gradual movement rather than immediate start and end
  unlike before? if so, return the the past version. i don't want smooth animations".
- **Found: yes, at the end, not at the start.** `56da042` (19:12, the "Smoother stop" of the entry above) had put two
  things into the scroll stream of `movement_thread`: a held key let go kept scrolling up to 60 wheel units (half a
  notch) for up to 0.2 s, and a tap let go before its notch was out finished it on a curve of up to 250 ms. The local
  build of 20:59 that Kim used had it. Nothing else that day changed the stream's shape (`ab3a921` only where it goes,
  the held keys only when a key without Alt starts).
- **Measured** (`tools/scrollstop_test`: the real movement thread, `SendInput` kept, on this PC), the build with
  `56da042` against the one without:

  | | with `56da042` | without |
  |---|---|---|
  | `j` held 400 ms: last wheel event after the key is up | 177 ms (`k` 184 ms, `d` 188 ms) | 3 ms (`k` 0 ms, `d` 4 ms) |
  | `j` tapped: its notch (120 units) is out after | 201 ms | 101 ms |
  | `d` tapped: its 5 notches are out after | 252 ms | 169 ms |
  | first wheel event after the press | 2 to 6 ms | 2 to 6 ms |

- **Fix:** `git revert` of that one commit (it touched only `input.c` and applied clean: 202 lines out, the 15 old ones
  back; `git diff 56da042~1 -- input.c` shows no line of the stream). A press starts the stream on the next frame, the
  release stops it, a tap sends its notch at its running speed, as since `3615694`. The scroll target, the frame, the
  held keys, KakaoTalk and the child-window fallback of the same day stay. Not touched, because older and asked for:
  the growing speed of a held key (`f6cb7d4`) and the glide of `g g` / `Shift+g` where UI Automation finds nothing to
  scroll (`aad1eaa`).
- **PC only.** The phone, the extension and the Mac have no key scrolling. The web page's one
  `scrollIntoView({ behavior: 'smooth' })` (`web.html`, the jump to a module's row, 2026-12-11) is a page move, not a key
  scroll, and is left.
- **Checked:** `mingw32-make scrollstop-test` (new, 18 checks: it passes on this code and fails 5 on `56da042`'s),
  `latescroll-test` 44, `keyhold-test` 63 and 44, `scrollpick-test` 51, `lock-test` 38, `menu-steer-test` 26; GCC 6.3
  build, swapped in with `tools/aimon_swap.py`. **Not pressed by hand:** the hook ignores injected keys, so the numbers
  are the movement thread's, not a page's; Kim's keyboard is the first real run. Section 5, "\"Smooth\" in an order is
  not an animation"; section 6.

### 2026-12-26: auto Alt: the scroll keys work without Alt where the app never says it is a text field (`autoalt.h`, `input.c`, `uia.c`, `scrollpick.h`)

- **Ask (Kim):** "pressing alt on tabs where gg G jkdu doesn't work is so annoying ... auto detect the spot and automatically apply alt".
- **Causes, read in the code:** a bare key scrolls only on `FOCUS_OTHER`. A read-only text counted as a text field, a
  scrollable pane or a browser window with no focused element stayed `FOCUS_UNKNOWN`, and a wheel over a part that does
  not scroll moved nothing.
- **Now ([mouse] `auto_alt`, default 1):** those classify as no text field. Where the answer stays unknown, a spot (top
  window, focus window, process, title) is learnt from an Alt + scroll key, or from `j k u d` pressed again 0.5-3 s
  later or held 0.5 s, and only where a vertical scroller was found (a scrollable pane counts as no text field only
  in a browser or Explorer, so a remote desktop keeps its letters). Typing, a click or a text field forgets it, also in
  the 5 min memory. After a bare scroll a probe on the scroll worker
  reads the scroller: two the same way that moved nothing, not at an end, send the next ones to another area for 10 s
  (a move ends it). The last look is 700 ms after the first read (Chromium reports late; not measured). A late first
  read, a failed lookup or an unreadable position says nothing. No Alt is ever injected: the same action as Alt + key runs.
- **Kept on purpose:** `Ctrl+T` and other shortcuts still wait 0.4 s (only tab switching asks at once), `leave_level` is
  unchanged (a held `j` must not pull the focus out of an editor), `g g` never teaches a spot.
- **Checked:** `mingw32-make autoalt-test keyhold-test` (rules, and `input.c` with the focus stubbed).

### 2026-12-27: each alarm leaves a trail that names the step that broke (`aimon_alarm_trace.c`, `aimon_alarm.c`, `aimon_alarm_guard.c`, `input.c`, `tools/alarm_trace.py`)

- **Ask:** when an alarm is missed, nothing on the PC said which step had failed. This change finds the cause of
  the next miss; it changes no ring.
- **Now:** armed, awake, sound, volume, end, with their times, in one small local file, with the PC's sleep and wake and what 일 끝나면 끄기
  (me `tools/power.py`) did to the PC. `tools/alarm_trace.py` gives one verdict for each time (docs/SERVER.md "알람").
- **Seen on the way:** 일 끝나면 끄기 does not look at the alarms, so it can power the PC off with one ahead. Not changed; the trail
  names it (`poweroff`).
- **Rule:** `alarm_trace()` does no file work in the call (the hook's thread and a ring call it), and its failure is silent.
- **Limits:** this PC only, not the phone. An `auto` alarm that a phone has too is the phone's while the PC is away: the verdict is
  `phone`, not a miss, and whether the phone rang is not known here. The line of a sleep may be written after the wake, or never if the PC loses power asleep.
- **Not run:** a real alarm, a real sleep, or a muted speaker.
- **Lesson:** a `git rebase --exec` that stops halfway (here on a line-ending change) leaves HEAD in the middle, and `git push origin HEAD:master`
  then sent four of six commits. After a rebase and before the push: `git status` says no rebase is running, and `git diff <tested commit> HEAD` is empty.

### 2026-12-27: the phone's alarms leave the same trail (`AlarmTrace.java`, `server/Alarms.js`, `aimon_alarm.c`, `tools/alarm_trace.py`)

- **Ask:** an alarm left to the phone read as `phone` on the PC and nothing said whether the phone rang.
- **Now:** the phone writes its own steps, sends the end of the file to the server, Aimon on the PC fetches it every 10 minutes, and the reader prints it under
  the PC's steps with a verdict of its own (docs/SERVER.md "알람"). The privacy pages name it.
- **Rule:** the hooks only take the time and queue; everything else, the audio and notification questions too, runs on the trail's thread, and nothing is thrown at a ring.
- **Rule:** a line that has not come is not a step that did not happen: `unsent` until the phone's last sending is later than the ring.
- **Lesson:** `File.renameTo` replaces a file on Android and not on Windows, so a JVM test on the PC kept a file that never shrank: use `Files.move` with `REPLACE_EXISTING`.
- **Not run:** a real alarm on a real phone. The emulator's ring test (`AlarmTest.anAlarmRingsAndStopIsKept`) reads the trail of its own ring.

### 2026-12-27: the trail names the steps that never happened (`tools/alarm_trace.py`)

- **Ask:** an alarm failed to wake them a third time; a list of what happened hides what did not.
- **Was:** only the first step after the last line said NO LINE, so a missed wake-up showed `awake` and nothing of the sound and end; a phone with no line at all was only a note.
- **Now:** every expected step with no line is `MISSING` once its time has come, the rest `not due yet`; `resume` for a PC the power lines say slept through; the silent phone's steps too (docs/SERVER.md "알람"). No change to a ring.
- **Rule:** missing needs a time: flag a step only after it was due, and a phone's only up to its last sending.

### 2026-12-28: a copy button on every note (`aimon_notes.c`, `aimon_text.c`, `server/notes.html`, `NoteSheet.java`, `Tx.java`)

- **Ask:** "i need copy button for aimon note". The only copy was inside **Keep으로 보내기**, which also opens Keep.
- **Now:** **복사** puts the stored text on the clipboard unchanged (checklist `[ ]` / `[x]` lines too; an open edit gives what its field holds, unsaved). It never takes a running 실행 취소 away. Web: row, 보관함 and 고치기 panel (under 600 px an open row has it in the panel only: a fourth button left about 100 px of text), with the old `execCommand` way when the clipboard API is missing or refuses. Phone: row, 보관함 and the edit tools; Google's `content_copy` / `check` vectors; the toast only below Android 13, which shows its own. PC: a copy icon on the hovered or focused row, left of its menu button; 복사 in the note's menu; `Ctrl+C` on a selected note; a check for 1.5 s and 복사했어요.
- **Also:** on the PC **Keep으로 보내기** uses the same copy, and when the clipboard is refused it says so and no longer opens Keep. A row's text ends 36 px earlier, before the two buttons.
- **Checked:** `notes_preview.exe <folder> copy` (button, menu, `Ctrl+C`, an open edit, a running 실행 취소, a clipboard held by another program) on a window station of its own, so the user's clipboard is never touched; `notes_web_test.py`, `NoteSheetTest.copyLeavesTheNoteAlone`.
- **Rule:** never run two `notes_preview` / `notes_data_test` from one folder at once: they share the `.notes` file beside the exe and, in `copy`, one clipboard, and fail each other's checks. And a redraw of the web list while a note is open replaces its textarea, which breaks a Korean syllable being typed: change only the button.

### 2026-12-29: a locked keyboard always says so on screen (`notice.c`, `input.c`, `tray.c`)

- **Ask:** "when keyboard is locked by aimon vim, always show feedback on the screen for no confusion. always."
- **Before:** the lock's card was a notice: gone after about 2 s, none with `notices = 0` (only a balloon), and none when the card
  could not be drawn. A minute later nothing on screen told a locked keyboard from a broken one, only the grey tray icon.
- **Now:** a card at the top centre of every monitor's work area from the lock to the unlock (`lock_card_sync`), in the notice's
  look: **Keyboard locked** and the key that unlocks it (`lock_hotkey = none`: 아이몬 메뉴's PC settings). Click-through, never
  focused, shown with `notices = 0`, the pet hidden and Vim off or paused. While locked it is looked at every 500 ms: monitors,
  dpi, words, a card another top-most window covers, one that sank under ordinary windows, one cloaked or destroyed. Nothing
  changed, no window call. The bottom `NOTICE_LOCKED` card is gone; the key-while-locked and unlock notices stay.
- **Never silent:** the lock is taken on the input thread and drawn on the UI thread, so each lock has a number
  (`input_lock_gen`) and `notice.c` answers whether its card is up (`input_lock_shown`). `lock_watch` (250 ms, input thread) asks
  again and after 2 s without a card unlocks; `tray.c` then says why in a balloon (`input_lock_gave_up`). A locked or
  disconnected Windows session does not count.

## 4. Complete commit log (non-merge, oldest first)

### 2026-12-12: an alarm is added by a button, not by typing (`server/alarms.html`, `ClockAlarms.java`, `aimon_clock.c`)

- **The owner: "Remove adding alarm using typing, instead implement add alarm button. No one adds an alarm using manual typing."** The line of words ("내일 7시 반 기상") is gone from the web page, the phone's sheet and the PC's window; each has **알람 추가**. Web: it opens the editor with a new alarm. Phone: the system's time picker, then the new row opens for its days and name. PC: a draft at the top of the list (hour and minute by arrows or the wheel, the seven days), 저장 / Enter makes it, 취소 / Esc drops it.
- The timers are as before (chips, and a number or words on the 타이머 tab), and the server still reads words (`alarmAdd {text}`, `alarmParse`): older apps and the timers send them.
- **A large digit cut to "0":** the bitmap text trims what does not fit its box, so at the 130 % text size "03" became "0" in the draft. Found in `clock-preview`'s pictures, not by its checks.

### 2026-12-12: the phone's 캡처: 완료 off the camera hole, 취소 back on screen (`SnipActivity.java`)

Kim: "Done button is only camera in mobile. Also, no cancel from this snip". The top bar's one row was wider than the phone, so ✕ lay past the right edge, and its 완료 sat on the camera hole (the window is full screen with no limits, so the cut-out inset it waited for is not applied). Now one card at the bottom: the three tools, then 취소 and 완료, each an equal share of its row; hidden while a finger drags. `SnipEditorTest` opens the editor on CI's emulator.
- **Rule**: a full-screen overlay's buttons never go at the top edge (camera hole), and a row of text buttons shares its width by weight: labels differ by language, so a `wrap_content` row can push its last button off the screen.

### 2026-12-11: the phone's 캡처 (`Snip*.java`)

Kim: "on screen record module, add snipping tool (rectangle, free, window and entire screen option)". The phone's half (the PC's is `snip.c`; the keys `snip_hotkey`, `snip_mode`, `snip_save` are in `modules`, the server and web part is another commit). Details: docs/ANDROID.md "캡처, the snipping tool".
- The bubble's 화면 녹화 opens a menu, 캡처 first. The picture comes from the accessibility service's `takeScreenshot` when it is on (`canTakeScreenshot` added to `aimon_page_service.xml`; the service's description and `PA_BODY` now say it takes this one picture), else from one MediaProjection frame after the consent. Her overlay is hidden for that moment (`Snip.PetHider`). A black picture is a protected window: told, not saved.
- The editor has 사각형, 자유형 and 전체 화면; the phone has no 창. The arithmetic (`SnipGeometry`) is plain Java with a JUnit test that needs no device (`SnipGeometryTest`, 6 tests run on a JDK).
- The result: clipboard image through `SnipProvider`, Pictures/Aimon when `snip_save`, a notification with 공유 and 열기. Back, ✕ and leaving the screen keep nothing.
- Fixed in review: (1) the snip commit had dropped `launchMode="singleTask"` from MainActivity and AlarmActivity; rule: read the manifest's diff line by line. (2) The editor starts 120 ms after she is back: Android 15 starts an activity from behind another app only while an overlay of ours is visible. (3) A `takeScreenshot` that never answers falls to the consent way after 3 s, an editor that never opens is told. (4) The editor lets go of the picture before `complete` recycles it; the clipboard's file is replaced in one step. (5) `snip.c` named `ShellExecuteW` without `shellapi.h`: GCC 6.3 let it pass, CI's `-Werror` did not; rule: try a new C file on a `ci/` branch before master.
- Not run on a device or an emulator: `android_javac.sh` (names and types) and the JVM test only. `takeScreenshot` is limited to about one a second and an updated service may need its switch turned off and on to get the new capability: both fall back to the consent.
- **Rule**: a feature that adds a capability to the accessibility service updates its description (`page_service_desc`, `PA_BODY`) in the same commit: the system shows that text when the user switches it on.

### 2026-12-11: the PC alarm outlives Aimon (`Aimon.exe --alarms`), the slide and the sums (`aimon_alarm_guard.c`, `_ring.c`, `_sched.c`, `_owner.c`)

- **One process rings, by a mutex.** `Local\Aimon.AlarmOwner` (per Windows session) is held by the one process that runs the alarm worker, on the thread that took it
  (acquire and release on the UI thread). Aimon starts its worker only after it holds it; a guard that holds it is asked to leave through the event
  `Local\Aimon.AlarmOwnerRequest` (retry every 250 ms on a UI timer, never a wait). The guard honours the event only while a program is alive (`INSTANCE_MUTEX`), so a
  request left by a program that died changes nothing. Only a normal quit starts a guard at once. A crash or Task Manager leaves none until the next trigger: the task (kept up to date while Aimon runs, after every saved list) starts it 15 s before each later alarm, and a guard that starts then finds the mutex gone (a dead holder's is abandoned: the guard takes it). A ring going at that moment is lost; a ring going at a normal quit is handed over (`alarm_stop` counts it as work; the guard rings that fire again, up to 10 minutes late).
- **Quit starts the guard from a thread** (`launch_guard`; never `CreateProcess` on the UI thread: Windows checks an unseen exe there, and our own path names the new
  build) and the main window is destroyed after it launched, the mutex released last. Not at sign-out or shutdown (`WM_ENDSESSION` -> `alarm_session_ending`): the Task
  Scheduler brings the guard back after sign-in. The guard has no pet, no hook and no UI Automation, only its tray icon, the ring window and the alarm transport
  (`tailmon_alarm_transport_*`), and stays while the module is on and somebody is signed in (a signed-out identity three reads in a row ends it).
- **Task Scheduler backstop** (`alarm_sched_apply`): the task "Aimon alarms" (XML through `schtasks /Create /XML`, per user, `InteractiveToken`, `LeastPrivilege`, no admin) has
  a logon trigger and up to 8 time triggers 15 s before the next rings, `WakeToRun` = `alarm_wake`, `IgnoreNew`. It is rewritten after every `.alarms` save
  (a signature skips repeats) and removed by 알람도 끄기 or when this PC has nothing left to ring. It replaces the planned Run-key entry: a logon trigger does the same
  and a Run key cannot fire at a time. A signed-out or shut-down Windows rings nothing, the phone does.
- **The slide** (`alarm_slide`, default on): a ring window of its own (`aimon_alarm_ring.c`: topmost popup, bottom right, never closed by `WM_CLOSE`). The knob finishes at 85 % or on a
  fling; an early release springs back; a click beside the knob only nudges it. Enter or Space held 0.6 s fills the track (a keyboard way for those who cannot drag). Snooze is a
  tap. A hard 2 alarm opens three sums first (`a*b+c`), and its stop carries `mission:1` (kept in the `.alarms` `done` line, sent in `alarmDone`; the server refuses a hard 2
  stop without it); no snooze there. The guard always uses this window. Not done: a screen reader cannot reach the track (it is GDI-drawn).
- **`tools/aimon_swap.py` and `vim_post`:** the swap waits for Aimon's main window to go (`vim_post alive`), not for no `Aimon.exe` (the guard is one); `vim_post quit` quits the guard
  only when no Aimon is there. The new Aimon takes the alarms from the guard without a gap.
- **Mistake (2026-12-11): a test of the guard used the owner's real identity.** `SHGetFolderPathW(CSIDL_APPDATA)` ignores an `APPDATA` environment override, so a "no sign-in" test run
  listed the real account, wrote `Aimon.alarms` and registered the real task "Aimon alarms" pointing at the work tree (deleted again). Rule: a live guard test needs a private
  identity path or a throwaway account, never the owner's; until there is one, the guard's end-to-end (takeover, ring window, quit handoff) is checked by `tools/alarm_test.c`
  (private mutex names, a holder thread, the ring window and `INSTANCE_MUTEX` stubbed) and `alarm_sched_test` (a real private task), not on a live process.
- **The guard reads the list on its own clock** (`poll_ms`): it has no long poll (that is `tailmon_presence.c`'s), so it reads every 8 s while an alarm rings (a 끄기 on the phone
  must end it here), every 60 s otherwise and once 15 s before the next ring (an alarm deleted or moved elsewhere does not ring on). Rule: a process that rings without
  the presence workers needs its own refresh, or it rings what the account already changed. Module on/off tells the worker (`g_dirty`) so the task is rewritten or removed;
  `core_start` clears a leftover ownership request; `alarm_stop` starts the guard also when the worker did not join (it waits 15 s for the mutex).
- **`aimon_swap.py` always builds `tools/vim_post.exe`** and stops on an answer other than 0/1 to `alive`: an old binary answers 2 (unknown message) and the swap started a new Aimon beside a running one.
- **The PC's upcoming notice** (`notice_due`, `pre_show`; the phone's `Alarms.upcoming` on the PC): `pre` minutes (the alarm's own 미리 알림, default 30; 0 = none) before an alarm's next regular
  ring a card (`SECRETARY_CARD_ALARM_PRE`: the time, the name, "곧 울릴 알람", 이번만 건너뛰기, 열기) shows once per (alarm, ring), for a minute at most and never later than 30 s before the ring.
  Not for a timer, a device that does not ring it (`rings_here`), the skipped ring (the list leaves it out) or a 다시 알림 time (`Alarm.snooze`; `apply_done` sets it for our own answer,
  or the notice would announce the snooze). 이번만 건너뛰기 is a queued job `skip` in the `.alarms` file, sent as `alarmSet {patch:{skipNext:1, skipAt:<ring>}}`; the server answers `stored:false`
  when that ring is no longer the next (the alarm changed meanwhile) and a card says it was not skipped. 열기 opens the 알람 window (`clock_shown` keeps a second click from closing it). No pet:
  a tray balloon; the guard: its balloon with the time and the name (no buttons: it has no pet). A notice time already past (alarm made inside the window) shows at once.
- **Tray 모듈 → 알람 밀어서 끄기** (`IDM_MOD_ALARMSLIDE`, only while the module is on) switches `alarm_slide`; `NOTICE_SLIDE_ON/OFF` says what is on now and where it is switched back (`notice_state_changed`).
- **The task XML** is created with the sign-in trigger, and again without it when `schtasks` refuses (a PC whose policy forbids it keeps the times); the times are rounded to whole seconds
  before the XML and the signature, or the milliseconds that follow the clock difference rewrote the task on every list read. Rollback rule: a build that drops `--alarms` would start the whole
  program from a leftover task, so `main.c` keeps `--alarms` -> `return 0` in any older build.
- **Not run:** the ring window's looks and drag, a handoff with a real quit, a wake from sleep, a reboot, the upcoming card on a live pet (its logic is in `alarm_test`).

### Branches on `origin` (2026-10-30)

| Branch | Points at | Notes |
|---|---|---|
| `master` | `37b210c` | Release branch; the `latest` tag is here too |
| `element-hints` | `37b210c` | Where phases 2 to 7 were developed and merged |
| `usability-overhaul` | `0ebf562` | Phase 1 integration branch |
| `claude/relaxed-gates-osh5rb` | `08abd50` | PR #1 (release workflow) |
| `claude/serene-feynman-3zxeub` | `faf5234` | Agent session branch, merged |
| `claude/compassionate-keller-t659jq` | `e987c6a` | Agent session branch, merged |
| `bakup` | `cbdaf8c` | Unrelated prehistory (`m.c`) |

### `bakup` (prehistory)

| Hash | Date | What changed |
|---|---|---|
| `37fc028` | 02-10 | "int": `m.c`, Makefile, README, `.gitignore` |
| `b07d5c9` | 02-10 | Drag with `a` |
| `c3be97f` | 02-11 | Key-up always clears key flags; drag only with CapsLock on |
| `8bf3184` | 02-11 | Acceleration |
| `23758b6` | 02-12 | Clear velocity and accumulator when an axis goes idle (no coasting) |
| `59b091c` | 02-12 | Base speed tweak |
| `cbdaf8c` | 02-23 | Reinstall the hook and reset state on resume (`WM_POWERBROADCAST`); logging |

### `master`

Phase numbers refer to section 3. Merge commits: `a89f753`, `8126570`
(phase 1, worktree agents into `usability-overhaul`); `08abd50` (PR #1,
`claude/relaxed-gates-osh5rb` into `master`); `2a826f0` (`origin/master` into
`element-hints`); `8abb770`, `cf1fcbf`, `e583902`, `c4617c9`, `8fb609e`,
`8abcd74` (phase 6); `0979ae1`, `40657d6`, `30f7f62`, `735de23` (phase 7); the
last ten are all `worktree-agent-*` into `element-hints`.

| # | Hash | Date | Ph | What changed | Why / notes |
|---|---|---|---|---|---|
| 1 | `0964d95` | 03-02 | 0 | Initial `vim.c`, Makefile, README ("pq") | Single-file mouse control with a grid overlay |
| 2 | `c03c5e8` | 03-03 | 0 | Watchdog thread: reinstall the hook, restart the movement thread | Hook and thread silently dying |
| 3 | `0212997` | 03-04 | 0 | Suspend on session lock; reset motion after gaps over 2 s | Drift and stuck keys after lock or resume |
| 4 | `8f5d19c` | 04-10 | 0 | Hint hotkey `Shift+F` to `Alt+F` | Vim compatibility |
| 5 | `a267a1e` | 10-23 | 1 | `common.h` contract and `SPEC.md` | Contract first, so agents could build modules in parallel |
| 6 | `0f692d4` | 10-23 | 1 | `hint.c` grid overlay module | |
| 7 | `3217713` | 10-23 | 1 | `main.c`, `tray.c`, help window, README | |
| 8 | `fe00e2b` | 10-23 | 1 | `input.c`: hook, mouse mode, movement, indicator | |
| 9 | `0ebf562` | 10-23 | 1 | Integrate modules plus `config.c`; delete `vim.c` and `SPEC.md` | Review fixes: no hotkey while paused, Esc failsafe in the hook |
| 10 | `43063d0` | 10-23 | 2 | Contract for element hints | |
| 11 | `64a5805` | 10-23 | 2 | `uia.c` element scan, element mode, `uia_probe` | Label only clickable elements; settings `hint_mode`, `scan_scope`, `scan_timeout` |
| 12 | `c5e5472` | 10-23 | 2 | Withhold the left Alt while a menu is open | Menus close on Alt down, before the F arrives |
| 13 | `f6cb7d4` | 10-24 | 2 | Faster scan and painting; slow-app skip list; faster movement and scroll | Overlay opened in 15 to 50 ms; `scan_timeout` 1000 to 400 ms |
| 14 | `0bb6577` | 10-24 | 2 | Leave mouse mode on CapsLock press, not release | |
| 15 | `52e952a` | 10-24 | 2 | Count duplicate inner targets once in the container filter | Google result titles were dropped |
| 16 | `60df0e5` | 10-24 | 3 | `release.yml`, `build.bat`; drop duplicate `g_cfg` | GCC 10+ `-fno-common` link error |
| 17 | `92bf572` | 10-27 | 2 | `tools/hint_check` (CDP vs. scan) and the `g_scan_debug` hook | Measure misses instead of guessing |
| 18 | `af50fc5` | 10-27 | 2 | Keep actionable cards; clip to the largest Document | Clicks landed on the browser toolbar |
| 19 | `72e0cbb` | 10-27 | 2 | Only pattern-less list, table and tree items are wrappers; clip frames | Edits and Buttons have no pattern yet are clickable |
| 20 | `09b7fdb` | 10-28 | 4 | `Alt+hjkl` / `Alt+u/d` scrolling; text shortcuts; `snippet.c` | |
| 21 | `f90c515` | 10-28 | 4 | `Ctrl+Alt+L` keyboard lock, tray item, grey icon | |
| 22 | `673be4c` | 10-28 | 3 | Release cross-compiles on Ubuntu | MSYS2 lost `mingw-w64-i686-make` |
| 23 | `5b3d7e4` | 10-28 | 4 | Alt scroll to the nearest scrollable area; paste shortcuts by clipboard | `KEYEVENTF_UNICODE` lost the first characters in browsers and with the Korean IME |
| 24 | `faf5234` | 10-28 | 4 | Import and export in the shortcut editor | |
| 25 | `54c5551` | 10-29 | 4 | `#define WM_MOUSEHWHEEL` when missing | MinGW.org GCC 6.3 headers lack it |
| 26 | `56c6e10` | 10-29 | 5 | High-resolution waitable timer; absolute `SendInput` from a sub-pixel position | `Sleep(1)` ticked every ~6 ms, and relative moves went through "Enhance pointer precision" |
| 27 | `25e734f` | 10-29 | 5 | 8 helper threads; merge in completion order; ref-counted job | One slow window (Explorer, ~250 ms) held back the rest |
| 28 | `fcdc742` | 10-29 | 5 | Per-window scroll-area cache (8, LRU; 1 s fresh, 10 s stale) | 34 ms or more per Alt-scroll press |
| 29 | `e9f57b1` | 10-29 | 5 | Prescan when the hotkey's modifiers go down (`prescan`) | Labels ~4 ms after the hotkey instead of 50 to 110 ms |
| 30 | `267ab08` | 10-29 | 5 | Wait for the whole scan up to `scan_timeout` | The 100 ms after the first result lost slower windows |
| 31 | `1e8677d` | 10-29 | 5 | A second hotkey press rescans instead of opening the grid | |
| 32 | `3615694` | 10-29 | 5 | Scroll as a velocity stream once per display frame (`smooth_scroll`) | Replaces a whole notch, a 150 ms pause, then 40-unit chunks |
| 33 | `b54285f` | 10-29 | 5 | `Alt+u u` / `Alt+d d` jumps to the top or bottom (`scroll_end_tap_ms`) | Replaced later by `6622ce0` |
| 34 | `aad1eaa` | 10-29 | 5 | Glide to the end instead of a 64-event burst | The burst jumped in one frame with Windows animations off |
| 35 | `e04d6a0` | 10-29 | 6 | `vim.ini` and `vim.log` in `%APPDATA%\vim mouse` when the exe folder is read-only | Program Files installs |
| 36 | `394b361` | 10-29 | 3 | Manifest, `version.h`, icon, `build.yml` (`-Werror`, 32 and 64 bit) | |
| 37 | `4dda943` | 10-29 | 6 | `input_stop` before `uia_stop` on quit | Movement thread could be inside `uia_scroll_target` |
| 38 | `4b04fd5` | 10-29 | 6 | Raw input detects a removed hook; suspend on RDP disconnect or user switch; tray hints while paused | Windows removes slow hooks silently |
| 39 | `80970eb` | 10-29 | 6 | Replay queued keys through `hint_on_key`; no tray hints while locked; subgrid bound | Keys after a Tab now wait for the new monitor's scan; a ninth subgrid row wrote past `g_sub` |
| 40 | `8d7fcde` | 10-29 | 3 | Large icon sizes as PNG | 313 KB to 43 KB |
| 41 | `7d5de41` | 10-29 | 6 | Container search through a click-point grid | Every pair of candidates was compared |
| 42 | `4114c5f` | 10-29 | 3 | Draw the 256 px icon into its PNG | |
| 43 | `4dcbc6f` | 10-29 | 6 | Ignore `.claude/worktrees/` | Keep agent worktrees out of git |
| 44 | `6cf94df` | 10-29 | 6 | Repair a Run value that points at a missing exe | A moved exe left a dead autostart entry |
| 45 | `21aa24e` | 10-29 | 6 | Help window in balanced columns that fit the work area | The help window has to fit the screen |
| 46 | `2eebd25` | 10-29 | 6 | An unquoted Run value with spaces is one path when that file exists | `6cf94df` cut `C:\Program Files\...` at the first space |
| 47 | `4955523` | 10-29 | 6 | Read UTF-16 and ANSI `vim.ini`; keep comments before a section | Non-ASCII became U+FFFD and the editor saved it |
| 48 | `f0da5fd` | 10-29 | 6 | Type instead of paste when the clipboard is too large; refresh the editor on reload | The clipboard was wiped; rows mapped to the wrong shortcut |
| 49 | `348a968` | 10-29 | 6 | Slow skip per window (with pid), count all elements, exempt Explorer; wait for the foreground window up to 3 s | One slow Explorer window turned hints off for all of explorer.exe |
| 50 | `729e682` | 10-29 | 6 | Dropped scans do not judge slowness; WebView2 and CEF exempt; hotkey again forgets skips; redirect waits for refresh | Teams lost hints after Alt scrolling |
| 51 | `e987c6a` | 10-29 | 6 | Redirect only to areas in line with the pointer or within 64 px | Teams' chat list scrolled instead of the conversation |
| 52 | `8b0a194` | 10-30 | 7 | `scan_refresh` live label merging; an empty first scan retries up to 3 s | New or moved elements had no labels |
| 53 | `b9a8d6f` | 10-30 | 7 | Show a retried scan's active window at once; README wording | |
| 54 | `b474c89` | 10-30 | 7 | Bare keys outside text fields (focus worker); `Alt+h/l` back and forward; `Alt+,/.` sideways | `bare_keys`, `alt_nav` |
| 55 | `e51fecb` | 10-30 | 7 | A scan that finds nothing closes the hints; the grid only with `hint_mode = grid` | The grid opens only when asked for |
| 56 | `27e5efe` | 10-30 | 7 | Create every UIA engine under one lock; the scanner retries twice; log scan results | Concurrent engine creation failed about one start in three |
| 57 | `da32599` | 10-30 | 7 | The hook waits up to 100 ms for a pending focus answer; ignore other processes' focus events; keep the last good answer | Bare keys typed letters |
| 58 | `7855485` | 10-30 | 7 | Keep the scroll list warm (700 ms for 8 s); retry a failed scroll engine; reinstall the hook after 1 s | Bare scrolling waited up to 500 ms |
| 59 | `5ea3a61` | 10-30 | 7 | Tooltips and click-through windows are not menus; ComboBox or List without a Text pattern is not a text field | Chrome's link bubble disabled bare keys |
| 60 | `6622ce0` | 10-30 | 7 | `g g` / `Shift+g` scroll to the top / bottom (`key_scroll_end`); `u u` / `d d` just scroll fast twice | Same glide or jump as before, on vim's keys |
| 61 | `ba62724` | 10-30 | 7 | Send the bottom jump after Shift is released | Browsers read the held Shift and scrolled sideways |
| 62 | `37b210c` | 10-30 | 7 | Log why bare keys are off (`log = 1`) | Explorer still types after selecting a file (open) |
| 63 | `f01dca8` | 10-30 | 7 | `HISTORY.md` and `CLAUDE.md` | This guide |
| 64 | `1c2f611` | 10-30 | 7 | `CLAUDE.md`: push finished work to `master` | Every push to `master` republishes `latest` |
| 65 | `1c0a83b` | 10-30 | 7 | Ask Chromium's `OBJID_CARET` before UI Automation (`caret_visible`) | Bare keys scrolled in Zendesk's autocomplete fields: Chromium names the `aria-activedescendant` option as the focus |
| 66 | `35315a2` | 10-30 | 7 | Commit-log row for `1c0a83b` | |
| 67 | `ee4f7fb` | 10-30 | 7 | Tray "Update to latest version": download the latest release, rename the running exe to `.old`, restart with `--updated` (`update.c`) | Updating meant quitting, downloading and replacing `vim.exe` by hand |
| 68 | `7cf18c4` | 10-30 | 7 | Commit-log row for `ee4f7fb` | |
| 69 | `33a979f` | 10-30 | 7 | `keep_labels` (default 1): a refresh never moves, retires or lengthens a shown label; elements overlapping a shown one (IoU >= 0.5) get no second label; new ones get as many free labels as fit | Labels moved, changed letters or vanished between reading and typing them, so the user misclicked |
| 70 | `75ecb48` | 10-30 | 7 | Commit-log row for `33a979f` | |
| 71 | `f539e1f` | 10-31 | 7 | Alt keys act from `alt_resolve` with Alt still withheld (`alt_action_down`) | While a Chrome bubble (downloads, extensions, notifications) was open, the first Alt+j went to Chrome as Alt+J; only the second press scrolled |
| 72 | `e261176` | 10-31 | 7 | Commit-log row for `f539e1f` | |
| 73 | `46f5976` | 10-31 | 7 | Bare keys ignore Chrome's panels (`uia_chromium_panel`: a `Chrome_WidgetWin_*` owned popup without `WS_EX_NOACTIVATE` or `WS_EX_TOPMOST`); a panel's bare root focus counts as no text field | With the downloads or extensions panel open, bare `j`/`k` typed into Chrome; before `f539e1f` the replayed Alt had closed the panel |
| 74 | `27d9313` | 10-31 | 7 | Commit-log row for `46f5976` | |
| 75 | `be52799` | 10-31 | 7 | `Shift+g` scrolls to the bottom on press through UI Automation (`uia_scroll_end`: `ScrollPattern.SetScrollPercent`, own worker, 300 ms); the wheel after Shift release is only the fallback (`s_end_uia`) | The bottom jump waited for Shift to come up |
| 76 | `fac3443` | 10-31 | 7 | Commit-log row for `be52799` | |
| 77 | `515eb02` | 10-31 | 7 | After our own scroll, click, end jump or back/forward (`input_since_page_action`), the first scan of a Chromium window (`uia_chromium_window`) waits until `scan_settle` (default 650 ms) has passed; the prescan is skipped or dropped meanwhile. With `keep_labels`, `build_labels` plans codes for a quarter more elements (at least an alphabet's worth) and leaves those free | Labels sat where the page had been before a `j`/`k` scroll; the panel a hint click opened (Google account menu, Zendesk overlays) got no labels. Blink sends moved positions at most every 500 ms and new elements after 150 ms, and a full label code left no room for late elements |
| 78 | `965acd0` | 10-31 | 7 | Commit-log row for `515eb02` | |
| 79 | `443b135` | 10-31 | 7 | `filter_containers` counts only an element's own content: the run of candidates right after it in tree order whose click points are inside it (`content_end`). `log = 2`: every element of the active window with type, rect, name and why it was left out, plus every visible window (`detail_condition`, `detail_cache`, `DetailText`, written after the post); no prescan with `log = 2`; `uia_scan` takes a detail flag | Google's account menu and Zendesk's overlays still had no labels: their rows held the click points of the page links behind them and were dropped as containers. Not yet confirmed on Windows, hence the log |
| 80 | `dd1e12f` | 10-31 | 7 | Commit-log rows for `965acd0` and `443b135` | |
| 81 | `17d27bc` | 10-31 | 7 | Window (web dialog) and Menu elements are fetched; in web content the frames and the dialogs and menus that leave part of the page free are overlays, their content the run after them in tree order that touches them; `cover_overlays` gives an element whose click point is on an overlay it is not part of the largest part of it outside as rect and click point, or drops it under a later dialog or menu | Page elements under a panel kept labels that clicked the panel (Google's knowledge panel links under the account menu; ticket links under a Zendesk menu or modal) |
| 82 | `a7a6d9f` | 10-31 | 7 | `tools/ax_sim`: Chromium's real tree (headful, AT-SPI) through `uia.c`'s own filters, on Linux | The filters could only be tried on Windows; this found 17d27bc's fault and confirmed 443b135 |
| 83 | `c2ccce6` | 10-31 | 7 | Commit-log rows for `dd1e12f`, `17d27bc` and `a7a6d9f` | |
| 84 | `d53e87d` | 11-01 | 7 | `uia_probe`: `-d` (the `log = 2` lines for the active window), `-w` (wait before each run), `-o` (output file), time per run. `ax_sim` `google.html` `mode=ogs`: aria-hidden, visibility and height 0 together, as Google hides the account menu | `log = 2` needs a key press in the running program, which an agent cannot send (injected keys are ignored). On Linux the real hiding pattern still exposes the menu |
| 85 | `a5fb156` | 11-01 | 7 | Commit-log rows for `c2ccce6` and `d53e87d` | |
| 86 | `b7871de` | 11-01 | 7 | In a Chromium window, a web dialog or menu on the page with at most three elements of its own on screen (`popup_onscreen`) is asked for its offscreen descendants; `rescue_pick` takes back the enabled ones mostly inside it, clipped to it, when they are at least two and outnumber the on-screen ones, not one mostly under an on-screen element, and none when together they fill its rect exactly (a menu closed by height 0). Inserted after it in tree order (`els`, `scan_layout`). With `log = 2` they are marked "offscreen per Chromium, taken back". `ax_sim`: offscreen elements flagged, the same taking back, `INPUT=` replays a saved input | Google's account menu had no labels: on Windows its 17 rows were listed at the right places with IsOffscreen TRUE, while the dialog and its Close button were on screen. Chromium's IsOffscreen is the clipped walk of its stored tree, and a clipping box inside the menu stays stale there |
| 87 | `df9f64d` | 11-01 | 7 | Commit-log row for `b7871de` | |
| 88 | `03cb03e` | 11-01 | 7 | `scan_split` (default 1): a non-Chromium window's root children are fetched (Full element mode), Pane, Group and Custom containers down to depth 3 split again, a TitleBar gives its children but its MenuBar, every piece is a `TreeScope_Subtree` FindAll on the helper pool (a work-item queue per job, `work_sem`); the window's last item puts the pieces back in tree order and filters once (`scan_filter`). `uia_probe -1` | Asked for the fastest hints: our code is under 1 ms of a scan, the rest the apps' UI Automation. File Explorer 203 to 112 ms, Character Map 134 to 61 ms (medians); the system menu alone was 64 to 70 ms |
| 89 | `03d7dc9` | 11-01 | 7 | Commit-log row for `03cb03e` | |
| 90 | `12502dc` | 11-01 | 7 | `capslock_off` (default 1): the hook swallows every CapsLock press that is not the mouse-mode key; the input thread checks the state every 250 ms and after each CapsLock or modifier key-up (`caps_check`) and taps CapsLock off with `SendInput`, never with a modifier held, never injecting Shift, backing off 0.5 to 8 s when Windows drops the tap, not while paused or suspended | The user had to turn CapsLock off by hand: `Shift+CapsLock` passed through, and administrator windows, the lock screen, a paused program and the state at start were out of the hook's reach |
| 91 | `77ec7f4` | 11-01 | 7 | The settle wait asks the Chromium page to send its held-back changes (`uia_flush`: a UI Automation hit test) and ends when a flush finds nothing new, listening to `EVENT_SYSTEM_SCROLLINGEND`; scrolls the browser reports itself start it too (`scan_flush`); with a browser active its labels show as soon as it answered (`scan_ready`, `browser_first`, `ClickList.pending`); page actions record kind and point | Asked for radically faster browser hints: the fixed 650 ms after a scroll was the largest delay left, and physical scrolls were labelled where the page had been |
| 92 | `c33324e` | 11-01 | 7 | Review fixes to `77ec7f4`: the confirming flush 35 ms after a report, the first flush after our scroll at 230 ms, a report alone never ends the wait, back / forward keep the fixed wait (`PAGE_NAV`), the flush point over the page area, our own scroll's reports start nothing, a self-scrolling page is left alone for 10 s | An independent review found the wait could end mid-animation (a flush at once after a report found nothing new) and that a cursor over the toolbar flushed nothing after back / forward |
| 93 | `d742026` | 11-01 | 7 | Commit-log rows for `12502dc`, `77ec7f4` and `c33324e` | |
| 94 | `1b6a156` | 11-02 | 7 | `key_grid` (default `;`): while the hints are open, the grid instead of the labels and back (`toggle_view`, read before the key queue); `Alt` + label moves only; `Ctrl+Shift` + label middle-clicks; a right, double or middle click waits for Shift, Ctrl and Alt to come up (`click_when_free`, `TIMER_ACT_ID`, 3 s at most); a key typed into the hints consumes the withheld Alt; the status bar names the click kinds before a label is typed; the help always shows the grid | An element without a label meant editing `vim.ini` for the grid; move-only was only possible for the one remaining match; clicks went out with Ctrl or Shift still down, so Explorer toggled the selection and browsers opened a new tab |
| 95 | `2e8aad5` | 11-02 | 7 | Commit-log row for `1b6a156` | |
| 96 | `1514be3` | 11-02 | 7 | The wait for a Chromium page starts with our scroll, click or back / forward (`WM_APP_PAGE_ACTED`, once per 100 ms burst, `hint_page_acted`) and with a scroll the browser reports, hints open or not (`settle_poke`, `settle_arm`, `settle_rebase`); when it ends the tick is kept per window (`fresh_tick`) and a later open scans at once with its prescan; an open during it joins it (`g_settle_wait`); a wait ahead of the hotkey that runs out backs off 5 s (`SETTLE_BACKOFF_MS`) instead of marking the page restless. Browser windows search with `web_condition` (keyboard-focusable elements too, `scan_focusable`, default 1); `focusable_left_out` drops text, scroll areas, what lies outside the page Document and what covers over a quarter of it, and such elements are never actionable for `filter_containers`; `log = 2` says `focusable only: ...`. `tools/ax_sim`: focusable-only elements (actionable 2) and `focus.html` | "Still not fast enough" in Chrome: the wait only started with the hotkey, and the prescan was refused for 650 ms after any scroll, so a hotkey 300 to 650 ms after `j` paid a flush and the whole search. "Some labels don't appear on clickable elements": Blink gives a div whose click handler sits on an ancestor (React, jsaction) no Invoke pattern, only the focusable state with a tabindex |
| 97 | `999227e` | 11-02 | 7 | Commit-log rows for `2e8aad5` and `1514be3` | |
| 98 | `2d82ade` | 11-02 | 8 | `shutdown.c`: tray "Schedule shutdown" (in 15 / 30 min, 1 / 2 h, "At a time or after...": `23:30`, `90`, `2h`, `1h30`), `shutdown_at` every day (a tray cancel skips one day), `shutdown_warning` countdown window (Cancel, 10 more minutes, Shut down now off the keyboard), `ExitWindowsEx` with `SeShutdownPrivilege` (`shutdown_force` for `EWX_FORCE`); wall-clock UTC, a shutdown slept through by over 5 min skipped with a balloon, a late wake counts down in full; `parse_clock`; tooltip; `WM_TIMECHANGE`; `tools/shutdown_test.c` (`make shutdown-test`, built in CI) | Asked to "implement scheduling shut off computer". Checked under Wine: a fake-clock test and the real `vim.exe` driven through its tray commands; not on Windows |
| 99 | `2216b2a` | 11-02 | 8 | Review fixes to `2d82ade`: `WM_TIMECHANGE` keeps the last check time and a due `shutdown_at`; Cancel and `power_off` use up shutdowns close together (`consume_between`); Shut down now disabled for 1 s (`NOW_DELAY_MS`); `shutdown_warning` 0-300; clock set back closes the countdown; a one-off replaces only the next `shutdown_at` day and gives it back (`undo_replace`) | An independent review found a sleep with the countdown showing could shut down at once after the clock resync on waking, Cancel could leave a second countdown, and a 72 h one-off dropped three `shutdown_at` days for good |
| 100 | `009d671` | 11-03 | 9 | `uia_scroll_aim` (never waits; `SCROLL_AIM_*`) replaces the blocking `uia_scroll_target`; the movement thread polls it each tick (`aim_asking`, `aim_pt`, `aim_start_us`), starts every stream under the pointer at once and re-aims it, resending to the target what a tap sent to the pointer meanwhile (`scrOwed`); the UIA bottom jump alone waits; the `waiters` field is gone. `indicator_moved`: the pill follows each pointer move through one queued `WM_INPUT_IND_UPDATE` (`s_ind_posted`) | "Still don't feel natural and smooth, I don't want a laggy program": the pointer path measured exact on the user's machine, but every Alt / bare scroll press waited up to 500 ms on the movement thread (pointer frozen too), and the pill trailed on a 15 ms timer |
| 101 | `03cd1d4` | 11-03 | 9 | `scan_ahead` (default 1): the scan runs when the screen changes, ahead of the hotkey (`ahead_start` from `settle_done`, `hint_page_acted` with `AHEAD_DELAY_MS`, `fg_event_proc` with `AHEAD_SWITCH_MS`, `TIMER_AHEAD_ID`); kept as the prescan of kind `PRE_AHEAD` (`g_pre_kind`), adopted up to `AHEAD_MAX_AGE_MS` (3 s, the Alt prescan too, was 2 s), refreshed at once when older than `AHEAD_REFRESH_MS`; dropped by page actions, browser scroll reports, foreground and focus changes (two WinEvent hooks of `hint.c`) and keys that reached the app (`input.c` `ahead_key_passed`, `HINT_PREPARE_FORGET`); `hint_prepare` takes `HINT_PREPARE_*` | "Better, but not satisfied, especially on the navigator (f)": the scan is 100 to 140 ms here, but after a scroll `f` also waited about 330 ms for the page, all of it after the key |
| 102 | `d8d05b0` | 11-03 | 9 | `paint_blank`: the overlay is filled with the key colour before it hides (`hint_close`) and before it moves to another screen (`cycle_monitor`) | "The navigator appears twice (the first one flickering)": a window shown again composes what it last painted, and since `03cd1d4` the open paints only once its adopted labels are built, so a frame of the old labels showed first |
| 103 | `a630c0f` | 11-03 | 9 | The first flush after our scroll goes out 30 ms after the last wheel tick (`SETTLE_INPUT_MS`, was 230) from a flush thread of its own (`flush_worker`, `WM_APP_FLUSH_DONE`, `hint_flush_done`); a 15 ms grace after it returns replaces the 70 ms answer timer; a flush whose hit test did not reach the page (`flush_at`) is the only one that proves nothing; `scan_early` (default 1: Windows' animation effects off; 2 always; 0 never) starts the scan on the first flush that reached the page (`settle_early_start`, `settle_blocks`, `g_settle_stale`) and lets the next one confirm it | "Navigator speed on Chrome is still not satisfying, I use f right after scrolls": the log showed `f` 312 to 422 ms after the scroll, the wait ending at 350 and the scan after it; measured on Windows, Chrome scrolls without animation here (animation effects off) and the hit test's report comes with its answer |
| 104 | `207505f` | 11-03 | 9 | Commit-log row for `a630c0f`; `tools/flush_probe.c` kept (`make flushprobe`) | |
| 105 | `9d1a3e6` | 11-03 | 9 | `hide_pointer` (default 2000 ms): outside mouse mode the system cursors are blank (`SetSystemCursor` from `ptr_thread_proc`, `SPI_SETCURSORS` back), decided by `ptr_update` on the input thread (`ptr_schedule`, `WM_INPUT_PTR_UPDATE`, `PTR_TIMER`, `s_ptr_away` on lock and sleep); a `WH_MOUSE_LL` hook (`mouse_proc`) shows it for the real mouse (`LLMHF_INJECTED`, `own_move` with `s_own_x` / `s_own_y`); `ptr_forget_mouse` on leaving mouse mode and after a hint click. `click_return` (default 1): `mouse_click_at` puts the pointer back after the clicks unless mouse mode is on; `focus_clicked_at` records the click point | "While not activating CapsLock, disable the mouse pointer so I am not interrupted reading articles; and do not move the pointer to the point I clicked with the navigator". Checked here: blank arrow while running, the real one back after a graceful close, blank again after a restart |
| 106 | `14883fb` | 11-03 | 9 | `key_center` (default Enter) twice within `center_tap_ms` (300 ms): the pointer to the middle of the active window's monitor (`center_key_down` on the pass-through paths of `handle_down`, `s_center_ok` read at the first press, `WM_INPUT_CENTER`, `center_pointer` on the input thread); both presses still reach the app; shows the hidden pointer like the real mouse | "Enter twice for moving mouse cursor to the center": Enter cannot be swallowed, so the jump is a side effect of the second press, outside text fields or in mouse mode |
| 107 | `709bcb9` | 11-03 | 9 | Commit-log row for `14883fb` | |
| 108 | `f536827` | 11-03 | 10 | `labels_apart` (default 1): `place_labels` finds each label's box once, smallest element first, and `labelbox_apart` (`labelbox.h`, shared with `tools/hint_check.c`) moves a box that would cover a placed one right of it or below it (`HintLabel.box`, `placed`, `g_labels_replace`); `scan_hidden_checkbox` (default 1): a 1 px checkbox or radio button in a browser takes its label's box (`label_stand_in`: next sibling, previous sibling, parent Group within 64 px, `STAND_IN_MAX` 40), which needs elements with full references, so `find_all_window` fetches them (`full_cache`) for a window `full_memory` remembers and once more at the first sight of such a box (`tiny_boxes_listed`); the log = 2 cache is full too; `hint_check.mjs` counts a `<label>` whose control is hidden and the tools run with the app's browser settings | "The navigator is not appearing" on a Google result's title (the result block's label painted over the link's at the same corner) and on Naver Mail's "select all" label (the input is 1 px, the label a nameless Group that is not a control) |
| 109 | `8bca056` | 11-03 | 10 | Commit-log row for `f536827`; the Naver Mail "select all" label confirmed by the user | |
| 110 | `9ce3e54` | 11-03 | 10 | `pause_hotkey` defaults to `Alt+P` and takes two presses within `pause_tap_ms` (0-1000, default 300; 0 = one press): `handle_hotkeys` arms `s_pause_tap` on the first and toggles on the second, both swallowed, cleared by any other key and in `reset_key_state`; `pause_label` shows "Alt+P P" in the help and the tray menu | "Add shortcut for pause/restart vim navigator", asked as `Alt+0 0` and corrected to `Alt+p p` |
| 111 | `5c687e5` | 11-03 | 10 | `draw_element_label` drops the typed prefix: only the characters still to type are drawn, in a box shrunk from the right of the placed one (`match_fg` now colours the grid's typed row letter only) | "Instead of shadowing the typed char, remove the typed char of the navigators so I can view it more cleanly instead of overlapped big boxes" |
| 112 | `29def43` | 11-03 | 10 | A bare `g` that typed because the focus was not known yet still arms `g g` (`s_bare_asked` set by `bare_key_ok`, read on the pass-through path of `handle_down`); the second `g` jumps only where the answer by then is "no text field" and types otherwise; `scroll_end_tap_ms` defaults to 500 (was 300); `log = 1` writes the tap timing and the reason a second tap did not jump | "Sometimes g g doesn't work at once so I have to press this twice": right after a hint click (`FOCUS_CLICK_DELAY_MS` and the classification) or on a page still loading, the first `g` reached the app and the second only armed, so the top needed `g g g` |

| 113 | `c85c40f` | 11-03 | 11 | `add_unlisted_windows`: the scan's window list takes the foreground window and whatever `WindowFromPoint` hits on a 64 px grid of the monitor (`BAND_STEP_PX`, `BAND_MAX` 8) when `EnumWindows` left them out, in front of the listed windows, ordered by `GetWindowBand` (`window_band`; `WinInfo.above`, `log = 2` says "above the desktop band"); `window_info_fill` is the shared window check; `make uiaccess` builds `vim-uiaccess.exe` with `vim.uiaccess.manifest` (`vim.rc` `#ifdef UIACCESS`), `tools/uiaccess_setup.ps1` signs and installs it, `app_has_uiaccess` (TokenUIAccess) is logged at start and stops the tray update | "My vim cannot trace system UI (notification, system app etc) with navigator": the Start menu, Search, the notification centre and banners sit in z-order bands above the desktop, unseen by `EnumWindows`, and the overlay cannot be drawn above them without UIAccess |
| 114 | `45e8e6c` | 11-03 | 11 | `key_center` defaults to `0` (was Enter) | "Change centering shortcut from enter twice into 00" |
| 115 | `fe9d22c` | 11-03 | 11 | `Alt` + `key_center` twice (`alt_center_down`, both Alt paths, both taps swallowed) jumps anywhere; the bare first `0` arms unless the focus is a known text field and the second waits `BARE_WAIT_MS`; a second tap (`g g` or `0 0`) that typed while the focus was still being asked for is deferred (`tap_defer`, `TAP_DEFER_MS` 1000) and acts from `tap_answer` on `WM_INPUT_FOCUS_ANSWER`, posted by the focus worker through `uia_focus_notify` after every answer, if the answer is "no text field", the focus window is the same and no other key came; a digit `key_center` also matches its number-pad key; `log = 1` says why a tap did not jump | "00 doesn't work though; make alt + 00 also work" and "sometimes gg doesn't move to the top, i have to retype them": the second tap landed while the focus answer was still pending (right after a hint click), so both typed and only a third and fourth tap jumped; confirmed working by the user |
| 116 | `c64baeb` | 11-04 | 11 | `uia_scroll_end` takes a `top` flag (`scroll_end_at`: percent 0, `UIA_SCROLL_END_ABOVE`; an element already at the top chains to its parent) and the movement thread asks it before any top jump (`idx == 4`, after the scroll-target lookup like the bottom); the wheel glide goes out only where it finds nothing to scroll; `tap_answer` aims the deferred `g g` with `alt_scroll_auto`; `log = 1` writes which route the top took | "Still gg doesn't move to the top, instead some frames up. It often occurs at initial try": the jump started, but the 64-delta wheel glide came out in Chrome as a few screens up, then nothing, while the bottom through `SetScrollPercent` (`be52799`) never did; the Chrome-side step was not pinned down, the route was; confirmed working by the user |
| 117 | `2c9e4d0` | 11-04 | 12 | The default `alphabet` is `asdfhjklqwertuopzxcvbnm` (home row, top row, bottom row, in keyboard order; was the alphabetical `abcdefhjklmnopqrstuvwxz`), the same in `tools/hint_check.c`; the ini template says the first letters begin every two-letter label | "When it comes to navigator alphabet combinations, as I know vimium uses left hand friendly pattern. I can be wrong so investigate and if there's better option for it, apply that": Vimium's `sadfjklewcmpgh` is the home row of both hands first (Surfingkeys is the left-hand-only one); `build_labels` makes the alphabet's head the two-letter prefixes, and alphabetical put `b` and `c` there |
| 118 | `78cee46` | 11-08 | 13 | `touchpad_off` (default 1, `touchpad.c`): the touchpad is off while vim mouse runs and is not paused, back on when paused, quit or the setting turned off; `tp_state` reads `SPI_GETTOUCHPADPARAMETERS`, `press_toggle` injects Ctrl+Win+F24 only with no modifier physically down, `step` checks the result after `TP_CONFIRM_MS` (600 ms, two presses at most); `main.c` calls `touchpad_update` at start, on `WM_APP_STATE_CHANGED` and reload, `touchpad_stop` in `WM_DESTROY` after `input_stop` | "while vim is enabled, disable touchpad": `SPI_SETTOUCHPADPARAMETERS` ignores `touchpadEnabled`, so the switch is the touchpad key's shortcut |
| 119 | `4ef8776` | 11-08 | 14 | `scan_loading` (default 1): `uia.c` `page_busy` (MSAA `STATE_SYSTEM_BUSY` of the largest visible page window through `WM_GETOBJECT`, `msaa_state`, asked before the foreground search) fills `ClickList.page_busy`; `hint.c` `load_note` keeps the hints open up to `LOAD_LIMIT_MS` (10 s, `scan_hard_limit`) with "Page loading" in the status bar, `load_watch` hooks `EVENT_OBJECT_SHOW`..`EVENT_OBJECT_REORDER` and `IA2_EVENT_DOCUMENT_LOAD_COMPLETE` of the page window's process while watched, `load_content_in` refreshes at once, `relabel_all` makes labels shown while busy afresh unless a label key was typed; `tools/load_probe.c`, `load_probe.mjs`, `vim_post.c` (`make loadprobe`, also in CI) | "when browser loading is slow, navigator cannot find clickable elements during that": a loading page has nothing in its tree until its first content arrives, so the hints labelled only the toolbar or closed after 3 s |
| 120 | `aa3ce3f` | 11-08 | 15 | `esc_unfocus` (default 1; 2 adds Electron and WebView2 apps): `input.c` `unfocus_key_down` arms a plain `Esc` on its way to the app (no menu open, focus not known to be outside text fields), `unfocus_cancel` on any other key and in `reset_key_state`, `handle_up` sends the release; `uia.c` `uia_focus_leave_down` / `_up` / `_cancel` (under `g_fx_cs`), `leave_step` in the focus worker's loop: `leave_look` at the press (browser by `browser_process`, text by caret or `focus_element_kind`, a focused option or an expanded combobox keeps the focus, target `leave_document_above` or `leave_page_document`), `leave_act` after `LEAVE_AFTER_MS` (same focus window, still text, `SetFocus`, `uia_focus_changed`); typed `SetFocus` and `GetFirstChildElementBuildCache` in the vtables | "implement new function: pressing esc disables current text input focus entirely": after typing in a field the keys without Alt needed a click on the page |
| 121 | `806f361` | 11-08 | 15 | `leave_look` no longer keeps the focus for an open suggestion list (a focused option or an expanded combobox; `leave_expanded` and the ExpandCollapse cache properties removed): the page gets the `Esc` first and closes its list, the same press leaves | "on google search, i have to press esc twice": a click into Google's search box opens its suggestions every time |
| 122 | `6c41854` | 11-08 | 16 | `magnet` (default 200 ms, 0-1000): `movement_thread` pauses a held move where `cursor_is_hand` (`GetCursorInfo` against `LoadCursor(NULL, IDC_HAND)`) first shows the hand (`magHold`, `magArmed`, `was_still`), freezing velocity and hold time; release, another move key, Shift or a drag end it; `MagTrail` / `mag_trail_at` take the pointer back by the app's lag when the hand goes off during the pause (`MAG_MAX_LAG_US` 100 ms); help row, ini template | "when mouse pointer changes to finger ... slightly stop instead of just passing by the element ... like magnetize function of adobe premiere pro" |
| 123 | `124dcb1` | 11-08 | 17 | `hold_unfocus` (default 300 ms, 0-2000): `input.c` `hold_key_down` on the pass-through path of `handle_down` (bare scroll key, no modifier, no menu, focus not known outside text fields, `hold_window_ok` browser window) marks the key `OWN_HOLD` and calls `uia_focus_leave_hold`; `hold_repeat` holds repeats back until `uia_focus_leave_result` says `LEAVE_NO`; `hold_cancel` on any other key or modifier, in `alt_resolve` and `reset_key_state`; `hold_key_up` passes the release; `hold_answer` on `WM_INPUT_FOCUS_ANSWER` starts the scroll on `LEAVE_DONE`. `uia.c` `leave_arm`, `g_lv_hold_ms`, `g_lv_res_seq` / `g_lv_res`, `leave_result` (posts the focus message on `LEAVE_DONE`), `leave_step` looks at a hold only after `hold_ms`, `leave_erase` (Backspace in a page, Esc in the browser's UI, `LEAVE_ERASE_MS` 30) before `SetFocus`; help row, ini template | "let pressing d, j, k, u for long enough disable text input focus. focus on usability so the duration must not be too long." |
| 124 | `b5cf4e4` | 11-08 | 18 | `touchpad_update` turns the touchpad on while the keyboard is locked (`input_is_locked`) and off again after unlocking; `modifiers_down` also asks `input_modifier_held` (the hook's `s_down`), since the lock swallows the unlock chord's Ctrl and Alt from `GetAsyncKeyState` | "while ctrl + alt + l is enabled (keyboard lock), allow touchpad" |
| 125 | `650f11e` | 11-08 | 19 | `Alt+=` / `Alt+-` (`key_zoom_in` / `key_zoom_out`, `=` / `-`; alone in mouse mode): `zoom.c` injects two touch contacts either side of the pointer (`InjectTouchInput`, own `VmTouchInfo` declaration, size checked at compile time) and spreads or pinches them every 8 ms while held on its own thread (`zoom_thread`, `pinch`, `grip_place`: 160 to 640 DIP, the 32 DIP slop jumped at once, `zoom_speed` default 150 %/s, a tap one 1.25 step, re-grip at a limit); `pointer_back` after each grip; `mouse_proc` ignores touch's mouse messages (`MI_WP_SIGNATURE`); `zoom_cancel` in `reset_key_state`; help rows, ini template | "alt+= or - to zoom in and out just like with gathering or spreading with touch pad using two fingers on a current mouse pointer ... it's different from ctrl + = and -" |
| 126 | `4010e8d` | 11-08 | 19 | `zoom_key_down` takes Alt with or without Shift (`=` is the `+` key), before the other Alt keys in `handle_down` and in `alt_resolve`; `zoom_key_action` adds the number pad's `+` / `-` to the default keys; `ZOOM_NEAR_DIP` 240 (was 160), `ZOOM_FAR_DIP` 800 (was 640) | "alt + - works well while = doesn't": Alt + Shift + `=` reached the app, and zoom in started near Chromium's 125 DIP pinch minimum |
| 127 | `c8d1868` | 11-08 | 19 | `log = 1` traces the pinch: `zoom_key_down` logs every `=` `-` `+` press with its modifiers and match, `grip_end` each lift (reason, ms, frames, spread); a failed `InjectTouchInput` (down, move, up) is logged with its error always | "not work at all", while the build with the previous fix had 0 downloads |
| 128 | `58b40b4` | 11-08 | 19 | The help window's title and `vim.log`'s "main: started" line carry the build's date and time | "not at all" from a build that had not been downloaded; nothing showed which build ran |
| 129 | `1560515` | 11-08 | 19 | `zoom_layout_vk` (top of `handle_key`): a key on a zoom key's scan code with another VK counts as that zoom key when the zoom takes it (Alt alone or with Shift, not paused), its release while that key is down; the Korean layout sends `Alt` + `=` as `VK_JUNJA`. `tools/zoom_probe` (zoom.c without the hook), `tools/key_probe` (hotkey owners; hook and raw input view of Alt, `=`, `-`), `vim_post quit`; Makefile `zoomprobe` / `keyprobe` | "on the main keyboard, - works but still not =" (number pad worked)
| 130 | `e067401` | 11-09 | 20 | `magnet_skip` (default 500 ms, 0-5000): `movement_thread` starts no magnet pause once the longer of `holdX` / `holdY` (the acceleration's hold time, frozen while paused, zero after a release) has reached it (`far_move`); a running pause is not cut short | "if pressing key is longer than a specific time, skip magnetize" |
| 131 | `f9313f9` | 11-10 | 21 | `input.c`'s power window posts `WM_APP_TOUCHPAD_WAKE` on APM resume, unlock / connect and `GUID_CONSOLE_DISPLAY_STATE` off to on; `touchpad_wake` (2 s later, not on the lock screen) presses the touchpad on and off again (`s_resync`) when it reads off, off when it reads on | "after my laptop sleeping and waking up, touchpad enables even though vim is working" |
| 132 | `40d423a` | 11-12 | 23 | `alt_unfocus` (default 1): `input.c` `alt_unfocus` after the Alt scroll, scroll-end, zoom and center keys (`uia_focus_leave_alt`, `LV_ALT`: armed already released) and at the hint hotkey (`uia_focus_leave_hint`, `LV_HINT`: the worker keeps the focused element in `LeaveState.field`); `hint.c` reports the end with `uia_focus_leave_hint_done` from `hint_close` (no click), `act_at` and `act_flush` (after the click plus `LEAVE_CLICK_MS`, 150); `leave_act` compares the focus with the field (`CompareElements`, typed); `LEAVE_HINT_MAX_MS` (60 s); `g_lv_kind`, `g_lv_after_ms`; help row, ini template | "just like esc, disable input with alt. which means for ex after i use alt+f any input focus is disabled" |
| 133 | `a4c1e5b` | 11-12 | 22 | `input.c` `mouse_proc` keeps the pointer's last place from moves not made from touch or pen (`s_rest_pt`) and a touch's down point (`s_touch_down_pt`, `MI_WP_TOUCH`, not injected); at the lift it posts `WM_INPUT_TOUCH_EDGE`, and `touch_edge_tap` moves the pointer back (`own_move`) when the tap went down within `TOUCH_EDGE_PX` (16) of its monitor's top and up within `TOUCH_LIFT_PX` (48) and the pointer is still where it ended; the mouse hook is installed whenever the session is ours (`ptr_hook_update`) | "mouse pointer is at the top of the screen frequently even though i haven't moved it", "i think the trigger is closing laptop lid" |
| 134 | `b3fd185` | 11-12 | 23 | `uia.c` `leave_page_document` without a visible `Chrome_RenderWidgetHostHWND` calls `leave_tree_document`: `FindFirstBuildCache` (now typed) for the class `MultiContentsView`, then for a Document not offscreen in it (from the window, and focusable, without it); `UIA_ClassNamePropertyId` | "not work in search bar (ctrl+l)" |
| 135 | `5f68ad7` | 11-12 | 23 | `uia.c` `scan_filter`: a Chromium window without a visible page window (`no_page_window`) and no kept target in the page asks `tree_page_loading` (`MultiContentsView`, the shown `Chrome_WidgetWin_1` pane, the `Chrome_RenderWidgetHostHWND` Pane, its Document: empty rect or no children = loading) into `ScanResult.page_busy`, merged for the foreground window; `hint.c` `g_load_poll`, `LOAD_POLL_MS` (250) re-arms `TIMER_LOAD_ID` from `load_note` while busy; `ego.exe` in `browser_process` | "Yes, rebuild it" (the loading watch in a Chrome without a page window) |
| 136 | `2805ddb` | 11-15 | 24 | `touchpad.c`: the goal is off only inside the key window (`s_active`, `touchpad_key` on `WM_APP_TOUCHPAD_KEY` from `input.c` `touchpad_note_key` in `scroll_press` / `move_press`), back after `touchpad_back_ms` (10000) with a held key polled through `input_keys_steering`; `GOAL_ON` only when ours (`set_ours` at our press, kept in the registry as `TouchpadTurnedOff`); `begin_goal` waits out the last press (`s_settle`) | "after scrolling using d, u, j and k ... for 10 secs, return to default touchpad setting" |
| 137 | `a355d0a` | 11-15 | 25 | `touchpad.c` ends the off window in mouse mode (`input_mouse_mode_active`) and on `touchpad_release` (`hint.c` `act_at`); `input.c` `touchpad_note_key` skips mouse mode and `move_press`; `mouse_proc` real moves go to `mouse_exit_move` (`s_exit_anchor`, `mouse_exit_px`, quiet while move keys are held or `MOUSE_EXIT_QUIET_MS` after `own_move`), `WM_INPUT_MOUSE_EXIT` -> `mouse_exit_leave` | "enable touchpad when caps lock is on ... disable the caps lock when move mouse using touchpad"; "back to default of touchpad after using click elements" |
| 138 | `80bd404` | 11-15 | 25 | `touchpad.c` `mouse_mode_off`: the goal is off for the whole of mouse mode (and the wake re-sync counts it), back at once when it ends | "my mistake. disable touchpad while using caps lock" |
| 139 | `35de9d6` | 11-15 | 25 | `mouse_exit_px` removed: `mouse_exit_move`, `mouse_exit_leave`, `WM_INPUT_MOUSE_EXIT` and `s_own_tick` gone from `input.c`, the setting from `config.c`, `tray.c` and the README | "you determine it" |
| 140 | `6bd7f73` | 11-15 | 26 | Phases 24 and 25 undone (code and README back to `f623131`); `touchpad_hotkey` (Alt+T): `handle_hotkeys` posts `WM_APP_TOUCHPAD_TOGGLE`, `touchpad_toggle` flips `s_flip`, `want_off` = `touchpad_off` XOR it (dropped when a reload changes `touchpad_off`) | "return to the first. disable touchpad entirely while vim is working. enable/disable using alt + t" |
| 141 | `942c39a` | 11-16 | 27 | `main.c` `leave_starters_job` (in a job that allows breakaway and not started by Explorer: `CreateProcess` of itself with `CREATE_BREAKAWAY_FROM_JOB` and `--nojob`, then exit); the run record `<settings>.run` (`run_record_start`, cleared in `WM_DESTROY` and `WM_ENDSESSION`), `log_always`, the "ended last time" / "crashed last time" balloons; `crash_filter` and `crash_note_thread` (pointer back, exception and module offset to the record and `vim.log`); `app_log` returns at once with `log = 0` and no debugger | "sometimes the program crashed without warning. improve the entire code including speed and efficiency, find the culprit" |
| 142 | `279ae95` | 11-18 | 28 | `scan_watch` (default 1): `hint.c` `content_watch` from `start_scan` and `adopt_prescan` hooks the page window's process for the whole open (`page_watch`, shared with `load_watch`, plus `EVENT_OBJECT_LOCATIONCHANGE`); `load_event_proc` posts `WM_HINT_CONTENT` (`g_load_gen`) and `load_content_in` starts `refresh_for_content` on it, or holds the report while a refresh's active window is still out (`g_refresh_out`, `g_content_again`, `refresh_answered`); `refresh_now` for the rest; `content_answered` logs "N new labels M ms after the page reported them"; `build_labels` records its expanded prefixes (`g_planned`) and `alloc_pass` keeps them prefixes (`planned_prefix`); `tools/late_probe.c`, `late_probe.mjs`, `make lateprobe` | "some navigators appear late in chrome. i need the fastest reaction" |
| 143 | `041b6db` | 11-18 | 29 | `scan_flush` with `scan_watch`: `uia.c` `uia_flush_page` gives the flush thread a second slot (`g_fl_page`, `g_fl_every`) and `page_flush` hit tests the watched page window through MSAA every 30 ms (`IAccessibleMsaa` up to `accHitTest`, `msaa_object`, `msaa_hit`); `hint.c` `page_watch` starts it (`PAGE_FLUSH_MS`, `g_load_flushing`) and `load_unhook` stops it; `main.c` `stamp_line` adds ms at `log = 2`; `late_probe.mjs` `offcanvas`, `jsanim`, `--lead`, log lines per open | "Also speed up menus that slide in by animation?": "Yes, do it" |
| 144 | `ea322fb` | 11-18 | 30 | `magnet_skip` counts the press by the clock: `movement_thread` keeps `magPressUs` (a move key down with none held, `magPrevKeys`) instead of reading `holdX` / `holdY`; once `magnet_skip` ms have passed no pause starts and a running one ends (`far_move` in the hold branch, no trail step back then) | "skip magnetize function after pressing h j k l for 0.5 sec after caps lock on" |
| 145 | `39b0850` | 11-20 | 31 | `input.c` `touch_message` (from `mouse_proc`): a real touch that begins within `touch_top` (new setting, default 80) pixels of its monitor's top has its mouse messages blocked (a release only where its press was; a lost lift ends after `TOUCH_GAP_MS`); `touch_edge_back` puts the pointer back at `s_rest_pt`, at once and after `TOUCH_RECHECK_MS`; `touch_edge_tap`, `TOUCH_EDGE_PX`, `TOUCH_LIFT_PX` gone; ini template, help row, README | "while i'm closing the lid, i accidentally touch the upper screen which triggers the mouse point to the position. block this behavior" |
| 146 | `be1f0be` | 11-20 | 31 | `input.c`: the power window registers the touchscreen as raw input (`register_raw_touch`, 0x0D/0x04, `RIDEV_INPUTSINK`); `raw_input_check` hands HID reports to `touch_raw_note` (`TOUCH_TIMER` 15 ms until `TOUCH_QUIET_MS` 300 quiet); `touch_raw_check` puts the pointer back at `s_rest_pt` when a touch's first move lands at the top, else takes the touch's end as the new rest | "same though. i think it's related to chrome bar" |
| 147 | `58d0fc9` | 11-20 | 32 | `input.c` `focus_key_passed(vk, mods)`: a key passed with Ctrl / Alt / Win or a typing key while the answer is not `FOCUS_TEXT` calls `uia_focus_changed(FOCUS_TYPED_DELAY_MS)` (400); also from mouse mode's modifier pass-through | "from zendesk, searching macro get inputs (shortcut ctrl+shift+m). sometimes, if i focus that and type fast, hjkl works without alt which is not intended" |
| 148 | This commit | 11-28 | Tailmon | Sample the prepared walk by distance and the rest sequences by elapsed time, rebake denser core motions, and vary idle accents and gesture lengths | Kim requested smoother walking and sleep entry plus much more varied idle |
| 149 | This commit | 11-28 | Tailmon | Restore the source stride spacing, animate the loaf and stretch recovery, and triple the packaged frames with shared-palette block compression | Kim reported a limp, a static pre-nap pose and a stray cel after stretching |
| 150 | This commit | 11-28 | Tailmon | Add 24 newly drawn animation PNGs, source sheets, and playback between idle breaths | Kim specified new standalone animations drawn with GPT Image |
| 151 | This commit | 11-28 | Tailmon | Add drawn entry, middle, and recovery poses and connect some adjacent idle routines | Kim requested more frames and smoother bridges between actions |
| 152 | `bd8589d` | 11-28 | Tailmon | Carry the floor contact, not the box centre, through ghosted intervals; hold the neighbouring drawing when the halfway frame is clean | Kim found the new routines mostly awkward; 40 of 192 intervals cannot be interpolated |
| 153 | This commit | 11-28 | Tailmon | Use 40 drawn halfway poses in the gaps RIFE cannot follow, each fitted to its neighbours | Kim had GPT Image draw them after the routines still snapped |
| 154 | This commit | 11-30 | Tailmon | Report held poses as drawings, not keys (right-facing grab on Android); touch slop and lift (`tm_core_set_touch`); `tools/core_sim.c` in the release CI | Kim: "grabbing animation is not played" in the app |
| 156 | This commit | 11-30 | Aimon | The phone's tap opens the PC bubble (`PetBubble`): same look and items, 이동 멈춤 (`nRoam`), 제자리로 (`nPlace`), PC로 보내기, 바로가기 편집 (`ShortcutsEditActivity`), Share → 바로가기 (`ShareActivity`) | Kim: "always sync options of pc to app including ui, 위치고정, pc 로 내보내기 etc" |
| 155 | This commit | 11-30 | Aimon | Google sign-in accounts (`server-login/`, `loginStart`/`loginDone`/`loginPoll`), exp 1 per 60 s on a lit screen (`shownMs`, `credit_`), tray sign-in and EXP, Android sign-in and a 150 dp pet, Shift twice in text fields | Kim: "registration and login using google account", "1 exp per 60 secs", "bigger on mobile", "shift+shift without alt" |
| 157 | This commit | 12-01 | Aimon | Android updates install without the 탭해서 설치해요 notification: `UPDATE_PACKAGES_WITHOUT_USER_ACTION` in the manifest (setRequireUserAction is ignored without it) | Kim: "let aimon automatically install updates rather than tapping from notification bar on mobile" |
| 158 | This commit | 12-02 | Aimon | Modules (`[modules]`, account document `modules`, `zsync.c` `MOD_KEYS`, `config_save_value`, `setModules`, the web 모듈 card, the tray 모듈 submenu); Vim off (`s_vim_off`, `vim_idle`, `input_vim_apply`); the screen recorder `recorder.c` (Desktop Duplication, PrintWindow, Media Foundation H.264/AAC, WASAPI loopback, REC label) and `tools/record_test.c` | Kim: "set vim as a moedule of aimon ... add screen recording module ... ctrl+alt+r and it's editable" |
| 159 | This commit | 12-02 | Aimon | Dambi's egg ships: egg_idle 4x cells on cell 0's base, egg_wobble's 4x ends = idle cell 0, egg repacked (worst seam 2.6 %), `dambi-egg` back in `packs.list` | Kim: "even after calling dambi egg, nyamo remains to the screen and the egg not visible" |
| 160 | This commit | 12-03 | Aimon | Damkong and Dambi ship as `preview` (packs.list, release warnings); `aimon_packs.c` applies only the latest request and rechecks fallbacks; the switch teleport (`tm_core_morph_*`, `swap_step`, `beginSwap`/`stepSwap`); phone size per stage and paint buffers that grow; the summon widget (`aimon_widget.c`, `SummonWidget.java`, `tm_core_still_frame`); silent PC update (`Aimon.exe.sha256`, `AIMON_BUILD_TIME`); pet names and the 이름 변경권 (server, web, `aimon_name_test.mjs`); deploy warns without an admins file | Kim: "switching aimon doesn't update to the selected aimon", "make every aimons to teleports with effect", "leave small modern designed widget on the screen", "implement name change function" |
| 161 | This commit | 12-03 | Aimon | An open bubble stops a walk on the spot (`advance_pet` PET_WALK -> PET_SETTLE, no brake) and ends a turn before its walk; `species_sim` `check_bubble` allows 0 px | Kim: "when bubble chat is opened, don't let aimons move around" (the 8-69 px brake still moved her) |
| 162 | This commit | 12-03 | Aimon | Back from a dark screen teleports in (phone `fromDark`, PC park leaves `g_lease_hidden` FALSE); the PC widget shows over maximized windows (`fullscreen_in_front` skips `IsZoomed`) | Kim: "when i turn on my mobile screen, show teleport effect", "i don't see widget from pc when aimon is on my phone" |
| 163 | This commit | 12-03 | Aimon | The phone's summon widget stays up while the screen is off (no `screenOn` in `refreshWidget`; a dark screen without her counts as parked; `apply` refreshes it) | Kim: "even when my mobile and pc screen is off, the summoning icon should be there" |
| 164 | This commit | 12-03 | Aimon | She stays drawn on a parked (dark) screen and carries on at screen on (phone `parkedHere`, PC `g_parked`); the PC takes a free Aimon on any input (`TP_EV_TOUCH`); shown ahead of the claim (`show_ahead` / `showAhead`); the PC applies the long poll's presence; release at the teleport-out start; answers ordered by server `now`; no exp while parked; Android home-screen widget (`HomeWidget`) | Kim: "i need the fastest switch between pc an mobile", "widget doesn't show just like other widget apps on android", "remains there as if it were there even when screen is off" |
| 165 | This commit | 12-03 | Aimon | Claude-drawn Nyamo art removed: code-drawn references of the 8 forms besides Nyamo, `concept/` SVGs, `lineup.png`, `draw.py`; a missing reference is to do in `aimon_anim_check.py` for a concept line | Kim: "mess art", "nyamong is terrible as it was generated by claude" |

| 166 | This commit | 12-03 | Aimon | On-screen evolution: `tm_core_evolve_out` (white pulses, growth, `TmFrame` fx_sheet/white/scale), the ChatGPT evolution sheet `assets/effects/evolve`, `compose_effect` (PC) and `TailmonBrain.draw` (phone), pet id + stage decide evolution vs switch, `species_sim` `check_evolve` | Kim: "add awesome evolution effect for aimon" |
| 167 | This commit | 12-03 | Aimon | Nyamong and Nyamo's egg: ChatGPT designs (Kim's picks) fitted as references; identity blocks, hubs and `egg_hatch` in `briefs.py` follow them | Kim: "1 and 1" |
| 168 | This commit | 12-03 | Aimon | Dambi and Damkong lose `preview`: hub loops laid on their hub drawing (`place`, `seams`), `place --force-ends`, same-pose eye test 0.75-1.33, `aimon_head_steady.py` smoothing, nudge and `--force`, `aimon_sheet_clean.py`; the core no longer routes through the battle stance and shows a walk cycle's closing drawing once before the bridge; Dambi lie_down/get_up/walk_start/walk_stop and Damkong walk_start redrawn (ChatGPT image tool), `--seed` for `species_sim` | Task: remove `preview` by fixing the art |
| 169 | This commit | 12-03 | Aimon | `paw_blur` (`aimon_anim_check.py`): the RIFE filter (`aimon_dense_motion.py`) and the release (`aimon_playback_check.py`, `checks.paw_blur_margin` 0.13, walk and run cycles fail) refuse faded paws; a dropped in-between shows the nearest drawing; Nyamo repacked; the PC shows a species pack as drawn (`secretary.c` `tween_step`) | Kim: "why is nyamo's walking animation broken", "look at that blurred foot" |
| 170 | This commit | 12-03 | Aimon | Bubble: 아이몬 종료 and 화면 녹화 in, 폰/PC로 보내기 out, an odd last button spans the row, centred labels (PC and phone); widget long press / right-click = the tray menu (`aimon_widget.c` HOLD_TIMER, `SummonWidget` card); `[secretary] size` 1-5 synced as `pet.size` (`zsync.c` PET_SIZE, `resize_pet`, `TailmonBrain.resize`, server `setPet` / `petSettings`, `tools/pet_settings_test.mjs`); phone screen recording (`ScreenRecorder.java`, `RecordActivity.java`, `Account.modules`); 아이몬 in Korean text (`values-ko`); web page rebuilt with 5 tabs and toasts (데려오는 중… cleared) | Kim's ten requests of 2026-12-03 (below) |
| 171 | This commit | 12-03 | Aimon | The Android app is the web page: `MainActivity` = one WebView + the `AimonApp` bridge (설정 → 이 폰: overlay, 바로가기 편집, update, account), sign-in through the page's card, `WebActivity` removed, theme `AimonWeb` (DayNight); the pet notification without buttons in the silent `pet` channel (IMPORTANCE_MIN); `PairingTest` drives the bridge | Kim: "combine aimon app and web", "make the web is the only display when i open the app", "remove notification (containing pc 로 보내기 and 종료)" |
| 172 | This commit | 12-03 | Aimon | The web page on its own host (the Oracle VM, Caddy, `aimon-132-145-120-208.sslip.io`): `tools/build_web.py`, `tools/deploy_web.sh`, `doPost` `web`, `webCode` `web`, the sign-in page's `?w=1` back to it, PC `AIMON_WEB_PAGE`, phone `web_url`; the page shows only this device's options (`PHONE`: no PC menus, Vim, record hotkey or pointer on a phone; no phone menus on a PC); 지금 있는 곳 removed; pet pictures cropped to the drawing and centred (`fitPet`), the selection ring above them; the phone's overlay on by default (`TailmonService.enabled`, one permission prompt, `TailmonBoot` needs a sign-in); the summon widget shows 소환 중… with a turning ring until she arrives or a red reason (PC `aimon_widget.c` + `tailmon_presence.c` `summon_state`, phone `SummonWidget` + `TailmonService` `beginSummon`), presence read every second while summoning, `wait` checks every 150 ms (was 400); the app icon from ChatGPT (Nyamo's face on a teal gradient, `tools/aimon_icons.py`) replaces the code-drawn `vim.ico` and the Tailmon launcher icon | Kim: "on mobile, disable pc options on the aimon web and vice versa", "host this just like z app on vm", "default to 다른 앱 위에 표시", "modify app icon with modern and stylish style. use chatgpt", "char image alignement inside square is weird", "remove 지금있는 곳 menu", "when i click widget, no feedback on the ui" |
| 173 | This commit | 12-03 | Aimon | Android build: `MainActivity.load` declared a local `page` beside its parameter `page` (javac: already defined; no Java compiler on the PC, CI caught it); renamed `link`. Lesson: with no local javac, check every new lambda local against the enclosing method's names before pushing | CI failure on b87b168 |
| 174 | This commit | 12-03 | Aimon | Change numbers are published when the script lock is let go (`bump_` -> `PENDING_`, `publish_` in `locked_`; `commit_` clears its own): `put` and the other bump-then-write callers let a `wait` wake on the number before its document was stored, answer without it and wait past it, so that device never got the change (live server_test failed once `wait` checked every 150 ms). `tools/tailmon_call.py webcode` opens the web page signed in for checks. Lesson: a change signal goes out only after everything it announces is stored | server_test "wait wakes on the other device's write" |
| 175 | 1bbd513 | 12-03 | Aimon | Android CI prints the crash log, the test runner's lines and the JUnit results when the emulator tests fail: two runs of d66682d stopped after the first test with the emulator gone ("Expected 5 tests, received 0", nothing else in the log); the same app code passed on the next run, so the cause was the emulator | CI failures on d66682d |

| 176 | This commit | 12-03 | Aimon | The PC's update panel: 설정 → 이 PC on the web page (build, last check, 업데이트 확인 / 지금 설치) from the menu document's `app` (`update_menu_json`); `code` answers `here`; 업데이트 확인 checks the stamp first and installs at once, no message boxes, Korean texts; silent check hourly | Kim: "implement auto update and update panel on pc too just like mobile" |
| 177 | This commit | 12-03 | Aimon | Her size is each device's own: `pet.size` gone (`zsync.c` six keys, `PET_DEFAULTS_` roam/play, `setPet` refuses size), PC 크기 menu (`IDM_SIZE_1`) + `size` in `tray_menu_json`, phone prefs + `AimonApp.setSize`, the page's 이 PC / 이 폰 rows; size-change effect (ease-out-back about her feet, white pulse; `secretary.c` `start_resize`, `TailmonBrain.resize`); phone: `KeyboardWatch` hides her while typing (shrink + fade, pass-through, bounce back), the orb too; `PetTest.sizeChangeAndTypingPlayTheirEffects`, `KeyboardTest` | Kim: "add effect on aimon size change", "set aimon's size change into the device's setting, rather than whole", "on mobile, disable aimon with effect on typing" |
| 178 | This commit | 12-03 | Aimon | `KeyboardWatch`: `FLAG_ALT_FOCUSABLE_IM` puts the column behind the keyboard (above it, an overlay gets no keyboard insets or resize); `KeyboardTest` also checks the field keeps the keyboard's input; Android CI: `timeout 60` on the failure dump, `timeout-minutes: 40` | CI run 54 on cb6a7fe: "the watch saw the keyboard come" failed, then the job hung on "waiting for device" |
| 179 | This commit | 12-03 | Aimon | Public release mirror kiiwoom8/aimon-releases: `tools/mirror_release.sh` in `release.yml` and `android.yml` (secret `RELEASES_TOKEN`, skipped with a warning without it), pet pictures into its `main`; PC (`AIMON_RELEASE_BASES`: `update.c`, `aimon_packs.c`), phone (`Updater.BASES`, `AimonPacks.BASES`) and web page (`RAWS`) read it first and fall back to kiiwoom8/aimon | Kim: "is it okay to change aimon repo into private? if update is fine, change" (it was not: every download is anonymous from this repository) |
| 180 | This commit | 12-03 | Aimon | Download links (README, docs/ANDROID.md, docs/SPECIES.md, build.bat, release notes) point at kiiwoom8/aimon-releases now that the mirror is live (secret `RELEASES_TOKEN` added, every file 200 without a login); `AIMON_RELEASE_BASES` back on two lines | Kim: "Do it in Chrome" (the token) |
| 181 | This commit | 12-03 | Aimon | Tray icon = the app icon (blue dot for mouse mode, grey and faded for pause / lock); start with Windows on by default (`startup_default`, `StartupOff`, Task Manager's `StartupApproved` respected), 설정 → 이 PC / 이 폰 자동 실행 switches (`boot` in the menu document, prefs `boot`, `AimonApp.setBoot`) | Kim: "change pc and its tray icon as same with mobile icon", "on both pc and phone, implement as start app" |
| 182 | 3c33bcf | 12-03 | Aimon | 키보드 잠금 is its own module (`[modules] lock`, `modules.lock`, `MOD_KEYS` 8, `IDM_MOD_LOCK`): its hotkey works with Vim off or paused; off = the hotkey passes and nothing locks | Kim: "separate vim and keyboard lock module" |
| 183 | cf80b64 | 12-03 | Aimon | 30 shortcut slots (`v: 2`, the server keeps 10-30 from old builds), PC and phone bubbles scroll after 8 rows, one editor on the web page (설정 → 바로가기: drag to reorder, favicons, lazy saving; `slots` / `setSlots`); `secretary_editor.c` and `ShortcutsEditActivity` removed | Kim: "modernize edit shortcut menu", "increase shortcuts limit. let the list scrollable" |
| 184 | e55e892 | 12-03 | Aimon | Fast device switching: relay on the Oracle VM (`web/relay.py`, `/relay/*`, per-account secret `relay`), holder leaves on the relay `summon`, target arrives on `gone`; Apps Script stays the authority; simulation `relay_rules_test.mjs` | Kim: "increase switching speed between devices (if it feels like immediate, the best)" |
| 185 | 1c3e367 | 12-03 | Aimon | `KeyboardTest`'s field activity moved to the debug source set (`TestFieldActivity`), so the instrumentation test can launch it | Android CI failure after the relay merge |
| 186 | 119de5a | 12-03 | Aimon | Android CI streams the emulator's logcat to a file during the tests (kept as an artifact on a failure) and prints the host's memory and out-of-memory kills: runs 57 and 58 lost the emulator in `PairingTest`, right after `KeyboardTest` had a keyboard up, with nothing in any log | Android CI runs 57-58 |
| 187 | 85658e1 | 12-03 | Aimon | `AGENTS.md` (agent rules: the keyboard hook, UI Automation, builds, Git) committed as another session left it | Kim: "if new files were created it's from another session. always apply those too" |
| 188 | This commit | 12-04 | Aimon | A modern bubble on PC and phone (the web page's look, dark mode, a tail in the outline, letter avatars, hover / press / focus states, pop from the tail, flick, haptics); menus follow dark mode; `tools/bubble_preview.c` | Kim: "modernize chat bubble and it's behavior", "improve every ui reactions and styles" |
| 189 | This commit | 12-04 | Aimon | Away and back: `tm_core_user_away`, she sleeps while the user is away (locked, display off, 5 min idle) and greets once on return; across monitors: roaming sometimes walks her to the edge and teleports her onto the next screen (`tm_core_set_neighbors` / `tm_core_take_cross`, `monitor_step`); `tools/away_sim.c` | Kim: "implement all" (pet behaviour ideas) |
| 190 | This commit | 12-04 | Aimon | Phone: battery mode (about 30 fps on battery saver or under 20 % unplugged, 설정 → 이 폰 switch), away and back (`tm_core_user_back` after a dark screen), home-screen widget with name, level, EXP bar and where she is / what she does; `activePet_` sends exp, into, need | Kim: "implement all" (pet behaviour ideas) |
| 191 | This commit | 12-04 | Aimon | Operations on the server and the VM: `server/Ops.js` (signed `backupDump` / `backupRestore` / `opsStatus` with `BACKUP_SECRET`, opt-in `report` and the `reports` document, `exportData`, `deleteAccount`, `adminOps`), `web/aimon-ops.py` with backup / health timers (14 daily, 8 weekly, 5-minute checks, status file), restore with a dry run, installed by `vm_setup.sh` and `deploy_web.sh`; `tools/ops_test.mjs`, `tools/ops_vm_test.py`, live checks in `server_test.py` | Kim: "implement all" |
| 192 | This commit | 12-04 | Aimon | The web page's 설정: 진단 보고서 switch (asked once), 계정 → 내 데이터 받기 and 계정 삭제 (typed phrase), the admin-only 운영 card; `web/privacy.html` built beside the page (contact from the admin config) and linked from both sign-in screens | Kim: "implement all" |
| 193 | This commit | 12-04 | Aimon | Opt-in reports on the clients: `aimon_report.c` (crash line from the run record, frame-time buckets) and `Reports.java` (uncaught exception, Choreographer intervals), sent only while `reports` is on | Kim: "implement all" |
| 194 | This commit | 12-04 | Aimon | Launch packaging: release.yml in three jobs with Windows signing (Azure Artifact Signing or SSL.com eSigner, skipped without secrets), Store flavour `AIMON_STORE` (no self-update) and MSIX (`packaging/msix/`), Play `play` build type + signed AAB, `tools/winget_manifest.py`, `packaging/store/` listings and privacy answers, `docs/LAUNCH.md`, public `status.html` and `server-monitor/` mail alerts | Kim: approved signing, Store, Play, winget listings, a status page and server alerts |
| 195 | This commit | 12-04 | Aimon | PvP degeneration on the server: `battle` call (the server builds both fighters, draws the seed, refuses client-sent results), `deg` state on the owned Aimon (baby until 3 meals + 4 h without a battle), `Battle.js` baby fighter and `evolved` count, `Species.js` generated; food item and `feed`; rate limits, durable battle gap and day count, append-only ledger and `ledgerCheck_`; `tools/pvp_test.mjs` | Kim: "when aimon performs huge evolution during battle for power up ... it returns to baby just like digimon" |
| 196 | This commit | 12-04 | Aimon | The web page: 내 아이몬 shows a degenerated Aimon ("힘을 다 써서 아기로 돌아왔어요", 밥 n/3, 휴식 h/4시간, what to do), 밥 주기 per Aimon with the stock, the shop shows the stock, PvP tab has 연습 배틀 (request id kept until answered); checked on a local host that runs the real server scripts | Kim's degeneration rule |
| 197 | This commit | 12-04 | Aimon | 밥 주기 in the PC and phone bubble (`BUBBLE_FEED` -> `aimon_feed` worker + balloon, `PetBubble.FEED` -> `TailmonService.feed` toast; one line each in the bubble code); a same-pet stage drop now plays the on-screen evolution too (degeneration), PC and phone | Kim's degeneration rule; food fed from the bubble |
| 198 | This commit | 12-04 | Aimon | Dambi's four Korean names in `species.json` decoded from double-encoded UTF-8 (`Species.js` regenerated); `deploy_server.sh` reads the backup secret and contact with `tr -d ' \r\n'` | Found while reviewing the PvP branch; the ops worker's deploy stopped at the secret |
| 199 | This commit | 12-04 | Aimon | 일정 알림 (Google Calendar, `calendar.readonly` asked at the switch) and 날씨 기분 (Open-Meteo, city typed on the web page) modules, off by default: `web/agenda.py` + `/agenda/*` on the VM, `modules` keys + `modulesKeep_`, PC card / header line / tray items, phone card / header line / `TailmonBrain.weather`, shared `tm_core_set_weather`, web 모듈 tab options | Kim: two approved modules; Apps Script has no new scope |
| 200 | This commit | 12-04 | Aimon | Synced bubble data: pins and use counts per slot (`slots` document `meta`, `v: 3`; PC `slotmeta_*` in config.c, merged in zsync.c; the web editor gets a pin toggle and opens a slot from `&e=<n>`), and the bubble look in the `pet` document (`sound`, `accent` 0-5, `tsize` 0-2: ini keys `sound`, `accent`, `text_size`; the page's 설정 → 아이몬 gets accent swatches, a text-size control and a sound switch) | Kim: "implement all" (ideas list: pinned and most used first, accent colour, text size, sounds) |
| 201 | This commit | 12-04 | Aimon | PC bubble: row icons (shell icon, cached favicons off the UI thread), type to filter (IME too), pinned then most used, row menu (right-click / hold: 편집, 고정, 삭제, 실행 취소), quick settings row (자유 이동 and 놀이 chips, 5-step size), soft tones, accent presets, text size, reduced motion, High Contrast; `bubble_preview` draws the new states | Kim: "implement all" (icons in rows, type to filter, pinned and most used first, long-press menu, quick toggles, sounds, accent, accessibility) |
| 202 | This commit | 12-04 | Aimon | Tray menu and the recorder's choice menu drawn as bubble-style cards (`secretary_card_menu`) instead of TrackPopupMenu; `bubble_preview` draws them | Kim: "implement all" (right-click and tray menus as cards, with hover / press / focus states and submenus) |
| 203 | This commit | 12-04 | Aimon | Drop a link on the pet to add it as a shortcut (OLE drop target on the pet window) | Kim: "implement all" (drop a link or file onto the pet to add it to the first free slot) |
| 204 | This commit | 12-04 | Aimon | Phone bubble: favicons, search, pins and use order, long-press menu with undo, quick settings, sounds, accent, text size, no animation when Android's scale is off | Kim: "implement all" and the rule that every PC option has its phone counterpart in the same change |
| 205 | This commit | 12-04 | Aimon | Click hints (Alt+F) label the open bubble's rows, row menu, quick settings, buttons and 실행 취소 | Kim: "implement all" (vim click hints on the bubble items) |
| 206 | This commit | 12-04 | Aimon | Server: focus sessions with a streak, achievements with ledger coins, the tour's done mark (`Engage.js`) | Kim: "implement all" (focus sessions, achievements) |
| 207 | This commit | 12-04 | Aimon | Web page: undo toast, first-run tour, 집중 card with streak, achievements list | Kim: "implement all" (undo, tour) |
| 208 | This commit | 12-04 | Aimon | PC and phone: 집중 item with a header timer, first-summon hint card, achievement note cards | Kim: "implement all" (focus on every device) |
| 209 | c5c8b5e | 12-04 | Aimon | CI's server tests and `deploy_server.sh` run `tools/engage_test.mjs` | Lead's review of the engage branch |
| 210 | This commit | 12-04 | Aimon | Friends, visits, gifts and community ideas on the server: `server/Social.js` (nickname, one-time invites, friends, remove and block, 10-minute visits and waves, food gifts, ideas with review and reports), `social` / `inbox` server-only documents, rate limits, export and deletion; `web/social.py` + `aimon-social.service` + Caddy `/social/*` for the pictures (validated, metadata stripped, 1 MB); `social_test.mjs`, `social_vm_test.py`; privacy page | Kim: "implement all" (friends, visits, gifts, species ideas) |
| 211 | This commit | 12-04 | Aimon | The web page's 친구 and 아이디어 tabs (`server/social.html`, built into the page by `tools/build_web.py`): nickname, invite code and link (kept through the sign-in), friend list with pet name, form, level and online, 놀러 보내기, 밥 선물, remove and block, news cards (visits with the still picture and 손 흔들기, gift and wave notes), idea form with up to 3 pictures to the VM, my ideas, the public 커뮤니티 아이디어 list with 신고, the admin review (approve, reject with reason, restore, delete); every string in `SOCIAL_STRINGS` | Kim: "implement all" |
| 212 | This commit | 12-04 | Aimon | The card beside the pet for friends on the PC and the phone: a visit (the visiting pet's still picture from the public mirror, "<닉네임>의 <이름>", "놀러 왔어요", the minutes left, a 손 흔들기 button that calls `socialWave`) and a note from a friend (gift, wave, new friend; closing it calls `socialAck`); `socialInbox` polled about every 30 s by the holder, the schedule card first. PC: `secretary.c` (`SECRETARY_CARD_*`, `petpic_*`, `format_wrap`), `tailmon_presence.c` (`social_worker`, `social_ui`), `common.h`, `tools/bubble_preview.c` shots; phone: `PetBubble.showCard`, `TailmonService.social()`, new `Social.java`. Built with MinGW `-Werror`; the phone code is not compiled here (CI) | the card and the worker follow the agenda card's pattern, so the two share the one note window |
| 213 | This commit | 12-04 | Aimon | Social after the engage rebase: one card order beside the pet (schedule, a friend's visit, then hint / focus / achievement notes), a 친구 step in the tour, `exportData` gives a `social` summary instead of the raw `social` and `inbox` documents (they name other accounts), CI and `deploy_server.sh` run the social tests; the live `server_test.py` counts achievement coins in a new wallet (a PC and a phone earn 두 기기 at once) | Lead's review of the rebase; the engage deploy's live test |
| 214 | This commit | 12-04 | Aimon | English and Japanese, server and web: the `lang` pet setting, `server/I18n.js` (error texts by the account's language with the kind prefix kept, shop, battle, achievement and friend texts), `server/i18n.html` (the web page's tables, `t()`, a DOM translator, a language row in 설정), privacy policy in three languages, `web/agenda.py` and the sign-in page by language hint, `ja` names in `species.json`, `tools/i18n_test.mjs` in CI, docs/I18N.md with the glossary |
| 215 | This commit | 12-04 | Aimon | English and Japanese on the PC: `aimon_text.c` / `.h` (231 texts in ko, en, ja; `TX`, `TX8`), `[secretary] lang` and the pet key `lang` in `config.c` / `zsync.c`, the `l` hint in `aimon_post` and the agenda calls, every bubble, tray, card, balloon, update, recording, account and widget text through the table, `text96_fit` and the adaptive header and footer in `secretary.c`, a language argument for `tools/bubble_preview.c`, the PC checks in `tools/i18n_test.mjs`, docs/I18N.md "The PC" |
| 216 | This commit | 12-04 | Aimon | English and Japanese on the phone: `Tx.java` (148 texts, `Tx.t`, the account's `lang` via `Tx.init`), `res/values` English with `values-ko` / `values-ja`, the `l` hint in `AimonApi` and `Relay.agenda`, every Activity, service, widget, bubble, recorder and updater text through the table, `PetBubble.fit`, `PairingTest` language-independent, the phone checks in `tools/i18n_test.mjs`, docs/ANDROID.md and docs/I18N.md "The phone" |
| 217 | This commit | 12-04 | Aimon | Dambi's neck straightened: new stand, sit, lie and hang with the head facing the body's way, every clip sheet that shows them redrawn, walk 9 drawings with a drawn seam in-between, `--hub-ends` from `clips.json` with eased hooves, `head_ruler.pin`, `--holes`, `--like`, `--seam`, repacked | Kim: "dambi's neck is always twisted, not straight to the front. it's uncomfortable to see. fix all" |
| 218 | This commit | 12-04 | Aimon | Dambi's `ja` names in `species.json` (ダンビ, ダンビのたまご, ダムコン), `server/Species.js` regenerated; docs/I18N.md. Before it, untabled: 1d402ca (the phone's resource fallback English, `shutdown-test` / `slots-test` link) and d3290be (`Tor_`: a name with no row keeps its Korean text; `i18n_test.mjs` checks `LINES_` and `CATALOG_`) | The i18n worker left Dambi's folder to the redraw; lead's review |
| 219 | This commit | 12-04 | Aimon | The Store-flavour check keys on `g_store_marker` (`update.c`, only under `AIMON_STORE`) instead of the update line, which `aimon_text.c` now compiles into both flavours | Release run 47180754017 failed at "Build the Microsoft Store flavour" |
| 220 | 027b0e3 | 12-04 | Aimon | Web page: a pet's buttons wrap below its name on a phone | Kim: "on mobile, aimon's names are not displayed properly" |
| 221 | 595b399 | 12-04 | Aimon | One Aimon after a sleep: a parked pet stays drawn in the dark only while the device hears the account (`parked_unheard`, `TP_EV_SUSPEND`, `TailmonService`) | Kim: "strictly take only 1 aimon on one device" |
| 222 | e48be7f | 12-04 | Aimon | Bag clips prepared: the `parcel` category, the `bag` pose, Nyamo's sheet prompts, the packer's `CORE_HUB` | Kim: "when file transfer, add animation of wearing bag, taking down bag" |
| 223 | This commit | 12-04 | Aimon | Nyamo's `bag` hub, `bag_on` (ChatGPT sheet) and `bag_off` (its reverse) packed; a prop is not an eye (`head_ruler.prop`); a named-clip build rewrites only those clips; the checker tests optional clips a form has | Same request; HISTORY "Names on a phone's 내 아이몬; one Aimon after a sleep; Nyamo's bag clips" |
| 224 | This commit | 12-04 | Aimon | Achievements, the first-run tour and the hint card, and friends (visits, waves, gifts, notes, invites) removed from the server, the web page, the PC and the phone; the nickname moved to the 아이디어 tab; old device calls answer empty; old friend links cleaned on deletion | Kim: "remove achievement system, first run tour and friends system from aimon which is unneeded" |
| 225 | This commit | 12-04 | Aimon | Android CI in four jobs (sparse checkout, x86_64-only debug build, emulator snapshot cache, release and sprite checks in parallel, publish last, older runs cancelled); the phone checks for updates every 15 min on Wi-Fi | Kim: "android build seems to take so long. find the fastest way of building and running on github" |
| 226 | This commit | 12-04 | Aimon | Porong and Cogi: two new lines (data, stats, battle moves, server lines, eggs listed as coming, names), Cogi's reference | Kim: "here are new aimons. implement them" |
| 227 | This commit | 12-04 | Aimon | Porong's partner ships (31 clips, 1,698 images); batch sheet tools (`aimon_sheet_jobs.py`, `aimon_image_inbox.py`); egg and baby designs and plans for both lines | Kim: "here are new aimons. implement them" |
| 227 | This commit | 12-04 | Aimon | The 30 service ideas: the API on the VM (proxy / local, cutover tool), relay update push and staged rollout, a 5 MB APK, crash-free table, PC <-> phone modules, notes, tips, daily record, idea of the month, offline exp, odds guard, Plus plumbing, pet awareness and themes, /welcome, the browser extension, macOS | Kim: "implement them all" |
| 228 | This commit | 12-04 | Aimon | Cogi's partner ships (30 clips, 1,646 images); redraw notes for the held-back clips of both partners in their plans; Cogi's egg and baby designs and plans | Kim: "here are new aimons. implement them" |
| 229 | 6754395 | 12-04 | Aimon | The extension and the Mac app call the VM's `/api` (`A.API_URL`), the extension's Apps Script host permissions dropped (1.0.1); `api_cutover.py cutover` refuses while a client source still holds the Apps Script address | Kim: "Yes, after update" (the API cutover) |
| 231 | This commit | 12-04 | Aimon | 오늘의 기록 removed; web speed: fonts and fitted pet pictures on the VM, the first status from `<head>`, `poll` instead of the 5 s status, no Apps Script branches; API answers compressed; `deploy_server.sh` VM-only | Kim: "remove today's log from aimon which is not needed", "maximize aimon's app and its web's speed" |
| 230 | This commit | 12-04 | Aimon | API cutover: the data moved from Apps Script to the VM store (128 properties, 7 accounts), the VM in `local` mode, Apps Script frozen; docs say so | Kim: "Yes, after update" |
| 232 | This commit | 12-05 | Aimon | The Google sign-in page on the VM (`web/login.html`, the host checks Google's ID token: `loginToken` / `webToken`), off until `A.GOOGLE_CLIENT_ID` is set | Kim: "if any apps of mine use google script, get rid of that then choose the fastest way", "Go" |
| 233 | This commit | 12-05 | Aimon | The Google client made (project `aimon-516716`, app 아이몬, In production, `sslip.io` accepted) and `A.GOOGLE_CLIENT_ID` set: every sign-in goes through the VM's `login.html`; the host reads the client id per call | Kim: "you do the thing or open the page for that", "Yes, agree" |

| 234 | This commit | 12-05 | Aimon | No colour tint on the pet: the night tint removed on the PC and the phone; the `night` switch (밤에는 졸려요) keeps only the yawns after midnight | Kim: "aimons got yellowish from the screen both on mobile and pc. fix this" |
| 235 | This commit | 12-05 | Aimon | Android CI: the instrumented tests run once more only when Android killed the app for a dying Play services process (its self-restart about 2 min after the snapshot boots); the tint fix's APK was held twice by it | Kim: "aimons got yellowish ... fix this" (the phone build) |
| 236 | This commit | 12-05 | Aimon | Phone: the web page no longer reloads when a keyboard or navigation device changes (`MainActivity` handles `keyboard` and `navigation` itself), and a page call queued as the activity goes (로그인, load, update check) no longer crashes on the shut-down executors | The Android CI's PairingTest crash (the tint fix's APK) |
| 238 | This commit | 12-05 | Aimon | Shortcut bubble order = the web editor's (pinned, then slot); mouse mode off and the pointer shown under an administrator window; the input watchdog (`--recover`); the guard per run puts the cursors and the touchpad back and starts a killed, crashed or hung Aimon again (`--revived`); the update starts a download once (`--probe`) off the UI thread; in mouse mode unbound typing keys type and a menu gets its keys | Kim: "on shortcut wiki is on the first, not second", "mouse text appeare ... i had to reboot", "sometimes aimon disappears from pc", "disable capslock when i type" |
| 237 | This commit | 12-05 | Aimon | Device sign-in (연결) on the PC, the phone and the Mac accepts the VM's `login.html`: since `A.GOOGLE_CLIENT_ID` was set every client refused `loginStart`'s new page ("invalid sign-in page" / "bad answer") | Found by the Android CI's PairingTest while shipping the tint fix |
| 239 | This commit | 12-05 | Aimon | 말풍선 구성: the account's `pet` `bubble` (order and shown buttons, the quick settings row; 아이몬 메뉴 and 아이몬 종료 fixed last) on the PC, the phone and the web page's 설정 card; the icon font subset gets the 아이몬 card's missing icons | Kim: "let user edit aimon's bubble chat except aimon menu and quit aimon" |
| 240 | This commit | 12-05 | Aimon | PC stability: WinINet's 2-connections-per-server cap raised to 16 (the two long polls on the VM host queued every renew into a timeout, so she hid in place every minute or two); she shows within seconds of a start (renew at once while hers but unconfirmed); the input watchdog pings every second and logs where a stalled input thread is; the guard ends and restarts an Aimon hung for about 60 s; failed presence calls name themselves in the log | Kim: "aimon is not stable on pc. crash, aimon not appears on screen etc. maximize stablility of the program" |
| 241 | This commit | 12-05 | Aimon | Opening the navigator (`f` in mouse mode, the hint hotkey) ends mouse mode (`leave_mouse_mode` in `ACT_HINTS` and `hint_hotkey_fire`) | Kim: "when i turn on navigator (f), disable capslock on on vim module" |
| 242 | This commit | 12-05 | Aimon | Phone 메모: a notes sheet (`NoteSheet`, `NoteActivity`, theme `AimonSheet`) with the list, tick, edit, delete with undo, reminder chips and the time picker, multi-line text, a draft; `Notes` keeps the last list (`remember`), the chip times and `noteDel`; `NoteSheetTest` | Kim: "improve aimon note taking ui from bubble chat on mobile" |
| 243 | This commit | 12-05 | Aimon | Phone notification: line 눌러서 이 알림 끄기 (tap opens the `pet` channel's switch), no location or EXP, posted only when its line changes, not ongoing; arrivals on their own channel `arrival`; `pet` created at LOW | Kim: "get rid of aimon on this phone notification if possible and needed. we always have widget appearing on screen" |
| 244 | This commit | 12-05 | Aimon | PC 메모: a notes panel (`aimon_notes.c`: list, check circles, undo, reminder chips with an inline time, growing text pill, optimistic changes from the retrying queue, keyboard use, `secretary_palette`, `SECRETARY_DIALOG_NOTES`, `notes_targets`; `tools/notes_preview.c`) instead of the two-box dialog; `nc_chip_due` / `nc_when` in `aimon_notes_core.h`; `vim_post notes` (`WM_APP_NOTES_OPEN`) opens it for tests | Kim: "on aimon taking note ui is too old on a pc unlike on a mobile" |
| 245 | This commit | 12-06 | Aimon | KakaoTalk's banner is not a menu (`popupkind.h`, `tools/popup_test.c` in CI); quit steps timed, a 12 s quit deadline, the presence workers joined together against one deadline; audit fixes in `input.c`, `main.c`, `uia.c`, `hint.c`, `config.c`, `snippet.c`, `touchpad.c`; the log is `vim.log` everywhere | Kim: "when i open pc kakao talk, capslock on mouse moving is not working. along with that, investigate vim bugs or problems as many as possible,then apply those on your own. make the module professional and release level production" |
| 246 | This commit | 12-06 | Aimon | Labels from a window's picture for apps that tell UI Automation next to nothing (`visscan.h`, `vis_scan_window`, `tools/visscan_test.c` in CI): KakaoTalk's lists, tabs and buttons; quitting closes the presence and parcel connections off the UI thread and names the part of `presence` running; `uia_probe hwnd`, `vim_post front 0x<hwnd>`; `bubble_preview.c` stubs | Kim: "capslock fixed, no label on the app" |
| 247 | This commit | 12-06 | Aimon | Species animation: routines drawn, state lengths from the clips, the walk waits for its drawing, seated waits, no pose undone within 1.5 s, extras at loop seams, taps asleep and lying, the held egg wobbles, `egg_hatch` in the evolution, the drop hops back inside, `wake` seams measured from the pack, PC pace by size; the playback check fails slides and bounces; a second start no longer opens the shortcut list | Kim: "suggest 20 improvements for aimon animations, then apply those. do it smart"; "also remove vim shortcuts list when executing aimon" |
| 248 | This commit | 12-06 | Aimon | `tools/aimon_swap.py` (build, Windows' first-start check with the old Aimon on screen, clean quit, start); the update's probe waits up to 10 min (was 120 s); the presence retries offline after 2, 4, 8 s, then 15 s | Kim: "also improve execution time of aimon"; a new build's first start took 58-118 s |
| 249 | This commit | 12-06 | Aimon | CI inside the private-repo allowance: `release.yml` skips doc/studio-only pushes, caches the animation check's pass by the hash of its inputs, deletes the build artifact after publishing (1-day retention, also the extension and macOS zips) | Kim: "find a way of setting aimon repo as private ... while keeping auto update" |
| 250 | This commit | 12-06 | Aimon | Aimon Studio (`studio/studio.html`, `dev.py`, `ui_test.py`): z's Aimon tab, read through the GitHub API; 도감, form pages, animation analyzer with pack timing, 새 아이몬 and 작업 지시 orders | Kim: "add Aimon tab on z for professional development where i can create new aimons, view aimons, analyze animations etc." |
| 251 | This commit | 12-06 | Aimon | Porong's and Cogi's names were double-encoded in species.json (and `server/Species.js`): fixed, and `tools/species_server.mjs` refuses a ko name without Hangul or a ja name without kana or kanji | found by the studio |
| 252 | This commit | 12-06 | Aimon | Aimon Studio links work inside z: every `#/` link routes through `location.hash` (z's `about:srcdoc` frame resolved them against z's URL and loaded z in the tab); the dev stub and UI test run the page by `srcdoc` and click the links | Kim: "no 분석 and 새 아이몬 implemented on aimon tab" |
| 253 | This commit | 12-06 | Aimon | Aimon Studio tools: 분석 (전체 검사, 반투명 / 발 번짐 / 색 이탈 / 기준 높이 / 잡티, 보기 overlays, 자 · 픽셀, 그림 띠, 내보내기, 이어 재생, 이전 버전 비교) and 새 아이몬 (draft, 이름 · ID 검사, 색 도우미, 크기 비교, 스탯 설계 · 모의 전투, species.json 초안, 제작량 예상, ChatGPT 작업 JSON) | Kim: "implement at least 10 useful tools for that" |
| 254 | This commit | 12-06 | Aimon | An open bubble stays open when the account's settings arrive (`refresh_bubble`; only her size or art closes it) and a web edit reaches the PC in 300 ms (`ZSYNC_KICK_MS`); a letter for each bubble button (`id:k` in 말풍선 구성: `bubbleLayout_`, the page's key box, `bubble_layout`, `key_action`, keycaps, the phone parser reads past it) | Kim: "when i edit aimon bubble layout, applying is slow so when i immediately open bubble it's closed", "let me set shortcuts (a,b,c...) to buttons" |
| 255 | This commit | 12-06 | Aimon | "GitHub answered 404" on an update: `release.yml` and `tools/mirror_release.sh` publish the stamp (`Aimon.exe.sha256`) after every file it names, and `update.c` tries the other host and asks again (3 rounds, 8 s apart) on a 404 | Kim: "github answered 404 on update" |
| 256 | This commit | 12-06 | Aimon | Kim: generate needed images through chatgpt. Art day 1: Cogi attack_light built and packed, 14 new kept sheets (Nyamo battle clips, Cogi skill/guard/stretch/wave), Nyamo attack_heavy and guard grids and the guard grids of Cogi and Porong corrected, HANDOFF with the measured seam failures. |
| 257 | `cd8506a` | 12-06 | Aimon | 아이몬 메뉴: a second click raises the open `--app` window (found by its title) instead of opening another; its Korean title literal failed `tools/i18n_test.mjs`, so that Release did not publish |
| 258 | This commit | 12-07 | Aimon | 메모 opens with the caret in the field; offline notes kept on the device (`Aimon.notes`, `NoteOutbox`) and sent when back online; two lists 할 일 / 메모장 with the user's order (drag, Alt+Up / Down, `noteSet` `after` / `k`, store 256 KB for notes); she hides within 0.1 s for Alt+Tab and never for her own hints (QUNS_BUSY); 아이몬 메뉴 in Aimon's own WebView2 window (`aimon_web.c`) |
| 259 | This commit | 12-07 | Aimon | Android: `NoteSheet`'s note drag and its swipe-to-close both declared `dragFrom` (CI's javac: already defined; float to int); the swipe's is `closeFrom` |
| 260 | This commit | 12-07 | Aimon | Web 메모 for full lists: 8 rows and 더 보기, search from 8 notes, 완료 n개 fold with 모두 지우기 (`noteDel` takes a list), 4-line 메모장 notes, one 고치기 panel per row (to-do text editable), 지난 일 chip, a countdown near 50, undo for tick / delete / 맨 위로 / move with deferred deletes; i18n test parses page scripts | Kim: consider the case of increasing notes in aimon web, usability and UI |
| 261 | This commit | 12-08 | Aimon | 바로가기 reorder by drag in the bubble: PC (a mouse press and move, a finger's hold and move; lifted card, rows ease aside, edge scroll, `Esc`, Alt+Up / Down; `slot_move_plan`, `secretary_save_slots`, `slotmeta_reorder`) and phone (`PetBubble` long press and move, `ShortcutsActivity.move`); 아이몬 메뉴's letter `web:k` (server `bubbleLayout_`, PC `bubble_layout`, the page's key box on the locked row) | Kim: "let me change 바로가기 menus sequence with drag on aimon bubble chat directly. also, allow me to set shortcut for aimon menu button either (currently impossible. leave quit aimon as it is)" |
| 262 | This commit | 12-08 | Aimon | `tab_move_skip` (default `YouTube`): on pages whose window title has a listed part, `>` and `<` pass to the page (YouTube's speed) instead of arming the tab move | Kim: "i cannot use > and < for speed change on youtube because of vim. fix this smart" |
| 263 | This commit | 12-08 | Aimon | Notices at once: no fade-in (`render` draws in place, `notice_show` only shows), 8 drawn cards kept (`Card`), the first cards drawn 2 s after start (`notice_warm`), `notice_state_changed` first on `WM_APP_STATE_CHANGED`; fade-out 120 ms | Kim: "vim user feedback is too slow. make vim 5 times faster" |
| 264 | This commit | 12-08 | Aimon | The summon orb is a click-hint target (`aimon_widget_hint_target`, added by `hint.c` `include_secretary` with her body; UI Automation skips our process): its label clicks the orb's centre, a tap | Kim: "make aimon summon clicable with vim navigator" |
| 265 | This commit | 12-08 | Aimon | She, the bubble and the summon orb are lifted when ordinary windows sit above them with `WS_EX_TOPMOST` still on (`uia_window_sunk`); the guard records where a hung UI thread is (`stuck.c`, `stuck=`, logged at the next start; releases keep the symbol table); the quit deadline starts at the quit request (`app_quit_begin`) | Kim: "aimon crashes a lot / not appears on desktop 1 currently" |
| 266 | This commit | 12-08 | Aimon | Click hints no longer label her body or the summon orb (`secretary_hint_target`, `aimon_widget_hint_target` removed; `hint.c` merges only our dialogs' controls); Shift twice calls her | Kim: "exclude aimon from clickable element from vim navigator. i can already call this with shift shift" |
| 267 | This commit | 12-08 | Aimon | `aimon_notes.c` copies note ids with `lstrcpynA`, not `snprintf("%s")`: mingw-w64's GCC reported format truncation (-Werror) and the Build check failed on both architectures | Found by the Build check run for the hung-run line (branch `ci-stuck-check`) |
| 268 | This commit | 12-08 | Aimon | 소환 해제 in the bubble, PC and phone: the server's `dismiss` leaves her nobody's with `away`, every claim refused until a 소환; every device shows its summon icon; web 말풍선 구성 item and 내 기기 line; `tools/android_javac.sh` compiles the phone's Java on a PC |
| 269 | This commit | 12-08 | Aimon | The app shows no menu while she cannot appear on the phone: one card (web.html `renderGate`) with the button to Android's 다른 앱 위에 표시 screen or 아이몬 켜기; `MainActivity` watches the permission and comes back by itself when it is granted; `canAsk` spares Android Go |
| 270 | This commit | 12-08 | Aimon | `park` and `dismiss` reach the server (`AUTHED_`; park never had since 12-02); away answers name the pseudo-owner `away` with a live lease so older builds do not claim in a loop; a same-millisecond older answer and a queued dismiss no longer bring her back; `presence_test.mjs` routes every device call through `doPost` |
| 270 | `ff86c4f` | 12-08 | Aimon | 메모 stays open on a click elsewhere: the PC's panel is no flyout (open and above ordinary windows until Esc, × or a second 메모; the focus comes back where it was), the phone's sheet ignores a tap beside it; 할 일 takes 1,000 characters as 메모장 does (server `NOTES_.TEXT`, PC `NT_TEXT`, phone `LIMIT_TODO`, web `maxlength`; the view's `text`); `notes_preview` links again | Kim: "don't let the ui disappears when i click outside of the note ui. also, remove 200 char limit of note taking" |
| 339 | b8e0fdd | 12-13 | Aimon | A shortcut deleted on the PC (or edited while another device wrote) no longer comes back: `zsync.c` puts `slots` with the `seq` of the get it merged (without it the server treats the put as blind and deletes nothing, `linksFromSlotsPut_`) and, on `stored: false`, merges again instead of overwriting (`Job.retry`); `tools/slots_sync_test.mjs`. Phone and web page already sent the base number. |
| 340 | 61e483e | 12-13 | Aimon | The PC's `pet` and `modules` puts carry the base `seq` too: a switch or module changed on the web page or the phone while a PC sync ran (a swap or an update starts one) is merged again on `stored: false`, never overwritten (`zsync.c` `base_seq_of`, `put_stale`, `put_tail`; what the merge already got stays, the rest goes in the next run). |
| 341 | 87ad270 | 12-13 | Aimon | She starts as soon as the device is up (Kim: "start aimon on booting up on both PC and mobile. If possible as immediately of turning device up"). PC: 시작 시 자동 실행 is a per-user Task Scheduler task "Aimon" with only a sign-in trigger (`aimon_alarm_sched.c` `startup_task_apply` / `startup_task_target`): Explorer started the Run value 22-32 s after sign-in (4 boots measured, Shell-Core 9707 vs Winlogon 7001); the Run value is only the fallback when the task is refused and never beside it; registration, repair and the toggle run on a worker (`tray.c` `startup_run_job`); notices `NOTICE_STARTUP_ON/OFF/RUN/FAIL`. Phone: `LOCKED_BOOT_COMPLETED` (`AlarmReceiver`) -> `BootWait.onLockedBoot` reads a device-protected copy of pet on / 폰을 켜면 자동 실행 / signed in (`BootWait.mirror`, written at every change and service start) and starts `TailmonService` at the first unlock through `BootWait` (directBootAware specialUse service waiting for `ACTION_USER_UNLOCKED`, gives up after 30 min); `BOOT_COMPLETED` stays the fallback. Not run on a phone; the PC task checked by registering it here. |
| 342 | 317ac53 | 12-13 | Aimon | 클립보드 보내기 moves into 파일 보내기 (Kim: "merge send clipboard into send file"): with the `clip` module on, the bubble's 파일 보내기 card offers it beside 파일 고르기 / 파일 더 담기 and 가방 비우기 (PC `bag_menu`, phone `ParcelActivity.bagMenu`); the 메모 composer's button and the phone's 메모 tool are gone; the module itself is unchanged |
| 343 | b707772 | 12-13 | Aimon | The upcoming-alarm notice's button is 지금 끄기 (Kim: "implement turn off now when aimon alarm is comming (30m left) ... skip the day while keeping the schedule"; PC 3706b6b, phone 9d8b27b): the repeat stays, the card that follows names the next ring (or says a one-time alarm is off) and offers 되돌리기 while the ring is more than 30 s ahead; the phone's pet card has the button too; both 알람 lists show 다음 한 번 꺼짐 with 되돌리기; a notice turned off on another device closes on the PC too. Makefile: `BUBBLE_PREVIEW_OBJS` moved above the test rules that use it (they linked stale objects under `make -j`). No server change. |
| 344 | f493841 | 12-13 | Aimon | C stays C: the Rust conversion was weighed and declined (2 of section 5's 171 rules and 9 bugs in all of HISTORY are the memory class, none on a released build; the shipped 32-bit MinGW target is Rust Tier 2 without host tools); instead a workflow of its own, `memcheck.yml`, runs two advisory jobs through `tools/ci_memcheck.sh`: the native-gcc tests under ASan and UBSan on a push to `master` that changes C code, and `-fanalyzer` over every root `*.c` weekly; both also by hand | Kim: "... convert aimon from c to rust. if anticipated not to have advantage for that, give me the fair reason" |
| 345 | 4892d9e | 12-14 | Aimon | The core, away and species sims free the core and their buffers before they return: the first `memcheck.yml` run found no memory error, only these exit-time leaks, which would have kept the advisory job red on every C push | First `sanitize` run on `f493841` |
| 346 | 76c8e44 | 12-14 | Aimon | CI speed, "CI speed" in `release.yml`'s comments: the build job's checkout is `fetch-depth: 1` (it reads only `git log -1`: the Makefile's `BUILD_TIME`; a full clone took 39 s), both `Aimon.exe` builds run `make -j"$(nproc)"`, and the Server logic tests (all 22 of the serial list, none dropped) start together, each to its own `test-logs/<name>.log`; a failed test's log is printed and the step fails if any failed. `api_vm_test` stays out of the batch and runs alone afterwards: it asserts the event loop's lag (< 150 ms) and held-wait timings and failed with 20 processes sharing the CPU. The same session found the 27-minute "slow CI" was not slow: CI took 4.2 min (Release 252 s, Memory checks 66 s) and the session's hand-written poll waited for 3 runs while path filters started 2; `AGENTS.md` now names `me/tools/ci_wait.py`. `android.yml`, `memcheck.yml` and `tools/ci_memcheck.sh` (plain `gcc`, no `make`) are unchanged | Kim: "takes too much time on ci run" |
| 347 | b87ef07 | 12-14 | Aimon | `cal_cycle_test` and `cal_test` leave the concurrent Server logic batch and run alone after it, beside `api_vm_test` (19 batched + 3 alone = 22). `cal_cycle_test` it asserts that five quick calendar edits make one debounced call, and in the first concurrent run (Release 49125960861, push 18ec00b) 20 processes on the runner's CPU spread the edits over two calls (2 !== 1), so that run published nothing; `cal_test` asserts that a month of 5,000 events lists in under 1.5 s, CPU-bound, the next flake of the same kind. Lesson: a test that asserts a count inside a time window or a latency is not batch-safe; grep a test for debounce/lag/sleep-then-count asserts before running it concurrently | Kim: "takes too much time on ci run" |
| 348 | This commit | 12-14 | Aimon | No Google Calendar connection anywhere (Kim: "this is a public service planned. if there's no way, just remove the function"; a public app needs Google's verification on a domain we own, sslip.io cannot be verified): the 달력 is Aimon-only and the 일정 알림 module is gone; server aaa7ed1, PC a270c0c and 1a92c72, phone 1b75d55 and b6cee79, read-only repeats 84d2010. Sign-in and 날씨 기분 stay; old builds' `calendar*` keys and `calSync` are dropped or answered quietly | Kim's reply to the OAuth question |
| 349 | This commit | 12-14 | Aimon | Shortcut add and delete show at once, and no note of a setting change (Kim: "faster feedback for shortcut add and delete on aimon and no notification of setting change"). Web editor (`server/web.html`): an added shortcut is drawn before the server answers under the id it asks the server to keep (`linkAdd` takes `l` + 8 hex, so the answer, or a lost answer asked again under the same request id, lands on the same row), a delete takes the rows out at once; a refusal or an unreachable server puts them back (`scUnshow`, `scBack`); a delete of a row whose add is not answered yet waits for the answer (the server ignores an id it does not know) and the row cannot be opened meanwhile (`scAdding`). Phone: the numbered shortcuts' delete was already shown at once; when the account does not take it, `Account.editSlots` now takes that edit alone back from the cache (`revertEdit`: only keys still holding what the edit left, so a second edit waiting in the queue stays) and redraws the bubble; the account's own list (`Links`) already did. PC: the file watcher's reload no longer says "Settings reloaded" (a sync from another device wrote vim.ini): only a problem in the file is told (`RELOAD_PROBLEMS_ONLY`); the tray's 설정 다시 읽기 still answers. `tools/shortcuts_web_test.py` (59 checks: held answers, refusal, a lost answer, a delete before the add is answered; its `scMoreBtn` click is a script click, the pointer one failed on load); `PetTest.unsavedShortcutEditGoesBackLocally`. PC account list (past slot 30): `zlinks_add_web` now draws the row at once under the id it asks the server to keep (`ZLink.pending`; the worker uses `Job.id`), a list read meanwhile keeps it (`carry_pending`), the add's answer keeps it or takes it out (`settle_add`), and until then it cannot be pinned, dragged, counted or deleted (a delete in that second answers the 삭제 failed note; the web editor queues it instead). A yes with no list after it leaves the row unproven (`pending` 2, the server may have taken a duplicate address for the link it already had) and forces the next read past an unchanged change number (`g_unproven`); any list settles it. A refused delete keeps the row it took out (`Job.back`) and puts it back unless the forced read that follows returned the server's list (never across an account switch). `tools/zlinks_test.c` 37 checks. |
| 350 | cd047e3 | 12-14 | Aimon | The phone's 알람 sheet is one height on all four tabs (Kim: "each tab (alarm, timer, stopwatch and world) ui has different height which is inconvenient in ux design in mobile"). Cause: `ClockSheet`'s sheet was WRAP_CONTENT and `ClockUi.CapFrame` / `MaxScroll` measured AT_MOST, so the sheet was as tall as the shown tab's content and jumped at a tab change. Now `ClockSheet.onMeasure` sets the sheet to `min(room, max(75 % of the screen's height, 420 dp))` (room = the window less the 40 dp above it; the screen's height, so the keyboard only shrinks it to the room above; the 420 dp floor makes a landscape phone take the whole room), a `Stack` measured EXACTLY gives its `flex` the leftover (height 0, weight 1; WRAP_CONTENT and no weight otherwise), `CapFrame` / `MaxScroll` keep an EXACTLY spec, and the page is MATCH_PARENT in the holder: each list fills and scrolls inside, the bottom controls (알람 추가, the timer and city fields) stay at the sheet's bottom on every tab. The selected tab is `setSelected` for TalkBack. Only the phone: the web page has cards, not tabs, and the PC window was one size already. Tests: `ClockSheetTest.tabsShareOneHeight` (all four real pages at 1080x2200, 2200x1080 and 1080x1100: one sheet height, the last control on the page's bottom, 15 alarms scroll); `UiShotsTest.clockTabsLightAndDark` adds the four tabs to `ui-shots` (light, dark, text 1.0 and 1.3). `tools/android_javac.sh` passes; CI's emulator is the first run; not looked at on a phone. | `ClockSheet.java`, `ClockUi.java`, `ClockSheetTest.java`, `UiShotsTest.java`, docs/ANDROID.md "알람" |
| 351 | This commit | 12-14 | Aimon | Nyamo Egg ships, Nyamong has its hubs (Kim: "generate and complete nyamo assets. if possible, complete other aimons too"; ChatGPT's allowance was at 7 %, so five Gemini Nano Banana images, one attempt each). `nyamo-egg`: `egg_idle`, `egg_wobble`, `egg_hatch` cut from Gemini sheets on white (`clips.plan.json`, keyed by `aimon_key_white.py`), pack built, `packs.list` line; anim check (hatch pop 2.14), `species_sim` 3 h and the playback check (worst clip-change jump 2.1 %) pass. The first hatch sheet dropped the shell top in one cell (pop 4.33): the plan now slides it down behind the bottom half over cells 7-11, and the redraw's cells 2-12 came 1.34x larger than its cell 1, so it is cut from cell 2 (`scale first`, `order`). `nyamong`: sit, lie and hang hubs from one 2x2 Gemini sheet (sit and hang by eye height, lie by sit's factor through the new `aimon_fit_reference.py --k`), `head_ruler` set, and a 22-sheet `clips.plan.json` (from Damkong's); no clips yet, so she still falls back to Nyamo. `docs/ART_TODO.md`: what every form still lacks and the command that prepares its next batch (Nyamong 23 images, Pokong and Kokong 24 each, Porong and Cogi eggs 3 each, six battle-form designs through `assets/species/nyamo/concept/battle-refs.job.json`); docs/ANIMATION.md 8 points to it. Lessons in section 5 (size the character by its head; a part leaves over several cells). |
| 352 | 4127597, d5c25d7, c35abb1, 2f67ec3, this commit | 12-14 | Aimon | 오늘 끄기 (Kim: "add turn off for today in aimon alarm on both notification and its core. keep the current turn off alarm with bubble chat"): one state on the server (`alarms.off` windows, `alarmOff`), every alarm fire, not timers, quiet until the next local 0:00 with no write at 0:00; phone notification, pet card and 알람 sheet, PC card and 알람 window, web alarm card; 지금 끄기 unchanged. The tz an off call sends ends its window but is not stored (a review found it rewrote the account's zone). |
| 353 | c0e65fc, this commit | 12-14 | Aimon | 클립보드 보내기 is no module (Kim: "in send a file, let me choose between send a clipboard and send a file. remove send clipboard from modules tab"): 파일 보내기 always asks; `clip` frozen at 1 on the server, dropped from `MOD_KEYS`, `[modules]`, the 모듈 tab and submenu; the phone's Handoff poll and the PC's whoami run while signed in. |
| 354 | This commit | 12-14 | Aimon | Nyamong's first clips, 6 of 29 (Kim: "generate nyamong assets. i'm ordering this several times", then a screenshot of Studio at 0/29): `idle_breath`, `idle_sit`, `sleep_loop` and `hang_loop` from her approved hubs (no image), `sit_down` from one Gemini Nano Banana sheet (Antigravity CLI `agy -p`, the ruler canvas attached, white keyed out) and `stand_up` its reverse; `place` moved the sit hub and `idle_sit` 0.115 body heights onto sit_down's planted paws. The anim check passes, head steps 1.5 %. Gemini's walk drew cells 4-8 1.37x the ruler's cell 1 and failed (set aside; docs/ART_TODO.md). No pack yet, so she still plays Nyamo. ChatGPT's allowance was above 90 % used; this order's five Gemini images are spent. |
| 355 | 3753124, 016627e | 12-15 | Aimon | The phone's 알람 sheet: a picked sound file comes back to the sheet, and the bottom button is 저장 while an alarm is open (Kim: "when i choose default sound -> choose file then choose a wav file, i'm forced to go home screen"; "the bottom button should be save instead of add new alarm"). Cause of the first: `ClockActivity.onStop` ended the sheet under the system's file picker, so its task was empty when the picker closed (the home screen) and the section editor behind the pick was never reached on a phone. `picking` keeps the sheet while the picker is in front (`endsOnStop`), the alarm's id survives the sheet's end under the picker (`onSaveInstanceState`, never the account key). 저장 (`NT_SAVE`) sends the typed name, hides the keyboard and closes the row; changes are still sent as they are made. 알람 소리's menu gains 구간 다시 고르기 (`CK_TONE_PART`) for an alarm with its own sound; 소리를 준비하는 중… while a file is copied and hashed. `ClockSheetTest` (저장 / 알람 추가, `sheetEndsOnStopUnlessThePickerIsOpen`); `tools/android_javac.sh` passes; not run on a phone. | `ClockActivity.java`, `ClockAlarms.java`, `Tx.java`, `ClockSheetTest.java`, docs/ANDROID.md "알람" |
| 356 | a2a2631, 187bd4e, 0bd1e19, cf693c1, c09be7f | 12-15 | Aimon | The phone's alarm sound section editor is made for a thumb (Kim: "i want to implement selecting custom section of a song"): the part was already stored and rung (`tone {k, n, s, e}`), the editor was two typed fields and two 1000-step sliders behind a picker that sent the user home (row 355). Now the waveform (64 bins, the bubble's colours) has two drag handles, `−0.1` / `+0.1` buttons per handle (held = repeat), a 구간 m:ss.d (최대 3:00) line and a play / 정지 preview with a playhead; rules in `AlarmToneRange` (0.1 s to 3 min, nothing the server refuses can be produced); it opens on the alarm's saved part (구간 다시 고르기); 올리는 중… and failures stay in the dialog. No server, PC or storage change. Also `ClockSheetTest.tabsShareOneHeight` counts the pinned control's bottom margin (CI's first run of it failed: 376 expected, 364 was; the layout was right). `tools/android_javac.sh`, `AlarmToneRangeTest` on the JVM (6 tests); the dialog itself not run on a device. | `AlarmToneEditor.java`, `AlarmToneWave.java`, `AlarmToneRange.java`, `AlarmToneRangeTest.java`, `Tx.java`, `ClockSheetTest.java`, docs/ANDROID.md "Custom alarm sound" |
| 338 | dad7a6c | 12-13 | Aimon | Offline means no Aimon on that device (Kim: "When there is no network connection, aimon appears on phone though sync between device ... could be broken"). Phone: `TailmonService.netUp` (default-network callback, an answer to a request sent after the last network event, under one lock); PC: `g_net_down` generation (a transport failure while `InternetGetConnectedState` says no link, two transport failures of one generation in a row since a virtual adapter keeps that call TRUE, a 2 s link watch). 3 s after the loss a holder walks off; the summon orb stays dimmed with 네트워크 연결 필요 and a tap says why and sends nothing; back online the owner renews and teleports in. Arrival only on the device's own grant (owner, `clear`, not parked, `ownAt` > 0, valid lease): `showAhead` / `show_ahead`, the parked fresh resume and every relay-word show are gone; a relay `gone` is never `clear` (연우: it desynced `handTo_`'s `from`). | Offline: no Aimon, orb stays |
| 337 | This commit | 12-13 | Aimon | Windows capture retries a busy clipboard without blocking and publishes either image format; a newer capture wins. PNG creation requires a free filename, even when every numbered slot is taken. Android keeps the editor open until the selected image is copied. | Default capture copies the image |
| 336 | This commit | 12-13 | Aimon | The phone's tap-through yield is gone (the owner: "disable transparent aimon while using phone, as it delays using aimon and rather reduce usability of it on mobile"): a tap outside her window no longer makes her window NOT_TOUCHABLE at alpha 0.8 with her body faded to 45% for 1.5 s, so a tap on her is never lost to the fade; `TailmonService.yielding` / `endYield` / `fadeYield` and `RoamPolicy.YIELD_*` / `yielding` / `yieldViewAlpha` are removed, `RoamPolicy.window(gone)` is {0, 1} or {1, 0} (hidden for the keyboard). The 30 s roam hold after an outside tap stays. Tests: `RoamPolicyTest`, `PetYieldTest`. No setting, PC unchanged |
| 335 | This commit | 12-13 | Aimon | Web weights onto the type scale (docs/DESIGN.md): card and row titles, the release and shop headings, summaries, legends and the plus/minus amounts 700-800 to 600 (`title-s`); hero numbers 800 to 700 (`disp`); cap tags 700 to 500 (`cap`); the brand 800 to 700; the avatar initial and the count badge 600. `overflow_web_test` 156 and `modules_web_test` 145 pass | Left from the polish round: headings still looked heavy |
| 334 | This commit | 12-13 | Aimon | Aimon UI 2 web polish from ChatGPT's look review (docs/DESIGN.md): radius md 14→12 and lg 20→16, title 20/650→18/600 and display-s weight 700→650 (page titles, pet name 800→650), light `--e1` cards are a 1 px line edge with no shadow (the note drag lift takes e2; the segmented thumb has its own light `--thumb-sh`); stat tiles 20/600 with no shadow; nav: the selected item is accent icon and label with no pill, icons 20; settings: the 아이몬 card's 12 rows grouped under three cap labels (움직임, 모양, 소리와 상태; en/ja added), 24 between groups, row padding 16; skeleton radius 8. No new colours | Kim: "overall uis are not stylistic and modern of entire aimon" |
| 333 | This commit | 12-13 | Aimon | Phone polish round (ChatGPT look review, docs/DESIGN.md bfbf60e): `Ui` radius md 12 / lg 16 and title 18; the note composer's and a pinned note's 📌 emoji become the Material Symbols pin (`NoteSheet.withPin`; the spec said GoogleIcon `keep`, but that is Google Keep's logo, not a pin); confirm cards (`PetCard`): the first choice is the filled action (`bad` with `surface` text when `danger`), the rest ghost, 40 dp; segmented tabs (`NoteSheet`, `ClockSheet`): surface-3 thumb raised in light, selected label `acc` medium-bold, no filled accent thumb; a coloured note's row and field are its colour mixed 12 / 18 percent into `surface` (`NoteStyle.tint`; the picker dot keeps the full colour); the bubble's buttons are ghost except the one main action. `tools/android_javac.sh` passes; not looked at on a device. | `Ui.java`, `NoteStyle.java`, `NoteSheet.java`, `ClockSheet.java`, `PetCard.java`, `PetBubble.java` |
| 332 | This commit | 12-13 | Aimon | Aimon UI 2 polish round on the PC (ChatGPT's look review, docs/DESIGN.md bfbf60e; `aimon_theme.h`): radius `AT_R_MD` 14 to 12 and `AT_R_LG` 20 to 16 (the bubble, notice and note cards, menus; the clock's alarm rows now use md), `AT_FS_TITLE` 20 to 18 (no panel text uses it yet), new `AT_FS_BTN` 14, `AT_BTN_GAP` 8, `AT_ROW_PAD` 16, `AT_TINT_LIGHT` 0.12 and `AT_TINT_DARK` 0.18. The alarm card in `secretary.c` (the card that shows in the corner with 끄기 / 다시 알림, and the file, download, note and tip cards that share it) is radius 16 with the same 1 px `line` edge and the same ring shadow, which stays inside DESIGN e2; its actions are two 36 px buttons, radius sm, 8 px apart, 14 px labels: the primary `acc`, the secondary (the close label) tonal `surface-2`; `AT_NOTE_H_FILE` 100 to 112 for it. The clock's alarm rows (`aimon_clock.c`) are radius 12 with 16 px padding, `surface-2`, an 8 px gap, the time at 26 and the meta at 13/400. A coloured note (`aimon_notes.c`) is its colour mixed 12 % (dark 18 %) into the surface, the text stays ink, and the picker dot keeps the full colour. Light e1 cards have a 1 px `line` edge and no shadow (they never had a shadow here; only a dragged note keeps its lift shadow). No new colours, no new font (GDI+ has no weight 500: the labels are regular). Checked: bubble, notice (810), notes and clock (325) previews at light, dark, High Contrast, 100 to 200 %, 0 failed; looked at the alarm card, the clock list and the coloured note in light and dark. mingw-w64 `-Werror` is CI's first run. |
| 331 | This commit | 12-13 | Aimon | Empty-state art on the PC: `tools/empty_art_pc.py` scales `assets/ui/empty-{notes,alarms,calendar,offline}.png` (960x720, ChatGPT) to 320x240 into `assets/ui/pc/` (PIL LANCZOS, scale only; run it again when a picture changes), `vim.rc` embeds them as RCDATA `EMPTY_NOTES`, `EMPTY_ALARMS`, `EMPTY_CALENDAR`, `EMPTY_OFFLINE` (the Makefile rebuilds the resources when one changes), and `aimon_empty.c` draws them as the notes list, the 달력 tab, a failed load and the clock's alarm and timer lists show. The previews have no resources, so `aimon_empty_use_placeholders` loads `assets/ui/pc/empty-*.png` from the current folder (the grey block only when a file is missing). Checks: `Aimon.exe` links with the four PNGs inside; clock preview 325 checks and notes preview pass; pictures at 100 / 130 / 150 / 200 %, light, dark and High Contrast in `aimon-design-cmxkie8xv/jiwoo/j/`. |
| 330 | This commit | 12-13 | Aimon | Phone empty-state art: `res/drawable-nodpi/empty_notes|alarms|calendar.webp` (640x480, scaled from `assets/ui/empty-*.png` with PIL LANCZOS, WebP q90, no other change), so `EmptyState` shows them; `UiShotsTest` also draws the empty notes sheet, light and dark (`notes-empty-*.png`). `tools/android_javac.sh` passes; not looked at on a device. | `res/drawable-nodpi/empty_*.webp`, `UiShotsTest.java` |
| 329 | This commit | 12-13 | Aimon | Aimon UI 2 polish round from ChatGPT's look review (7/10: too many filled surfaces, containers too round, headings too heavy): docs/DESIGN.md radius `md` 12 and `lg` 16, `title` 18/600 and `disp-s` 650, light `e1` cards a `line` edge with no shadow, only a view's one main action filled, a confirm card's destructive choice filled `bad` with `surface` text and Cancel ghost, the segmented thumb `surface-3` with an `acc` label (never a filled accent), a note's own colour a 12 % / 18 % tint; `tools/design_check.py` floors `surface` on `bad` at 4.5 | Kim: Aimon's UIs "are not stylistic and modern" |
| 328 | This commit | 12-13 | Aimon | Aimon UI 2 art: the empty-state pictures and the welcome hero from ChatGPT web (one chat per picture, subjects checked by ChatGPT) in `assets/ui/` as 960x720 transparent PNGs, scaled only: `empty-notes`, `empty-alarms`, `empty-calendar`, `empty-community`, `empty-offline`, `welcome-hero` (docs/DESIGN.md "Empty state"); `empty-community` redrawn by ChatGPT with the same hedgehog pet (the first had a puppy). The web build turns them into WebP; the phone and the PC take their copies next | Kim: "if need elements, create using chatgpt and gemini" |
| 327 | This commit | 12-13 | Aimon | Alarm switch that failed while another alarm's editor is open: `alFix()` (`server/alarms.html`) now clears each row's drawn-state too, not only the list's. Before, the open editor made `alDraw` redraw the rows one by one, and a row whose HTML was unchanged (an off alarm, whose text does not tick) was skipped, so the switch the user had just flipped stayed flipped and disabled until something else changed that row. That was also the intermittent failure of `tools/modules_web_test.py` "a failure elsewhere keeps what is typed" (about 1 run in 4 on plain master); the check now waits for the rollback state itself (`checked` and not `disabled`). 15 runs in a row: 145 passed, 0 failed; overflow 156, notes 67, calendar 75. |
| 326 | This commit | 12-13 | Aimon | Empty states, PC component (오아's empty-spec; docs/DESIGN.md "Empty state"): new `aimon_empty.c` / `aimon_empty.h` draw art 160 px tall (4:3) centred, 16, a title in title-s / ink, 4, one sm line in ink-2, in the empty area (320 px wide at most; the art is dropped and the words stay when the block does not fit with 24 px above and below), through `AeStyle` (the panel's two fonts, colours and px per design px). The art is the RCDATA resource `EMPTY_NOTES`, `EMPTY_ALARMS`, `EMPTY_CALENDAR`, `EMPTY_OFFLINE` (1.5x PNG, drawn scaled with its alpha); a build without it shows the words alone, so nothing waits on the PNGs. Used by the notes list (to-dos, 메모장, the 달력 tab's empty day, a failed load = offline) and the clock's alarm and timer lists; the archive's status lines, the clock's 'loading' and the calendar's one-line 'nothing' stay plain text. `clock_preview` and `notes_preview` put a flat translucent grey block where the art goes (`aimon_empty_use_placeholders`, never art; `AIMON_PREVIEW_NOART=1` turns it off) to check the room at 100 / 130 / 150 / 200 %. Checks: all four preview exes pass (clock 325 checks, notes all, bubble, notice 810), no -Werror warning. |
| 325 | This commit | 12-13 | Aimon | Aimon UI 2, web empty states (docs/DESIGN.md "Empty state"): one `emptyState()` component in `server/web.html` (art 213x160, `title-s` title, optional `sm` line, no card, max width 320; the art is dropped, text stays, when the block does not fit the view between header and tab bar with 24 px above and below; `fitEmpty()` measures it on render and resize) used by the empty notes and memo pad, the empty calendar day and agenda, the alarm list, the module catalogue and installed-modules lists (a search miss stays text) and the published ideas list; the search miss, "all done" and one-line "nothing" rows stay text. `tools/build_web.py` turns `assets/ui/{empty-notes,empty-alarms,empty-calendar,empty-community,empty-parcels,empty-offline,welcome-hero}.png` into WebP `/p/<hash>.webp` (426x320, the hero 640x480; pixels are never edited) listed in `window.AIMON_ART`, and fills `{{hero_art}}` on the welcome page; a picture that is not in `assets/ui` yet is left out and the empty state shows text only. The web has no parcels list and no offline view, so `empty-parcels` and `empty-offline` are unused here. No art in the repo yet (현진's PNGs land via 오아); checked with throw-away test frames, removed again: light and dark at 360 and 1000 px, and 800x400 (art dropped); overflow 156, modules 145, notes 67, calendar 75. |
| 324 | This commit | 12-13 | Aimon | Phone empty states (오아's spec): new `EmptyState` view (art 160 dp tall 4:3, title-s title, one sm line, no card; the art goes, text stays, when art and text do not fit the list area with 24 dp above and below (the scroll's own height, redone when it changes)) now shows for an empty 할 일 / 메모장 / 보관함 list (`NoteSheet.empty`), the alarm list (`ClockUi.empty`) and an empty calendar day (`CalView`), in place of the plain centred text. The art `res/drawable-nodpi/empty_notes|alarms|calendar.webp` is not in yet: until the file exists it is the text alone. Loading and failed lines stay plain; no parcels, community, offline or welcome view exists on the phone. `tools/android_javac.sh` passes; not looked at on a device. | `EmptyState.java`, `NoteSheet.java`, `ClockUi.java`, `ClockAlarms.java`, `CalView.java`, `docs/DESIGN.md` |
| 323 | This commit | 12-13 | Aimon | `tools/clock_preview.c` shoots a hovered weekday button on the open alarm row (`<tag>-hover-day`, light / dark / High Contrast, 100 to 200 %), so a hover that vanishes on a white row (the light `press` = surface3 = surface case, review: 사나) shows in the pictures; the stale comment in `aimon_theme.h` about `line` being an ink alpha is corrected. Checks: clock preview 325 checks, 0 problems; the light picture shows the hovered day as a grey circle. |
| 322 | This commit | 12-13 | Aimon | CI fix, `UiShotsTest.petCardLightAndDark` failed with BadTokenException (the test gave the target Context to a Dialog that `PetCard.card` shows at once, and an app Context has no window token): `PetCard.build` makes the dialog and its content without showing it, `card` = `build` + show + width, and the test draws the dialog's decor view from `build`. `tools/android_javac.sh` passes; the CI run is the real check (13 PNGs). | `PetCard.java`, `UiShotsTest.java` |
| 321 | This commit | 12-13 | Aimon | `tools/design_tokens.py --print c`: the `press` field of a light bubble row is `line` (light `surface3` is white, so a hover vanished on a white card; 사나 #283, 지우 #293); a dark row keeps `surface3`. The rows now match what 지우 pasted into `aimon_theme.h` by hand (base `#dee5e5`, cherry `#e8ddd7`, mint `#d4e5dc`, mono `#e0e0e0`). The tool's `--check` is unchanged (it writes only web and studio). |
| 320 | This commit | 12-13 | Aimon | Aimon UI 2, PC step 2c (the token tables as `tools/design_tokens.py --print c` prints them): `aimon_theme.h` `bubble_light`, `bubble_dark` and the four bought themes (night, cherry, mint, mono; 오아's sets from `tokens.json`) are pasted from the script, so the base rows' `line` and the presets' `acc_soft` are opaque; a light row's `press` is its `line`, not the script's surface3 (white on a white surface, so a hover or press would vanish; review: 사나 - 히메키 fixes the script, then the paste is identical), and a coloured note card's rim is the ink at 14 % so it tints with the card; the numeral size for the alarm ring's time is `AT_FS_NUM_M` (40), matching DESIGN.md's `num-s` / `num-m` / `num-l` (26 / 40 / 46). the bubble card's outline in a dark theme is line-strong (`AT_EDGE_DARK` #455A5E, night #435666; DESIGN.md e2/e3), a light card keeps `line` and its shadow. Checks: the four preview exes pass (bubble, notice 810, notes, clock 325 checks, 0 problems), -Werror compile clean; pictures in `aimon-design-cmxkie8xv/jiwoo/c/` and `d/` (dark edge). |
| 319 | This commit | 12-13 | Aimon | Aimon UI 2, web themes from `assets/ui/tokens.json` (97aaff7's night, cherry, mint, mono sets): `python tools/design_tokens.py` rewrote only the four bought themes' ink colours in `server/web.html` (the accents already matched today's), so the `--theme-*-ink-l/-d` values now come from the tokens (design_check passed first). `--check` clean; overflow 156, modules 145. |
| 318 | This commit | 12-13 | Aimon | Aimon UI 2, web step 2b-2: the standalone pages (`web/login.html`, `welcome/template.html`, `static/status.html`, `privacy*.html`) take the same 16 colour roles as the app: `tools/build_web.py` copies them from `server/web.html`'s generated `aimon-colors` blocks at `/*@aimon-roles*/` (light) and `/*@aimon-roles-dark*/` (dark) and stops the build if a page lacks a marker; the pages' own hex values are gone. The welcome page's and the app's `theme-color` metas read the same `bg`, and `tools/design_tokens.py` writes `web/static/manifest.webmanifest` `background_color` (light bg). The Google sign-in button keeps Google's own branding colours; only the page around it moves. Also DESIGN.md 6899d46/eb37935: the dark `--e2`/`--e3` edges are `--line-strong`, and a pressed chip (`button.chip`) is radius sm while a static badge stays xs. Checks: `design_tokens.py --check` clean; overflow 156, modules 145, shortcuts 47, calendar 75, notes 67, studio ui_test; light and dark screenshots of login, welcome (ko, en), status, privacy at 360 and 1000 px. |
| 317 | This commit | 12-13 | Aimon | Phone UI 2 step 7, bought themes: the four 말풍선 테마 (night sky, cherry blossom, mint, mono) take their full token sets from `assets/ui/tokens.json` (printed by `tools/design_tokens.py --print java`) in the 18-value `Theme` constructor, with bg, surface-3, line-strong, ok, warn and gold; the legacy 12-value constructor is gone. `tools/android_javac.sh` passes; not looked at on a device. | `PetBubble.java` |
| 316 | This commit | 12-13 | Aimon | Phone UI 2 step 3, pictures of the phone views: `UiShotsTest` draws the notes sheet, the pet's bubble (plus one landscape, the scroll fallback; it fails when the bubble is taller than the screen) and the pet card, light and dark at text sizes 1.0 and 1.3, to PNGs; the emulator step pulls them and CI uploads the artifact `ui-shots` (14 days, warns when empty). Both `gradle connectedDebugAndroidTest` calls get `-Pandroid.injected.androidTest.leaveApksInstalledAfterRun=true` (else Gradle's uninstall deletes the pictures first); the test puts the `pet` cache, notes tab and notes back. Review fixes (사나): the landscape scroll takes the tail height from the card's own measure, the pin grows with the text size. `PetCard.card` is package-private for the test. `tools/android_javac.sh` passes; the tests have not run (CI is the first run). | `UiShotsTest.java`, `.github/workflows/android.yml`, `PetBubble.java`, `PetCard.java` |
| 315 | This commit | 12-13 | Aimon | Aimon UI 2, PC step 2b (Quiet Teal colours; docs/DESIGN.md Values, `assets/ui/tokens.json`): `aimon_theme.h` `bubble_light` / `bubble_dark` take the 18 base values, `accent_light` / `accent_dark` the six accents (teal #16766F / #75C8BE first), acc-ink #FFFFFF light / #102527 dark, acc-soft the accent mixed 12 % light / 14 % dark (`AT_ACC_SOFT_A_*`), acc-hover 14 % toward black / white; the calendar's ok / warn colours follow (`AT_OK_*`, `AT_WARN_*`). The bought themes (night, cherry, mint, mono) stay as they were until 오아 gives them sets. `tools/clock_preview.c` and `tools/notes_preview.c` carry their own palettes and now use the same values. Checks: the four preview exes pass (bubble all, notice 810, notes all, clock 325 checks, 0 problems), -Werror compile clean; before / after pairs in `aimon-design-cmxkie8xv/jiwoo/compare-2b/`. |
| 314 | This commit | 12-13 | Aimon | Aimon UI 2, PC step 2a (shapes on today's colours; docs/DESIGN.md): the radius roles in `aimon_theme.h` sit on the ladder 6 / 10 / 14 / 20 / 28 (the bubble, notice and panel cards 20, controls, chips, toasts and icon buttons 10, list container 14), the bubble's, notes', calendar's, clock's, alarm ring's and notice card's fonts are on the type steps 12 13 15 17 24 30 (the times read at a glance keep today's sizes as a numeral role `AT_FS_NUM_L` 46 the clock's stopwatch and timer digits, `AT_FS_NUM` 40 the alarm ring's time, `AT_FS_NUM_S` 26 the clock's list times; review: 사나), the field radius is `AT_R_FIELD` (`AT_R_PILL*` removed), the bubble's quick switch and the notice card's switch are 36x22 with an 18 thumb (off = a filled track), a row is 36 and a button 36 high (the clock's bottom bar, field and send button too), the hover is 120 ms and the bubble's close 120 ms, and the clock's undo toast is inverse like the notes'. Checks: the four preview exes pass (bubble all, notice 810, notes all, clock 325 checks, 0 problems); before / after pairs in `aimon-design-cmxkie8xv/jiwoo/compare/`. Correction to row 304: `bubble_preview.exe` wrote no PNGs then (its folder was missing), so bubble was proved by `gcc -E` only; the PNG compare there covered notice. |
| 313 | This commit | 12-13 | Aimon | Aimon UI 2, web step 2b: the Quiet Teal colours (`assets/ui/tokens.json`, DESIGN.md) in `server/web.html`'s colour block: light and dark roles, the six accents, their inks (`#fff` light, `#102527` dark) and `--accent-soft-a` 12 % / 14 %, written by `python tools/design_tokens.py` (design_check passed first); studio's `--acc-ink` is `#fff` light and `#102527` dark. The bought themes keep today's lines until the tokens carry them. Only the token block changed: overflow 156, modules 145, notes 67, shortcuts 47, calendar 75, studio ui_test PASS; light and dark screenshots of every view. The standalone pages (login, welcome, status, privacy) still hold their own colours. |
| 312 | This commit | 12-13 | Aimon | `tools/design_tokens.py`: one command turns `assets/ui/tokens.json` into the colours of every platform. It runs `design_check.py` first and stops on a miss, then rewrites the colour block of `server/web.html` between `aimon-colors:light|dark` markers (the 16 roles, the six accents with their own `--accent-N-ink`, the themes with `--theme-X-ink`, `--accent-soft-a` 12 % / 14 % as DESIGN.md says) and the three `--acc-ink` values of `studio/studio.html`; `--check` only reports; `--print java` / `--print c` print the rows for `PetBubble.java` (ACCENT_*, ACCENT_INK_*, Theme rows with the six UI 2 fields, THEMES) and `aimon_theme.h` (bubble_light/dark/themes, accent_*; `press` = surface3, `acc_hover` mixed 0.14) without editing them. `applyAccent` now takes the ink from `--accent-N-ink` / `--theme-X-ink` (it was one `--accent-ink`), so each accent has the ink the check verified. Tested with today's palette (no change), the ChatGPT raw set and `assets/ui/tokens.json`; without `themes` the theme lines stay. |
| 311 | This commit | 12-13 | Aimon | Phone UI 2 step 4, alarm screen: `AlarmActivity`, `AlarmSlide` and `AlarmMission` take the dark token values of docs/DESIGN.md (bg #10191B, ink/ink-2, surface-2 track, acc #75C8BE with accInk #102527, bad #EE9696) in place of their old grey/cyan literals; layout and sizes unchanged. NoteStyle and ClockSheet read the bubble theme, so they already follow step 2b. `tools/android_javac.sh` passes; not looked at on a device. | `AlarmActivity.java`, `AlarmSlide.java`, `AlarmMission.java` |
| 310 | This commit | 12-13 | Aimon | Phone UI 2 step 2c, bubble: the pin mark is the Material Symbols `push_pin` vector (`res/drawable/ic_push_pin.xml`, tinted ink-3) instead of the 📌 emoji; the search field and weather switch on a fixed `LIST_FULL` (7) shortcuts, not on how many rows fit; when the card is still too tall at 2 rows (landscape) the quick settings and buttons sit in a scroll so EXIT stays reachable. `tools/android_javac.sh` passes; not run on a phone. | `PetBubble.java`, `res/drawable/ic_push_pin.xml` |
| 309 | This commit | 12-13 | Aimon | Phone UI 2 step 2b, colours: `PetBubble.Theme` base light/dark rows and `ACCENT_LIGHT`/`ACCENT_DARK` take the Quiet Teal values of docs/DESIGN.md (assets/ui/tokens.json: every role incl. bg, surface3, lineStrong, ok, warn, gold; acc-ink white / #102527; acc-soft the accent 12 % light / 14 % dark in surface, checked >= 4.5:1 for the six accents). The four bought themes keep today's colours until their set lands. |
| 308 | This commit | 12-13 | Aimon | Phone UI 2 step 2a, shapes on today's colours (docs/DESIGN.md): `Ui.role` snaps every literal corner to the radius roles (hairlines stay, 6-10 sm, 11-13 md, 14-20 lg, above xl) in `PetBubble`, `PetCard`, `NoteSheet`, `ClockUi`, `CalView`; the bubble card is `R_LG` 20, rows and buttons 44 dp (touch), the quick rows 36, 7 rows shown (was 8 x 38, same height; fewer when the card is taller than the screen), the switch track a pill, button text 13 (`T_SM`); `PetCard` dialog radius lg, title 20, body 15, choices 44 dp medium weight, and the hint is a toast (ink ground, surface text, sm). Not done: the 📌 pin mark in `PetBubble` stays an emoji (the phone has no Material Symbols font yet), sheet grab bars (none are drawn). |
| 307 | This commit | 12-13 | Aimon | Aimon UI 2 colour values, "Quiet Teal" (ChatGPT web, with Aimon's own teal as the base accent): `docs/DESIGN.md` gives the light and dark roles and the six accent presets (same order: teal, blue, violet, pink, orange, green; `acc-ink` white in light, `#102527` in dark), `assets/ui/tokens.json` is the machine copy and `tools/design_check.py` passes on it (every floor, both modes, six accents). `surface-3` is white in light. The four bought themes are full sets too (ChatGPT, same chat): new neutrals, and each keeps its own accent hue (night blue, cherry pink, mint green, mono grey), with an accent for the other page mode for the web. In dark, `e2` and `e3` carry a `line-strong` edge (`line` on `surface-3` is 1.05:1; 사나's review). Type gains `num-s/m/l` (26/40/46, bold, tabular) for clock, alarm and timer digits, and a chip's radius is `sm`, a badge's `xs` (지우's PC questions) | Kim: Aimon's UIs "are not stylistic and modern" |
| 306 | This commit | 12-13 | Aimon | Aimon UI 2, web step 2a (shapes on today's colours, 협업 board cmxkie8xv): every screen applies the `docs/DESIGN.md` tables. Radii are the roles (`--r-xs|sm|md|lg|xl|pill`; `--r-old-*` and literal px gone), font sizes snap to the type steps (inputs stay 16 px on touch), motion uses `--dur-*` and `--ease-out`, elevation `--e1..3` has the DESIGN.md values (dark = a line edge, no shadow). Components: buttons 36 px, 44 px on touch, with `.btn.tonal` and `.btn.danger`; fields hover `--line-strong`; switch 36x22 with an `--line-strong` track; segmented control is a `--surface-2` pill with a `--surface-3` thumb and e1 (light `--surface-3` is now white so the picked option shows); toast is `--ink` ground with `--surface` text (the `--toast-*` tokens are gone); dialog e3, phone sheet top corners xl (no grab bar: nothing drags it) and no backdrop blur; card padding 16 and e1; badge `.chip` radius xs; tab bar and header are solid (no backdrop-filter), tab icon 24, selected tab `--acc`; skeleton is a flat `--surface-2` pulse (no gradient). The check mark and the link arrow are Material Symbols (`check`, `open_in_new`). Standalone pages (login, welcome, status, privacy) use the same radii, type steps and 44 px buttons; studio's primary button text is `var(--acc-ink)` (`#fff`) and its scales block equals web.html's. No new colour. Checked: overflow 156, modules 145, notes 67, shortcuts 47, calendar 75, studio ui_test PASS; before/after screenshots light + dark. |
| 305 | This commit | 12-12 | Aimon | Phone UI 2 step 1, no visible change: `PetBubble.Theme` gains `bg`, `surface3`, `lineStrong`, `ok`, `warn`, `gold` (filled from today's colours for the light/dark base and all 4 bought themes, so mono and night never read 0); `Ui.java` holds the scales of docs/DESIGN.md (space, radius, type, motion, ease curves) and the 120 ms literals in `PetBubble` and the yield fade read it. |
| 304 | This commit | 12-12 | Aimon | Aimon UI 2, PC step 1 (design memo on the 협업 board cmxkie8xv): `aimon_theme.h` is the one place for the PC look's numbers: the bubble's colour tables (`bubble_light/dark/themes`, `accent_*`, only `secretary.c` takes them with `AIMON_THEME_TABLES`), the notice card's colours, the calendar's status dots, the radius roles (`AT_R_*`, used as `S(AT_R_CTRL)` in notes / clock / calendar), the bubble's and menu's geometry, the motion times, and the 4-pt space and type scales step 2 moves onto. Every value is the one the code had: `gcc -E` of the 8 files before and after differs only by `2 * 6` for `12`, a `u` suffix and the accent tables' place, and the bubble and notice preview PNGs (100 cases) are byte-identical (the clock and notes previews draw the live time, so their bytes differ run to run). Step 2 changes the values in this file. |
| 303 | This commit | 12-12 | Aimon | Aimon UI 2, web step 1 (design memo on the 협업 board cmxkie8xv), no visible change except one fix (in dark mode the note colour swatches' check and no-colour icons are light `--note-ink`, `#f1f3f4`, where the fixed `#202124` was nearly invisible on the dark surface): `server/web.html`'s `:root` holds the scales (`--sp-1..8`, `--r-xs|sm|md|lg|xl|pill`, `--fs-cap|sm|body|title-s|title|disp-s|disp`, `--e1..3`, `--dur-fast|base|slow`, `--ease-out|in`, one block between `aimon-scales:begin` and `:end`) and the colour tokens (new `--surface-3`, `--line-strong`; the page's own old radii are `--r-old-lg|md|sm` until step 2). `tools/build_web.py` copies the scales block into `login.html`, the welcome template, `status.html` and the three privacy pages at `/*@aimon-scales*/` and refuses to build when `studio/studio.html`'s copy differs (z reads studio from GitHub, so it cannot include a file). Those pages' colours now use the shared names (`--surface`, `--ink`, `--ink-2`, `--ink-3`, `--acc-ink`; same values). Every exact-match `px` of a radius, font size, gap, padding or margin in the page and its four partials (`alarms`, `notes`, `community`, `social`) is a token (about 330 places; values off the scale stay, step 2 snaps them). No hex colour is left outside the `:root` block of `web.html` (the Google button, the toast, the 11 note colours and their ink, the six accents and four themes are tokens now). The accent flash on load is gone: `applyAccent` moved into a `<head>` script, reads the accent and theme from tokens (`--accent-0..5`, `--theme-night|sakura|mint|mono`, `--accent-ink`, `--accent-soft-a`; light and dark follow the page's colour scheme without a listener) and keeps the last look in `localStorage.aimonLook`, so the first paint has the right colour. Checked: overflow (156), modules (145), notes (67), shortcuts (47), calendar (75) and studio `ui_test` pass; the overflow test's 108 screenshots of today's master and this build, with animations off, are pixel-identical in light, dark and with accent 3, sakura, night and mono set (except the live clock in 설정). Not done in step 1: the Pretendard metric fallback (`size-adjust`) needs per-OS font metrics. |
| 302 | This commit | 12-13 | Aimon | Aimon UI 2 design system: `docs/DESIGN.md` is the one source for the look of the phone, PC and web (colour roles, contrast floors, type, space, radius, elevation, motion, components, icons and art, the bans: no gradients, glass, glow, emoji icons, colour-bar cards, tint over character art); `tools/design_check.py` checks a token file's contrast floors for the base sets, six accents and four themes. Colour values follow from the ChatGPT direction. `surface-3` is white in light (a segmented thumb in grey on a grey track was invisible, 1.06:1), a sheet's grab bar appears only where a swipe closes it, the PC's hover/press fill is `line` in light (`surface-3` there equals `surface`, so press vanished on white; 사나's review), and an empty state drops its art only when the block does not fit with 24 px above and below, with the art mapped per view | Kim: Aimon's UIs "are not stylistic and modern" |
| 301 | This commit | 12-12 | Aimon | `tools/android_javac.sh` compiles each run in its own folder (`run-<pid>` under the shared download cache, removed at exit); the JDK and jars stay shared. Two sessions checking different worktrees at once wiped each other's `out/` and `stub/` (727 false "cannot find symbol", "rm: Directory not empty"). Checked: two runs at once, both PASS | 사나 (board, parallel Android checks) |
| 300 | This commit | 12-12 | Aimon | The phone's pass-through hint is a fade, not a number (the owner: the "2s / 1s" countdown "disrupts"): an outside tap eases her to 45% overall opacity in 120 ms (`TailmonService.fadeYield`, view alpha `YIELD_LOOK`/0.8 over the window's 0.8), more taps only extend the 1.5 s hold, the end eases back in 240 ms; animator scale 0 sets it at once; screen off and teardown restore 1. `yieldSecondsLeft`, `yieldNextChangeMs`, `TOUCH_SEC`, `drawYieldCount`, `yieldTick` are gone (supersedes the countdown of rows 288/290). |
| 299 | `40069d1`, `61c567e`, `8cfba10` | 12-12 | Aimon | Voice in screen recording on PC and phone. The microphone is recorded with the device's sound, as one mixed track or two (`record_tracks` mix | split), and a new mode 음성만 writes only sound (.m4a; phone Music/Aimon). Module keys `record_mic` (default on), `record_mic_gain` (-12..24 dB), `record_audio_kbps` (96..320), `record_tracks`, `record_mic_ns` (phone only) go through config.c, zsync.c (MOD_KEYS 35), Code.js, web.html, the 모듈 menu, notice and README; the microphone's device is PC-local (`[modules] record_mic_device`, never synced). One clock stamps picture and sound (PC QPC, phone nanoTime): gaps are exact zeros, a source clock off by more than 5 ms gets one sample dropped or repeated, the end is cut or padded to the clock (recmix.h / RecMix.java; recorder-test 41 checks incl. 60 min at +-0.1 % drift within 5 ms, RecMixTest 7). 음성만 never overrides the switches: with 마이크 and 기기 소리 both off it does not start and says why (NOTICE_VOICE_NONE, phone R_VOICE_OFF). The PC's AAC encoder stops at 192 kbit/s (its page shows '256 (이 PC는 192)'). Known limit: with speakers (not headphones) the microphone also hears the device's sound a little late, an echo. Not run: a phone, ear-checked A/V sync, the 64-bit build (CI) | Owner: "add voice recording to screen recording of aimon which had advanced settings and of course has precise recording" |
| 298 | `5b647f2` .. `2233a52` (F4) | 12-12 | Aimon | An alarm rings the owner's own music: a part (0.1 s to 3 min) of an mp3, m4a, aac, wav or flac file of at most 40 MiB, `tone {k: sha256, n, s, e}` on the alarm. The server keeps each account's tones (`web/parcel.py` `/parcel/tone-up|tone|tone-del/<account hash>/<k>`, signed tickets; `alarmToneBegin` -> `{have}` or one raw POST whose answer carries a receipt r bound to the ticket's expiry -> `alarmToneFinish {k,r}`; `alarmToneGet`, `alarmToneList`; at most 30 per account; names are normalised, not refused). A tone no alarm has used for 30 days is deleted by the API host's daily `web/api/tone-cycle.mjs`. Editors on all three: the web page (server/alarms.html: waveform, handles, 미리 듣기), the PC clock window (waveform strip with drag handles and m:ss.d fields, `aimon_tone.c` `tone_peaks`) and the phone (알람 소리: 파일 선택 / 저장한 소리 / 기본 소리). Rings: the PC decodes the part with Media Foundation and loops it sample-exactly on its own waveOut voice (3 x 100 ms) with the rise; the phone prefetches soonest alarm first into device-protected storage, checks the SHA-256 and loops the part through a ~200 ms streamed AudioTrack. A file that cannot play, or a voice that dies mid-ring, falls back to the default sound with a line on the ring card. Checks: alarm 200, clock 325, alarms_test 235, api_vm_test 178, parcel_vm_test, tone_cycle_test, alarm_tone_web_test 23, javac 74 files / 19 tests. Not run: a real upload to the VM, a phone, a stuck sound driver | Owner: "in alarm, let me set custom alarm with my music file which had part selection supporting also wav and flac" |
| 297 | `516d160` | 12-12 | Aimon | `PetCard`: the choice buttons' labels are centred, and a tap outside the card closes it for every `PetCard.show` caller. The cause: Dialog's own outside test measures the decor view, which a `Theme.Translucent` activity such as `PageAccessActivity` can leave screen-sized, so the card's own bounds are tested instead. A cancel finishes the activity (`PetCard.java:51`), so the outside tap starts no clipboard flow and writes no 나중에. Compiled in CI only | Owner (screenshot of 브라우저 주소 읽기): "fix this text ... should be center aligned ... let the window be closed when touch another area" |
| 296 | `e34fb95`, `4713792` | 12-12 | Aimon | The phone's upcoming-alarm notice is seen. It was on an `IMPORTANCE_LOW` channel, so Samsung filed it under Silent with no status-bar icon. It is now on `alarm_upcoming2` at default importance with no sound or vibration, and a user's block on the old channel carries over. The old channel goes after its live notices move. Her card shows the same words with 열기 while she is up (`TailmonService.alarmCards`). The card and the notice go together on a ring, a skip, a delete, a time edit, `pre` 0, a 다시 알림 or the module off, and come back for a later fire after the module is turned on again. Lead time is still the alarm's `pre` (default 30). Not built: holding a finger on the screen keeping her yield count at 2s. Android tells an overlay only of a finger going down (`ACTION_OUTSIDE`), never of it lifting. `AccessibilityService.onMotionEvent` with `SOURCE_TOUCHSCREEN` takes every touch away from other apps. The observe-only `setObservedMotionEventSources` is `@hide` `@TestApi`. A touch-exploration passthrough region overrides TalkBack. Only root or Shizuku `getevent` could see the lift. API 34 javac only, no device run | Owner: "Upcoming alarm notification on aimon alarm"; "While holding touchscreen, aimons disable timer (2s 1s) should be fixed on 2s" |
| 295 | This commit | 12-12 | Aimon | The six shipped forms' 18 empty clips are drawn (ChatGPT sheets) and packed: Nyamo attack_heavy, hit_heavy, faint, guard, victory; Damkong run, run_start, run_stop; Porong blink, run_start, run_stop, wave; Cogi blink, run_start, run_stop, guard, skill, wave (commits b1306e8, a4e5ca2, 2efae4d, 94219ae, 921efc6, abab47a). Cogi's wave waves its ears with every wheel planted, Nyamo's victory has no hop | Order: "generate and complete empty animations of currently existing aimons" |
| 294 | This commit | 12-12 | Aimon | `notes_keep_web_test.py` no longer depends on timing in its 보관 checks (3 of 205 failed on this PC under load, also on the commit before this work): the row hides at once but the 되돌리기 toast comes with the server's answer, so the test waits for the toast; and it counts only the `noteSet` calls after 되돌리기, since the archive list's own reload (`noteArc`) may land before or after the test clears its call log. Test only, no app change |
| 293 | This commit | 12-12 | Aimon | A redraw never moves focus to another control of the same name (연우's review: a gone row's 삭제 handed focus to the row above's 삭제, so a queued Enter deleted the wrong row): `stableSwap` and Studio's `focusFind` take the control at the same place or none, then the box itself (`tabindex=-1`, no ring), never a text field (it raises the phone's keyboard and moves the caret); Studio's `focusRestore` gives the page the focus when the control never comes back (`modules_web_test.py`, two cases) |
| 292 | This commit | 12-12 | Aimon | Web page and Studio keyboard and fit: text fields, selects and the notes textarea show a 2 px inside ring on focus (the old border-only change was faint, plain checkboxes had none, the sort select none), a sheet closed by Esc returns focus to its opener also when a redraw replaced it (the 메모 import sheet returns to the menu button; Studio's order sheet too), the shortcut search is 38 px like the module search beside the sort select, a field's text is 15 px regular (the ideas form had its caption's 13 px bold), the toast breaks a long word; `overflow_web_test.py` now measures headings, rows, cells, cards and the toast, seeds long alarm/note labels, and fails a cut text that has no title or 전체 보기 |
| 291 | This commit | 12-12 | Aimon | Web page keyboard: a live redraw keeps focus on links, textareas, tabindex and role=button controls too (`stableHtml` finds the control again by id/data/label/href and its place among equals), a gone control hands focus to the box's text field or the box, never BODY; the alarm list's in-place row refresh (`alRows`) and the calendar's said-line use it, so an alarm switch keeps focus when a snapshot changes another row; a swap waits while an IME composes in the box (`modules_web_test.py` checks it) |
| 290 | This commit | 12-12 | Aimon | Studio polish: one height and padding for selects, file pickers and the control row's buttons, a commit row wraps instead of spilling, the head's message has a tooltip, the search list closes when focus leaves it (Esc returns to the field), "no results" is text not a link, a refresh waits while a field is being typed in (Korean composition is not cut); the phone's seconds count shows only while she is visible and the keyboard is down |
| 289 | This commit | 12-12 | Aimon | Studio keyboard: focus survives every redraw (a new commit's refresh, the batch table's repaint, a select that changes the route, busy buttons, the colour chips), a refresh keeps the scroll, Space and Enter on a focused button no longer play the clip, one tab stop per batch row, a form page's colour swatches are buttons (`ui_test.py` part focus) |
| 288 | This commit | 12-12 | Aimon | The phone's touch feedback is a number, not a card (the owner: the 1.5 s card "covers the screen"): while taps pass through her `CatView.onDraw` draws the seconds left ("2s", "1s", `TOUCH_SEC`, `RoamPolicy.yieldSecondsLeft`) small on her body, restarting at each outside tap; `TOUCH_YIELD`, `TOUCH_TYPING` and `TOUCH_FULLSCREEN` are gone (her fade shows the keyboard); `TOUCH_AWAY` stays for a real tap on her while she is leaving. |
| 287 | This commit | 12-12 | Aimon | Turning the phone on brings her to the phone: on unlock a relay `summon` and `claim("unlock")` in parallel, retried until confirmed; `gone` carries her state; the PC no longer draws her ahead of a parked holder's `wake`; phone taps that do nothing say why, Aimon-styled choosers, 화면 녹화 menu in the PC's order | Kim: "when i turn on my phone, let this summon to my phone either. of course the speed is the most important priority" |
| 286 | This commit | 12-10 | Aimon | After an Alt+= / Alt+- pinch the next scan of that Chromium window first sends the page's root again (`uia_note_pinch`, `pinch_take`, `pinch_refresh`: ScrollIntoView on the root Document), so the hints match the page; setting `pinch_refresh` | Kim: "when zoom in, vim navigator doesn't match to the elements either (after alt+ or -)" |
| 285 | This commit | 12-10 | Aimon | 메모's text field starts as one line and grows with the text on the PC, the phone and the web page (`field_lines_min` 1, `applyFieldSize`, `ntGrow`), the phone sheet has one mic-or-send slot, chips only with text, and no title row while the keyboard is up; the web 할 일 field is a `<textarea>`, Enter sends on a keyboard and breaks the line on a touch screen, 추가 keeps the keyboard up | Kim: "increasing box size when text gets longer rather than initial big box in aimon" |
| 284 | 6e1e085 | 12-10 | Aimon | Studio: the order form names the model the PC will use (its default, snapshot `models.def`); an order is saved compare-and-set, so another device's is kept | Kim: see the model before assigning |
| 283 | This commit | 12-10 | Aimon | Share confirmation & bag retry fixes (아윤 #43, 연우 #39): `ParcelActivity` shows file name(s) with [가방에 넣기] / [취소] before any server call on `ACTION_SEND` / `SEND_MULTIPLE` (2026-12-04 exported share target rule; bubble picker stays tap-free); `parcelReady` retry stops after 60 min or on `auth:` / `no key`; `g_gone` tracks 12 ids; `fail(s ? 0 : T_PC_UP_FAIL, s)` shows server reason | 아윤 #43 & 연우 #39 |
| 282 | 9891bba | 12-10 | Aimon | 파일 보내기 is her bag: files are bagged, she stays; a 소환 takes them along, she puts the bag down and they arrive (`presence.bag`, core phase 3, `parcel_sync` / `parcelSync`) | Kim: "when i let aimon bag a file, then on pc i summon the aimon still wearing the bag, then the aimon put the bag down then file transfer succeeds" |
| 281 | This commit | 12-09 | Aimon | Button drag review fixes (미나미 #30): PC and phone send moves one at a time and show the confirmed layout with the unanswered moves applied (a failure leaves out that move); closing the PC bubble ends a carry; a carried drop redraws an answer that came meanwhile |
| 280 | 73b12ce | 12-09 | Aimon | 메모 review fixes: a send or typing ends web dictation and a late result writes nothing; the phone saves the draft and the edit while the recognizer is in front; `tools/notes_web_test.py` |
| 279 | This commit | 12-09 | Aimon | 아이몬 메뉴's process starts on a thread of its own (`web_start_thread`): after a local build our exe path names a build Windows has not seen, and its check inside `CreateProcess` (97-177 s) froze the UI thread until the guard ended her; the worker waits for the start before the one-time code, a balloon after 3 s; `input_stalled`'s deadline starts first; the guard's line keeps our functions (4 DLL calls at most) | Kim: "currently aimon stuck on this pc. find the prob and fix" |
| 278 | This commit | 12-09 | Aimon | PC 메모's text field spreads while it has the caret (`field_lines_min` / `field_lines_max`: 4 lines, 8 in 메모장, up to 45 % of the panel; a few lines again on leaving, after the button is up, wherever: `g_field_hold`, held by the capture and the button state) and scrolls: its own wheel handling (the EDIT had none without `WS_VSCROLL`; the panel hands the wheel over the field to it) and a scrollbar shown only when the text is longer (`g_field_bar`, dark theme on a dark panel); the phone's `NoteSheet` field the same (`applyFieldSize`: 45 % of the room above the keyboard, its own scrollbar thumb) | Kim: "i cannot scroll up and down from aimon note input"; "while aimon note input is focused, spread the box" |
| 277 | This commit | 12-08 | Aimon | Android CI: failed emulator tests and the app's crash become public annotations (`tools/ci_junit_errors.py`); `NoteSheet.failed` resets the keyboard mode |
| 276 | 9d883b5 | 12-08 | Aimon | 메모 on the phone: an edit is kept on leaving only when its text changed, waits for the list, and leaves a gone note's text as a new note; a hardware Enter adds in 할 일 |
| 275 | bb5f79a | 12-08 | Aimon | CI fix: `NoteSheetTest`'s listener gets `listen` / `canListen` and checks the mic, the Send key, `heard` and `resumeEditing`; `tools/android_javac.sh` compiles the emulator tests too |
| 274 | 98a2b8b | 12-08 | Aimon | 메모 usability: the web composer keeps text typed while a note is in flight; the phone keeps an unsaved edit across leaving the app and has a Send key in 할 일; Ctrl+Enter adds a web 메모장 note and, on the PC, adds and closes; voice: the phone's recognizer (🎤), the browser's speech recognition on the web, Win+H named on the PC |
| 273 | This commit | 12-08 | Aimon | Review fixes: the phone's return from Android's overlay screen asks for notifications once in front; a greyed (restricted) overlay switch gets a step and 앱 정보 열기 on the gate; 소환 해제's pending flag resets with the hold and lapses in a minute; a dismiss with a lost answer is checked with the server before she shows again |
| 272 | This commit | 12-08 | Aimon | The bubble's buttons move by drag, PC and phone (all but 아이몬 메뉴 and 아이몬 종료): the server's `bubbleMove` moves one button in the stored layout; the PC's `bmove_*` with Alt+arrows, the phone's long press; shown at once, the answer kept, a failure goes back |
| 271 | This commit | 12-08 | Aimon | A note of either list takes 10,000 characters (server, PC with the offline file read to 16 MB, phone, web); the document's 200,000 bytes are the real bound (`notes.bytes`, text kept); the web page folds long to-dos and edits them in a textarea; a redraw no longer puts one note's typed text into another note's 고치기 panel (`data-nt-for`); `notes_preview` checks 10,000-character notes in the field and the file | 미나미's review: "1001자에서 다시 막힙니다" |

### Alarm owner primitive

The guard handoff uses a nonblocking named mutex and takeover event. Ownership is acquired and released on one thread; private named objects in the native test check the handoff without affecting a running Aimon. An abandoned owner is recoverable; takeover events can outlive a requester, so the guard must verify the requester is live before exiting. The primitive is not yet wired to a process.

### Alarm-only transport

A separate alarm process can initialize `tailmon_call` transport without starting presence, notes or parcel workers. Its caller aborts connections asynchronously, then joins the alarm worker before closing the transport; the process and handoff are separate work.

### PC hard-ring timing

The PC keeps a hard ring sounding beyond the normal timeout and follows a newer live fire without a gap. Check device ownership before showing even a missed notice. For a late auto fire, refresh phone ownership before passing the fire to another device. The local alarm cache remembers missed hard fires across restarts and clears them on account change. The fake-clock test covers these rules; the guard and mission are separate work.

### Hard alarm compatibility

Old clients may automatically answer alarms; ignore automatic and missed answers for hard alarms so another device cannot silence a hard ring without the user.

### Shared panel drawing helpers

The notes panel exposes its rounded fill, outline and text helpers in `aimon_draw.h` for other native panels.

## 5. Lessons learned: rules not to break

### Keyboard hook and input

- **Keep `kb_proc` fast. A slow callback silently loses the hook.** Windows
  removes a low-level hook whose callback exceeds `LowLevelHooksTimeout`
  without telling the process. Since `4b04fd5`, raw keyboard input notices a
  raw event with no matching hook call three times in a row and runs
  `replace_hook`; `7855485` cut the reinstall delay to 1 s. The hook's only
  deliberate wait is `uia_focus_wait(BARE_WAIT_MS)` (100 ms, `da32599`), and
  only while an ask is already pending and recent. Never add blocking I/O,
  UIA calls or `SendMessage` to the hook path. Post to the main window or a
  worker instead.
- **The mouse hook (`mouse_proc`) is as fast as the keyboard one, and the
  cursor swap never runs on it.** `hide_pointer` adds a `WH_MOUSE_LL` hook
  on the input thread, called for every mouse event (a gaming mouse: 1000 a
  second): it writes a tick and posts at most one message. `SetSystemCursor`
  (16 calls) and `SPI_SETCURSORS` (reads the cursor files) run on the
  pointer thread; the input thread only sets `s_ptr_want` and signals.
  Anything of ours that moves the pointer with `SetCursorPos` goes through
  `own_move`, or the hook takes it for the real mouse and shows the pointer.
  The hook also follows touches (`s_rest_pt`, `touch_message`: one
  `MonitorFromPoint` per touch, a post at most once per queued message) and
  blocks those at the screen's top; `touch_edge_back` moves the pointer on
  the input thread, never in the hook. The hook cannot be the only
  detector: a touch an app reads as `WM_POINTER` (Chrome's tab strip) makes
  no mouse input but still moves the pointer, so the touchscreen's raw
  input (`touch_raw_check`) catches those. A touch-made button release is
  blocked only where its press was (`s_touch_lblocked`), or an app is left
  with the button held.
- **Never inject modifier key events.** `ba62724`: an injected Shift up/down
  pair races the physical keys and can leave Shift stuck. To act "after
  Shift", remember the action in the hook and run it from the key-up path
  (`scroll_end_shift_up`). Apps read modifier state with `GetKeyState` when a
  wheel event arrives, so Shift held during a vertical wheel turns into
  horizontal scrolling in browsers. To act while Shift is still held, do not
  use the wheel: `be52799` scrolls `Shift+g` to the bottom through UI
  Automation (`ScrollPattern.SetScrollPercent`), which ignores modifiers,
  and keeps the after-Shift wheel only as the fallback. Its hand-off between
  the hook and the movement thread (`s_end_uia`: ask, asking, done, failed,
  wheel) is lock-free; the hook only moves the state with
  `InterlockedCompareExchange`.
- **Alt reaches menus before your hotkey does.** `c5e5472`: menus and flyouts
  close on Alt down. While a popup is open or the hints capture keys, the
  left Alt is withheld (`alt_should_withhold`, `alt_resolve`) and replayed in
  front of any other key, or as a tap. Any new Alt combination must go
  through that path, not around it. The Alt keys (scrolling, back and
  forward, `g g`) act from `alt_resolve` with Alt still hidden
  (`alt_action_down`, `f539e1f`): replaying Alt in front of the first key
  sent Chrome Alt+J while its download, extension or notification bubble
  was open, so only the second press scrolled. Replayed shortcuts need
  the same focus invalidation as physical ones because the hook ignores
  injected input.
- **"A popup is open" must exclude tooltips and click-through windows.**
  `5ea3a61`: Chrome's link status bubble and Win32 tooltips are owned
  popups, so `popup_open` thought a menu was open and turned bare keys off.
  `46f5976`: Chrome's panels (downloads, extensions, permission prompts) are
  owned popups too, but they take the focus themselves. Chromium gives its
  menus `WS_EX_NOACTIVATE` and `WS_EX_TOPMOST` and its dropdowns
  `WS_EX_NOACTIVATE`; a panel has neither (`widget_hwnd_utils.cc`,
  `menu_host.cc`). `uia_chromium_panel` tests that, and only bare keys skip
  panels (`popup_open(TRUE, ...)`); Alt is still withheld over them so they
  stay open.
- **Release held state on every suspend.** Sleep and resume (`cbdaf8c` on
  `bakup`), session lock (`0212997`), and RDP disconnect or user switch
  (`4b04fd5`) all suspend input and reset motion. `reset_key_state()` must
  clear every pending tap or jump you add (it clears the pending `Shift+g`
  since `ba62724`).
- **Key-up always clears key state.** `c3be97f` (`bakup`): flags set on key
  down were cleared only under a condition, so they got stuck. Clear on every
  key up, whatever mode you are in.
- **Stop motion the moment a key is released.** `23758b6` (`bakup`): velocity
  smoothing and the fractional accumulator made the pointer coast after
  release. The same rule holds for scroll streams: "a release after that
  stops at once" (`3615694`).
- **Act on CapsLock press, not release** (`0bb6577`).
- **Keep the CapsLock state off from the input thread, not only the hook.**
  `capslock_off` (default 1): the hook swallows every CapsLock press it
  sees (the mouse-mode key, and with it Shift, Ctrl or Alt + CapsLock, which
  used to pass through as the real CapsLock). The state still comes on
  where the hook is blind: a window running as administrator gets keys a
  normal process's hook never sees, the lock screen, a paused program, or
  CapsLock already on at start. So a timer on the power window
  (`CAPS_CHECK_MS`, 250 ms) and a post from the hook on every CapsLock or
  modifier key-up (`caps_check_soon`) run `caps_check`, which taps
  CapsLock off with `SendInput`. Rules it follows: it reads `GetKeyState`
  (a thread that receives no keyboard input gets the current toggle state:
  Windows resyncs it on the call), never taps while a modifier is held
  (`caps_mods_held`; the key just released may still read as down), never
  injects Shift (with Windows set to turn Caps Lock off by Shift, it logs
  and gives up), backs off when a tap leaves it on (Windows drops input to
  an administrator window: 0.5 to 8 s, reset on a foreground change), and
  leaves it alone while paused or suspended. The hook ignores the injected
  tap like every injected key.
- **A synthetic click inherits the modifiers the user is still holding.**
  The hints' `Shift` + label and `Ctrl` + label fire on the label's key
  down, while the modifier is still physically down, and apps read
  `GetKeyState` when the click arrives: Explorer toggled the selection
  instead of opening on the double click, a browser opened the Ctrl-clicked
  link in a new tab (twice), and Shift + right click showed Explorer's
  extended menu. `click_when_free` in `hint.c` keeps the click until Shift,
  Ctrl and Alt are up (a 10 ms timer on the hidden overlay window, 3 s at
  most so a stuck key cannot lose the click). Only the plain click goes at
  once. Any new modifier-chosen click goes through it; never inject a
  modifier release to get there (the rule above). The hook already reports
  a withheld Alt in `mods`, which is how `Alt` + label (move only) arrives;
  a key typed into the hints marks that Alt consumed (`alt_resolve`), or
  its release would be replayed as a tap into the app once the hints
  closed, and a seen Alt or Win gets the mask key like a hotkey.
- **Queued keys must go through the same handler as live keys.** `80970eb`:
  keys typed during a scan are replayed through `hint_on_key`, so the ones
  after a Tab wait for the new monitor's scan.
- **Anything that opens the hints must have a way to close them.** `80970eb`:
  the tray cannot open hints while the keyboard is locked, because no key
  could close them. `4b04fd5`: hints opened from the tray while paused get
  their keys, Esc included.
- **A layout may change a key's VK while a modifier is held.** The Korean
  layout sends `Alt` + `=` as `VK_JUNJA` (scan code unchanged), so a VK
  match on `VK_OEM_PLUS` never saw it (phase 19). Match a modified key by
  its scan code too (`zoom_layout_vk`), and only where the program takes
  the key, since a replay would send the remapped VK.
- **An owned popup is not always a menu.** KakaoTalk keeps a caption-less owned `WS_POPUP` banner above its window the
  whole time, and taking it for a menu turned mouse mode, Alt and the bare keys off in KakaoTalk (2026-12-06). Whether a
  window counts is decided in `popupkind.h` only; a new app's window goes into `tools/popup_test.c` with its measured
  styles (`popup_test --live <pid>`) before the rule changes.
- **A key a later hook swallows makes no raw input.** Measured 2026-12-06: `raw_input_check` notices only a hook of ours
  that Windows removed; one installed after ours that eats keys is invisible to it. Look for such a program first when
  keys stop in one app.

### Bare keys (keys without Alt outside text fields)

- **Unknown means "type the letter".** `b474c89`: anything not known to be
  outside a text field (still asking, a caret, an open menu, a game, a remote
  desktop) types as usual. Keep this bias: a swallowed letter in a text field
  is worse than a missed scroll.
- **A typed first `g` still arms `g g`.** Right after a click or a page load
  the focus is unknown for up to half a second, so the first `g` types (the
  rule above) and only the second armed; the top needed `g g g`. Now the
  pass-through path arms the tap when the key typed for that reason alone
  (`s_bare_asked`), and the second `g` jumps only where the answer says the
  focus is outside a text field, so a `g` typed into a text field never
  turns into a jump. The window is 500 ms (`scroll_end_tap_ms`); vim itself
  has no timeout for `g g`, and a lone `g` is swallowed or harmless anyway.
  When the second `g` typed for the same reason, `tap_defer` hands the jump
  to the focus answer (`tap_answer`, within `TAP_DEFER_MS`), dropped when
  the answer says text field, the focus window changed or another key
  came; `0 0` (`key_center`) works the same way.
- **Do not throw away a good answer.** `da32599`: every focus change made the
  answer unknown; background apps and IME windows invalidated the foreground
  answer; a failed poll replaced a good one. The fix: ignore focus events
  from other processes, keep the last good poll answer, retry unknown answers
  quickly, and let the hook wait briefly for a pending ask.
- **In browsers, the UIA focus is not always where typing goes.** Chromium
  reports an input's `aria-activedescendant` target (the highlighted option
  of an autocomplete list) as the focused element, so Zendesk's CC, tags and
  assignee fields looked like a ListItem, bare keys stayed on and `j`/`k`
  scrolled while the user typed. Chromium makes no Win32 caret, but its
  window answers `WM_GETOBJECT(OBJID_CARET)` with a caret that is visible
  exactly while a text input has the focus (its `TEXT_INPUT_TYPE` is not
  none). `focus_classify` asks for that caret (`caret_visible`) before UI
  Automation (`1c0a83b`). Ask the focused HWND only; Chromium's transparent child
  `Chrome_RenderWidgetHostHWND` has a caret that never moves.
- **A shortcut or a typed key makes the answer old.** A shortcut can open
  and focus a field inside the same window with no focus event for a while
  (Zendesk's `Ctrl+Shift+M`, phase 32), and a typed key outside a known
  text field means the answer may be wrong. `focus_key_passed` forgets the
  answer and asks once the keys pause (`FOCUS_TYPED_DELAY_MS`); do not
  narrow it to Tab / Enter / Esc / F6 again, and do not let it make the
  hook wait. One exception, the next rule.
- **A scroll key that typed while the answer was on its way does not ask
  again, and the answer makes it scroll** (2026-12-25, Kim: "i should use
  alt when scroll even though no focus on text input"). The rule above
  took the typed `j` itself for a reason to forget the answer, so `j j j`
  right after a click restarted the wait at every tap and never scrolled.
  `j k u d` that typed only because the focus was unknown (`s_bare_asked`)
  leave the ask alone, and `late_answer` scrolls them when it says no text
  field (`latescroll.h`). Keep the exception to those four keys: `f g h l ,
  .` and every other key can open a text field as an app's own hotkey.
  Never answer the missed scroll by treating unknown as "no text field".
- **A bare key is not let through while the focus is being asked for** (2026-12-25). With Hangul on, the app's IME
  draws the jamo at the screen's top left where there is no caret, and a late scroll cannot take it back. Hold it
  (`keyhold.h`) and then act or type it; never type first. Every way out of a hold types the queue or acts on it: a
  new event that ends one (lock, pause, a click, a mode) has to reach `keys_replay`. The late scroll above is what
  is left for a key that the time limit let through.
- **Every replay runs on the input thread, in one `SendInput`.** From inside the hook that puts the held keys ahead
  of the event being handled; from another thread or key by key, a later key can overtake them (ㅇ ㅓ ㅏ order).
  Never inject a modifier: any modifier going down ends the hold first.
- **The hint key is held only alone** (2026-12-25). Its action opens the hints at once, so a key queued behind it
  would become a hint letter or be typed into the overlay: `hold_more` refuses a key behind it and refuses it behind
  another.
- **What waits for the focus answer belongs to the last key press only.**
  The answer's message is handled right after the hook returns, with the
  next press already down: the same key can have scrolled by itself by
  then (`OWN_MOVE`), and a late `scroll_release` stopped its hold. Take
  such state at the top of `handle_down` and put it back only on the path
  that set it; a modifier clears it too, and nothing late runs while one
  is held (a wheel with Ctrl down zooms).
- **"The app never says" is an answer that stayed unknown, not one that is
  pending.** A notice about it (`NOTICE_BARE_UNKNOWN`) is cleared by any
  known answer, shows once per process and only for the same scroll key
  pressed again after a pause or held. Check such a rule against typing in
  Korean: `d j k u` are ㅇ ㅓ ㅏ ㅕ, and KakaoTalk, the app that never
  says, is where they are typed most.
- **Classify by UIA patterns, not control type alone.** `5ea3a61`: a closed
  `<select>` (ComboBox) and a listbox (List) have a writable Value pattern but
  no Text pattern, so letters there only pick an item. They count as
  `FOCUS_OTHER` unless the Text pattern is present (editable comboboxes keep
  it).
- **A bare key has no Alt press to prefetch on.** `7855485`: the scroll worker
  keeps the list under the pointer warm (every 700 ms for 8 s after a press),
  and a slightly old list that would redirect waits only 150 ms for its
  refresh.
- **`Esc` leaves a text field only in what is a browser, and only after
  the app has had it.** `esc_unfocus` finds the field at the `Esc` press
  and moves the focus after the release, checking again that `Esc` left
  the focus in the field. One press: do not hand the first `Esc` to an
  open suggestion list (Google's box opens one on every click, phase 15). The look and the
  move run on the focus worker; the hook only arms, posts and cancels.
  Electron apps are not browsers here at 1 (VS Code's editor closes its
  widgets with `Esc`). Native apps cannot be given a page (their window
  hands the focus back to the edit control): at 3 the window's focus is
  cleared instead (`SetFocus(NULL)` attached to the app's thread), and
  `focus_classify` must call that blank focus `FOCUS_OTHER` or the keys
  without Alt would still type. Never in terminals: `Esc` is their key.
- **A held scroll key leaves a text field without delaying typing.**
  `hold_unfocus` lets the press type and takes the letter back when it
  leaves; do not hold the press back to avoid the erase (every typed
  `j k u d` would lag, and rolled-over keys would come out of order). Keep
  the look on the worker and after the hold time, not at every press, and
  cancel on any other key, modifiers included, so the erase key is always
  a bare Backspace or Esc.
- **Text shortcuts always need Alt**, and a shortcut whose first letter is an
  Alt-key letter cannot start. `snippet.c` `first_key_taken` warns; update it
  when you add an Alt key (`6622ce0` added `g`).

### UI Automation

- **The child-window scroll fallback reads, never asks** (2026-12-25). `scroll_collect_win32` uses only styles, class
  names, rectangles and the standard bar's range (`GetScrollInfo` with `SB_VERT` / `SB_HORZ`, which the window
  manager answers itself: Microsoft's page names a message, `SBM_GETSCROLLINFO`, only for `SB_CTL`, and Wine and
  ReactOS read the standard bar in the kernel; checked 2026-12-25,
  https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getscrollinfo). A message to the app
  (`SB_CTL`, `SBM_*`, `WM_GETTEXT`) would hang the scroll worker on a hung app.
- **UI Automation never asks our own process** (2026-12-25). Our windows answer through our UI thread, and they hold
  nothing to scroll: `uia_scroll_root` returns NULL for our own foreground window, and `scroll_collect` and
  `scroll_end_pick` skip our pid. A new query of "the front window" needs the same check.
- **A fix that compiles and fails silently looks done.** `pinch_refresh` (2026-12-10) built, passed `zoom-test` and did nothing on a
  live Chrome: it was handed a cache whose elements cannot be called, and every call returned E_FAIL without a word. A step that
  can fail for a reason outside our code logs it (`log = 1`) with the HRESULT, and a change to what the page reports is checked
  against a live page before it counts as done.
- **Create UIA engines one at a time.** `27e5efe`: `b474c89` started the focus
  worker's engine just before the scanner's, and creating two engines at the
  same moment made the scanner's fail about one start in three. Hints then
  stayed off for the whole session. Every engine now goes through
  `uia_engine_init` (under `engine_lock`), and the scanner retries its start.
  **Any new UIA worker must use `uia_engine_init`** and retry a failed init
  (the scroll and focus workers retry every 5 s, `da32599`, `7855485`).
  `uia_engine_init` takes `engine_lock` itself and the lock is not
  reentrant: never wrap it in another `engine_lock` (only the scroll worker's
  own `scroll_engine_init` is called under an explicit lock). The first draft
  of `be52799` did, which would have spun forever and blocked every other
  engine.
- **Never run UIA on the UI thread** (`common.h`): querying our own windows
  from there can deadlock.
- **A cancelled or partial scan must not change persistent state.** The
  prescan starts on every Alt press and is dropped as soon as `j`/`k`
  follows (`e9f57b1`). `729e682`: such a dropped scan, run while Teams was
  busy scrolling, came out slow and nearly empty and put Teams on the
  10-minute skip list. Only a scan that ran to its end may judge a window
  slow.
- **Remember per window, not per process.** `348a968`: `explorer.exe` runs
  every folder window, the taskbar and the desktop; one slow, mostly covered
  folder window turned hints off for all of them. The slow memory keys on
  `(hwnd, pid)` (pid against handle reuse) and counts every element the
  window answered with, not just the visible targets.
- **Lazy-tree apps are slow and empty on the first ask by design.**
  `lazy_tree_window` exempts `Chrome_WidgetWin_*`, Firefox, Explorer folder
  windows (`CabinetWClass`, `ExploreWClass`) and any window hosting a
  Chromium child (WebView2 and CEF, such as the new Teams, `729e682`). Add new
  such apps there rather than tuning timeouts.
- **Do not let a fast window decide when the overlay is done.** The
  history: `f6cb7d4` showed labels 100 ms after the foreground window's
  results; `25e734f` changed the merge order so "first" was no longer the
  foreground window; `267ab08` waits for the whole scan up to `scan_timeout`;
  `348a968` waits for the foreground window (`ClickList.fg_done`) up to the
  3 s hard limit (`SCAN_HARD_LIMIT_MS`). Keep both conditions. One
  exception, made when merging had become safe: with a browser active on
  the scanned monitor (`uia_browser_window`, `browser_first`), its labels
  show as soon as it answered (`scan_ready`). In `f6cb7d4`'s time the slower
  windows were lost; now the kept scan merges them in (`keep_scan`, needs
  `scan_refresh`), and `build_labels` plans free codes for the windows still
  out (`ClickList.pending` x `EARLY_ROOM_PER_WINDOW`), so `keep_labels` has
  codes to give them. A browser covers most of its monitor; what is left is
  usually the taskbar, which must not hold its labels back.
- **Do not hold back fast windows behind slow ones.** `25e734f`: merge in
  completion order, and reference-count the job so a cancelled scan returns
  at once while late helpers clean up after themselves.
- **Container filtering is where labels get lost.** `52e952a`: count
  duplicate inner targets once, and mark containers before compacting so
  every check sees the full list. `af50fc5`: keep actionable cards with
  enough free space and move their click point off inner targets.
  `72e0cbb`: Edit and Button have none of the four patterns but are
  clickable, so only pattern-less list, table and tree items are wrappers.
  `7d5de41`: use the click-point grid (`click_grid_build`), never an O(n²)
  pass. `443b135`: only an element's own content counts. A panel drawn over
  a page holds the click points of the links behind its rows, which made
  each row a container. FindAll lists elements in tree order, so an
  element's descendants follow it without a break. `content_end` is that
  run of candidates whose click points are inside it, and only it counts
  as inner. Click points still avoid every smaller target on the element.
  Validate any filter change with `tools/hint_check` on real pages.
- **UI Automation cannot say what is on top inside a page, so infer it.**
  Chromium's synchronous `ElementFromPoint` is an approximate bounds
  search that it calls "wrong in cases of z-index" (`CachingAsyncHitTest`).
  It hides the rest of the page only under an `aria-modal` dialog. In web
  content a dialog (UIA Window), an open menu (Menu) or a frame's Document
  is on top of the page under it. `17d27bc` (`cover_overlays`) gives a page
  element whose click point is on one the part of itself outside it. Only
  when nothing is left and a dialog or menu later in the tree (a portal)
  covers it does the element go. A frame never drops anything, because a
  sticky header can sit over an embed. A dialog covering 90% of the page
  or more is not an overlay (apps that are one big dialog). Content is the
  run after the overlay in tree order whose rects touch it, the same idea
  as `content_end`. A menu kept with opacity 0 instead of hidden would
  still count as an overlay (none seen yet).
- **Check filter changes on Linux before Windows.** `tools/ax_sim/run.sh`
  runs `uia.c`'s own filters on Chromium's real tree for a page, and
  `OLD=<rev>` shows what changed. Chromium's AT-SPI tree has the same
  bounds and offscreen state as its UI Automation tree. What it cannot
  show is UI Automation's own view rules and other apps.
- **Clip page elements to the page.** `af50fc5`, `72e0cbb`: clip to the
  largest Document, and clip each frame's Document to the one it overlaps, or
  click points land on the browser toolbar.
- **Labels never change meaning while the overlay is open.** `8b0a194`:
  refreshed elements keep their labels, removed ones are retired for the
  rest of the open, and new ones are allocated prefix-free in shortlex order.
  A label the user is reading must not move either: with `keep_labels`
  (default 1) a merge freezes a shown label's text, rect and click point,
  treats an incoming element that overlaps a shown one by at least half of
  their union as the same element, and stops allocating instead of
  lengthening a shown label (`make_room` may only open a retired one). The
  remaining new elements stay unlabelled until the hotkey reloads. The old
  follow-and-retire merge is `keep_labels = 0`. The cost is deliberate: a
  label whose element moved far or went away still clicks where it is
  drawn, which is where the user saw it. Matching by rect alone cannot tell
  "moved" from "replaced" (UIA identity is not carried in `ClickTarget`), so
  following elements gave a label a new letter or a new place between the
  user reading it and typing it.

- **Chromium's IsOffscreen can be wrong where its rects are right.**
  `IsOffscreen` is `BrowserAccessibility::RelativeToAbsoluteBounds` with
  clipping: the walk up the stored tree intersects with every box that
  clips its children (`AXTree::RelativeToTreeBoundsInternal`), and the
  element is offscreen when one of them leaves nothing.
  `BoundingRectangle` is the same walk unclipped. So a clipping box whose
  stored size is stale hides everything inside it from the scan's
  condition while every rect looks right. Google's account menu
  (2026-11-01, `b7871de`): the dialog and its Close button on screen, all
  17 rows of its scrolling list offscreen. UI Automation has no clipped
  rect to check against, so `rescue_offscreen` infers it: a visible dialog
  or menu shows most of what lies inside it. It asks only when a dialog or
  menu shows at most three elements of its own, so pages without one pay
  nothing. The cost: a part of a dialog that is really clipped away (a
  section collapsed to height 0 and kept in the tree, rows under a sticky
  header) gets labels when the dialog shows almost nothing else. A menu
  closed by height 0 whose items fill its rect exactly is recognised and
  left out. Chromium also gives a box of no size the union of its
  children's bounds and never calls it offscreen (the start of
  `RelativeToTreeBoundsInternal`).
- **Chromium's tree lags the screen.** Blink sends moved elements'
  positions to the browser process at most every 500 ms unless the focused
  element moved, and new elements 150 ms after they appear
  (`ax_object_cache_impl.cc`: `GetLocationSerializationDelay`,
  `GetDeferredEventsDelay`); a document still loading sends no location
  changes at all. UI Automation answers from that copy, and `IsOffscreen` is
  computed from it too. So a scan right after a scroll labels the old
  positions, and a scan right after a click can miss the panel it opened or
  see it at its first, unplaced position. `515eb02`: the first scan waits
  `scan_settle` after our own scroll, click, end jump or back/forward, in
  Chromium windows only (native apps answer synchronously). The wait is
  measured from our last `SendInput`/`PostMessage`. Any new action that
  changes a page (a new key that scrolls, clicks or navigates) must call
  `page_acted` in `input.c` with its kind (`PAGE_SCROLL`, `PAGE_CLICK`) and
  point.
- **Ask Chromium to catch up instead of waiting for it.** The 500 ms is a
  throttle on location-only messages (`SerializeLocationChanges`). Any
  serialization of tree updates or events takes the pending position and
  scroll changes along (`SerializeUpdatesAndEvents`:
  `TakeLocationChangsForSerialization`), and an action's event is
  serialized immediately, past the 150 ms deferral too. A UI Automation
  `ElementFromPoint` over the page is such an action: the fragment root
  calls `BrowserAccessibility::HitTestSync`, which starts an asynchronous
  hit test in the renderer (`CachingAsyncHitTest`), and the renderer fires
  a hover event with immediate serialization
  (`RenderAccessibilityImpl::HitTest`). The browser applies it in
  `OnLocationChanges` and fires `EVENT_SYSTEM_SCROLLINGEND` (an
  out-of-context WinEvent) for every scroller whose offset changed; ignored
  nodes fire nothing, but Blink keeps scroll containers unignored. So the
  settle wait (`settle_begin`, `settle_step` in `hint.c`, `uia_flush` on the
  flush thread) flushes and listens. After our scroll the first flush goes
  out 30 ms after the last wheel tick (`SETTLE_INPUT_MS`: the wheel has
  reached the page and been applied in a frame), after a click at 300 ms
  (what it opened slides in). A flush answered by a scroll report means
  the page moved since the flush before: flush again, 35 ms later (Blink
  takes a new scroll offset once per frame, so a flush at once can find
  nothing new while the page still moves; the first draft did that). The
  verdict of a flush is read when its hit test returns
  (`WM_APP_FLUSH_DONE`, `hint_flush_done`) plus a 15 ms grace: the
  report, if any, is fired before the browser answers the hit test
  (measured: within a millisecond). A flush with no report then means the
  tree is current: "stopped" when an earlier flush moved the page,
  "asked" when two flushes a couple of frames apart found nothing (one
  alone could fall between the frames of an animation that has only just
  started). A report alone never ends the wait: Chrome with animation
  effects on animates a wheel scroll for 100 to 200 ms (`kInverseDelta`
  6 to 12 frames), Edge can animate longer, and only a flush that finds
  nothing new proves the page stopped. A hit test that did not reach the
  page (`flush_at`: the element found is not the window's process, so
  something covers the page) proves nothing, and the wait runs out
  `scan_settle` as before, as after back / forward (a loading page sends
  no positions). The same wait starts after a scroll the window reported
  itself (the mouse wheel, a touchpad, keys, the page's script), capped at
  300 ms, which covers physical scrolls for the first time; reports within
  `scan_settle` of our own action are its own and start nothing, and a
  page that scrolled through a whole such wait (a live chat) is left alone
  for 10 s. The flush point must be on top in that window and over its
  page area (`uia_page_point`: our action's point if it is on a
  `Chrome_RenderWidgetHostHWND`, else that window's centre), or there is no
  flush. Reports are matched by top-level window, not process: WebView2
  pages run in a process of their own. `scan_flush = 0` restores the fixed
  wait. Reasoned from Chromium's source (2026-11) and measured on Windows
  on 2026-11-03 with `tools/flush_probe.c` (`EVENT_SYSTEM_SCROLLINGEND`
  timed against posted wheel notches and hit tests): the throttle, the
  immediate first report and the flush behave as read. Still unverified:
  that the hit test passes through our click-through overlay while it
  shows the status text (the probe ran with the hints closed; `flush_at`
  now says whether the hit test reached the page, so waits that end at
  the time limit only with the hints open would show it).
- **Start the wait with the action, not with the hotkey.** The first
  version waited only inside an open, and `hint_prepare` and
  `adopt_prescan` refused the prescan whenever a wait was due (any action
  within `scan_settle`): a hotkey 300 to 650 ms after a scroll, the
  common case, waited for a flush and then for the whole search. Now
  `page_acted_at` posts `WM_APP_PAGE_ACTED` (once per 100 ms burst, so a
  scroll stream does not flood the UI thread), `scroll_event_proc` treats
  a scroll the browser reported the same way, and `settle_poke` runs the
  same state machine with the hints closed. `settle_done` writes the end
  tick into `fresh_tick`; `settle_window` ignores actions and reports
  before it, so the open that follows scans at once and keeps its
  prescan. An open during the wait joins it (`settle_begin`,
  `g_settle_wait`) and `settle_done` starts its scan. A newer action moves
  a running wait instead of starting another (`settle_rebase`, on every
  timer step and on each post), since the floor and the proof belong to
  the newest action. Nothing else may end a running wait: `cancel_scan`
  and `start_scan` only drop `g_settle_wait`; killing the wait with the
  overlay would lose the freshness record. A page that scrolls by itself
  is treated by who waited: the hints waiting through a whole wait leave
  it alone for 10 s as before (`g_restless_root`), a wait ahead of the
  hotkey that ran out only stops its own kind for 5 s
  (`SETTLE_BACKOFF_MS`), or a live chat would be flushed without end and
  a long wheel scroll would turn the hotkey's wait off. The flush runs on
  a thread of its own (`flush_worker`): on the scan worker it queued
  behind a scan, and the scan started early would have delayed the very
  flush that confirms it.
- **Measure the browser; do not assume its animation.** The 230 ms floor
  before the first flush was Chrome's worst-case animation, but on this
  machine Chrome does not animate at all: Windows' animation effects are
  off (`SPI_GETCLIENTAREAANIMATION`, which Chrome's
  `gfx::Animation::ScrollAnimationsEnabledBySystem` follows), so every
  scroll paid 200 ms for nothing, and the hotkey (312 to 422 ms after
  the scroll in the log) arrived before the scan had even started.
  `scan_early` reads that setting and starts the scan on the first flush
  that reached the page (`settle_early_start`); the confirming flush
  still runs, and movement after the early scan marks it stale
  (`g_settle_stale`) so `settle_done` scans again, which keeps the proof
  for browsers that do animate. What must hold: the early scan starts
  only on a flush that reached the page; a newer action makes it stale
  (`settle_arm`); an open adopting it keeps `g_settle_wait`, so a stale
  verdict reaches it (`adopt_prescan`, `start_scan`); `cancel_scan`
  drops the early mark of the open's own scan; `settle_blocks`, not
  `settle_needed`, decides whether an open must wait. Measure with
  `make flushprobe` before touching the `SETTLE_*` constants.
- **Chromium shows a page's clickable divs only when they say so
  themselves.** Blink's `AXNodeObject::IsClickable` tests the node's own
  mouse listeners (`HasAnyEventListeners`) and the role; a handler on an
  ancestor gives the element `kClickAncestor`, which `IsClickable` and so
  `IsInvocable` (the UIA Invoke pattern) ignore. React attaches every
  handler to the root container, Google's `jsaction` to the document, so
  their plain divs expose nothing but, with a `tabindex`, the focusable
  state (`UIA_IsKeyboardFocusablePropertyId` = `kFocusable`). Browser
  windows (`scan_web_window`) now search with `web_condition`, the usual
  one OR keyboard-focusable, and `focusable_left_out` keeps of the
  elements that came in that way only those worth a click. What else
  Blink calls focusable, and why each is left out: anything with
  `tabindex="-1"` (`<main>` and headings that scripts focus after a route
  change: Text control type, or over a quarter of the page's visible
  area, or a container of real targets, which `filter_containers` drops
  because a focusable-only element is never actionable); every scroll
  container since keyboard-focusable scrollers (Scroll pattern
  available); the browser's own toolbar focus stops (outside the page
  Document). Iframes are not focusable in Chromium's UIA. A `div` with
  neither role nor `tabindex` nor own handler (only `cursor: pointer`)
  is not in the tree at all; the README says so. Checked on Linux with
  `tools/ax_sim/run.sh focus.html` (Chromium gives a `tabindex` div the
  AT-SPI `section` role with the `focusable` state; `conv.py` marks such
  elements actionable 2 and `mk.py` applies the same test), and against
  `google.html` and `regress.html` with `OLD=` for no change. Not yet
  seen on Windows; `log = 2` writes `focusable only: ...` for each
  element it leaves out. Classic windows keep the old condition.
- **The time is in the app, not in our code; measure before tuning.**
  Asked to make the hints faster "even with assembly", a split of one scan
  showed window enumeration at 0.2 ms, the filters and labels under 1 ms,
  and the rest in the one `FindAllBuildCache` per window: Chrome on a
  Google page 27 to 60 ms, File Explorer on `C:\Windows` about 200 ms,
  Character Map 140 ms. No other query shape was faster (raw view, the
  condition reordered, fewer cached properties, or fetching everything
  and filtering here). A global "nothing changed on screen" test that
  could have shown an earlier scan at once does not exist: DWM composes
  every frame while anything animates, and a 1080p `BitBlt` takes 17 to
  48 ms.
- **Search a classic window's parts at the same time; never a browser's.**
  File Explorer's ~200 ms were its title bar 87 to 99 ms (of that, the
  system menu on the window icon 64 to 70 ms for its one MenuItem, through
  UI Automation's non-client proxy), the file list 27 ms, the folder tree
  23 ms and the command bar 12 to 25 ms, asked one after another. With
  `scan_split` (default 1) the root's children are fetched (Full element
  mode, `kids_cache`), Pane, Group and Custom containers down to depth 3
  are split again, a TitleBar gives its children but its MenuBar, and every
  piece is one `TreeScope_Subtree` FindAll, each a work item on the helper
  pool. The window's last item puts the pieces back in tree order
  (`scan_tree_flatten`; the filters need FindAll's order) and filters once.
  A split container is kept by the same rule the condition applies
  (`cached_matches_condition`, one table `g_scan_types`/`g_scan_patterns`
  for both). Explorer 200 to about 105 ms, Character Map 135 to about
  60 ms, the same targets but the system menu. Chromium windows and
  Firefox are not split: Chromium answers every accessibility call on its
  UI thread one at a time, and splitting was equal or slower. Three faults
  of the first draft are worth knowing for any work queue here: an
  auto-reset event woke one helper for several queued items, so the rest
  waited out a 20 ms poll (one count per item now, `work_sem`); a job
  handed to the helpers before its first items were queued let them find
  nothing outstanding and leave for good, so the scan never ended (queue
  first, then publish `g_job`); and a part UI Automation could not answer
  must leave the rest of the window labelled (`partial`), not blank it.
- **The grid key is read before the label letters, even during the scan.**
  `is_grid_key` is tested in `hint_on_key` ahead of the key queue, so `;`
  opens the grid at once in an app whose scan is finding nothing (the keys
  typed before it are dropped with the scan). A label character set as
  `key_grid` could never be typed, so `config.c` `check_grid_key` warns
  after the whole file is read (the alphabet may come later in the file).
  The hotkey again still reloads what the hotkey opened (`g_start_mode`),
  not the view the user switched to.
- **A full label code cannot take late elements.** Vimium-style labelling
  uses the whole code space, and `keep_labels` may not lengthen a shown
  label, so before `515eb02` an element that appeared during the open got
  one of the few codes left over (0 to 21 with the default alphabet) or
  none. `build_labels` now plans for a quarter more elements, at least an
  alphabet's worth.
- **The alphabet's order is part of the design.** `build_labels` expands
  the alphabet's head first: with `keep_labels` its first letter is always
  a prefix (its codes wait for late elements), the next ones become
  prefixes as the page grows, and the tail letters stay one-letter labels.
  So the default (phase 12) puts the home row first and the bottom row
  last; keep that when adding or removing letters, and keep `g`, `i` and
  `y` out (they read as `q`, `j` and `v` in bold Segoe UI at label size,
  the old program's lesson).
- **Two labels at one corner hide each other.** Labels were drawn at
  their element's top-left in target order, so where a card and the link
  at its corner were both targets (Google: every result block exposes
  Invoke through its `jsaction`, and the title link starts at its corner;
  `tools/hint_check` on the user's query showed the link's label "covered
  by Group"), the later label painted over the earlier one and the user
  saw a single label that clicked the block, "no navigator on the
  title". Now `place_labels` (`hint.c`) finds every label's box once,
  smallest element first, and `labelbox_apart` (`labelbox.h`) moves a
  box that would cover more than a quarter of a placed one (or be
  covered that much) right of it, or below it at the monitor's edge. A
  box is found when the label is first painted and then stays, so with
  `keep_labels` nothing the user reads moves: a merge's new labels go
  around the shown ones. The box is found again only when its element
  moved (`keep_labels = 0`), its text grew (`make_room`) or the fonts
  changed (`g_labels_replace`). `tools/hint_check.c` `layout_labels`
  runs the same code, so its "hidden" count means what the overlay
  draws; its DOM list also counts a `<label>` whose control is hidden.
- **A loading page has nothing to label: ask whether it is busy, then
  listen.** A Chromium document says `STATE_SYSTEM_BUSY` and holds no
  children from the navigation until its first content is in the tree
  (measured 2026-11-08, phase 14), and nothing a scan does makes it come
  sooner. Do not wait for the load event: images and ads hold it back long
  after the links are there. Read the busy flag before the foreground
  window's search, never after it: read after, a page whose content came
  in during the search counts as loaded while its elements are the toolbar
  alone, and no relabel follows (the first draft did that). The content
  reports (`EVENT_OBJECT_SHOW` / `EVENT_OBJECT_REORDER` with `OBJID_CLIENT`
  on the page window) fire for every element of busy pages too: hook them
  only while a page is watched, and only in the page window's process. A
  Chrome window that a background process starts does not come to the
  front (the foreground lock), and a covered one hides its page and
  reports nothing unless started with
  `--disable-features=CalculateNativeWinOcclusion`; both spoiled probe runs
  before `vim_post front` and the flag.
- **A page that is in reports what it adds within a frame: listen while
  the hints are open, and start the refresh on the report.** Phase 28
  measured it (`tools/late_probe.c`): new, shown or opened content is in
  the browser's tree and reported (`EVENT_OBJECT_SHOW` / `REORDER`, a
  layout move as `EVENT_OBJECT_LOCATIONCHANGE`, `OBJID_CLIENT` on the page
  window) within about 16 ms; the 500 ms throttle holds back only moves
  during an animation, and a transform reports nothing. Waiting for the
  timed refresh threw that away. Keep three things: hook only the page
  window's process and only while the hints are open (`page_watch`,
  `load_unhook` on close); never restart a refresh before the active
  window has answered it (`g_refresh_out`, `refresh_answered`), or a page
  that keeps changing starves the labels; and do not add a timer tick
  between the report and the search (`WM_HINT_CONTENT`), each costs 10 to
  16 ms. Our own searches make Chrome report nothing, so the watch does
  not feed itself; check that again if a new kind of query is added to a
  refresh.
- **The room left for late labels must stay prefixes.** With
  `keep_labels`, `build_labels` expands the first letters of the alphabet
  (more on a large page) so their codes can go to elements that come
  later; `g_planned` lists them and `alloc_pass` must expand them, never
  hand one out whole (`planned_prefix`). Before phase 28 it did: three
  late elements took `s`, `d` and `f` as labels and the 69 codes under
  them, and everything after had none until the hotkey relabelled. The
  room is still finite: it is used up by whatever merges first, other
  windows included (`EARLY_ROOM_PER_WINDOW` per window still out when the
  labels showed).
- **Ask a watched page for its positions through its own window.** A
  transform's end reaches UI Automation only when Chromium serializes, and
  a hit test makes it serialize at once (phase 29). While the hints are
  open, `flush_at`'s `ElementFromPoint` would reach the overlay, so
  `page_flush` calls `accHitTest` on the page window's own MSAA object.
  Keep it in the flush thread's own slot (`g_fl_page`), never in
  `g_fl_pending`: the settle wait counts its flushes by `g_settle_seq`. It
  posts nothing; the browser's `EVENT_OBJECT_LOCATIONCHANGE` is the answer,
  through the watch. A page at rest reports nothing for it (45 hit tests,
  no event); a page that did would start refreshes back to back, so check
  `log = 2` for "page reported new content" lines followed by nothing new.
- **An element from the scan cache cannot walk the tree.** The scan's
  cache request uses `AutomationElementMode_None` (the elements carry
  only their cached properties, no reference to the app), and the tree
  walker's `GetNextSiblingElementBuildCache` and friends find nothing
  from such an element: `label_stand_in` labelled none of the mock
  page's hidden checkboxes until the same scan ran with
  `AutomationElementMode_Full` (`tools/hint_check.mjs`, 2026-11-03).
  Full references are not free: Wikipedia's Vim page (116 targets)
  scanned in 141 ms with the plain cache and 140 to 235 ms (mostly
  about 172) with full ones, six runs each. So `full_cache` is used
  only where it pays: a window whose last scan listed a hidden checkbox
  (`full_memory`, per window like the slow memory), the first scan that
  lists one (fetched again at once, `find_all_window`), and `log = 2`.
  Anything new that needs to walk, search or ask current properties from
  a scanned element must come from `full_cache`, `detail_cache` or
  `kids_cache` (full for the split scan), never from `cache`.
- **A page can hide a control behind its label.** Chromium exposes a
  `<label>` that holds more than text as a Group that is not a control
  element, with no name and no `LabeledBy` from the input (null on the
  mock page), and prunes a plain-text label whose text names the input.
  The 1 px input is the only target, so the label's box is found by
  walking from it, within 64 px, and only a Group counts: the hidden
  `.blind` text next to it is a Text of 14x101 px whose centre lies
  below the square. A visible control (`opacity: 0` over the label, 24
  px) needs nothing and gets nothing.
- **System UI lives above the desktop band, where `EnumWindows` does not
  look.** Phase 11: the Start menu and Search (band 6), the notification
  centre and notification banners (band 4) are left out of `EnumWindows`
  and of the UI Automation root's children for a process without UIAccess,
  while `GetForegroundWindow`, `WindowFromPoint`, `GetWindowRect`,
  `IsWindowVisible` and `ElementFromHandle` answer for them.
  `add_unlisted_windows` finds them through the foreground window and a
  64 px `WindowFromPoint` grid and puts them first in z-order
  (`GetWindowBand`, undocumented but exported, orders them; with Start open
  the taskbar moves up there too, and Start's window spans the screen above
  the taskbar, so everything else is "covered"). Nothing in the desktop
  band draws above them: a topmost window loses, and giving a window one
  of them as owner is refused (the owner stays null). Only a UIAccess
  process can, which is a signing and install matter, not a code one.

### Scrolling and movement

- **Measure timing; do not trust `Sleep(1)`.** `56c6e10`: with
  `timeBeginPeriod(1)` it ticked every ~6 ms (spikes to 16 ms) in this
  windowless process. Use the high-resolution waitable timer and opt out of
  Windows 11 timer throttling. Without that timer (Windows 7, 8, early 10)
  hold the 1 ms period only while something moves (`4b04fd5`).
- **Move the pointer with absolute `SendInput`.** Relative moves go through
  "Enhance pointer precision", so speed varied from 0.57x to 1.79x
  (`56c6e10`). Keep a sub-pixel position that resyncs with the real cursor.
- **Send wheel deltas per display frame** (`3615694`). A tap still delivers
  exactly one notch. `smooth_scroll = 0` is for apps that treat each wheel
  message as a notch.
- **Do not burst a long scroll.** `aad1eaa`: with Windows animations off,
  Chrome applied a 64-event burst in one frame. Glide with growing speed, and
  split large frame amounts into several 16-bit wheel deltas.
- **"Smooth" in an order is not an animation** (2026-12-25). Kim asked for "the most advanced tech for achieving the
  smooth experience" about scrolls that went nowhere and letters that typed. The team read an animation into it and put
  a coast and an ease-out into the scroll stream (`56da042`); Kim had them taken out the same evening ("i don't want
  smooth animations"): a page that still moves after the key is up reads as lag. Rule: a scroll key starts its stream at
  the press and stops it at the release (a tap sends its notch at its running speed), with no easing, coast or inertia.
  Motion nobody asked for by name is not added to an input path; "smooth" there means nothing missed and nothing late.
  Check after any change to the stream: `mingw32-make scrollstop-test` (it runs the movement thread with `SendInput`
  kept and measures when the wheel starts and stops; by hand on an idle PC, since it measures time).
- **Jump to an end through UI Automation, not the wheel.** The glide to the
  top (2 M wheel units over half a second) came out in Chrome as a few
  screens up, then nothing, mostly on a first try, while the bottom through
  `SetScrollPercent` (`be52799`) never did. A wheel jump is at the mercy of
  the app's wheel handling (Chrome's latched sequence and animation
  retargeting, a page's own wheel handler); a ScrollPattern percent lands
  exactly and at once. Both ends go through `uia_scroll_end` first; the
  glide is only the fallback where UI Automation finds nothing to scroll.
- **Redirecting the wheel can scroll the wrong panel.** `729e682`: a cached
  list up to 10 s old sent the wheel to the nearest area. `e987c6a`: Teams
  does not report its conversation as scrollable, so a redirect only goes to
  an area in line with the pointer or at most 64 px beside it. If in doubt,
  leave the wheel at the pointer.
- **Never wait in the movement thread.** Until phase 9, every Alt or bare
  scroll press waited there for the scroll-target list (up to 500 ms from a
  cold cache, 150 ms from a stale one): the scroll started late, and the
  pointer, driven by the same thread, stopped with it. Anything the thread
  needs from UI Automation is asked without waiting and polled each tick
  (`uia_scroll_aim`), and the stream starts under the pointer meanwhile.
  What a tap sent to the pointer while asking is sent again to the target
  once known (`scrOwed`): a redirect means the pointer's spot does not
  scroll that way, so nothing was lost there. `uia_scroll_end` (`Shift+g`)
  still waits up to 300 ms: one shot, rare.
- **A window shown again shows what it last painted.** The overlay hid
  with the labels still in its surface, and the next open painted only
  once its adopted labels were built and drawn (several ms), so one frame
  of the old labels showed first: "the navigator appears twice, the first
  one flickering" (phase 9). `paint_blank` fills the window with the key
  colour before it hides (`hint_close`) and before it moves to another
  screen (`cycle_monitor`). Anything that shows or moves that window
  must leave it blank first, or paint it before the next frame.
- **Do the scan before the key, not after it.** UI Automation needs 100 to
  400 ms for a window, and after a scroll a Chromium page another 330 ms
  to report where things are; nothing makes that faster once the hotkey
  is down. `scan_ahead` (phase 9) runs the scan when the screen changes,
  so the hotkey adopts it. What must hold: a scan ahead is dropped by
  every sign of change this program can see (its own actions, browser
  scroll reports, foreground and focus changes, keys that reached the
  app), it is never older than `AHEAD_MAX_AGE_MS` when adopted, and an
  adopted one older than `AHEAD_REFRESH_MS` is refreshed at once. Signs
  it cannot see: physical mouse clicks and wheel scrolls outside
  Chromium, and a page changing by itself; `keep_labels` holds a label
  where it was drawn, so those cost at most 3 s of staleness.
- **The cursor shape trails the pointer.** An app sets the hand only once
  it has handled the move (Chromium on its next frame), so the shape seen
  in a tick describes where the pointer was, not where it is. Anything
  that reacts to the shape (the magnet, phase 16) must expect to be past
  the element by then and keep the recent path to go back along.
- **Anything that follows the pointer moves with it, not on a timer.** The
  `MOUSE` pill on a 15 ms timer trailed a pointer that moves every
  millisecond and stepped after it. `indicator_moved` posts an update from
  each pointer move (one in flight at a time); the timer stays for the
  physical mouse. The pointer path itself was measured on the user's
  machine before this (a scratch program making the same absolute
  `SendInput` moves on the 1 ms timer): every move landed exactly and was
  visible at the next tick, with ticks of 1.66 ms. Measure before tuning
  speeds.

- **A key that people press with Shift must match with Shift.** `=` is
  the `+` key, and Alt + `+` is how many people ask to zoom in; a zoom key
  that took Alt alone looked broken in one direction only (phase 19).
- **A touchpad gesture is injected as touch, from its own thread.**
  Windows injects touch contacts but not touchpad ones, and apps take a
  two-finger touch pinch for their touchpad pinch (phase 19). Contacts in
  contact must be updated every frame, so the pinch runs on `zoom.c`'s
  thread, never on the hook. Touch may move the system pointer to the
  first contact: put it back after the contacts lift (`pointer_back`), and keep
  the mouse hook from taking touch's mouse messages (`MI_WP_SIGNATURE`)
  for the real mouse. Mind the browser's slop: a contact that moves less
  than it does nothing, so a tap must still move past it.

### Settings, files, Windows integration

- **A settings reload must not close what the user is using.** A change made on the web page arrives on the PC seconds
  later through the sync and a reload, and `secretary_config_changed` dismissed the open bubble each time (2026-12-06: a
  bubble opened right after a layout edit closed itself). The reload now redraws an open bubble in place
  (`refresh_bubble`: rows and buttons rebuilt, typed text and focus kept) and closes it only when her place changes (size
  or art); a window that shows reloadable data rebuilds it from the settings rather than closing or going stale.

- **Check that cross-PC sharing actually reaches the other PC.** The Drive
  mirror (2026-11-27) assumed Drive for desktop, which no PC had, so no
  shortcut ever left its PC. Settings shared between Kim's PCs go through z
  (`zsync.c`). Test them by reading the z document, not only the code path.
- **Verify the released executable from a fresh settings file.** Tailmon's
  pose sheets previously lived only beside the Galaxy Book's local settings.
  Keep distributable artwork in the build and check it with the published
  executable. Test private shortcuts separately from public defaults.

- **Keep hover input responsive over Tailmon.** Reserve the system hand for
  genuine link pauses and the speech bubble. A scroll press should resolve
  the underlying window once while UI Automation gathers the cache.
- **Check Tailmon in motion across clips.** Replaying clips alone missed
  visible cuts from idle to walking, sleep to stretch, and grab to landing.
  Check both walking directions, interruptions, and click hints through the
  handoffs. Follow the visible pose when an animation is interrupted.

- **Count repeated poses when measuring animation lag.** Identical adjacent
  samples inflate mean silhouette overlap. Count repeated poses and large
  jumps alongside overlap, and sample the actual clock on both sides of a
  join. A shared seated pose should occupy one tick when two actions connect.

- **Check each frame for distortion and rendering cost.** Tailmon's runtime
  pixel warp smoothed changes in silhouette but bent features and ran on the UI
  loop. Package reviewed intermediate drawings and replay them at the animation
  clock. Keep the published executable below the installed updater's limit (32 MiB
  before 2026-11-30, 64 MiB since; the release check follows the oldest PC).

- **Match body scale across poses.** Compare the grounded body and floor in
  standing, crouching and sleeping cels. Scaling every clip to the longest
  silhouette edge made the curled cat grow as soon as it reached the sleep loop.

- **Judge a blend by colour, not only the outline.** Two Tailmon drawings
  with the same silhouette can be different poses (a turned head, paws
  moved); a silhouette-overlap test let the 60 Hz compositor dissolve them
  into visible double images. Compare opaque pixels' colour too, and look at
  a rendered frame strip before trusting a metric.

- **Rename a clip in `secretary.c` and the bake script with it.**
  `transition_edges` finds clips by name, so a renamed clip silently loses its
  loop edge and frame count on the next bake. Before shipping a rebake, diff
  the old and new packs' edge tables. Only the intended edges may differ, and
  reused frames must stay byte-identical.

- **A curated gait loop must keep every limb's step.** Check each leg's
  track (front and hind) across every cel and seam, not only the leg reported.
  The 13..5 walk fixed the hind legs but dropped the near front paw's swing,
  so the front paws swapped at the seam. Render the loop from motion.bin,
  with its prepared frames, before shipping a re-ordered cycle.

- **Use the same progress for travel and its gait.** Advancing the position by
  distance and replaying each stride transition on an independent timer makes
  the paws lag or jump as speed changes. Keep the written timing of slow
  actions in the sampled path so a curl or a breath uses the whole beat.
  When a gait skips cels, keep the original interval proportional to the
  number of cels covered so the two halves of the stride run at the same pace.
  End a stretch on the neutral drawing its next idle clip starts from.

- **Every window Vim itself opens must stay reachable without the real
  mouse.** Click hints never scan our own process, so a new Vim window with
  controls registers as a `SECRETARY_DIALOG_*` (or the same pattern) to get
  native hint targets, must not sit under the topmost pet while active, and
  must count as a reason to keep the pointer shown.

- **Judge animation where the viewer sees it.** Per-clip checks passed while the screen stuttered and popped: check
  the refreshes the core actually shows (a traced replay), every clip change included, and put drawing times on
  the display's refresh grid.

- **Size the character by its head, never by its outline, and never ask the image tool for it.** An outline
  is only comparable between drawings of the same pose. Across poses, measure a rigid feature (the eye height,
  `tools/aimon_head_scale.py`), chain closed-eye poses through the clips that join them, and let the pipeline
  rescale. The image tool's own scale is only a starting point (ruler sheet, `--scale ruler`).
  A closed-eye hub with no clip yet to chain through takes the factor of an open-eyed hub drawn in the same image
  (one generation, one scale: `aimon_fit_reference.py --k`); `--like` compares the same pose only (2026-12-14:
  Nyamong's lie fitted to the sit's lower body came out at 0.69x, its head 0.7 of the sit's). The image tool does not
  always keep cell 1 either: Gemini drew Nyamo Egg's hatch cells 2-12 1.34x larger than its cell 1. Measure cell 1
  against the others before cutting; when they differ, cut from cell 2 (`"scale": "first"`, `"order": "2,3,..."`).
- **A part that leaves the drawing leaves over several cells, never in one.** Nyamo Egg's first hatch sheet lifted the
  shell top high and had it gone in the next cell: the clip popped (4.33x its median step, limit 3.5), and RIFE
  in-betweens did not help. A sheet prompt has the part slide behind the body or fall aside inside the cell, a little
  more each cell (the redraw passed at 2.14).

- **Keep Tailmon at its idle size when grabbed.** The longest edge makes
  dangling poses shrink because they are taller and narrower. Scale the
  whole grab clip using its opaque area and let those frames extend below
  the normal square layout.

- **Chrome elides https:// and www.** in the address bar and in the name of
  a tab whose page has no title, and adds states to tab names
  (" - Memory usage - 18.2 MB", " - Audio playing"). Compare addresses without
  scheme and www., titles up to a " - ". The window caption starts with the
  active tab's clean title.

- **Never type into another program to find something it can tell you.**
  The `@tabs` lookup worked but showed the typing and depended on the
  suggestion list; UI Automation already exposes the tab names, the active
  address and a Select action.

- **Raw keyboard input silences the process's own low-level keyboard hook
  while one of its windows is in front** (only the first key reaches it;
  2026-11-26). Keep the registration off while our window is in front
  (`raw_keyboard_follow`), and test hook delivery with our own window in
  front after any raw input change.

- **Fix the state of a window that keeps re-raising itself; do not race it.**
  Answering each raise a frame later still shows as a blink. A maximized
  browser has no reason to be topmost, so it is made an ordinary window once.

- **Never insert a topmost window after a window of another z-order band.**
  2026-12-01. `SetWindowPos(w, after)` with `after` in band 2 or 16 (IME,
  TabTip, Explorer's staging windows) strips `WS_EX_TOPMOST` from `w`, even
  when the call fails. Pick `after` within the window's own band
  (`uia_window_band`), and check the style afterwards rather than trusting it.

- **A topmost window can sink with its flag on.** 2026-12-08. The pet sat 63rd in the z-order under Chrome and a
  terminal with `WS_EX_TOPMOST` set; every check that read the flag saw nothing wrong. Check the z-order itself (a shown
  ordinary window of the same band above it: `uia_window_sunk`) and lift it with `HWND_TOPMOST`.

- **EVENT_OBJECT_LOCATIONCHANGE is a firehose.** Hooked out of context it
  posts every pointer and caret move in the system to the hooking thread.
  Do not hook it on the UI thread for a z-order check.

- **A process that vanished did not necessarily crash: ask Windows first.**
  Phase 27. A fault in a MinGW program always leaves an Application Error
  event (checked with five test crashes); none for `vim.exe` means it quit
  or was ended from outside, and reading 29000 lines for a memory bug is
  the wrong start. Look at who started it: a process started from a
  terminal, an editor or the Claude desktop app can sit in a job that
  Windows ends with that program. So vim mouse leaves a starter's job
  itself (`leave_starters_job`; never remove it because "Explorer starts
  it anyway": every development restart does not), and every end without
  a quit leaves a trace the next start reads (`run_record_start`,
  `crash_filter`). New ways to quit must end in `WM_DESTROY` or delete the
  record, or the next start reports an end from outside.
- **"Ended from outside" with no guard text: read Microsoft Defender's log before the code** (2026-12-25). `vim.log`
  said "the last run (since 19:25) was ended from outside" after a build with new key and scroll code, and the quit
  path looked like the suspect. It was Defender: `Get-WinEvent -FilterHashtable @{LogName='Microsoft-Windows-Windows
  Defender/Operational'; Id=1116,1117}` showed `Behavior:Win32/Execution.A!ml` (Severe) on `Aimon.exe` 2 min 15 s
  after it started, and 2 minutes later the quarantine of the exe, both processes (Aimon and its guard, so nothing
  started her again and the record has no `guard=`) and the tasks `Aimon` and `Aimon alarms`. It is a cloud verdict on
  what an unsigned program with no reputation does, here `schtasks.exe /Create` for tasks that start itself
  (`aimon_alarm_sched.c`); other unsigned programs that register a task meet the same name
  (https://github.com/wslkit/wslkit/blob/main/docs/install.md, measured 2026-10-05, the same command not flagged
  there on 2026-09-14; https://github.com/FlyCockpit/ws-model-proxy/issues/254, 2026-10-29; Microsoft's naming:
  https://learn.microsoft.com/en-us/defender-endpoint/client-behavioral-blocking, read 2026-12-25). Of about ten
  starts that evening (19:25 to 19:58) only the first was flagged, the first Aimon detection in a log that goes back
  to 2026-04-29; the next builds, with the same code and more, were not, and a file scan of the exe
  (`MpCmdRun -Scan -ScanType 3 -File Aimon.exe -DisableRemediation`) finds nothing: the verdict is on behaviour, not
  on the file. Two signs tell it from a failed quit without the event log:
  `tools/aimon_swap.py` prints no "the running Aimon.exe is now Aimon.exe.old" (nothing ran; it now says so), and a
  quit that works clears the record before the main window goes (watched six times: record gone, window gone, exit
  code 0 nine milliseconds later). Defender's own detail (`MPLog`) needs administrator rights. Section 7 has what
  would stop it.
- **The strict build runs only when someone asks for it** (2026-12-25). `build.yml` builds with `-Werror` on 32 and
  64 bit on every branch but `master`, and work goes straight to `master`: the release compiles 32 bit without
  `-Werror`, and the PC's GCC 6.3 has none of the newer warnings. So lines that fail it pile up unseen: a `%s` into a
  fixed buffer (format truncation; `aimon_notes.c` 2026-12-08, `aimon_alarm.c` 2026-12-24) and `%I64d` (mingw-w64
  reads it as `%d` with a width; `aimon_tone.c`, `aimon_clock.c`). After new C code, run it:
  `git push origin HEAD:refs/heads/ci-check`, the me repo's `tools/ci_wait.py`, read "Build check", then
  `git push origin --delete ci-check` (2.2 minutes; the errors are in the run's annotations, readable without a
  sign-in). A 64-bit number is written by hand (`put_ll`) or cast to a `long` it is known to fit, never `%I64d` or
  `%lld`; a copy into a fixed buffer names its bound (`%.64s`, `lstrcpynA`). Running it on every push to `master`
  would cost two jobs of about 2 minutes a push, about 1,000 minutes a month at the 241 building pushes in 28 days
  counted on 2026-12-06, which the private repository's allowance cannot carry ("The repository goes private"): not
  done.
- **The exe folder may be read-only.** `e04d6a0`: `vim.ini` and `vim.log`
  move to `%APPDATA%\vim mouse`. `main.c` calls `config_path()` once before
  any worker thread can ask for it.
- **Users edit `vim.ini` in any editor.** `4955523`: decode a UTF-16 BOM and
  fall back to the ANSI code page (with a warning) for invalid UTF-8.
  Otherwise non-ASCII text becomes U+FFFD, and the shortcut editor saves the
  damage back.
- **Rewrite only what you own.** `shortcuts_save` rewrites only the
  `[shortcuts]` section (`09b7fdb`) and keeps comments right before the next
  section header (`4955523`). Our own writes reload quietly
  (`app_config_written`).
- **A list in a window must be rebuilt when its data reloads.** `f0da5fd`:
  after a reload, editor rows mapped to other shortcuts and Delete removed the
  wrong one.
- **Never destroy the user's clipboard.** `5b3d7e4` pastes through the
  clipboard, restores it afterwards and keeps the text out of clipboard
  history. `f0da5fd`: when the clipboard is too large to save or memory runs
  out, type instead of paste.
- **Run registry values come in many shapes.** `6cf94df`: repair only a value
  whose exe no longer exists, since another existing exe may be a second
  copy that owns the value. `2eebd25`: an unquoted value with spaces is one
  path when that file exists. Compare paths case-insensitively.
- **A running exe can be renamed but not overwritten or deleted.** The
  self-update (`update.c`) downloads to `<exe>.new`, renames the running exe
  to `<exe>.old`, moves the download into its name (so the Run value and
  `vim.ini` stay valid) and starts it with `--updated`. If a step fails, the
  renames are undone, so the next start always finds a working exe. The new
  process starts while the old one still owns the instance mutex: with
  `--updated` it waits for the mutex (`WAIT_ABANDONED` counts, since the old
  one exits holding it) instead of saying "already running", and only then
  deletes `<exe>.old`, retrying for 2 s while the old image is unmapped.
  Never do the download on the UI thread, and validate the file (`MZ`, `PE`,
  Content-Length) before it can replace a working exe.
- **A scheduled shutdown must never surprise.** `shutdown.c` keeps times on
  the wall clock in UTC (FILETIME units), never in ticks: a timer does not
  run while the computer sleeps, and a shutdown it slept through by more
  than 5 minutes (`MISSED_MS`) is skipped with a balloon, not carried out the
  moment someone wakes the computer. A late wake inside that, or a sleep
  with the countdown on screen (a check more than `GAP_MS` after its tick),
  shows the countdown in full again; the clock set back closes it until it
  is due. `WM_TIMECHANGE` comes on waking too (Windows resyncs the clock),
  before the timer's tick: it must keep `g_prev_now` so the jump still
  reads as a sleep, and leave a `shutdown_at` already due to `sd_check`.
  The countdown takes the focus so `Esc` can cancel it, so whatever is
  typed into it by surprise must be harmless: no mnemonics, Cancel is the
  default button, and "Shut down now" is neither a tab stop nor in the
  others' group, so it can only be clicked, and it is disabled for the
  first second (`NOW_DELAY_MS`) so a click on its way cannot hit it.
  `shutdown_warning` stays under "10 more minutes" (0-300 s), or postponing
  would reopen the countdown at once. Shutdowns close together are one to
  the user (`consume_between`): `power_off` uses up everything due before
  its countdown could end, and Cancel what is due within a minute of the
  one cancelled. The shutdown is used up (one-off cleared, `shutdown_at`
  day marked done in `g_daily_done`, a local day number) before
  `ExitWindowsEx`, so an app that stops it is not asked again a second
  later. A one-off replaces only the next `shutdown_at` day before it, and
  gives it back when cancelled or replaced (`undo_replace`) unless that day
  is too close to count down in full. `shutdown_at` is turned into UTC for
  its own date (`TzSpecificLocalTimeToSystemTime`), so daylight saving does
  not move it, and `WM_TIMECHANGE` recomputes it for a new time zone. A
  one-off lives in memory only; quitting or updating drops it.
- **Turning the computer off needs the shutdown privilege enabled first.**
  `power_off` enables `SeShutdownPrivilege` on the process token, then
  `ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | EWX_FORCEIFHUNG)` (a full
  shutdown, like `shutdown /s`, not the Start menu's fast-startup one).
  `EWX_FORCE` only with `shutdown_force`, since it loses unsaved work.
- **The touchpad switch is a key, not a setting.** Phase 13:
  `SPI_SETTOUCHPADPARAMETERS` returns success and ignores
  `touchpadEnabled`, so `touchpad.c` presses Ctrl+Win+F24, which toggles.
  Never press it without reading the state first and again after, and never
  while a modifier is physically held (an injected Ctrl or Win up would
  release the user's own key, and a held Alt turns the shortcut into
  another one). It persists like the Settings toggle: a crash, a kill or a
  Windows shutdown with vim mouse running leaves the touchpad off until vim
  mouse pauses or quits. "Physically held" means `GetAsyncKeyState` or the
  hook's `s_down` (`input_modifier_held`): keys the hook swallows, such as
  the lock's unlock chord, never reach `GetAsyncKeyState` (phase 18). An
  elevated window in front swallows the keys
  (UIPI); the press is retried once, logged, and tried again at the next
  pause or resume. Reading "off" does not mean the device is off: after
  Modern Standby it can work while the setting reads off, so a wake
  switches it on and off again (phase 21).
- **Shut down users before providers.** `4dda943`: `input_stop` must come
  before `uia_stop`. Tearing down the scroll cache first could close the
  event the movement thread waits on and delete its critical section.

- **Windows' "busy" includes Aimon's own windows.** `SHQueryUserNotificationState` answers QUNS_BUSY while any window
  covers a monitor, the click hints' layer included, so 전체 화면에서 숨기 sent her away from her own hints (2026-12-07).
  A full-screen signal ignores windows of this process (`own_overlay` in `aimon_aware.c`).

### Quiet alarms

- A server time (ms) is the true instant: date and show it as it is, with no clock correction. Only "now" takes the offset (now + offset gives today); only a time handed to AlarmManager, `setWhen` or a Windows wake timer takes fire − offset. Bug seen: a 0:00 ring dated by a device clock 80 ms behind fell on the day before, so test 0:00 with the clock behind.
- A card that waits for a 다시 알림 must not hold other notices: other notices show at once.
- Two buttons whose labels read alike (오늘 끄기 for the whole account, 오늘만 끄기 for one ring) need different words: the whole-account button is now 오늘 모두 끄기. Check each label next to the other in the same view before adding a button.

### Alarm that cannot be slept through (2026-12-27)

Report: an alarm did not wake the user. The server kept no record of who stopped a ring, when and on which device, so the
cause could not be proven (the row now keeps `act`, `actw`, `actby`). Faults found by reading the code:

- Nothing that can end the app (the updater's install first) may run while a ring, an awake check or a near fire waits, and a
  fire marked handled at its start never rings again after a kill.
- Raise the alarm volume to a floor whenever it is below it, and again while ringing: lifting only from 0 left 1 of 7.
- A timeout that must fire while the phone sleeps needs AlarmManager or a wake lock, never a bare `Handler` post.
- A ring the system killed needs an alarm-clock watchdog (`setAndAllowWhileIdle` comes about every 9 minutes in Doze).
- An alarm that must wake someone cannot end on one tap or be switched off from bed: 잠결 끄기 방지 (docs/ANDROID.md). Never
  promise "no case": power off and force stop cannot be blocked.
- Deploy the server before the clients: an old server refuses `mission: 2` and `awake`.
  This change broke that rule itself: `master` was pushed first and the phone release was up about 20 minutes before the server.
  Get the deploy approved and done, then push.
- `api_vm_test`'s 150 ms event-loop check fails on a busy PC (Defender and other sessions' tests): 23-486 ms on the code before
  the change, 177-402 ms with it. Compare both versions and CI before blaming the code, then deploy in a quiet minute; never loosen it. Since the copy button (2026-12-28) the test runs at high priority on Windows, limits as before: 0 of 14 runs passed at normal priority, 4 of 4 at high, on the same busy PC.
- `deploy_web.sh` can stop at "the privacy page does not answer" while it answers 200: `grep -q` closes the pipe early, `curl`
  fails to write and `pipefail` reports it. The upload is done by then, but the page comparison and `server_test.py` have not run: run them.
- Open: on one PC the self-update hung three times in a row in `install_and_restart`'s first `MoveFileExW` (its UI thread, 18:13-18:25),
  and the guard gave up, so Aimon stayed off there until a new build was put in by hand. The rename belongs on a worker thread.
- 잠결 끄기 방지 on a real phone, first run (2026-12-27 20:42, Android 1.204, read from both trails): rang on the minute at 80 %, stopped
  after 23 s, no 깼어요 so it rang again 7 min after the stop, 깼어요 at the second check ended it. The PC had no internet at that
  moment, did not know the answer and rang once more at 20:56: right, a device that cannot ask rings. Still not run: a night of Doze,
  a reboot before the ring, silent mode, a killed app.

### Build and toolchain

- **Pure-header tick timestamps use `unsigned`, never `unsigned long`.** On 64-bit Linux CI (`release.yml` native GCC tests),
  `unsigned long` is 64-bit, so 32-bit `GetTickCount()` wrap arithmetic (`0xFFFFFF00` -> `0x00000284`) fails even though
  Windows 32/64-bit MinGW passes (`autoalt.h`, 2026-12-26). Match `latescroll.h` and `keyhold.h` with 32-bit `unsigned`.

- **Publish what a client reads first LAST.** A release replaced file by file shows a new stamp with the old (or no) exe for
  seconds; whoever reads the stamp (a PC, the relay) then asks for a file that is not there ("GitHub answered 404",
  2026-12-06). Upload the files, then the stamp; and a client asks again after a 404 before it reports one.

- **Two toolchains must both compile the code.** Local builds use 32-bit
  MinGW.org GCC 6.3 (`build.bat`, README); CI uses mingw-w64 on Ubuntu, 32
  and 64 bit, with `-Werror` (`394b361`). Guard every newer SDK constant
  with `#ifndef` as the top of each `.c` file does (`54c5551` was
  `WM_MOUSEHWHEEL`). UIA interfaces are hand-declared in `uia.c`.
- **No tentative definitions across files.** `60df0e5`: GCC 10+ defaults to
  `-fno-common`; `g_cfg` is defined once, in `main.c`.
- **CI images change under you.** `673be4c`: MSYS2 dropped the 32-bit make,
  so the release moved to Ubuntu cross-compiling.
- **`vim.ico` is committed.** CI uses it as is; regenerate with `make icon`
  after changing `tools/make_icon.c` (`394b361`, `8d7fcde`, `4114c5f`).
- **Android CI runs in parallel jobs** (2026-12-04, docs/ANDROID.md "CI"): keep the emulator job's
  `-Paimon.abi=x86_64` the same in its build and test steps (a different value rebuilds all three ABIs), bump the AVD
  cache key after changing the API level, image or emulator options, and keep `publish` the only job that writes a
  release, in its never-cancelled concurrency group.

- **Run `node tools/i18n_test.mjs` before pushing C that adds a string literal.** `cd8506a` looked for the menu window by
  its Korean title in `aimon_net.c`; the test refuses Hangul outside `aimon_text.c`, so Release failed and nothing shipped.
  User text goes in `aimon_text.c`; match a window by its class or process, never by a translated title.
- **A new binary the build embeds: `git check-ignore` it before the commit.** `.gitignore` drops `*.dll`, so
  `assets/webview2/WebView2Loader.dll` (in `vim.rc`) was left out of the first staging and CI's `windres` would have
  failed; it has its own `!` line now (2026-12-07).
- **A preview that calls module code without the module's start initializes what the start does.** `tools/notes_preview.c`
  crashed in `notes_save` because `g_file_cs` is set up in `notes_start`, which the preview never calls (2026-12-07).

### Server (Apps Script)

- **A device changes a shared value by an operation, not by sending what it read.** The bubble's button drag
  (2026-12-08) sends `bubbleMove(id, ref, after)`, applied to the layout as stored when it arrives; sending the whole
  layout the device had would undo a web edit made meanwhile. The device shows its own guess at once and keeps the answer.
  The phone's `putPet` still sends back its whole cached `pet`, so a value a device changes another way must go into that
  cache first (`TailmonService.cacheBubble`). Several operations in a row go one at a time, and what the device shows is
  the value the server last confirmed with its unanswered operations applied: a snapshot taken when one was made, put
  back when it fails, also undoes the ones made after it (2026-12-09, 미나미 #30).
- **Scopes come from the source text.** Apps Script infers OAuth scopes from every file, comments included; naming
  an unused service (the URL fetch service in a comment, 2026-12-01) made the API answer every visitor "access
  denied" until rolled back. `tools/deploy_server.sh` refuses such a name in `server/`.
- **Test a new version off the live address.** `clasp deploy --versionNumber N` without `--deploymentId` makes a
  throwaway deployment; run `tools/server_test.py <its URL>`, then move the live one, then `clasp undeploy` the
  throwaway. A moved deployment answers 403 for a minute or more; the deploy script waits for it.
- **Hand her only to a device that runs, and wait only for one that can be showing her** (2026-12-02): `summon`
  refuses a device that has not called within 90 s, and `handTo_` waits for the old owner only until 65 s after its
  own last claim or renew. A device that is listed is not one that runs (a second copy of Aimon on one PC).
- **Money and coins are written only by the server**, all documents of one change in one `setProperties` call, and
  every purchase carries a request id so a double click or a retry is answered, not charged twice.
- **Deploy with the admins file** (2026-12-03): `ADMIN_HASHES` comes from `~/.config/aimon/admins` on the deploying
  PC; without it the deploy writes an empty list and the owner silently loses admin. The script warns.
- **A device that leaves says so** (2026-12-02): sleep, lock, display off and phone screen off `park` her (lease given
  up at once); `wake` claims only from nobody. Never let a lease run out as the normal handoff.
- **A device draws her only on its own grant, and never without a network** (2026-12-13): every "show now, the answer confirms" shortcut (`showAhead` / `show_ahead`, a parked pet resumed at screen on, the relay `gone {parked}`, the relay `gone {to}` to the summoner) let two devices in use draw her for a round trip, and up to 10 s on a 35 s-old poll after the network dropped; a holder offline kept her up to 60 s, and an offline device lost its summon orb (it waited for an answer and hid on every failed call). The arrival waits for an answer naming the device owner, `clear`, `ownAt` > 0; the departure may be early. A device with no network draws nothing and keeps its orb with the reason. A relay word is never a grant, not even matched to the device's own summon nonce and server answer: a client that treats `gone` as `clear` leaves `handTo_`'s `from` on the old holder, so a summon back to it skips waiting for the device still showing her (연우's review, which also found the parked-resume race the first design kept). An answer proves the network only if its request left after the last network event (a reply queued before the loss must not cancel the walk-off).
- **Give parallel workers their own ids** (2026-12-04): tray ids, card kinds, relay worker slots and module record
  indexes are shared enumerations; assign each worker a range before it starts, or the merge has to renumber them.
- **Retire a device call with an empty answer** (2026-12-04): a removed feature's calls keep coming from every PC and
  phone that has not updated; keep each in `API_` answering "nothing to show" (Code.js, "removed features") rather than
  removing it, and leave the data of the feature in place unless the owner says to delete it.
- **A device call is listed in `AUTHED_`, and tested through `doPost`** (2026-12-08): `doPost` refuses a function the list
  does not name (`not_found`) before it runs. `park` (2026-12-02) was never listed, so for six days no park reached the
  server (the docs and the tests said it worked: the tests called `API_` directly), and `dismiss` came the same way;
  미나미's review found both by sending them through `doPost`. `tools/presence_test.mjs` now sends every name the PC and
  the phone call through it.
- **An answer old builds can misread is shaped for them** (2026-12-08): a new state (`away`) stored as "no owner" reads as
  free to every build from before it, and their claims, each refused at once, loop. `presenceOut_` names a pseudo-owner
  with a live lease for them; new builds read the flag first.
- **One list, one order function** (2026-12-12): the shortcut list had three orders (the web's `ord`, the bubbles' sticky slot
  numbers, extras appended), so a move in one place showed nowhere else. A list shown in several places has ONE comparator, copied
  the same into every client; never order by a second key (a slot number) that a move does not change. Numbers shown to the user
  are places, computed at draw time. Before renumbering a stored view, check who writes it without a base number, and match such a
  write by content, not by place.
- **Search for the old address before moving a server** (2026-12-04): new clients built in parallel with the move copied
  the old constant (the extension and the Mac app kept the Apps Script address, and a test pinned it). Before a cutover,
  search every client source for the old address; `tools/api_cutover.py` now does it and refuses.

- **A PC's `put` of `slots` carries the `seq` of the `get` it merged, and merges again on `stored: false` (2026-12-13, Kim: "i cannot delete a shortcut (특이점이온다) ... many inconsistencies while i'm building or updating aimon").**
  `zsync.c` put the merged list without a base number; the server (`linksFromSlotsPut_`, #147) reads such a put as blind
  and deletes nothing, so a shortcut deleted on the PC stayed on the account, the next sync saw "local equals base,
  account has it" and took it back, and a put also overwrote whatever another device wrote since the get. Every restart
  (swap or update) starts a sync, so the loss showed up there. A writer of a shared document sends the number it read
  and treats `stored: false` as "read again", never as success (the phone's `editSlots` always did; `tools/slots_sync_test.mjs`).

### Process (agents and vibe coding)

- **Swap a build into the running Aimon only when Kim asks for it.** Quitting it to install a build ends the pet and
  vim mouse Kim is using (2026-12-08: a session tried `tools/vim_post quit` unasked; the permission check refused it). A
  push reaches this PC through the self-update; a session checks its build on a hidden desktop (`CreateDesktop`,
  `SetThreadDesktop`) or under another name, never by replacing the running one.
- **Write C with backslashes through a file, never through a shell command.** Code an agent wrote inside a Bash heredoc
  or `python -c "..."` lost one of every `\\` pair: `L"Software\\vim mouse"` became `L"Software\vim mouse"` (`\v`, a vertical
  tab: the registry key was wrong) and a `%ls\\%ls` path lost its separator (2026-12-08, caught before the commit by
  listing the escapes in the added lines). Write such code with a file tool or a script file, then check
  `git diff | grep -E '^\+.*\\[^\\nrt0"]'` for an escape that should not be there.

- **Java written where there is no Android SDK is compiled first by CI: grep the class for every field a change adds.**
  An agent added the note drag's `int dragFrom` to `NoteSheet`, which already had the swipe-to-close's `float dragFrom`;
  the Android run failed on it (2026-12-07). Before pushing such Java, `grep -n '<name>'` each new member in its class.

- **Parse a page script after a scripted edit.** A Python replacement that meant the two characters `\n` inside a JS string wrote
  a real line break into `server/notes.html`; the whole script failed and the 메모 card stayed empty (2026-12-07, caught in the
  local try-out). `tools/i18n_test.mjs` now parses every script of the web pages; in an edit script, write a regex such as
  `/\n/` or build the text from `chr(10)` rather than nest escapes.

- **A page z runs as `srcdoc` gets z's URL as its base.** `<a href="#/x">` there navigates the frame to z itself; route
  in-page links through `location.hash`, and test the page the way its host loads it (Aimon Studio, 2026-12-06: the
  UI test set `location.hash` in a `src` frame and passed while every click in z failed).

- **Contract first.** Phase 1 worked because `common.h` was written before
  parallel agents built the modules (`a267a1e`). Change `common.h` first when
  a change crosses modules.
- **Parallel agent work needs review and an integration pass.** Phase 1
  ended with `0ebf562` "review fixes". In phases 5 to 7, regressions were
  found and fixed hours after the feature that caused them: `27e5efe` fixed
  `b474c89`, and `267ab08` and `729e682` fixed side effects of `e9f57b1`. After
  adding a worker, a prescan or a cache, test cold start several times and
  test cancelled paths.
- **Ignore agent worktrees** (`.claude/worktrees/`, `4dcbc6f`).
- **Work in `C:\Users\kiiwo\v` and pull it first, every time** (Kim's rule; Kim 2026-12-03: "haven't you pull repo
  first before modifying?"). On 2026-12-03 its `git pull --rebase` refused because another session had left 45
  uncommitted files there, and the session worked in a side worktree cut from a fresh `origin/master` instead. The code
  was current (fast-forward push), but `v` stayed 20 commits behind and Kim was not told. When `v` has uncommitted work
  from another session: say so at once, `git stash push -u -m "<whose work, when>"` (never drop it), pull, and work
  there; never a second checkout. That stash (`stash@{0}`, the Damkong run clips and clip edits of 2026-12-02 21:45) is
  still in `v`: made on art from before `c1b848d`, so it must not be applied as a whole; the run / run_start /
  run_stop clips in it can be redone from their committed sheets (HANDOFF.md).
- **Write the symptom and root cause in the commit body.** The best commits
  here (`56c6e10`, `348a968`, `729e682`, `27e5efe`) state what was measured,
  why it happened and what changed. Keep doing that; this file depends on it.
- **Add logging for problems you cannot reproduce.** `27e5efe` logs scan
  results and scanner start failures; `37b210c` logs bare-key reason
  changes; `443b135` adds `log = 2`, which lists every element of the
  active window at each hint open with why it got no label. Log reasons,
  never typed keys. A log written during a scan must be buffered:
  `app_log` opens `vim.log` for every line. With `log = 0` and no debugger
  attached `app_log` returns before formatting anything (phase 27), so a
  line costs nothing when nobody reads it; what must be written whatever
  `log` is goes through `main.c`'s `log_always`.
- **Check every condition of an Android API in its reference, not the
  headline.** The self-updater set `USER_ACTION_NOT_REQUIRED` and was documented
  as silent on Android 12+, but `setRequireUserAction` also requires the
  `UPDATE_PACKAGES_WITHOUT_USER_ACTION` permission; without it Android asked
  on every update and Kim tapped a notification each time (2026-12-01). Test an
  "it happens by itself" feature with a real second update on a phone.
- **Measure a local fault where it happens, and judge what the screen shows.**
  Nyamo's walk passed every check while her paw was a smear (2026-12-03): the
  in-between filter averaged softness over the whole body, where a paw is too
  small to count, and the playback check judged the core's frames while the PC
  cross-faded them. A 60 Hz capture of the real window found both. Measure the
  part that moves (`paw_blur`), and check what the host draws, not only what the
  core asks for.
- **Approve the pose every drawing copies only when it is right, and look at what a check passed on.**
  Dambi's approved stand had the head turned against the body (2026-12-04), and every hub
  and sheet copied it, so the fix was a redraw of the whole form. Check a stand's muzzle,
  chest and eyes point one way before approving it. Her old walk passed its loop-seam check
  only because the twisted head jittered between drawings; with a steady head the same legs
  failed. When a fix makes a passing check fail, measure the parts before blaming the fix.

- **Remove a page-wide name from every file the page is built from, then open the built page.**
  `GAS` went from `server/web.html` but stayed in `server/social.html`, which `tools/build_web.py` inlines; the built page
  stopped at a ReferenceError (2026-12-04, caught locally). Grep `server/*.html` (the page is web.html plus i18n, community,
  social and notes), and load `build/web/index.html` against a local API before pushing a page change.

- **Never filter the colours of her art.** The night tint (2026-12-04) scaled blue more than red and green, and every
  Aimon looked yellow on both screens after 21:00. The art's colours are ChatGPT's and Kim's pick: a mood or a time of
  day may change what she does or her opacity, never her colours. Look at a new look-changing effect at the hour it is on.

- **An agent without GitHub access reads a CI failure from the annotations.** A job's log and artifacts need a sign-in
  even in a public repository; `GET /repos/{repo}/check-runs/{job id}/annotations` does not. So a failure a step can
  explain is printed as `::error` lines (javac errors already are; the emulator tests through `tools/ci_junit_errors.py`).
- **Read why the app process died before calling a CI failure a flake.** The tint fix's Android run failed twice on the
  same test at the same second with an empty `<failure>`: logcat said Android killed the app because it "depends on
  provider com.google.android.gms/.fonts.provider.FontsProvider in dying proc com.google.android.gms.persistent" (Play
  services restarting itself after the snapshot boot). A blind rerun repeats it; the workflow now reruns only on that line.
  The third run failed differently: the emulator applied its keyboard layouts (`InputReader: ... KEYBOARD_LAYOUTS`),
  Android relaunched `MainActivity` (it did not handle `keyboard` / `navigation`), and the test's 로그인 reached the old
  activity's shut-down executor (`RejectedExecutionException`). Both were real app faults a phone could hit (a Bluetooth
  keyboard reloading the page; a tap during a relaunch crashing): fix the app, not the test.

- **A server change to what clients receive runs the clients' checks too.** Setting `A.GOOGLE_CLIENT_ID` changed
  `loginStart`'s `url` from Apps Script to the VM's `login.html`, but the PC (`aimon_net.c`), the phone (`Account.java`)
  and the Mac (`AimonNet.m`) only opened `https://script.google.com/` pages, so every device sign-in failed while the
  web page's own sign-in worked. Only server files changed, so no client CI ran; the next phone push's PairingTest
  found it. Grep the clients for the old value before changing an answer they validate, and say "not checked" until a
  client's sign-in ran.

- **Never start a fresh exe on the UI thread.** Windows checks a program it has never seen inside `CreateProcess`: 38 to
  53 s on Kim's PC (2026-12-05, never-seen copies; the same bytes again, renamed too, 0.1 s), 58-118 s on 2026-12-06
  for builds with and without the bundled pack alike (the content, not the size: a tiny program took 0.5 s). A
  restart by kill and start left her off screen that long: restart with `tools/aimon_swap.py`. Every release and every
  local build is one. The update froze her that long at each install, enough for Windows to call her hung and close
  her on a click. Start a new exe once on a worker thread first (`--probe`), and expect the first start of a new build
  in a live test to take a minute (the stall test looked broken for that reason). Our own exe counts too: after a local
  build, `GetModuleFileName` still says Aimon.exe while the running file is Aimon.exe.old, so a start of "ourselves"
  starts the new build. 아이몬 메뉴's `web_client_start` did that on the UI thread and the guard ended her as hung
  (2026-12-09; the check took 97-177 s that night). A start of an exe Windows may not have seen (ours, a download, a build
  of this repository) goes on a thread of its own; Windows' own programs and the signed browsers the bubble opens
  start at once. To test that first start live (one byte appended to a copy makes a file Windows has not seen),
  expect every touch of the fresh file to wait: an `ls -la` of the copy waited 163 s, and the start after it 117 s
  more. Run the measuring program as a background command of its own (inside a command, `( prog & )` never ran on
  2026-12-09), and judge after the start's log line ("took ... ms to start"), not after a guessed wait.
- **Under an administrator window, nothing we inject arrives.** Ctrl+Win+F24 (the touchpad) did not reach Windows with
  an elevated Task Manager in front, and `ShowWindowAsync` on it is refused (error 5). A fix for that state can only stop
  doing things (mouse mode off, the pointer shown), not try to steer it.
- **What outlives the process needs a second process to undo it.** Blank system cursors (`SetSystemCursor`) and the
  touchpad toggle stay after a kill; only the guard (or the next start) can put them back. Anything new of that kind
  gets a line in the run record and a step in `guard_run`.
- **One order on every surface.** The bubble sorted by use count while the web editor showed slot order, so the same
  list read differently on the PC and the page. A list the user arranges in one place is shown in that order everywhere.
- **WinINet gives a process 2 connections per server.** Every `InternetOpen` handle in Aimon shares them, so two long
  polls to one host (presence `wait`, relay `wait`) held up every other call to it until its timeout, and moving the
  API onto the relay's host (2026-12-04) made the PC hide her every minute. A long poll needs the cap raised
  (`net_raise_connection_cap`, 16) or a host of its own; a timeout on a fast server is a client queue first.
- **A watchdog ping must survive a lost message.** Thread messages die in modal loops; wait for any answer to change,
  never for one particular ping, and log where the watched thread is before acting on its silence.

- **`vim.log` keeps the `log_always` lines with `log = 0`**, and the Application event log keeps Aimon's crashes and
  hangs ("Application Error" 1000, "Application Hang" 1002): read both before guessing why she was gone.
- **A tool that links the modules without `main.c` needs a stub for each new `main.c` function they call.**
  `tools/bubble_preview.c` stopped linking when `touchpad.c` began calling `app_run_note_touchpad` (2026-12-05), and no
  CI job builds it, so nobody saw. Build `make bubble-preview` after a change that adds a call into `main.c` (missed
  again 2026-12-06 with `join_threads`).
- **The settings in use are `<exe name>.ini` next to the exe (`Aimon.ini`), else `%APPDATA%im mouse`.** A temporary
  `log = 2` went into the old `%APPDATA%im mouseim.ini` and changed nothing (2026-12-06). Read `config_path`'s
  rule (or which file changed last) before a temporary change, and look for the log next to that file.
- **The web page's icon font is a fixed subset (`icon_names` in the stylesheet address, alphabetical).** An icon not in
  it does not draw: nine icons of 설정 → 아이몬 never drew. A new `icon('...')` or `<span class="ms">` name goes into
  that list in the same change.
- **Android raises a foreground service's notification channel at MIN or NONE to LOW; only the user can hide it.**
  The 2026-12-03 change promised a minimized notification with no status-bar icon from a MIN channel, and Kim still
  saw it. Check a platform claim about notifications in the AOSP source before writing it down.
- **Never post `WM_CLOSE` to a window a probe did not create.** A probe closed "the foreground window if it changed" and
  quit KakaoTalk (2026-12-06; started again with `KakaoTalk.exe -bystartup`). A probe cleans up only what it made.
- **Never `sed -i` a file of this repo in Git Bash.** It writes LF over the CRLF working copy and a multi-line edit left
  a stray line in `main.c` (2026-12-06). Edit with Python (`newline=''`) or the Edit tool and check `git diff --stat`.
- **Workers are joined together at quit, against one deadline.** Joins one after another with their own timeouts add up:
  `tailmon_presence_stop` could take 31 s and the guard ended the quit as a hang. Tell every worker to stop first, then
  `join_threads`; a thread still running keeps its locks and buffers (the process ends right after).
- **C escapes never go through a Bash heredoc.** A Python fix-up sent in a quoted heredoc reached Python with `\\`
  collapsed, so `L'\0'` became a NUL byte and `"%s\n"` a raw line break in `tools/stuck_test.c` (2026-12-08; the
  compiler and a read caught it before the commit). Write the script with the Write tool, or use the Edit tool. The
  same session also used `sed -i` against the rule above; `git diff --stat` showed only the lines meant.
  Again the same day (the 메모 limit): an edit list with `'a\u0007b'` came out with a control byte; the editing script's
  one-match check refused it before anything was written. Edit lists go through the Write tool too.
- **Never `git stash` / `git stash pop` to look at a file's old state in this checkout.** Its stash list keeps an old
  entry (Damkong clip work, 2026-12-02); a push that stashes nothing followed by a pop applies that one instead
  (2026-12-08: tried for a before / after look at `server/notes.html`; the push did stash and the pop took it back, so
  nothing else moved). Use `git show HEAD:<path>` into the scratchpad.
- **PowerShell passes `$null` to a P/Invoke `string` as `""`.** A probe's `FindWindow("AimonNoteWindow", $null)` looked for
  an empty title and reported the open 메모 panel as gone (2026-12-08), so the probe stopped and left the panel it had
  opened. Declare the title `IntPtr` and pass `[IntPtr]::Zero`; read the state again before concluding "gone". Windows
  PowerShell 5 also reads a `.ps1` without a BOM as ANSI: keep probes ASCII.
- **`python` in Git Bash on Kim's PCs is the Microsoft Store alias.** It prints `Python` and does nothing, and the shell goes
  on as if it had run (2026-12-08: an edit "ran" and changed no file). Call the interpreter by its path
  (`C:/Users/kiiwo/AppData/Local/Python/pythoncore-3.14-64/python.exe -X utf8`) and check `git diff --stat` after.
  The deploy scripts defaulted to a bare `python` too (2026-12-13: `deploy_server.sh` stopped with exit 49 before
  deploying anything); they now source `tools/py.sh`, which takes the first interpreter that runs Python 3.
- **A make variable in a rule's prerequisites is defined above the rule.** make expands prerequisites as it reads the
  rule, so a later definition is empty there and the target never waits for those files: `BUBBLE_PREVIEW_OBJS` sat below
  four test rules, and `make -j` linked `alarm_test` with a stale object that crashed (2026-12-13). Check a new test rule
  with `make -n -W <its module>.c <target>`: the module's object must be rebuilt before the link.
- **Never `cd` into another session's worktree.** In Claude Code a `cd` that ends inside the working directories moves the
  session itself: twice on 2026-12-12 the lead's working directory became a teammate's worktree (again 2026-12-14). Read other worktrees with
  `git -C <dir>` and absolute paths.
- **A gate's output is read whole before "passes" is written.** A head-steady check read through `| tail` said "all ok"
  while the guard line above it failed (4.1 % against 3.5 %); the reviewer's clean-checkout run caught it before the merge.
- **A sheet that ends itself in `onStop` keeps itself while an activity it started for a result is in front.** The phone's
  알람 sheet finished whenever it stopped; the system's file picker covers it, so the result had no activity, the task was
  empty and the user landed on the home screen, and the section editor behind the pick looked unbuilt for three days
  (2026-12-15). Rule: `startActivityForResult` from such a sheet sets a flag `onStop` reads (`ClockActivity.picking`, as
  `NoteActivity` has `listening || sending`), and what the result belongs to goes into `onSaveInstanceState`. A feature
  whose docs say "not run on a phone" is opened once on a phone or the emulator before it counts as there.
- **A commit cherry-picked into the main checkout is pushed in the same step, or taken out again.** The one-height commit
  of the 알람 sheet sat on local `master` for 24 hours with its HISTORY row uncommitted (2026-12-14 07:50 to 2026-12-15),
  while 18 commits went to `origin` from worktrees; the next order found it only because its pull rebased it. A lead that
  cannot push yet (review, CI) leaves the pick in its own worktree, not on the checkout every session pulls into.
- **After a failed autostash pop, take one file's changes with `git diff stash@{0}^ stash@{0} -- <file> | git apply --3way`.**
  `git checkout stash@{0} -- <file>` brings the stash's whole file from its old base and silently reverts what the pull
  just brought (2026-12-15, docs/ANDROID.md: two upstream lines, seen in the diff stat before the commit).
- **A test that no machine has run is a guess, and it fails on the next order's push.** `tabsShareOneHeight` was written
  where no emulator exists, compiled (`tools/android_javac.sh`) and sat unpushed; CI ran it first inside another change
  and failed on a margin the author could not see (2026-12-15). Rule: a new emulator test is pushed with its change so
  CI runs it while its author is still there (a `ci/<name>` branch builds and tests without publishing), and "javac
  PASS" is reported as "compiles", never as "tests pass".
- **A change to the phone's text table runs `node tools/i18n_test.mjs` before the push.** `tools/android_javac.sh` says
  the Java compiles; the text table's rules (every row used, by a literal `Tx.t("ID")`; three languages; same format
  parts) are checked by Release's server logic tests, a workflow nobody thinks of for an Android-only change. The
  section editor's push failed Release on four rows (2026-12-15); the test takes 2 seconds on the PC. A row's id is
  never passed through a variable: the test cannot see that use.
- **A state a click resets must check whether the click changed what the state describes.** `s_menu_steer` was dropped by every left
  click on the idea that the click picks from the menu and a menu it opens is a new one; a double click's second `a` found the
  steer gone while the same window stayed open, and ended mouse mode (KakaoTalk, 2026-12-21). Rule: reset on what changed (the
  window closed, another window in front, a right or middle click), not on the click itself, and test the second event of a pair.
- **A rule on "the window in front changed" reads an owned popup's owner and asks who changed it.** The first spec of that fix
  compared `GetAncestor(fg, GA_ROOT)` with the window of the last left click: an owned popup that takes the foreground (WinForms,
  Qt menus) is its own root, so a menu the click opened looked like another window, and a switch by Alt+Tab or the real mouse
  looked like the click's doing; both would have kept a real menu from its keys. Caught in review (2026-12-21). Rule: step an
  activating popup to its owner's root, and forget the click on any front change it did not make (`menu_host`, `s_click_to`).
- **A size in dp is `Math.round(dp * density)`, never `dp * (int) density`.** The first cut of the section editor cast the
  density to an int: on a phone at 2.625 every size was 24 % small (a 48 dp button 37 dp, under the touch target), and
  nothing on a PC shows it. Caught in review (2026-12-15); `ClockUi.px` is the helper where a `ClockUi` is at hand.
- **What a tap opens is shown where it opens; `scrollIntoView` does not know a sticky header or a fixed tab bar.** The web
  alarm editor counted as "in view" with its first field under the header and 저장 under the tab bar, and the phone sheet and
  the PC window scrolled nothing (Kim 2026-12-24: "i have to drag down manually"). Rules: the page's `scroll-padding`
  (`web.html`, on `html`) is the one place that clears both bars, a new sticky or fixed bar updates it, and no card sets its
  own `scroll-margin-top`. An editor taller than the view shows its top and keeps 저장 in view; otherwise the least scroll
  that shows it whole, and none when it already is. Each client has one reveal (`alEdit`, `ClockAlarms.reveal`, `g_reveal`
  in `layout()`), and its check opens a row at the bottom edge of a long list.
- **A fix that changes how many checks a test runs is not passed until the missing ones are named.** With the alarm
  window's reveal, `clock-test` said "0 problems" on 322 checks where the old source ran 332: the list stayed scrolled, so
  two unchecked clicks in the screenshot routine found no row and every "undo" picture was taken without the deleted row
  and 되돌리기, its text unchecked (2026-12-24, found by comparing the two counts, then tracing which line ran less often).
  Rules: a click a test makes is itself a check (`CHECK(click_hit(...))`), and a state one case leaves (scroll, an open
  row) is reset before the next.
- **A media rule that raises a size stands after the base rule it overrides.** Same specificity, so the later one wins:
  `.al-tone > summary`'s 44 px for phones stood before its 36 px base rule and did nothing (caught in review, 2026-12-24).
  The check for a touch size measures the drawn box at phone width, not the stylesheet.
- **A web test runs on a page built after the last edit.** `modules_web_test`, `notes_web_test`, `cal_web_test`,
  `notes_keep_web_test` and `overflow_web_test` serve `build/web/index.html`, not `server/*.html`. A worktree rebased onto
  the alarm fixes still served the page built before the rebase, and the fixed alarm editor was reported broken (저장 at
  1023 px, the unfixed number); a pass counted on a page built before the last edit proves as little (2026-12-24). Rule:
  `python tools/build_web.py` before every run of a web test, after a rebase above all, and a reported count says it was a
  fresh build.
- **An edit is left by saving it; only 취소 and Esc discard.** The page's alarms, and notes and 달력 on the page, the phone
  and the PC (2026-12-24; the phone's and the PC's alarms send each change as it is made): another row, the same row again, a tab, a day, the search, Back, closing and leaving the page save a changed
  editor that can be saved, an editor that cannot stays open with its reason, and a redraw from the server does neither.
  A new way out of an editor calls the commit (`alSave`, `ntCommit`, `clEdCommit`, `commitEditing`, `CalView.commit`,
  `commit_edit`, `editor_commit`) and stops when it returns false.

- **Without Alt needs positive evidence.** Unknown focus still types until the spot has a vertical scroller and the user
  shows an intent there; a wrong verdict must end by itself (a redirect lasts 10 s); what typing, a click or a text field ends must also leave the memory, or it comes straight back
  (2026-12-26, `autoalt.h`). The end of a page is not a failed scroll.

- **A pause or an all-off window ends with the list it kept, not a merge of both.** Merging the rings made while paused with the
  kept list gave 32 rings for 16 (`requiet`, `Alarms.java`; `pauseTakenBackRingsAgain`). When the kept list is all past, the rings
  come from the time and the days (`regular`), not an empty list (`pauseLongerThanTheBaseListThenBackStillRings`).
- **Every key used in code needs its row.** `Tx.t("AL_OFF_BAR")` in `ClockAlarms.java` had no row once the row was dropped;
  `tools/i18n_test.mjs` reports it, so run it before a text change is pushed.
- **A quiet call counts from its press (`w`).** Taken from the server's arrival time, a 끄기 sent late from an offline phone silences
  the next ring instead of the one it was pressed for.

- **A state that takes the keyboard away is shown for as long as it lasts, and ends if it cannot be shown.** A notice that fades
  is not feedback for a lock: the card was gone in 2 s and the keyboard then looked broken. The input thread sets the lock, the UI
  thread draws it, so the lock waits for the UI thread's answer (`lock_watch`) instead of assuming the card (2026-12-29).

- **A state with a standing card gets no second card.** The key-while-locked reminder was written before the standing card
  and stayed beside it: the same words at the top and the bottom. When a card stands, later feedback goes on that card
  (2026-12-29).

## 6. Behaviour changed on purpose: do not revert

| Current behaviour | Set by | Replaced |
|---|---|---|
| The lock has one card: at the top, one line (padlock, title, unlock key cap); a key while locked pulses it and the unlock is said at the same place | 2026-12-29 (Kim: "in aimon vim keyboard lock, i can see duplicate notification on top and bottom of screen") | A second card with the same words at the bottom on a key while locked, and the unlock said at the bottom |
| While the keyboard is locked a card stays on every monitor, `notices = 0` included; a lock whose card cannot be shown for 2 s is undone, with a balloon that says why | 2026-12-29 (Kim: "always show feedback on the screen for no confusion. always.") | A notice of about 2 s at the bottom, none with `notices = 0` but a balloon |
| Starting Aimon while it runs shows only the "already running" note; the shortcut list opens from the tray menu and the help key | 2026-12-06 (Kim: "also remove vim shortcuts list when executing aimon") | A second start opened the shortcut list too |
| The bubble's buttons (and its quick settings row) follow the account's 말풍선 구성: order and shown, the same on every PC and phone; 아이몬 메뉴 and 아이몬 종료 always last and never hidden | 2026-12-05 (Kim: "let user edit aimon's bubble chat except aimon menu and quit aimon") | A fixed set in a fixed order |
| An open bubble stays open when the account's settings or a reload arrive and draws itself again (`refresh_bubble`); only a change of her size or art closes it | 2026-12-06 (Kim: "when i edit aimon bubble layout, applying is slow so when i immediately open bubble it's closed") | Every reload from elsewhere closed it |
| A bubble button's letter (`id:k` in 말풍선 구성) presses it only as the first key typed; after that letters filter | 2026-12-06 (Kim: "let me set shortcuts (a,b,c...) to buttons") | Every letter only filtered |
| 아이몬 메뉴 can have a letter (`web:k`); 아이몬 종료 never has one | 2026-12-08 (Kim: "allow me to set shortcut for aimon menu button either ... leave quit aimon as it is") | Neither fixed button had a letter |
| The bubble's rows reorder by drag (PC: a mouse press and move, or a finger's hold and move; phone: a long press and move; Alt+Up / Down on the PC); a mouse drag on a row is a carry, not a scroll, unless letters are typed | 2026-12-08 (Kim: "let me change 바로가기 menus sequence with drag on aimon bubble chat directly") | Only the web editor reordered; a mouse drag scrolled the list |
| The shortcut bubble (PC, phone) and the web page's 내 순서 show the account's shortcuts in one order (pinned, folder, `ord`, id; apps and programs among the web links), a row's number is its place (no gaps) and the PC's keys 1-9 follow it; every row moves by drag as a `linkMove` | 2026-12-12 (Kim: "Shortcut sequence not applied ... Automatic reasigning numbers too on both mobile and pc"); 2026-12-05 ("on shortcut wiki is on the first, not second") | Pinned, then slot number (sticky, with gaps), apps and programs after every web link; before that by use count |
| In mouse mode a typing key it does not use ends mouse mode and types; with a menu open every typing key goes to the menu and ends it (`Esc` closes the menu, mouse mode stays) | 2026-12-05 (Kim: "disable capslock when i type") | Unbound typing keys swallowed; `v` started a drag in a context menu |
| In mouse mode the move keys always steer; a menu or dropdown steered in (a move key there, or mouse mode turned on over it) takes every mouse-mode key until a right or middle click or the menu closes (a left click keeps it while the window stays open, and a popup over a window the click brought to the front is steered: a double click in KakaoTalk keeps mouse mode) | 2026-12-08, 2026-12-21 (Kim: "when i'm selecting options in a box ... i cannot move mouse using capslock on") | Every typing key, `h j k l` too, went to the open menu and ended mouse mode; until 2026-12-21 any click dropped the steer, so the second `a` of a double click over a window taken for a menu ended mouse mode |
| The touchpad stays on by default; `Alt+T` turns it off while vim mouse runs, and on again (`touchpad_off = 1` restores the old way) | 2026-12-08 (Kim: "set trackpad on as default for vim unlike the current") | Off the whole time vim mouse ran; `Alt+T` turned it on |
| Every switch of mouse mode, drag, pause, lock, touchpad and the Vim module shows a notice that names the key back; keys that seem to do nothing (locked, paused, Shift+CapsLock) say why (`notices = 0` restores) | 2026-12-08 (Kim: "if alt+t pressed, give feedback that they have to alt+t again ... same with capslock on, or other functions") | Only the lock had a balloon; everything else changed silently |
| A notice is at full strength on its first frame: no fade-in or rise; cards seen before are kept and only shown; the first cards are drawn soon after start | 2026-12-08 (Kim: "vim user feedback is too slow. make vim 5 times faster") | A 110 ms fade-in with an 8 px rise: 122-165 ms to full strength, more on a busy PC |
| A run that ends without quitting is started again by its guard 3 s later (at most 3 times in a row for runs under 10 minutes); only quitting keeps Aimon down | 2026-12-05 (Kim: "sometimes aimon disappears from pc") | Gone until started by hand |
| An administrator window in front turns mouse mode off and shows the pointer until another window is in front | 2026-12-05 (Kim: the stuck MOUSE pill) | Mouse mode stayed on while its keys could not reach that window |
| She is drawn in her pack's own colours at every hour, on the PC and the phone; 밤에는 졸려요 (`night`) only adds yawns and naps from midnight to 5 am | 2026-12-05 (Kim: "aimons got yellowish from the screen both on mobile and pc. fix this") | 밤에는 어둡게: from 21:00 to 06:00 red 95 %, green 87 %, blue 76 % |
| The web page waits on `poll` (answered when the account's change number moves) and reads the status then, plus every 20 s; fonts and pet pictures come from its own host; no Apps Script code path | 2026-12-04 (Kim: "maximize aimon's ... web's speed") | The whole status every 5 s; fonts from jsDelivr and Google Fonts, pictures from GitHub cropped in the page; `google.script.run` |
| No 오늘의 기록 (day log) | 2026-12-04 (Kim: "remove today's log") | A 7-day table on 내 아이몬 from the `days` document |
| `Alt+F` opens hints | `8f5d19c` | `Shift+F` |
| Click hints label neither her body nor the summon orb; Shift twice calls her (our dialogs' controls keep their labels) | 2026-12-08 (Kim: "exclude aimon from clickable element from vim navigator. i can already call this with shift shift") | Her body had a label (phase 5); the orb had one from `652a495` |
| Hotkeys are matched in the low-level hook | `fe00e2b`, `0ebf562` | `RegisterHotKey` in `vim.c` |
| No achievements, no first-run tour or hint card, no friends (visits, gifts, invites); the nickname only names ideas | 2026-12-04 (Kim: "unneeded") | Achievements with coins, a five-step tour, friends (all 2026-12-04, earlier the same day) |
| Outside mouse mode the pointer is hidden; the real mouse shows it for `hide_pointer` ms (2000; `hide_pointer = 0` restores); never while `Alt+T` has the touchpad on | phase 9, 2026-11-30 | Always visible |
| A hint click puts the pointer back where it was, except in mouse mode (`click_return = 0` restores) | phase 9 | The pointer stayed on the clicked element |
| Opening the navigator ends mouse mode (`f` in mouse mode, the hint hotkey) | 2026-12-05 (Kim: "when i turn on navigator (f), disable capslock") | Mouse mode stayed on through the hints |
| CapsLock tap toggles mouse mode, hold is momentary | phase 1, `0bb6577` | CapsLock *state* meant mouse mode |
| The CapsLock state stays off while vim mouse runs; `Shift+CapsLock` does nothing (`capslock_off = 0` restores it as the real CapsLock) | `12502dc` | `Shift+CapsLock` was the real CapsLock, and the state stayed on after an administrator window or the lock screen until turned off by hand |
| Hints label UIA elements; the grid opens only with `hint_mode = grid` | `64a5805`, `e51fecb` | Grid only (phase 0 and 1); grid as automatic fallback (`64a5805` to `1e8677d`) |
| A scan that finds nothing retries up to 3 s, then closes the hints | `8b0a194`, `e51fecb` | Opening the grid |
| A browser page still loading keeps the hints open up to 10 s ("Page loading"), its content starts a rescan at once, and labels shown while it was busy are made afresh if no label key was typed (`scan_loading = 0` restores) | phase 14 | The toolbar's labels stayed and the page's links got only the free codes, or the hints closed after 3 s |
| While the hints are open over a Chromium page, its report of new, shown or moved content starts a refresh at once, and the new labels merge 30 to 50 ms after it (`scan_watch = 0` restores the timed refresh alone) | phase 28 | Only every `scan_refresh` ms, up to about 600 ms after the change |
| While the hints are open over a Chromium page it is hit tested every 30 ms, so a part a CSS transition slides in gets its labels about 50 ms after the transition ends, or in the first labels when it slid in just before the hotkey (`scan_flush = 0` stops it) | phase 29 | At Chromium's 500 ms location throttle: about 540 to 690 ms on the mock pages |
| With `keep_labels`, an element that comes later gets a code under a prefix `build_labels` left free, never that prefix as a one-letter label | phase 28 | The first late elements took the free prefixes whole, and the rest got no label |
| Hotkey again rescans (and forgets slow-window skips) | `1e8677d`, `729e682` | Opening the grid |
| Labels refresh while open and never change meaning; shown labels stay put (`keep_labels = 0` restores the moving merge) | `8b0a194`, `33a979f` | Static labels; labels that followed their elements, vanished and grew letters (`8b0a194` to `33a979f`) |
| `Alt+h` / `Alt+l` go back / forward; `Alt+,` / `Alt+.` scroll sideways (`alt_nav = 0` restores) | `b474c89` | `Alt+h/l` scrolled sideways (`09b7fdb`) |
| `g g` / `Shift+g` scroll to the top / bottom; `Alt+g g` / `Alt+Shift+g` in text fields | `6622ce0` | `Alt+u u` / `Alt+d d` (`b54285f`) |
| The bottom jump fires on press through UI Automation; where that cannot scroll, the wheel goes after Shift is released | `be52799`, `ba62724` | Wheel at once (sideways in browsers, before `ba62724`); wheel only after Shift release (`ba62724` to `be52799`) |
| The top jump (`g g`) goes through UI Automation too; the wheel glide only where that finds nothing to scroll | phase 11 | The wheel glide alone (`aad1eaa` to phase 11), cut short in Chrome |
| Scroll-to-end glides | `aad1eaa` | 64-event burst (still used with `smooth_scroll = 0`) |
| After our own scroll or click in a Chromium window, the first scan waits for the page, at most `scan_settle` (650 ms; `scan_settle = 0` restores) | `515eb02` | Scan at once, labelling where the page had been |
| That wait asks the browser to send its changes (`uia_flush`) and ends when they are in, about 330 ms after a scroll (back / forward keep the fixed wait); scrolls the browser reports itself start it too, up to 300 ms (`scan_flush = 0` restores the fixed wait) | `77ec7f4`, `c33324e` | A fixed `scan_settle` after our own actions only; physical scrolls labelled the old page |
| The first flush goes out 30 ms after the last wheel tick and its verdict is read when it returns; with Windows' animation effects off the scan starts on that first flush and the next one only confirms it (`scan_early = 0` restores the scan after the confirmation) | `a630c0f` | The first flush at 230 ms, a 70 ms answer timer, the scan only after the confirming flush |
| With a browser active, its labels show as soon as it answered; other windows' merge in (`browser_first = 0` restores) | `77ec7f4`, `c33324e` | Every window waited for up to `scan_timeout` |
| The wait for a Chromium page starts with our scroll or click, or with the scroll the browser reported, hints open or not; an open after it scans at once with its prescan, an open during it joins it | `1514be3` | The wait started when the hotkey came, and the prescan was refused for `scan_settle` after any action |
| In browser windows, keyboard-focusable elements without a clickable type or pattern get labels unless text, scroll areas, outside the page or over a quarter of it (`scan_focusable = 0` restores) | `1514be3` | Only control types and the four patterns |
| With `keep_labels`, the first labels leave free codes (a quarter more, at least an alphabet's worth); up to three one-letter labels become two letters | `515eb02` | Exactly as many codes as elements |
| A page element under a web dialog, menu or frame is labelled and clicked on its uncovered part, or not at all under a dialog or menu that covers it | `17d27bc` | Labels under a panel clicked the panel |
| In a Chromium window, the offscreen elements inside a web dialog or menu that shows almost nothing of its own are labelled | `b7871de` | Google's account menu had no labels (Chromium calls its rows offscreen) |
| A classic window's parts are searched at the same time and the title bar's system menu gets no label (`scan_split = 0` restores) | `03cb03e` | One search per window |
| `;` switches between the element labels and the grid while the hints are open (`key_grid = none` restores) | `1b6a156` | The grid only with `hint_mode = grid` |
| A right, double or middle hint click is sent once Shift and Ctrl are up; `Alt` + label moves only; `Ctrl+Shift` + label middle-clicks | `1b6a156` | Clicks sent with the modifier still down (Ctrl+click semantics in the app) |
| Bare keys outside text fields (`bare_keys = 0` restores) | `b474c89` | Alt always needed |
| A key without Alt pressed while the focus is being asked for is kept from the app up to 250 ms after the 0.1 s wait, then acts or is typed in order; never after a time limit ran out in that window, never in a window that stayed unknown | 2026-12-25 (Kim: "sometimes when i'm on korean language, at the left top the letter i typed appears instead of doing proper functions") | Typed at once after 0.1 s: Hangul showed at the top left and the scroll came late or not at all |
| In KakaoTalk's own drawn windows (`EVA_Window*` with focus in `EVA_` / `_EVA_`, no caret) the keys work without Alt | 2026-12-25 | Unknown: the letters typed and only Alt scrolled |
| With the pointer over nothing that scrolls that way, Alt scrolling and `g g` / `Shift+g` go to the area in line or within 64 px, else the window's largest area if it covers 40 % of it, else (no area at all, pointer outside the client rectangle) the middle of the client area | 2026-12-25 (Kim: "still i have to manually press alt for scroll and move to top or bottom on aimon vim where mouse cursor cannot detect scrollable tab") | Only the area in line or within 64 px (`e987c6a`), else the wheel stayed on a dead spot; the jumps looked only under the pointer |
| A redirected scroll flashes a frame around its area (`scroll_frame = 0` turns it off) | 2026-12-25 (same order: "there's no feedback") | Nothing showed where it went |
| A scroll key's stream stops the moment the key is up and a tap sends its notch at its running speed: no coast, ease-out or inertia | 2026-12-25 (Kim: "i don't want smooth animations") | A coast of up to half a notch within 0.2 s and a tap ease-out of up to 250 ms (`56da042`, the same day, read out of "smooth experience" in the order above) |
| A `j k u d` without Alt that typed (since 2026-12-25 only past the hold's time limit, below) while the focus was still being asked for scrolls once the answer says no text field, and does not restart the ask; where the app never says (a game, a remote desktop) the letter still types and a notice names Alt + the key once per app per run | 2026-12-25 (Kim: "i should use alt when scroll even though no focus on text input ... user should get a feedback for this or auto alt apply") | The typed key asked again: `j j j` right after a click never scrolled, a held key typed for the whole hold, and nothing said why |
| Text shortcuts are pasted through the clipboard (`shortcut_method = type` restores) | `5b3d7e4` | Typed with `KEYEVENTF_UNICODE` |
| Settings next to the exe, else `%APPDATA%\vim mouse` | `e04d6a0` | Exe folder only |
| Defaults: movement 600 to 2400 px/s over 0.45 s; scroll 10 to 40 notches/s; `scan_timeout` 400 ms | `f6cb7d4` | 500 to 1500 over 0.65 s; 5 to 20 notches/s; 1000 ms |
| Two labels never sit on one spot: the smaller element keeps its corner, the other label moves right of it, or below it at the screen's edge (`labels_apart = 0` restores) | phase 10 | Every label at its element's top-left corner, so a card's label hid the label of the link at its corner (Google's result title) |
| In a browser, a checkbox or radio button hidden behind its label (a 1 px input) gets the label's box (`scan_hidden_checkbox = 0` restores) | phase 10 | The input was too small for a label and the label itself is never a target |
| `Alt+P P` pauses and resumes everything (`pause_tap_ms = 0` makes it one press; `pause_hotkey = none` restores) | phase 10 | The pause hotkey was unbound; pausing only from the tray menu |
| An element label drops its typed characters and shrinks to what is still to type | phase 10 | The whole label stayed, the typed prefix coloured `match_fg` (the grid still does that) |
| The touchpad is off while vim mouse runs, back on while paused and after quitting (`touchpad_off = 0` restores) | phase 13; the default since 2026-12-08 is on (below) | The touchpad was left alone |
| The touchpad is on while the keyboard is locked, off again after unlocking (with `touchpad_off`) | phase 18 | The touchpad stayed off under the lock, so only a mouse worked |
| `Alt+T` (`touchpad_hotkey`) turns the touchpad on while vim mouse runs and off again; phases 24 and 25 (off only while the keys steer, then in mouse mode) are gone | phase 26 | The touchpad was off all the time with no key to get it back short of pausing |
| In a web browser, `Esc` in a text field (or the address bar) moves the focus to the page once the field has had the `Esc`, one press even with its suggestion list open (`esc_unfocus = 0` restores, 2 adds Electron and WebView2 apps) | phase 15 | `Esc` only did what the field did with it; the keys without Alt needed a click on the page first |
| `esc_unfocus` defaults to 3: `Esc` in a text field of any other program (not terminals) clears the window's keyboard focus, and v treats that blank focus as outside text fields (`esc_unfocus = 1` restores browsers only) | 2026-11-28 | Native apps were never touched; their fields kept the focus after `Esc` |
| A held move key pauses the pointer `magnet` ms (200) where the cursor turns into the hand (`magnet = 0` restores) | phase 16 | The pointer passed links at full speed |
| After `magnet_skip` ms (500) of holding the move keys the magnet no longer pauses and a running pause ends; the press counts by the clock from the first move key down to the last one up, pauses included (`magnet_skip = 0` restores) | phases 20, 30 | A long hold heading far stopped on every link it crossed; counting only the time moved let a dense page stop it well past half a second |
| In a browser text field, `j k u d` held `hold_unfocus` ms (300) take their letter back, leave the field like `Esc` and scroll (`hold_unfocus = 0` restores) | phase 17 | A held letter repeated in the field; leaving needed `Esc` or a click |
| vim mouse's Alt keys in a browser text field leave it like `Esc`; the hint hotkey once the hints are done, and only if the focus is still in the field it was pressed in (`alt_unfocus = 0` restores) | phase 23 | After `Alt + f` or `Alt + j` the focus stayed in the field and the keys without Alt typed |
| A touch that begins within `touch_top` (80) pixels of a monitor's top is blocked as mouse input and the pointer put back (`touch_message`, `touch_edge_back`), and the touchscreen's raw input puts back a pointer a touch moved to the top that made no mouse input (`touch_raw_check`, Chrome's tab strip); judged at the touch's start, no lift needed | phases 22, 31 | The pointer stayed at the top of the screen after the lid was closed; the phase 22 rule (down in 16 px, up in 48) still let it through |
| `Alt+=` / `Alt+-` zoom around the pointer with a two-finger touch pinch while held, not the page zoom (`key_zoom_in = none`, `key_zoom_out = none` restore the app's own keys) | phase 19 | The keys reached the app (Excel: AutoSum) |
| The label alphabet is `asdfhjklqwertuopzxcvbnm`: home row, top row, bottom row (`alphabet = abcdefhjklmnopqrstuvwxz` restores) | phase 12 | Alphabetical minus `g`, `i`, `y`, from the old program: `b` and `c` were among the two-letter prefixes |
| The detailed walk loops forward over walk.png cels 13,14,15,0..5 (`walk_detail_cycle`), not all sixteen in order, and never reversed | 2026-11-23 | Cels 6..12 draw an inconsistent number of ground contacts (2/3/4), so cycling all sixteen flickered the hind legs; a ping-pong closed the loop but ran the gait backwards, so forward only |
| Idle Tailmon sometimes explores (a short walk that ends looking around) and scampers (a short dash); `[secretary] play = 0` restores the earlier idle set | 2026-11-23 | Kim asked for more variety; both reuse existing cels, no new art |
| Tailmon's choices follow a mood (energy, play, grooming, curiosity, the pointer, time of day), routines chain like a cat's (wake -> stretch -> wash, knead -> lie down, play -> groom) through any of the 200 drawn bridges, and she watches, stalks, faces and walks up to the pointer (`play = 0` turns the pointer play off) | 2026-11-30 | Fixed weights per routine kind; bridges only within one kind, 1 in 8 |
| A maximized topmost Chrome or Edge window of another process becomes an ordinary window (`demote_maximized`) | 2026-11-25 | Tailmon re-raised above it after every one of its raises, a blink each time |
| A web shortcut switches tabs by reading the address bar and tab names and selecting the tab; nothing is typed into the browser | 2026-11-25 | Typed `@tabs` and the URL into the address bar and picked the suggestion |
| `opacity` (default 235) is the alpha of the label and status-bar fills only; letters and borders are opaque (per-pixel alpha) | 2026-11-26 | 235 for the whole overlay, letters included; 150 on 2026-11-25 and 26 |
| Sticky Keys and their Shift-five-times shortcut are turned off at start (`sticky_keys_off = 0` leaves them alone) | 2026-11-26 | Windows' own setting, the shortcut on |
| Shift tapped twice (Alt + Shift twice in a text field) opens or closes Tailmon's bubble (`[secretary] shift_tap = 0` restores) | 2026-11-26 | Only a click on her |
| Tailmon draws one frame per display refresh (DWM timing) | 2026-11-25 | A frame every 8 ms, twice per 60 Hz refresh |
| Every display refresh presents its own image: the window eases from the image on screen into each new drawing at the motion's pace, and a walking window moves in 1/256 px steps (`[secretary] smooth = 0` restores). A species pack (already one drawing per refresh) is never eased, only placed by sub-pixels (2026-12-03) | 2026-11-30 | Each drawing held for 2 to 5 refreshes (12 to 30 drawings a second); until 2026-12-03 species packs eased too, which doubled the drawing after every hold (Nyamo's "blurred foot") |
| The bubble shows only buttons that apply; no Claude prompt helper, no single-monitor hint button | 2026-11-25 | Five fixed buttons including **Claude 질문 준비** and **Vim 힌트** |
| Tailmon moves back above another program's overlapping topmost window that is unowned or click-through (Chrome's main window, its status bubble) on its show/move/activation/uncloak event, else on the next frame (`keep_above_foreign_topmost`, `watch_topmost`); clickable owned popups (menus) stay above her | 2026-11-25 | Set `WS_EX_TOPMOST` once at creation; a later topmost window covered her, and Chrome's status bubble hid her on every navigation |
| She is raised only below windows of her own z-order band (`insert_after`), and made topmost again whenever she lost it (`restore_topmost`) | 2026-12-01 | Inserted below whatever window sat above the cover; a band-2/16 system window there made her an ordinary window for good |
| She, a shown bubble and the summon orb are lifted whenever a shown ordinary window of their band sits above them, flag or no flag (`uia_window_sunk`) | 2026-12-08 | Only a lost `WS_EX_TOPMOST` was repaired; with the flag on she stayed under Chrome for good |
| The phone's 메모 is a sheet with the notes list, chips and a time picker, open until closed (닫기, Back, a drag down; a tap beside it keeps it, 2026-12-08) | 2026-12-05 | A one-note dialog with a typed time |
| The PC's 메모 is a panel with the notes list, reminder chips and an inline time field, open until closed (Esc, ×, a second 메모) | 2026-12-05 | A two-box dialog with a typed time that closed after each note |
| The PC's 메모 panel stays open and above ordinary windows when another window is clicked; the phone's sheet stays on a tap beside it | 2026-12-08 (Kim: "don't let the ui disappears when i click outside of the note ui") | Both closed (the PC's panel as a flyout when it lost the focus) |
| A note of either list takes up to 10,000 characters; the account's notes space is the real bound | 2026-12-08 (Kim: "remove 200 char limit of note taking") | 할 일 200 and 메모장 1,000 characters; a longer 메모 could not become a 할 일 |
| 메모's text field (PC and phone) is one line when empty and grows with its text; while it has the caret it may spread to about 45 % of the panel / the room above the keyboard (5 lines, 메모장 8, while it waits), and scrolls (wheel, scrollbar) past that. The web composers grow the same way (`ntGrow`, up to 45 % of the screen) | 2026-12-09 (Kim: "if sight is too shallow too inconvenient"); the start at one line 2026-12-10 (Kim: "increasing box size when text gets longer rather than initial big box") | A field of at most 5 lines (8 in 메모장) the wheel could not scroll; then 4 lines (8) the moment the caret was in it; on the web a one-line 할 일 input and a fixed 2-row 메모장 field |
| The PC's 메모 opens with the caret in the text field | 2026-12-07 | The list showing and no caret until the first key |
| 메모 has two lists, 할 일 and 메모장, each in the order the user drags; a new note goes last | 2026-12-07 | One list sorted by time |
| A note change made offline is kept on the device and sent later; only a refusal takes it back | 2026-12-07 | Given up and taken back when the connection stayed down |
| The PC's 아이몬 메뉴 is Aimon's own WebView2 window, one at a time, hidden on close | 2026-12-07 | A Chrome / Edge `--app` window per click |
| The web 메모 card shows 8 open notes, then 더 보기; done to-dos fold under 완료 n개; a 메모장 note shows 4 lines | 2026-12-07 | Every note at full height, done ones among them |
| A web 메모 row has one 고치기 button; time, move, 맨 위로 and delete are in its panel | 2026-12-07 | 시간 정하기 and a delete button on every row |
| A sent note's field is cleared only if it still holds what was sent; a phone edit left by leaving the app comes back | 2026-12-08 (미나미's audit of Kim's "note taking ... not that convenient") | The field cleared on the answer; the edit dropped |
| The bubble's buttons (not 아이몬 메뉴 / 아이몬 종료) move by drag in the bubble on a PC and a phone, for every device | 2026-12-08 (Kim: "let users can change button position using drag, just like shortcuts except quit aimon and aimon menu") | Only the web page's 말풍선 구성 reordered them |
| A bubble button's letter is set in the bubble itself on a PC: right-click the button (or the menu key on the highlighted one), press the letter; Backspace clears it, Esc or a click leaves; same store as 말풍선 구성 (`[secretary] bubble`, the account's `bubble` through the server's `bubbleKey`, queued with the moves), a letter another button had goes to this one; 아이몬 종료 has none; until the server has `bubbleKey` (not_found) the PC saves it by `get`/`put` of the `pet` document with `baseSeq`, as the web editor's layout is stored | 2026-12-12 (Kim: "i want to set shortcut of a button in bubble chat directly, along with editing through aimon menu") | The letter was set only in 말풍선 구성's key boxes on the web page |
| 소환 해제 leaves her nobody's and `away`: no claim of any reason takes her until a 소환 | 2026-12-08 | No way to send her off a screen except 아이몬 종료 (which stopped the app) |
| The phone app shows one card instead of its menu while she cannot appear there (permission or pet off), and comes back by itself when the permission is granted | 2026-12-08 | The menu with an off switch; she and the summon icon silently absent |
| Tick, delete, 맨 위로 and a move to the other list on the web page can be undone for 6 s; a delete is sent after that | 2026-12-07 | Deleted at one click, no undo |
| On the phone she roams only above the bottom 88 dp (bottom nav, chat input, FAB; `petArea`), and holds still for the user: a touch outside her window (`FLAG_WATCH_OUTSIDE_TOUCH`) stops walking at once if roaming is off and starts no new walk for 30 s (`userTouched`, `roamNow`); she is never see-through and always touchable since 2026-12-13 (the 1.5 s tap-through fade was removed, HISTORY 336); fixed, no setting, PC unchanged | 2026-12-12 | She walked onto the bottom bars and kept walking and stealing taps while the phone was in use |
| No device draws her before the server gave her to it (its own claim or renew answered: owner, `clear`, `ownAt` > 0), and none while it has no network: a holder walks off 3 s after the loss, the summon orb stays with 네트워크 연결 필요 and a tap says why | 2026-12-13 (Kim: "When there is no network connection, aimon appears on phone ... no aimon leaving summoning icon with no network feedback") | A device in use drew a free or parked Aimon ahead of its claim's answer (up to 10 s), an offline holder kept her up to 60 s, an offline device showed no orb |
| No Google Calendar connection: the 달력 is Aimon-only (no sync switch, no 구글 연결) and there is no 일정 알림 module | 2026-12-14 (Kim: "this is a public service planned. if there's no way, just remove the function") | The 달력's Aimon / Google switch (2026-12-12) and 일정 알림 (2026-12-04); bring back only with a verified domain of our own (timeline 2026-12-14) |
| The phone's 알람 sheet is one height whichever tab shows (`min(room, max(75 % of the screen, 420 dp))`); a tab's list fills it and scrolls inside, the controls under the list stay at the sheet's bottom | 2026-12-14 (Kim: "each tab ... has different height which is inconvenient in ux design in mobile") | The sheet wrapped the shown tab, so it grew and shrank at every tab change |
| On the phone the 알람 tab's bottom button is 저장 while an alarm's row is open (it sends the typed name and closes the row; every change is already sent as it is made) and 알람 추가 otherwise; a file picker opened from the sheet does not end it | 2026-12-15 (Kim: "the bottom button should be save instead of add new alarm"; "i'm forced to go home screen") | 알람 추가 under an open alarm; the sheet ending under the file picker, which left an empty task |
| The phone's alarm sound section is chosen on the waveform: two drag handles, `−0.1` / `+0.1` buttons per handle, play / 정지 with a playhead; rules in `AlarmToneRange` | 2026-12-15 (Kim: "i want to implement selecting custom section of a song") | Two typed `m:ss.d` fields and two 1000-step sliders (0.24 s a step on a 4-minute song; nobody could set a part with a thumb) |
| An alarm added or switched on while all alarms are off stays silent too; its save notice and row say so (`AQ_OFF_BAR`, with 다시 켜기) | 2026-12-27 (quiet alarms order) | New with the all-off window |
| No 지금 끄기 button on a hard alarm's waiting 다시 알림 (`hard` 1 or 2) | 2026-12-27 (quiet alarms order; 미나미 decision) | 지금 끄기 offered on every waiting 다시 알림 |
| The undo of a one-time alarm's 지금 끄기 (`skipNext:0`) sets its time only while that time is ahead, never another day (`stale` after it) | 2026-12-27 (시영 review #60) | An undo that could set the next day |
| A skip outlives a pause, an all-off window and the 공휴일 switch; 다시 켜기 brings back only what that window held, not a ring left out by hand | 2026-12-27 (quiet alarms order) | A single `skip` field, cleared by a pause |
| Skips are a list of at most 16; a 17th is `stale`, never silently dropped | 2026-12-27 (미나미 base, 76cb019) | A single `skip` field |
| A quiet change never moves the account's time zone (a trip changes only the device's zone) | 2026-12-27 (quiet alarms order, item 30) | New with the quiet alarms |

## 7. Open threads

- **Defender can quarantine an unsigned Aimon that registers its tasks** (2026-12-25; section 5, "Ended from outside
  with no guard text"). Seen twice on DESKTOP-R80NV8P: a local build on 2026-12-25, and the run of 2026-12-29 17:44, flagged
  17:46 and quarantined 17:47 with both tasks (the same `Behavior:Win32/Execution.A!ml`), found only 5 hours later because nothing
  says she is gone. A release is as unsigned, so a PC that gets a flagged build
  loses the exe and both tasks until someone restores it in Windows Security (Protection history, Allow on device)
  and starts her again, and no update can reach it meanwhile. What would stop it, none done: a signed exe (the
  findings of 2026-12-14 on certificates, and docs/LAUNCH.md); writing the tasks only when they are missing or name
  another exe instead of at a start (fewer `schtasks.exe` runs by a new exe: a guess at what the verdict weighs, to
  be checked by counting flagged starts before and after); reporting a flagged file to Microsoft
  (https://www.microsoft.com/en-us/wdsi/filesubmission). After a release, the Defender log of a PC that installed it
  says whether that build was flagged.
- **Android CI: the emulator dies in `PairingTest`** (2026-12-05). Since the web page deployed 2026-12-04 20:09 UTC
  (말풍선 구성), `googleOnlyGateAndSignInPage` fails on most attempts: about 2 s after `MainActivity`'s WebView starts
  loading the live page the emulator process is gone (`qemu-system` count 0, host memory free, no app crash in logcat)
  and every later test is lost, so `publish` is skipped. The commit before the 메모 sheet (8f26ee6) fails the same way
  (run 47479632685), so it is the live page or the runner, not app code; a re-run sometimes passes. Next: load
  `build/web/index.html` in the emulator's WebView without the network to see which part of the page (the 말풍선 구성
  preview, a filter or animation) takes the emulator's GPU down, or keep the live page out of the instrumented test.

- **Nyamo's paws: drawings for ChatGPT** (2026-12-03, section 3 "Nyamo's walk: no blurred paws"). The walk holds
  50-67 ms where RIFE cannot follow the swinging paw (key 3 -> 4, key 7 -> 0) and keeps faint ghost lines mid-swing;
  a drawn halfway pose for each of those two gaps (ChatGPT web in Chrome, never Codex; from keys 3, 4, 7 and 0
  of `art/nyamo/clips/walk@4x.png`) lets RIFE fill both halves. Smeared paws in the approved art itself (the playback
  check's `warn blurred paw` lines): Nyamo grab_start drawing 3, skill drawing 3, stretch drawing 2, happy drawing 12;
  Dambi run_stop and attack_heavy; Damkong walk_stop.

- **LZMS on Android** (2026-11-30, closed the same day): `motion-z.bin` is
  the zlib copy of the pack for the z app (section 3, "A zlib motion pack
  for Android").

- **Bare keys type in Explorer after a file is selected** (`37b210c`). Every
  probe says the focus is not a text field, with no caret and no popup, yet
  the user sees letters typed. With `log = 1`, `bare_key_ok` writes a "bare
  keys: on/off" line to `vim.log` whenever its reason changes: the popup that
  counts as open (`popup_open` can now name it) or the focus answer with the
  focused window's class and any caret (`bare_log` in `input.c`). Next step:
  collect that log from the failing setup. Suspects worth checking are an
  invisible owned popup, a caret owned by a different window, and the
  `FOCUS_UNKNOWN` path timing out. 2026-12-25: one cause of that last
  suspect is fixed (a typed scroll key kept the answer pending; section 3,
  "a scroll key without Alt that typed still scrolls"). If letters still
  type there, the notice "Scroll here with Alt" means the answer stayed
  unknown, and `tools/focus_probe.exe` (`mingw32-make focusprobe`) lists
  what Explorer's elements report.
- **Apps that never say where the focus is still need Alt** (2026-12-25).
  Games and remote desktops; the letters type there and only the notice helps.
  KakaoTalk was one of them and is now told apart by window class; another app
  of one bare Pane would need its own class rule or a source other than UI
  Automation.
- **Held keys and KakaoTalk: not tried live** (2026-12-25). To try with a real
  keyboard: Hangul on, a click, then `j` at once (no letter at the top left, the
  page scrolls); a click into a text box then `d j k u` fast (ㅇ ㅓ ㅏ ㅕ in that
  order); KakaoTalk's chat input still types (`focus_probe watch` should show
  `RICHEDIT50W` there); typing on a focused KakaoTalk list (if KakaoTalk
  forwards letters into a box, they now act as keys). Keys in the first ~150 ms
  after a shortcut or a typed key outside a text field are still not held (the
  ask starts 400 ms later, more than `bare_hold_ms` away) and type as before. Also untried: the wheel, `g g` and
  `G` on a shown KakaoTalk (the child-window fallback), a KakaoTalk chat room (whether the message list is picked
  and the empty input box skipped; `scroll_probe hwnd <hex>` prints it), and `replay_probe` on an unlocked, idle PC.
- **Zendesk autocomplete fields** (`1c0a83b`, the browser caret check in
  `focus_classify`, section 5) was built and reasoned from Chromium's source,
  not tried on Windows. If bare keys still scroll in a Zendesk field, set
  `log = 1`: `vim.log` says "focus: no text field" there, and the next step
  is to see which element UI Automation names and whether the caret answers.
- **Late browser trees** (`515eb02`, and the flush that replaced most of
  its wait) was reasoned from Chromium's source
  (`GetLocationSerializationDelay`, `GetDeferredEventsDelay`,
  `RenderAccessibilityImpl::HitTest`, `OnLocationChanges`) and measured
  on Windows on 2026-11-03 (section 5): the flush, the throttle and the
  reports behave as read. Check with `log = 1`: scroll with `j` and press
  `f` straight away; `vim.log` should say "the page caught up" about 50
  to 150 ms after the scroll ("stopped" or "asked"; with Windows'
  animation effects off also "scanned on the first flush"), and the
  labels sit on the scrolled page. Then
  wheel with the mouse and press `f`: a short wait ("asked" or "stopped"),
  labels in place. Click the Google account avatar through a hint and press
  `f` at once: labels on the panel. A "time limit" ending after our own
  scroll means no report came back (a page that did not move, or a flush
  that did not reach it); if it happens on ordinary pages, the hit test is
  not reaching the renderer and `uia_page_point` needs another point. Since
  the wait starts with the action, most of those lines should end with
  "ahead of the hotkey", and a hotkey pressed later than about 150 ms
  after a scroll should log no "waiting" line at all; if the hints still
  feel slow there, the "N targets after M ms" line says how long the
  browser's own search took, which is the part left (a long page). Still
  open: physical mouse clicks (no settle wait); page elements behind a
  non-modal overlay are still in the tree and get labels drawn over it
  (Chromium hides the rest of the page only for `aria-modal` dialogs,
  `IsBlockedByAriaModalDialog`).
- **Keyboard-focusable elements** (`scan_focusable`, section 5) were
  reasoned from Chromium's source and checked on Linux, not on Windows.
  Two things to look at there: labels on things that do nothing (a
  `tabindex="-1"` box of middling size, a toast; `log = 2` names the
  element with `kept`, and `scan_focusable = 0` is the way out), and the
  cost of one more property per element in a browser's search ("N targets
  after M ms" before and after). The scroll-area test (Scroll pattern)
  cannot be simulated on Linux.
- **Google's account menu and Zendesk overlays without labels.** After
  `515eb02` the user reported the account menu (from a Google results page)
  still unlabelled, and not a timing problem. `443b135` (panel rows dropped
  as containers) and `17d27bc` (labels under a panel clicking it) fixed
  real faults found on mock pages, but not this one. On 2026-11-01 an
  agent linked to the user's laptop ran `uia_probe -d` with the menu open
  (the user switched to the tab; the agent cannot click in Chrome) and
  found the cause: UI Automation lists the "Account and settings" dialog
  and its Close button on screen, and the 17 rows of its scrolling list at
  the right places but offscreen (section 5). `b7871de` takes them back.
  It is confirmed by replaying that scan in `tools/ax_sim`
  (`pages/google_menu_win.txt`), not yet by seeing the labels on the menu
  on Windows: open the menu, press `f`, and expect labels on its rows
  (`log = 2` says "offscreen per Chromium, taken back"). Zendesk was not
  seen again; if its overlays still have no labels, the `log = 2` lines
  for one say whether it is the same case (rows offscreen inside a dialog
  or menu that shows a few elements of its own, or more than three).
  The menu's markup (read through Claude in Chrome): a cross-origin frame
  (`name="account"`, `role="presentation"`, 424x899) that Google loads
  ahead of time in an absolutely placed box with `aria-hidden="true"`,
  `visibility: hidden` and height 0; the avatar click sets
  `aria-hidden="false"`, visibility and the height. `google.html`
  `mode=ogs` (and `late=` for a later height) does the same, but Chromium
  on Linux keeps its clip right there, so the stale box is not reproduced
  on Linux.
- **Scheduled shutdown** (`shutdown.c`) was checked with
  `tools/shutdown_test.c` and by driving `vim.exe` under Wine, not on
  Windows. To check: "In 15 minutes" from the tray, then the countdown a
  minute before, Cancel, 10 more minutes and `Esc` there, and one real
  shutdown; an app with unsaved work (Notepad) holding it up with
  `shutdown_force = 0` and closed with 1; sleeping through a one-off
  (expect "Shutdown skipped" on waking); `shutdown_at` a few minutes ahead,
  then cancelling that day from the tray. `log = 1` writes a "shutdown:"
  line for each step.
- **Hidden checkboxes** (`label_stand_in`, phase 10) were seen working on
  a mock page (`tools/hint_check.mjs` on `tools/ax_sim/pages/label.html`,
  Naver's `.blind` pattern: the four variants that leave a 1 px input in
  the tree get their label's box), and the user confirmed the label on
  `mail.naver.com`'s "select all" square the same day (this session
  could not open the site: the browser extension refuses webmail). Not
  yet looked at there: each row's box, and whether a long list runs
  past `STAND_IN_MAX`; `log = 2` says "hidden behind its label, which
  stands in" for each box taken. If a page has more than
  `STAND_IN_MAX` (40) such boxes on screen, the rest stay unlabelled. A
  `<label>` with plain text for a 1 px input ("Remember me") stays
  unlabelled by design: Chromium prunes that label as redundant and
  nothing in the tree holds the text's place. A question this raised:
  `rescue_offscreen` (`b7871de`) asks `FindAllBuildCache` under an
  element from the plain scan cache, which carries no reference to the
  app (section 5: the tree walks from such an element find nothing). If
  Google's account menu still has no labels, that FindAll may be failing
  for the same reason; `log = 2` would then never say "offscreen per
  Chromium, taken back", and the fix is to take the dialog or menu from
  `full_cache` (or ask again under the root with `kids_cache`).
- **Labels apart** (`labelbox_apart`) was checked with `tools/hint_check`
  on a mock card (an `onclick` div holding a title link at its corner: both
  labelled, none hidden), not on Google itself: the checker's fresh
  Chrome profile got Google's bot check (`sei=` page) after a few runs.
  On the user's query the earlier run showed the cause (the link's label
  "covered by Group"), so expect two labels at a result's corner now: the
  link's at the corner, the block's to its right.
- **The UIAccess install** (phase 11: `make uiaccess`,
  `tools/uiaccess_setup.ps1`) was built and the script parsed and tried on
  its error path on 2026-11-03, but trusting the certificate needs an
  administrator prompt, so it has not run on the user's machine. To check:
  run the script, then `vim.log` (in `%APPDATA%\vim mouse` from then on)
  must start with "uiaccess: on", and `Alt+F` must show labels on the Start
  menu, the notification centre and a banner (`f` with Start open types
  into its search box). The expectation that a topmost window of a
  UIAccess process sits above those bands comes from the on-screen
  keyboard and Magnifier, which do; if the labels still hide,
  `GetWindowBand` on the overlay (`tools/uia_probe.c` could print it) says
  which band it got, 1 being the desktop band. The scan side is checked:
  with the probe, Start, Search, the notification centre and a banner are
  listed "above the desktop band" and answer with their elements.
- **Pages still loading, beyond phase 14.** Firefox is not asked whether
  its page is busy (`page_busy` is Chromium only). The wait after vim
  mouse's own click or back / forward still runs out `scan_settle`
  (650 ms) on a loading page before the scan that then notices it; a
  page that keeps `aria-busy` on its root would keep the hints waiting
  up to 10 s when nothing is found. Only tested on local mock pages in
  Chrome; not yet seen on a real slow site.
- **Late page content beyond phase 29.** A part a script moves frame by
  frame (a GSAP-style drawer) reaches the tree only at Chromium's own pace
  (470 to 500 ms after a 300 ms animation began, hit test or not), and
  one moved by a transform with no transition and nothing else changing is
  never reported (it is in the tree at once; the next timed refresh labels
  it). Either would need the page polled between refreshes. A part that
  shows mid-slide in view gets a label where it was then, kept by
  `keep_labels`; where it stops, a second label when the two overlap less
  than half. The room for late labels can run out when another window
  merges many elements first (an 800x600 Chrome over a maximized one:
  53); planning more room costs one more two-letter label per alphabet's
  worth, a choice for the user. Seen only on local mock pages in a
  temporary Chrome, not yet on the user's sites: with `log = 1`, the "new
  labels ... after the page reported them" lines say how it does there.
- **Release size check.** `release.yml` still stops at 32 MiB because builds
  before 2026-11-30 refuse larger updates. Once both of Kim's PCs run a build
  from 2026-11-30 or later (help window title or `vim.log`'s first line), raise
  it to 64 MiB (`UPDATE_MAX_BYTES`).
- **Version** is still `1.0.0` in `version.h`; no `v*` tag exists yet. Which build runs
  shows in the help window's title and `vim.log`'s first line (build time).
- **Where a slow quit sits.** Three 2026-12-06 quits sat in `presence` past 12 s; the handles now close off the UI
  thread. If one comes back, the deadline's line names the part of `presence` ("in presence: workers") and
  `join_threads` any thread that did not end.

## 8. How to change things efficiently

- **Auto Alt:** when a spot is learnt or forgotten: `autoalt.h` (+ `tools/autoalt_test.c`); what the keys do with it: the
  `aa_*` functions in `input.c` (+ `tools/autoalt_input_test.c`); how focus is classified and the probe: `uia.c`.

### Add or change a key binding

1. `common.h`: add the `UINT key_*` field to `Config`, with its default in the
   comment.
2. `config.c`: default in `config_set_defaults` (`parse_key(L"g", ...)`),
   parsing in `process_mouse` (`apply_key`), and the template line in
   `build_default_ini` (`add_key_line`).
3. `input.c`: an `ACT_*` value, the match in `binding_action` (mouse mode)
   and/or `alt_key_action` (Alt and bare keys), the press in
   `apply_action_down` and the release in `handle_up`. Clear any pending
   state in `reset_key_state`. A key that must still reach the app
   (`key_center`) is matched in `center_key_down` instead, on the
   pass-through paths of `handle_down`; its Alt form in `alt_center_down`,
   on both Alt paths (`handle_down`, `alt_resolve`). A two-tap key whose
   second tap may type while the focus is still being asked for defers to
   the answer through `tap_defer` / `tap_answer` (a `DEFER_*` value). A
   key that reaches the app and acts after its release (`Esc` for
   `esc_unfocus`) arms in `handle_down`, cancels on any other key
   (`unfocus_cancel`, both paths and `reset_key_state`) and fires from
   `handle_up`. A key that reaches the app and acts once held
   (`hold_unfocus`) takes an owner of its own (`OWN_HOLD`) for its repeats
   and release, and its action comes back from the worker as a message to
   the input thread (`hold_answer`).
4. `snippet.c` `first_key_taken`: if it is a new Alt-key letter.
5. `tray.c` `build_help_rows`: the help window.
6. `README.md`: the Keys tables, Settings, and Troubleshooting if it takes a
   letter away from apps.

A hotkey of `[general]` (a `Hotkey`: hint, quit, pause, lock) is matched in
`handle_hotkeys`, the first call for every key down on both the normal path
(`handle_down`) and the withheld-Alt path (`alt_resolve`); a hotkey that
takes two presses keeps its pending state there (`s_pause_tap`), cleared by
any other key. Its `format_hotkey` text reaches the tray menu, the help and
`snippet.c` `first_key_taken`, which already covers an `Alt` + letter hotkey.

`6622ce0` is the reference example: it touched all of these. A key of the
hint overlay (`key_grid`) lives in `[hints]` instead: `process_hints`, the
`[hints]` part of `build_default_ini`, `hint.c` `element_key` / `grid_key` /
`hint_on_key` and `build_status`, and the "Hint mode" rows of the help.

### Add a setting

`common.h` field and comment, then `config.c`: `config_set_defaults`, the
right `process_*` function with an `apply_*` helper (range-checked, with a
warning on bad values), and `build_default_ini`. Then the `README.md`
Settings section. If a running thread caches the value, react in
`input_config_changed` (input) or on `WM_APP_RELOAD_CONFIG`. Reload is live:
the watcher thread notices the file change.

### Change when the pointer is hidden

`input.c`: `ptr_update` is the one decision (mouse mode, pause, away,
idle time); `ptr_schedule` asks for it from any thread; `mouse_proc` is
what counts as the real mouse; `ptr_cursors_blank` lists the cursor ids.
Anything new that moves the pointer with `SetCursorPos` must use
`own_move`. The README's "The pointer stays out of the way" paragraph and
the "pointer is gone" troubleshooting entry describe it.

### Change hint scanning or filtering

Where a label's box is drawn: `labelbox.h` (`labelbox_natural`,
`labelbox_apart`), used by `hint.c` `place_labels` (once per label, before
the paint that first shows it; `HintLabel.placed`) and by
`tools/hint_check.c` `layout_labels`, which must stay the same code.
Change both when the box geometry changes.

`uia.c`: `scan_root_item`, `scan_split_item`, `scan_titlebar_item` and
`scan_window_finish` (how a window is split into parts on the helper pool
and put back in tree order; `scan_can_split` says which windows),
`g_scan_types` / `g_scan_patterns` and `uia_build_condition` (what is
fetched; `web_condition` adds keyboard-focusable elements for
`scan_web_window` windows, and `focusable_left_out` in `scan_filter`
judges those), `scan_filter` (everything after the elements are in;
`scan_window_uia` is the single search), `scan_layout` (scroll bars,
Documents, dialogs and menus), `rescue_offscreen` (offscreen elements
taken back into a dialog or menu), `filter_containers` and
`choose_outer_click_point` (containers and click points), `cover_overlays`
(elements under a web dialog, menu or frame), `slow_check` and
`lazy_tree_window` (skip rules), `uia_scan_monitor` (window list and
merging; `add_unlisted_windows` adds the windows above the desktop band that
`EnumWindows` leaves out, `BAND_STEP_PX`, `BAND_MAX`, `window_band`), `find_all_window` (a window's FindAll: full references through
`full_cache` for a window `full_memory` remembers, fetched once more when
`tiny_boxes_listed` first sees a hidden checkbox) and `label_stand_in`
(that checkbox's label, from `scan_filter`; `STAND_IN_MAX`,
`STAND_IN_NEAR_PX`). Verify with `make probe` (`tools/uia_probe.exe -v`) and, for web
pages, `make check` then `node tools/hint_check.mjs <url>`, which reports
misses with the drop reason (`tools/ax_sim/pages/label.html` is the mock
page for hidden checkboxes and a card holding a link at its corner).
`powershell -File tools/uia_dump.ps1 -TitlePart <part> -All` prints a
window's raw UI Automation tree (type, rect, offscreen, patterns,
`LabeledBy`) without bringing it to the front; `-Match` (or `-MatchB64`
for Korean) prints the chain around a named element. `tools/uia_probe.exe -1` scans with one
search per window, to compare with the split. `tools/uia_probe.exe -d` writes the
`log = 2` lines for the active window without a key press (`-w 5` to
bring it to the front first). Without Windows, run `tools/ax_sim/run.sh` on a mock page (add one to
`tools/ax_sim/pages` for a new layout, and keep `mk.py`'s main in step
with `scan_window_uia`; `INPUT=<file>` replays a scan written down from
Windows, offscreen flags included). For a window or panel without labels on Windows,
`log = 2` lists every element of the active window with the reason (a
focusable-only element: `focusable only: ...`; `focus.html` is the mock
page for those). Overlay timing lives in `hint.c` (`settle_poke`,
`settle_arm`, `settle_begin`, `settle_rebase`, `settle_step`,
`settle_answered`, `settle_done`, `settle_early_start`, `settle_blocks`,
`hint_flush_done`, `scan_ready`, `start_scan`, `begin_scan`,
`adopt_prescan`, `finalize_scan`, `scan_limit_ms`, `SCAN_HARD_LIMIT_MS`,
the `SETTLE_*` constants); the wait's triggers are `hint_page_acted`
(from `input.c` `page_acted_at`) and `scroll_event_proc`; the flush
itself is `uia.c` `flush_worker` and `flush_at`. `make flushprobe`
(`tools/flush_probe.exe`, with Chrome in front) posts a wheel notch to
the page, sends hit tests at chosen times and prints every scroll report
with its time: how the browser behaves on that machine. The scan ahead of the hotkey (`scan_ahead`):
`ahead_start`, `ahead_forget`, `ahead_schedule`, `fg_event_proc`,
`TIMER_AHEAD_ID`, the `AHEAD_*` constants, `g_pre_kind`; what drops it is
listed above `ahead_forget`. The hook tells it about keys that reached the
app (`input.c` `ahead_key_passed`, `HINT_PREPARE_FORGET`). A page still
loading (`scan_loading`): `uia.c` `page_busy` (asked in `uia_scan_monitor`
before the foreground search) and `msaa_state`; `hint.c` `load_note` (every
result with the foreground window in), `load_watch` and `load_event_proc`
(the hooks), `load_content_in` (`TIMER_LOAD_ID`), `relabel_all` (from the
refresh path of `hint_on_elements`), `scan_hard_limit`, `LOAD_LIMIT_MS`,
`LOAD_GATHER_MS`. `make loadprobe`, then `node tools/load_probe.mjs` shows
what the browser reports while slow pages load; `--open` adds a live test
of the overlay (it takes the keyboard for a few seconds each time). What a
page adds while the hints are open (`scan_watch`): `content_watch` and
`page_watch` (the hooks, shared with the loading watch), `load_event_proc`
(`WM_HINT_CONTENT`, `g_load_gen`), `load_content_in`, `refresh_for_content`,
`refresh_answered`, `content_answered`, `g_refresh_out`, `g_content_again`,
`refresh_now` (a refresh on the next tick that `schedule_refresh` does not
push back). The room for late labels: `build_labels` (`g_planned`) and
`alloc_pass` (`planned_prefix`). Slide-ins (`scan_flush` with
`scan_watch`): `hint.c` `page_watch` (`uia_flush_page`, `PAGE_FLUSH_MS`,
`g_load_flushing`), `uia.c` `flush_worker` (`g_fl_page`, `g_fl_every`)
and `page_flush` (`msaa_object`, `msaa_hit`). `make lateprobe`, then `node
tools/late_probe.mjs [insert,display,visibility,aria,slide,slideanim,left,details,offcanvas,jsanim]
[--flush=0,30]` times when a change reaches UI Automation and what the
browser reports, without touching any other window; `--open` opens the
running vim mouse's hints on a maximized temporary Chrome for each
change (the overlay takes the keyboard for about 3 s each), `--lead=ms`
changes the page that long before the open, and with `log = 2` the run
ends with each open's `vim.log` lines in ms from the change.

### Change scrolling or movement

`input.c` `movement_thread` (streams, glides, timer), `scroll_press` /
`scroll_release`, `scroll_end_press`, `post_wheel`, `send_wheel_jump`; after a
change to a stream's timing run `make scrollstop-test` (no coast, no ease-out:
section 6). The
jumps to an end: `uia.c` `scroll_end_at` (`uia_scroll_end`, its `top` flag),
asked by the movement thread before any wheel glide.
Targeting and its cache: `uia.c` `uia_scroll_aim` (never waits; the movement
thread polls it each tick and re-aims the streams, `aim_asking`, `scrOwed`),
`scroll_area_answer`, the `SCROLL_*_MS` constants. Which area: `scrollpick.h`
(`scrollpick_choose`, `make scrollpick-test`); the frame: `scrollmark.c`; the
jump's own pick: `uia.c` `scroll_end_pick`. When a bare key is held:
`keyhold.h`, `input.c` `hold_start` / `hold_more` / `keys_replay` / `keys_act`,
`uia.c` `uia_focus_pending` (`make keyhold-test`); how long: `[mouse]
bare_hold_ms`. Areas UI Automation does not give: `uia.c`
`scroll_collect_win32` (`make scrollprobe` shows what it finds).
Re-check the Teams cases in section 5 after any targeting change. The mode
indicator: `indicator_update`, `indicator_moved`. The magnet (phase 16):
`magHold` and its neighbours in `movement_thread`, `cursor_is_hand`,
`MagTrail`; a pause must stay something the user can always leave at once
(release, another key, `Shift`). `magnet_skip` (phases 20, 30) reads
`magPressUs`, the press's own start, not the acceleration's `holdX` /
`holdY`: keep it counting the time the user holds the keys.

### Add or change a pet bubble item

`secretary.c`: a `BUBBLE_*` kind, its label in `action_label`, when it shows in `open_bubble`, what it does in
`run_bubble_action` (two to a row; an odd last one spans the row by itself, `action_rect`). **Then the phone, in the same commit** (Kim, 2026-11-30): the item in `PetBubble.java`
(`label`, the `kinds` list, same label and order) and its action in `TailmonService.bubbleHost`; a core call
goes through `tailmon_jni.c` and `TailmonBrain`. A PC-only item gets a line in `PetBubble`'s header saying why.
README and `docs/ANDROID.md` describe both. A styled item (accent, warning colour, a status dot) is set in
`draw_button` and `PetBubble.build`; look at every state with `mingw32-make bubble-preview` (`tools/bubble_preview.c`,
which also checks `refresh_bubble` and the letters). A new item id goes into `BUBBLE_ITEMS_` (`server/Code.js`),
`bubble_items` (`secretary.c`), `ITEMS` (`PetBubble.java`) and `BB` / `BB_IDS` (`web.html`); the layout text is
`[-]id[:k]`, so every parser reads past `:k`; `web:k` (아이몬 메뉴's letter) is the one word that is no button of the layout.
A change to how shortcuts are ordered or moved touches the four copies of the one order, which must agree: `linksOrder_`
(`server/Links.js`, also the derived `slots`), the web page's 내 순서, `row_order` / `zlinks.c` (PC) and `Links.canonical` (phone);
`tools/links_test.mjs` and `tools/bubble_preview.c` hold the cases. `slot_move_plan` (`secretary.c`) and `ShortcutsActivity.move`
(phone) are only the signed-out fallback and stay the same plan. A button moved by drag goes through the server's
`bubbleMove`; a change to the layout text's format touches `bubbleParse_` / `bubbleText_` (`server/Code.js`),
`bubble_layout_move` (`secretary.c`), `PetBubble.moveLayout` and `bbParse` / `bbText` (`web.html`), which must write the same
text (`tools/pet_settings_test.mjs` and `tools/bubble_preview.c` hold the same cases).

### Add or change a pet setting (synced)

A switch the user can change is shared by every device of the account (Kim, 2026-12-01: "always sync everything
between environment"); a setting that depends on the screen stays on the device (her size, Kim 2026-12-03: PC
`[secretary] size` + the 크기 menu + `size` in `tray_menu_json`, phone prefs + `AimonApp.setSize`, the page's 이 PC /
이 폰 card). `config.c` (default, parse, template), `zsync.c` (`pet_key`/`pet_wkey`, `format_pet`,
`PET_KEYS`, `pet_value` and `pet_parse_list` for a value that is not 0/1), the phone (`TailmonService.applyPet`/`putPet`,
`Account.pet`), docs/SERVER.md (`pet` document), README. A new key keeps old values readable: a client that does not
know a key leaves it in the document, and a base record from before the key makes the account's value win for it. One
the web page sets: `PET_DEFAULTS_` / `petValue_` in `server/Code.js` (`setPet`, `status.petSettings`), the 설정 tab
of `server/web.html`, `tools/pet_settings_test.mjs`.

### Add or change a shop item

`server/Code.js`: an entry in `CATALOG_` (id, name, desc, price, kind, on) and, for an instant item, its `check` and
`apply` in `EFFECTS_`; a kept or timed item also needs its inventory entry and use (not built yet). Then a check in
`tools/server_test.py`, docs/SERVER.md "Shop" and README "Coins and the shop". The web page lists the catalog as
it is, so both apps show it without a release. A random item needs its probability table on the page first
(docs/SPECIES.md 9.1 item 7); anything paid waits for 9.1.

### Add a module

A group of features the user switches on and off as one (Kim 2026-12-02: modules on the web page). `common.h`:
`int module_<name>` and its settings in the `[modules]` block of `Config`. `config.c`: defaults, `process_modules`,
the `[modules]` template. `zsync.c`: a key in `mod_key` / `mod_wkey` / `MK_*` (`MOD_KEYS`), and in `format_mods`,
`mods_value`, `mods_json` and `mods_save` when its value is not 0/1. `server/Code.js`: `MODULE_DEFAULTS_` and
`moduleValue_` (the check). `server/web.html`: an entry in `MODS` (and its options in `renderModules`). `tray.c`:
an item in `append_module_menu` and `toggle_module`. A module with a hotkey matches it at the top of
`handle_hotkeys`, before the Vim-off return, so it works while Vim is off or paused. README "Modules", docs/SERVER.md
(`modules` document), this file. A device-local path (like `record_folder`) stays out of the document.

### Add a species, form or animation

docs/SPECIES.md 7 (data, budgets, battle test) and docs/ANIMATION.md 8-9 (art pipeline, the quality gate
`tools/aimon_anim_check.py`). The clip set and thresholds live only in `assets/species/clips.json`; change it
together with docs/ANIMATION.md. Public species are original designs (docs/SPECIES.md 1).
Every new sprite sheet: `tools/aimon_sheet_canvas.py` (ruler sheet to attach) -> the image tool ->
`aimon_assemble_clip.py --scale ruler` -> `aimon_head_scale.py fit` and `place` (or `aimon_build_plan.py`, which
runs both) -> `aimon_anim_check.py` -> `aimon_pack_species.py --rife-cache` -> `aimon_pack_scale.py` ->
`species_sim --trace` -> `aimon_playback_check.py`. A new form first sets its
`head_ruler` (`aimon_head_scale.py ruler`). A form the phone or the PC must show on demand also needs its line in
`assets/species/packs.list` (`<species.json> <form>`, one per line); `tools/aimon_packs_manifest.py` then writes
`packs.json` for the release and `aimon_packs.c` / `AimonPacks.java` fetch it and swap the pet in place
(docs/SPECIES.md 8). Nyamo's line is in `packs.list` too (its form is the bundled default); every other form's
pack is downloaded.

### Add a tray menu item

`tray.c`: an `IDM_*` id, `append_item` in `show_menu`, handling in
`tray_on_command`. State shown in the menu or icon comes from `tray_update`
(`WM_APP_STATE_CHANGED`).

A submenu works the same way: `append_shutdown_menu` builds one with
`CreatePopupMenu` and appends it with `MF_POPUP`; its items' `IDM_*` ids
reach `tray_on_command` like any other.

### Scheduled shutdown

`shutdown.c`: the state is `g_once_due` (tray one-off) and `g_daily_due`
(next `shutdown_at`), and `sd_check` is the one place that decides, on
every timer tick and after every change: skip a missed one, open the
countdown, or `power_off`. A new way to schedule calls `schedule_once`
(it replaces the next `shutdown_at` day before it, restorably, and says
so); anything that uses shutdowns up goes through `consume`,
`consume_between` or `undo_replace`. The countdown's
buttons are in `cd_wnd_proc` and `countdown_open` (keep "Shut down now"
off the keyboard); the typed time or wait is `parse_when`, clock times
`parse_clock` in `config.c`. Settings are `shutdown_at`, `shutdown_warning`
and `shutdown_force` in `[general]` (`process_general`); `main.c` routes
`WM_TIMECHANGE`, the reload (`shutdown_config_changed`) and the dialog keys
(`shutdown_dialog_message`). Run `make shutdown-test` and
`tools/shutdown_test.exe` after a change (on Linux: `wine
tools/shutdown_test.exe`, with `TZ=America/New_York` for the daylight
saving case); add a scenario there for new behaviour. It includes
`shutdown.c` with `GetSystemTimeAsFileTime` and `ExitWindowsEx` defined to
fakes, so it reaches the statics and never shuts down.

### Self-update

`update.c`: the release hosts (`AIMON_RELEASE_BASES` in `common.h`: the public mirror
kiiwoom8/aimon-releases, then this repository; `release.yml` publishes to both through
`tools/mirror_release.sh`), the stamp (`stamp_check`, which also picks the host `download` uses), the worker
(`update_worker`: stamp, then `download`, `check_download`, the hash), and the
swap and restart on the main thread (`install_and_restart`). Every outcome sets
the state (`UST_*`, `state_line`) that `update_menu_json` publishes for the web
page's 설정 → 이 PC card (`server/web.html` `renderPc`); a new state needs a name in
`g_state_names` and a line in `state_line`. `main.c` calls
`update_wait_for_old` when the instance mutex already exists and
`update_cleanup` after loading the settings. Renaming the release asset or the
repository breaks updates of every copy already installed, so keep
`vim.exe` at `releases/latest/download/vim.exe`. Test on Windows: an update
from an older build, "up to date" right after one, a read-only folder (a copy
under `C:\Program Files`), and no network.

### The keyboard lock

`input.c`: every way in and out is `apply_locked` (hotkey, `input_set_locked`, the module switched off); `lock_watch` undoes
a lock nothing shows. `notice.c`: `lock_card_sync` draws and keeps the cards, its words are `NOTICE_LOCKED`'s in
`notice_words`. A key while locked posts `NOTICE_LOCKED_KEY`, which draws no card: `lock_card_pulse` answers on the
standing one. Its motion (slide in, pulse) is one timer that ends itself, none with Windows' animation effects off; the
unlock notice is drawn at the top, where the card was. Checks: `tools/lock_test.c` (`mingw32-make lock-test`, stubs
only, never the real keyboard) and `tools/lockcard_test.c`.

### The touchpad switch

`touchpad.c`: `touchpad_update` picks the goal (off, on, or leave alone)
from `touchpad_off` (default 0; flipped by `touchpad_toggle`, `want_off`), pause and the keyboard lock, and `set_goal` acts only when it changes;
`step` is the one place that reads the state, waits for the modifiers and
presses Ctrl+Win+F24. `main.c` calls `touchpad_update` at start, on
`WM_APP_STATE_CHANGED` and after a reload, and `touchpad_stop` in
`WM_DESTROY`. Test on a machine with a precision touchpad: `tp_state`'s
value can be read from a console tool with the same struct.

### Pinch zoom

`zoom.c`: `grip_place` (where the fingers go and how far apart: inside the
window under the pointer, `grip_place_in`; `make zoom-test` checks it),
`grip_span` (the spread over time, `zoom_speed`), `pinch` (one press:
grips, the tap minimum, the limits, re-grips), the `ZOOM_*` constants.
The keys: `input.c` `zoom_key_down` (both Alt paths, `handle_down` and
`alt_resolve`), `binding_action` (mouse mode), the `OWN_MOVE` release in
`handle_up`, `zoom_cancel` in `reset_key_state`; `zoom_start` /
`zoom_stop` beside the movement thread. Test in Chrome on a real page: a
held `Alt+=` magnifies around the pointer without reflowing, a tap zooms
one step, `Alt+-` back to normal, and the pointer stays put. A layout that
remaps `Alt` + a zoom key: `zoom_layout_vk`. Without pressing keys
(the hook ignores injected ones): `mingw32-make zoomprobe`, then
`tools/zoom_probe in|out [hold_ms] [x y]` runs `zoom.c` and prints its
log; read the page's `visualViewport.scale` before and after (a page that
writes it into `document.title` can be read from outside the browser).
`tools/key_probe [seconds]` (`mingw32-make keyprobe`) says whether another
program owns `Alt` + `=` / `-` as a hotkey and prints what its own hook and
raw input see of Alt, `=` and `-` only. `tools/vim_post quit` quits the
running vim mouse to replace `vim.exe`.

### Add or change a quiet alarm state

The states and their calls are the table in `docs/ALARM_QUIET.md`; change that first, then:

1. `server/Alarms.js`: `alarmApply_` (the patch), `alarmDo_` (answers and `skipAt`), `alarmUntil_` / `alarmOffSet_` (windows and
   dates). Test: `node tools/alarms_test.mjs`.
2. `Alarms.java`: `quiet`, `quietLocal`, `quietView`, `requiet`. Test: `AlarmQuietTest.java` and `bash tools/android_javac.sh --run-quiet`.
3. PC: `aimon_alarm.c` (the calls and the card), `aimon_clock.c` (the window). Test: `mingw32-make alarm-test alarm-owner-test alarm-sched-test`, and `mingw32-make clock-test` for the window's rows and the pause's wire format.
4. Texts: `Tx.java` `AQ_*`, `aimon_text.h` `T_AQ_*` and `server/i18n.html`. Test: `node tools/i18n_test.mjs`.
5. Web: `server/alarms.html`. Test: `tools/modules_web_test.py`.

### Bump the version or change the icon

Version: `version.h` only (numbers and both strings). Icon: edit
`tools/make_icon.c`, run `make icon` on Windows, and commit `vim.ico`.

### The UIAccess build

`make uiaccess` links the same objects with `vim.res.uiaccess.o` (`vim.rc`
under `-DUIACCESS` embeds `vim.uiaccess.manifest`, `uiAccess="true"`).
Windows starts such an exe only signed by a certificate in the machine's
Trusted Root store and placed under Program Files (`EnableSecureUIAPaths`):
`tools/uiaccess_setup.ps1` does both and restarts vim mouse from there.
`app_has_uiaccess` (`main.c`, TokenUIAccess) tells the code; `update.c`
refuses the unsigned release on that install. Keep both manifests in step
when the manifest changes.

### Build and check

- Build time (2026-12-12, Kim: "aimon building also seems to be too slow"; PC with 16 cores under load): a cold `mingw32-make` one file at a
  time took 5 min 37 s, `-j16` 41 s; one edited file 35 s (24 s of it `aimon_notes.c` at `-O2`, 5 s at `-O1`, but `-O1` stays out: CI's
  `-Werror` runs `-O2` and its flow warnings differ), an unchanged tree 11 s (`update.o` is rebuilt every time for the commit time, then the link).
  `tools/aimon_swap.py` and `build.bat` now pass `-j<cpus>` and `aimon_swap.py` prints the build's seconds; Windows' check of a new exe (`--probe`,
  15-67 s) comes after it and only a Defender exclusion of the folder would shorten it.
- `mingw32-make stuck-test` runs `tools/stuck_test.exe` (the guard's line for a hung run; needs a build with its symbol
  table, so not a `--strip-all` one).

- To refresh the Tailmon motion pack on Windows, build `tailmon-export` and
  run `tools/tailmon_pose_export.exe poses.raw`. Run
  `python tools/bake_tailmon_motion.py poses.raw <rife-exe> <rife-v4.6-directory> <scratch> assets/tailmon/motion.bin`
  with Pillow, NumPy, and RIFE NCNN Vulkan 20221029. Compare the endpoints,
  in-betweens and loop seams, then check the shipped executable size. To
  assemble the standalone routines from their GPT Image sheets, run
  `python tools/assemble_tailmon_routines.py assets/tailmon/motion.bin assets/tailmon/keyframes <rife-exe> <rife-v4.6-directory> <fresh-scratch> assets/tailmon/animations --bridges assets/tailmon/bridges --midpoints assets/tailmon/midpoints`.
  Apply the drawn quarter poses with
  `python tools/patch_tailmon_quarters.py assets/tailmon/animations assets/tailmon/quarters assets/tailmon/animations`.

  Insert the denser transitions into those 33-sample clips with
  `python tools/extend_tailmon_actions.py assets/tailmon/animations assets/tailmon/details assets/tailmon/animations`.
  Apply the pacing drawings after those additional in-betweens with
  `python tools/extend_tailmon_actions.py assets/tailmon/animations assets/tailmon/pacing assets/tailmon/animations`.
  Match the final action and handoff drawings to the original seated fur with
  `python tools/normalize_tailmon_fur.py assets/tailmon assets/tailmon`.
  Generate the direct-action routing table with
  `python tools/export_tailmon_bridges.py assets/tailmon/animations assets/tailmon/handoffs`.
  Use `--output <folder>` to export all 200 standalone bridge animations.
  To rebuild the eight additional clips, run
  `python tools/assemble_tailmon_routines.py assets/tailmon/motion.bin assets/tailmon/wanted <rife-exe> <rife-v4.6-directory> <fresh-scratch> assets/tailmon/animations/wanted --wanted assets/tailmon/animations`.
  Then run
  `python tools/pack_tailmon_routines.py assets/tailmon/motion.bin assets/tailmon/animations assets/tailmon/motion.bin --bridge-frames assets/tailmon/handoffs --compact`.
  Repeat the pack step after rebaking the base transitions. The packer reads
  the 33 ms or 50 ms cadence from the clips. Use `--frame-ms` to set it explicitly.
  Recreate the runtime copies of the original pose sheets with
  `python tools/compact_tailmon_sheets.py assets/tailmon assets/tailmon/runtime`.

- Local (Windows): `mingw32-make`, or double-click `build.bat` (finds MinGW in
  `C:\MinGW` or `C:\msys64\mingw32`). Tools: `mingw32-make probe check icon
  shutdown-test zoomprobe keyprobe`. Quit vim mouse first (`tools/vim_post
  quit`), or linking `vim.exe` fails with "Permission denied". In Git Bash
  a bare `vim.exe` / `start vim.exe` may start Git's own vim; start it by
  its full path.
- Restarting it from a session or a terminal: quit with `tools/vim_post
  quit` (the pointer and the touchpad come back, no "ended last time"
  balloon at the next start), not a kill; start it any way, since it
  leaves the starter's job itself (phase 27; the process list then shows
  `vim.exe --nojob`). A test build under another name (`vim_test.exe`)
  shares the instance mutex, so quit the real one first, and give it its
  own `vim_test.ini` next to it.
- Linux cross-compile, the same as CI (needs `gcc-mingw-w64-i686`):
  `make CC=i686-w64-mingw32-gcc WINDRES=i686-w64-mingw32-windres CFLAGS="-Wall -Wextra -O2 -std=gnu11 -Werror"`,
  then the same with `probe check`. Also try `x86_64-w64-mingw32-*`, since CI
  builds both.
- Linux check of the element filters (no Windows needed):
  `tools/ax_sim/run.sh 'google.html?xs=1' '[{"click":"#avatar"},{"wait":1500}]'`
  prints what the scan keeps and drops on Chromium's real tree for that
  page; `OLD=<rev>` diffs against an older `uia.c`. Needs Xvfb, D-Bus,
  at-spi2-core, python3-gi with gir1.2-atspi-2.0, Node with Playwright and
  gcc.
- CI: `build.yml` (every branch except `master`, and PRs: 32 and 64 bit,
  `-Werror`, app and tools, `shutdown-test` built but not run); `release.yml` (`master` and `v*`: 32-bit build,
  zip, rolling `latest` release); `memcheck.yml` (advisory, never fails a run, findings as annotations,
  `tools/ci_memcheck.sh`: the native tests under ASan / UBSan on a push to `master` that changes C code, `-fanalyzer`
  over the root `*.c` weekly, both also by hand).
- The only automated test is `tools/shutdown_test.c` (scheduled shutdown;
  `wine64` runs it on Linux). Other behaviour is verified on Windows; the logs
  (`log = 1`, `log = 2` for a scan) and the tools are the debugging aids,
  and `tools/ax_sim` checks the element filters without Windows.

### Conventions seen in the history

- Commit subjects are plain imperative sentences about user-visible
  behaviour ("Keep hints working in Explorer windows"), not code terms. The
  body gives the symptom, the measured cause, the change, and any new
  setting with its default and how to turn it off.
- Every new behaviour gets a setting to turn it off (`prescan`,
  `smooth_scroll`, `bare_keys`, `alt_nav`, `alt_scroll_auto`, `scan_refresh`,
  `keep_labels`, `scan_settle = 0`, `scan_focusable`, `scroll_end_tap_ms = 0`,
  `shortcut_method = type`, `key_grid = none`).
- README, help window, default `vim.ini` and the `common.h` comments change
  in the same commit as the behaviour.
- Comments explain *why* (often with the app that forced the rule); match
  that density. Newer Windows constants are guarded with `#ifndef` at the top
  of the file that uses them.

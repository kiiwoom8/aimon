# Aimon

Aimon is a cross-platform pet. Tailmon moves between your Windows PC and Android phone and carries your 바로가기 with her.

[Download Aimon for Windows](https://github.com/kiiwoom8/aimon-releases/releases/latest/download/Aimon.exe) · [Download Aimon for Android](https://github.com/kiiwoom8/aimon-releases/releases/download/android-latest/Aimon.apk)

Aimon works only signed in with a Google account: until you sign in (right-click Aimon and choose **아이몬 계정...** or **아이몬 메뉴 열기**), Tailmon does not appear. On Android, sign in with the same Google account; until Android's **다른 앱 위에 표시** (display over other apps) is on for 아이몬, the app shows one card in place of its menu, saying that neither she nor the summon icon can appear, with a button that opens Android's screen for it: turn it on there and the app comes back by itself with the menu open (a phone that can never grant it, Android Go, is not held back). The same card, with **아이몬 켜기**, shows while the pet is off on this phone (아이몬 종료 in the bubble, or 설정 → 이 폰 → 끄기, which asks first); to hide her for a while use **소환 해제** in the bubble instead. The pet, her EXP (1 per minute on a lit screen), stat points and the shortcuts belong to the account; she is never on two screens at once. **이 PC로 소환** (tray, account window, web) and **이 폰으로 소환** (app, summon widget, web) bring her over: she teleports (a column of light gathers, she fades under it and it bursts; 360 ms each way) out of the previous device and into the destination. When the PC sleeps, locks or turns its display off it lets her go at once, and when the phone screen goes off she goes to a PC in use (or the next one that wakes). Turning the phone back on brings her to the phone from any device, a PC in use included: she arrives as the lock screen goes away (with no lock screen, as the screen turns on), usually within a quarter of a second, carrying on where she was; 소환 해제 still keeps her away. While she is on another device (or the device has no network, then it says **네트워크 연결 필요**), every PC and phone keeps a small **summon widget** on its screen edge (a dark glass orb with her picture): press it to bring her there, drag it to move it. The phone app and the PC program update themselves. Tap Tailmon (or touch her on a touchscreen PC) for the bubble (shortcuts, 바로가기 편집, 이동 멈춤, 폰으로 보내기 / PC로 보내기, **Aimon 웹**, Aimon 계정), or drag to pick her up. **Aimon 웹** opens the web page: her level, EXP, stat points, coins and the shop (상점), PvP (coming), where she is with 소환 for every device, the module community, and private settings for the account’s PCs and phones. The PC's 아이몬 계정 window shows the coins and opens the shop (**상점**); the Android app is this web page itself; see [Coins and the shop](#coins-and-the-shop). The Aimon you have active shows on every device: every form's animation is fetched once when it is needed, so a newly bought pet, an egg that hatches and a pet that evolves all appear on your PC and phone without an update. [Android setup and releases](docs/ANDROID.md) · [Server and web page](docs/SERVER.md) · [Design system](docs/DESIGN.md)

Aimon's Windows Vim module lets you drive the mouse pointer
entirely from the keyboard. Tap CapsLock for mouse mode and move with `hjkl`,
or press Alt+F to open click hints: labels appear on the clickable elements of
the screen and one or two keypresses move the pointer and click one (or press
`;` for a labelled grid that can click anywhere). It runs
in the background with no console window, is configured by a plain-text
`Aimon.ini` next to the executable (or in `%APPDATA%\vim mouse` when that folder
is read-only), and reloads that file as soon as you save it.

## Windows quick start

1. Download [Aimon.exe](https://github.com/kiiwoom8/aimon-releases/releases/latest/download/Aimon.exe)
   from the latest release (or
   [aimon-windows.zip](https://github.com/kiiwoom8/aimon-releases/releases/latest/download/aimon-windows.zip)
   with `build.bat` and this README). To build from source instead, install
   MinGW (32-bit) and double-click `build.bat` (or run `mingw32-make`).
2. Run `Aimon.exe`. Look for the Aimon icon (the same picture as the phone app's) in the notification area (it may
   be hidden under the "^" arrow): a blue dot in its corner means mouse mode, grey and faded means paused or the
   keyboard locked. Aimon starts at sign-in from then on, as Windows signs you in (아이몬 메뉴 → 설정 → 이 PC →
   **Windows 시작 시 자동 실행** turns that off).
3. The first run creates `Aimon.ini` next to `Aimon.exe`, or in
   `%APPDATA%\vim mouse` when that folder is read-only (for example under
   `C:\Program Files`). Edit it, save, and the changes apply immediately.

## Landing page, browser extension and macOS

- **Landing page:** `https://aimon-132-145-120-208.sslip.io/welcome/` (Korean, English and Japanese): what Aimon is, the downloads
  from the public mirror, a privacy link, and a 15-second demo video shown only when `/welcome/demo.mp4` exists on the host.
  Source `web/welcome/`, built by `tools/build_web.py`, published by `tools/deploy_web.sh` ([docs/LAUNCH.md](docs/LAUNCH.md) 10.1).
- **Chrome / Edge extension** (`extension/`, Manifest V3): the toolbar popup shows your active Aimon animated (the pet core
  built to WebAssembly, her pack from the public mirror), her name, level and EXP, **소환** (bring her to a device of the
  account) and **메뉴** (opens the web page). It signs in through the web page's own Google sign-in and keeps that
  session token in its private storage; permissions are `storage`, `scripting` (only on the web page's host) and the API,
  web page and mirror hosts, with no content scripts. Download `Aimon-extension.zip` from the
  [latest release](https://github.com/kiiwoom8/aimon-releases/releases/latest/download/Aimon-extension.zip), unzip,
  `chrome://extensions` -> *Developer mode* -> *Load unpacked* (a store listing is prepared in `extension/STORE.md`).
- **macOS (minimal)** (`macos/`, Objective-C, `make`): a menu-bar app with the pet in a transparent always-on-top window
  (click-through except over her), roaming along the bottom of the main screen, Google sign-in like the PC, and the same
  presence (summon here, send to the phone, one screen at a time). Menu: 소환, 폰으로 보내기, 메뉴 (the web page), 종료.
  **Scope, honestly:** no Vim module, no screen recorder, no parcels (files between devices), no shortcut bubble, one screen,
  and no teleport light effect (she fades). Download
  [Aimon-mac.zip](https://github.com/kiiwoom8/aimon-releases/releases/latest/download/Aimon-mac.zip); it is **not notarized**
  yet, so the first time right-click `Aimon.app` -> *Open* (notarization needs an Apple Developer account:
  [docs/LAUNCH.md](docs/LAUNCH.md) 10.3). To sign out, quit it and delete `~/Library/Application Support/Aimon/device`.

## Keys

### Global

| Key | Action |
|---|---|
| `Alt+F` | Open click hints on the monitor under the cursor; press again to rescan |
| `Alt+j` / `Alt+k` | Scroll down / up, anywhere (tap = one notch, hold = continuous) |
| `Alt+h` / `Alt+l` | Go back / forward (sent as `Alt+Left` / `Alt+Right`: browsers, Explorer, VS Code and most apps) |
| `Alt+,` / `Alt+.` | Scroll left / right |
| `Alt+u` / `Alt+d` | Fast scroll up / down (tap = 5 notches, hold = fast continuous) |
| `Alt+g g` / `Alt+Shift+g` | Scroll to the top (two quick taps) / bottom (on press). Both go through UI Automation, exactly and at once; where that cannot scroll the area, the wheel does it (for the bottom once Shift is released, so browsers do not scroll sideways). Where the pointer is over nothing that scrolls, they go to the [area Alt scrolling picks](#alt-scroll-target) |
| `Alt+=` / `Alt+-` | Zoom in / out around the pointer like spreading / pinching two fingers on a touchpad (hold = keep zooming, tap = one step). Not the page zoom of `Ctrl+=` / `Ctrl+-`. `Alt+Shift+=` (`Alt` + `+`) and the number pad's `+` / `-` work too |
| `0` `0` | Move the pointer to the middle of the active window's screen (two quick taps, outside text fields; `0` still reaches the app) |
| `Alt+0 0` | The same anywhere, text fields included (both taps swallowed) |
| `Esc` in a text field | Leave the field: the keyboard focus goes to the page, so `j` / `k` / `f` work at once (web browsers; `Esc` still reaches the field first) |
| `Alt` + abbreviation | Type a [text shortcut](#text-shortcuts) (release Alt to type it) |
| `CapsLock` tap | Toggle mouse mode |
| `CapsLock` hold + keys | Mouse mode only while held (release returns to normal) |
| `Shift+CapsLock` | Nothing: the CapsLock state stays off (with `capslock_off = 0`, the real CapsLock) |
| `Ctrl+Alt+Q` | Quit |
| `Ctrl+Alt+L` | Lock the keyboard: every key is ignored until `Ctrl+Alt+L` is pressed again (the 키보드 잠금 [module](#modules): works while Vim is off or paused). AI 본부 shows this lock as read-only. |
| `Alt+p p` | Pause / resume vim mouse (two quick taps): while paused every key passes through, except this and `Ctrl+Alt+Q` |
| `Alt+t` | Touchpad off while vim mouse runs; again for on (`touchpad_hotkey`); a notice says which |

**A notice says what a key just switched** (`notices`, default 1). Turning mouse
mode on or off, holding the left button with `v`, pausing or resuming, locking or
unlocking the keyboard, switching the touchpad and switching the Vim module (keys,
the tray, the private PC settings or the web page) each show a short card at the
bottom of the screen in front, above Windows' own touchpad and volume flyouts: what
is on or off now and which key switches it back, with the hotkeys as you set them
("터치패드 꺼짐 · [Alt+T] 다시 누르면 켜져요"). When mouse mode ends by itself, the card
says why (you typed, the key went to an open menu, a window running as administrator
came in front). It also says why a key seemed to do nothing: one of Vim's keys while it is paused
(CapsLock, `Alt+j`, `Alt+f` ...: they reach the app, every 4 s at most), `Shift+CapsLock`
(where capitals are), an `Alt+t` on a PC whose touchpad cannot be switched, a touchpad
switch Windows did not take, and a swipe on a touchpad `Alt+t` has turned off (if
Windows reports touches of a switched-off touchpad; not while typing, every 15 s at
most). The card never takes the focus or a click, shows in screenshots and recordings
like any window, appears in full the moment the key is pressed (no fade-in), and a newer one replaces it at once. The first three mouse-mode cards of a run also
name the move and click keys. With Windows' animation effects off they leave at
once instead of fading. `notices = 0` turns them off (the keyboard lock's
balloon comes back then). The one card it does not turn off is the keyboard
lock's: one line at the top of every monitor (a padlock, "Keyboard locked" and the
unlock key as a key cap) for as long as the keyboard is locked. It slides in; a key
pressed while locked makes it pulse (no second card); unlocking says so at the same
place, then leaves.

CapsLock no longer changes the CapsLock state, so no more accidental
UPPERCASE text. While vim mouse runs the CapsLock state is kept off
(`capslock_off = 1`, the default): if it is on when vim mouse starts, or
comes on where vim mouse cannot see the key (a window running as
administrator, the lock screen, while paused), vim mouse turns it off again
within a quarter of a second (once you are back in a normal window, or no
longer paused). Hotkeys are configurable in `Aimon.ini`.

**The pointer stays out of the way.** Outside mouse mode the pointer is
hidden (`hide_pointer`, default 2000), so it does not sit on what you are
reading. Moving or clicking the real mouse shows it again, and it hides
once the mouse has been still for that many milliseconds; leaving mouse
mode or clicking through the hints hides it at once. It shows while vim
mouse is paused, while `Alt+t` has the touchpad on, while the session is locked and while the computer
sleeps, and comes back when vim mouse quits. `hide_pointer = 0` never hides
it. (Every program sees the same blank pointer: vim mouse swaps the system
cursors. If vim mouse crashes while they are blank, start it again or sign
out and in.)

**A touch at the top of the screen does not move the pointer.** On a
laptop with a touchscreen, the fingers that close the lid touch the top of
the screen, and Windows moves the pointer there. vim mouse blocks the
mouse input Windows makes from a touch that begins within `touch_top`
pixels of a screen's top (default 80; 0 = off), so apps that take only the
mouse see no click, and it watches the touchscreen itself: when a touch
moves the pointer to the top (Chrome's tab bar makes no mouse input, but
the pointer still goes there), vim mouse puts it straight back where the
mouse left it. Apps that read touch themselves, such as Chrome, still get
the tap; touches lower on the screen work as before.

**The touchpad stays on; `Alt+t` turns it off while vim mouse runs** (`touchpad_hotkey`),
so a palm on it cannot move the pointer or click while you type, and pressed again
turns it back on; a notice says which. That lasts until vim mouse quits or
`touchpad_off` changes. Pausing vim mouse (`Alt+p p` or the private PC settings),
locking the keyboard (`Ctrl+Alt+L`) or quitting it turns a touchpad `Alt+t` turned off
back on, and resuming or unlocking turns it off again. `touchpad_off = 1` (the
default before 2026-12-08; files from then were moved to 0 once) keeps it off the
whole time vim mouse runs instead, and `Alt+t` then turns it on. While `Alt+t` has
turned it on, the pointer shows the whole time (`hide_pointer` waits until it is off
again). It is the same switch as the Touchpad
toggle in Windows Settings (and a laptop's touchpad key, Ctrl+Win+F24): vim
mouse presses that shortcut once no modifier key is held, so after pausing
with `Alt+p p` the touchpad comes back when you let go of Alt. It needs a
precision touchpad and Windows 11 24H2 or later (elsewhere `Alt+t` says so in a
notice). `touchpad_off = 0` leaves the touchpad alone until `Alt+t` (and turns it
back on if vim mouse had turned it off).
Waking from sleep can bring the touchpad back working although Windows still
shows it as off, so two seconds after a wake (or after unlocking, if the lock
screen came up) vim mouse switches it on and off again; you may see the
touchpad icon flash.

**Without Alt.** When the keyboard focus is not in a text field (a web page
you are reading, a list, the desktop), the Alt keys above also work without
Alt: `f` opens the hints, `j` / `k` scroll, `h` / `l` go back / forward,
`u` / `d` scroll fast, `g g` / `Shift+g` scroll to the top / bottom and `,` /
`.` scroll sideways. In a text field (an address bar, a search box, a chat
box, a document, a terminal, an autocomplete field with its suggestions open)
those letters type as usual and the keys need Alt as before. A focused link,
button, checkbox, dropdown or list counts as outside a text field; tooltips,
Chrome's link preview bubble and Chrome's panels (downloads, extensions,
permission prompts) do not count as an open menu, while Chrome's menus do; nor
do the windows an app keeps above its own (KakaoTalk's banner, its self-framed
chat windows): an owned window counts as a menu when it is topmost, does not
take the focus, is a tool window or holds the mouse. vim
mouse asks UI Automation where the focus is after every focus change; where it
gets no clear answer (a game or a remote desktop, with a menu open) the letters
type as usual. A shortcut that reaches the app (`Ctrl+Shift+M`
opening a search box, or an Alt shortcut replayed over a popup) or a key
typed outside a text field makes it ask again
once the keys pause for 0.4 s. A letter in the first 0.15 s of that pause
(0.4 s less `bare_hold_ms`, below) types; a later one waits for the answer as
below, so typing into a box a shortcut has just opened does not scroll.

**A key pressed while it is still asking is not typed at once.** vim mouse
waits 0.1 s for the answer, then keeps the key from the app for up to 0.25 s
more (`bare_hold_ms` under `[mouse]`, 50-500; 0 = never kept, the key types
after that 0.1 s). If the focus turns out to be outside a text field, the key
does its job (scrolling as many steps as you tapped, `f` opening the hints).
Otherwise it is
typed, in order, as you pressed it: in a text field, with no clear answer, when
the time is up, or when something else happens first (another key, a click, a
focus change, a menu, a modifier, mouse mode, lock, pause, quit). So with the
keyboard in Korean a key meant to scroll no longer shows up as a half-composed
letter at the top left of the screen. Up to 8 presses are kept; `f` is kept
only on its own. After the time has run out once in a window, keys there type
at once until an answer arrives. Keys with Shift (`Shift+g`, `>`, `<`) are
never kept.

A scroll key `j` `k` `u` `d` that did type while vim mouse was still asking does
not make it ask again, and scrolls as soon as the answer says the focus is
outside a text field (within a second, in the same window, unless another key
or a modifier comes first). Several quick taps scroll that many steps (up to
five), and a key still held goes on scrolling. A `g` that typed the same way
still counts as the first of `g g`, and when both typed, the jump to the top
comes once the answer arrives (within a second, unless another key or a focus
change comes first). The letter stays where it went, which outside a text field
is nowhere.

KakaoTalk's own drawn windows (the friend and chat lists, a chat's messages)
count as outside a text field, so the keys work there without Alt; its search
box and chat input type as usual. Where an app never says where the focus is (a
game, a remote desktop) the letters keep typing and Alt is the way to scroll. A
notice says so, "Scroll here with Alt", when the same scroll key is pressed
again half a second to 3 s later, or held for half a second, there; it shows
once per app until Aimon restarts.
Text shortcuts always need Alt. `bare_keys = 0` turns this off.

**Auto Alt** (`auto_alt = 1` under `[mouse]`, on by default) makes `g g`,
`Shift+g` and `j` `k` `u` `d` work without Alt in more places, so you do not
have to hold it on a page where they used to type. A read-only text, and in a
browser or Explorer a scrollable pane or a window with something to scroll, count
as outside a text field. Where the app still never says where the focus is, one
of these tells vim mouse that this spot scrolls: `Alt` + one of those keys
there; `j` `k` `u` `d` pressed again 0.5 to 3 s later, with no other key in
between; or one of them held for half a second. From then on the keys work
there without Alt (the window needs something to scroll up and down). It is
remembered for 5 minutes after the last use, per window, tab title and focused
part, and forgotten at once when you type or click there or a text field gets
the focus. `g g` never teaches it, so two letters typed somewhere unknown stay
typed. When two scrolls the same way made without Alt move nothing although the
page is not at its end, the next ones go to another scroll area of the window
for 10 seconds (less if one of them moves, or the pointer moves away).
`auto_alt = 0` turns all of this off.

**`>>` and `<<` move the browser tab** right and left, as in Vimium: two
taps of `>` (or `<`) within `tab_move_tap_ms` (default 1000 ms) in a web
browser, where the keyboard focus is not in a text field. vim mouse takes
both presses there and, on the second press, adds Ctrl and PageDown /
PageUp to the Shift you are holding: the browser's own Ctrl+Shift+PageDown
/ PageUp (Chrome, Edge, Firefox). In a text field, with
a menu open or while vim mouse is still asking where the focus is, `>` and
`<` type as usual. `tab_move_tap_ms = 0` turns it off. On pages whose window
title has a part listed in `tab_move_skip` (default `YouTube`), `>` and `<`
stay the page's own keys (YouTube's playback speed) and never move the tab;
add more as `YouTube|Other site`, or leave it empty to move the tab everywhere.

**0 twice.** Two quick taps of `0` (within `center_tap_ms`, default
300 ms) put the pointer in the middle of the screen that holds the active
window: in mouse mode, and outside it wherever the keyboard focus is not in
a text field, so typing `00` in a chat box or a document moves nothing.
Both presses reach the app as usual; vim mouse never holds `0` back. It
uses the same focus answer as the keys without Alt, so with `bare_keys = 0`
it works in mouse mode only. With the pointer hidden outside mouse mode it
shows up in the middle and hides again after `hide_pointer` ms. `key_center`
picks another key (`none` turns it off), `center_tap_ms` the tap window.
`Alt+0 0` does the same anywhere, text fields included, and swallows both
presses like the other Alt keys. A second `0` that typed while vim mouse was
still asking where the focus is still makes the jump once the answer says
it is outside a text field (within a second, unless another key comes
first).

**Alt+= and Alt+- zoom like two fingers on a touchpad.** Holding `Alt+=`
puts two fingers down either side of the pointer and spreads them;
`Alt+-` pinches them together. Browsers (Chrome, Edge, Firefox) then
magnify the page around the pointer the way a touchpad pinch does: nothing
reflows, the zoom is not kept for the site, and it ends where the page's own
pinch limit is (a browser does not pinch out below the normal size). That is
the difference from `Ctrl+=` / `Ctrl+-`, which change the page zoom and
reflow it. Photos, Maps, PDF viewers and other apps that take touch
gestures zoom around that point too; older apps that only know the wheel
get `Ctrl` + wheel from Windows. A tap zooms one step, holding keeps
zooming (`zoom_speed`, default 150: the fingers' spread grows 2.5 times a
second), and when the fingers reach the end of their reach they lift and
grip again. The pointer stays where it was. The fingers are injected
touch contacts (Windows 8 and up, no touch screen needed), so the keys
always need Alt, even outside text fields (`=` starts a formula in a
spreadsheet cell); in mouse mode `=` and `-` alone do it. Shift may be
held as well (`Alt` + `+` zooms in), and the number pad's `+` and `-` do
the same.
After a pinch, Chrome and Edge keep telling accessibility tools the places the
page's elements had before the zoom, so hint labels would sit beside them. The
next search over that window, and every one while the page stays zoomed, first has the page send its elements again
(`pinch_refresh`, default 1, up to 30 ms, nothing scrolls; 0 = off).
The fingers stay inside the window under the pointer (a pinch needs both
in one window), so beside a window's edge, in a snapped half or in a small
window the grip is narrower rather than reaching the next window (Aimon's own pills and overlays do not count as the
window, nor does a title bar or tab strip: no finger lands there).
`key_zoom_in` / `key_zoom_out` pick other keys, `none` turns them off.

**Esc leaves a text field.** In a web browser, `Esc` in a search box, a
form field, a chat box or the address bar moves the keyboard focus to the
page itself, as if you had clicked an empty spot of it: the keys without
Alt (`j` / `k`, `f`, `g g`) work at once, and typed letters no longer go
into the field. Click the field, `Tab` to it or pick it with the hints to
type again. `Esc` still reaches the field first, so it closes what it
always closed or undid (a page's dialog, what you typed in the address
bar, the field's suggestion list), and the same press leaves the field.
Nothing happens when another key comes before
`Esc` is released, when `Esc` is held, while a menu is open, or when `Esc`
itself moved the focus. It works in Chrome, Edge, Firefox, Brave, Vivaldi,
Opera, Whale, ego lite and other browsers by process name.

**In every other program too** (`esc_unfocus = 3`, the default). In apps
built on web content (Electron apps such as Slack or Claude, WebView2 apps)
the focus goes to their page the same way. In any other program (Explorer's
address and search boxes, KakaoTalk, Notepad, Office, settings windows) the
window keeps nothing focused: it stays in front, but typing goes nowhere,
so the keys without Alt work and other letters do nothing (Windows may
beep for them). Click the field, or switch away and back, to type again;
`Tab` does not bring it back there. Terminals (Windows Terminal, the
console, PuTTY, mintty) and Vim / Emacs windows are left alone: `Esc` is
their own key. `esc_unfocus = 1` keeps it to web browsers, 2 to browsers
and web apps, 0 turns it off.

**Hold `j`, `k`, `u` or `d` to leave a text field.** In the same text
fields, holding one of the scroll keys for `hold_unfocus` ms (default
300 ms, about the time before a held key starts repeating) does what `Esc`
does, without reaching for it: the letter the press typed is taken back
(a Backspace; in the address bar an `Esc`, which reverts what you typed
there), the focus goes to the page, and the key goes on scrolling for as
long as you hold it. Normal typing never waits: the letter still appears
on the press, and a quicker release, or any other key (Shift and Ctrl
included) before the time is up, types as usual. Its repeats are held back
for that short time only, so holding the key to type `jjjj` in a browser
field needs a moment longer than before. It needs `bare_keys`;
`hold_unfocus = 0` turns it off.

**vim mouse's Alt keys leave a text field too** (`alt_unfocus`, default 1).
In the same text fields, using one of vim mouse's Alt keys does what `Esc`
does, so the keys without Alt work right after: `Alt + j`, `k`, `u`, `d`,
`Alt + g g` / `Alt + Shift + g`, `Alt + =` / `-` and `Alt + 0 0` move the
focus to the page as they act. The hint hotkey (`Alt + f`) leaves the field
once the hints are done: when you have picked a label (and the app has had
the click) or closed them with `Esc`. Until then the field keeps the focus,
so a suggestion list or dropdown it opened stays up and its entries can be
picked with the hints, and a field the hints clicked into keeps the focus
(picking a text box's label to type there works as before). Text shortcuts
(they type into the field), `Alt + h` / `l` (back and forward) and the
pause, lock and quit hotkeys leave nothing. `alt_unfocus = 0` turns it off.

While the keyboard is locked (for cleaning it, or with a cat around; the 키보드 잠금 module, on by default) the tray
icon turns grey and a card stays at the top centre of every monitor until you unlock: **Keyboard locked** and the key that unlocks it
(or, with `lock_hotkey = none`, that 아이몬 메뉴's PC settings do). It is there with `notices = 0` too, while Vim is off or paused, and
never takes the focus or a click. A key pressed while locked also shows a notice at the bottom (with `notices = 0` a balloon says the
lock and the unlock instead). If the card cannot be put on any screen for 2 seconds, the keyboard unlocks by itself and a balloon says
why: it is never locked without saying so. The private PC settings’ **Lock
keyboard** item also unlocks it with the mouse. Windows still handles
`Ctrl+Alt+Del` itself, and the mouse keeps working, the touchpad too: with
`touchpad_off` it comes back on once you let go of `Ctrl+Alt`, and goes off
again after the unlocking `Ctrl+Alt+L` is released.

Alt scrolling uses the mouse-mode keys (`key_left`, `key_down`, `key_up`,
`key_right`, `key_scroll_up`, `key_scroll_down`, `key_scroll_left`,
`key_scroll_right`), so remapping those remaps it too. It works with or
without mouse mode; `alt_scroll = 0` turns it off and lets those Alt
combinations reach the app again. `alt_nav = 0` makes `Alt+h` / `Alt+l` scroll
left / right again instead of going back / forward.

<a id="alt-scroll-target"></a>
Alt scrolling finds what to scroll by itself: when the pointer is not over
something that scrolls that way, it scrolls a scrollable area of that window,
found through UI Automation, without moving the pointer. It picks the area in
line with the pointer (a list below its toolbar) or right beside it; failing
that, the window's main area: the largest one that scrolls that way, if it
covers at least 40 % of the window (the page next to Chrome's side panel,
Explorer's file list next to its details pane). A smaller area elsewhere is
left alone and the wheel stays with the pointer, since some apps (Teams) do not
report everything that scrolls. Some programs give UI Automation no scrollable
area at all (KakaoTalk); there vim mouse looks through the window's own child
windows for ones that look scrollable (a scroll style, or a narrow scroll bar
of their own) and picks among those the same way. That is a guess from the
windows' shapes, and nothing is sent to the app. Where neither finds anything
that scrolls and the pointer is outside its content (the title bar or border),
the wheel goes to the middle of the window. Over the desktop or the taskbar it uses the
active window. The scroll starts under the pointer the moment the key goes
down, like a wheel, and moves to that area as soon as it is found (at once in a
window scrolled lately; a tap's notch arrives there in full). A thin frame in
her accent colour flashes around the area whenever the scroll goes somewhere
other than under the pointer, once per area until 8 s of quiet (`scroll_frame
= 0` under `[mouse]` turns it off). The jumps to the top and bottom
(`g g` / `Shift+g`, with or without Alt) go to the same area (on the wheel where
the area is a child window found that way). A scroll starts with the key and stops
the moment it is let go: nothing coasts or eases. `alt_scroll_auto
= 0` always scrolls what is under the pointer.

### Mouse mode

While mouse mode is on, a small `MOUSE` pill follows the cursor (`DRAG` while
the left button is held; in Korean 마우스 / 드래그, in Japanese マウス / ドラッグ). A typing key the table below does not use ends mouse
mode and types, so you can just start typing. With a menu open (after `s`, say),
every typing key goes to the menu and ends mouse mode: `v` picks "Save image as"
there instead of starting a drag; `Esc` closes the menu and mouse mode stays.
The move keys (`h j k l`) always steer, menu or not: one of them in an open menu or
dropdown (a `<select>` box's list, a model picker), or mouse mode turned on while one
is open, makes it a menu you steer in, and there every key of the table works (`a`
picks the entry under the pointer, `u` / `d` scroll a long list) until a right or middle click
or the menu closes; a left click keeps it while it stays open, and over a window a left click
brought to the front (a KakaoTalk chat a double click opened) the keys steer; keys the table
does not use still go to it. So after `s`, `v` still picks "Save image as",
while `j` moves into the menu and then `a` clicks (Chrome's `k` accelerator, "Save
link as", is a move key now).
Keys pressed while CapsLock is held never type. Enter, Tab, Backspace, Delete,
arrows, Home/End/PgUp/PgDn and F-keys pass through, and any key with Ctrl, Alt
or Win passes through (so Ctrl+C still works). Shift is not a pass-through
modifier.

With a window running as administrator in front (Task Manager, an installer),
Windows keeps Aimon's keys from it, so mouse mode turns off and the pointer shows
until another window is in front; a balloon says so once per run. `Alt+Tab` or
the Windows key to another window brings the keys back. If the part of Aimon that
reads the keys (and draws the pill) stops answering for 6 seconds, Aimon starts
itself again and says so in a balloon, instead of leaving the pill stuck with
nothing steering the pointer.

| Key | Action |
|---|---|
| `h j k l` | Move left / down / up / right, accelerating (hold two for diagonals) |
| `Shift` + `hjkl` | Slow, precise movement |
| (moving onto a link) | The pointer pauses where the cursor turns into the hand, so it is easy to stop on (`magnet`); once the move keys have been held half a second (pauses included) they are heading far and pass links (`magnet_skip`) |
| `a` | Left button: tap = click, tap twice = double click, hold = drag |
| `s` | Right click |
| `m` | Middle click |
| `v` | Press and hold the left button (drag/select); `v` or `a` again releases |
| `u` / `d` | Scroll up / down (tap = one notch, hold = continuous, accelerating) |
| `,` / `.` | Scroll left / right |
| `g g` / `Shift+g` | Scroll to the top (two quick taps) / bottom, through UI Automation where it can scroll the area, else on the wheel |
| `=` / `-` | Pinch zoom in / out around the pointer (as `Alt+=` / `Alt+-`) |
| `0` `0` | Move the pointer to the middle of the screen (two quick taps) |
| `f` | Click hints (mouse mode ends) |
| `/` or `?` | Help window |
| `i`, `Esc`, `CapsLock` tap | Leave mouse mode |

### Hint mode (click hints)

A transparent, click-through overlay opens on the monitor under the cursor.
By default it finds the clickable elements of the visible windows through UI
Automation and labels each one. Apps that draw their own controls and tell
UI Automation next to nothing (KakaoTalk's friend and chat lists, tabs and
buttons) get labels from the window's picture instead: every icon, picture
and line of text gets one, clicked in its middle (`Ctrl` + label double
clicks, which opens a KakaoTalk chat). A plain text that does nothing may get
a label there too. Type the label shown on the element to click
it; labels are short (usually one letter) and never a prefix of another. The
status bar says "Finding clickable elements" while the scan runs; usually it
does not show at all, because the scan already ran when the screen last
changed (`scan_ahead`, see Settings) and the labels appear at once. While the
hints stay open the monitor is scanned again every `scan_refresh` ms (default
500), so elements that appear get labels by themselves. In Chrome, Edge and
apps built on them the page's own report of new content starts that search
at once: a menu, nav bar or panel that a page adds, shows or opens while the
hints are up has its labels about 50 ms later instead of up to half a
second (`scan_watch`). One that slides in by a CSS animation gets them
about 50 ms after the animation ends, because vim mouse asks the browser
for its positions every 30 ms while the hints are open (`scan_flush`);
the same applies when it slid in just before the hotkey. A label already on
screen stays put and keeps its letters (`keep_labels`, default 1): a label you
have read never moves, changes or disappears under you, and still clicks
where it is drawn. An element that only shifted a few pixels gets no second
label. New elements get labels in free space, as many as fit (the first
labels leave room for that, so a panel or menu that opens while the hints
are up gets labels too); to relabel everything, press the hotkey again. With `keep_labels = 0` labels follow
their elements instead and disappear when an element goes away (when labels
run out one may grow a letter, and a label whose element went away is never
reused). A scan that finds nothing keeps trying for up to 3 s, then closes
the hints. While a page in Chrome, Edge or an app built on them is still
loading and shows nothing yet, the status bar says "Page loading", the
hints wait up to 10 s for it instead of 3, and the browser's own report of
the page's content starts a new search the moment it arrives (a Chrome that
draws its pages without a page window of their own sends no such report;
there the hints search again every 250 ms until the content is in). Until then
only the browser's tabs and toolbar have labels, so if you have not typed a
label key yet, every label is made afresh then and the page's links get
short ones (`scan_loading`). A page that already shows its content is not
waited for, even while an image or an ad still loads. Chrome, Edge and apps built on them tell UI Automation about moved
and new elements up to half a second late, so when vim mouse scrolls or
clicks there, or the browser reports a scroll of its own (mouse wheel,
touchpad, keys), vim mouse asks the browser right then to send its changes
and waits for them: a few dozen milliseconds after a scroll when the
browser does not animate scrolling (Chrome and Edge follow Windows'
animation effects setting), else once its animation is over. Where it does
not animate, the search for the elements starts on the browser's first
answer and the next one only confirms it (`scan_early`). That starts
with the scroll or click itself, not with the hotkey, so a hotkey pressed
after it is over finds the page in and shows the labels at once, and one
pressed sooner waits for the rest of it (`scan_flush`; never longer than
`scan_settle`, default 650 ms, from the scroll or click; after back /
forward vim mouse waits it out, since a loading page reports nothing). The
labels
then sit where things are now, and a panel the click opened has its own. In
a browser the labels show as soon as the browser has answered; other windows
on the monitor get theirs a moment later (`browser_first`). In a browser an
element that only says it can take the keyboard focus gets a label too (a
`div` with `tabindex` whose click handler sits on an ancestor, as React
attaches them; a range slider), unless it is text, a scroll area, lies
outside the page or covers over a quarter of it (`scan_focusable`). A
checkbox or radio button that a page hides behind its own label (Naver
Mail's "select all": the input is one pixel, the label is drawn as the box)
gets the label's box and is clicked there (`scan_hidden_checkbox`). When
two labels would sit on one spot (a Google result's title link and the
result block around it both start at that corner), the smaller element
keeps its corner and the other label is drawn to the right of it, or below
it at the screen's edge (`labels_apart`), so both can be read and typed;
no label covers any part of another, and where the screen leaves no room to
move one, every label's letters are still drawn over all the boxes.
Once a character is typed, the labels that match drop it and show only
what is still to type, in a smaller box, so what is left is easy to read. A menu, dialog or embedded frame drawn over a web page
(Google's account menu, a Zendesk menu or modal) gets its own labels; page
links partly under it get their label and click on the part that shows, and
links entirely under a menu or dialog get none. Chrome sometimes reports
nearly everything inside an open web menu or dialog as off screen (Google's
account menu: all its rows); when such a menu or dialog shows almost
nothing of its own, vim mouse labels what lies inside it anyway. In classic
windows (File Explorer, dialogs) the minimize, maximize and close buttons
get labels but the window icon at the top left does not: finding its system
menu alone took about a third of File Explorer's whole search (`Alt+Space`
opens it; `scan_split = 0` labels it again). Hints work
on open menus and flyouts too: while a menu is open vim mouse holds back the
hotkey's Alt, so the menu stays open.

| Key | Action |
|---|---|
| label | Click the element showing that label (the pointer then goes back to where it was, `click_return`) |
| `Shift` + label | Right click instead of left click |
| `Ctrl` + label | Double click |
| `Ctrl+Shift` + label | Middle click (a link opens in a new browser tab) |
| `Alt` + label | Move the pointer there without clicking (hover something, or scroll that area with `Alt+j` / `Alt+k` next) |
| `Enter` / `Space` | Act on / move to the only matching element |
| `Backspace` | Undo one typed character |
| `;` | Switch to the [grid](#grid), for an element that got no label; `;` again returns to the labels (`key_grid`) |
| `Tab` / `Shift+Tab` | Move to the next / previous monitor and rescan |
| hotkey again | Rescan the monitor now (labels also update by themselves) |
| `Esc` | Cancel |

A right, double or middle click is sent once Shift and Ctrl are released, so
the app sees a plain click (with Ctrl still down, Explorer would only toggle
the selection and a browser would open the link in a new tab).

After a click the pointer goes back to where it was before (`click_return`,
default 1), so it is not left on the link or button you clicked while you
read on; with the pointer hidden outside mouse mode (`hide_pointer`) that
also means nothing shows up there. `Alt` + label and the drop of a drag
still move the pointer. Opening the hints (`f` in mouse mode, `Alt+f`) ends
mouse mode.
`click_return = 0` leaves the pointer on the element after every click.

If an app does not expose UI Automation (some games, remote desktops,
custom-drawn apps) the scan finds nothing and the hints close again; the grid
never opens by itself, but `;` opens it while the hints are up, even while
they are still searching.

#### Grid

With `hint_mode = grid` the hotkey opens the grid instead of the element
labels; `;` (`key_grid`) switches to it from the labels at any time, and back.
The grid labels every cell of the monitor. Each cell has a two-letter label:
**row letter + column letter**, like spreadsheet coordinates, so column letters
line up vertically.

| Key | Action |
|---|---|
| first letter | Pick the row (only that row's labels stay) |
| second letter | Pick the column: the cursor jumps to that cell and its subgrid opens |
| subgrid key | Click at that subcell's centre |
| `Enter` | Click at the cell centre |
| `Space` | Move the cursor to the cell centre and close (no click) |
| `Shift` + final key | Right click instead of left click |
| `Ctrl` + final key | Double click |
| `Ctrl+Shift` + final key | Middle click |
| `Alt` + final key | Move the cursor only |
| `Backspace` | Undo one step |
| `;` | Back to the element labels |
| `Tab` / `Shift+Tab` | Move the overlay to the next / previous monitor |
| `Esc` | Cancel |

The subgrid uses the keys laid out like the keyboard (`q w e r` / `a s d f` /
`z x c v` by default). With `subgrid = 0`, the click happens right after the
second letter. If a drag is in progress, the final action only moves the
pointer (a drop target), so `v` ... hints ... `v` drags across the screen.

**Example:** a label reading `dm` means row `d`, column `m`. Type `d`, then
`m`, then `s` to click the `s` subcell inside that cell. Typing ahead works, so
`dms` at speed is fine. Keys typed while the element scan is still running are
replayed once it finishes. The status bar at the bottom explains the current
step.

## Modules

On **아이몬 메뉴 → 모듈**, switch the twelve built-in modules on or off (날씨 기분 and the five PC <-> phone tools are off until you switch them on). Every PC and phone signed in to the account follows within seconds. 메모, 바로가기 and 알람 come first in the list; **열기** shows the module's own page there.

The same tab holds the installed community modules and the community directory, which also works in a browser with just a Google account. Create a module from named actions such as a countdown, a counter or an HTTPS link, give it a public creator name and publish a version. Other users can install that version and run it there. A creator can publish another release. Each user chooses when to update.

| Module | What it is | Off means |
|---|---|---|
| 메모 (`note`, default on) | The to-dos and the notepad of the bubble's 메모, with due cards; on the web page 모듈 → 메모 → 열기 | No 메모 in the bubble, no due cards, no page. Every note is kept and is back when you switch it on |
| 바로가기 (`shortcuts`, default on) | The bubble's shortcuts and their number keys; on the web page 모듈 → 바로가기 → 열기 | The bubble has no shortcuts, no 바로가기 편집 and no 이 페이지 추가. Every shortcut is kept |
| 알람 (`alarm`, default on) | Alarms and timers that ring on the phone and the PC. Press 알람 추가 in the PC's bubble 알람 and set the hour, the minute and the days (the PC's own 알람 window, `aimon_clock.c`, with tabs 알람, 타이머 (quick 1 / 3 / 5 / 10 / 15 / 30 minute chips, or a number or "20분 뒤 라면" typed, a countdown, 취소) 스톱워치 (시작 / 중지, 랩, 초기화; Space, L and R work too, Ctrl+Tab changes the tab; shared with the phone and the web page, so it keeps running when you close Aimon) and 세계 시계 (this PC's time and up to 20 cities, the same list on the phone and the web page; type a city or zone name, Enter or a click adds the first / that result, 삭제 takes one off): a row's time, name, days, 강한 알람, 미리 알림 and 다시 알림 are edited in place, 삭제 has 되돌리기), on 모듈 → 알람 → 열기 (the web page), or on the phone's bubble 알람 (its own sheet: 알람 추가 asks for the time, each alarm opens in place with its time, days, name, ring style and notice; "끌 때까지" rings until you turn it off, "문제 풀기" until you solve three sums), or tap a quick timer; repeat on chosen days, leave out just the next ring, leave out Korean public holidays. On the phone, the PC and the web page, turn off one alarm for a few days or until a date (기간 정해 끄기), or every alarm until midnight or a date (모든 알람 끄기); each has 되돌리기 and 다시 켜기 and says when it rings again. What is turned off for the rest of today also stands in one list at the top of the alarm tab, 오늘 꺼 둔 알람, each with its own 다시 켜기; an entry goes when its time passes. The states and their rules: `docs/ALARM_QUIET.md`. A ring has 다시 알림 for 5, 10, 15 or 30 minutes (the phone and the PC); a waiting 다시 알림 shows when it rings again. The volume key does 다시 알림 on the phone's ringing screen, except for a hard alarm. After 끄기 a card says when the next alarm rings. The notice before a ring can come up to 2 hours ahead. A warning bar on the phone says when it cannot ring (notifications, exact time or the lock screen), with one touch to the setting. A quick-settings tile and a long press on the app icon (오늘 알람 끄기) turn off today's alarms. An alarm you open or add is scrolled into view on all three, and the page keeps 저장 and 취소 on screen. After a new alarm, a changed time or days, or switching one on, each says how long until it rings ("7시간 12분 뒤에 울려요") and shows the row where the list now sorts it. On the web page a changed alarm is saved when you tap another alarm or leave the page (only 취소 and Esc discard; one that cannot be saved stays open and says why); on the PC Esc closes the new-alarm card or the opened alarm first, then the window. The page says whether your phone has the alarms. The 알람 page also has a stopwatch and a world clock (one stopwatch and one list of up to 20 cities for the whole account: start it on the phone, stop it on the PC). Before an alarm (as many minutes as its 미리 알림 says, 30 by default) a card tells that it is coming, with 지금 끄기 (turns that one ring off and keeps the repeat; a one-time alarm goes off) and 열기 (the 알람 window); after 지금 끄기 a card says what is off and when the next one rings, with 되돌리기 while the ring is still ahead (and on the 알람 window a left-out ring is struck through with 되돌리기 until its time passes); turning it off on the phone or the web page closes the card. The card also has **오늘 모두 끄기**: every alarm (not the timers) stays quiet until midnight on every device, the phone's notification, the PC and the web page alike, and rings again from 0:00 by itself; the 알람 window and the phone's sheet show the bar "모든 알람이 꺼져 있어요 · 1/4 (월) 07:30부터 울려요" (the first ring after it) with 다시 켜기, and the card after it has 되돌리기. **잠결 끄기 방지** (Sleep-proof; a switch on each alarm, not on timers, off unless you turn it on) is for an alarm a half-awake hand must not end: it rings as a hard alarm (five sums on the phone and on the PC), has no 다시 알림, and about 5 minutes after you stop it a card asks "일어났어요?"; press 깼어요, or it rings again 7 minutes after the stop (at most three checks). From 8 hours before it rings (and while it rings or a check waits) turning it off, leaving a ring out, changing its time or days and deleting it need the sums on the phone; the PC and the web page only say so. 오늘 끄기 and 모든 알람 끄기 pressed less than 8 hours before it do not silence it, and the 알람 module cannot be switched off while it is locked. The phone also has 비상 해제 (hold it 30 seconds) for when the sums cannot be done. It cannot stop a ring from being lost to a phone that is powered off, force-stopped, signed out or uninstalled, or to a do-not-disturb mode set to total silence. `alarm_slide` (default on; 모듈 menu → 알람 밀어서 끄기 switches it) turns a ringing alarm off by sliding "밀어서 끄기" (on the PC the ring has its own small window; Enter or Space held 0.6 s does it too); off = the old 끄기 button. The phone's alarms ring after a restart even before you unlock it. **On the PC an alarm keeps ringing after Aimon is closed:** quitting Aimon leaves `Aimon.exe --alarms` running with only a tray icon (the next time, 아이몬 켜기, 알람도 끄기), and Windows' Task Scheduler starts it at sign-in and a little before each alarm (so a crash costs only a ring that was going at that moment) (a task "Aimon alarms", no admin; 알람도 끄기 removes it). A PC that is shut down or signed out rings nothing. `alarm_wake` (default off, PC only) wakes a sleeping PC for one | Nothing rings and the bubble has no 알람. Every alarm is kept |
| Vim (`vim`) | The keyboard mouse: everything in [Keys](#keys), [Text shortcuts](#text-shortcuts), the hidden pointer, the touchpad and CapsLock handling, the touchscreen-top block | Every key reaches the apps as if Vim were paused, the pause, quit, touchpad and hint hotkeys do nothing, the pointer shows, the touchpad and CapsLock are left alone. Private device settings hide Vim's items |
| 키보드 잠금 (`lock`) | The keyboard lock: `Ctrl+Alt+L` (`lock_hotkey`) or the private PC settings' Lock keyboard item ignores every key until it is pressed again; PC only | The hotkey reaches the apps like any key and nothing can lock the keyboard; switching it off while locked unlocks at once. It works whether Vim is on, paused or off |
| 날씨 기분 (`weather`) | Open-Meteo weather (free, no key) for the city you type on the web page (no automatic location; the city name goes to Open-Meteo, not your position): in the rain she washes, loafs and naps more and roams less, on a clear day she walks and dashes more (the clips she already has); `weather_line` (default on) puts a small weather line at the right of the bubble's 바로가기 title; PC and phone | No weather read; her choices are as before |
| 알림 보기 (`notif`) | The phone's notifications as a card beside her on the PC for 8 seconds (app, title, the start of the text). On the phone, 아이몬 메뉴 → 모듈 → 알림 보기 first shows what is read and where it goes, then Android's notification access screen, then the apps to send: only the apps chosen there (none chosen: nothing). Ongoing notifications (music, downloads), Aimon's own, secret ones and what the lock screen hides are never sent. Passes through the Aimon relay unencrypted for up to a minute | Nothing is read or sent |
| 폰 찾기 (`find`) | While a phone of the account is online the PC's bubble has 폰 찾기: the phone rings up to 30 seconds on the alarm stream at full volume (restored after), also on silent, with vibration and a heads-up notification whose 찾았어요 button (or a tap on her) stops it | No bubble item; the phone ignores the signal |
| 폰 배터리 (`battery`) | The phone publishes its battery % and whether it charges (a change of 5 points or plugging, at most every 5 minutes); the PC shows it in the account window's device list and the web page's device list, and one card at 15 % or less unplugged | Nothing is published or shown |
| 화면 보내기 (`snap`) | PC only: `Alt+Shift+S` (`snap_hotkey`) starts Windows' snipping tool; the snip is saved as a PNG and goes to the phone as a file, the pet carrying it as she carries any parcel | The hotkey reaches the apps |
| 바로가기 추천 (`shortcut_tips`, default on; PC only) | Once a week at most a card asks "<앱>을(를) 바로가기에 넣을까요?" for an app you used on 5 of the last 7 days that is not among your shortcuts: **넣기** puts it in the first free slot, **괜찮아요** never asks about that app again. Shortcuts are web addresses (or Claude), so only apps that have one are counted (Slack, Discord, Spotify, Notion, Telegram, Teams, Outlook, Word, Excel, PowerPoint, VS Code, Figma, Zoom, WhatsApp, ChatGPT, Claude), by exe file name and once a day; the count stays in `Aimon.apps` beside your settings file and is never sent anywhere | No app is counted; no card |
| 화면 녹화 (`record`) | [Screen recording](#screen-recording) with `Ctrl+Alt+R` or the bubble's 화면 녹화, and [Screen capture](#screen-capture) with `Ctrl+Alt+S` (the menu's 4 캡처); on the phone the bubble's 화면 녹화 opens a menu in the PC's order: the recording first (the whole screen, or only 아이몬 on green; the phone's own sound with `record_audio` and your microphone with `record_mic`; MP4 in Movies/Aimon), then **캡처**, then **음성만** (only sound, an .m4a in Music/Aimon) (the snipping tool: a frozen picture of the screen, **사각형** with adjustable corners, **자유형** lasso with the outside transparent, or **전체 화면**; there are no windows on a phone; the result is on the clipboard as an image, in Pictures/Aimon when `snip_save` is on, with a notification for 공유 and 열기; a protected screen comes out black and is told, not saved; the picture is taken with no question when the 이 페이지 추가 accessibility service is on (Android 11+), else after Android's capture consent) | The hotkey reaches the apps; the bubble has no 화면 녹화; nothing records |

Tailmon herself, Shift twice for the shortcuts bubble, and scheduled shutdown are not modules: they always run. The
switches live in `[modules]` of `Aimon.ini` too (`note = 1`, `note_cal = 1` (the 달력 tab; `note = 0` hides it too), `shortcuts = 1`, `alarm = 1`, `alarm_wake = 0`, `alarm_slide = 1`, `vim = 1`, `lock = 1`, `record = 1`, `shortcut_tips = 1`, `weather = 0`, `weather_line = 1`, `clip = 0`, `clip_hotkey = none`, `clip_link = 1`, `notif = 0`, `find = 0`, `battery = 0`, `snap = 0`, `snap_hotkey = Alt+Shift+S`; the city is the account's, kept in `weather_city`); a settings file from before 2026-12-02
gets the section the first time one is switched.

## Species ideas

The web page's 아이디어 tab: a small 내 닉네임 card at the top names the account's ideas (the nickname is all anyone else ever sees; never the address).
A signed-in user sends a species idea (name, short description, temperament, up to 3 reference images); it is private until
Kim approves it, then it is listed publicly with a report button (3 accounts hide it). An idea never becomes a playable pet by itself.
The admin marks one approved idea a month as **이달의 아이디어** (everyone sees the month's pick) and gets a ready-to-paste English brief for ChatGPT
(the idea, the art rules, the nickname for credit); a species made from it may carry `credit` (the nickname) in its `species.json`, shown in the pet's info on the web page.
Details, limits and privacy: docs/SERVER.md "Species ideas".

## 메모 and 아이몬 플러스

**달력** (web page: the third tab of the 메모 card, after 할 일 and 메모장; shown while 모듈 → 메모 → 달력 탭 사용 is on, `note_cal`, default on): a month (Sunday first; arrows, PgUp / PgDn for the month, Home for today) with a dot on each day that has something, and the picked day's list under it: events, then the to-dos due that day (tick them there). One line adds an event, read on the server ("내일 3시 치과", "매주 월요일 10시 스탠드업"), the day picked on the grid being "today" for it; the row shows at once and goes back with the text when the server refuses. The pencil opens title, day, 종일, time, length, repeat, reminder, note and colour, with 저장 and 취소 kept on screen (on the phone too); another event, day, month or tab saves a changed event first, one with no title stays open, and only 취소 or Esc (the phone: 취소) drops the change; a delete can be undone for 6 s and a repeat asks 이 날만 or 모두. The calendar is Aimon's own: it is not connected to Google Calendar. The PC and the phone have the same tab; details: docs/SERVER.md "달력". On the PC a reminder (the event's reminder time, 3 days ahead at most) shows as her card with the title, the time and **열기**, which opens the 메모 panel on the 달력 tab at that day; one card per event and start, kept across a restart; off with 메모 or 달력 탭 off.

**아이몬 플러스** (설정): for now granted by the admin only (no purchase while payments are off): files up to 1 GB instead of 50 MB. It never touches PvP or coins.
Time shown while the server cannot be reached is kept (at most 24 hours, also across a restart) and sent with the next renew; the server still credits only the time that really passed, at most 1 exp a minute.
The PC's **달력** tab (the third tab of the 메모 panel, after 할 일 and 메모장, beside them while `note_cal` is on; `Ctrl+Tab` / `Ctrl+PgUp` / `Ctrl+PgDn` switch tabs): a Sunday-first month with a dot on each day that has something, the day's events and the to-dos due that day under it. `←` `→` move a day, `↑` `↓` a week, `PgUp` `PgDn` a month, `Home` today; `Enter`, `F2` or `Tab` opens the add field: type one line ("내일 3시 치과", "매주 월 9시 회의") and Enter adds it, nothing is saved until you press it. A row opens an editor under it (title, time, length, repeat, reminder, colour, note) with 삭제, 취소 and 저장 held at the panel's bottom; another row, day or tab, or closing the panel, saves a changed event first, and 취소 or Esc drops the change; delete asks 이 날만 / 모두 for a repeat and `Ctrl+Z` takes the last delete back for 6 s. A change shows at once and is sent in the background; with no connection it is taken back and your text stays (the calendar has no offline queue, the server alone decides repeats).
The PC's 메모 panel and the Keep-like parts (a server that answers `feat` 2 or more; against an older one none of this shows): the **⋯** button of a note (or a right click, or the menu key) opens a menu with 12 named colours (a coloured note is a tinted card), **고정** (the pinned notes lead their list under **고정됨**; a pinned note goes last among the pinned, an unpinned one first among the others), **보관** (out of the list into the **보관함**, 6 s to undo; the archive button in the head opens it, newest first, with **복원** and delete), **Keep으로 보내기** (copies the note's text and opens keep.new to paste it) and delete. A line starting `[ ] ` or `[x] ` is a checklist item: its box ticks on a click (the text is saved like an edit), a ticked one is struck through and the note says `2/4 완료`; the composer's checklist button puts a box on the line (or every selected line), Enter on a checklist line goes on to the next box and on an empty one ends the list. `#word` in a note is a label, drawn in the accent; a strip of chips under the head (**모두** and one per label) shows only the notes with that label, and scrolls sideways when it is long. Everything is checked by `tools/notes_preview.exe` (layout trace and clicks/keys, ko/en/ja) and `make notes-data-test`.

The phone's **달력** tab (the third tab of 메모 while the 달력 module switch is on): a month with a dot on each day that has something (Sunday first), ‹ › and 오늘; tap a day to see its events and the to-dos with a time on it, type one line ("내일 3시 치과", "매주 월요일 9시 회의") to add an event, tap an event to change its time, length, repeat, reminder, note or colour under it, delete it (실행 취소 for 6 seconds; a repeat asks 이 날만 or 모두). Without a connection it shows the reason and keeps what you typed. An event's **알림** (10 min before by default; up to 4 weeks) rings as a notification even with Aimon closed and the pet off (an exact alarm; tap opens the 달력 tab on that day); when she is up she shows her card too. The reminders stop with the 메모 or 달력 module.

Details: docs/SERVER.md "메모 and 아이몬 플러스".

## Languages

Aimon speaks Korean (the default), English and Japanese on the PC, the phone and the web page. Settings → 언어 (Aimon menu, the same
account setting for every device): Auto follows each device's own language (Windows display language, Android language, the browser),
or pick 한국어, English or 日本語. The bubble, the tray menu, cards, balloons and dialogs, the app, the web page, the server's messages and
the sign-in page follow it. English and Japanese texts are machine translations pending review; the glossary, how to fix a text and
what stays untranslated: [docs/I18N.md](docs/I18N.md).

On the PC the language is also `[secretary] lang = auto | ko | en | ja` in `Aimon.ini` (synced with the account's setting like `accent`).

## Screen recording

`Ctrl+Alt+R` (`record_hotkey`, change it on the web page or in `Aimon.ini`) starts a recording; press it again, or
click the red **● REC** label at the top of the screen, to stop and save. With `record_mode = ask` (the default)
a small menu asks what to record (keys `1` `2` `3`, `4` is the capture, `5` the voice alone):

1. **화면**: the monitor under the pointer, everything on it, Tailmon included.
2. **창**: the window that was in front when you pressed the hotkey, alone. The video keeps the window's size from
   the start (a window that grows is cut, one that shrinks gets black edges); minimised, the last picture stays;
   closed, the recording ends and is saved. Tailmon is left out of it. While the window is in front it is cut out
   of the screen image (smooth at 30 or 60 fps); behind other windows it is drawn alone (`PrintWindow`, fewer
   frames for a large window).
3. **Aimon만**: only Tailmon, on the monitor she is on, over chroma green (`#00FF00`), for keying her out in a video
   editor. Her own pictures are recorded, so nothing behind her shows.
5. **음성만**: no picture, only sound, an AAC `.m4a` (`Aimon <date> <time> 음성.m4a`): your microphone and the PC's sound
   as set below; with both switched off it does not start and a notice says to turn one on.

The video is an H.264 MP4 (`record_fps` frames a second, default 30, up to 60) with the sound the PC plays
(`record_audio = 1`, AAC) and your microphone (`record_mic = 1`; 모듈 → 화면 녹화 on the web page, or the PC's private
menu 모듈 → 녹화에 마이크 넣기), saved as `Videos\Aimon\Aimon <date> <time> <화면|창|Aimon>.mp4`
(`record_folder` for another folder). A balloon names the file when it is saved; click it to open the folder. The
pointer is drawn into screen and window videos (`record_cursor = 0` leaves it out). The REC label itself never
appears in the video (Windows 10 2004 and later). The same choices are under **화면 녹화** in the PC’s private web settings, which can start and stop a recording remotely.

How it records: the screen through DXGI Desktop Duplication (about 2-6 ms a 1080p frame; GDI took 20-25 ms, which
stuttered below 30 fps), falling back to GDI where duplication is unavailable; Media Foundation's H.264 encoder
(the graphics card's when there is one) and AAC encoder; the sound through WASAPI loopback of the default output
device. A recording starts 0.4-1 s after the hotkey while the encoder and the sound devices open.
The sound is one timeline: the first frame's clock stamps every sound packet, a silence (nothing plays) or a gap the
device reports is filled with exact zeros, a microphone whose clock drifts from the PC's is corrected one sample at a
time once it is 5 ms off (the video and the voice stay within one frame over an hour), and the mix has a soft limiter so
voice over loud music never clips. The microphone is the one Windows uses by default (`record_mic_device` in `[modules]`
of `Aimon.ini` picks another by a part of its name; it is this PC's own setting, never synced); `record_mic_gain`
(-12 to +24 dB, default 0) sets how loud it is in the mix, `record_tracks = split` writes the PC's sound and the microphone as
two audio tracks of one MP4 (a video editor can mix them; `mix` is one track, the default), and `record_audio_kbps`
(96, 128, 192, 256, 320; default 192) sets the AAC rate. The PC's AAC encoder stops at 192, so 256 and 320 record at 192
here (the phone uses them all); noise suppression (`record_mic_ns`) is the phone's only. A microphone that cannot open
(blocked in Windows' privacy settings, unplugged) leaves the recording as before and the balloon adds 마이크 없음. Windows N editions
without the Media Feature Pack cannot record (the balloon says so). Sound in a format the AAC encoder does not take
(other than 44.1 or 48 kHz) is left out and the video still records. Larger than 3840 x 2160 sources are scaled down.

## Screen capture

`Ctrl+Alt+S` (`snip_hotkey`, a module key of 화면 녹화: it needs the `record` module on, works while Vim is off or paused; also the
**캡처** row of the recording menu (key `4`) and of the tray's 화면 녹화 submenu) takes a picture of the screen. The whole desktop
(every monitor) freezes first and dims under one overlay, with a small toolbar at the top centre of the monitor the pointer is on:

1. **사각형**: drag a rectangle (a live size label follows it).
2. **자유형**: draw a loop around what you want; it closes when you let go. Outside the loop is transparent in the PNG and white in the pasted bitmap.
3. **창**: the window under the pointer lights up; click it to take that window alone (its whole content, even where another window covers it; a window that cannot be read is cut from the frozen screen instead).
4. **전체 화면**: click or Enter takes the monitor under the pointer; hold Shift to take every monitor.

Keys `1`-`4` (or the toolbar) switch the tool; it opens in `snip_mode` (`rect`, `free`, `window` or `screen`). The picture goes to the
clipboard (bitmap and PNG: `Ctrl+V` pastes it; a busy clipboard is retried for up to two seconds) and, with `snip_save = 1` (the default), to `Pictures\Aimon\Aimon <date> <time>.png`.
Her card says 캡처했어요 · Ctrl+V로 붙여넣어요 with **열기** and **폴더** (**폰으로 보내기** and **열기** when 화면 보내기 is on and a phone is
paired); with no pet on the screen a balloon says it. The overlay never holds the screen: **Esc**, a right click, clicking another
window, a lock, a display change or two minutes without input close it, and the hotkey again closes it too. The phone has the same
tool in the bubble's 화면 녹화 menu (rectangle, freeform, whole screen; no window). `snip_hotkey`, `snip_mode` and `snip_save` are
set on the web page's 화면 녹화 card and shared by every PC and phone of the account.

## Text shortcuts

Text shortcuts type a saved text from a short abbreviation. Hold `Alt`, type
the abbreviation, and release `Alt`: the text is pasted into the focused
window. For example, with `reor` set to `다시 주문하시겠습니까?`, holding Alt
and typing `reor` types `다시 주문하시겠습니까?` when Alt is released. Any
text works, including Korean and other non-Latin scripts, and several lines.

- Abbreviations are 1-31 letters (`a`-`z`, not case sensitive) or digits.
- While Alt is held, `Backspace` removes the last typed letter and `Esc` (or
  any key that is not a letter or digit) cancels; nothing is typed then.
- A shortcut only starts when its first letter is not already an Alt key of
  vim mouse: `Alt+F` (hints), `Alt+p` (pause) and the Alt scroll keys
  (`h j k l u d g`) keep their meaning, so abbreviations should not start
  with those letters. Letters
  after the first can be anything.
- Alt plus a letter that starts no abbreviation reaches the app as usual (menu
  accelerators keep working).

Manage them from the private PC settings: **Text shortcuts...** opens a window that lists
them. Select one to edit it, fill in the abbreviation and the text, then press
**Add / Update** (Enter) to save it, **Delete** to remove the selected one, or
**New** to clear the fields. Changes apply at once.

**Export...** saves all shortcuts to a text file, and **Import...** adds the
shortcuts from such a file, e.g. to move them to another PC or share them with
a team. The file uses the same `abbreviation = text` lines as `Aimon.ini` and can
be edited in any text editor; a whole `Aimon.ini` can be imported too (only its
`[shortcuts]` section is read). When imported abbreviations already exist,
you choose whether the imported ones replace them.

They are stored in the `[shortcuts]` section of `Aimon.ini`, one per line, so
they can also be edited by hand:

```ini
[shortcuts]
reor = 다시 주문하시겠습니까?
addr = 123 Main Street\nSpringfield
```

In the text, `\n` is a new line, `\t` is a tab, `\s` is a space (needed only
for a leading or trailing space) and `\\` is a backslash. The editor window
rewrites only the `[shortcuts]` section and keeps the rest of the file as it is.

The text goes in through the clipboard (`Ctrl+V`), which works in browser
address bars, web editors and with the Korean IME. What was on the clipboard
is put back right after, and the shortcut's text is kept out of the clipboard
history. For an app that blocks pasting, set `shortcut_method = type` in
`[general]` to type the text key by key instead.

## Scheduled shutdown

The private PC settings’ **Schedule shutdown** turns the computer off later: **In 15
minutes**, **In 30 minutes**, **In 1 hour**, **In 2 hours**, or **At a time or
after...**, where you type a time such as `23:30` (today, or tomorrow once it
has passed) or how long to wait: `90` (minutes), `45m`, `2h` or `1h30`. A
balloon confirms it, and until then the menu item reads "Shutdown at 23:30"
and the tray icon's tooltip says so too. Choosing again replaces it; **Cancel
shutdown at ...** in the same menu cancels it.

To shut down every day, set `shutdown_at = 23:30` in the `[general]` section
of `Aimon.ini`. Cancelling from the private PC settings then skips that day only, and a
shutdown chosen in the private PC settings that comes later than the next day's
replaces it (cancelling that one gives the day back).

A minute before (`shutdown_warning`), a countdown window opens on top:

- **Cancel** (or `Esc`, `Enter`, or closing the window) keeps the computer on.
- **10 more minutes** postpones it.
- **Shut down now** shuts down at once. It can only be clicked, and only from
  a second after the window opens, so keys typed or a click made into the
  window by surprise never shut the computer down.

Then Windows shuts down and turns the computer off (a full shutdown, like
`shutdown /s`). Apps that do not respond are closed; an app with unsaved work
may ask to save it, which holds the shutdown up until someone answers. Set
`shutdown_force = 1` to close such apps anyway (their unsaved work is lost).

- If the computer was asleep at that time and wakes more than 5 minutes
  later, the shutdown is skipped and a balloon says so, instead of turning the
  computer off the moment someone wakes it. Woken sooner, it counts down in
  full first.
- A shutdown chosen in the private PC settings is kept only while vim mouse runs:
  quitting or updating vim mouse cancels it. `shutdown_at` applies whenever
  vim mouse runs (see "Start with Windows").

## Desktop secretary

`Aimon.exe` includes Tailmon's eight pose sheets, prepared in-between frames,
and 24 extra idle animations. Open an [animation PNG](assets/tailmon/animations)
in a browser to preview it. Idle clips have 33 to 39 frames, with GPT Image
drawings for the entry, middle, recovery, and the fast steps between them.
The [key-frame sheets](assets/tailmon/keyframes),
[bridge sheets](assets/tailmon/bridges),
[quarter poses](assets/tailmon/quarters),
[additional in-betweens](assets/tailmon/details), and
[frames for steady playback](assets/tailmon/pacing) hold the source artwork.
Tailmon behaves like a cat with moods. Energy drains while she is awake and
returns while she sleeps; urges to play, groom and explore build up and fade
as she acts on them. She is livelier around dawn and dusk and drowsier in
the afternoon and the small hours. Her actions follow each other the way a
cat's do: she stretches on waking and then yawns or washes, kneads or wraps
her tail before lying down, and may shake her head after scratching or being
carried. A pointer darting near her makes her watch it and, when she is
playful, crouch, wiggle her hindquarters and pounce. She may chatter at a
pointer above her. A pointer resting nearby gets a slow blink or a roll.
When you go away she settles and sleeps: five minutes without input, a locked session or the display going off (the phone: its screen off for a while) is away, and she lies down and sleeps until you are back. The first input, the unlock or the screen turning on wakes her and she greets you once with her happy reaction. With more than one monitor and roaming on, she sometimes walks to the edge of her screen that has another beside it and teleports in at that screen's near edge (**이동 멈춤** stops it; the bubble's **다음 화면** stays).
She can pivot while seated to face a pointer behind her, or walk up to one
that has rested a while, stop short and rub her cheek. Looking,
sniffing and grooming stay more common than hops and tricks. A stretch or
wash takes about three seconds, while a pounce takes under two. Any of the
200 drawn [transitions](assets/tailmon/handoffs) can carry one action
straight into a fitting next one (a hunt or a fright up to three actions,
anything else two), then Tailmon settles. Each drawing holds for a whole
number of display refreshes.
A fresh settings file enables
Tailmon and its animation and assigns Claude to slot 1. For an existing settings file,
set `enabled = 1` under `[secretary]` and leave `image`, `sprite_sheet`, and
any extra sheet paths blank to use all the bundled poses. Add personal links
to numbered slots in your own settings file.

The secretary stays on top of other windows. A maximized Chrome or Edge
window that has made itself always-on-top (Chrome does) becomes an ordinary
window again, so it can no longer cover the secretary. Other always-on-top
windows and click-through overlays such as Chrome's "Loading..." / link status
bubble are passed at once. Menus, dropdowns and the taskbar are left above it.

The secretary remembers where you drop it. With a movement sheet, it wanders
between resting spots at different speeds. Paw movement follows the distance
traveled as the cat accelerates or slows down, and some walks stop when you reach for it. It
also explores now and then — a short walk that ends by looking around the new spot — and
has the odd playful scamper, and she plays with the pointer as above; set
`play = 0` to turn those extras off. Click
the character to open the speech bubble, or right-click it for summon, Aimon menu and quit. Tapping Shift twice also opens the bubble (and closes it again), in a
text field too. Each tap is Shift alone, and the second comes within 0.4 s, so
typing capitals never triggers it. Set
`shift_tap = 0` to turn this off. Drag the picture with the mouse or with mouse mode's left button (`a`
held down, or `v` to grab and release). The grabbed pose keeps the character
at its idle size. Click hints (`Alt+F` by default) leave her and the summon orb unlabelled (Shift twice calls her).
Use `1`–`9` for the first nine shortcuts. The bubble has the web page's look and follows Windows'
app colour mode (light or dark): a card with a curved tail pointing at her, a letter avatar per shortcut (the web
editor's colours), a keycap with the number of keys 1–9, and it pops out of the tail and shrinks back into it. The
item under the mouse lights up; a press shows until the release and opens the item only when released over it. The
bubble shows eight rows at a time; a longer list scrolls with the mouse wheel, a finger or pen drag (a
flick glides on), or the arrow, `Page Up/Down`, `Home` and `End` keys, with a slim bar at the right and fading edges
where rows go on. `Tab` and `Shift+Tab` move the focus ring (shown only after a key, as on the web page; Shift twice
opens the bubble with it on the first item) through every shortcut and button (the list follows it). `Enter` or
`Space` opens the highlighted item (with nothing highlighted, the first press only shows the focus), and `Esc`
closes the bubble (first its row menu, then what you typed). With no shortcuts yet, **바로가기 편집** is the accent button.

**The bubble's extras (PC).** Each row shows its own icon: Claude's from Windows, a web shortcut's favicon (fetched like the web editor's, saved in `%APPDATA%\Aimon\icons`, never on the UI thread); the letter avatar stays until it is there or when there is none. **Type to filter**: letters (Korean too) narrow the rows by label, shown in the header; `1`–`9` still open the rows numbered so, a letter you gave a button in 말풍선 구성 presses it when it is the first key typed, `Backspace` edits, `Esc` clears the filter first and then closes; the list keeps its size. Rows are ordered **pinned first, then by folder, then in the web editor's order** (one order on the PC, the phone and the web page, programs and apps among the web shortcuts; a row's number is its place in that list, renumbered at every change, no gaps; a pin mark; the pin is toggled in the row's menu or on the web editor; use counts are still kept per slot and synced in the `slots` document but do not reorder the list). **Right-click a row, hold it for half a second (or press the menu key)** for an inline menu: **편집** (opens the web editor at that shortcut), **고정** / **고정 해제**, **삭제** (with **실행 취소** for eight seconds). **Drag a row to change the order**: press it and move the mouse (a finger or a pen: hold it half a second, then move; the menu gives way) and it lifts out of the list; the rows it passes slide aside, a long list scrolls when you hold it near the top or bottom edge, and where you let go it stays, on every PC and phone and in the web editor (the numbers follow the new order, so the keys 1–9 do too; a program or a shortcut past the first thirty drags like any other row). Pinned rows move among the pinned ones and the others among the others, inside their folder; while letters are typed the rows do not move (the mouse scrolls the list then). `Esc` puts a carried row back; **Alt+Up / Alt+Down** move the highlighted row one place. **The buttons move the same
way**: press one and move the mouse (a finger or a pen: hold it half a second) and it lifts out of the grid, the buttons it
passes slide aside, and where you let go it stays, on every PC and phone (the account's 말풍선 구성; **Alt+Left /
Alt+Right** move the highlighted button one place, **Alt+Up / Alt+Down** one row). **아이몬 메뉴** and **아이몬 종료**
never move: they stay the last two. A row of quick settings sits under the list: **자유 이동** and **놀이** as switch chips and her **크기** as a five-step control (the size stays this PC's own, as in the tray). Settings shared with the phone through the account (아이몬 메뉴 → 설정 → 아이몬 or `Aimon.ini` `[secretary]`): `sound` (soft open / close / tap sounds, generated tones, off by default), `accent` (0 teal, 1 blue, 2 violet, 3 pink, 4 orange, 5 green; the web page uses it too) and `text_size` (0, 1, 2 = 100, 115, 130 %). **On the phone** the same bubble has the same extras (favicons, search above eight shortcuts, long-press a row for 편집 / 고정 / 삭제 with 실행 취소 or long-press it and move it to a new place, long-press a button and
move it to a new place, the quick settings, tones, accent and text size from the account); dropping a link and the card menus are PC-only. **Click hints** (`Alt+F`) label the open bubble's rows, the row menu, the quick settings, the buttons and 실행 취소 too. **Drop a link on her** (from the address bar, a link, or an internet shortcut file) to add it to the first free slot; files are not shortcuts, so they get a note. The tray menu and the screen recorder's choice menu are drawn as the same kind of card (hover, press and keyboard focus, submenus as a second card; Esc, an outside click or another window closes it). The bubble's own animations stop while Windows' animation effects are off, and while Windows' High Contrast is on it draws in the system colours with outlines. Aimon's right-click and tray menus
follow Windows' dark or light mode too (Windows 10 1903 and later). `F11` leaves
full screen in Claude.

The bubble can add the page you are on as a shortcut, edit the shortcuts (**바로가기 편집** opens 아이몬 메뉴 → 모듈 → 바로가기), pause or resume roaming, start or stop a screen recording, open 아이몬 메뉴, or quit (the account window is the tray's 아이몬 계정).
**이 페이지 추가** (add this page) appears when Chrome or
Edge was in front and a slot is free: the page's address and the start of its
title go into the first free slot. With more than one monitor, **다음 화면**
moves the secretary to the next one. **화면 녹화** / **녹화 중지** shows while the 화면 녹화 module is on (the same as its
hotkey). The web page also has an undo toast for shortcut,
module and pet changes. Every card beside her closes by itself: a note after 8 seconds, a card with a button (a schedule alert, a received file) after 20; the time stops while the pointer is over the card (on the phone a touch starts it again), and a thin line along its bottom edge shows what is left. **밥 주기** gives the active Aimon one 밥 from the shop's stock (a balloon says what happened; it counts toward
a degenerated Aimon's recovery). **파일 보내기** (PC; shown while she is on this PC and you are signed in) sends files (up to 10, 50 MB each; 1 GB each with 아이몬 플러스) to another device of the account: pick them in the file dialog, or drop them on her. They go into her bag: she puts her satchel on and stays, wearing it. Summon her on another device (its summon icon, the tray, the web page) and she arrives there still wearing it, puts the bag down, and the files are there; the first other device she is summoned to gets them. **파일 보내기** always asks first (PC and phone): **파일 고르기** or **클립보드 보내기**, and with files in the bag **파일 더 담기**, **클립보드 보내기** or **가방 비우기**. **클립보드 보내기** is part of 파일 보내기, not a module (since 2026-12-14): it sends what you copied to the other device, only when you ask (that item, `clip_hotkey` on the PC (default none; Ctrl, Alt or Win must be in it), the phone's Share → 클립보드로 보내기; Android 10+ lets only an app in front read the clipboard, so a transparent window opens for a moment). Text up to 400 bytes goes by the relay (unencrypted there for up to a minute), longer text or a picture as a file; the other device puts it into its clipboard and a card says 클립보드에 넣었어요 with the first 40 characters. A text that is one http(s) address opens in the default browser at once on the PC (`clip_link`, 링크는 바로 열기, default on); on the phone the card has an 열기 button. Its two settings are on the web page's 설정 → 아이몬 → 파일 보내기. Nothing is sent on every copy. The bag holds 12 files, and one that nobody took in a day is gone. Only Nyamo has a drawn bag; another Aimon hops when the files go in and when they come out. The bytes go through Aimon's own server, never through Apps Script, and are deleted as soon as the other device has saved them. A PC saves what it receives in `Downloads\Aimon` (never overwriting a file, never opening it) and a card beside her says it arrived, with **폴더에서 보기** (a tray balloon when she is elsewhere). **메모** (PC and phone; signed in) keeps two lists, tabs at the top: **할 일** (to-dos of up to 10,000 characters, as long as a 메모장 note, each with a time if you like, ticked off when done) and **메모장** (notes to keep, up to 10,000 characters, no time, never ticked; a note is bounded only by the account's notes space, which says so when it is full and keeps your text); 50 of each. The PC opens a notes panel beside her in the bubble's look (the same lists and composer as the phone, below; it takes the keyboard like a menu and closes with Esc, its × or a second 메모; a click on another window leaves it open and on top, with what you typed and the caret; the caret waits in the text field, so you can type at once; Enter adds a note and keeps the panel open for the next,
**Ctrl+Enter** adds it and closes the panel, Shift+Enter breaks the line; **what you type is kept as a draft** (written to the notes file 500 ms after the last key, with an edit you had not saved) and is back in the field after closing the panel, a restart or a crash, and **on your other devices**: the draft goes to the account and appears in an empty field there (never over text typed there; sending it clears it); to write by voice press **Win+H** (Windows'
voice typing; the field's placeholder says so); while it has the caret the text field spreads to about half the panel (back to a few lines when you leave it; the phone's sheet does the same above the keyboard) and a long text scrolls with the wheel or its scrollbar; Up from its first line walks the notes with Enter to change one, Space to tick it, Delete to delete it and **Alt+Up / Alt+Down to move it** (the note being changed scrolls into view; changing another note, 보관 or switching the list saves it first, Esc drops the change); **Tab from the field selects the first note, Shift+Tab the last** (then Tab the next, Shift+Tab the previous; after the last note the time chips, then the field; before the first the field; Esc returns to the field; never while the Korean IME is composing; the web page does the same, and past its list Tab goes on to the time, mic and 추가 buttons); **Ctrl+Tab** (or Ctrl+PgUp / PgDn) switches the list; 시간 선택 opens a sheet over the list as a phone's date and time inputs do: the month first (today ringed, earlier days faint; ‹ › or PgUp / PgDn for the month, arrows for the day), then a clock dial for the hour (1-12 outside, 13-24 inside) and the minutes (a label every 5, a drag gives any minute; Up / Down step them, Shift by one); the day and the two numbers at its top switch between them, Tab too, and 확인 or Enter takes it; a time already past is refused with a line, not moved to tomorrow; a time can still be typed: "15:30" (the next 15:30, or that time on a day picked on the sheet) or "30분 뒤"; the calendar button at the top of 할 일 shows the month with a dot on each day that has an open to-do and lists the picked day's to-dos (a to-do with no time is not on it), and a new one written there for a later day gets its 9:00; the web page's 메모 card has the same calendar button and view, and refuses a past time too); the phone opens a notes sheet from the bottom of the screen in the bubble's colours: the tabs, the list (tap the circle to tick one off or open it again; tap a note to change its text or time, or delete it, with 실행 취소 for 5 seconds; the note being changed stays whole in view above the keyboard, and another note, its own row again, a tab, 보관함, Back or 닫기 saves the change: only 취소 drops it) and, at the bottom as in a chat, the text with time chips in 할 일 (알림 없음, 30분 뒤, 1시간 뒤, 3시간 뒤, 내일 아침 9시, 시간 선택) and a send button; the sheet stays open for the next note and when you tap beside it (닫기, Back or a drag down closes it), and what you typed and did not send is still there next time, and so is a change to a note you left unsaved when you went
to another app. In 할 일 the keyboard's **Send** key adds the note (in 메모장 Enter is a new line and the send button adds
it); the **🎤** button beside the text writes what you say (the phone's speech recognizer, in Aimon's language) at the
caret. **The order is yours**: a new note goes last, and you drag a note to its place (PC: press and move it; phone: long-press it; web: its handle), the same on every device. A note being changed has **메모장으로** / **할 일로** to move it to the other list. **복사** (PC, phone and web) puts a note's text on the clipboard exactly as stored, checklist lines included (or what the field holds while you are changing it, without saving); a check shows for a moment. The PC has a copy icon on the note under the pointer or with the keyboard focus, left of its menu button, **복사** in the note's menu and `Ctrl+C` on a selected note; the check stays 1.5 s with 복사했어요. The phone has it at the right end of every note, in the 보관함 and under the note being changed; the web page on every note and in the 보관함, and in a note's 고치기 panel (on a page narrower than 600 px an open note has it only there). **Offline it still works**: a note you add, change, tick, move or delete shows at once and is kept on the device (PC `Aimon.notes` next to the settings, phone the app's storage; it survives a restart); it reads 연결되면 저장돼요 (PC's head: 오프라인 · 이 PC에 보관 중) and goes to the server by itself, in order, when the connection is back. Only a change the server refuses (or one that could not go out for 30 days) goes back, and your text returns to the text field with the reason. The notes are the account's, which the 내 아이몬 page of the web page shows too (the tabs, add, tick off, edit, move, reorder, delete, set a time); there a long list stays short: 8 notes, then **n개 더 보기**; a search box from 8 notes (both lists, matches marked); ticked to-dos fold under **완료 n개** with **모두 지우기**; a note longer than 4 lines shows 4 until **전체 보기** (a long to-do is edited in a box of several lines); one pencil per note opens its text, time, **맨 위로**, the other list and delete in a panel that scrolls into view, with **저장** and **취소** kept on screen; another pencil, the same one again, a tab, the search or another page saves a changed note first (one that cannot be saved stays open and says why), and only **취소** or Esc drops the change; if the save fails the typed text is back in that note's panel; a first load that fails offers **다시 불러오기**; the head's **지난 일 n개** jumps to the first late to-do; the composer counts the last 10 places; what you type while a note is being added stays in the field; in 메모장
**Ctrl+Enter** adds; what is typed and not sent is kept in this browser (500 ms after the last key), is in the field again after a reload, and also goes to the account so your other devices show it; a **마이크** button writes what you say (Chrome or Edge; not in the PC's or the phone's app window,
which have Win+H and the phone's own), and adding the note or typing in the field ends it; tick, delete, 맨 위로 and a move to the other list can be undone for 6 s. When a to-do's time comes a card beside her on the device that has her shows it with **완료** and **닫기**, once for all devices. **소환 해제** (PC and phone; while she is on that device) sends her away from every screen: she teleports out, a notice (PC) or a toast (phone) says the summon icon brings her back, and every PC and phone of the account shows its summon icon, as when she is on another device. No device takes her by itself meanwhile (not a key on the PC, not a phone screen turning on, not a restart); a tap on any summon icon (or 소환 on the web page's 내 기기, which says 소환 해제했어요) brings her there. **아이몬 종료** quits Aimon (her farewell first), as the tray's 종료. The buttons sit two to a row with their
labels centred; an odd last one spans the row, so both columns end together. **말풍선 구성** (아이몬 메뉴 → 설정 → 말풍선 구성; the
same on every PC and phone of the account): a switch shows or hides each button and the quick settings row, and the
buttons' handles drag them into another order, with a picture of the bubble on a PC and on a phone beside the list (or
drag a button in the bubble itself, above).
**아이몬 메뉴** and **아이몬 종료** are always the last two and cannot be hidden, so every bubble keeps a way back to the
editor and a way out. A hidden 화면 녹화 still shows as 녹화 중지 while a recording runs, and a hidden 폰 찾기 while the phone
rings. Each button also has a **key** box (PC; click it and press a letter, Backspace clears it), and the bubble sets it too: **right-click a button** (or press the menu key on the highlighted one) and its keycap shows **?** while the footer says *A-Z 키 지정 · Back 지우기 · Esc 취소*; press the letter (a letter another button had moves to this one, and the footer says so for five seconds, as the web page's toast does), Backspace clears it, Esc or a click leaves (the same store, so the web page shows it within seconds). That letter presses the
button when it is the first key typed in the open bubble, and the button shows it as a small keycap. **아이몬 메뉴** has a key box
too (it stays second to last and shown); **아이몬 종료** has none. A letter belongs to one
button (giving it to another takes it from the first), and once something is typed the letters narrow the list as before, so a
word that holds one can still be searched. The phone keeps the letters and ignores them. A layout (or any account setting) changed on the web page reaches an open
bubble within about a second and the bubble redraws itself in place; it no longer closes under your hand (her size or look
changing still closes it). The PC keeps the account's layout as `[secretary] bubble` in `Aimon.ini` (the account's value replaces a local
edit; the format is in `server/Code.js` `BUBBLE_ITEMS_`: `note:m,-feed,edit:e,web:w`, where `web:w` is 아이몬 메뉴's letter). On Android, tapping her opens the same
bubble with the same items (바로가기 편집, 이동 멈춤 / 자유 이동, 화면 녹화 / 녹화 중지, 밥 주기, 아이몬 메뉴,
아이몬 종료, which turns the pet off on the phone); Share → **아이몬 바로가기에 추가** is the phone's
이 페이지 추가 ([docs/ANDROID.md](docs/ANDROID.md)). 폰으로 보내기 and PC로 보내기 left the bubble on 2026-12-03: 소환 on
the other device (its widget, tray or the web page) brings her over. The character reacts to Vim commands such as scrolling, clicks,
hints, and mode changes only when it is sitting free: a command that arrives
while it is walking, grooming, resting or already reacting is dropped, never
played later, and nothing you do cuts an animation short except picking the
character up. It also ignores some commands, more often when they repeat. A
held key keeps the same gesture going. Hints hold the character's position;
grooming, stretching and yawning pause under them and finish afterwards. Vim's pointer movement passes over the
character. Keyboard scrolling and the physical wheel reach the window behind
the character at the pointer's location. The character follows upward and
downward scrolls with different movements. Between larger actions, Tailmon
breathes at a varying pace and mixes in quick and slow blinks, glances,
listening, ear flicks, tail sweeps and head tilts. It chooses between short
and long looks, grooming sessions and stretches. At the end of a stretch it
draws its paws back and settles into the regular sitting pose. Before sleep
it nods, lowers into a loaf, shifts its weight and tucks in. A rest breathes
in the loaf for about 15–90 seconds, sometimes with a wash, before she
gets up or curls up asleep.
Sleep lasts minutes (usually
2–15, sometimes up to 35), with slow breathing and an occasional shift.
Sometimes she covers her eyes with a paw. She may
stretch or groom after waking. Clicks, hints and Vim activity leave it asleep,
and picking it up wakes it.
It waves briefly when you quit Vim from the tray or the quit hotkey.

Open **Edit settings** from private PC settings and add or edit this section in `Aimon.ini`.
To supply custom art, use an absolute path or a path relative to the INI.
PNG transparency works directly. A JPEG can use a flat white background.

`sprite_sheet` loads an animated character from a transparent PNG with four
equal columns and four equal rows. Draw each pose at the same scale and origin
within its cell. Vim gives grounded poses a common floor. Tailmon plays prepared
drawings during and between clips, on the same canvas as its key poses. Custom
artwork uses a short blend at pose changes. The animation draws one frame per
display refresh, just before the screen shows it. Put idle poses (neutral,
breathe, blink, tail flick) in row 1,
bored poses (droop, start yawn, yawn, recover) in row 2, dangling grab poses in
row 3, and click poses (perk up, raise paw, celebrate, settle) in row 4. When
`sprite_sheet` is set, Vim uses it as the artwork. You can also use `image`
by itself for a single picture.

Optional sheets add poses with the same transparent 4×4 layout.

| Setting | Four rows, in order |
|---|---|
| `movement_sheet` | walk, walk variation, trot, settle. Draw the character facing right. |
| `rest_sheet` | doze, curl up asleep, wake and stretch, groom |
| `reaction_sheet` | focus, follow a scroll, startle, wave |
| `walk_detail_sheet` | one 16-frame right-facing walk cycle with alternating, visible front paws |
| `attention_sheet` | one 16-frame seated attention cycle with a common body position |
| `scroll_detail_sheet` | two 8-frame seated cycles, down first and up second |
| `idle_detail_sheet` | eight breathing and blink frames, then eight yawn frames |
| `interaction_detail_sheet` | eight dangling grab frames, then eight click frames |

```ini
[secretary]
enabled = 1
animate = system
sprite_sheet = secretary-poses.png
movement_sheet = secretary-movement.png
rest_sheet = secretary-rest.png
reaction_sheet = secretary-reactions.png
walk_detail_sheet = secretary-walk-detail.png
attention_sheet = secretary-attention.png
idle_detail_sheet = secretary-idle-detail.png
interaction_detail_sheet = secretary-interaction-detail.png
roam = 1
react = 1
play = 1
smooth = 1
shift_tap = 1
size = 3
sync_folder =
1 = Claude | claude
2 = Wiki | https://z-app-514306.web.app/
```

**Shared shortcuts.** Paired Aimon devices share one shortcut list with no limit on how many (since 2026-12-11; before it was 30 slots in an 8,000-character document). On the PC the bubble shows every web shortcut and this PC's programs (up to 300 past the first 30; the first nine open with `1`-`9`; a program is added with the tray's **프로그램 바로가기 추가...**, which picks an `.exe` or `.lnk`, takes its icon and keeps it on the account; a program another PC of yours added asks once before it starts; **이 페이지 추가** has no slot limit); an extra row cannot be dragged on the PC, order it in the web editor; edit the whole list on **아이몬 메뉴 → 모듈 → 바로가기** (the bubble's 바로가기 편집 opens it): a search over name, address and folder (also by the first consonants of a Korean name), kind filters (web, 폰 앱, PC 프로그램: a phone shows web and phone apps, a PC web and PC programs; the other device's items stay on the account and out of sight), nested folders, five sorts (my order, name, most used, recently used, newest), selecting many to move or delete, a trash that keeps what you delete for 30 days, import of a browser's bookmarks file, JSON or CSV with their folders, JSON and CSV export, and a handle to drag the order. An address is up to 4,096 characters and a name 200. A phone app is added on the phone (the Shortcuts screen's **앱 추가**, or the web editor's button inside the app: the installed apps with their icons and a search) and a PC program on the PC, each with its icon; the web page adds web addresses. On the phone the 30 numbered slots are rows 1-30 of the bubble and every other link is an extra row after them (apps first, up to 300; pin, open and delete work on them, drag does not; the web editor shows all). The bubble's **이 페이지 추가** adds the page open in your browser, and the share sheet's Aimon adds a shared page. Android gives an app no other way to read the open page, so it is an opt-in accessibility service (GitHub build only, never in the Google Play build): the first press explains it and opens Android's accessibility screen, 나중에 uses the address you copied for a week. The service is told no event, sees only the browsers it names (Chrome, Samsung Internet, Firefox, Edge, Brave, Opera, DuckDuckGo, Kiwi, Vivaldi, Whale), reads the address bar once per press and keeps and sends nothing but that address. Not run on a real phone yet. A build that still writes only nine slots does not erase 10-30 (documents written by the new builds carry `v: 2`). A PC keeps existing local slots on its first sync and fills empty slots from the account. Later edits, additions and removals sync per slot. An Android phone opens a shortcut in the app that owns its link when one is installed (YouTube, Claude...), bringing it forward, and otherwise in its browser, in the tab that shortcut opened last time instead of a new one.

**Shared pet settings.** `roam`, `play`, `smooth`, `react`, `animate` and `shift_tap` are the same on every device of the Aimon account: a change on one PC or phone (the bubble's 이동 멈춤 / 자유 이동, 아이몬 메뉴 → 설정, or `Aimon.ini`) reaches the others within seconds. A device that signs in to an account takes the account's settings.

**Size.** `size` is 1 to 5: 60, 80, 100 (3, the default), 125 or 150 percent of her normal size, and each PC and phone
keeps its own (a small phone screen and a large monitor want different sizes). Change it on 아이몬 메뉴 → 설정 → **이 PC**
or **이 폰** → 아이몬 크기 (five steps; the page opened from that device), in the PC's 크기 menu, or as `[secretary] size` in
`Aimon.ini`. She grows or shrinks to the new size about her feet with a small bounce under a short white glow (at once
when animation is off or she is not on screen). Her pace and the length of her walks grow and shrink with her, so her
paws stay planted at every size (the phone always did this; the PC since 2026-12-06).

**Typing on the phone.** While the on-screen keyboard is up she shrinks toward her feet and fades away (0.2 s), and
every touch goes through to the app below; when the keyboard goes she comes back with a small bounce (0.36 s). The
summon orb fades out and back the same way. She stays opaque and touchable while you use the phone; a tap outside her only stops her starting a new walk for 30 s. The keyboard and full screen have no card (her fade
shows it); only a tap on her while she is leaving says so in a small card beside her for up to 1.5 s, which goes when she
leaves or the screen turns off. The phone's choosers (화면 녹화, 파일 보내기, the
clock, note and calendar pickers) are Aimon cards in the bubble's colours, as on the PC.

In addition, slots 1-30 are mirrored to `vim mouse shortcuts.ini` in
your Google Drive folder (Drive for desktop: `X:\My Drive`, `X:\내 드라이브` or
`%USERPROFILE%\Google Drive`), so every PC with the same Google account has the
same shortcuts, also after a reinstall or a fresh `Aimon.ini`. The newer of that
file and `Aimon.ini` wins at start; every save writes it. `sync_folder` names
another synced folder (OneDrive, Dropbox); `off` turns it off. The Aimon server works independently of Drive for desktop. The old Apps Script wiki address is read as the
current one. A `Aimon.ini` that still says `key_center = Enter` (the first
default) is read as `0`.

A target is `claude` for the Windows
Claude app or an HTTP(S) URL. A web shortcut switches to the tab of the open
Chrome or Edge that already shows its page, without typing into the browser:
the active tab is recognised by its address, any other tab by the title it had
the last time the shortcut opened it, or by its address when the page has no
title. Otherwise the page opens in a new tab of the open browser. Web shortcuts
maximize the browser window so its tab strip and controls stay visible.
Set `enabled = 0` to hide the secretary. `animate = system` follows Windows'
animation setting. `animate = 0` or `1` overrides it for the secretary.
Set `roam = 0` to keep it in place, or `react = 0` to turn off Vim command reactions.
Set `play = 0` to stop the occasional exploring (a short walk that ends by
looking around), playful scampers, and her play with the pointer (watching,
stalking and pouncing at it, starting when it jumps beside her, turning to
face it and walking up to it); ordinary roaming is unaffected.
An Aimon (Nyamo and the other species) is drawn for every display refresh
(60 a second on a 60 Hz screen) and shown exactly as drawn. While she walks,
the picture moves in fractions of a pixel, so a slow walk glides instead of
stepping. The old Tailmon sheets have fewer drawings: between two of them she
eases from the image on screen into the next at the pace of the motion, and a
clearly different pose appears at once instead of fading in. Set `smooth = 0`
to place her on whole pixels and show each Tailmon drawing as is for its whole
time (12 to 30 drawings a second).

### Tailmon on one device at a time

Tailmon moves among the devices signed in with the same Google account (**Aimon 계정**); there is no other way to link devices, and without a sign-in she does not appear. She is never on two screens: a device shows her only while it holds her, the previous device has teleported her out and released her (or its lease has expired), and the server confirmed its lease in the last minute. A device draws her only after the server's answer gave her to it: never ahead of a claim, never from a parked doc, never while it has no network. **No network** (airplane mode, no signal, Wi-Fi off): no Aimon on that device. One that had her walks her off a few seconds after the network goes (3 s on the phone; the PC notices within about 2 s more), and its summon widget stays on the screen edge with **네트워크 연결 필요**; pressing it (or 이 폰으로 소환 / 이 PC로 소환) says a summon needs a network instead of summoning. When the network is back she returns by herself if she is still that device's, else the widget summons again. The PC claims her on unlock, resume, the display coming back on, or the first input after five minutes idle; the phone on unlock or when the overlay is enabled. A holder that goes away parks her (gives up its lease at once): the PC on sleep, lock or display off, the phone when its screen goes off. She stays drawn on the parked device's dark screen; when it lights again she teleports back in as soon as the server confirms she is still its own; if another device took her meanwhile she stays gone (the summon widget is there instead). A device that could not hear the account in the dark (a PC that slept, a phone in Doze or offline) shows nothing at the wake until the server answers: she teleports in if she is still its, and never appears if another device has her. No exp while parked. A device in use takes a parked or free Aimon at once (the PC on any input, the phone when its screen turns on) and shows her on the server's answer (one round trip, about a fifth of a second). On Android, the **Aimon 소환** home-screen widget (the launcher's widget list) shows her and summons her with a tap. A phone whose screen turns on then takes her at once, and a PC in use takes her as soon as the phone parks; a screen turning on never takes her from a device still in use. **이 PC로 소환** / **이 폰으로 소환** and the web page's **여기로 소환** bring her to a chosen device that is running (the page marks each device 켜짐 or 꺼짐; a phone counts as running while its screen is on); on the PC that already holds her, **이 PC로 소환** brings her back on screen if she is off every monitor. **폰으로 보내기** sends her to the last phone that held her. `cross_device` is no longer read (an old value is ignored). On a touchscreen (Galaxy Book), touch her to open the bubble and drag her with a finger; she is click-through only for the wheel of Vim's scroll keys. [Presence and handoff](docs/tailmon-presence.md)

If Windows loses confirmation that it still holds Nyamo, she hides in place. She reappears there when the server confirms the same ownership.

**Switching is fast** (2026-12-03): when both devices are online, she changes device in well under a second. The Aimon
server answers each call in a second or two from Korea, so the devices also talk through a small relay on the web page's
host: the one that shows her walks off the moment you ask for her somewhere else, and the other shows her right then;
the server's answers only confirm. Putting a device to sleep, locking it or turning its screen off hands her to the one in
use the same way. It changes nothing about the rules: she is still never on two screens, the server still decides who
has her, and without the relay (offline relay, an older app on the other device) switching works as before, in a few
seconds.

**Battery mode** (phone, 설정 → 이 폰 → 배터리 절약 모드, on by default): on battery saver, or under 20 % without a charger, she moves at about 30 frames a second; plugged in she is back to normal; nothing is drawn while the screen is off. **Home-screen widget** (the launcher's widget list, **Aimon 소환**): her picture, name, level and EXP bar and a line for where she is (여기 있어요, 자고 있어요, PC 이름에 있어요); a tap summons her to the phone.

**Summon widget** (2026-12-03): while she is not on this device (another device holds her, she is parked, or nobody
does), a small orb stays on the screen's side edge: a dark glass circle with a violet-to-teal ring and the active
Aimon's own standing picture. Hover it on the PC and **이 PC로 소환** slides out (on the phone **이 폰으로 소환** shows for
a moment when it appears); press it and she teleports over, and the orb fades out as she arrives. A long press (half a
second, or a right-click on the PC) opens the tray's menu instead: 이 PC로 / 이 폰으로 소환, 아이몬 메뉴 열기 and 종료 (on the
phone 아이몬 종료 turns the pet off). Drag it to move it;
it settles on the nearer side edge and each device keeps its own place. After a tap it stays up with a turning ring and
**소환 중…** until she arrives; if she cannot come (the other device is off, no connection, nothing within 15 s) the ring
turns red and the label says why for a moment. It stays up while a screen is off, so it is already there when the screen turns on. The PC hides it while a full-screen window
(a game, a video; a maximized window does not count) is in front and leaves it out of screen recordings.

### 아이몬 메뉴

The web page (https://aimon-132-145-120-208.sslip.io/: the tray's or bubble's 아이몬 메뉴, the Android app, or any browser
signed in with Google) has five tabs, a bottom tab bar on a phone: **내 아이몬** (the active pet with level, EXP and
전투력, stat points, every pet the account owns with 데려오기 and naming), **상점** (coins, items, 코인 내역), **PvP** (rating and
record; battles open later), **모듈** (the built-in modules, the installed community modules and the community
directory) and **설정** (아이몬: 크기, 자유 이동, 놀이; 내 기기 with 소환 for every device and the menus of this kind of device; the
account: 진단 보고서, 내 데이터 받기, 계정 삭제, and 운영 for the owner). It shows only what the device it runs on can use: on a phone no PC menus and no PC-only module settings (Vim,
the record hotkey, the pointer; 키보드 잠금 stays in the list, marked PC-only, with its switch), on a PC no phone menus. Messages show as a
short notice at the bottom that goes away by itself. In Korean the app and its pages say **아이몬**; the Android app's
name follows the phone's language (아이몬 in Korean, Aimon otherwise).

**On the PC it is Aimon's own window** (since 2026-12-07): 아이몬 메뉴 opens one window with Aimon's icon, no tabs and no
address bar, signed in with this PC's sign-in; opening it again brings that window to the front instead of opening another,
and a part of the page asked for (상점, 바로가기 편집) opens in it. Closing it hides it, so it reopens at once with the page as
you left it; after 10 minutes hidden it quits. It remembers its size and place. Links to other sites and new windows open in
your default browser. It runs as a second process (`Aimon.exe --web`, so vim hints label the page) on Microsoft Edge
WebView2, which Windows 10 and 11 have (its loader is inside Aimon.exe: `assets/webview2/`, Microsoft's BSD license in
`assets/webview2/LICENSE.txt`; the window's data is in `%LOCALAPPDATA%\Aimon`). Without WebView2 it opens in a Chrome or Edge
app window as before.

**진단 보고서** (설정): off by default and asked once. When it is on, a crash (where it happened) and a summary of how long
frames took go from the PC and the phone to Aimon's own server, a few KB per device, deleted after 30 days; no names, addresses,
screens or typed text. **내 데이터 받기** downloads everything the server keeps for the account as a JSON file; **계정 삭제**
(type 계정 삭제) removes the account, its Aimons, coins, devices and sign-ins from the server and signs every device out.
The privacy policy is at https://aimon-132-145-120-208.sslip.io/privacy.html, linked from the sign-in screen and 설정.
[Server: operations](docs/SERVER.md#operations-since-2026-12-04)

**Around her (since 2026-12-04; PC `aimon_aware.c`, phone `Aware.java`).** Six pet settings, shared through the account (the web page's 설정 → 아이몬, `[secretary]` in `Aimon.ini`, the phone reads the same document): **전체 화면에서 숨기** (`hide_fullscreen`, on): she teleports out while a window covers her monitor (a game, a video, F11; a maximized window with a title bar is not one), while Windows says a full-screen app, Direct3D full screen or a presentation runs (`SHQueryUserNotificationState`), and while a screen share is up (a heuristic: the small sharing bars of Zoom, Teams and the browsers, found by window class or title; `share_windows = class:Name|title:text` in `Aimon.ini` adds rules, this PC only), and teleports back in when it is over. The PC looks 20 times a second: Windows' Alt+Tab and Task View switchers send her out within about 0.1 s and she is back as soon as they close; another full-screen window takes 0.3 s (so a window changing size never sends her away) and she returns 0.15 s after it goes. Aimon's own click hints, recorder frame and zoom never send her away (Windows calls them "busy" too). The phone fades her out as for the keyboard while another app is in immersive full screen (an invisible overlay window of its own sees the status bar hide). **커서 피하기** (`dodge_caret`, on, PC only): when the text caret of the front window (`GetGUIThreadInfo`; only apps with a system caret report one, not the browsers' pages) comes within 100 px she teleports to the nearest free spot beside it, at most once in 6 s. **주변에 반응** (`aware`, on): music on the default output (its peak meter every 2 s; the phone: `AudioManager.isMusicActive`) makes her hop happily (the drawn `happy` clip) and play more; a CPU above 85 % for 30 s makes her yawn and loaf (PC); a finished download in the Downloads folder (a new file that stops growing, never `.crdownload` / `.part` / `.tmp`) makes her hop and shows a card "다운로드 완료" with **열기** (PC). **밤에는 졸려요** (`night_tint`, on): from midnight to 5 am she yawns and sleeps more. She is drawn in her own colours at every hour: no tint. **배고픔** (`hungry_mood`, off): after 24 hours without a meal (`fedAt`, from her birth before the first) the account's `whoami` says `hungry`: she sits about, yawns more and plays less, and says "배고파요… 밥을 주세요" once a day; a meal ends it; mood only, never EXP, stats, PvP or evolution. **말풍선 테마** (`theme`, 기본 free): 밤하늘, 벚꽃, 민트 and 모노 are bought in the shop (30-40 coins); a theme replaces the bubble's and the cards' colours (and the accent) on the PC, the phone and the web page. The core takes the surroundings through `tm_core_set_ambient` / `tm_core_cheer` (`tailmon_core.h`): only choices she already has get likelier. `make aware-test` checks the rules; `make bubble-preview` renders every theme.

### Coins and the shop

Tailmon earns 1 coin for every 10 minutes on a lit screen (EXP 10), counted for the whole account, from her
first minute (PvP results will add coins once matches open). The shop is on the web page (**상점**, also from the
PC's 아이몬 계정 window; the Android app is the same page): it sells **능력치 초기화** (30 coins: every allocated stat point
comes back to be spent again), **이름 변경권** (20 coins: renames one Aimon), **담비 알** and **냐모 알** (60 coins
each: a new Aimon of that line that you raise from an egg, named when you buy it), the **말풍선 테마** 밤하늘, 벚꽃 (40 coins each), 민트 and 모노 (30 coins each: the bubble's and the cards' colours, chosen on 설정 → 아이몬; 기본 is free), and shows **배틀 모습 유지** (a battle form on the screen for 24 hours) and the eggs of the two newest Aimons, **포롱 알** and **코기 알**, as coming. A purchase asks first, is
decided on the server, and is charged once even if the button is pressed twice or the connection drops; the coin
history (코인 내역) lists every change. Coins stay in the account: they cannot be cashed out or given to another
account. Paid coins are not sold yet. [Server: the shop](docs/SERVER.md#shop)

### Battles, degeneration and food

**내 아이몬** can start a PvP battle against a sparring partner of your level (the server decides everything; the page,
the PC and the phone only watch). If your Aimon evolves into a battle form during it, she spends her power: afterwards,
win or lose, she is her line's baby again (**힘을 다 써서 아기로 돌아왔어요**). A baby can still battle, with baby stats and
without evolving. She returns to her usual form after **밥 3번** (a meal counts every 20 minutes at most) and **휴식 4시간**
without a battle (a battle restarts the rest); the page shows 밥 1/3 and the hours left. **밥** costs 3 coins in the shop
(20 at most); **밥 주기** is on the page's 내 아이몬 card and in the PC and phone bubble. A meal also grows her a little and
makes her fonder (친밀도 never goes below 30 and never asks for anything). Battles and coin calls are rate-limited and the
coin history is checked for tampering. [Server: battles](docs/SERVER.md#battles-degeneration-and-food-since-2026-12-04)

### Several Aimons

You can own up to 8 Aimons. Every account starts with one Nyamo at its partner form. Buying an egg (담비 알, 냐모 알)
adds a new Aimon and makes it the active one: it hatches after 30 minutes on a lit screen and grows into its partner
at level 5. Only the active Aimon earns EXP; the others keep the EXP they already earned. The web page's **내 아이몬**
card lists them all with their form, level and EXP bar (eggs show the minutes left to hatch); **데려오기** makes
another one active: on the screen she shows on, the old Aimon teleports out and the new one teleports in on the same
spot. Every Aimon has a name: you name an egg when you buy it (or leave it unnamed), and an Aimon that was never named
gets its first name free (**이름 짓기**); after that **이름 바꾸기** uses the shop's **이름 변경권** (20 coins). The admin
(the owner) can add any Aimon (with a name) and set any form directly, skipping hatching and levels. Forms whose
animation still has seams to fix may ship marked `preview` (none now: 담비 and 담콩 lost it on 2026-12-03), so the Aimon
you pick always shows.
[Server: Aimons](docs/SERVER.md#aimons-since-2026-12-02)

### Species, evolution and PvP (in preparation)

Aimon is being prepared as a public service with many original Aimons, evolution forms and PvP. A pet grows from an
egg to a baby to its partner form, which stays on screen; in battle it can evolve up to three more stages. The first
line is Nyamo, a twilight moon kitten (Nyamo's art is done; the other forms' art is being made with ChatGPT and
Gemini). Since 2026-12-01 the pet on the PC and the phone is Nyamo (the old cat's art is no longer in the builds). The formats and rules are fixed already: [docs/SPECIES.md](docs/SPECIES.md) (species files, stages, evolution, stats, battles) and
[docs/ANIMATION.md](docs/ANIMATION.md) (the animation standard every form meets). Check a species' animations with
`python tools/aimon_anim_check.py assets/species/<line>/species.json`.

## Settings

`Aimon.ini` lives next to `Aimon.exe`, or in `%APPDATA%\vim mouse` when the
executable's folder is read-only. It is watched either way: saving it reloads
the settings automatically (a balloon confirms, or shows any problems). The file
created on first run documents every option with a comment. The most useful
ones:

- `[modules]`: `vim`, `lock`, `record`, `weather`, `notif`, `find`, `battery` and `snap` (1 = on; an old `clip` line is ignored, 클립보드 보내기 is always on in 파일 보내기; the PC <-> phone tools also `clip_hotkey` (default none), `clip_link` (default 1) and `snap_hotkey` (default `Alt+Shift+S`), the [Modules](#modules); `weather_line` is shared too), `record_hotkey` (default `Ctrl+Alt+R`),
  `record_mode` (`ask`, `screen`, `window`, `aimon` or `audio`), `record_audio`, `record_mic`, `record_mic_gain`, `record_mic_device`, `record_audio_kbps`, `record_tracks` (`mix` or `split`), `record_mic_ns`, `record_fps` (10-60, default 30),
  `record_cursor`, `record_folder` (empty = `Videos\Aimon`); all but `record_folder` are shared by every PC of
  the account ([Screen recording](#screen-recording)); `snip_hotkey` (default `Ctrl+Alt+S`), `snip_mode` (`rect`, `free`, `window`, `screen`) and
  `snip_save` (1 = keep the picture in `Pictures\Aimon`), shared too ([Screen capture](#screen-capture))
- `hint_hotkey`, `quit_hotkey`, `pause_hotkey`, `lock_hotkey`, `mouse_mode_key`,
  `pause_tap_ms` (two presses of the pause hotkey within this many ms pause
  or resume, 0-1000, default 300; 0 = one press)
- `capslock_off` (1 = keep the CapsLock state off while vim mouse runs, not
  while paused, default; 0 = `Shift+CapsLock` turns the real CapsLock on and
  off)
- `sticky_keys_off` (1 = Windows' Sticky Keys and their shortcut, Shift
  pressed five times, are turned off when vim mouse starts and saved that way
  in your profile, default; 0 = left as Windows has them)
- `touchpad_off` (0 = the touchpad stays on until `touchpad_hotkey`, default;
  1 = it is off while vim mouse runs and back on while paused, while the keyboard
  is locked or after quitting)
- `touchpad_hotkey` (default `Alt+T`: the touchpad off while vim mouse runs,
  pressed again on; with `touchpad_off = 1` it turns it on instead;
  `none` = no hotkey)
- `notices` (1 = a short card at the bottom of the screen says what a key switched
  and which key switches it back, default; 0 = none)
- `speed`, `max_speed`, `accel_time`, `accel_curve`, `slow_speed` (movement,
  in screen pixels per second; Windows' pointer speed and "Enhance pointer
  precision" settings do not change it)
- `magnet` (ms a held move key pauses the pointer where the cursor turns
  into the pointing hand, over a link or a button, 0-1000, default 200;
  0 = off). Releasing the key in that time leaves the pointer on the
  element; holding on carries on at the same speed, and another move key
  or `Shift` goes on at once. A move that starts on a link does not pause
  there, and `Shift` (slow) movement and drags never pause. Where an app
  shows the hand only after the pointer has passed a short link (a browser
  notices one frame late), the pointer goes back onto it
- `magnet_skip` (ms of holding the move keys after which the magnet no
  longer pauses, 0-5000, default 500; 0 = it pauses however long the key
  is held). Keys held that long are heading somewhere far, so the links on
  the way are passed, and a pause still running ends. The time counts
  from the first move key pressed until the last one is released, so
  turning (`l` then `j`) does not start it again, and the time spent
  paused counts too
- `scroll_speed`, `scroll_max_speed`, `smooth_scroll` (1 = small steps once
  per display frame, default; 0 = whole notches only)
- `alt_scroll` (1 = Alt + `jk` scroll, Alt + `hl` back / forward, Alt +
  `u`/`d` fast scroll and Alt + `g g` / Alt + `Shift+g` top / bottom
  anywhere), `alt_scroll_auto` (1 = when the pointer is not over something
  that scrolls, scroll the [area picked in its window](#alt-scroll-target),
  default), `scroll_frame` (under `[mouse]`; 1 = flash a frame around that
  area, default; 0 = no frame),
  `alt_nav` (1 = Alt + `h`/`l` go back / forward and Alt + `,`/`.` scroll
  sideways, default; 0 = Alt + `h`/`l` scroll sideways),
  `bare_keys` (1 = outside text fields the Alt keys work without Alt,
  default; 0 = always Alt), `auto_alt` (under `[mouse]`; 1 = scroll keys also
  work without Alt at spots the app says little about, default; 0 = off),
  `bare_hold_ms` (under `[mouse]`; how long such a key
  is kept while vim mouse is still asking where the focus is, 50-500 ms, default
  250; 0 = off), `fast_scroll_lines` (notches per Alt + `u`/`d` tap, 1-50, default
  5), `fast_scroll_speed`, `fast_scroll_max_speed` (while held),
  `scroll_end_tap_ms` (two `g` taps within this many ms scroll to the top,
  0-1000, default 500; 0 = `g g` and `Shift+g` off), `center_tap_ms` (two
  `0` taps within this many ms move the pointer to the middle of the
  screen, 0-1000, default 300; 0 = off), `tab_move_tap_ms` (two `>` or
  `<` taps within this many ms outside text fields in a browser move the
  tab right / left, 0-3000, default 1000; 0 = off), `tab_move_skip` (window
  title parts, `|` between them, where `>` and `<` stay the page's own keys,
  default `YouTube`; empty = none), `esc_unfocus` (`Esc` in a
  text field moves the focus to the page: 1 = in web browsers; 2 = also in
  apps built on web content; 3 = in every program, default, where other
  apps keep no focus at all and terminals are left alone; 0 = off), `hold_unfocus` (`j`
  `k` `u` `d` held this many ms in such a text field leave it and scroll,
  0-2000, default 300; 0 = off), `alt_unfocus` (1 = vim mouse's Alt keys
  used in such a text field leave it like `Esc`, the hint hotkey once the
  hints are done, default; 0 = off), `zoom_speed` (percent a second the fingers
  of an `Alt+=` / `Alt+-` pinch spread or close, 10-1000, default 150)
- `hint_mode` (`elements` or `grid`: what the hint hotkey opens first),
  `key_grid` (the key that switches between the element labels and the grid
  while the hints are open, default `;`; `none` = off),
  `scan_scope` (`monitor` or `window`), `scan_timeout` (100-5000 ms, default
  400: how long to wait for every window's elements before showing the ones
  found so far. The active window's elements are always waited for, up to
  3 s, or 10 s for a browser page still loading (`scan_loading`); with
  nothing found by then, the hints close),
  `browser_first` (1 = with a browser active, show its labels as soon as it
  answered and add the other windows' as they answer, default; 0 = wait for
  every window up to `scan_timeout` as for other apps),
  `scan_refresh` (0-5000 ms, default 500: while the hints are open, rescan
  this often so elements that appear get labels by themselves. 0 = off),
  `keep_labels` (1 = a label already on screen stays put and keeps its letters
  while the hints refresh; new elements get labels in free space, and the
  hotkey again relabels everything. 0 = labels follow their elements and
  disappear when the element goes away. Default 1),
  `click_return` (1 = after a click through the hints the pointer goes back
  to where it was, unless mouse mode is on, default; 0 = it stays on the
  element),
  `prescan` (1 = start finding elements and scrollable areas as soon as Alt
  goes down, so labels and Alt scrolling respond sooner; 0 = wait for the
  whole key combination),
  `scan_ahead` (1 = find the clickable elements as soon as the screen
  changed, after a scroll or click of vim mouse once the page has caught
  up, a scroll the browser reported, or another window coming to the
  front, so the labels are ready when the hint key comes; keys typed into
  the app drop that scan. 0 = search only when the key is pressed),
  `scan_split` (1 = ask for the parts of a classic window, such as File
  Explorer's file list, folder tree and title bar, all at the same time,
  which finds its elements about twice as fast, and leave out the window
  icon's system menu, which alone takes about a third of File Explorer's
  search and which `Alt+Space` opens anyway. 0 = one search per window, system menu
  included. Default 1. Browsers are always searched in one go: they answer
  one question at a time),
  `scan_settle` (0-2000 ms, default 650: after vim mouse scrolled, clicked or
  went back or forward in Chrome, Edge or an app built on them, it waits at
  most this long from then for the page to catch up, because those report
  the page's new positions up to half a second late; hints opened before
  the wait is over wait for it, hints opened later scan at once. 0 = never
  wait), `scan_flush` (1 = during that wait ask the browser to send its
  changes at once and end it as soon as they are in, and wait like that
  after scrolls the browser reports itself, such as the mouse wheel; with
  `scan_watch`, also ask it every 30 ms while the hints are open, so a menu
  that slides in gets its labels as soon as it stops instead of up to half
  a second later; default. 0 = wait out `scan_settle` after vim mouse's own
  scrolls and clicks only, and never ask while open), `scan_early` (after a scroll, the browser's first answer
  usually has the page in and the second only confirms it: 1 = search for
  the elements from the first answer on when Windows' animation effects
  are off, since Chrome and Edge then scroll without animating, default;
  2 = always, for a browser whose smooth scrolling is off some other way;
  0 = search only once the page is confirmed still), `scan_loading` (1 =
  while the browser's page is still loading and shows nothing yet, keep the
  hints open up to 10 s instead of 3, say "Page loading" in the status bar
  and search again the moment the browser reports the page's content; if no
  label key was typed by then, the labels are made afresh, so the page's
  links get short ones, default; 0 = treat the page like any other, which
  labels only the browser's toolbar until the next refresh), `pinch_refresh` (1 =
  after an `Alt+=` / `Alt+-` zoom the next search over Chrome, Edge or an app
  built on them first has the page send its elements' places again, since it
  answers the places from before the zoom otherwise, default; 0 = search as
  it is), `scan_watch` (1 =
  while the hints are open over Chrome, Edge or an app built on them, the
  browser's report of new, shown or moved content on the page starts a new
  search at once, so a menu or nav bar that appears gets its labels within
  tens of milliseconds, default; 0 = only every `scan_refresh` ms), `scan_focusable` (1 = in a browser, also label elements
  that only say they can take the keyboard focus, such as a `div` with
  `tabindex` whose click handler sits on an ancestor or a range slider,
  unless they are text, scroll areas, lie outside the page or cover over a
  quarter of it, default; 0 = only elements with a clickable control type
  or pattern), `scan_hidden_checkbox` (1 = in a browser, a checkbox or
  radio button that a page hides behind its own label, the input one pixel
  and the label drawn as the box, gets the label's box and is clicked
  there, default; 0 = such inputs are too small for a label),
  `labels_apart` (1 = a label that would sit on another label is drawn to
  the right of it, or below it at the screen's edge, the smaller element
  keeping its corner, default; 0 = every label at its element's top-left
  corner, one over the other)
- `alphabet` (the label letters, 2-60 unique letters or digits, default
  `asdfhjklqwertuopzxcvbnm`: the home row, then the top row, then the bottom
  row, each in keyboard order. The first letters begin every two-letter
  label and are the one-letter labels of a quiet screen, so the easiest keys
  go first; `g`, `i` and `y` are left out because they look like `q`, `j`
  and `v` in the label font. The grid's rows and columns use the same
  letters in this order)
- `cell_size`, `subgrid`, `subgrid_keys`, `font_size`, `opacity` (the fill
  of the labels and the status bar, 30-255, default 235: nearly solid, so the letters
  read on any page; lower lets the screen show through the fill; letters and
  borders stay solid)
- `label_bg`, `label_fg`, `label_border`, `match_fg` colours (`#RRGGBB`)
- `key_left`, `key_down`, `key_up`, `key_right`, `key_left_button`,
  `key_right_click`, `key_middle_click`, `key_drag_toggle`, `key_scroll_up`,
  `key_scroll_down`, `key_scroll_left`, `key_scroll_right`, `key_scroll_end`
  (`g`: tap twice for the top, with Shift for the bottom), `key_center`
  (`0`: tap twice for the middle of the screen, with Alt anywhere; `none` = off), `key_hints`,
  `key_exit`, `key_help`, `key_zoom_in` / `key_zoom_out` (`=` / `-`: pinch
  zoom with Alt anywhere, alone in mouse mode; `none` = off; `OemPlus` /
  `OemMinus` name those two keys the same on every keyboard layout) remaps
- `hide_pointer` (0-60000 ms, default 2000: outside mouse mode the pointer is
  hidden; the real mouse shows it, and it hides again this long after the
  mouse was last used; never while `Alt+t` has the touchpad on. 0 = never
  hidden)
- `indicator`, `log` (1 = write `vim.log`; 2 = also write, for every hint
  open, each element of the active window with where it is and whether it
  got a label or why not, stamp each line to the millisecond, and turn the
  early scan off)
- `shortcut_method` (`paste` or `type`: how text shortcuts insert their text)
- `shutdown_at` (a 24-hour time such as `23:30`: turn the computer off every
  day then; `none` = only when chosen in the private PC settings, default),
  `shutdown_warning` (seconds the countdown window shows before a scheduled
  shutdown, 0-300, default 60; 0 = none), `shutdown_force` (1 = close apps
  even when they have unsaved work; default 0), see
  [Scheduled shutdown](#scheduled-shutdown)
- `[shortcuts]`: text shortcuts, see [Text shortcuts](#text-shortcuts)

## Tray menu

Right-click Aimon or click the tray icon (or long-press the summon widget) for **아이몬을 이 PC로 소환**, **아이몬 메뉴 열기**, and **종료**. On an unsigned PC, opening the web entry offers device sign-in.

Open **아이몬 메뉴 → 설정 → 내 기기** and open the PC's menu to use its device commands. The Vim controls and the text shortcut editor appear when Vim is enabled. The 바로가기 editor is on **모듈 → 바로가기**.

- Show click hints (with the configured hotkey)
- Mouse mode (checked when on)
- Pause (checked when paused)
- Lock keyboard (checked while locked; click to unlock; shown while the 키보드 잠금 module is on, also with Vim off)
- 화면 녹화 (`Ctrl+Alt+R`): 화면, 창 (the window that was in front of the menu), Aimon만, 캡처 (`Ctrl+Alt+S`), 녹화 폴더 열기; while
  recording, 녹화 중지 with the time instead
- 모듈: Vim (키보드 마우스), 키보드 잠금, 화면 녹화, 날씨 기분, 알림 보기, 폰 찾기, 폰 배터리 and 화면 보내기, checked when on ([Modules](#modules))
- Keyboard shortcuts...
- Text shortcuts... (add, change, delete, import or export
  [text shortcuts](#text-shortcuts))
- Edit settings... (opens the settings file in use, falling back to Notepad)
- Reload settings
- Windows 시작 시 자동 실행 (checked when on; on by default since 2026-12-03, also the switch on 설정 → 이 PC; a notice says what is on now and where to switch it back)
- 업데이트 확인 (see [Updating](#updating); 업데이트 확인 중... while it runs, 새 버전 지금 설치 when one waits)
- 아이몬을 이 PC로 소환 (bring her here; she teleports from the previous device first; if she is already here but off every monitor, she reappears on screen)
- 아이몬 메뉴 (the web page: level, stat points, coins and the shop, PvP, where she is, every device's menu)
- 아이몬 계정 (Google sign-in, EXP, coins, the account's devices, 상점)
- 폰으로 보내기 (send Tailmon to the phone; enabled only while this PC holds
  her, see [Tailmon on one device at a time](#tailmon-on-one-device-at-a-time))
- Schedule shutdown (in 15 or 30 minutes, 1 or 2 hours, or at a time you
  type; shows "Shutdown at ..." with a cancel item while one is scheduled; see
  [Scheduled shutdown](#scheduled-shutdown))
- Quit

## Updating

Aimon updates itself, like the phone app: two minutes after it starts and then every hour (every three hours until
2026-12-03) it reads the release's `Aimon.exe.sha256` (the exe's hash and its commit time). When the release is a
newer commit than the running build, it downloads `Aimon.exe` quietly, checks it against that hash, and installs it
once the PC has had no input for a minute and no recording runs; Aimon restarts and the pet stays where she was. A
local build from the same or a newer commit is never replaced.

**New releases arrive within a minute, staged** (2026-12-04): the relay on the web page's VM looks at the releases once a
minute for everyone and tells every online device, so the PC checks as soon as a release is out instead of at the next
hour. A new build then waits one hour before an ordinary PC or phone installs it (a broken build can be pulled first;
the stamp's third word and the phone's `version.json` carry the publish time). **먼저 받기** (설정 → 이 PC / 이 폰, also
in the PC's menu; `[secretary] early_update`, default off, each device's own) installs it about a minute after it is out;
**업데이트 확인** never waits.

**설정 → 이 PC** on the web page (open it from this PC: **아이몬 메뉴 열기**) is the PC's update panel, as 설정 → 이 폰
is the phone's: the version and build time, what the last check found ("최신 버전이에요", "새 버전을 받았어요. PC를 1분
쓰지 않으면 설치돼요", a failure and why) and when, and **업데이트 확인**: it checks the release now and, when it is
newer, downloads, verifies and installs it at once (a downloaded update waiting for an idle minute installs at once:
the button then says **지금 설치**). The same item, **업데이트 확인**, is in every PC's menu under 설정 → 내 기기, which
also shows each PC's build time. A balloon on the PC says the outcome. The card shows the PC the page was opened from;
a browser signed in with Google alone shows it only if this PC opened the page in that browser before.

`Aimon.ini`, your text shortcuts and "Start with Windows" are kept, since the program keeps its name and folder.

Before it installs a download, Aimon starts it once in the background
(`Aimon.exe.new --probe`, which ends at once). Windows checks a program it has never
seen before letting it start, for up to a minute on some PCs; that wait used to
freeze her at the restart, long enough for Windows to call her hung. A download
that does not start is not installed.

Windows cannot overwrite a running program, so the old one is first renamed
to `Aimon.exe.old` and deleted when the new one starts. The download goes to
`Aimon.exe.new` next to it, so the folder must be writable: in
`C:\Program Files` the update fails (the card and a balloon say the folder may be
read-only), and you replace `Aimon.exe` from the
[latest release](https://github.com/kiiwoom8/aimon-releases/releases/latest) yourself after quitting Aimon. When GitHub
cannot be reached the card says the check failed and the next one tries again. The UIAccess install (next section)
is not updated this way at all: the release's exe is not signed, so the card and the balloon say to build and run the
setup script again.

**Store builds do not update themselves.** The Microsoft Store flavour (`make EXTRA_CFLAGS=-DAIMON_STORE`, packaged as an MSIX by
`release.yml`) and the Google Play build never check, download or install anything: the Store updates them, and the 이 PC
card says "Microsoft Store가 업데이트해요". The GitHub `Aimon.exe` and APK keep the self-update above. Launch steps, signing and
listings: [`docs/LAUNCH.md`](docs/LAUNCH.md); the public status page is `/status.html` on the web page's host.

## Hints on the Start menu and notifications

The Start menu, Search, the notification centre, Quick Settings and
notification banners are drawn by Windows above every ordinary window,
topmost ones included. vim mouse finds their elements (the scan takes the
active window and whatever the mouse would hit on the monitor, not only the
windows Windows lists for ordinary programs), and elements they cover get
no label, but the labels inside them are drawn under them, where you cannot
see them. Windows lets a program draw above that system UI only with the
UIAccess privilege: an exe whose manifest asks for it, signed by a
certificate the machine trusts, started from `C:\Program Files`. The same
privilege lets the keyboard hook and the hint clicks reach windows running
as administrator.

To install that build:

1. `mingw32-make uiaccess` builds `vim-uiaccess.exe`: the same program with
   `vim.uiaccess.manifest` embedded instead of `vim.manifest`.
2. `powershell -ExecutionPolicy Bypass -File tools\uiaccess_setup.ps1`
   makes a code-signing certificate the first time (`CN=vim mouse UIAccess`
   in your user's certificate store, its private key not exportable), signs
   the exe, then asks once for administrator rights to trust the certificate
   on the machine and copy the exe to `C:\Program Files\vim mouse\vim.exe`.
   It copies your `vim.ini` to `%APPDATA%\vim mouse` if there is none there
   yet (the installed program keeps its settings there), points "Start with
   Windows" at the new exe if it is on, stops the running vim mouse and
   starts the installed one.
3. With `log = 1`, `vim.log` (now in `%APPDATA%\vim mouse`) starts with
   `uiaccess: on`. Windows refuses to start a UIAccess exe at all when the
   signature or the folder is wrong, so a running install is a working one.

Run the script again after every build. `tools\uiaccess_setup.ps1 -Uninstall`
removes the installed copy and the certificate's trust and starts `vim.exe`
next to the source again. Trusting the certificate means this machine
accepts anything signed with its key, which is why the key cannot leave your
user's store.

## Troubleshooting

- **vim mouse was gone (no tray icon) and never said why.** Windows or
  another program ended it. A program that starts vim mouse (a terminal, an
  editor, the Claude desktop app) may end everything it started when it
  closes, restarts or updates itself; vim mouse now starts itself again out
  of such a program's reach (the process list then shows `Aimon.exe --nojob`;
  start it with `--nojob` yourself to keep it where it is). Each run also starts
  a guard, a second `Aimon.exe` with no window (`--guard`). When the run ends
  without quitting (Task Manager's End task, a crash, Windows closing it as hung),
  or it stays hung (its window takes no message for about a minute; the guard
  then ends it), the guard puts the mouse pointer and the touchpad back and starts Aimon again
  3 seconds later (`--revived`), unless Windows is shutting down, a new Aimon
  is already starting, or it already did so 3 times in a row for runs shorter
  than 10 minutes. To stop Aimon, quit it (tray menu or `Ctrl+Alt+Q`): then
  nothing starts it again. Whenever a run ends without quitting, the next start
  says so in a balloon and in `vim.log`, whatever `log` is: "ended last time"
  for an end from outside, with the guard's line (the exit code: 1 for End task,
  0xFFFFFFFF PowerShell's Stop-Process, 0xCFFFFFFF closed as hung, 0xC00000FD a
  stack overflow, or "hung ..., ended" when the guard ended it), "crashed last time"
  with the exception and where it happened for a crash. `Aimon.run` next to the
  settings file is how it knows; it is there while vim mouse runs. If the input
  thread (keys, the MOUSE pill) stops for 6 s, Aimon starts a fresh copy and quits;
  the log line says where that thread was stuck (`nm -n Aimon.exe` of the same build
  names the function for the offsets).
- **Aimon hid by herself again and again on the PC.** Fixed: WinINet's limit of
  2 connections per server let her two long polls hold up every other server call
  until it timed out (`tailmon: renew failed: send 12002` in the log with `log = 1`),
  so her lease ran out. Aimon now allows 16.
- **No labels on the Start menu, Search, the notification centre, Quick
  Settings or a notification banner.** Without the UIAccess install (previous
  section) the labels are drawn under them. `log = 2` lists those windows
  with `above the desktop band` and says what was found in them.

- **A hotkey clashes with another program.** Change it in `Aimon.ini` and save;
  it reloads immediately. Use `none` to unbind a hotkey.
- **`Alt+=` / `Alt+-` do nothing, or the app's own `Alt+=` is gone.** The
  pinch is injected touch input: a window running as administrator refuses
  it (as with clicks, below), Windows 7 has none (`vim.log` says so), and an
  app that takes no touch gestures and ignores `Ctrl` + wheel does not zoom.
  Excel's AutoSum (`Alt+=`) and other apps' `Alt+=` / `Alt+-` no longer reach
  them, nor does the Korean input's full-width toggle (전자/반자, `Alt+=`);
  `key_zoom_in = none` / `key_zoom_out = none` give them back.
- **A window cannot be clicked.** Programs running as administrator cannot be
  controlled from a normal process (Windows UIPI). Run vim mouse as
  administrator too if you need to drive those windows.
- **Hints on an open menu.** They work: while a menu or flyout is open vim
  mouse holds back the hotkey's Alt, so the menu stays open.
- **An app shows no labels.** It does not expose UI Automation (some games,
  remote desktops, custom-drawn apps), so the hints close again. Press `;`
  while they are open to use the grid there, or set `hint_mode = grid` to
  open the grid first.
  `mingw32-make probe` builds `tools\uia_probe.exe`, which lists what the scan
  finds on the monitor under the cursor (`-v` for every element; `-d` for
  the `log = 2` lines below without pressing the hotkey, `-w 5` to wait
  5 s first, `-o file` to write to a file).
- **Few labels the first time in Chrome, Edge or an Electron app.** These build
  their accessibility tree only when first asked. vim mouse asks each window
  you switch to in the background, so this only happens in a window that was
  already active when vim mouse started; press `Esc` and open the hints again.
- **Labels sit where things were a moment ago, or a panel that just opened
  has none.** Chrome, Edge and apps built on them report moved and new
  elements up to half a second late. After vim mouse's own scrolls and clicks,
  and after scrolls the browser reports (mouse wheel, touchpad, keys), vim
  mouse asks the browser to catch up right away, and hints opened before
  that is over wait for it (`scan_flush`, `scan_settle`).
  After clicking with the mouse, wait a moment before opening the hints, or
  press the hint hotkey again to relabel. If labels land in the wrong place
  right after scrolling, set `scan_flush = 0` and tell us (with `log = 1`,
  `vim.log` says how each wait ended and whether it ended ahead of the
  hotkey).
- **Only the browser's tabs and toolbar have labels while a page loads.**
  A page still loading has nothing in its accessibility tree until its
  first content arrives. vim mouse sees that ("Page loading" in the status
  bar), waits for the content and labels it as soon as the browser reports
  it (`scan_loading`). With `log = 1`, `vim.log` says when the page was seen
  loading, when its content was reported and whether the labels were made
  afresh; a label key typed before then keeps the labels as they are.
- **A menu or nav bar that appears while the hints are open gets its labels
  late, or none.** With `log = 1`, `vim.log` says "N new labels M ms after
  the page reported them" for each such change (`scan_watch`; about 30 to
  50 ms on a simple page; a part that slides in by a CSS animation is
  reported when the animation ends, with `scan_flush`). No line means the
  browser reported nothing (a part a script slides in frame by frame
  comes in at the browser's own pace, up to half a second; one moved with
  no animation and no other change is picked up by the next refresh) or
  every free label was taken: labels on screen never change, so when other
  windows already used up the free ones, press the hint hotkey again to
  relabel everything.
- **The hints take long to appear in a browser right after scrolling.** With
  `log = 1`, `vim.log` says how long each wait for the page took and how it
  ended: "stopped" or "asked" is the browser answering (a few dozen
  milliseconds after a scroll with Windows' animation effects off, up to
  about a third of a second with them on, usually before the hotkey;
  "scanned on the first flush" means the search ran while the second
  answer only confirmed the page), "time limit" means it did not
  (`scan_settle`, 650 ms). "N targets after M ms"
  is the search itself, which runs in the browser: a long, busy page takes
  longer. Send those lines with a report.
- **A panel, menu or page element gets no label.** Set `log = 2`, open the
  hints where the label is missing, press `Esc`, and look in `vim.log` for
  the lines starting with `scan:`. Each element of the active window is
  listed with its position, size and name, and either `kept` or why it was
  left out: `offscreen (UI Automation)` or `disabled (UI Automation)` (the
  app itself hides it from UI Automation; `offscreen per Chromium, taken
  back into its dialog or menu` means vim mouse labels it anyway, see
  above), `hidden by a window` (another
  window is on top of it; the window lines above say which), `under a
  dialog or menu`, `container`, `too small` and so on (`kept, moved off an
  overlay` is a page element partly under a panel, clicked on the part that
  shows; `focusable only: ...` is an element that only says it can take the
  keyboard focus and was judged not worth a click, see `scan_focusable`).
  An element that is not listed at all is not
  exposed by the app: in a web page, a plain `div` or `span` made clickable
  by a click handler on an ancestor alone, with no role, `tabindex` or
  handler of its own (often only `cursor: pointer` shows it), is invisible
  to UI Automation and to every program using it; press `;` for the grid
  there. Set `log` back to 0 or 1 afterwards; the lines are
  many.
- **A web page element gets no label.** With Node and Chrome installed,
  `mingw32-make check` builds `tools\hint_check.exe` and
  `node tools\hint_check.mjs [url ...]` opens each page in a separate Chrome
  profile and lists the clickable elements the scan misses, with the reason.
- **An app's Alt+H/J/K/L/U/D/G/,/. shortcut no longer works.** vim mouse uses
  those for scrolling and back / forward; set `alt_scroll = 0` in `Aimon.ini` to
  give them back.
- **A letter such as `j` or `f` does not reach an app.** Outside text fields
  vim mouse takes `f h j k l u d g , .` and `Shift+g` without Alt (YouTube's
  `j k l f`, for example). Click into a text field to type them, or set
  `bare_keys = 0`.
- **A letter types instead of scrolling outside a text field.** With
  `log = 1`, `vim.log` says why on the first such key ("bare keys: off, popup
  ... is open" or "bare keys: off, focus text field in ..." with the window
  class and any caret). While it is still asking where the
  focus is, the key is kept ("bare keys: held while the focus is asked for",
  then "the held keys act" or "held keys typed" with the reason); one that
  typed anyway scrolls when a late answer says so ("late scroll: ..."). Where
  the reason is "no answer in time", a larger `bare_hold_ms` (up to 500) gives
  a slow app longer. The
  notice "Scroll here with Alt"
  means the app never says where the focus is, so only Alt + the key scrolls
  there (with `auto_alt`, that press also teaches vim mouse the spot).
  `mingw32-make focusprobe` builds `tools\focus_probe.exe`, which lists
  for every open window what each element that can take the focus would be
  taken for (text field, no text field, unknown) and changes nothing.
- **The wheel or `g g` goes nowhere, or to the wrong area.** `mingw32-make
  scrollprobe` builds `tools\scroll_probe.exe`, which lists for every visible
  window the areas found (`W` marks a child window found without UI Automation)
  and which one would be picked from five points; it changes nothing
  (`hwnd <hex>` for one window, `hwnd <hex> hidden` for a hidden one).
- **A letter scrolls or goes back instead of typing.** vim mouse did not
  recognise that text field. With `log = 1`, `vim.log` shows what it decided
  after each focus change ("focus: text field" or "focus: no text field").
  `bare_keys = 0` turns the Alt-less keys off.
- **`Esc` takes me out of a text field I wanted to keep typing in.** In a
  browser `Esc` moves the focus to the page, in other programs it clears the
  window's focus (`esc_unfocus`); click the field to type again, or set
  `esc_unfocus = 1` (browsers only) or 0. With `log = 1`, `vim.log` says
  what each `Esc` did ("esc: focus to the page", or "esc: the focus stays"
  and why).
- **Holding `j` or `k` in a search box leaves it.** That is `hold_unfocus`
  (300 ms): type a held letter quicker, raise `hold_unfocus`, or set it to 0.
  With `log = 1`, `vim.log` says "hold: focus to the page" for each one.
- **`Alt + j` or the hints take me out of a text field.** That is
  `alt_unfocus`: click the field to type again, or set `alt_unfocus = 0`.
  With `log = 1`, `vim.log` says "alt: focus to the page" or "hint: focus
  to the page", or "the focus stays" and why.
- **A text shortcut types nothing.** Its first letter may be an Alt key of vim
  mouse (`f h j k l u d g` by default); the editor warns about this when you
  save. Programs running as administrator cannot receive typed text either
  (see above).
- **The mouse pointer is gone.** Outside mouse mode vim mouse hides it
  (`hide_pointer`); move the real mouse, tap CapsLock, or set
  `hide_pointer = 0`. If it stays blank after vim mouse was killed or
  crashed, start vim mouse again (it puts the cursors back when it quits)
  or sign out and in.
- **The touchpad does not work.** `Alt+t` turned it off (a notice said so, and a
  swipe on it says so again), or `touchpad_off = 1` keeps it off while vim mouse
  runs. Press `Alt+t`, pause vim mouse (`Alt+p p`), lock the keyboard
  (`Ctrl+Alt+L`), quit it, or set
  `touchpad_off = 0`. If vim mouse was killed or crashed, its guard switches
  the touchpad back on. If Windows shut down while it was off, it stays off
  (like the Settings toggle): start vim mouse and pause or quit it, press the
  laptop's touchpad key, or turn it on in Settings, Bluetooth & devices, Touchpad. With an administrator
  window in front, Windows drops the shortcut; `vim.log` says so with
  `log = 1`, and the next pause or resume tries again.
- **The touchpad works after waking from sleep.** vim mouse switches it on
  and off again two seconds after the wake, or after you unlock if the lock
  screen came up first; `vim.log` has a "touchpad: after a wake" line. If it
  still works, pause and resume vim mouse (`Alt+p p` twice).
- **A hover menu closes after a hint click.** The pointer goes back to where
  it was after the click, so a menu that stays open only while the pointer
  is over it closes. `Alt` + label moves the pointer there without clicking,
  or set `click_return = 0`.
- **I need the real CapsLock.** vim mouse keeps the CapsLock state off. Set
  `capslock_off = 0`, then `Shift+CapsLock` turns the real CapsLock on and
  off. If Windows is set to turn Caps Lock off with the Shift key (Settings,
  Time & language, Typing, Advanced keyboard settings, Input language hot
  keys), vim mouse cannot turn it off; `vim.log` says so with `log = 1`.
- **The computer did not shut down at the scheduled time.** It was asleep
  then (a balloon says "Shutdown skipped"), vim mouse was quit or updated in
  between (a shutdown chosen in the private PC settings is not saved), or an app with
  unsaved work asked to save it: answer it, or set `shutdown_force = 1`. With
  `log = 1`, `vim.log` has a "shutdown:" line for each step.
- **Start automatically at login.** On by default since 2026-12-03, and at sign-in itself since 2026-12-13: `Aimon.exe`
  registers a per-user Task Scheduler task named `Aimon` at start (a sign-in trigger, no administrator rights, hidden), so she
  is up as Windows signs you in, not the 20-30 seconds later that a Run value waits for Explorer. The old value `vim mouse`
  under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` moves into the task and is deleted; it is written again only
  when the Task Scheduler refuses the task (a notice says so), and never beside the task. Turn it off with
  **Windows 시작 시 자동 실행** (아이몬 메뉴 → 설정 → 이 PC, or the PC's menu in 내 기기; that deletes the task, and off is
  remembered as `StartupOff = 1` under `HKCU\Software\vim mouse`) or, for the Run value, in Task Manager / Settings → Apps →
  Startup (Windows keeps that switch itself; Aimon respects it, and turning it on in Aimon clears it). The task is listed
  in Task Scheduler, not under Startup apps. A copy named other than `Aimon.exe` (a test build) never registers itself.
- **Something is wrong.** Set `log = 1` in `Aimon.ini` and read `vim.log` in the
  same folder as the settings file.

## Building

Use MinGW.org GCC 6.3 (32-bit, `C:\MinGW\bin\gcc`). From the source directory:

```
mingw32-make
```

or double-click `build.bat`, which finds MinGW in `C:\MinGW` or `C:\msys64\mingw32`
and falls back to calling `gcc` directly. Every push to `master` rebuilds
`Aimon.exe` on GitHub Actions and publishes it to the
[latest release](https://github.com/kiiwoom8/aimon/releases/latest); pushing a `v*`
tag publishes a versioned release.

### Releases and the public mirror

Every release is also published to the public repository
[kiiwoom8/aimon-releases](https://github.com/kiiwoom8/aimon-releases) (`tools/mirror_release.sh`, at the end of
`release.yml` and `android.yml`), with the web page's pet pictures in its `main`. The PC, the phone and the web page
read it first and fall back to this repository, so this repository can become private once every installed copy has
updated past 2026-12-03. The mirror needs the Actions secret `RELEASES_TOKEN`: a fine-grained personal access token
for kiiwoom8/aimon-releases only with Contents read and write. Without it the release still publishes here and the
mirror step only warns.

The build uses `-std=gnu11` and `-mwindows`. The version lives in `version.h`;
`vim.rc` embeds the icon (`vim.ico`), the manifest (`vim.manifest`, which brings
in Common Controls v6, per-monitor DPI and the supported Windows versions) and
the version info. Regenerate the icon with `mingw32-make icon` after changing
its drawing code. A GitHub Actions build check (`build.yml`) compiles 32-bit and
64-bit with `-Werror` on every branch except `master` and on pull requests.
`mingw32-make alarm-test` builds `tools\alarm_test.exe`, which checks when the alarms ring, with a made clock (no sound, window or server).
`mingw32-make calrem-test` builds `tools\calrem_test.exe`, the same for the 달력 reminder cards.

`mingw32-make slots-test` builds `tools\slots_test.exe`, which checks the 30-slot config reading, in-place line saving and the Drive copy's `format = 2`.
`mingw32-make shutdown-test` builds `tools\shutdown_test.exe`, which checks the
scheduled shutdown's timing against a fake clock and never shuts down.
`mingw32-make uiaccess` builds `vim-uiaccess.exe`, the UIAccess build (see
"Hints on the Start menu and notifications"), which only runs signed and
installed by `tools\uiaccess_setup.ps1`.

Source layout:

- `main.c` - entry point, single instance, DPI awareness, main window, message
  routing, settings watcher, logging
- `config.c` - settings file defaults/parsing, key-name formatting, text
  shortcut table
- `input.c` - low-level keyboard hook, mouse mode, movement, Alt scrolling,
  text shortcut typing, sleep/lock handling
- `hint.c` - click-hint overlay
- `uia.c` - UI Automation: clickable-element scan, Alt scroll targets,
  text-field detection for bare keys
- `tray.c` - tray icon and menu, help window, start with Windows
- `snippet.c` - text shortcut editor window
- `update.c` - self-update: the hourly silent check, 업데이트 확인, the state for the web page's 이 PC card
- `shutdown.c` - scheduled shutdown: the schedule, the countdown window,
  turning the computer off
- `common.h` - shared contract between modules
- `version.h` - version numbers and strings, shared by the code and `vim.rc`
- `vim.rc`, `vim.manifest`, `vim.ico` - icon, manifest and version resources;
  `vim.uiaccess.manifest` is the manifest of the UIAccess build
- `tools/uiaccess_setup.ps1` - signs and installs the UIAccess build

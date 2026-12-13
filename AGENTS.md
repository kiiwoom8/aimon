# vim mouse

Windows C program (MinGW, Win32 API): vim-style keyboard control of the mouse,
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
- Code must build with both MinGW.org GCC 6.3 and mingw-w64 (CI, `-Werror`,
  32 and 64 bit); guard newer constants with `#ifndef`.
- A `vim.exe` that vanished with no Application Error in the event log was
  ended from outside, not crashed (HISTORY phase 27). Quit it with
  `tools/vim_post quit`, never leave it killed; `leave_starters_job` and the
  run record in `main.c` stay.
- A key or setting change also updates `config.c` defaults, parsing and
  template, the help window (`tray.c`), `README.md`, and `HISTORY.md`.

## Git

Always push finished work to `master` (the default branch; there is no
`main`). Every push to `master` rebuilds `vim.exe` and republishes the
rolling `latest` release (`release.yml`), so build-check before pushing.

After a push, wait for its CI with `. tools/py.sh && "$PY" -X utf8 C:/Users/kiiwo/me/tools/ci_wait.py` (in the background,
from this folder; a bare `python` may be the Store stub): it ends when every run of `HEAD` is done and exits 0 (passed,
or nothing ran), 1 (failed), 2 (its 20-minute cap), 3 (superseded by a newer push) or 4 (GitHub API errors).
Never write a poll by hand: a loop that waits for a fixed number of runs never ends, because path filters start only
some of the workflows (a 27-minute wait on a 4-minute CI, 2026-12-13).

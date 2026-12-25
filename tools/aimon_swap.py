#!/usr/bin/env python3
"""Put a new local build of Aimon on screen in place of the running one; she is gone about a second, not a minute.

    python tools/aimon_swap.py              build (mingw32-make), let Windows check the new exe, then swap
    python tools/aimon_swap.py --no-build   swap to the Aimon.exe already built

Windows checks a program it has never seen inside CreateProcess, before any of its code runs: 58-67 s for every new
Aimon build on Kim's PC (2026-12-06; never-seen copies of the real build with and without the bundled Nyamo pack,
2.7 and 18.6 MB alike; a tiny program 0.5 s; the same bytes again 0.1 s, renamed too). Started right after a kill or a
quit, a new build left her off screen for that minute, and no loading screen can cover it: the program is not running
yet. So the check runs first (`Aimon.exe --probe` ends at once, as the self-update's `probe_new_exe` does) while the
old Aimon still shows her; then the old one quits cleanly (`tools/vim_post.exe quit`: the pointer and the touchpad
come back, and the next start finds no "ended from outside" run) and the new one starts.

The running Aimon's file can be renamed but not rewritten, so before building it becomes Aimon.exe.old; the new
Aimon deletes that file when it starts (update.c update_cleanup), which is also how this tool sees that it started.
Windows only; standard library only.
"""
import argparse
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / "Aimon.exe"
OLD = ROOT / "Aimon.exe.old"
POST = ROOT / "tools" / "vim_post.exe"


def running() -> int:
    """How many Aimon.exe processes run (the app and its guard; a renamed file keeps its first name here)."""
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq Aimon.exe", "/FO", "CSV", "/NH"],
                         capture_output=True, text=True).stdout
    return sum(1 for line in out.splitlines() if line.startswith('"Aimon.exe"'))


def main_up() -> bool:
    """Aimon itself runs (exit code 0 of `vim_post alive`); its alarm guard alone is not it."""
    code = subprocess.run([str(POST), "alive"], capture_output=True).returncode
    if code not in (0, 1):   # an old vim_post.exe does not know `alive` (2): the swap would start a new build beside a running one
        sys.exit(f"tools/vim_post.exe answered {code} to `alive`: it is older than the source; run mingw32-make tools/vim_post.exe")
    return code == 0


def in_use(path: Path) -> bool:
    try:
        with open(path, "ab"):
            return False
    except FileNotFoundError:
        return False
    except PermissionError:
        return True


def wait_for(test, seconds: float) -> bool:
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if test():
            return True
        time.sleep(0.2)
    return test()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--no-build", action="store_true", help="swap to the Aimon.exe already built")
    args = ap.parse_args()
    if os.name != "nt":
        sys.exit("aimon_swap.py runs on Windows")

    if not args.no_build:
        if in_use(EXE):
            if OLD.exists():
                try:
                    OLD.unlink()
                except PermissionError:
                    sys.exit("Aimon.exe and Aimon.exe.old both run: quit Aimon (tools/vim_post.exe quit) first")
            EXE.rename(OLD)
            print("the running Aimon.exe is now Aimon.exe.old")
        built = time.monotonic()
        # -j: the 43 sources compile side by side (a cold build 5 min 37 s one by one, 41 s with 16 jobs; 2026-12-12)
        if subprocess.run(["mingw32-make", f"-j{os.cpu_count() or 4}"], cwd=ROOT).returncode:
            return 1
        print(f"built in {time.monotonic() - built:.1f} s")
    if not EXE.exists():
        sys.exit("no Aimon.exe: build it first")
    if subprocess.run(["mingw32-make", "tools/vim_post.exe"], cwd=ROOT).returncode:   # always: an old one does not know `alive`
        return 1

    t = time.monotonic()
    subprocess.run([str(EXE), "--probe"], timeout=180)
    print(f"Windows checked the new build in {time.monotonic() - t:.1f} s (she stayed on screen meanwhile)")

    was_up = main_up()
    if was_up:
        # her alarm guard (Aimon.exe --alarms) stays: the quit hands the alarms to it, and the new build takes them back from it
        subprocess.run([str(POST), "quit"], capture_output=True)
        if not wait_for(lambda: not main_up(), 20):
            sys.exit("the running Aimon did not quit within 20 s; the new build was not started")
    gone = time.monotonic()
    os.startfile(str(EXE))   # as a double click; Aimon leaves the starter's job itself (main.c leave_starters_job)
    had_old = OLD.exists()
    started = wait_for(lambda: main_up() and not (had_old and OLD.exists()), 20)
    # No Aimon to quit is worth a line of its own: on 2026-12-25 Microsoft Defender had quarantined the build this tool
    # started 14 minutes before, and "after the old one quit" hid that nothing was running (HISTORY section 5).
    after = "after the old one quit" if was_up else ("after its start; no Aimon was running before it (if one should "
                                                     "have been: vim.log, then Windows Security's protection history)")
    print(f"the new build {'started' if started else 'did NOT start'} {time.monotonic() - gone:.1f} s {after}")
    return 0 if started else 1


if __name__ == "__main__":
    sys.exit(main())

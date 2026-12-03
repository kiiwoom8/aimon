#!/usr/bin/env python3
"""check_store_build.py <Aimon.exe> <Aimon-store.exe>

release.yml builds the Microsoft Store flavour (make EXTRA_CFLAGS=-DAIMON_STORE) after the normal build. Only the Store
flavour carries the marker in update.c (`g_store_marker`, under #ifdef AIMON_STORE); fail if the flags did not take (a
stale object file would give a Store package that updates itself, which Store policy forbids). The update card's Store
line is no marker any more: it sits in aimon_text.c's table, which both flavours compile.
"""
import sys

MARK = b"AIMON-STORE-FLAVOUR: no self-update"


def main():
    normal, store = (open(p, "rb").read() for p in sys.argv[1:3])
    if MARK in normal:
        sys.exit("the normal Aimon.exe carries the Store marker: AIMON_STORE leaked into it")
    if MARK not in store:
        sys.exit("Aimon-store.exe lacks the Store marker: it was not built with -DAIMON_STORE")
    print("store flavour ok")


if __name__ == "__main__":
    main()

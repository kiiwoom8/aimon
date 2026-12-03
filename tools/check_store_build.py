#!/usr/bin/env python3
"""check_store_build.py <Aimon.exe> <Aimon-store.exe>

release.yml builds the Microsoft Store flavour (make EXTRA_CFLAGS=-DAIMON_STORE) after the normal build. Only the Store
flavour carries the update card's line "Microsoft Store가 업데이트해요" (update.c, UST_STORE); fail if the flags did not
take (a stale object file would give a Store package that updates itself, which Store policy forbids).
"""
import sys

LINE = "Microsoft Store가 업데이트해요".encode("utf-16-le")


def main():
    normal, store = (open(p, "rb").read() for p in sys.argv[1:3])
    if LINE in normal:
        sys.exit("the normal Aimon.exe carries the Store line: AIMON_STORE leaked into it")
    if LINE not in store:
        sys.exit("Aimon-store.exe lacks the Store line: it was not built with -DAIMON_STORE")
    print("store flavour ok")


if __name__ == "__main__":
    main()

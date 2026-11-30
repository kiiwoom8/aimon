#!/usr/bin/env python3
"""Call the z server's Tailmon presence functions (server/Code.js).

Reads the device key from %USERPROFILE%\\.config\\me\\z-device-key (written by z
pairing) and never prints it. Mirrors v's tailmon_presence.c: the same Apps
Script endpoint, a POST {"fn": name, "args": [...], "t": <device key>}.

Usage:
  python tools/tailmon_call.py get
  python tools/tailmon_call.py claim <device> <kind> <name> <reason> [state-json]
  python tools/tailmon_call.py send <from> <toKind> [state-json]
  python tools/tailmon_call.py renew <device> <seq> [state-json]
  python tools/tailmon_call.py wait [since] [ms]     # dbWait for tailmon/presence

claim example (never against the live server unless the owner asks):
  python tools/tailmon_call.py claim android:000000000000 android TestPhone input

Exit code 0 on a JSON answer from the server, 2 on a local/HTTP/network error.
"""
import json
import os
import sys
import urllib.request

URL = ("https://script.google.com/macros/s/"
       "AKfycbxwj-mGgYm49r85I8YaZrTEPAb7qeL3ylEKBtpx0VwHN9-NIEIlEsSKuYaZrot3-G0n/exec")
KEY_PATH = os.path.join(os.path.expanduser("~"), ".config", "me", "z-device-key")
SKIP = "^(?!tailmon/presence$).*"


def read_key():
    try:
        with open(KEY_PATH, "r", encoding="utf-8-sig") as f:
            key = f.read().strip()
    except OSError as e:
        sys.exit("cannot read the device key file: %s" % e)
    if not key:
        sys.exit("the device key file is empty")
    return key


def call(fn, args, key):
    body = json.dumps({"fn": fn, "args": args, "t": key}).encode("utf-8")
    req = urllib.request.Request(URL, data=body,
                                 headers={"Content-Type": "text/plain;charset=utf-8"})
    try:
        with urllib.request.urlopen(req, timeout=40) as resp:
            text = resp.read().decode("utf-8", "replace")
    except Exception as e:  # network, DNS, HTTP status, timeout
        sys.exit("request failed: %s" % e)
    try:
        return json.loads(text)
    except ValueError:
        sys.exit("not JSON from z: %s" % text[:300])


def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    cmd = argv[1].lower()
    key = read_key()

    if cmd == "get":
        out = call("tailmonGet", [], key)
    elif cmd == "claim":
        if len(argv) < 6:
            sys.exit("claim <device> <kind> <name> <reason> [state-json]")
        state = argv[6] if len(argv) > 6 else ""
        out = call("tailmonClaim", [argv[2], argv[3], argv[4], argv[5], state], key)
    elif cmd == "send":
        if len(argv) < 4:
            sys.exit("send <from> <toKind> [state-json]")
        state = argv[4] if len(argv) > 4 else ""
        out = call("tailmonSend", [argv[2], argv[3], state], key)
    elif cmd == "renew":
        if len(argv) < 4:
            sys.exit("renew <device> <seq> [state-json]")
        state = argv[4] if len(argv) > 4 else ""
        out = call("tailmonRenew", [argv[2], int(argv[3]), state], key)
    elif cmd == "wait":
        since = int(argv[2]) if len(argv) > 2 else 0
        ms = int(argv[3]) if len(argv) > 3 else 25000
        out = call("dbWait", [since, SKIP, "", ms], key)
    else:
        sys.exit(__doc__)

    print(json.dumps(out, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

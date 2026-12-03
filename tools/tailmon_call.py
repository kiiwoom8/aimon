"""Call the Aimon presence API as the current Windows device. See docs/SERVER.md."""
import argparse
import json
import os
from pathlib import Path
import re
import sys

from server_test import call


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    commands.add_parser("get", help="show the account's current pet location")
    claim = commands.add_parser("claim")
    claim.add_argument("reason", choices=["input", "unlock", "lease", "first", "summon"])
    send = commands.add_parser("send")
    send.add_argument("kind", choices=["pc", "android"])
    renew = commands.add_parser("renew")
    renew.add_argument("seq", type=int)
    for command in (claim, send, renew):
        command.add_argument("state", nargs="?", default="")
    commands.add_parser("release", help="let the next holder show her (only for the device in `from`)")
    summon = commands.add_parser("summon", help="bring her to a device of the account (empty: this one)")
    summon.add_argument("device", nargs="?", default="")
    commands.add_parser("webcode", help="a one-time link (2 minutes) that opens the web page signed in, for checks")
    wait = commands.add_parser("wait")
    wait.add_argument("since", type=int, nargs="?", default=0)
    wait.add_argument("ms", type=int, nargs="?", default=25000)
    opts = vars(cli.parse_args())
    command = opts.pop("command")
    path = Path(os.environ.get("APPDATA", "")) / "Aimon" / "device"
    try:
        lines = path.read_text(encoding="ascii").splitlines()
        if len(lines) < 3 or not re.fullmatch(r"ak1\.[0-9a-f]{64}", lines[0]):
            cli.exit(2, "Aimon device registration is missing or incomplete.\n")
        fn = {"get": "presence", "webcode": "webCode"}.get(command, command)
        result = call(fn, *opts.values(), key=lines[0])
    except (OSError, ValueError) as e:
        cli.exit(2, f"Aimon request failed: {e}\n")
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0 if result.get("ok") else 1


if __name__ == "__main__":
    sys.exit(main())

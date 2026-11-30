#!/usr/bin/env bash
# Pushes the Aimon server (server/, docs/SERVER.md) and its Google sign-in page (server-login/) to their Apps Script
# projects and moves each one's single web app deployment to a new version, so the addresses in every client stay
# the same:
#   API      https://script.google.com/macros/s/$DEPLOYMENT/exec        (anonymous, runs as the owner)
#   sign-in  https://script.google.com/macros/s/$LOGIN_DEPLOYMENT/exec  (any Google user, runs as that user)
# Both projects get secret.js (the sign-in HMAC secret from ~/.config/aimon/login-secret; never in git) for the push
# only. Then runs tools/server_test.py against the API. Needs a clasp login (npx @google/clasp@2.4.2 login).
#
#   tools/deploy_server.sh ["description"]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPLOYMENT=AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow
LOGIN_DEPLOYMENT=AKfycbytKLFDVf8lfg4mc7qAu3tL1iOmQvhRdsbRYBREpnzQ49c4QyjrSDIiNywo9SsYWzMg
SECRET_FILE="$HOME/.config/aimon/login-secret"
CLASP=${CLASP:-npx -y @google/clasp@2.4.2}
DESC=${1:-"$(git -C "$ROOT" rev-parse --short HEAD) $(git -C "$ROOT" log -1 --pretty=%s | cut -c1-80)"}
[ -s "$SECRET_FILE" ] || { echo "$SECRET_FILE is missing: copy it from the PC that has it (never from git)" >&2; exit 1; }
SECRET=$(tr -d ' \r\n' < "$SECRET_FILE")
[[ "$SECRET" =~ ^[0-9a-f]{64}$ ]] || { echo "$SECRET_FILE: expected 64 hex digits" >&2; exit 1; }
trap 'rm -f "$ROOT/server/secret.js" "$ROOT/server-login/secret.js"' EXIT
grep -q '"access": "ANYONE_ANONYMOUS"' "$ROOT/server/appsscript.json" || { echo "server/appsscript.json: the web app must be ANYONE_ANONYMOUS" >&2; exit 1; }
grep -q '"executeAs": "USER_ACCESSING"' "$ROOT/server-login/appsscript.json" || { echo "server-login/appsscript.json: the sign-in page must run as the user" >&2; exit 1; }
for d in server-login server; do
  echo "var LOGIN_SECRET = '$SECRET';" > "$ROOT/$d/secret.js"
  (cd "$ROOT/$d" && $CLASP push --force)
done
(cd "$ROOT/server-login" && $CLASP deploy --deploymentId "$LOGIN_DEPLOYMENT" --description "$DESC")
(cd "$ROOT/server" && $CLASP deploy --deploymentId "$DEPLOYMENT" --description "$DESC")
rm -f "$ROOT/server/secret.js" "$ROOT/server-login/secret.js"
PY=${PY:-python}
"$PY" -X utf8 "$ROOT/tools/server_test.py"

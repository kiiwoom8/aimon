#!/usr/bin/env bash
# Pushes the Aimon server (server/, docs/SERVER.md) and its Google sign-in page (server-login/) to their Apps Script
# projects and moves each one's single web app deployment to a new version, so the addresses in every client stay
# the same:
#   API      https://script.google.com/macros/s/$DEPLOYMENT/exec        (anonymous, runs as the owner)
#   sign-in  https://script.google.com/macros/s/$LOGIN_DEPLOYMENT/exec  (any Google user, runs as that user)
# Both projects get secret.js (the sign-in HMAC secret from ~/.config/aimon/login-secret; never in git) for the push
# only. Then waits until the moved API deployment answers (a deployment moved to a new version answers 403 for a
# minute or more) and runs tools/server_test.py against it. Needs a clasp login (npx @google/clasp@2.4.2 login).
# Apps Script infers the OAuth scopes from the source text, comments included: a server file that names a service
# needing a new scope locks every visitor out ("access denied") until the owner authorises it in the editor, so the
# push stops first when server/ names one (2026-12-01).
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
# Admins (the owner): the SHA-256 hex of each lower-cased, trimmed, non-empty line of ~/.config/aimon/admins (optional).
# server/Code.js's isAdmin_ compares them with hash_(email); only server/secret.js needs the list, and the addresses
# themselves are never in git. No file (or an empty one) writes an empty list.
PY=${PY:-python}
ADMINS_FILE="$HOME/.config/aimon/admins"
ADMIN_HASHES='[]'
if [ ! -s "$ADMINS_FILE" ]; then
  # 2026-12-03: a deploy from a PC without the file took the owner's admin rights away silently
  echo "WARNING: $ADMINS_FILE is missing or empty: this deploy leaves NO admin (the owner loses 관리자 forms)." >&2
  echo "         Put the owner's Google address in it (one per line) and deploy again." >&2
fi
if [ -s "$ADMINS_FILE" ]; then
  ADMIN_HASHES=$("$PY" -c 'import hashlib,json,sys
hs=[]
for line in open(sys.argv[1], encoding="utf-8"):
    e=line.strip().lower()
    if e: hs.append(hashlib.sha256(e.encode("utf-8")).hexdigest())
print(json.dumps(hs))' "$ADMINS_FILE")
fi
# The VM's backup secret (Ops.js, docs/SERVER.md "Operations"): made once, kept in ~/.config/aimon/backup-secret, written
# into server/secret.js as BACKUP_SECRET and installed on the VM by tools/deploy_web.sh. Never in git. The owner's address
# (the first line of the admins file) is the contact the admin view and the privacy page show: CONTACT_EMAIL.
BACKUP_FILE="$HOME/.config/aimon/backup-secret"
if [ ! -s "$BACKUP_FILE" ]; then
  "$PY" -c 'import secrets; print(secrets.token_hex(32))' > "$BACKUP_FILE"
  chmod 600 "$BACKUP_FILE" 2>/dev/null || true
  echo "made $BACKUP_FILE (the VM gets it from tools/deploy_web.sh)"
fi
BACKUP_SECRET=$(tr -d ' \r\n' < "$BACKUP_FILE")
[[ "$BACKUP_SECRET" =~ ^[0-9a-f]{64}$ ]] || { echo "$BACKUP_FILE: expected 64 hex digits" >&2; exit 1; }
CONTACT=""
[ -s "$ADMINS_FILE" ] && CONTACT=$(grep -v '^[[:space:]]*$' "$ADMINS_FILE" | head -1 | tr -d ' \r\n' | tr 'A-Z' 'a-z')
# the API uses only PropertiesService, CacheService, LockService, Utilities, ContentService and HtmlService
if grep -nE '\b(UrlFetchApp|SpreadsheetApp|DriveApp|GmailApp|MailApp|DocumentApp|SlidesApp|FormApp|CalendarApp|ContactsApp|ScriptApp|Session|Jdbc|BigQuery|Drive)\b' \
     "$ROOT"/server/*.js "$ROOT"/server/*.html; then
  echo "server/ names an Apps Script service the API has no scope for (above; comments count): every call would fail" \
       "until the owner authorises it in the editor. Reword it, or authorise first and add it here." >&2
  exit 1
fi
# the offline server tests first: a change that breaks the handoff or the community never goes live
node "$ROOT/tools/presence_test.mjs"
node "$ROOT/tools/community_test.mjs"
node "$ROOT/tools/aimon_name_test.mjs"
node "$ROOT/tools/ops_test.mjs"
node "$ROOT/tools/pet_settings_test.mjs"
node "$ROOT/tools/relay_rules_test.mjs" 200
"$PY" -X utf8 "$ROOT/tools/relay_test.py"
"$PY" -X utf8 "$ROOT/tools/agenda_test.py"
node "$ROOT/tools/battle_test.mjs"
node "$ROOT/tools/social_test.mjs"
node "$ROOT/tools/notes_test.mjs"
node "$ROOT/tools/plus_test.mjs"
node "$ROOT/tools/pvp_test.mjs"   # also fails when server/Species.js is out of date
node "$ROOT/tools/api_vm_test.mjs"   # the API on the VM, the same server files over a durable store, and the cutover tool
# the API on the VM (web/api/aimon-api.mjs) runs the same server files with the same secrets: the same text as server/secret.js,
# kept in ~/.config/aimon/api-secret.js (mode 600, never in git) for tools/deploy_web.sh, which installs it as /etc/aimon/api-secret.js
API_SECRET_FILE="$HOME/.config/aimon/api-secret.js"
( umask 077
  { echo "var LOGIN_SECRET = '$SECRET';"
    echo "var ADMIN_HASHES = $ADMIN_HASHES;"
    echo "var BACKUP_SECRET = '$BACKUP_SECRET';"
    echo "var CONTACT_EMAIL = '$CONTACT';"; } > "$API_SECRET_FILE" )
for d in server-login server; do
  echo "var LOGIN_SECRET = '$SECRET';" > "$ROOT/$d/secret.js"
  if [ "$d" = server ]; then
    echo "var ADMIN_HASHES = $ADMIN_HASHES;" >> "$ROOT/$d/secret.js"
    echo "var BACKUP_SECRET = '$BACKUP_SECRET';" >> "$ROOT/$d/secret.js"
    echo "var CONTACT_EMAIL = '$CONTACT';" >> "$ROOT/$d/secret.js"
  fi
  (cd "$ROOT/$d" && $CLASP push --force)
done
(cd "$ROOT/server-login" && $CLASP deploy --deploymentId "$LOGIN_DEPLOYMENT" --description "$DESC")
(cd "$ROOT/server" && $CLASP deploy --deploymentId "$DEPLOYMENT" --description "$DESC")
rm -f "$ROOT/server/secret.js" "$ROOT/server-login/secret.js"
URL="https://script.google.com/macros/s/$DEPLOYMENT/exec"
good=0
for i in $(seq 1 40); do   # up to 10 minutes, until 4 answers in a row (some frontends keep answering 403 a while)
  code=$(curl -sS -A aimon-deploy -H 'Content-Type: text/plain;charset=utf-8' --data '{"fn":"hello","args":[]}' \
         -o /dev/null -w '%{http_code}' "$URL" || true)
  if [ "$code" = 302 ] || [ "$code" = 200 ]; then good=$((good + 1)); else good=0; fi
  [ "$good" -ge 4 ] && break
  echo "the API answers $code ($good in a row); waiting for the new version"
  sleep 15
done
PY=${PY:-python}
# the web page's own host (the Oracle VM) gets this commit's page once the API it calls is live
PY="$PY" bash "$ROOT/tools/deploy_web.sh"
# the live test goes through the VM's address: it answers in both modes (proxy to Apps Script, or local from its own store), and
# after the cutover Apps Script answers only `moved`
"$PY" -X utf8 "$ROOT/tools/server_test.py"

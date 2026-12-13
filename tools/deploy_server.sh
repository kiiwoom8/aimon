#!/usr/bin/env bash
# Deploys the Aimon server (server/, docs/SERVER.md): the offline tests, the API's secrets (~/.config/aimon/api-secret.js),
# then tools/deploy_web.sh, which puts the server files, the API host and the web page on the Oracle VM, and last
# tools/server_test.py against the live address. The API lives on the VM since the cutover of 2026-12-04, so nothing goes
# to Apps Script (its API is frozen; a push there served nobody and waited up to 10 minutes for the moved deployment).
#
# The Google sign-in page (server-login/) is still an Apps Script project: AIMON_LOGIN_PUSH=1 also pushes it and moves its
# single deployment (a clasp login: npx @google/clasp@2.4.2 login); only needed when server-login/ changed.
#   sign-in  https://script.google.com/macros/s/$LOGIN_DEPLOYMENT/exec  (any Google user, runs as that user)
#
#   tools/deploy_server.sh ["description"]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOGIN_DEPLOYMENT=AKfycbytKLFDVf8lfg4mc7qAu3tL1iOmQvhRdsbRYBREpnzQ49c4QyjrSDIiNywo9SsYWzMg
SECRET_FILE="$HOME/.config/aimon/login-secret"
CLASP=${CLASP:-npx -y @google/clasp@2.4.2}
DESC=${1:-"$(git -C "$ROOT" rev-parse --short HEAD) $(git -C "$ROOT" log -1 --pretty=%s | cut -c1-80)"}
[ -s "$SECRET_FILE" ] || { echo "$SECRET_FILE is missing: copy it from the PC that has it (never from git)" >&2; exit 1; }
SECRET=$(tr -d ' \r\n' < "$SECRET_FILE")
[[ "$SECRET" =~ ^[0-9a-f]{64}$ ]] || { echo "$SECRET_FILE: expected 64 hex digits" >&2; exit 1; }
trap 'rm -f "$ROOT/server/secret.js" "$ROOT/server-login/secret.js"' EXIT
# Admins (the owner): the SHA-256 hex of each lower-cased, trimmed, non-empty line of ~/.config/aimon/admins (optional).
# server/Code.js's isAdmin_ compares them with hash_(email); only server/secret.js needs the list, and the addresses
# themselves are never in git. No file (or an empty one) writes an empty list.
. "$ROOT/tools/py.sh"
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
# the API uses only PropertiesService, CacheService, LockService, Utilities, ContentService and HtmlService: the services
# web/api/gas-env.mjs gives the server files on the VM
if grep -nE '\b(UrlFetchApp|SpreadsheetApp|DriveApp|GmailApp|MailApp|DocumentApp|SlidesApp|FormApp|CalendarApp|ContactsApp|ScriptApp|Session|Jdbc|BigQuery|Drive)\b' \
     "$ROOT"/server/*.js "$ROOT"/server/*.html; then
  echo "server/ names a service the API host does not give (above; web/api/gas-env.mjs): every call would fail." \
       "Reword it, or add the service to gas-env.mjs and here." >&2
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
node "$ROOT/tools/alarms_test.mjs"
node "$ROOT/tools/cal_test.mjs"
node "$ROOT/tools/cal_cycle_test.mjs"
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
if [ "${AIMON_LOGIN_PUSH:-0}" = 1 ]; then   # the sign-in page only, on request (it needs LOGIN_SECRET)
  grep -q '"executeAs": "USER_ACCESSING"' "$ROOT/server-login/appsscript.json" || { echo "server-login/appsscript.json: the sign-in page must run as the user" >&2; exit 1; }
  echo "var LOGIN_SECRET = '$SECRET';" > "$ROOT/server-login/secret.js"
  (cd "$ROOT/server-login" && $CLASP push --force)
  (cd "$ROOT/server-login" && $CLASP deploy --deploymentId "$LOGIN_DEPLOYMENT" --description "$DESC")
  rm -f "$ROOT/server-login/secret.js"
fi
. "$ROOT/tools/py.sh"
# the VM: the server files and the API host (restarted only when they changed), then the page that calls them
PY="$PY" bash "$ROOT/tools/deploy_web.sh"
# the live test goes through the VM's address
"$PY" -X utf8 "$ROOT/tools/server_test.py"

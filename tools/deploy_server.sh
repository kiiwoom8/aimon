#!/usr/bin/env bash
# Pushes server/ (the Aimon server, docs/SERVER.md) to its Apps Script project and moves the one public web app
# deployment to a new version, so the address in every client stays the same:
#   https://script.google.com/macros/s/$DEPLOYMENT/exec
# Then runs tools/server_test.py against it. Needs a clasp login (npx @google/clasp@2.4.2 login).
#
#   tools/deploy_server.sh ["description"]
set -euo pipefail
cd "$(dirname "$0")/../server"
DEPLOYMENT=AKfycbzxI1pt8vj1QUu3Myk-oUlqfne5m7gugq9moTC_I_nXE1gGliHpuP9QF4lKvWrL-aa0ow
CLASP=${CLASP:-npx -y @google/clasp@2.4.2}
DESC=${1:-"$(git rev-parse --short HEAD) $(git log -1 --pretty=%s | cut -c1-80)"}
grep -q '"access": "ANYONE_ANONYMOUS"' appsscript.json || { echo "appsscript.json: the web app must be ANYONE_ANONYMOUS" >&2; exit 1; }
$CLASP push --force
$CLASP deploy --deploymentId "$DEPLOYMENT" --description "$DESC"
cd ..
PY=${PY:-python}
"$PY" -X utf8 tools/server_test.py

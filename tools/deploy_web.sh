#!/usr/bin/env bash
# Builds the Aimon web page (tools/build_web.py) and copies it to its host, the Oracle VM (docs/SERVER.md "The web
# page"), then checks the live page answers with this build. tools/deploy_server.sh runs it after the API deploy, so the
# page never calls a server function that is not live yet; run it alone for a page-only change.
#   AIMON_VM      ssh target (default ubuntu@132.145.120.208)
#   AIMON_VM_KEY  ssh key (default: the first of ~/.ssh/me_usage_oci, ~/.ssh/me_usage_oci_book)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PY=${PY:-python}
VM=${AIMON_VM:-ubuntu@132.145.120.208}
PAGE=https://aimon-132-145-120-208.sslip.io/
KEY=${AIMON_VM_KEY:-}
if [ -z "$KEY" ]; then
  for k in "$HOME/.ssh/me_usage_oci" "$HOME/.ssh/me_usage_oci_book"; do [ -f "$k" ] && { KEY=$k; break; }; done
fi
[ -n "$KEY" ] || { echo "no ssh key for the VM (AIMON_VM_KEY, ~/.ssh/me_usage_oci): see docs/SERVER.md" >&2; exit 1; }
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
"$PY" -X utf8 "$ROOT/tools/build_web.py" "$OUT" >/dev/null
SSH=(ssh -i "$KEY" -o BatchMode=yes -o ConnectTimeout=15)
# upload beside the live files (.next, hidden by the Caddyfile), move the assets in, index.html last by one rename:
# a visitor never gets a page whose icons are missing or half a page
"${SSH[@]}" "$VM" 'rm -rf /var/www/aimon/.next && mkdir -p /var/www/aimon/.next'
scp -q -i "$KEY" -o BatchMode=yes -r "$OUT"/. "$VM:/var/www/aimon/.next/"
"${SSH[@]}" "$VM" 'set -e; cd /var/www/aimon/.next
  find . -mindepth 1 -type d -exec mkdir -p ../{} \;
  find . -type f ! -path ./index.html -exec mv -f {} ../{} \;
  mv -f index.html ../index.html; cd ..; rm -rf .next'
want=$(sha256sum "$OUT/index.html" | cut -c1-64)
got=$(curl -fsS "$PAGE" | sha256sum | cut -c1-64) || got=none
[ "$want" = "$got" ] || { echo "the live page differs from this build ($PAGE)" >&2; exit 1; }
echo "web page live: $PAGE"

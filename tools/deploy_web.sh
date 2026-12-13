#!/usr/bin/env bash
# Builds the Aimon web page (tools/build_web.py) and copies it to its host, the Oracle VM (docs/SERVER.md "The web
# page"), then checks the live page answers with this build. tools/deploy_server.sh runs it after the API deploy, so the
# page never calls a server function that is not live yet; run it alone for a page-only change. It also installs the
# relay (web/relay.py, web/aimon-relay.service, web/Caddyfile; docs/SERVER.md "Relay"), the parcels (web/parcel.py, web/aimon-parcel.service; docs/SERVER.md "Parcels") and the agenda service
# (web/agenda.py, web/aimon-agenda.service) and the social uploads (web/social.py, web/aimon-social.service) and restarts or reloads each only when it changed, then checks
# https://.../relay/ping and .../agenda/ping. The API (web/api/*.mjs, server/*.js but never secret.js, web/aimon-api.service, the secrets
# of ~/.config/aimon/api-secret.js that deploy_server.sh writes; docs/SERVER.md "The API on the VM") is installed the same way and checked at
# .../api/ping; its mode file /etc/aimon/api-mode is made `proxy` when missing and never changed here (tools/api_cutover.py does that). The same run installs the VM's operations (web/aimon-ops.py and its backup
# and health timers, the backup secret from ~/.config/aimon/backup-secret, the Google OAuth client of the agenda service from ~/.config/aimon/google-oauth.json when it exists; docs/SERVER.md "Operations"). The first time
# on a VM without the relay, run web/vm_setup.sh.
#   AIMON_VM      ssh target (default ubuntu@132.145.120.208)
#   AIMON_VM_KEY  ssh key (default: the first of ~/.ssh/me_usage_oci, ~/.ssh/me_usage_oci_book)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
. "$ROOT/tools/py.sh"
VM=${AIMON_VM:-ubuntu@132.145.120.208}
PAGE=https://aimon-132-145-120-208.sslip.io/
KEY=${AIMON_VM_KEY:-}
if [ -z "$KEY" ]; then
  for k in "$HOME/.ssh/me_usage_oci" "$HOME/.ssh/me_usage_oci_book"; do [ -f "$k" ] && { KEY=$k; break; }; done
fi
[ -n "$KEY" ] || { echo "no ssh key for the VM (AIMON_VM_KEY, ~/.ssh/me_usage_oci): see docs/SERVER.md" >&2; exit 1; }
OUT=$(mktemp -d)
RT=$(mktemp -d)
RA=$(mktemp -d)   # the API's files (directories), copied apart from the flat ones in $RT
trap 'rm -rf "$OUT" "$RT" "$RA"' EXIT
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
# the relay and its Caddy route: copied, installed and restarted / reloaded only when different from what runs
# (line ends: a Windows checkout has CRLF, which a systemd unit and Caddy must not get)
OPS_FILES="aimon-ops.py aimon-backup.service aimon-backup.timer aimon-health.service aimon-health.timer"
for f in relay.py aimon-relay.service agenda.py aimon-agenda.service social.py aimon-social.service parcel.py aimon-parcel.service Caddyfile $OPS_FILES; do tr -d '\r' < "$ROOT/web/$f" > "$RT/$f"; done
SECRET="$HOME/.config/aimon/backup-secret"
if [ -s "$SECRET" ]; then tr -d ' \r\n' < "$SECRET" > "$RT/backup-secret"; else echo "WARNING: $SECRET is missing: backups on the VM will fail until deploy_server.sh makes it" >&2; fi
# the Google OAuth client of the agenda service (docs/SERVER.md "Modules"), checked here and copied like the backup secret
OAUTH="$HOME/.config/aimon/google-oauth.json"
if [ -s "$OAUTH" ]; then
  "$PY" -X utf8 - "$OAUTH" "$RT/google-oauth.json" <<'EOF2' || { echo "$OAUTH is not valid ({client_id, client_secret, redirect_uri}): not installed" >&2; rm -f "$RT/google-oauth.json"; }
import json, sys
c = json.load(open(sys.argv[1], encoding="utf-8-sig"))
assert all(isinstance(c.get(k), str) and c[k] for k in ("client_id", "client_secret", "redirect_uri"))
json.dump({k: c[k] for k in ("client_id", "client_secret", "redirect_uri")}, open(sys.argv[2], "w", encoding="utf-8", newline="
"))
EOF2
fi
# the API: its program (web/api), the server files it runs (not secret.js: the secrets are api-secret.js) and its unit
mkdir -p "$RA/api" "$RA/server"
for f in "$ROOT"/web/api/*.mjs; do tr -d '\r' < "$f" > "$RA/api/$(basename "$f")"; done
for f in "$ROOT"/server/*.js; do [ "$(basename "$f")" = secret.js ] || tr -d '\r' < "$f" > "$RA/server/$(basename "$f")"; done
tr -d '\r' < "$ROOT/web/aimon-api.service" > "$RA/aimon-api.service"
APISECRET="$HOME/.config/aimon/api-secret.js"
if [ -s "$APISECRET" ]; then tr -d '\r' < "$APISECRET" > "$RA/api-secret.js"; else echo "WARNING: $APISECRET is missing: the API service is not installed or updated until deploy_server.sh writes it" >&2; fi
"${SSH[@]}" "$VM" 'rm -rf /tmp/aimon-api-src'
scp -q -r -i "$KEY" -o BatchMode=yes "$RA" "$VM:/tmp/aimon-api-src"
scp -q -i "$KEY" -o BatchMode=yes "$RT"/* "$VM:/tmp/"
"${SSH[@]}" "$VM" 'set -e; cd /tmp
  sudo install -d -o ubuntu -g ubuntu -m 755 /opt/aimon
  unit=0; prog=0; caddy=0; aunit=0; aprog=0
  cmp -s relay.py /opt/aimon/relay.py || { sudo install -o ubuntu -g ubuntu -m 644 relay.py /opt/aimon/relay.py; prog=1; }
  cmp -s aimon-relay.service /etc/systemd/system/aimon-relay.service ||
    { sudo install -m 644 aimon-relay.service /etc/systemd/system/aimon-relay.service; sudo systemctl daemon-reload; unit=1; }
  sudo systemctl enable aimon-relay >/dev/null 2>&1
  if [ $prog = 1 ] || [ $unit = 1 ] || ! systemctl is-active --quiet aimon-relay; then sudo systemctl restart aimon-relay; fi
  cmp -s agenda.py /opt/aimon/agenda.py || { sudo install -o ubuntu -g ubuntu -m 644 agenda.py /opt/aimon/agenda.py; aprog=1; }
  cmp -s aimon-agenda.service /etc/systemd/system/aimon-agenda.service ||
    { sudo install -m 644 aimon-agenda.service /etc/systemd/system/aimon-agenda.service; sudo systemctl daemon-reload; aunit=1; }
  sudo systemctl enable aimon-agenda >/dev/null 2>&1
  if [ $aprog = 1 ] || [ $aunit = 1 ] || ! systemctl is-active --quiet aimon-agenda; then sudo systemctl restart aimon-agenda; fi
  cmp -s social.py /opt/aimon/social.py || { sudo install -o ubuntu -g ubuntu -m 644 social.py /opt/aimon/social.py; sprog=1; }
  cmp -s aimon-social.service /etc/systemd/system/aimon-social.service ||
    { sudo install -m 644 aimon-social.service /etc/systemd/system/aimon-social.service; sudo systemctl daemon-reload; sunit=1; }
  sudo systemctl enable aimon-social >/dev/null 2>&1
  if [ ${sprog:-0} = 1 ] || [ ${sunit:-0} = 1 ] || ! systemctl is-active --quiet aimon-social; then sudo systemctl restart aimon-social; fi
  cmp -s parcel.py /opt/aimon/parcel.py || { sudo install -o ubuntu -g ubuntu -m 644 parcel.py /opt/aimon/parcel.py; pprog=1; }
  cmp -s aimon-parcel.service /etc/systemd/system/aimon-parcel.service ||
    { sudo install -m 644 aimon-parcel.service /etc/systemd/system/aimon-parcel.service; sudo systemctl daemon-reload; punit=1; }
  sudo systemctl enable aimon-parcel >/dev/null 2>&1
  if [ ${pprog:-0} = 1 ] || [ ${punit:-0} = 1 ] || ! systemctl is-active --quiet aimon-parcel; then sudo systemctl restart aimon-parcel; fi
  cmp -s Caddyfile /etc/caddy/Caddyfile || { sudo caddy validate --config Caddyfile --adapter caddyfile >/dev/null
    sudo install -m 644 Caddyfile /etc/caddy/Caddyfile; caddy=1; }
  # the API (docs/SERVER.md "The API on the VM"): node from the Ubuntu archive (18.x), the program, the server files, the unit, the secrets
  command -v node >/dev/null || sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq nodejs >/dev/null
  sudo install -d -o ubuntu -g ubuntu -m 755 /opt/aimon/api /opt/aimon/server
  [ -f /etc/aimon/api-mode ] || { echo proxy | sudo tee /etc/aimon/api-mode >/dev/null; sudo chown ubuntu:ubuntu /etc/aimon/api-mode; sudo chmod 644 /etc/aimon/api-mode; }
  if [ -s /tmp/aimon-api-src/api-secret.js ]; then cmp -s /tmp/aimon-api-src/api-secret.js /etc/aimon/api-secret.js || { sudo install -o ubuntu -g ubuntu -m 600 /tmp/aimon-api-src/api-secret.js /etc/aimon/api-secret.js; apchg=1; }; fi
  if [ -s /etc/aimon/api-secret.js ]; then
    for f in /tmp/aimon-api-src/api/*.mjs; do cmp -s $f /opt/aimon/api/$(basename $f) || { sudo install -o ubuntu -g ubuntu -m 644 $f /opt/aimon/api/$(basename $f); apchg=1; }; done
    for f in /tmp/aimon-api-src/server/*.js; do cmp -s $f /opt/aimon/server/$(basename $f) || { sudo install -o ubuntu -g ubuntu -m 644 $f /opt/aimon/server/$(basename $f); apchg=1; }; done
    for f in /opt/aimon/server/*.js; do [ -f /tmp/aimon-api-src/server/$(basename $f) ] || { sudo rm -f $f; apchg=1; }; done
    cmp -s /tmp/aimon-api-src/aimon-api.service /etc/systemd/system/aimon-api.service ||
      { sudo install -m 644 /tmp/aimon-api-src/aimon-api.service /etc/systemd/system/aimon-api.service; sudo systemctl daemon-reload; apchg=1; }
    sudo systemctl enable aimon-api >/dev/null 2>&1
    if [ ${apchg:-0} = 1 ] || ! systemctl is-active --quiet aimon-api; then sudo systemctl restart aimon-api; fi
  fi
  rm -rf /tmp/aimon-api-src
  [ $caddy = 1 ] && sudo systemctl reload caddy
  # operations: the program, the backup secret (only ubuntu reads it), the backup and health timers
  sudo install -d -o ubuntu -g ubuntu -m 755 /opt/aimon
  sudo install -d -o ubuntu -g ubuntu -m 700 /var/backups/aimon /var/lib/aimon
  sudo install -d -o ubuntu -g ubuntu -m 755 /var/lib/aimon-public
  sudo install -d -m 755 /etc/aimon
  cmp -s aimon-ops.py /opt/aimon/aimon-ops.py || sudo install -o ubuntu -g ubuntu -m 755 aimon-ops.py /opt/aimon/aimon-ops.py
  if [ -s google-oauth.json ]; then cmp -s google-oauth.json /etc/aimon/google-oauth.json || sudo install -o ubuntu -g ubuntu -m 600 google-oauth.json /etc/aimon/google-oauth.json; fi
  if [ -s backup-secret ]; then cmp -s backup-secret /etc/aimon/backup-secret || sudo install -o ubuntu -g ubuntu -m 600 backup-secret /etc/aimon/backup-secret; fi
  reload=0
  for u in aimon-backup.service aimon-backup.timer aimon-health.service aimon-health.timer; do
    cmp -s $u /etc/systemd/system/$u || { sudo install -m 644 $u /etc/systemd/system/$u; reload=1; }
  done
  [ $reload = 1 ] && sudo systemctl daemon-reload
  sudo systemctl enable --now aimon-backup.timer aimon-health.timer >/dev/null 2>&1
  rm -f relay.py aimon-relay.service agenda.py aimon-agenda.service social.py aimon-social.service parcel.py aimon-parcel.service Caddyfile aimon-ops.py aimon-backup.service aimon-backup.timer aimon-health.service aimon-health.timer backup-secret google-oauth.json
  for i in 1 2 3 4 5 6; do curl -fsS http://127.0.0.1:8787/relay/ping >/dev/null && break || sleep 1; done
  curl -fsS http://127.0.0.1:8787/relay/ping >/dev/null
  for i in 1 2 3 4 5 6; do curl -fsS http://127.0.0.1:8788/agenda/ping >/dev/null && break || sleep 1; done
  curl -fsS http://127.0.0.1:8788/agenda/ping >/dev/null
  for i in 1 2 3 4 5 6; do curl -fsS http://127.0.0.1:8789/social/ping >/dev/null && break || sleep 1; done
  curl -fsS http://127.0.0.1:8789/social/ping >/dev/null
  for i in 1 2 3 4 5 6; do curl -fsS http://127.0.0.1:8790/parcel/ping >/dev/null && break || sleep 1; done
  curl -fsS http://127.0.0.1:8790/parcel/ping >/dev/null
  if systemctl is-enabled --quiet aimon-api 2>/dev/null; then
    for i in 1 2 3 4 5 6; do curl -fsS http://127.0.0.1:8791/api/ping >/dev/null && break || sleep 1; done
    curl -fsS http://127.0.0.1:8791/api/ping >/dev/null
  fi'
for i in 1 2 3 4 5; do curl -fsS "${PAGE}relay/ping" 2>/dev/null | grep -q '"ok":true' && break; sleep 1; done
curl -fsS "${PAGE}relay/ping" | grep -q '"ok":true' || { echo "the relay does not answer at ${PAGE}relay/ping" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS "${PAGE}agenda/ping" 2>/dev/null | grep -q '"ok":true' && break; sleep 1; done
curl -fsS "${PAGE}agenda/ping" | grep -q '"ok":true' || { echo "the agenda service does not answer at ${PAGE}agenda/ping" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS "${PAGE}social/ping" 2>/dev/null | grep -q '"ok":true' && break; sleep 1; done
curl -fsS "${PAGE}social/ping" | grep -q '"ok":true' || { echo "the social service does not answer at ${PAGE}social/ping" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS "${PAGE}parcel/ping" 2>/dev/null | grep -q '"ok":true' && break; sleep 1; done
curl -fsS "${PAGE}parcel/ping" | grep -q '"ok":true' || { echo "the parcel service does not answer at ${PAGE}parcel/ping" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS "${PAGE}api/ping" 2>/dev/null | grep -q '"ok":true' && break; sleep 1; done
curl -fsS "${PAGE}api/ping" | grep -q '"ok":true' || { echo "the API does not answer at ${PAGE}api/ping (no ~/.config/aimon/api-secret.js? run tools/deploy_server.sh)" >&2; exit 1; }
echo "API mode: $(curl -fsS "${PAGE}api/ping" | grep -o '"mode":"[a-z]*"')"
echo "relay, agenda, social and parcel live: ${PAGE}relay/ping, ${PAGE}agenda/ping, ${PAGE}social/ping, ${PAGE}parcel/ping"
curl -fsS "${PAGE}privacy.html" | grep -q '<title>' || { echo "the privacy page does not answer at ${PAGE}privacy.html" >&2; exit 1; }
curl -fsS "${PAGE}welcome/" | grep -q '<title>' || { echo "the landing page does not answer at ${PAGE}welcome/" >&2; exit 1; }
"${SSH[@]}" "$VM" 'systemctl is-enabled aimon-backup.timer aimon-health.timer >/dev/null && python3 /opt/aimon/aimon-ops.py status >/dev/null' ||
  { echo "the VM's backup and health timers are not installed" >&2; exit 1; }
echo "operations installed on the VM (backup and health timers)"
want=$(sha256sum "$OUT/index.html" | cut -c1-64)
got=$(curl -fsS "$PAGE" | sha256sum | cut -c1-64) || got=none
[ "$want" = "$got" ] || { echo "the live page differs from this build ($PAGE)" >&2; exit 1; }
echo "web page live: $PAGE"

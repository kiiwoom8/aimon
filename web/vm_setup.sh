#!/usr/bin/env bash
# One-time (idempotent) setup of the Aimon web page host on the Oracle VM me-usage-live (Ubuntu 24.04, user ubuntu):
# Caddy from Ubuntu's archive, ports 80 and 443 open in the VM's own firewall (OCI images reject everything but SSH
# in iptables; the VCN security list needs the same two ingress rules), /var/www/aimon owned by ubuntu so
# tools/deploy_web.sh can copy into it, web/Caddyfile, and the relay (web/relay.py as /opt/aimon/relay.py, run by the
# systemd unit web/aimon-relay.service; docs/SERVER.md "Relay"), the agenda service (web/agenda.py, aimon-agenda.service;
# docs/SERVER.md "Modules"), the social uploads (web/social.py, aimon-social.service; docs/SERVER.md "Friends, visits, gifts and ideas") and the operations (aimon-ops.py, the backup and health units and timers). Run on the VM, with the
# files of web/ copied beside each other: bash vm_setup.sh /path/to/Caddyfile (everything else is taken from the Caddyfile's folder)
set -euo pipefail
CADDYFILE=${1:?usage: vm_setup.sh Caddyfile}
HERE=$(cd "$(dirname "$CADDYFILE")" && pwd)
sudo apt-get update -qq
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq caddy iptables-persistent >/dev/null
for port in 80 443; do
  # before the image's final REJECT rule
  sudo iptables -C INPUT -p tcp -m state --state NEW -m tcp --dport "$port" -j ACCEPT 2>/dev/null ||
    sudo iptables -I INPUT 5 -p tcp -m state --state NEW -m tcp --dport "$port" -j ACCEPT
done
sudo netfilter-persistent save >/dev/null
sudo install -d -o ubuntu -g ubuntu -m 755 /var/www/aimon
# the relay: only restarted when the program or the unit changed
sudo install -d -o ubuntu -g ubuntu -m 755 /opt/aimon
changed=0
cmp -s "$HERE/relay.py" /opt/aimon/relay.py || { sudo install -o ubuntu -g ubuntu -m 644 "$HERE/relay.py" /opt/aimon/relay.py; changed=1; }
cmp -s "$HERE/aimon-relay.service" /etc/systemd/system/aimon-relay.service ||
  { sudo install -m 644 "$HERE/aimon-relay.service" /etc/systemd/system/aimon-relay.service; sudo systemctl daemon-reload; changed=1; }
sudo systemctl enable aimon-relay >/dev/null 2>&1
# operations (web/aimon-ops.py, docs/SERVER.md "Operations"): the program, its folders, the backup and health timers.
# The backup secret (/etc/aimon/backup-secret, 64 hex, mode 600) comes from tools/deploy_web.sh.
sudo install -d -o ubuntu -g ubuntu -m 700 /var/backups/aimon /var/lib/aimon
sudo install -d -o ubuntu -g ubuntu -m 755 /var/lib/aimon-public
sudo install -d -m 755 /etc/aimon
sudo install -o ubuntu -g ubuntu -m 755 "$HERE/aimon-ops.py" /opt/aimon/aimon-ops.py
for u in aimon-backup.service aimon-backup.timer aimon-health.service aimon-health.timer; do
  sudo install -m 644 "$HERE/$u" /etc/systemd/system/$u
done
sudo systemctl daemon-reload
sudo systemctl enable --now aimon-backup.timer aimon-health.timer >/dev/null 2>&1
if [ "$changed" = 1 ] || ! systemctl is-active --quiet aimon-relay; then sudo systemctl restart aimon-relay; fi
# the agenda service: the Google client it needs lives in /etc/aimon/google-oauth.json (Kim makes it: docs/SERVER.md)
sudo install -d -m 755 /etc/aimon
changed=0
cmp -s "$HERE/agenda.py" /opt/aimon/agenda.py || { sudo install -o ubuntu -g ubuntu -m 644 "$HERE/agenda.py" /opt/aimon/agenda.py; changed=1; }
cmp -s "$HERE/aimon-agenda.service" /etc/systemd/system/aimon-agenda.service ||
  { sudo install -m 644 "$HERE/aimon-agenda.service" /etc/systemd/system/aimon-agenda.service; sudo systemctl daemon-reload; changed=1; }
sudo systemctl enable aimon-agenda >/dev/null 2>&1
if [ "$changed" = 1 ] || ! systemctl is-active --quiet aimon-agenda; then sudo systemctl restart aimon-agenda; fi
# the social uploads (web/social.py, docs/SERVER.md "Friends, visits, gifts and ideas"): needs /etc/aimon/backup-secret
changed=0
cmp -s "$HERE/social.py" /opt/aimon/social.py || { sudo install -o ubuntu -g ubuntu -m 644 "$HERE/social.py" /opt/aimon/social.py; changed=1; }
cmp -s "$HERE/aimon-social.service" /etc/systemd/system/aimon-social.service ||
  { sudo install -m 644 "$HERE/aimon-social.service" /etc/systemd/system/aimon-social.service; sudo systemctl daemon-reload; changed=1; }
sudo systemctl enable aimon-social >/dev/null 2>&1
if [ "$changed" = 1 ] || ! systemctl is-active --quiet aimon-social; then sudo systemctl restart aimon-social; fi
# the parcels (web/parcel.py, docs/SERVER.md "Parcels"): needs /etc/aimon/backup-secret
changed=0
cmp -s "$HERE/parcel.py" /opt/aimon/parcel.py || { sudo install -o ubuntu -g ubuntu -m 644 "$HERE/parcel.py" /opt/aimon/parcel.py; changed=1; }
cmp -s "$HERE/aimon-parcel.service" /etc/systemd/system/aimon-parcel.service ||
  { sudo install -m 644 "$HERE/aimon-parcel.service" /etc/systemd/system/aimon-parcel.service; sudo systemctl daemon-reload; changed=1; }
sudo systemctl enable aimon-parcel >/dev/null 2>&1
if [ "$changed" = 1 ] || ! systemctl is-active --quiet aimon-parcel; then sudo systemctl restart aimon-parcel; fi
# the API (web/api/*.mjs, the server files in server/, aimon-api.service; docs/SERVER.md "The API on the VM"): node 18 from the Ubuntu
# archive, mode `proxy` until tools/api_cutover.py says otherwise. It needs /etc/aimon/api-secret.js (tools/deploy_server.sh makes
# ~/.config/aimon/api-secret.js, tools/deploy_web.sh installs it); without it the unit is installed but not started.
command -v node >/dev/null || sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq nodejs >/dev/null
sudo install -d -o ubuntu -g ubuntu -m 755 /opt/aimon/api /opt/aimon/server
[ -f /etc/aimon/api-mode ] || { echo proxy | sudo tee /etc/aimon/api-mode >/dev/null; sudo chown ubuntu:ubuntu /etc/aimon/api-mode; sudo chmod 644 /etc/aimon/api-mode; }
[ -f "$HERE/api-secret.js" ] && sudo install -o ubuntu -g ubuntu -m 600 "$HERE/api-secret.js" /etc/aimon/api-secret.js
for f in "$HERE"/api/*.mjs; do sudo install -o ubuntu -g ubuntu -m 644 "$f" /opt/aimon/api/; done
for f in "$HERE"/server/*.js; do [ "$(basename "$f")" = secret.js ] || sudo install -o ubuntu -g ubuntu -m 644 "$f" /opt/aimon/server/; done
sudo install -m 644 "$HERE/aimon-api.service" /etc/systemd/system/aimon-api.service
sudo systemctl daemon-reload
sudo systemctl enable aimon-api >/dev/null 2>&1
if [ -s /etc/aimon/api-secret.js ]; then sudo systemctl restart aimon-api; else echo "note: /etc/aimon/api-secret.js is missing: aimon-api is not started (run tools/deploy_server.sh, then tools/deploy_web.sh)"; fi
sudo install -m 644 "$CADDYFILE" /etc/caddy/Caddyfile
sudo caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile
sudo systemctl enable --now caddy
sudo systemctl reload caddy
for i in 1 2 3 4 5; do curl -fsS http://127.0.0.1:8787/relay/ping >/dev/null && break || sleep 1; done
curl -fsS http://127.0.0.1:8787/relay/ping >/dev/null || { echo "the relay does not answer on 127.0.0.1:8787" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS http://127.0.0.1:8788/agenda/ping >/dev/null && break || sleep 1; done
curl -fsS http://127.0.0.1:8788/agenda/ping >/dev/null || { echo "the agenda service does not answer on 127.0.0.1:8788" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS http://127.0.0.1:8789/social/ping >/dev/null && break || sleep 1; done
curl -fsS http://127.0.0.1:8789/social/ping >/dev/null || { echo "the social service does not answer on 127.0.0.1:8789" >&2; exit 1; }
for i in 1 2 3 4 5; do curl -fsS http://127.0.0.1:8790/parcel/ping >/dev/null && break || sleep 1; done
curl -fsS http://127.0.0.1:8790/parcel/ping >/dev/null || { echo "the parcel service does not answer on 127.0.0.1:8790" >&2; exit 1; }
if [ -s /etc/aimon/api-secret.js ]; then
  for i in 1 2 3 4 5; do curl -fsS http://127.0.0.1:8791/api/ping >/dev/null && break || sleep 1; done
  curl -fsS http://127.0.0.1:8791/api/ping >/dev/null || { echo "the API does not answer on 127.0.0.1:8791" >&2; exit 1; }
fi
echo "ok: relay, agenda, social, parcel, api, caddy $(caddy version | cut -d' ' -f1), /var/www/aimon"

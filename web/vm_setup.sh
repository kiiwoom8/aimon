#!/usr/bin/env bash
# One-time (idempotent) setup of the Aimon web page host on the Oracle VM me-usage-live (Ubuntu 24.04, user ubuntu):
# Caddy from Ubuntu's archive, ports 80 and 443 open in the VM's own firewall (OCI images reject everything but SSH
# in iptables; the VCN security list needs the same two ingress rules), /var/www/aimon owned by ubuntu so
# tools/deploy_web.sh can copy into it, and web/Caddyfile. Run on the VM: bash vm_setup.sh /path/to/Caddyfile
set -euo pipefail
CADDYFILE=${1:?usage: vm_setup.sh Caddyfile}
sudo apt-get update -qq
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq caddy iptables-persistent >/dev/null
for port in 80 443; do
  # before the image's final REJECT rule
  sudo iptables -C INPUT -p tcp -m state --state NEW -m tcp --dport "$port" -j ACCEPT 2>/dev/null ||
    sudo iptables -I INPUT 5 -p tcp -m state --state NEW -m tcp --dport "$port" -j ACCEPT
done
sudo netfilter-persistent save >/dev/null
sudo install -d -o ubuntu -g ubuntu -m 755 /var/www/aimon
sudo install -m 644 "$CADDYFILE" /etc/caddy/Caddyfile
sudo caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile
sudo systemctl enable --now caddy
sudo systemctl reload caddy
echo "ok: caddy $(caddy version | cut -d' ' -f1), /var/www/aimon"

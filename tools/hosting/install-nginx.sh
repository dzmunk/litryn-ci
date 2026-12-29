#!/usr/bin/env bash
# Explicit one-time privileged setup. No other site is edited.
set -Eeuo pipefail
[[ $EUID == 0 ]] || { echo 'Run with sudo after reviewing this script and nginx-*.conf'; exit 1; }
here=$(dirname "$(readlink -f "$0")")
root=/home/david/repositories/litryn
[[ $(cat "$here/root-path") == "$root" ]] || exit 1
site=/etc/nginx/sites-available/litryn
link=/etc/nginx/sites-enabled/litryn
if [[ -e $site ]] && ! head -1 "$site" | grep -qx '# Managed Litryn manual hosting'; then echo 'Existing unrelated site: refusing'; exit 1; fi
if [[ -e $link || -L $link ]] && [[ $(readlink "$link") != "$site" ]]; then echo 'Existing unrelated enabled site: refusing'; exit 1; fi
hook=/etc/letsencrypt/renewal-hooks/deploy/litryn-nginx
if [[ -e $hook ]] && ! grep -qx '# Managed Litryn manual hosting' "$hook"; then echo 'Existing unrelated renewal hook: refusing'; exit 1; fi
nginx -t
backup=$(mktemp -d "$root/logs/nginx-install.XXXXXXXX")
if [[ -e $site ]]; then cp -a "$site" "$backup/previous.conf"; fi
had_link=0; [[ ! -L $link ]] || had_link=1
rollback() {
 code=$?
 if ((code)); then
  if [[ -e $backup/previous.conf ]]; then cp -a "$backup/previous.conf" "$site"; else rm -f "$site"; fi
  if (( ! had_link )); then rm -f "$link"; fi
  nginx -t && systemctl reload nginx
  echo "Installation failed; previous nginx configuration restored. Backup: $backup" >&2
 fi
}
trap rollback EXIT
mkdir -p "$root/acme/.well-known/acme-challenge"
chmod 755 "$root/acme" "$root/acme/.well-known" "$root/acme/.well-known/acme-challenge"
install -m 644 "$here/nginx-http.conf" "$site"
ln -sfn "$site" "$link"
nginx -t; systemctl reload nginx
# Uses the server's existing Certbot account; never changes registration or DNS.
certbot certonly --webroot -w "$root/acme" -d litryn.munkworks.org --non-interactive --keep-until-expiring
cat "$here/nginx-http.conf" "$here/nginx-https.conf" > "$site"
nginx -t; systemctl reload nginx
# Existing Certbot scheduler owns renewal; reload nginx only after renewal succeeds.
install -d /etc/letsencrypt/renewal-hooks/deploy
printf '#!/bin/sh\n# Managed Litryn manual hosting\n/usr/sbin/nginx -t && /usr/bin/systemctl reload nginx\n' > /etc/letsencrypt/renewal-hooks/deploy/litryn-nginx
chmod 755 /etc/letsencrypt/renewal-hooks/deploy/litryn-nginx
# Explicitly approved: keep david's user manager available after SSH logout.
# This does not install a Litryn service or start Litryn after reboot.
loginctl enable-linger david
echo 'HTTPS site installed; user lingering enabled. Other sites were not edited.'

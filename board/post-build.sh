#!/bin/sh
# Last touches to the system before it is sealed.
set -e
here=$(dirname "$0")
# Everyone gets the same system, so who may log in is on the card, never in here
rm -rf "$1/root/.ssh"; ln -s /data/login "$1/root/.ssh"
grep -q "BEGIN PUBLIC KEY" "$here/update.pub"
install -m 644 "$here/update.pub" "$1/etc/tina-update.pub"
mkdir -p "$1/boot" "$1/data"
# SSH's own identity has to outlive updates
rm -rf "$1/etc/dropbear"; ln -s /data/ssh "$1/etc/dropbear"
rm -f "$1"/etc/init.d/S* "$1/etc/init.d/rcS" "$1/etc/init.d/rcK"
grep -xqE '[0-9]+\.[0-9]+\.[0-9]+' "$here/../VERSION"
{ cat "$here/../VERSION"; date -u "+built %Y-%m-%d %H:%M UTC"; } > "$1/etc/tina-version"
# What the scripts lean on: changing an option doesn't always bring its program along
for tool in curl openssl flock timeout ntpd sha256sum hostapd wpa_supplicant wpa_passphrase udhcpc udhcpd mdnsd dropbear iw e2fsck; do
	[ -n "$(find "$1/bin" "$1/sbin" "$1/usr/bin" "$1/usr/sbin" -name "$tool" | head -n 1)" ] || { echo "The system has no $tool; ./build.sh <its package>-reconfigure" >&2; exit 1; }
done
[ -s "$1/etc/ssl/certs/ca-certificates.crt" ]

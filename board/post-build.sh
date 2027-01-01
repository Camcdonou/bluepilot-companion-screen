#!/bin/sh
# Last touches to the system before it is sealed.
set -e
here=$(dirname "$0")
# Everyone gets the same system, so who may log in is on the card, never in here
rm -rf "$1/root/.ssh"; ln -s /data/login "$1/root/.ssh"
grep -q "BEGIN PUBLIC KEY" "$here/update.pub"
install -m 644 "$here/update.pub" "$1/etc/tina-update.pub"
mkdir -p "$1/boot" "$1/data"
# SSH's own identity and Bluetooth state have to outlive updates (rootfs is read-only)
rm -rf "$1/etc/dropbear"; ln -s /data/ssh "$1/etc/dropbear"
mkdir -p "$1/var/lib"
rm -rf "$1/var/lib/bluetooth"; ln -s /data/tina/bluetooth "$1/var/lib/bluetooth"
rm -rf "$1/var/lib/dbus"; ln -s /run/dbus "$1/var/lib/dbus"
rm -f "$1"/etc/init.d/S* "$1/etc/init.d/rcS" "$1/etc/init.d/rcK"
grep -xqE '[0-9]+\.[0-9]+\.[0-9]+' "$here/../VERSION"
{ cat "$here/../VERSION"; date -u "+built %Y-%m-%d %H:%M UTC"; } > "$1/etc/tina-version"
# What the scripts lean on: changing an option doesn't always bring its program along
for tool in curl openssl flock timeout ntpd sha256sum hostapd wpa_supplicant wpa_passphrase udhcpc udhcpd mdnsd dropbear iw e2fsck dbus-daemon dbus-uuidgen bluetoothctl; do
	[ -n "$(find "$1/bin" "$1/sbin" "$1/usr/bin" "$1/usr/sbin" -name "$tool" | head -n 1)" ] || { echo "The system has no $tool; ./build.sh <its package>-reconfigure" >&2; exit 1; }
done
[ -x "$1/usr/libexec/bluetooth/bluetoothd" ] || { echo "The system has no bluetoothd" >&2; exit 1; }
[ -s "$1/lib/firmware/brcm/BCM4345C0.hcd" ] || { echo "The system has no Pi 4 Bluetooth firmware" >&2; exit 1; }
[ -s "$1/etc/ssl/certs/ca-certificates.crt" ]

#!/bin/sh
# Sends a freshly built system to Tiny Tina over the network, tries it, and
# keeps it only if it comes back up with a picture.
set -e
cd "$(dirname "$0")"
to=root@${1:-tiny-tina.local}
say() { ssh -o ConnectTimeout=5 -o BatchMode=yes "$to" "$@"; }
before=$(say tina-update status | head -n 1)
echo "Now: $before"
# Use this updater, not the one on Tina, so a mistake there can't block its own fix.
say 'cat > /tmp/tina-update && chmod +x /tmp/tina-update' < board/overlay/usr/sbin/tina-update
# Who may log in used to be part of the system, and is on the card now: take it along, or nobody gets in after this
say 'mkdir -p -m 700 /data/login && { [ -s /data/login/authorized_keys ] || (umask 077; cat /root/.ssh/authorized_keys > /data/login/authorized_keys); } && [ -s /data/login/authorized_keys ]' ||
	{ echo "Couldn't keep the login key; nothing was changed"; exit 1; }
say /tmp/tina-update install < out/tiny-tina-update.tar
sleep 8
i=0
until now=$(say 'test -s /run/tina-first-picture && pidof tina >/dev/null && tina-update status' 2>/dev/null | head -n 1) && [ -n "$now" ]; do
	i=$((i + 1)); [ $i -lt 40 ] || { echo "Tina didn't come back. Turn it off and on to go back to the old system."; exit 1; }
	sleep 3
done
if [ "$now" = "$before" ]; then echo "The update didn't start, so Tina went back to the old system."; exit 1; fi
say tina-update keep

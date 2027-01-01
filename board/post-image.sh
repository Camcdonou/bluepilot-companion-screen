#!/bin/sh
# Puts the start-up files, both systems and the data space into one card image.
set -e
here=$(dirname "$0")
cd "$BINARIES_DIR"
rm -rf slot bootfs; mkdir -p slot bootfs
# Unpacked: the Pi unzips slower than it reads the card
gunzip -c Image.gz > slot/kernel8.img
cp bcm2711-rpi-4-b.dtb slot/
cp -r rpi-firmware/overlays slot/overlays
[ -e slot/overlays/README ] || echo "Overlays for this system" > slot/overlays/README
cp rootfs.squashfs slot/rootfs.squashfs
cp "$here/config.txt" slot/config.txt
echo "root=@ROOT@ rootfstype=squashfs ro rootwait console=tty1 quiet loglevel=3 vt.global_cursor_default=0 logo.nologo panic=5 cfg80211.ieee80211_regdom=US" > slot/cmdline.txt
cp "$here/../VERSION" slot/version
(cd slot && find . -type f ! -name SHA256SUMS -exec sha256sum {} + > SHA256SUMS)
tar -C slot -cf tiny-tina-update.tar .
for s in a:2 b:3; do
	d=bootfs/${s%:*}; mkdir $d
	cp -r slot/kernel8.img slot/bcm2711-rpi-4-b.dtb slot/overlays $d/
	sed "s|@ROOT@|/dev/mmcblk0p${s#*:}|" slot/cmdline.txt > $d/cmdline.txt
done
cp rpi-firmware/start4*.elf rpi-firmware/fixup4*.dat bootfs/
cp "$here/config.txt" "$here/wifi.txt" bootfs/
rm -rf genimage.tmp
genimage --rootpath bootfs --tmppath genimage.tmp --inputpath . --outputpath . --config "$here/genimage.cfg"
rm -rf genimage.tmp

#!/bin/sh
# Builds the system in the Linux builder and brings back the results.
# After changing board/linux.fragment: ./build.sh linux-reconfigure
set -e
cd "$(dirname "$0")"
if [ "$(limactl list --format '{{.Status}}' tina-builder 2>/dev/null)" != Running ]; then
	limactl start tina-builder
fi
if [ "${KEEP_VM:-0}" != 1 ]; then
	trap 'limactl stop tina-builder >/dev/null 2>&1 || true' EXIT
fi
linux() { limactl shell --workdir=/ tina-builder sh -c "$1"; }
[ -e app/assets.bin ] || python3 app/bake.py
./vm-sync.sh
linux '
	set -e
	mkdir -p $HOME/out
	N=$(nproc)
	def_stamp=$(sha256sum $HOME/tina-pi/configs/tina_pi4_defconfig $HOME/tina-pi/Config.in $HOME/tina-pi/external.mk $HOME/tina-pi/package/*/Config.in | sha256sum | cut -c 1-64)
	if [ ! -e $HOME/out/.config ] || [ "$(cat $HOME/out/.defconfig-stamp 2>/dev/null)" != "$def_stamp" ]; then
		(cd $HOME/buildroot-2026.11 && make BR2_EXTERNAL=$HOME/tina-pi O=$HOME/out tina_pi4_defconfig >/dev/null)
		echo "$def_stamp" > $HOME/out/.defconfig-stamp
	fi
	hello_stamp=$(sha256sum $HOME/tina-pi/package/tina-hello/tina-hello.mk $HOME/tina-pi/package/tina-hello/src/* | sha256sum | cut -c 1-64)
	app_mk_stamp=$(sha256sum $HOME/tina-pi/package/tina-app/tina-app.mk | sha256sum | cut -c 1-64)
	if [ -d $HOME/out/per-package/tina-app ] && [ "$(cat $HOME/out/.app-mk-stamp 2>/dev/null)" != "$app_mk_stamp" ]; then
		(cd $HOME/out && make tina-app-dirclean >/dev/null 2>&1 || true)
	fi
	echo "$app_mk_stamp" > $HOME/out/.app-mk-stamp
	rebuild="tina-app-rebuild"
	if [ ! -d $HOME/out/build/tina-hello-1 ] || [ "$(cat $HOME/out/.hello-stamp 2>/dev/null)" != "$hello_stamp" ]; then
		rebuild="tina-hello-rebuild $rebuild"
		echo "$hello_stamp" > $HOME/out/.hello-stamp
	fi
	cd $HOME/out
	make -j$N $rebuild '"$*"' >$HOME/build.log 2>&1 && make -j$N >>$HOME/build.log 2>&1 ||
		{ tail -n 30 $HOME/build.log; exit 1; }
'
mkdir -p out
linux 'cat $HOME/out/images/tiny-tina-update.tar' > out/tiny-tina-update.tar
linux 'gzip -1 -c $HOME/out/images/tiny-tina.img' > out/tiny-tina.img.gz
rm -f out/tiny-tina.img
ls -lh out/tiny-tina-update.tar out/tiny-tina.img.gz

#!/bin/sh
# Builds the system in the Linux builder and brings back the results.
# After changing board/linux.fragment: ./build.sh linux-reconfigure
set -e
cd "$(dirname "$0")"
linux() { limactl shell --workdir=/ tina-builder sh -c "$1"; }
[ -e app/assets.bin ] || python3 app/bake.py
./vm-sync.sh
linux 'mkdir -p $HOME/out && cd $HOME/buildroot-2026.11 &&
	make BR2_EXTERNAL=$HOME/tina-pi O=$HOME/out tina_pi4_defconfig >/dev/null &&
	cd $HOME/out && make tina-hello-rebuild tina-app-rebuild '"$*"' >$HOME/build.log 2>&1 && make -j9 >>$HOME/build.log 2>&1 ||
	{ tail -n 30 $HOME/build.log; exit 1; }'
mkdir -p out
for f in tiny-tina.img tiny-tina-update.tar; do
	linux "gzip -1 -c \$HOME/out/images/$f" | gunzip > "out/$f"
done
ls -lh out

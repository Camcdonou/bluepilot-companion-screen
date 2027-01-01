#!/bin/sh
# Builds the app and shows it on Tiny Tina, without touching its system.
# A restart goes back to the installed one.
set -e
cd "$(dirname "$0")/app"
[ -e assets.bin ] || python3 bake.py
mkdir -p ../out/app/fonts
COPYFILE_DISABLE=1 tar --no-xattrs --exclude shot.cpp -cf - *.cpp *.h | limactl shell --workdir=/ tina-builder sh -c '
	mkdir -p $HOME/app && cd $HOME/app && tar xf - &&
	G=$HOME/out/host/bin/aarch64-buildroot-linux-gnu-g++ && Y=$($G -print-sysroot) &&
	$G -std=c++20 -O3 -mcpu=cortex-a72 -ffast-math -fno-finite-math-only -Wall -Wextra -o tina \
		main.cpp screen.cpp panel.cpp road.cpp canvas.cpp drive.cpp history.cpp settings.cpp updates.cpp setup.cpp views.cpp waking.cpp simple.cpp map.cpp area.cpp live.cpp link.cpp reverse.cpp lanes.cpp orders.cpp menu.cpp comma.cpp \
		-I$Y/usr/include/libdrm -ldrm -lpthread >&2 && cat tina' > ../out/app/tina
cp assets.bin ../out/app/
cp fonts/*.ttf ../out/app/fonts/
COPYFILE_DISABLE=1 tar --no-xattrs -C ../out/app -cf - . | gzip -1 | ssh -o BatchMode=yes -o ConnectTimeout=5 "root@${1:-tiny-tina.local}" '
	mkdir -p /tmp/app/next && cd /tmp/app/next && gunzip | tar xf - && chmod +x tina &&
	mkdir -p /tmp/app/fonts && mv assets.bin /tmp/app/assets.bin && mv fonts/*.ttf /tmp/app/fonts/ && mv tina /tmp/app/tina
	killall tina 2>/dev/null || true
	sleep 0.1; echo 0 > /run/tina-fails
	killall tina-hello 2>/dev/null || true
	sleep 2; pidof tina >/dev/null && echo "Running"'

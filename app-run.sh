#!/bin/sh
# Builds the app and shows it on Tiny Tina, without touching its system.
# A restart goes back to the installed one.
set -e
cd "$(dirname "$0")/app"
[ -e assets.bin ] || python3 bake.py
mkdir -p ../out/app/fonts
COPYFILE_DISABLE=1 tar --no-xattrs --exclude shot.cpp -cf - *.cpp *.h | limactl shell --workdir=/ tina-builder sh -c '
	set -e
	mkdir -p $HOME/app && cd $HOME/app && tar xf -
	C=$HOME/out/host/bin/ccache; [ -x "$C" ] || C=""
	G=$HOME/out/host/bin/aarch64-buildroot-linux-gnu-g++; Y=$($G -print-sysroot); P=$HOME/out/host/bin/pkg-config
	FLAGS="-std=c++20 -O3 -mcpu=cortex-a72 -ffast-math -fno-finite-math-only -DBP_BLE_ENABLED -Wall -Wextra $($P --cflags libdrm dbus-1 libsodium libcrypto zlib)"
	LIBS="$($P --libs libdrm dbus-1 libsodium libcrypto zlib) -lpthread"
	SRCS="main.cpp screen.cpp panel.cpp alerts.cpp road.cpp canvas.cpp drive.cpp history.cpp settings.cpp updates.cpp setup.cpp status.cpp flags.cpp views.cpp waking.cpp simple.cpp map.cpp area.cpp live.cpp link.cpp bp_crypto.cpp bp_ble.cpp bp_rfcomm.cpp reverse.cpp lanes.cpp orders.cpp menu.cpp comma.cpp"
	printf "%s\n" $SRCS | xargs -n 1 -P $(nproc) sh -c "$C $G $FLAGS -c \"\$1\" -o \"\$1.o\" >&2" _
	$G $FLAGS -o tina $(printf "%s.o " $SRCS) $LIBS >&2
	cat tina' > ../out/app/tina
cp assets.bin ../out/app/
cp fonts/*.ttf ../out/app/fonts/
COPYFILE_DISABLE=1 tar --no-xattrs -C ../out/app -cf - . | gzip -1 | ssh -o BatchMode=yes -o ConnectTimeout=5 "root@${1:-tiny-tina.local}" '
	mkdir -p /tmp/app/next && cd /tmp/app/next && gunzip | tar xf - && chmod +x tina &&
	mkdir -p /tmp/app/fonts && mv assets.bin /tmp/app/assets.bin && mv fonts/*.ttf /tmp/app/fonts/ && mv tina /tmp/app/tina
	killall tina 2>/dev/null || true
	sleep 0.1; echo 0 > /run/tina-fails
	killall tina-hello 2>/dev/null || true
	sleep 2; pidof tina >/dev/null && echo "Running"'

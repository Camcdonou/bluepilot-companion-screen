#!/bin/sh
# Copies this folder into the Linux builder on the Mac.
cd "$(dirname "$0")" || exit 1
COPYFILE_DISABLE=1 tar --no-xattrs --exclude out --exclude .git -cf - . |
	limactl shell --workdir=/ tina-builder sh -c 'rm -rf $HOME/tina-pi && mkdir -p $HOME/tina-pi && cd $HOME/tina-pi && tar xf -'

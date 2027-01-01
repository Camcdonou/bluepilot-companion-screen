#!/bin/sh
# Puts a version on GitHub, for the Update button.
#   ./release.sh dev "what's new"   builds what is committed on dev, as the version in VERSION
#   ./release.sh stable 0.2.0       makes a dev version the stable one, and moves main up to it
# The signing key never leaves this Mac: SIGNING_KEY, or ~/.config/bluepilot-companion-screen/signing.key.
# Whoever has it can put software on every screen, and without it no screen takes an update.
set -e
cd "$(dirname "$0")"
secret=${SIGNING_KEY:-$HOME/.config/bluepilot-companion-screen/signing.key}
ssl=${OPENSSL:-$([ -x /opt/homebrew/bin/openssl ] && echo /opt/homebrew/bin/openssl || echo openssl)}
stop() { echo "$*" >&2; exit 1; }

sign() {  # channel, version, file, note, where to
	{
		echo "version=$2"; echo "channel=$1"; echo "size=$(wc -c < "$3" | tr -d ' ')"
		echo "sha256=$(shasum -a 256 "$3" | cut -c 1-64)"; echo "note=$4"
	} > "$5.notes"
	"$ssl" pkeyutl -sign -inkey "$secret" -rawin -in "$5.notes" -out "$5.sig"
	"$ssl" pkeyutl -verify -pubin -inkey board/update.pub -rawin -in "$5.notes" -sigfile "$5.sig" >/dev/null ||
		stop "The signing key doesn't belong to board/update.pub"
	{ "$ssl" base64 -A -in "$5.sig"; echo; cat "$5.notes"; } > "$5"
	rm "$5.notes" "$5.sig"
}
inside() { tar -xOf "$1" ./version 2>/dev/null || tar -xOf "$1" version; }

[ -s "$secret" ] || stop "No signing key at $secret"
case "$1" in
sign)  # channel, file, note, where to: for trying it out
	sign "$2" "$(inside "$3")" "$3" "$4" "$5" ;;
dev)
	version=$(cat VERSION); at=out/$version
	[ -n "$2" ] || stop "Say in a few words what's new"
	[ "$(git branch --show-current)" = dev ] || stop "Not on dev"
	[ -z "$(git status --porcelain)" ] || stop "Commit everything first"
	git fetch -q origin dev
	[ "$(git rev-parse HEAD)" = "$(git rev-parse origin/dev)" ] || stop "Push it first"
	if gh release view "v$version" >/dev/null 2>&1; then stop "$version is out already: raise VERSION"; fi
	if [ "${KEEP_VM:-0}" != 1 ]; then
		trap 'limactl stop tina-builder >/dev/null 2>&1 || true' EXIT
	fi
	KEEP_VM=1 ./build.sh
	limactl shell --workdir=/ tina-builder sh -c '$HOME/tina-pi/test.sh'
	[ "$(inside out/tiny-tina-update.tar)" = "$version" ] || stop "The build has another version in it"
	mkdir -p "$at"; cp out/tiny-tina-update.tar "$at/update.tar"
	cp out/tiny-tina.img.gz "$at/new-card.img.gz"
	sign dev "$version" "$at/update.tar" "$2" "$at/update.signed"
	# The open source parts have to come with their sources. Only rebuild/upload when Buildroot packages or kernel/busybox configs change.
	limactl shell --workdir=/ tina-builder sh -c '
		set -e
		stamp=$( { grep -vE "^BR2_TARGET_GENERIC_(HOSTNAME|ISSUE)=" $HOME/tina-pi/configs/tina_pi4_defconfig; cat $HOME/tina-pi/board/linux.fragment $HOME/tina-pi/board/busybox.fragment; } | sha256sum | cut -c 1-64 )
		if [ ! -s $HOME/out/legal-info/manifest.csv ] || [ "$(cat $HOME/out/.legal-stamp 2>/dev/null)" != "$stamp" ]; then
			(cd $HOME/out && make legal-info >$HOME/legal.log 2>&1)
			echo "$stamp" > $HOME/out/.legal-stamp
		fi
		cat $HOME/out/legal-info/manifest.csv $HOME/tina-pi/board/linux.fragment $HOME/tina-pi/board/busybox.fragment
	' > "$at/parts"
	parts=sources-$(shasum -a 256 "$at/parts" | cut -c 1-12)
	if ! gh release view "$parts" >/dev/null 2>&1; then
		limactl shell --workdir=/ tina-builder sh -c 'tar -C $HOME/out -cf - legal-info' > "$at/sources.tar"
		gh release create "$parts" --prerelease --target dev --title "Sources of the open source parts" --notes "Everything other people wrote that is in the system, with its licenses." "$at/sources.tar"
		rm "$at/sources.tar"
	fi
	gh release create "v$version" --prerelease --target "$(git rev-parse HEAD)" --title "$version" \
		--notes "$2

Sources of the open source parts: [$parts](../../releases/tag/$parts)" "$at/update.tar" "$at/new-card.img.gz"
	# Last, so nobody hears of it before it is all there
	gh release view dev-latest >/dev/null 2>&1 || gh release create dev-latest --prerelease --target dev --title "Newest dev version" --notes "Tells screens set to Dev which version is the newest."
	gh release upload dev-latest "$at/update.signed" --clobber
	echo "$version is out for Dev" ;;
stable)
	version=$2; at=out/$version
	[ -n "$version" ] || stop "Which version?"
	[ "$(git branch --show-current)" != main ] || [ -z "$(git status --porcelain)" ] || stop "Commit or clean main first"
	git fetch -q origin main "refs/tags/v$version:refs/tags/v$version" || stop "Tag v$version or branch main is missing on origin"
	commit=$(git rev-parse "v$version^{commit}")
	git merge-base --is-ancestor origin/main "$commit" || stop "v$version isn't ahead of main"
	[ -e "$at/update.tar" ] || { mkdir -p "$at"; gh release download "v$version" -p update.tar -D "$at"; }
	# Only what Dev was given, as signed then
	[ -e "$at/update.signed" ] || stop "$at/update.signed is missing, so there's no proof this is the version Dev had"
	[ "$(sed -n 's/^sha256=//p' "$at/update.signed")" = "$(shasum -a 256 "$at/update.tar" | cut -c 1-64)" ] || stop "That isn't the file Dev had"
	mkdir -p "$at/stable"
	sign stable "$version" "$at/update.tar" "$(sed -n 's/^note=//p' "$at/update.signed")" "$at/stable/update.signed"
	gh release upload "v$version" "$at/stable/update.signed" --clobber
	gh release edit "v$version" --prerelease=false --latest
	git push -q origin "$commit:refs/heads/main"
	if [ "$(git branch --show-current)" = main ]; then git merge --ff-only -q "$commit"; else git branch -f main "$commit"; fi
	echo "$version is out for Stable" ;;
*)
	stop './release.sh dev "what is new" | stable <version>' ;;
esac

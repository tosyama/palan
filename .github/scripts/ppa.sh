#!/bin/bash
# Usage: ppa.sh <out-dir> [<suffix>]
# Builds a source package of HEAD in <out-dir> for each supported Ubuntu release from noble on,
# <suffix> added to the upstream version, and prints the path of each .changes. Each is signed
# with $DEBSIGN_KEYID if it is set, using the passphrase in $PPA_PASSPHRASE_FILE.
set -euo pipefail

mkdir -p "$1"
out=$(realpath "$1")
suffix=${2:-}
src=$(cd "$(dirname "$0")/../.." && pwd)
cd "$src"

version=$(sed -n 's/^#define PALAN_VERSION "\(.*\)"/\1/p' src/common/PlnVersion.h)
revision=$(dpkg-parsechangelog -S Version | sed -n "s/^$version-//p")
if [ -z "$revision" ]; then
	echo "debian/changelog does not start with version $version" >&2
	exit 1
fi
upstream="$version$suffix"

devel=$(ubuntu-distro-info --devel)
series=()
for s in $(ubuntu-distro-info --supported); do
	release=$(ubuntu-distro-info --series="$s" -r | cut -d' ' -f1)
	if [ "$s" != "$devel" ] && [ "$(printf '24.04\n%s\n' "$release" | sort -V | head -1)" = 24.04 ]; then
		series+=("$s")
	fi
done

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Without debian/, so that a new revision of the package keeps the same orig archive.
orig="palan_$upstream.orig.tar.gz"
git archive --prefix="palan-$upstream/" HEAD -- . ':(exclude)debian' | gzip -n > "$out/$orig"

for s in "${series[@]}"; do
	dir="$tmp/$s/palan-$upstream"
	mkdir -p "$dir"
	tar -xzf "$out/$orig" -C "$tmp/$s"
	cp -r debian "$dir/"
	sed -i "1s/^palan ([^)]*) [^;]*;/palan ($upstream-$revision~${s}1) $s;/" "$dir/debian/changelog"
	ln -s "$out/$orig" "$tmp/$s/$orig"
	# -d: the build dependencies are checked where the package is built, by Launchpad.
	(cd "$dir" && dpkg-buildpackage -S -sa -d -us -uc > "$tmp/$s.log" 2>&1) || { cat "$tmp/$s.log" >&2; exit 1; }
	changes="$tmp/$s/palan_$upstream-$revision~${s}1_source.changes"
	if [ -n "${DEBSIGN_KEYID:-}" ]; then
		debsign -k"$DEBSIGN_KEYID" \
			-p"gpg --batch --pinentry-mode loopback --passphrase-file $PPA_PASSPHRASE_FILE" "$changes" >&2
	fi
	find "$tmp/$s" -maxdepth 1 -type f -name "palan_$upstream-*" -exec cp {} "$out/" \;
	echo "$out/$(basename "$changes")"
done

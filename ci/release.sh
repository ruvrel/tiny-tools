#!/bin/sh
# release.sh OUTDIR - make the files of a release from the last commit: source,
# x86_64 and arm64 programs, SHA-256 sums. Publishes nothing. Run on x86_64.
set -e
out=$(mkdir -p "$1" && cd "$1" && pwd)
cd "$(dirname "$0")/.."
version=$(sed -n 's/^VERSION = //p' Makefile)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
git archive --prefix="tiny-$version/" HEAD | tar -x -C "$work"
pack() { # NAME - the same content gives the same file
	tar -C "$work" --sort=name --owner=0 --group=0 --numeric-owner --mode=a+rX,u+w,go-w \
		--mtime="@$(git log -1 --format=%ct)" -c "$1" | gzip -n > "$out/$1.tar.gz"
}
pack "tiny-$version"
binary() { # ARCH CC STRIP
	dir=tiny-$version-$1
	make -s -C "$work/tiny-$version" BUILD="$work/$1" CC="$2" STRIP="$3" size
	make -s -C "$work/tiny-$version" BUILD="$work/$1" CC="$2" STRIP="$3" \
		PREFIX= DESTDIR="$work/$dir" install
	cp README.md LICENSE "$work/$dir/"
	pack "$dir"
}
binary x86_64 gcc strip
binary arm64 aarch64-linux-gnu-gcc aarch64-linux-gnu-strip
cd "$out"
sha256sum "tiny-$version.tar.gz" "tiny-$version-x86_64.tar.gz" "tiny-$version-arm64.tar.gz" > SHA256SUMS
cat SHA256SUMS

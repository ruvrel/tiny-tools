#!/bin/sh
# user.sh source | release DIR ARCH - make an ordinary user "tester" and let them type
# the commands of README.md, one by one, exactly as they are written there. Only for
# throwaway systems. What needs the published repository is replaced: "git clone" by a
# copy of this directory, "curl" by a copy from DIR. Then the examples of README.md.
# $ in single quotes is for the shell of that user.
# shellcheck disable=SC2016
set -e
[ "$1" = source ] || files=$(cd "$2" && pwd)
cd "$(dirname "$0")/.."
useradd -m -s /bin/bash tester
echo 'tester ALL=(ALL) NOPASSWD: ALL' > /etc/sudoers.d/tester
home=/home/tester
version=$(sed -n 's/^VERSION = //p' Makefile)
section() { sed -n "/^## $1\$/,/^## /{s/^    //p}" README.md; }

if [ "$1" = source ]; then
	cp -R . "$home/copy"
	section "Build from source" > "$home/steps"
	fake='git() { [ "$*" = "clone https://github.com/ruvrel/tiny-tools" ] && mv ~/copy tiny-tools; }'
else
	cp -R "$files" "$home/files"
	section "Install the ready-made programs" | sed "s/x86_64/$3/g" > "$home/steps"
	fake="version=$version"'
	curl() {
		case $2 in https://github.com/ruvrel/tiny-tools/releases/download/v$version/*) ;; *) return 1 ;; esac
		cp ~/files/"${2##*/}" .
	}'
fi
[ -s "$home/steps" ]
{ echo 'set -ex'; echo "$fake"; cat "$home/steps"; } > "$home/run"
mkdir "$home/examples"
cp -R tests README.md "$home/examples/"
chown -R tester: "$home"
su - tester -c 'sh ~/run'
# Can the user call them now, and read the man pages?
cat > "$home/after" <<'X'
set -e
for t in wontrun waitsfor likeit fdgrow undermount exitof secretfd sigwhy stillon nsheld; do
	[ "$(command -v "$t")" = "/usr/local/bin/$t" ]
	"$t" --version
	[ -r "/usr/local/share/man/man1/$t.1" ]
done
X
chown tester: "$home/after"
su - tester -c 'sh ~/after'
su - tester -c 'sh examples/tests/run.sh /usr/local/bin readme'

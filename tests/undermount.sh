#!/bin/sh
# dash, bash and busybox have ulimit -n and -S.
# shellcheck disable=SC3045
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
u=$BIN/undermount
cd "$tmp" || exit 1

usage undermount
run "$u"; status "no argument" 2
run "$u" ""; status "empty argument" 2
run "$u" a b; status "two arguments" 2
run "$u" "$tmp/none"; status "missing path" 2; has "missing path: reason" "No such file" err
run "$u" /; status "the root" 2; has "the root: reason" "is the root" err
mkdir plain; run "$u" plain; status "not a mount point" 2; has "says so" "is not a mount point" err

# The rest runs in a mount namespace of its own: nothing is mounted outside.
if [ "${1:-}" != inside ]; then
	if [ "$(id -u)" = 0 ] && unshare -m true 2>/dev/null; then
		unshare -m sh "$0" inside || bad=1
	else skip "real mounts" "needs root and unshare"; fi
	exit
fi
mount --make-rprivate / || exit 1
m=$tmp/mnt; mkdir "$m"
mount -t tmpfs none "$m" || exit 1	# so that sizes are the same everywhere
cd "$m" || exit 1
on() { mount -t tmpfs -o size=1m top "$1" || fail "mount $1"; }

mkdir empty; on empty; echo visible > empty/x
run "$u" empty; status "empty directory: status" 0
has "empty directory: says so" "$m/empty: nothing hidden under the tmpfs mount"

mkdir -p old/sub; head -c 1048576 /dev/zero > old/big; head -c 40960 /dev/zero > old/sub/small
ln old/big old/sub/again; ln -s /etc old/link; ln -s ../.. old/sub/up
on old; echo visible > old/other
mounts=$(cat /proc/self/mountinfo)
run "$u" old; status "hidden files: status" 1
has "size and count, hard link once, symlinks not followed" ": 1.0 MiB in 4 files and 1 directory hidden"
if [ "$mounts" = "$(cat /proc/self/mountinfo)" ]; then ok "mounts are as before"; else fail "mounts changed"; fi
run "$u" old/; status "slash at the end" 1
ln -s old short; run "$u" short; status "symbolic link to the mount point" 1; has "shows the real path" "$m/old:"
run sh -c 'cd old && "$0" .' "$u"; status "relative path" 1

on old; run "$u" old; status "two mounts: status" 1
has "two mounts: the lowest directory" "in 4 files"; has "two mounts: note" "note: 2 mounts are stacked"

# A mount inside the hidden part must not be counted.
mkdir -p nest/in; on nest/in; head -c 500000 /dev/zero > nest/in/x; on nest
run "$u" nest; status "mount inside the hidden directory: status" 1
has "mount inside the hidden directory: not counted" "in 0 files and 1 directory hidden"

mkdir cover cover/m; echo x > cover/m/f; on cover/m; on cover; mkdir cover/m
run "$u" cover/m; status "covered mount point" 2

nasty=$(printf 'a b\\c\n\033[31m\tz'); mkdir "$nasty"; echo x > "$nasty/f"; on "$nasty"
run "$u" "$nasty"; status "nasty name: status" 1; has "nasty name: escaped" 'a b'
if grep -q "$(printf '\033')" out ../out 2>/dev/null; then fail "nasty name: escape code printed"; else ok "nasty name: no escape code"; fi

echo hidden > file; echo top > top; mount --bind top file
run "$u" file; status "mount on a file" 1
: > nofile; mount --bind top nofile; run "$u" nofile; status "mount on an empty file" 0

mkdir deep; ( cd deep && i=0 && while [ "$i" -lt 1500 ]; do mkdir d && cd d || exit 1; i=$((i + 1)); done )
on deep; ( ulimit -S -n 100; "$u" deep ) > "$tmp/out" 2> "$tmp/err"; rc=$?
status "1500 directories deep, few descriptors" 1; has "1500 directories deep: all" "1500 directories"
( ulimit -n 100; "$u" deep ) > "$tmp/out" 2> "$tmp/err"; rc=$?
status "not everything could be read" 2; has "not everything could be read: says so" "could not be read" err

mkdir priv priv/m; mount -t tmpfs none priv; mkdir priv/m; echo x > priv/m/f
mount --make-unbindable priv; on priv/m
run "$u" priv/m; status "unbindable" 2; has "unbindable: reason" "refuses to copy" err

# Files that come and go while it reads.
mkdir busy; i=0; while [ $i -lt 300 ]; do echo x > busy/keep$i; i=$((i + 1)); done
sh -c 'cd busy && while :; do for i in 1 2 3 4 5 6 7 8 9; do mkdir d$i; : > d$i/f; done; rm -rf d?; done' 2>/dev/null &
p=$!; pids="$pids $p"; sleep 0.2; on busy
n=0; wrong=0; while [ $n -lt 50 ]; do run "$u" busy; [ $rc -eq 1 ] || { wrong=$((wrong + 1)); cat "$tmp/err"; }; n=$((n + 1)); done
if [ $wrong = 0 ]; then ok "files that come and go"; else fail "files that come and go: $wrong wrong"; fi

if can_nobody; then
	chmod 755 "$tmp" "$m"; cp "$u" ./u
	as_nobody ./u old; status "ordinary user" 2; has "ordinary user: reason" "needs root" err
else skip "ordinary user" "needs setpriv"; fi
cd /; umount -R -l "$m"

exit $bad

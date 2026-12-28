#!/bin/sh
# shellcheck disable=SC2016
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
s=$BIN/stillon
cd "$tmp" || exit 1
chmod 755 .

# $1 in single quotes is for the inner shell.
usage stillon
run "$s"; status "no argument" 2
run "$s" --what; status "unknown option" 2
run "$s" /none; status "missing device" 2; has "missing device: reason" "No such file" err
run "$s" /dev/null; status "character device" 2; has "character device: reason" "is not a block device" err
run "$s" "$tmp"; status "directory" 2

loops=
# Called through $cleanup.
# shellcheck disable=SC2317
free() { for l in $loops; do losetup -d "$l" 2>/dev/null; done; }
# disk FILE SIZE - a loop device in $dev.
disk() {
	truncate -s "$2" "$1" && dev=$(losetup -f --show "$1" 2>/dev/null) && loops="$loops $dev"
}
if [ "$(id -u)" != 0 ] || ! unshare -m true 2>/dev/null || ! command -v mkfs.ext4 > /dev/null ||
   ! disk plain.img 8M; then
	skip "real devices" "needs root, loop devices and mkfs.ext4"; exit
fi
cleanup=free
mkfs.ext4 -q "$dev"; ext=$dev; name=${dev##*/}
number=$(cat "/sys/class/block/$name/dev")
grep -q " $number " /proc/self/mountinfo && fail "test device is already mounted"

# Even root may not read everything, for example the init of some sandboxes.
free=0; [ "$(stat -L -c %i /proc/self/ns/pid)" = 4026531836 ] || free=2	# a container
for n in /proc/[0-9]*/ns/mnt; do
	[ ! -d "${n%/ns/mnt}" ] || stat -L "$n" > /dev/null 2> why || { grep -q "denied\|not permitted" why && free=2; }
done
run "$s" "$ext"; status "mounted nowhere: status" $free; has "mounted nowhere" "$ext: not mounted in "

# The real fault: it was mounted when a "container" started, then unmounted here.
nasty=$(printf 'a b\\c\n\033[31mz')
mkdir mnt "$nasty"
unshare -m --propagation private sh -c 'mount "$1" "$2" && : > ready; exec sleep 100' x "$ext" "$tmp/mnt" & p=$!; pids="$pids $p"
await is $p sleep S
ns=$(readlink /proc/$p/ns/mnt)
if grep -q " $number " /proc/self/mountinfo; then fail "mount is visible here"; else ok "not mounted here"; fi
run "$s" "$ext"; status "mounted elsewhere: status" 1
has "mounted elsewhere: place, namespace, process" "$tmp/mnt in namespace $ns, seen by $p sleep"
nsenter -m -t $p sleep 50 & q=$!; pids="$pids $q"; await is $q sleep S
run "$s" "$ext"
if [ "$(wc -l < out)" -eq 1 ]; then ok "each namespace once"; else fail "each namespace once"; cat out; fi
nsenter -m -t $p mount --bind "$tmp/mnt" "$tmp/$nasty"
run "$s" "$ext"; has "bind mount with a nasty name" 'a b'; has "escaped" '\x0a\x1b[31mz in namespace'
if [ "$(wc -l < out)" -eq 2 ]; then ok "both places"; else fail "both places"; cat out; fi

if can_nobody; then
	cp "$s" ./s; as_nobody ./s "$ext"; status "ordinary user: does not claim it is free" 2
	has "ordinary user: reason" "could not read" err
else skip "ordinary user" "needs setpriv"; fi
kill $q $p; wait $p 2>/dev/null; wait $q 2>/dev/null; sleep 0.2
run "$s" "$ext"; status "free again" $free

if [ $free = 0 ]; then
	run unshare -pf --mount-proc "$s" "$ext"; status "in a container: does not claim it is free" 2
	has "in a container: reason" "outside of it were not seen" err
fi

# Only one thread is in the other namespace.
cat > thread.c <<'X'
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <sys/mount.h>
#include <unistd.h>
static char **v;
static void *t(void *x)
{
	if (unshare(CLONE_NEWNS) || mount("", "/", 0, MS_REC | MS_PRIVATE, 0) || mount(v[1], v[2], "ext4", 0, 0)) perror("mount");
	else { FILE *f = fopen(v[3], "w"); fclose(f); }
	for (;;) sleep(100);
	return x;
}
int main(int n, char **a) { pthread_t p; v = a; alarm(60); if (n < 4) return 2; pthread_create(&p, 0, t, 0); for (;;) sleep(100); }
X
${CC:-cc} -pthread -o thread thread.c || exit 1
rm -f ready; ./thread "$ext" "$tmp/mnt" "$tmp/ready" & p=$!; pids="$pids $p"
await [ -e ready ]
run "$s" "$ext"; status "namespace of one thread" 1; has "namespace of one thread: process" "seen by $p thread"
kill $p; wait $p 2>/dev/null; sleep 0.2

# udev may be missing, so make the device file here. Partition: ask for the whole disk.
truncate -s 8M part.img; printf '2048,,L\n' | sfdisk -q part.img > /dev/null 2>&1
# shellcheck disable=SC2046  # two numbers
if dev=$(losetup -P -f --show part.img 2>/dev/null) && loops="$loops $dev" && sleep 0.3 &&
   part=${dev##*/}p1 && [ -r "/sys/class/block/$part/dev" ] && mknod p1 b $(tr : " " < "/sys/class/block/$part/dev") && mkfs.ext4 -q p1; then
	unshare -m --propagation private sh -c 'mount "$1" "$2"; exec sleep 50' x "$tmp/p1" "$tmp/mnt" & p=$!; pids="$pids $p"; await is $p sleep S
	run "$s" "$dev"; status "partition of the disk" 1; has "partition of the disk: place" "$tmp/mnt in"
	run "$s" "$ext"; status "another disk is not mixed up" $free
	kill $p; wait $p 2>/dev/null
else skip "partition" "needs sfdisk and partitions on loop devices"; fi

# btrfs over two devices: mountinfo names only the first.
if command -v mkfs.btrfs > /dev/null && disk b1.img 128M && one=$dev && disk b2.img 128M && two=$dev &&
   mkfs.btrfs -q "$one" "$two" > /dev/null 2>&1; then
	unshare -m --propagation private sh -c 'mount -o "device=$1,device=$2" "$1" "$3" && : > btrfs; exec sleep 50' x "$one" "$two" "$tmp/mnt" 2>/dev/null & p=$!; pids="$pids $p"; await is $p sleep S
	if [ -e btrfs ]; then
		run "$s" "$one"; status "btrfs, first device" 1; has "btrfs: place" "$tmp/mnt in"
		run "$s" "$two"; status "btrfs, second device" 1
		run "$s" "$ext"; status "btrfs is not mixed up with another disk" $free
	else skip "btrfs" "this kernel cannot mount it here"; fi
	kill $p; wait $p 2>/dev/null; sleep 0.3
else skip "btrfs" "needs mkfs.btrfs"; fi

# Namespaces that come and go.
(i=0; while [ $i -lt 60 ]; do unshare -m sleep 0.01; i=$((i + 1)); done) & p=$!; pids="$pids $p"
n=0; wrong=0; while [ $n -lt 30 ]; do run "$s" "$ext"; [ $rc -eq $free ] || { wrong=$((wrong + 1)); cat out err; }; n=$((n + 1)); done
if [ $wrong = 0 ]; then ok "namespaces that come and go"; else fail "namespaces that come and go: $wrong wrong"; fi
wait $p

exit $bad

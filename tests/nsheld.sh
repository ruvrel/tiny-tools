#!/bin/sh
# $1 in single quotes is for the inner shell.
# shellcheck disable=SC2016
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
s=$BIN/nsheld
cd "$tmp" || exit 1
chmod 755 .

usage nsheld
run "$s" x; status "argument" 2

# 6.19 was read in the kernel source, not taken from the tool.
kernel=$(uname -r)
major=${kernel%%.*}; minor=${kernel#*.}; minor=${minor%%[!0-9]*}
if [ "$major" -lt 6 ] || { [ "$major" -eq 6 ] && [ "$minor" -lt 19 ]; }; then
	run "$s"; status "old kernel: status" 2; has "old kernel: reason" "needs Linux 6.19" err
	skip "finding namespaces" "kernel $kernel is older than 6.19"; exit
fi
if [ "$(id -u)" != 0 ] || [ "$(stat -L -c %i /proc/self/ns/pid)" != 4026531836 ]; then
	run "$s"; status "container or not root: status" 2
	skip "finding namespaces" "needs root outside of a container"; exit
fi

# shellcheck disable=SC2317  # "await" calls it
gone() { run "$s"; ! grep -qF "$1" out; }

run "$s"; before=$rc; cp out before; status "nothing held yet" 0
has "nothing held yet: says so" "namespaces have a process"

unshare -n sleep 100 & p=$!; pids="$pids $p"; await is $p sleep S
net=$(readlink /proc/$p/ns/net)
run "$s"; status "a namespace with a process is not listed" "$before"

# Held by an open file. The process that was in it ends.
sh -c 'exec 9< "/proc/$1/ns/net"; exec sleep 100' x $p & h=$!; pids="$pids $h"; await is $h sleep S
kill $p; wait $p 2>/dev/null; sleep 0.3
run "$s"; status "held by an open file: status" 1
has "held by an open file: namespace" "$net has no process"
has "held by an open file: by whom" "held by $h sleep, which has it open as descriptor 9"
kill $h; wait $h 2>/dev/null
await gone "$net"; hasnt "gone when the file is closed" "$net"

# Held by a bind mount, as "ip netns add" does it.
nasty=$(printf 'a b\n\033[31mz'); : > "$nasty"
unshare -u sleep 100 & p=$!; pids="$pids $p"; await is $p sleep S
uts=$(readlink /proc/$p/ns/uts); mount --bind /proc/$p/ns/uts "$nasty"
kill $p; wait $p 2>/dev/null; sleep 0.3
run "$s"; status "held by a mount: status" 1; has "held by a mount: namespace" "$uts has no process"
has "held by a mount: escaped place" 'z, seen by'; has "held by a mount: place" "held by the mount $tmp/a"
if grep -q "$(printf '\033')" out; then fail "escape code printed"; else ok "no escape code"; fi
# A service with a mount namespace of its own has its own copy of the mount.
copies=$(for q in /proc/[0-9]*; do grep -qF " $uts " "$q/mountinfo" && readlink "$q/ns/mnt"; done 2>/dev/null | sort -u | wc -l)
if [ "$(grep -c "held by the mount" out)" -eq "$copies" ]; then ok "the mount once for each mount namespace"
else fail "the mount not $copies times"; cat out; fi
umount "$nasty"; await gone "$uts"; hasnt "gone after umount" "$uts"

# A user namespace lives because another one belongs to it.
if unshare -Un true 2> why; then
	unshare -Un sleep 100 & p=$!; pids="$pids $p"; await is $p sleep S
	net=$(readlink /proc/$p/ns/net); user=$(readlink /proc/$p/ns/user)
	sh -c 'exec 9< "/proc/$1/ns/net"; exec sleep 100' x $p & h=$!; pids="$pids $h"; await is $h sleep S
	kill $p; wait $p 2>/dev/null; sleep 0.3
	run "$s"; has "owner: listed" "$user has no process"; has "owner: reason" "held by the namespace $net, which belongs to it"
	kill $h; wait $h 2>/dev/null
else skip "owner of another namespace" "$(cat why)"; fi

# Only one thread is in it: that is a process too.
printf '#define _GNU_SOURCE\n#include <pthread.h>\n#include <sched.h>\n#include <unistd.h>\nstatic void *t(void *x) { unshare(CLONE_NEWUTS); for (;;) sleep(9); return x; }\nint main(void) { pthread_t p; alarm(60); pthread_create(&p, 0, t, 0); for (;;) sleep(9); }\n' > thread.c
${CC:-cc} -pthread -o thread thread.c || exit 1
sleep 0.5; run "$s"; rest=$rc
./thread & p=$!; pids="$pids $p"
# shellcheck disable=SC2317
two() { [ "$(readlink "/proc/$p/task"/*/ns/uts | sort -u | wc -l)" = 2 ]; }
await two
run "$s"; status "namespace of one thread is in use" "$rest"

unshare -pf --mount-proc "$s" > out 2> err; rc=$?; status "in a container: no false answer" 2
has "in a container: reason" "outside of a container" err
if can_nobody; then cp "$s" ./s; as_nobody ./s; status "ordinary user" 2; has "ordinary user: reason" "needs root" err
else skip "ordinary user" "needs setpriv"; fi

(i=0; while [ $i -lt 40 ]; do unshare -nu true; i=$((i + 1)); done) & p=$!; pids="$pids $p"
n=0; wrong=0; while [ $n -lt 20 ]; do run "$s"; [ $rc = "$before" ] || { wrong=$((wrong + 1)); cat out err; }; n=$((n + 1)); done
if [ $wrong = 0 ]; then ok "namespaces that come and go"; else fail "namespaces that come and go: $wrong wrong"; fi

exit $bad

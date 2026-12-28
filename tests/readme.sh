#!/bin/sh
# readme.sh - make the situation of every example in README.md, run the same
# commands and compare each line of the output with README.md. Only what differs
# from run to run is left open: PIDs, versions, the numbers of namespaces, loop
# devices and descriptors, and the function of the kernel that a process sleeps in.
# Not a part of "make test": the "before" commands look different on some systems.
# $ in single quotes is for the inner shell or for Python.
# shellcheck disable=SC2016
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
PATH=$BIN:$PATH
cd "$tmp" || exit 1

plain() {
	sed -E -e 's/^ +//' -e 's/\b[0-9]{3,}\b/N/g' -e 's/loop[0-9]+/loopN/g' \
		-e 's,self/fd/[0-9]+,self/fd/N,' -e 's/Python [0-9.]+/Python V/' \
		-e 's/^mke2fs .*/mke2fs V/' -e 's/^N S +[a-z_0-9]+ /N S W /' \
		-e 's/[[:space:]]+/ /g' -e 's/ $//'
}
# Without the "$ " of a prompt, so that commands are not taken for output.
grep '^    ' "$here/../README.md" | grep -v '^    \$ ' | plain > readme

# same NAME [LEAVE_OUT] - each line of out and err must be in README.md. Lines with
# LEAVE_OUT depend on the machine and are only shown.
same() {
	cat out err | sed 's/^/  > /'
	cat out err | grep -v -e "${2:-^\$}" | plain > got
	[ -s got ] || { fail "$1: no output"; return; }
	while IFS= read -r l; do
		grep -qxF -e "$l" readme || { fail "$1: not in README.md: $l"; return; }
	done < got
	ok "$1"
}
python=$(command -v python3)
# An ordinary user takes sudo where README.md does, if it asks for no password.
sudo=
[ "$(id -u)" = 0 ] || ! sudo -n true 2>/dev/null || sudo="sudo -n"
# The examples come from a system where sh is dash. Others say it differently.
is_dash() { cmp -s "$(command -v sh)" "$(command -v dash)"; }

if [ "${1:-}" = mounts ]; then	# in a mount namespace of its own, see below
	mount --make-rprivate / && mount -t tmpfs -o size=64m disk /mnt || exit 1
	mkdir /mnt/backup /mnt/data; head -c 40000000 /dev/zero > /mnt/backup/x
	mount -t tmpfs none /mnt/backup
	run df -h /mnt; same "undermount, before: df"
	run du -sh /mnt; same "undermount, before: du"
	run undermount /mnt/backup; status "undermount: status" 1; same "undermount"

	truncate -s 16M disk.img
	if command -v mkfs.ext4 > /dev/null && mkfs.ext4 -q disk.img && dev=$(losetup -f --show disk.img); then
		cleanup='losetup -d '$dev
		mount "$dev" /mnt/data
		# exec: the PID that is stopped at the end must be that of sleep.
		unshare -m sleep 100 & pids="$pids $!"; await is $! sleep S
		umount /mnt/data
		run mkfs.ext4 "$dev"; same "stillon, before"
		run stillon "$dev"; same "stillon" "could not read\|this is a container"
		has "stillon: names the process" "seen by $! sleep"
		kill -KILL $!; wait $! 2>/dev/null
	else skip "stillon" "needs mkfs.ext4 and a loop device"; fi
	exit $bad
fi

if [ "${1:-}" = namespaces ]; then	# the same
	mount --make-rprivate / && mount -t tmpfs none /run || exit 1
	mkdir /run/netns; : > /run/netns/old
	unshare -n sleep 100 & n=$!; pids="$pids $n"; await is $n sleep S
	sh -c 'exec 9< "/proc/$1/ns/net"; exec sleep 100' x $n & h=$!; pids="$pids $h"; await is $h sleep S
	kill $n; wait $n 2>/dev/null
	unshare -n sleep 100 & n=$!; pids="$pids $n"; await is $n sleep S
	mount --bind /proc/$n/ns/net /run/netns/old
	kill $n; wait $n 2>/dev/null; sleep 0.5
	run lsns -t net; sed 's/^/  > /' out
	has "nsheld, before" "/run/netns/old"
	run nsheld; status "nsheld: status" 1
	has "nsheld: names the process" "held by $h sleep, which has it open as descriptor 9"
	# The PIDs of a virtual machine are too short to be left open by "plain".
	sed -i "s/held by $h sleep/held by 99 sleep/; s/seen by [0-9]* [a-z]*/seen by 1 init/" out
	same "nsheld"
	exit $bad
fi

# "plain" knows a PID by its three digits.
until sh -c '[ $$ -gt 99 ]'; do :; done

printf '#!/bin/sh\r\necho hello\r\n' > install.sh; chmod 755 install.sh
if is_dash; then
	run sh -c ./install.sh; same "wontrun, before"
else skip "wontrun, before" "sh is not dash"; fi
run wontrun ./install.sh; status "wontrun: status" 1; same "wontrun"
run sed -i 's/\r$//' ./install.sh; run ./install.sh; has "wontrun: the fix helps" hello

: > a; : > b
# Each takes its second lock when both have their first, one after the other, because
# the order of the PIDs is the order of the lines.
wait_for='until [ -e "$1" ]; do sleep 0.1; done'
sh -c "exec 8> a 9> b; flock 8; $wait_for; flock 9; :" x second & p=$!
sh -c "exec 8> a 9> b; flock 9; : > second; $wait_for; flock 8; :" x third & q=$!; pids="$pids $p $q"
# shellcheck disable=SC2317  # "await" calls it
in_flock() { c=$(cat "/proc/$1/task/$1/children") && is "${c% }" flock S; }
await [ -e second ]; await in_flock $p; : > third; await in_flock $q
run ps -o pid,stat,wchan:20,comm $p; same "waitsfor, before"
run $sudo "$BIN/waitsfor" $p
if [ $rc = 2 ] && [ "$(id -u)" != 0 ] && [ -z "$sudo" ]; then skip "waitsfor" "$(cat err)"
else status "waitsfor: status" 1; same "waitsfor"; fi
kill $p $q; wait $p $q 2>/dev/null

if [ -n "$python" ]; then
	mkdir empty; env -i PATH="$tmp/empty" "$(command -v sleep)" 100 & p=$!; pids="$pids $p"
	await is $p sleep S
	run python3 --version; same "likeit, before"
	run likeit $p python3 --version; status "likeit: status" 127; same "likeit"

	mkfifo go; exec 8<> go
	python3 -c 'f = [open("/etc/hosts") for i in range(20)]
print("ready", flush=True)
input()
f += [open("/etc/hosts") for i in range(40)]
print("finished", flush=True)
input()' <&8 8>&- > said 2>&1 & p=$!; pids="$pids $p"; await grep -q ready said
	# shellcheck disable=SC2012
	ls /proc/$p/fd | wc -l > out; : > err; same "fdgrow, before"
	fdgrow $p 10 > out 2> err & g=$!; await is $g fdgrow SZ; echo >&8
	wait $g; rc=$?; status "fdgrow: status" 1; same "fdgrow"
	kill $p; wait $p 2>/dev/null

	# "&" in a script starts it with INT and QUIT ignored, so they are set back.
	setsid sh -c 'python3 -c "$1" & echo $! > pid; wait' x 'import signal, time
signal.signal(signal.SIGINT, signal.SIG_DFL)
signal.signal(signal.SIGQUIT, signal.SIG_DFL)
signal.signal(signal.SIGTERM, signal.SIG_IGN)
open("ignored", "w")
time.sleep(60)' & pids="$pids $!"; await [ -e ignored ]; read -r p < pid; pids="$pids $p"
	await is "$p" python3 S
	kill "$p"; sleep 0.2
	run ps -o pid,stat,wchan:20,comm "$p"; same "sigwhy, before"
	run sigwhy "$p"; status "sigwhy: status" 1; same "sigwhy"
else skip "likeit, fdgrow and sigwhy" "need python3"; fi

mkfifo end; exec 9<> end
sh -c 'read -r line <&9; kill -9 $$' & p=$!; pids="$pids $p"; await is $p sh S
if command -v bash > /dev/null; then run bash -c "wait $p"; same "exitof, before"; fi
exitof $p > out 2> err & e=$!; await is $e exitof SZ; echo >&9; wait $e; rc=$?
exec 8>&- 9>&-
if [ $rc = 125 ]; then skip "exitof" "$(cat err)"; else status "exitof: status" 137; same "exitof"; fi

sh -c ': --password "$1"; sleep 3' mydb FAKE-123 & p=$!; pids="$pids $p"
if is_dash; then await is $p sh S; run ps -o args= -p $p; same "secretfd, before"
else skip "secretfd, before" "sh is not dash"; fi
echo FAKE-123 > db.secret
secretfd sh -c 'ps -o args= -p $$; echo "$SECRET_FILE"; cat "$SECRET_FILE"' < db.secret > out 2> err
rc=$?; status "secretfd: status" 0; same "secretfd"

if $sudo unshare -m true 2>/dev/null; then $sudo unshare -m env BIN="$BIN" sh "$here/readme.sh" mounts || bad=1
else skip "undermount and stillon" "need root"; fi

run $sudo "$BIN/nsheld"
if [ $rc = 2 ]; then skip "nsheld" "$(cat err)"
else $sudo unshare -m env BIN="$BIN" sh "$here/readme.sh" namespaces || bad=1; fi
exit $bad

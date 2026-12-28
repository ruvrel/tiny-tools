#!/bin/sh
# Each case is made by tests/stuck.c, which says which PIDs belong to it.
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
w=$BIN/waitsfor
# A DEADLOCK is certain only if every process can be read. In some sandboxes even
# root cannot read process 1; then use a PID namespace of our own.
if [ "$(id -u)" = 0 ] && [ -z "$TINY_NS" ] && ! ls /proc/1/fd > /dev/null 2>&1 &&
   unshare -pfm --mount-proc true 2> /dev/null; then
	TINY_NS=1 unshare -pfm --mount-proc --kill-child sh "$0" || bad=1
	exit $bad
fi
# An ordinary user cannot read the processes of others either. So do it twice: here,
# where the tool must not be certain, and as root of a user namespace, where it must.
ordinary=
if [ "$(id -u)" != 0 ]; then
	ordinary=1
	if unshare -Urpf --mount-proc true 2> /dev/null; then
		echo "-- in a user namespace"
		TINY_NS=user unshare -Urpf --mount-proc --kill-child sh "$0" || bad=1
		echo "-- outside of it"
	else skip "every process can be read" "this system does not allow user namespaces"; fi
fi
cd "$tmp" || exit 1
chmod 755 "$tmp"
${CC:-cc} -pthread -o stuck "$here/stuck.c" || exit 1

# What the processes in "pids" do: nothing, if this stays the same.
# shellcheck disable=SC2317  # "await" calls them
doing() { while read -r q; do cat "/proc/$q/task"/*/status; done < pids 2>/dev/null | grep "ctxt\|^State"; }
# shellcheck disable=SC2317
still() {
	doing > doing1; sleep 0.1; doing > doing2
	cmp -s doing1 doing2 && ! grep -q "^State:.[RD]" doing1
}
# begin MODE - start it, wait until it is stuck, set $p1 $p2 $p3.
begin() {
	rm -f pids lock_a lock_b
	bg ./stuck "$1" "$tmp"
	job=$pid
	i=0
	while [ ! -s pids ]; do
		i=$((i + 1)); [ $i -lt 100 ] || { fail "$1 did not start"; return 1; }
		sleep 0.05
	done
	[ "$1" = pingpong ] || await still
	# shellcheck disable=SC2046
	set -- $(cat pids)
	p1=$1 p2=$2 p3=$3
}
end() { kill -KILL "$job" 2>/dev/null; wait "$job" 2>/dev/null; }

# line NAME REGEX - one line of the output must match.
line() {
	if grep -qE -e "$2" out; then ok "$1"; else fail "$1 (no line: $2)"; sed 's/^/  | /' out err; fi
}
noline() {
	if grep -qE -e "$2" out; then fail "$1 (line: $2)"; sed 's/^/  | /' out err; else ok "$1"; fi
}

usage waitsfor
run "$w"; status "no argument" 2
run "$w" x; status "not a number" 2
run "$w" 0; status "PID 0" 2
run "$w" -5; status "negative PID" 2
run "$w" 12x; status "number with a tail" 2
run "$w" 99999999999999999999; status "number too large" 2
run "$w" 1 2; status "two arguments" 2
run "$w" 4194304; status "PID that does not exist" 2; has "says so" "no such process" err

# What to expect. This asks the kernel, not the tool; root must always be certain.
sees_all() {
	for d in /proc/[0-9]*; do ls "$d/fd" > /dev/null 2>&1 || [ ! -d "$d" ] || return 1; done
}
dead=1 word="DEADLOCK: these wait only for each other: "
if [ -n "$ordinary" ] && ! sees_all; then
	dead=2 word="perhaps a deadlock, not everything could be read: "
fi
bg sleep 100; await is "$pid" sleep S
if [ -n "$ordinary" ] && ! cat "/proc/$pid/syscall" > /dev/null 2>&1; then
	# Yama, on by default in Ubuntu, forbids this even for one's own processes.
	for m in popen popen-ok ring self reader flock posix ofd flock-heir cross threads pool \
		group one pidfd stopped zombie name pingpong; do
		begin $m || continue
		run "$w" "$p1"; status "$m, not allowed to look: status" 2
		has "$m, not allowed to look: reason" "root may look" err
		[ $m != flock-heir ] || kill -KILL "$p2"
		end
	done
	skip "what they wait for" "Yama does not allow an ordinary user to look"
	exit $bad
fi

begin popen; run "$w" "$p1"
status "wait and full pipe: status" $dead
line "parent waits for its child" "^$p1 stuck waits for the end of a child process:$"
line "child waits for a reader" "^  $p2 stuck waits for a full pipe, read by$"
line "deadlock names both" "^$word$p1 stuck, $p2 stuck$"
run "$w" "$p2"; status "the same from the other side" $dead; end

begin popen-ok; run "$w" "$p1"
status "full pipe with another reader: status" 0
line "names the reader" "^    $p3 stuck waits in (clock_)?nanosleep\(\)"
noline "no deadlock" "DEADLOCK|deadlock"; end

begin ring; run "$w" "$p2"
status "ring of three pipes: status" $dead
line "ring is complete" "^      $p2 stuck \(see above\)$"
line "deadlock names all three" "^$word$p2 stuck, $p3 stuck, $p1 stuck$"; end

begin self; run "$w" "$p1"
status "holds its own write end: status" $dead
line "it waits for itself" "^$word$p1 stuck$"; end

begin reader; run "$w" "$p1"
status "one of two writers is free: status" 0
line "first writer" "^  $p2 stuck waits for data from a pipe, written by"
line "second writer" "^ +$p3 stuck waits in"
noline "a possible writer is no deadlock" "DEADLOCK|deadlock"; end

for m in flock posix ofd flock-heir; do
	begin $m; run "$w" "$p1"
	status "$m: status" 0
	line "$m: waits for a lock" "^$p1 stuck waits for file lock, held by$"
	line "$m: owner" "^  $p2 stuck waits in"
	if [ "$(wc -l < out)" -eq 2 ]; then ok "$m: nobody else"; else fail "$m: extra lines"; cat out; fi
	[ $m != flock-heir ] || kill -KILL "$p2"
	end
done

begin cross; run "$w" "$p1"
status "two locks in opposite order: status" $dead
line "deadlock names both owners" "^$word$p1 stuck, $p2 stuck$"; end

begin threads; run "$w" "$p1"
status "another thread is free: status" 0
line "first thread" "^  thread $p1 waits for data from a pipe"
line "second thread" "^  thread [0-9]+ waits in (clock_)?nanosleep"; end

begin pool; run "$w" "$p1"
status "five threads, one pipe: status" 0
line "one line for all" "^$p1 stuck waits for data from a pipe, written by$"
line "the writer once" "^  $p2 stuck"
if [ "$(wc -l < out)" -eq 2 ]; then ok "pool: nothing twice"; else fail "pool: extra lines"; cat out; fi; end

for m in group one pidfd; do
	begin $m || continue
	run "$w" "$p1"
	status "wait for $m: status" 0
	line "wait for $m: the right child" "^  $p2 stuck"
	noline "wait for $m: not the other child" "^  $p3 "; end
done

begin stopped; run "$w" "$p1"
status "stopped writer: status" 0
line "stopped writer: reason" "^  $p2 stuck - it is stopped"; end
begin zombie; run "$w" "$p1"
if { [ -n "$ordinary" ] || [ "$TINY_NS" = user ]; } && ! cat "/proc/$p1/syscall" > /dev/null 2>&1; then
	# The files of a process that has ended belong to root.
	status "ended process: status" 2; has "ended process: reason" "root may look" err
else status "ended process: status" 0; line "ended process: reason" "it has ended"; fi; end

begin name; run "$w" "$p1"; has "name with escape codes" 'a\x1b[31m\x0ab waits'; end

begin pingpong
n=0; wrong=0
while [ $n -lt 200 ]; do
	timeout 20 "$w" "$p1" > out 2> err || { wrong=$((wrong + 1)); cat out err; }
	n=$((n + 1))
done
if [ $wrong -eq 0 ]; then ok "busy pair is never a deadlock (200 looks)"
else fail "busy pair: $wrong wrong answers"; fi; end

# Processes that end while waitsfor reads them.
n=0; wrong=0
while [ $n -lt 40 ]; do
	rm -f pids; ./stuck quit "$tmp" & job=$!
	while [ ! -s pids ] && kill -0 $job 2>/dev/null; do :; done
	read -r p1 < pids
	timeout 20 "$w" "$p1" > out 2> err; rc=$?
	{ [ $rc -eq 0 ] || [ $rc -eq 2 ]; } || { wrong=$((wrong + 1)); echo "status $rc"; cat out err; }
	wait $job
	n=$((n + 1))
done
if [ $wrong -eq 0 ]; then ok "processes that end meanwhile (40 times)"; else fail "ending processes: $wrong wrong"; fi

mkfifo fifo; bg sh -c 'exec sleep 100 > fifo'; f2=$pid; bg sh -c 'exec dd bs=1 count=1 of=/dev/null < fifo'; f1=$pid
await is "$f2" sleep S; await is "$f1" dd S; run "$w" "$f1"; status "named FIFO: status" 0
line "named FIFO: writer" "^  $f2 "

if can_nobody; then
	cp "$w" ./w; begin self
	as_nobody ./w "$p1"; status "process of another user" 2
	has "process of another user: reason" "root may look" err; end
	chmod 777 .; rm -f pids
	setpriv --reuid=65534 --regid=65534 --clear-groups ./stuck popen "$tmp" & job=$!
	await [ -s pids ]; await still
	read -r p1 < pids
	# Yama, on by default in Ubuntu, forbids this even for one's own processes.
	yama=$(cat /proc/sys/kernel/yama/ptrace_scope 2>/dev/null || echo 0)
	as_nobody ./w "$p1"
	if [ "$yama" -eq 0 ]; then
		status "ordinary user, own processes: not certain" 2
		has "ordinary user: careful words" "perhaps a deadlock"
		has "ordinary user is told what is missing" "could not be read" err
	else
		status "ordinary user, Yama says no" 2
		has "Yama: reason" "root may look" err
	fi; end
else skip "ordinary user" "needs root and setpriv"; fi

exit $bad

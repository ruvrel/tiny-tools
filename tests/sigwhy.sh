#!/bin/sh
# $$ in single quotes is for the inner shell.
# shellcheck disable=SC2016
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
s=$BIN/sigwhy
cd "$tmp" || exit 1
chmod 755 .
${CC:-cc} -pthread -o sigs "$here/sigs.c" || exit 1

# look MODE - start it and ask; its PID is $p, its first line in "said". Without the
# "rm" the "ready" of the last one is taken for this one.
look() {
	rm -f said; ./sigs "$1" > said & p=$!; pids="$pids $p"
	await [ -s said ]
	case $1 in	# where it is after "ready"
	stop) await is $p sigs T ;;
	leader) await is $p sigs Z ;;
	vfork) await is $p sigs D ;;
	name) await grep -q ') S ' /proc/$p/stat ;;	# has a newline in it
	*) await is $p sigs S ;;
	esac
	run "$s" "${2:-$p}"
}
end() { kill -KILL "$p"; wait "$p" 2>/dev/null; }

usage sigwhy
run "$s"; status "no argument" 2
run "$s" x; status "not a number" 2
run "$s" 1 2; status "two arguments" 2
run "$s" 4194304; status "PID that does not exist" 2; has "says so" "no such process" err

look plain; status "nothing in the way: status" 0; has "nothing in the way" "$p sigs: Ctrl-C (INT) and kill (TERM) would end it."
hasnt "nothing blocked" "blocked"; end
look ignore; status "ignored: status" 1; has "ignored" "Ctrl-C (INT) and kill (TERM) are ignored."
has "ignored: list" "ignored: INT TERM"; end
look mixed; status "INT ignored, TERM blocked: status" 1
has "INT ignored" "Ctrl-C (INT) is ignored. kill (TERM) is blocked and waits"
has "TERM was sent already" "not delivered yet: TERM"; has "TERM in the list" "blocked: TERM"
has "real-time signal" "caught: RTMIN+3"; end	# 37, as glibc counts
look catch; status "caught: status" 0; has "caught" "are caught: the program decides"; end
look one; status "blocked in one thread of two: status" 0; has "another thread takes TERM" "kill (TERM) would end it"
has "one thread: list" "blocked in some threads only: USR1 TERM"; end
look all; status "blocked in all threads: status" 1; has "blocked in all threads" "kill (TERM) is blocked"
has "both: list" "blocked: TERM"; has "both: one more" "some threads only: USR1"; end
look leader; status "main thread has ended, another lives" 1; has "it is not called ended" "kill (TERM) is blocked"; end
look stop; status "stopped: status" 1; has "stopped" "It is stopped (state T)"; end
look vfork; status "state D: status" 1; has "state D" "1 of 1 threads waits inside the kernel (state D)"; end
look zombie; run "$s" "$(head -n 1 said)"; status "ended: status" 1
has "ended: names the parent" "Its parent $p sigs has not collected it"; end
look traced
if [ "$(wc -l < said)" -eq 2 ] && grep -q "^TracerPid:.$p" "/proc/$(head -n 1 said)/status"; then
	run "$s" "$(head -n 1 said)"; status "traced: status" 1; has "traced: by whom" "It is traced by $p sigs and stopped"
else skip "traced process" "ptrace is not allowed"; fi; end
look name; has "name is escaped" 'x\x1b[1m\x0ay: Ctrl-C'; end

# What it says is what happens.
look ignore; kill -TERM $p; sleep 0.1; if kill -0 $p 2>/dev/null; then ok "ignored: true"; else fail "ignored: ended"; fi; end
look plain; kill -TERM $p; wait $p; rc=$?; status "would end it: true" 143

if command -v setsid > /dev/null; then
	rm -f said; setsid sh -c 'echo $$ > leader; exec ./sigs plain' > said & await [ -s said ]; read -r p < leader; pids="$pids $p"
	run "$s" "$p"; has "no terminal" "It has no terminal"; end
fi
if script -qec true /dev/null > /dev/null 2>&1; then
	script -qec "sh -mc './sigs plain > bgsaid & echo \$! > bgpid; sleep 0.4; \"$s\" \$!; kill -9 \$!'" /dev/null > out 2>&1
	pids="$pids $(cat bgpid)"	# script may stop the shell before its last command
	has "background of a terminal" "in the background of its terminal"
else skip "background of a terminal" "needs script"; fi

if [ "$(id -u)" = 0 ] && unshare -pf true 2>/dev/null; then
	rm -f said; unshare -pf --kill-child ./sigs plain > said & u=$!; pids="$pids $u"; await [ -s said ]
	p=$(cat /proc/$u/task/$u/children 2>/dev/null); p=${p%% *}
	if [ -n "$p" ]; then
		pids="$pids $p"
		run "$s" "$p"; status "process 1 of a container: status" 1; has "process 1 of a container" "are dropped: it is process 1"
		kill -TERM "$p"; sleep 0.1; if kill -0 "$p"; then ok "dropped: true"; else fail "dropped: ended"; fi
		kill -KILL "$p"
	else skip "process 1 of a container" "cannot find its PID"; fi
else skip "process 1 of a container" "needs root and unshare"; fi

g=
for r in /sys/fs/cgroup /sys/fs/cgroup/unified; do
	[ -f $r/cgroup.procs ] && [ -f $r/cgroup.controllers ] && mkdir $r/tiny-test-$$ 2>/dev/null && g=$r/tiny-test-$$ && break
done
p=
[ -z "$g" ] || { ./sigs plain > said & p=$!; pids="$pids $p"; await is $p sigs S; }
if [ -n "$g" ] && echo $p > $g/cgroup.procs 2>/dev/null && echo 1 > $g/cgroup.freeze; then
	await grep -q "frozen 1" $g/cgroup.events
	run "$s" $p; status "frozen: status" 1; has "frozen" "control group is frozen"
	echo 0 > $g/cgroup.freeze
else skip "frozen control group" "no writable cgroup v2"; fi
[ -z "$p" ] || end
[ -z "$g" ] || { sleep 0.2; rmdir "$g"; }

if [ -d /proc/2 ] && ! readlink /proc/2/exe > /dev/null 2>&1 && grep -q kthreadd /proc/2/comm; then
	run "$s" 2; status "kernel thread: status" 1; has "kernel thread" "thread of the kernel"
else skip "kernel thread" "none visible here"; fi

n=0; wrong=0
while [ $n -lt 100 ]; do
	sleep 0.00$((n % 5)) & q=$!
	timeout 20 "$s" $q > out 2> err; rc=$?
	# A shell starts background jobs with INT ignored.
	case $rc in 0) grep -q "INT" out ;; 1) grep -q "already ended\|state D\|(INT) is ignored" out ;; 2) grep -q "no such process" err ;; *) false ;; esac ||
		{ wrong=$((wrong + 1)); echo "status $rc"; cat out err; }
	wait $q; n=$((n + 1))
done
if [ $wrong = 0 ]; then ok "processes that end meanwhile (100 times)"; else fail "ending processes: $wrong wrong"; fi

if can_nobody; then cp "$s" ./s; look mixed; as_nobody ./s $p; status "ordinary user, process of root" 1; has "ordinary user" "kill (TERM) is blocked"; end
else skip "ordinary user" "needs root and setpriv"; fi

if hidepid "$s" 1; then status "hidden by hidepid" 2; has "hidden by hidepid: reason" "/proc hides it" err
else skip "hidden by hidepid" "needs root, unshare and setpriv"; fi

exit $bad

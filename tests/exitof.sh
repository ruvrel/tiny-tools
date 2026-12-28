#!/bin/sh
# $ in single quotes is for the inner shell.
# shellcheck disable=SC2016
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
x=$BIN/exitof
cd "$tmp" || exit 1

usage exitof
run "$x"; status "no argument" 125
run "$x" abc; status "not a number" 125
run "$x" 0; status "PID 0" 125
run "$x" 1 2; status "two arguments" 125
run "$x" 4194304; status "PID that does not exist" 125; has "says so" "no such process" err

# These come from 6.15, which was read in the source, not from the tool.
kernel=$(uname -r)
major=${kernel%%.*}; minor=${kernel#*.}; minor=${minor%%[!0-9]*}
if [ "$major" -lt 6 ] || { [ "$major" -eq 6 ] && [ "$minor" -lt 15 ]; }; then
	sleep 20 & p=$!; pids="$pids $p"
	run "$x" $p; status "old kernel: says so at once" 125
	has "old kernel: reason" "needs Linux 6.15" err
	skip "how processes end" "kernel $kernel is older than 6.15"
	exit
fi

# The processes read a line from here before they end.
mkfifo go; exec 8<> go
# go [NAME] - exitof runs as $e, called NAME. Let the process end when exitof waits.
go() {
	pids="$pids $e"
	await is $e "${1:-exitof}" SZ; echo >&8
	wait $e; rc=$?
}
look() { "$x" "$1" > out 2> err < /dev/null & e=$!; go; }

# end NAME WANTED TEXT COMMAND - the process is a child of the subshell, so not
# of exitof.
end() {
	sh -c "read -r line <&8; $4" 2>/dev/null & p=$!; pids="$pids $p"
	await is $p sh S
	look $p; status "$1: status" "$2"; has "$1: text" "$p sh: $3"
	wait $p 2>/dev/null
}
end "exit 0" 0 "exit 0" "exit 0"
end "exit 3" 3 "exit 3" "exit 3"
end "exit 255" 255 "exit 255" "exit 255"
end "KILL" 137 "signal 9 (KILL)" 'kill -9 $$'
end "TERM" 143 "signal 15 (TERM)" 'kill -15 $$'
end "real-time signal" 168 "signal 40 (RTMIN+6)" 'kill -40 $$'

# The parent collects it late: exitof has to wait, and to say why. A shell would
# collect it at once.
cat > late.c <<'X'
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
int main(void)
{
	pid_t p = fork();
	siginfo_t i;
	char c;
	if (p == 0) _exit(read(8, &c, 1) == 1 ? 7 : 8);
	printf("%d\n", (int)p); fflush(stdout);
	waitid(P_PID, p, &i, WEXITED | WNOWAIT);	/* only looks, does not collect */
	sleep(2);
	return waitpid(p, 0, 0) != p;
}
X
${CC:-cc} -o late late.c || exit 1
./late > latepid & pids="$pids $!"
await [ -s latepid ]; look "$(cat latepid)"; status "collected late: status" 7
has "collected late: says why it waits" "waiting until its parent" err

# Its parent never collects it: it must wait and not invent an answer.
sh -c 'sh -c "echo \$\$ > never; exit 7" & exec sleep 100' & pids="$pids $!"
await [ -s never ]; timeout 3 "$x" "$(cat never)" > out 2> err; rc=$?
status "never collected: waits" 124
if [ -s out ]; then fail "never collected: no answer"; cat out; else ok "never collected: no answer"; fi

# A process that starts another program keeps its PID.
sh -c 'read -r line <&8; exec sh -c "sleep 0.1; exit 9"' & p=$!; pids="$pids $p"
look $p; status "exec in between" 9; wait $p

printf '#include <sys/prctl.h>\n#include <unistd.h>\n#include <pthread.h>\n#include <stdlib.h>\nstatic void *t(void *x) { char c; exit(read(8, &c, 1) == 1 ? 5 : 6); return x; }\nint main(void) { pthread_t p; prctl(PR_SET_NAME, "x\\033[1m\\ny"); pthread_create(&p, 0, t, 0); pthread_exit(0); }\n' > leader.c
${CC:-cc} -pthread -o leader leader.c || exit 1
# leader - start it and wait until only its other thread is left.
leader() { ./leader & p=$!; pids="$pids $p"; await grep -q ') Z ' /proc/$p/stat; }
leader; look $p; status "main thread ends first: status" 5
has "name is escaped" 'x\x1b[1m\x0ay: exit 5'; wait $p
leader
for t in "/proc/$p/task"/*; do t=${t##*/}; [ "$t" = $p ] || { run "$x" "$t"; status "a thread" 125; has "a thread: reason" "is a thread" err; }; done
echo >&8; wait $p

sh -c 'read -r line <&8; exit 4' & p=$!; pids="$pids $p"
(trap '' CHLD; exec "$x" $p) > out 2> err & e=$!; go; status "started with SIGCHLD ignored" 4; wait $p

# Many at the same time.
n=0; ps_=
while [ $n -lt 30 ]; do sh -c "sleep 0.$((n % 7)); exit $n" & p=$!; "$x" $p > many.$n 2>&1 & ps_="$ps_ $!"; n=$((n + 1)); done
n=0; wrong=0
for p in $ps_; do
	wait "$p"; rc=$?
	# A process may have ended before exitof looked. Then it has to say so.
	[ $rc -eq $n ] || { [ $rc -eq 125 ] && grep -q "no such process" many.$n; } || { wrong=$((wrong + 1)); echo "$n: $rc"; cat many.$n; }
	n=$((n + 1))
done
if [ $wrong = 0 ]; then ok "30 at the same time"; else fail "30 at the same time: $wrong wrong"; fi

if can_nobody; then
	chmod 755 .; cp "$x" ./x; sh -c 'read -r line <&8; exit 6' & p=$!; pids="$pids $p"
	setpriv --reuid=65534 --regid=65534 --clear-groups ./x $p > out 2> err & e=$!; go x; status "ordinary user, process of root" 6; wait $p
else skip "ordinary user" "needs root and setpriv"; fi

exit $bad

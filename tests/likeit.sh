#!/bin/sh
# $ in single quotes is for the inner shell. dash, bash and busybox have ulimit -n.
# shellcheck disable=SC2016,SC3045
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
l=$BIN/likeit
cd "$tmp" || exit 1
chmod 755 "$tmp"
sh=$(command -v sh)
sleep=$(command -v sleep)

same() { if [ "$(cat out)" = "$2" ]; then ok "$1"; else fail "$1 (got: $(cat out), wanted: $2)"; cat err; fi; }

usage likeit
run "$l"; status "no argument" 125
run "$l" $$; status "no command" 125
run "$l" abc true; status "not a number" 125
run "$l" -1 true; status "negative PID" 125
run "$l" 4194304 true; status "PID that does not exist" 125; has "says so" "no such process" err

# A process with its own environment, directory, umask and limits. The value
# has a space, a newline and an escape code.
odd=$(printf 'two words\nline \033[31m')
mkdir "a dir" bin
printf '#!%s\necho tool from its PATH\n' "$sh" > bin/onlythere; chmod 755 bin/onlythere
( cd "a dir" && umask 0137 && ulimit -n 123 && ulimit -c 0 &&
  exec env -i "PATH=$tmp/bin" "ODD=$odd" "SECRET=FAKE-123" "$sleep" 100 ) &
p=$!; pids="$pids $p"
await is $p sleep S

run "$l" $p "$sh" -c 'echo "$SECRET"'; same "environment" FAKE-123
run "$l" $p "$sh" -c 'printf %s "$ODD"'; same "value with newline and escape code" "$odd"
MINE=1; export MINE
run "$l" $p "$sh" -c 'echo "${MINE-gone}"'; same "nothing of my own environment" gone
run "$l" $p "$sh" -c pwd; same "directory" "$tmp/a dir"
run "$l" $p "$sh" -c umask; same "umask" 0137
run "$l" $p "$sh" -c 'ulimit -n'; same "limit" 123
run "$l" $p "$sh" -c 'cat <&3 2>/dev/null || echo closed' 3<&-; same "no descriptor of its own is left open" closed
"$l" $p /bin/cat /proc/self/limits > mine 2>/dev/null
cat /proc/$p/limits > its
if cmp -s mine its; then ok "all limits are the same"; else fail "limits differ"; diff mine its; fi
"$l" $p /bin/cat /proc/self/environ > mine
cat /proc/$p/environ > its	# cmp trusts the size, which is 0 in /proc
if cmp -s mine its; then ok "environment is the same byte for byte"; else fail "environment differs"; fi
run "$l" $p onlythere; same "command from the PATH of the process" "tool from its PATH"
run "$l" $p ls; status "command that is not in its PATH" 127
has "not found: reason" "likeit: ls: No such file" err
run "$l" $p "$tmp/a dir"; status "not executable" 126
run "$l" $p "$sh" -c 'exit 42'; status "status of the command" 42
run "$l" $p "$sh" -c 'kill -9 $$'; status "command killed by a signal" 137
run "$l" $p "$sh" -c 'printf "<%s>" "$@"' x 'a b' '' '*' --help; same "arguments are not changed" "<a b><><*><--help>"
printf typed > in; if [ "$("$l" $p /bin/cat < in)" = typed ]; then ok "standard input"; else fail "standard input"; fi

# No environment at all, and one that is larger than one read of /proc.
( exec env -i "$sleep" 100 ) & e=$!; pids="$pids $e"
big=$(printf '%090000d' 7)
( exec env -i BIG="$big" "$sleep" 100 ) & b=$!; pids="$pids $b"
await is $e sleep S; await is $b sleep S
"$l" $e /bin/cat /proc/self/environ > mine; status_=$?
if [ $status_ -eq 0 ] && [ ! -s mine ]; then ok "empty environment"; else fail "empty environment"; fi
run "$l" $b "$sh" -c 'echo ${#BIG}'; same "environment of 90000 bytes" 90000

# The directory was deleted: the process is still in it, so COMMAND is too.
mkdir gone; ( cd gone && exec "$sleep" 100 ) & g=$!; pids="$pids $g"
await is $g sleep S; rmdir gone
run "$l" $g /bin/sh -c 'readlink /proc/self/cwd'; has "deleted directory" "gone (deleted)"

run "$sh" -c '"$0" 2 true' "$l"
if [ -d /proc/2 ] && [ ! -e /proc/2/exe ]; then status "kernel thread" 125; else skip "kernel thread" "none visible here"; fi

# The process ends while likeit reads it: a clean result or a clean error.
n=0; wrong=0
while [ $n -lt 100 ]; do
	"$sleep" 0.00$((n % 5)) & q=$!
	timeout 20 "$l" $q "$sh" -c 'exit 0' > out 2> err; rc=$?
	[ $rc -eq 0 ] || { [ $rc -eq 125 ] && [ -s err ]; } || { wrong=$((wrong + 1)); echo "status $rc"; cat err; }
	if grep -q "sees other files" err; then wrong=$((wrong + 1)); echo "false note"; fi
	wait $q
	n=$((n + 1))
done
if [ $wrong -eq 0 ]; then ok "process that ends meanwhile (100 times)"; else fail "ending process: $wrong wrong"; fi

nasty=$(printf 'no\033[31m\nthing')
run "$l" $p "$nasty"; has "command name is escaped" 'no\x1b[31m\x0athing' err

if can_nobody; then
	cp "$l" ./l
	as_nobody ./l $p true; status "process of another user" 125
	has "process of another user: reason" "cannot read its environment" err
	setpriv --reuid=65534 --regid=65534 --clear-groups "$sleep" 100 & o=$!; pids="$pids $o"
	await is $o sleep S
	as_nobody ./l $o "$sh" -c 'id -u'; status "ordinary user, own process" 0; same "keeps the user" 65534
	( ulimit -n 100; exec setpriv --reuid=65534 --regid=65534 --clear-groups ./l $o true ) > out 2> err
	rc=$?; status "limit above what is allowed" 125; has "limit: reason" "root can" err
else skip "ordinary user" "needs root and setpriv"; fi

if [ "$(id -u)" = 0 ] && unshare -m true 2>/dev/null; then
	unshare -m "$sleep" 100 & u=$!; pids="$pids $u"; await is $u sleep S
	run "$l" $u true; status "other mount namespace" 0; has "other mount namespace: note" "sees other files" err
	run "$l" $p "$sh" -c :; hasnt "no note without a reason" "sees other files"
else skip "other mount namespace" "needs root and unshare"; fi

exit $bad

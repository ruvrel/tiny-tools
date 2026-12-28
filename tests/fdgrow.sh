#!/bin/sh
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
f=$BIN/fdgrow
cd "$tmp" || exit 1
tmp=$(pwd -P)
chmod 755 "$tmp"
${CC:-cc} -pthread -o grow "$here/grow.c" || exit 1
echo x > "a file"

# start MODE [FILE] - a process that waits for "go"; its PID is $p.
start() {
	rm -f go ready; mkfifo go
	./grow "$1" "${2:-$tmp/a file}" < go > ready & p=$!; pids="$pids $p"
	exec 7> go
	await [ -s ready ]
}
# look MODE [FILE] - let it go on between the two looks of fdgrow, which sleeps nowhere
# else. If the machine was too slow for that, the result means nothing: once more.
look() {
	tries=10
	while [ $tries -gt 0 ]; do
		start "$@"
		"$f" $p 1 > out 2> err < /dev/null & g=$!; pids="$pids $g"
		await is $g fdgrow SZ
		echo >&7
		await grep -q finished ready
		if is $g fdgrow S; then wait $g; rc=$?; return; fi
		wait $g; end
		tries=$((tries - 1))
	done
	fail "$1: fdgrow did not sleep between two looks"; cat out err; rc=-1
}
end() { exec 7>&-; kill -KILL "$p" 2>/dev/null; wait "$p" 2>/dev/null; }

usage fdgrow
run "$f"; status "no argument" 2
run "$f" $$; status "no seconds" 2
run "$f" $$ 0; status "0 seconds" 2
run "$f" $$ -1; status "negative seconds" 2
run "$f" $$ 1x; status "seconds with a tail" 2
run "$f" x 1; status "not a number" 2
run "$f" $$ 1 1; status "three arguments" 2
run "$f" 4194304 1; status "PID that does not exist" 2; has "says so" "no such process" err

look file; status "same file 5 times: status" 1
has "names path and count" "  grew by 5, from 0 to 5: $tmp/a file"
has "total" "$p grow: 3 open files, 1 s later 8"
hasnt "never says leak" leak; end
look kinds; status "other kinds: status" 1
has "socket" "grew by 4, from 0 to 4: socket"
has "eventfd" "grew by 3, from 0 to 3: eventfd"
has "pipe, two ends" "from 0 to 2: pipe" ; end
look many; status "30 different files: status" 1
if [ "$(grep -c 'grew by 1' out)" = 20 ]; then ok "20 lines at most"; else fail "20 lines at most"; cat out; fi
has "says how many are missing" "and 10 more files"; end
look shrink; status "fewer files: status" 0; has "fewer files: says so" "nothing grew"; end
look quiet; status "nothing happens: status" 0; has "nothing happens: says so" "3 open files, 1 s later 3; nothing grew"; end
look name; has "process name is escaped" 'x\x1b[1m\x0ay'; end
nasty=$(printf 'new\nline \033[31m'); echo x > "$nasty"
look file "$tmp/$nasty"; has "file name is escaped" 'new\x0aline \x1b[31m'; end
rm "$nasty"
look quit; status "ends meanwhile: status" 2; has "ends meanwhile: reason" "has ended" err
if [ -s out ]; then fail "ends meanwhile: no result"; else ok "ends meanwhile: no result"; fi; end
look leader; status "main thread ends: no false result" 2; end
start busy; echo >&7
n=0; wrong=0; while [ $n -lt 4 ]; do run "$f" $p 1; [ "$rc" -le 1 ] || wrong=1; n=$((n + 1)); done
if [ $wrong = 0 ]; then ok "files opened and closed all the time"; else fail "busy process"; cat err; fi; end

if can_nobody; then
	cp "$f" ./f; start quiet
	as_nobody ./f $p 1; status "process of another user" 2; has "reason" "Permission denied" err; end
	setpriv --reuid=65534 --regid=65534 --clear-groups sleep 60 & o=$!; pids="$pids $o"; await is $o sleep S
	as_nobody ./f $o 1; status "ordinary user, own process" 0
else skip "ordinary user" "needs root and setpriv"; fi

exit $bad

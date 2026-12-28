# lib.sh - helpers for the tests. Sourced, not run.
# Every test works only in $tmp and stops only what it started with "bg".
# shellcheck shell=sh
tmp=$(mktemp -d) || exit 1
pids=
bad=0
cleanup=:	# a test may name a function of its own

finish() {
	# A test that breaks off in the middle must not look like one that passed.
	[ $? -eq 0 ] || { [ $bad = 1 ] || echo "FAIL the test stopped before its end"; bad=1; }
	$cleanup
	for p in $pids; do kill -KILL "$p" 2>/dev/null; done
	rm -rf "$tmp"
	exit $bad
}
trap finish EXIT
trap 'bad=1; exit 1' INT TERM

ok() { echo "ok $1"; }
fail() { echo "FAIL $1"; bad=1; }
skip() { echo "SKIP $1: $2"; }

# run COMMAND... - keep the status in $rc and the text in $tmp/out, $tmp/err.
run() {
	timeout 60 "$@" > "$tmp/out" 2> "$tmp/err" < /dev/null
	rc=$?
}

# status NAME WANT - compare $rc.
status() {
	if [ "$rc" -eq "$2" ]; then ok "$1"; return; fi
	fail "$1 (status $rc, wanted $2)"
	sed 's/^/  | /' "$tmp/out" "$tmp/err"
}

# has NAME TEXT [out|err] - the fixed TEXT must be in the output.
has() {
	if grep -qF -e "$2" "$tmp/${3:-out}"; then ok "$1"; return; fi
	fail "$1 (missing: $2)"
	sed 's/^/  | /' "$tmp/out" "$tmp/err"
}

# hasnt NAME TEXT - the fixed TEXT must not be in either output.
hasnt() {
	if ! grep -qF -e "$2" "$tmp/out" "$tmp/err"; then ok "$1"; return; fi
	fail "$1 (should not be there: $2)"
	sed 's/^/  | /' "$tmp/out" "$tmp/err"
}

# bg COMMAND... - start in the background, PID in $pid, stopped at the end.
bg() {
	"$@" &
	pid=$!
	pids="$pids $pid"
}

# await COMMAND... - try again until it succeeds, for 10 s or more. A fixed sleep is too
# short one day: a busy machine can stop a single process for half a second.
await() {
	left=500
	until "$@"; do
		left=$((left - 1))
		[ $left -gt 0 ] || return 1
		sleep 0.02
	done
}
# is PID NAME STATES - does PID run the program NAME by now, and is its state one of
# STATES? "S" means that it waits for something.
is() {
	case $(cat "/proc/$1/stat" 2>/dev/null) in "$1 ($2) "[$3]" "*) return 0 ;; esac
	return 1
}

# as_nobody COMMAND... - run as an ordinary user. Needs root and setpriv.
as_nobody() {
	run setpriv --reuid=65534 --regid=65534 --clear-groups -- "$@"
}
can_nobody() {
	[ "$(id -u)" = 0 ] && setpriv --reuid=65534 --regid=65534 --clear-groups true 2>/dev/null
}

# hidepid TOOL [ARGUMENT]... - run it as an ordinary user, with a /proc that shows
# only one's own processes. Process 1 belongs to root there.
hidepid() {
	can_nobody && unshare -pfm true 2>/dev/null || return 1
	cp "$1" "$tmp/hid"; shift
	chmod 755 "$tmp"
	# shellcheck disable=SC2016
	run unshare -pfm sh -c 'mount -t proc -o hidepid=2 proc /proc || exit 99
		setpriv --reuid=65534 --regid=65534 --clear-groups "$@"; exit $?' x "$tmp/hid" "$@"
	[ "$rc" != 99 ]
}

# usage TOOL - the checks that are the same for every tool.
usage() {
	run "$BIN/$1" --version
	status "$1 --version" 0
	has "$1 --version text" "$1 0."
	run "$BIN/$1" --help
	status "$1 --help" 0
	help_lines=$(wc -l < "$tmp/out")
	if [ "$help_lines" -ge 3 ] && [ "$help_lines" -le 8 ]; then ok "$1 --help length"
	else fail "$1 --help has $help_lines lines"; fi
	has "$1 --help example" "Example: $1"
}

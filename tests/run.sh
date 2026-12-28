#!/bin/sh
# run.sh BINDIR TOOL... - run tests/TOOL.sh for each tool and sum up.
# A test script exits 0 when all passed, 1 when something failed. It writes one
# line per check: "ok", "FAIL" or "SKIP". Skipped checks are counted and shown.
bin=$(cd "$1" 2>/dev/null && pwd) || { echo "run.sh: nothing built yet"; exit 0; }
shift
here=$(cd "$(dirname "$0")" && pwd)
log=$(mktemp) || exit 1
trap 'rm -f "$log"' EXIT
failed=0
for t; do
	echo "== $t"
	if [ ! -f "$here/$t.sh" ]; then
		echo "FAIL $t has no test" | tee -a "$log"
		failed=1
		continue
	fi
	out=$(mktemp) || exit 1
	BIN=$bin timeout 300 sh "$here/$t.sh" > "$out" 2>&1
	rc=$?
	cat "$out"
	cat "$out" >> "$log"
	rm -f "$out"
	[ $rc -eq 0 ] || { echo "FAIL $t ended with status $rc"; failed=1; }
done
echo "== passed $(grep -c '^ok ' "$log"), failed $(grep -c '^FAIL ' "$log"), skipped $(grep -c '^SKIP ' "$log")"
exit $failed

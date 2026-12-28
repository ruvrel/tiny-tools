#!/bin/sh
# size.sh LIMIT FILE... - fail if a stripped program is larger than LIMIT bytes.
limit=$1
shift
bad=0
for f; do
	n=$(wc -c < "$f") || exit 1
	echo "$((n)) bytes  $f"
	[ "$n" -le "$limit" ] || { echo "TOO LARGE: $f, the limit is $limit"; bad=1; }
done
exit $bad

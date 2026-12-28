#!/bin/sh
# $ in single quotes is for the inner shell.
# shellcheck disable=SC2016
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
s=$BIN/secretfd
cd "$tmp" || exit 1
chmod 755 .
# In two parts, so that a search does not find this script itself.
a=FAKE; b=123456; secret=$a-$b

usage secretfd
run "$s"; status "no command" 125
run "$s" --what; status "unknown option" 125
run "$s" true; status "empty secret" 125; has "empty secret: reason" "is empty" err

# give COMMAND... - run with the secret, output in out and err.
give() { printf %s "$secret" | timeout 60 "$s" "$@" > out 2> err; rc=$?; }
same() { if [ "$(cat out)" = "$2" ]; then ok "$1"; else fail "$1"; cat out err; fi; }

give sh -c 'cat "$SECRET_FILE"'; status "read once" 0; same "the secret arrives" "$secret"
give sh -c 'cat "$SECRET_FILE" "$SECRET_FILE"'; same "read twice" "$secret$secret"
give sh -c 'sh -c "cat \"\$SECRET_FILE\""'; same "a child can read it" "$secret"
give sh -c 'eval "cat <&${SECRET_FILE##*/}"'; same "through the descriptor itself" "$secret"
give sh -c 'cat; echo end'; same "standard input is empty for the command" end
give sh -c 'env; tr "\0" " " < /proc/$$/cmdline'
hasnt "not in the environment or argv" "$secret"
give sh -c 'echo x > "$SECRET_FILE"'; if [ $rc -ne 0 ]; then ok "cannot be overwritten"; else fail "overwritten"; fi
give sh -c 'echo x >> "$SECRET_FILE" || cat "$SECRET_FILE"'; same "cannot be made longer" "$secret"
give sh -c 'chmod 700 "$SECRET_FILE" 2>/dev/null; readlink "$SECRET_FILE"'; same "is only in memory" "/memfd:secret (deleted)"
give sh -c 'ls -lL "$SECRET_FILE"'; has "only for the owner" "-r--------"

printf 'line\n\n' | "$s" sh -c 'od -An -c "$SECRET_FILE"' > out; has "bytes are not changed" '\n  \n'
printf 'a\0b\377' | "$s" sh -c 'wc -c < "$SECRET_FILE"' > out; same "binary secret" 4
head -c 65536 /dev/zero | "$s" sh -c 'wc -c < "$SECRET_FILE"' > out 2> err; same "65536 bytes" 65536
head -c 65537 /dev/zero | "$s" true > out 2> err; rc=$?; status "65537 bytes" 125; has "too large: reason" "larger than 65536" err
(printf %s "$a-"; sleep 0.3; printf %s "$b") | "$s" sh -c 'cat "$SECRET_FILE"' > out; same "secret in two pieces" "$secret"
printf %s "$secret" > infile; "$s" sh -c 'cat; cat <&0' < infile > out; same "input file is not passed on" ""

give sh -c 'exit 42'; status "status of the command" 42
give sh -c 'kill -9 $$'; status "command killed by a signal" 137
give sh -c 'printf "<%s>" "$@"' x 'a b' '' '*'; same "arguments are not changed" "<a b><><*>"
give ./none; status "not found" 127
give /; status "not executable" 126
nasty=$(printf 'no\033[31m\nthing'); give "$nasty"; has "command name is escaped" 'no\x1b[31m\x0athing' err
hasnt "error does not show the secret" "$secret"

printf %s "$secret" | "$s" sh -c 'echo "$SECRET_FILE" >&3' 3>&1 >&- 2>&- | cat > out
case $(cat out) in /proc/self/fd/[3-9]*) ok "closed output is not used for the secret" ;; *) fail "descriptor: $(cat out)" ;; esac
"$s" true < / > out 2> err; rc=$?; status "input that cannot be read" 125

if script -qec true /dev/null > /dev/null 2>&1; then
	script -qec "'$s' true" /dev/null > out 2>&1; has "terminal is refused" "is a terminal"
else skip "terminal is refused" "needs script"; fi

if can_nobody; then
	cp "$s" ./s
	printf %s "$secret" | setpriv --reuid=65534 --regid=65534 --clear-groups ./s sh -c 'cat "$SECRET_FILE"; echo x > "$SECRET_FILE"' > out 2> err
	same "ordinary user" "$secret"
	has "ordinary user cannot overwrite" "denied" err
	give setpriv --reuid=65534 --regid=65534 --clear-groups sh -c 'cat "$SECRET_FILE"'
	if grep -q "$secret" out; then fail "another user could open it"; else ok "another user cannot open it"; fi
else skip "ordinary user" "needs root and setpriv"; fi

exit $bad

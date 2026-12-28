#!/bin/sh
# Every fault is made for real, and execve() must refuse it too: "refused" runs
# the file with tests/tryexec.c, so wontrun is compared with the kernel.
here=$(cd "$(dirname "$0")" && pwd)
. "$here/lib.sh"
wontrun=$BIN/wontrun
cd "$tmp" || exit 1
chmod 755 "$tmp"
cc=${CC:-cc}
$cc -o tryexec "$here/tryexec.c" || exit 1
echo 'int main(void) { return 0; }' > ok.c
$cc -o elf ok.c || exit 1

# shellcheck disable=SC2059
script() { printf "$2" > "$1"; chmod -- 755 "$1"; }

# broken NAME FILE TEXT - the kernel refuses FILE, wontrun says TEXT and exits 1.
broken() {
	run ./tryexec "$2"
	if [ $rc -ne 98 ]; then fail "$1: the fault is not real (status $rc)"; fi
	run "$wontrun" "$2"
	status "$1: status" 1
	has "$1: reason" "$3"
	has "$1: fix" "fix: "
}
# starts NAME FILE - the kernel runs FILE, wontrun finds nothing.
starts() {
	run ./tryexec "$2"
	if [ $rc -ne 0 ]; then fail "$1: it does not run (status $rc)"; fi
	run "$wontrun" "$2"
	status "$1: status" 0
	has "$1: text" "nothing wrong found"
}

usage wontrun
run "$wontrun"; status "no argument" 2
run "$wontrun" a b; status "two arguments" 2
run "$wontrun" --bad; status "unknown option" 2
run "$wontrun" ""; status "empty name" 2

script good.sh '#!/bin/sh\nexit 0\n'
starts "script" ./good.sh
starts "program" ./elf
run "$wontrun" good.sh; has "name without a slash" "call it ./good.sh"
script -- '#!/bin/sh\nexit 0\n'
run "$wontrun" -- --; status "name that looks like an option" 0
script arg.sh '#! /bin/sh -e \t\nexit 0\n'
starts "script with an argument" ./arg.sh
script env.sh '#!/usr/bin/env sh\nexit 0\n'
starts "env" ./env.sh
script nonl.sh '#!/bin/sh'
starts "no newline at the end" ./nonl.sh

broken "missing file" ./nothing "no such file"
broken "file used as a directory" ./good.sh/x "no such file"
mkdir dir; broken "directory" ./dir "is a directory"
mkfifo pipe; chmod 755 pipe; broken "pipe" ./pipe "not a regular file"
cp good.sh plain.sh; chmod 644 plain.sh
broken "no execute bit" ./plain.sh "no execute permission"
has "no execute bit: exact fix" "chmod +x ./plain.sh"
ln -s gone link; broken "dangling link" ./link "is a link to gone"
ln -s loop loop; broken "link loop" ./loop "leads back to itself"
script empty.sh ''; broken "empty file" ./empty.sh "is empty"
script text 'echo hello\n'; broken "no #! line" ./text "has no #! line"
script bom.sh '\357\273\277#!/bin/sh\n'; broken "BOM" ./bom.sh "invisible bytes"
script win.exe 'MZ\220\0'; broken "Windows program" ./win.exe "Windows program"

script gone.sh '#!/opt/none/python9\n'
broken "missing interpreter" ./gone.sh "its interpreter /opt/none/python9 is missing"
script crlf.sh '#!/bin/sh\r\nexit 0\r\n'
broken "CR at the end" ./crlf.sh "Windows line ends"
has "CR: exact fix" "sed -i 's/\\r\$//' ./crlf.sh"
cp crlf.sh fixed.sh; sed -i 's/\r$//' fixed.sh; starts "CR after the fix" ./fixed.sh
script bare.sh '#!  \nexit 0\n'; broken "#! alone" ./bare.sh "without an interpreter"
script via.sh '#!%s\n' ; printf '#!%s/plain.sh\n' "$tmp" > via.sh
broken "interpreter without x" ./via.sh "plain.sh has no execute permission"
long=$(printf '%0300d' 0)
printf '#!/%s\n' "$long" > long.sh; chmod 755 long.sh
broken "long #! line" ./long.sh "too long"
printf '#!/bin/sh -e%s\nexit 0\n' "$(printf '%0300d' 0 | tr 0 ' ')" > pad.sh; chmod 755 pad.sh
starts "long line, short interpreter" ./pad.sh

# How many interpreters in a row does the kernel follow? Ask it.
prev=/bin/sh
for i in 1 2 3 4 5 6; do
	printf '#!%s\n' "$prev" > "chain$i"; chmod 755 "chain$i"; prev=$tmp/chain$i
done
starts "five scripts in a row" ./chain5
broken "six scripts in a row" ./chain6 "too many"

# env itself starts, so the kernel does not refuse these: env does. It ends with 127,
# or with 126 if PATH has a directory that this user may not enter. So ask it first.
run env no-such-program-9; refused=$rc
case $refused in 126 | 127) ;; *) fail "env without the program ends with $refused" ;; esac
env_fault() {
	run ./tryexec "$2"
	[ $rc -eq $refused ] || fail "$1: the fault is not real (status $rc)"
	run "$wontrun" "$2"
	status "$1: status" 1
	has "$1: reason" "$3"
}
script envgone.sh '#!/usr/bin/env python9\n'
env_fault "env, missing program" ./envgone.sh 'needs "python9"'
if [ ! -L /usr/bin/env ]; then
	script envarg.sh '#!/usr/bin/env sh -e\nexit 0\n'
	env_fault "env, two words" ./envarg.sh 'whole name "sh -e"'
	script envs.sh '#!/usr/bin/env -S sh -e\nexit 0\n'
	starts "env -S" ./envs.sh
	script envs2.sh '#!/usr/bin/env -S python9 -u\n'
	env_fault "env -S, missing program" ./envs2.sh 'needs "python9"'
	script envopt.sh '#!/usr/bin/env -i\n'
	run "$wontrun" ./envopt.sh; has "env options are not guessed" "were not checked"
else
	skip "env with two words and env -S" "this env is BusyBox"
fi
mkdir path; printf '#!/usr/bin/env self\n' > path/self; chmod 755 path/self
run env PATH="$tmp/path:$PATH" "$wontrun" ./path/self
status "env calling itself" 1; has "env calling itself: reason" "again and again"

# ELF faults. Offsets from elf(5): e_type 16, e_machine 18.
# shellcheck disable=SC2059
patch_elf() { cp elf "$1"; printf "$3" | dd of="$1" bs=1 seek="$2" conv=notrunc 2>/dev/null; }
patch_elf riscv 18 '\363\0'
broken "wrong CPU" ./riscv "built for RISC-V"
patch_elf big 18 '\0\26'
broken "wrong byte order" ./big "built for another CPU"
patch_elf other 5 '\2'
starts "byte order flag alone, which the kernel ignores" ./other
$cc -c -o object.o ok.c; chmod 755 object.o
broken "object file" ./object.o "is an object file"
patch_elf core 16 '\4\0'
broken "core dump" ./core "not a program"
head -c 40 elf > cut1; chmod 755 cut1; broken "cut in the header" ./cut1 "is cut off"
head -c 100 elf > cut2; chmod 755 cut2; broken "cut in the segments" ./cut2 "is cut off"
# Cut later, the kernel starts it and it dies (SIGBUS or SIGSEGV).
head -c 2000 elf > cut3; chmod 755 cut3
run "$wontrun" ./cut3; status "cut in the code" 1; has "cut in the code: reason" "is cut off"
for l in /lib/ld-musl-none.so.1:Alpine /lib64/ld-linux-none.so.2:Debian /opt/ld.so:static; do
	if $cc -o noloader ok.c "-Wl,--dynamic-linker=${l%:*}" 2>/dev/null; then
		broken "missing loader ${l%:*}" ./noloader "needs the loader ${l%:*}"
		has "missing loader ${l%:*}: fix" "${l#*:}"
	fi
done
if $cc -o noloader ok.c "-Wl,--dynamic-linker=$tmp/good.sh" 2>/dev/null; then
	broken "loader that is a script" ./noloader "good.sh is damaged"
fi
if $cc -static -o static ok.c 2>/dev/null; then starts "static program" ./static
else skip "static program" "no static libc here"; fi
if $cc -shared -fPIC -o lib.so ok.c 2>/dev/null; then
	run "$wontrun" ./lib.so; status "shared library" 1
	has "shared library: reason" "shared library"
fi

# A 32-bit x86 program by hand: exit(0) in 84 + 12 bytes.
if [ "$(uname -m)" = x86_64 ]; then
	script x86 '\177ELF\1\1\1\0\0\0\0\0\0\0\0\0\2\0\3\0\1\0\0\0\124\200\004\010\064\0\0\0\0\0\0\0\0\0\0\0\064\0\040\0\1\0\0\0\0\0\0\0\1\0\0\0\0\0\0\0\0\200\004\010\0\200\004\010\140\0\0\0\140\0\0\0\5\0\0\0\0\020\0\0\061\300\100\061\333\315\200\220\220\220\220\220'
	run ./tryexec ./x86
	if [ $rc -eq 0 ]; then
		run "$wontrun" ./x86; status "32-bit program" 0; has "32-bit note" "it is 32-bit"
	else skip "32-bit program" "this kernel does not run it"; fi
else skip "32-bit program" "only made for x86_64"; fi

# Names must not be able to fake output.
nasty=$(printf 'a b\033[31m\nfix: rm\302\233x')
cp plain.sh "$nasty"
run "$wontrun" "./$nasty"
status "nasty name" 1
has "nasty name is escaped" 'a b\x1b[31m\x0afix: rm\xc2\x9bx'
has "nasty name is not pasted" "chmod +x FILE"
if LC_ALL=C grep -q "$(printf '\033')" out; then fail "raw escape code"; else ok "no raw escape code"; fi
arabic=$(printf '\330\263\331\204\330\247\331\205')
cp plain.sh "$arabic"; run "$wontrun" "$arabic"; has "UTF-8 name is readable" "$arabic"

if can_nobody; then
	cp "$wontrun" tryexec "$tmp/" 2>/dev/null
	cp good.sh mine.sh; chmod 700 mine.sh
	as_nobody ./tryexec ./mine.sh; [ $rc -eq 98 ] || fail "not mine: fault is not real"
	as_nobody ./wontrun ./mine.sh; status "execute bit of another user" 1
	has "execute bit of another user: reason" "but not for you"
	mkdir closed; cp good.sh closed/; chmod 700 closed
	as_nobody ./wontrun ./closed/good.sh; status "closed directory" 1
	has "closed directory: reason" "may not enter"
	cp elf secret; chmod 711 secret
	as_nobody ./wontrun ./secret; status "cannot look inside" 2
	has "cannot look inside: reason" "cannot look inside" err
	as_nobody ./wontrun ./good.sh; status "healthy, ordinary user" 0
else skip "ordinary user" "needs root and setpriv"; fi

if [ "$(id -u)" = 0 ] && unshare -m true 2>/dev/null; then
	mkdir mnt
	cat > noexec.sh <<-END
	mount -t tmpfs -o noexec none mnt && cp good.sh elf mnt/ || exit 77
	printf '#!%s/mnt/elf\n' "$tmp" > overthere.sh; chmod 755 overthere.sh
	for f in mnt/good.sh mnt/elf ./overthere.sh; do
		./tryexec \$f; echo "kernel \$?"; "$wontrun" \$f; echo "wontrun \$?"
	done
	END
	run unshare -m sh noexec.sh
	if [ $rc -eq 77 ]; then skip "noexec mount" "cannot mount here"; else
		if [ "$(grep -c 'kernel 98' out)" = 3 ] && [ "$(grep -c 'wontrun 1' out)" = 3 ] &&
			[ "$(grep -c 'mounted with noexec' out)" = 3 ]
		then ok "noexec mount, three ways"; else fail "noexec mount"; cat out; fi
	fi
else skip "noexec mount" "needs root and unshare"; fi

# A format that the system was told how to run (binfmt_misc).
m=/proc/sys/fs/binfmt_misc
if [ "$(id -u)" = 0 ] && unshare -m true 2>/dev/null; then
	cat > misc.sh <<-END
	[ -e $m/register ] || mount -t binfmt_misc none $m 2>/dev/null
	[ -w $m/register ] && [ ! -e $m/tinytest ] || exit 77
	printf 'TINYTEST data' > misc.dat; chmod 755 misc.dat
	echo ":tinytest:M::TINYTEST::$tmp/good.sh:" > $m/register || exit 77
	./tryexec ./misc.dat; echo "kernel \$?"; "$wontrun" ./misc.dat; echo "wontrun \$?"
	mv good.sh away.sh
	./tryexec ./misc.dat; echo "kernel \$?"; "$wontrun" ./misc.dat; echo "wontrun \$?"
	mv away.sh good.sh
	echo -1 > $m/tinytest
	END
	run unshare -m sh misc.sh
	if [ $rc -eq 77 ]; then skip "binfmt_misc" "not available here"; else
		if [ "$(grep -E '^(kernel|wontrun) ' out | tr '\n' ' ')" = "kernel 0 wontrun 0 kernel 98 wontrun 1 " ]
		then ok "binfmt_misc"; else fail "binfmt_misc"; cat out; fi
	fi
else skip "binfmt_misc" "needs root and unshare"; fi

exit $bad

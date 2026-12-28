#!/bin/sh
# check.sh - build, measure and test in the current system.
set -e
uname -srm
make clean
make
make size
make test
# Alpine's gcc has no sanitizer libraries, so ask the compiler first.
mkdir -p build
echo 'int main(void){return 0;}' > build/probe.c
if ${CC:-cc} -fsanitize=address,undefined build/probe.c -o build/probe 2>/dev/null && build/probe; then
	make asan
else
	echo "SKIP sanitizer run: this compiler has no sanitizers"
fi

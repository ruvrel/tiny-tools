#!/bin/sh
# vm.sh BUILD [TOOL...] - run tests in QEMU with a newer kernel than this one.
# x86_64 only. Boots a kernel package of Ubuntu with a root file system in
# memory, made from files of this system. Changes nothing outside a temporary
# directory. Needs qemu-system-x86_64, cpio, dpkg-deb and curl.
set -e
version=7.4.0-070400
sum=a1a2830f406fec766c0bd1dc5c90926b35a8b2cd4b3b695df97513d6b8313c0e
url=https://kernel.ubuntu.com/mainline/v7.4/amd64/linux-image-unsigned-$version-generic_$version.202612202132_amd64.deb

here=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd); shift
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"

deb=${KERNEL_DEB:-kernel.deb}	# a copy that is already here saves the download
[ -f "$deb" ] || curl -sSf --retry 3 --max-time 300 -o "$deb" "$url"
echo "$sum  $deb" | sha256sum -c --quiet
dpkg-deb -x "$deb" kernel

# The root: a shell, small tools, a C compiler for the test programs.
mkdir -p root/proc root/sys root/dev root/tmp root/etc root/usr/bin root/usr/lib root/usr/lib64 root/tiny root/mnt root/run
for d in bin sbin lib lib64; do ln -s "usr/$d" "root/$d"; done
ln -s bin root/usr/sbin
echo root:x:0:0::/:/bin/sh > root/etc/passwd
# The programs of the compiler and its libraries can be in different directories.
gcc=$(dirname "$(cc -print-prog-name=cc1)")
gcclib=$(dirname "$(cc -print-libgcc-file-name)")
(
	PATH=/usr/sbin:/usr/bin:/sbin:/bin	# no wrappers from somebody's home directory
	for c in sh bash cat ls cp dd mv rm ln mkdir rmdir mkfifo mknod chmod touch head tail wc tr sort \
		grep sed awk od env id stat sleep timeout seq mktemp dirname basename readlink realpath uname \
		true false kill ps pgrep lsns df du flock dash diff cmp find mount umount unshare nsenter setpriv setsid script \
		losetup mkfs.ext4 mkfs.btrfs sfdisk blkid truncate poweroff cc gcc as ld; do
		which "$c" || true	# "command -v" finds no path for a builtin
	done
	find "$build" -maxdepth 1 -type f	# for the libraries that they need
	ls /lib/ld-musl-*.so.1 2>/dev/null || true
	echo "$gcc/cc1"
	echo "$gcc/collect2"
	echo "$gcc/liblto_plugin.so"
) | sort -u > programs
while read -r p; do
	case $p in /*) ;; *) continue ;; esac
	echo "$p"; readlink -f "$p"
	ldd "$p" 2>/dev/null | grep '^	' | grep -o '/[^ ]*' || true
done < programs | sort -u | while read -r f; do
	to=$f
	case $f in /bin/* | /sbin/* | /lib/* | /lib64/*) to=/usr$f ;; esac
	case $to in /usr/sbin/*) to=/usr/bin/${to#/usr/sbin/} ;; esac
	mkdir -p "root$(dirname "$to")"
	cp -L "$f" "root$to"
done
libs=/usr/lib/x86_64-linux-gnu
mkdir -p "root$libs" "root$gcclib"
cp -a $libs/*crt*.o $libs/libc.so $libs/libc_nonshared.a $libs/libc.a $libs/libpthread.a "root$libs/"
cp -a "$gcclib"/crt*.o "$gcclib/libgcc.a" "$gcclib/include" "root$gcclib/"
cp -L "$(cc -print-file-name=libgcc_s.so.1)" "root$libs/"
cp -aL "$(cc -print-file-name=libgcc_s.so)" "root$gcclib/"
cp -a /usr/include root/usr/

cp -R "$here/tests" "$here/README.md" root/tiny/
mkdir root/tiny/build
for t in "$build"/*; do [ -f "$t" ] && cp "$t" root/tiny/build/; done
[ $# -gt 0 ] || { echo "vm.sh: name the tools to test" >&2; exit 2; }
cat > root/init <<X
#!/bin/sh
export PATH=/usr/bin HOME=/ TMPDIR=/tmp ASAN_OPTIONS=detect_leaks=0
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
mkdir -p /dev/pts /dev/shm; mount -t devpts pts /dev/pts; mount -t tmpfs tmp /tmp
mount -t cgroup2 cg /sys/fs/cgroup
ln -s /proc/self/fd /dev/fd
echo "kernel \$(uname -r)"
cd /tiny
sh tests/run.sh build $* < /dev/null
echo "vm status \$?"
echo o > /proc/sysrq-trigger
sleep 60
X
chmod 755 root/init
(cd root && find . | cpio -o -H newc --quiet) > root.cpio

accel=tcg; [ -w /dev/kvm ] && accel=kvm
echo "== QEMU with $accel, root of $(du -m root.cpio | cut -f 1) MiB"
timeout 540 qemu-system-x86_64 -accel $accel -cpu max -smp 2 -m 1536 -nographic -no-reboot \
	-nic none -kernel kernel/boot/vmlinuz-$version-generic -initrd root.cpio \
	-append "console=ttyS0 quiet panic=-1 init=/init" < /dev/null | tr -d '\r' | tee log
grep -q "^vm status 0" log

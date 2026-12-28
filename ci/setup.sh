#!/bin/sh
# setup.sh - install what a test container needs. Only for throwaway containers.
set -e
if command -v apt-get >/dev/null; then
	apt-get update -qq
	DEBIAN_FRONTEND=noninteractive apt-get install -y -qq gcc libc6-dev make util-linux procps \
		fdisk e2fsprogs btrfs-progs >/dev/null
elif command -v dnf >/dev/null; then
	dnf install -y -q gcc make util-linux procps-ng libasan libubsan diffutils \
		e2fsprogs btrfs-progs >/dev/null
elif command -v apk >/dev/null; then
	apk add -q gcc musl-dev linux-headers make util-linux coreutils procps \
		sfdisk losetup e2fsprogs btrfs-progs
fi

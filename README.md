> I used AI to help me build this. I tested everything myself.

<p align="center"><img src="docs/banner.png" width="100%" alt="tiny: ten small Linux tools, one question each. By Ruvrel. With the size of each program on x86_64, from 6,376 to 14,024 bytes."></p>

<p align="center">
<a href="../../actions/workflows/test.yml"><img src="../../actions/workflows/test.yml/badge.svg" alt="Tests"></a>
</p>

# tiny

Each tool answers one question that ps, fuser, du and strace do not answer directly.

- Small: every program is under 16 KB and needs only libc.
- Safe to run: they read and report, change nothing and use no network. likeit and
  secretfd start the command you give them.
- Honest: if a tool cannot know something, it says so. What was not tested is
  [listed](#not-tested).

![A stuck program: waitsfor shows that two scripts wait for each other and prints DEADLOCK](docs/demo.gif)

Output of a real run. The color was added.

| Tool | The question it answers |
|------|-------------------------|
| [wontrun](#wontrun) | The file is there, why will it not run? |
| [waitsfor](#waitsfor) | This program is stuck, who is it waiting for? |
| [likeit](#likeit) | Why does it work in my shell but not in the service? |
| [fdgrow](#fdgrow) | Too many open files: which ones? |
| [undermount](#undermount) | The disk is full, but du does not find the files: are they under a mount? |
| [exitof](#exitof) | How did a process end that is not my child? |
| [secretfd](#secretfd) | How do I give a program a secret without argv or the environment? |
| [sigwhy](#sigwhy) | Why do Ctrl-C and kill do nothing? |
| [stillon](#stillon) | umount worked, so who still has this disk? |
| [nsheld](#nsheld) | Which namespaces are alive without a process? |

The examples show "sudo" where most systems need it. Every example comes from a real
run.

## Install the ready-made programs

They need glibc 2.38 or newer (Ubuntu 24.04, Debian 13, Fedora 39). On Alpine and
older systems, build from source.

For an Intel or AMD CPU, where "uname -m" says x86_64:

    curl -fLO https://github.com/ruvrel/tiny-tools/releases/download/v0.1.0/tiny-0.1.0-x86_64.tar.gz
    curl -fLO https://github.com/ruvrel/tiny-tools/releases/download/v0.1.0/SHA256SUMS
    sha256sum --check --ignore-missing SHA256SUMS

The last command must say "tiny-0.1.0-x86_64.tar.gz: OK". If it does not, stop here
and delete the files. Then:

    tar -xzf tiny-0.1.0-x86_64.tar.gz
    cd tiny-0.1.0-x86_64
    sudo install -d /usr/local/bin /usr/local/share/man/man1
    sudo install -m 755 bin/* /usr/local/bin
    sudo install -m 644 share/man/man1/* /usr/local/share/man/man1

For an ARM CPU, where "uname -m" says aarch64, write arm64 instead of x86_64
everywhere.

## Build from source

This needs git, a C11 compiler, GNU make and a POSIX shell. There are no other
dependencies.

    git clone https://github.com/ruvrel/tiny-tools
    cd tiny-tools
    make
    make test
    sudo make install

"make test" also works without root, but then it skips what needs root and says so.
"sudo make install" writes to /usr/local, and "sudo make uninstall" removes it again.

## wontrun

**The file is there, why will it not run?**

Before:

    $ ./install.sh
    sh: 1: ./install.sh: not found

After:

    $ wontrun ./install.sh
    ./install.sh: has Windows line ends, so line 1 asks for a program whose name ends in CR
    fix: sed -i 's/\r$//' ./install.sh

It also finds a missing execute permission, a noexec mount, a missing
interpreter or loader, a program for another CPU, a file that was cut off and
more: see wontrun(1).

<details>
<summary>Limits and needs</summary>

**Limits:** it does not check shared libraries (ldd does), cannot see refusals by
SELinux, AppArmor or seccomp, and cannot see if the kernel runs 32-bit programs.

**Needs:** no special kernel, and permission to read the file.

</details>

## waitsfor

**This program is stuck, who is it waiting for?**

Two scripts take the same two locks in opposite order. Before:

    $ ps -o pid,stat,wchan:20,comm 29055
      PID STAT WCHAN                COMMAND
    29055 S    do_wait              sh

After:

    $ sudo waitsfor 29055
    29055 sh waits for the end of a child process:
      29062 flock waits for file lock, held by
        29056 sh waits for the end of a child process:
          29063 flock waits for file lock, held by
            29055 sh (see above)
            29062 flock (see above)
        29063 flock (see above)
    DEADLOCK: these wait only for each other: 29055 sh, 29062 flock, 29056 sh, 29063 flock

It follows pipes, FIFOs, children and file locks, in all threads. It prints
DEADLOCK only if nobody in the tree can go on without another one.

<details>
<summary>Limits and needs</summary>

**Limits:** futexes, poll, select, epoll and sockets are named but not followed.
So is splice(), which newer versions of cat use.

**Needs:** /proc/PID/syscall in the kernel, and root on most systems. Without root it
can at best read your own processes, and on Ubuntu not even those (Yama).

</details>

## likeit

**Why does it work in my shell but not in the service?**

The service with PID 14480 says that python3 does not exist. Before:

    $ python3 --version
    Python 3.13.18

After:

    $ likeit 14480 python3 --version
    likeit: python3: No such file or directory

The command gets the environment, directory, umask and resource limits of the
process, and nothing of your own shell.

<details>
<summary>Limits and needs</summary>

**Limits:** the environment often holds passwords and keys, and the command gets
them too. It keeps your user and does not enter a container. The environment is
the one the process was started with.

**Needs:** Linux 4.7, and root for processes of other users.

</details>

## fdgrow

**Too many open files: which ones?**

Before:

    $ ls /proc/15143/fd | wc -l
    23

After:

    $ fdgrow 15143 10
    15143 python3: 23 open files, 10 s later 63
      grew by 40, from 20 to 60: /etc/hosts

<details>
<summary>Limits and needs</summary>

**Limits:** growth can be normal. Sockets and pipes are only counted, not told
apart. What was opened and closed between the two looks is not seen.

**Needs:** no special kernel, and root for processes of other users.

</details>

## undermount

**The disk is full, but du does not find the files: are they under a mount?**

Before:

    $ df -h /mnt
    Filesystem      Size  Used Avail Use% Mounted on
    disk             64M   39M   26M  60% /mnt
    $ du -sh /mnt
    0	/mnt

After:

    $ sudo undermount /mnt/backup
    /mnt/backup: 38.1 MiB in 1 file and 0 directories hidden under the tmpfs mount

It copies the mount below privately, without what is mounted on it, and looks
there. Nothing is unmounted and the copy is attached nowhere.

<details>
<summary>Limits and needs</summary>

**Limits:** if mounts are stacked on one directory, only the lowest directory is
examined. It cannot look under an unbindable mount.

**Needs:** root and Linux 5.2.

</details>

## exitof

**How did a process end that is not my child?**

Before:

    $ wait 5659
    bash: line 1: wait: pid 5659 is not a child of this shell

After:

    $ exitof 5659
    5659 sh: signal 9 (KILL)

It waits until the process ends and returns the same status.

<details>
<summary>Limits and needs</summary>

**Limits:** the process must still run when exitof starts. The kernel tells how it
ended only after its parent has collected it.

**Needs:** Linux 6.15.

</details>

## secretfd

**How do I give a program a secret without argv or the environment?**

Before, every user can see the password:

    $ ps -o args= -p 5671
    sh -c : --password "$1"; sleep 3 mydb FAKE-123

After:

    $ secretfd sh -c 'ps -o args= -p $$; echo "$SECRET_FILE"; cat "$SECRET_FILE"' < db.secret
    sh -c ps -o args= -p $$; echo "$SECRET_FILE"; cat "$SECRET_FILE"
    /proc/self/fd/4
    FAKE-123

The secret is in a file that exists only in memory and cannot be changed.

<details>
<summary>Limits and needs</summary>

**Limits:** it helps only programs that read the secret from a file. Children of the
command inherit it, and root or your own user can still read it. At most 65536
bytes.

**Needs:** Linux 3.17.

</details>

## sigwhy

**Why do Ctrl-C and kill do nothing?**

Before:

    $ kill 8785
    $ ps -o pid,stat,wchan:20,comm 8785
      PID STAT WCHAN                COMMAND
     8785 S    hrtimer_nanosleep    python3

After:

    $ sigwhy 8785
    8785 python3: Ctrl-C (INT) would end it. kill (TERM) is ignored.
    It has no terminal, so Ctrl-C cannot reach it.
    ignored: PIPE TERM XFSZ

It also explains state D, stopped, traced, frozen and ended processes, and
process 1 of a container.

<details>
<summary>Limits and needs</summary>

**Limits:** what a handler does with a signal cannot be seen. A program that takes
signals with sigwait() or signalfd() is reported as blocking them.

**Needs:** no special kernel and no root.

</details>

## stillon

**umount worked, so who still has this disk?**

Before:

    $ sudo umount /mnt/data
    $ sudo mkfs.ext4 /dev/loop0
    mke2fs 1.47.0 (5-Feb-2023)
    /dev/loop0 is apparently in use by the system; will not make a filesystem here!

After:

    $ sudo stillon /dev/loop0
    /mnt/data in namespace mnt:[4026532310], seen by 8797 sleep
    stillon: could not read 1 process, so there may be more

It looks into the mount namespace of every container and service, and also finds
partitions of the disk and a btrfs over several disks.

<details>
<summary>Limits and needs</summary>

**Limits:** a mount namespace without any process is not seen. Swap and programs that
opened the device itself are not mounts.

**Needs:** no special kernel, and root to see all processes.

</details>

## nsheld

**Which namespaces are alive without a process?**

One network namespace is held by an open file and one by a mount. Before:

    $ sudo lsns -t net
            NS TYPE NPROCS PID USER    NETNSID NSFS           COMMAND
    4026531833 net      82   1 root unassigned                /bin/sh /init
    4026532181 net       0     root            /run/netns/old

After:

    $ sudo nsheld
    net:[4026532129] has no process
      held by 99 sleep, which has it open as descriptor 9
    net:[4026532181] has no process
      held by the mount /run/netns/old, seen by 1 init

<details>
<summary>Limits and needs</summary>

**Limits:** other holders, such as a socket, are not found; then it says so. A mount
is listed once for each mount namespace that has it, and services often have
their own. Tested on Linux 7.0 (x86_64 and arm64) and 7.4 (x86_64).

**Needs:** root outside of a container, and Linux 6.19.

</details>

## Not tested

- Fedora on arm64.
- 32-bit programs on arm64.
- arm64 kernels with 64 KB pages.
- nsheld on any kernel but Linux 7.0 (x86_64 and arm64) and 7.4 (x86_64).

## Links

Source and releases: https://github.com/ruvrel/tiny-tools

Made by Ruvrel: https://ruvrel.com

# Progress

All ten tools are done. When VERSION in the Makefile changes on main,
.github/workflows/release.yml makes a draft release, downloads it again and tries the
files. It never publishes.

## Decisions
- GNU make, because the Makefile finds the tools by itself in src/.
- CI runs each system with "docker run" and not with "container:", because the
  checkout action does not support Alpine containers on arm64.
- arm64 is tested on Ubuntu (glibc) and Alpine (musl), and the release files on Debian
  too, but not on Fedora.
- The CI containers are privileged: undermount and stillon need real mounts.
- Linked without RELRO on every CPU: it costs up to 4 KB (x86_64) or 64 KB
  (arm64) per file and the limit is 16 KB.
- The section headers are removed (2 KB per file). Only debuggers and objdump use
  them, never the kernel or the loader. An older strip that cannot do it leaves
  them in.
- src/tiny.h holds the few helpers that several tools share (printing a name
  safely). Every tool is still one .c file.

- norun became wontrun. PyPI and npm have programs called norun, one of them for
  Linux. wontrun is not on PyPI, npm or crates.io or in Ubuntu 24.04 packages.
- wontrun does not count the loader as an interpreter and ignores the ELF byte
  order flag, because the kernel does so too (tested).
- waitsfor also follows write() to a full pipe. Without it the most common
  deadlock (a parent waits for a child whose output nobody reads) is missed.
- waitsfor says DEADLOCK only if every process named is stuck and none of them
  ran during the look (context switch counters). A PID seen twice is not enough:
  another writer may still end the wait.
- The npm package waitsfor is a library without a command, so the name stays.
- likeit: nsenter --env --wd (util-linux) does a part of the job, but takes over
  neither umask nor limits, and keeps your own. runproclike (crates.io) prints a
  command line of the process, which we never do. So likeit stays.
- likeit reads the umask last. A process that has ended has none, so nothing can
  come from a dead process.
- fdgrow is C and not sh: file names with newlines would break a shell version.
  fdprof (PyPI) only watches a command that it starts itself.
- fdgrow counts files by full path and prints at most 20 lines.
- undermount examines only the lowest directory of stacked mounts and says so.
- The sanitizer run does not report memory still in use at exit: the kernel frees
  it, and freeing it by hand would only make the tools bigger.
- flock owners are found through /proc/PID/fdinfo and not /proc/locks, which
  hides them in a container when the process that locked has ended (found by CI).
- sigmask and psigo (GitHub, Go) decode the same masks as sigwhy, but do not say
  why a signal has no effect: state D or T, frozen, process 1, one thread of
  many, no terminal. So sigwhy stays.
- For stillon only advice to grep /proc/*/mounts was found, no tool.
- lsns -P (util-linux) shows namespaces held by a bind mount, but not those held
  by an open file or by another namespace, nor who holds them. So nsheld stays.
- nsheld is no longer EXPERIMENTAL: its tests pass on Linux 7.4 in QEMU, with
  glibc, musl and the sanitizers. ci/vm.sh does this, in CI too.

- The release workflow tries the files of the draft outside of a container too: there
  the runner has Linux 7.0, so nsheld really runs, on x86_64 and arm64.
- nsheld lists a mount once for each mount namespace that has it. On a system with many
  services that is many lines, but each one is a copy that holds the namespace. The
  tool stays as it is, README and man page say it.
- Tests wait until a process is in the state they need, never for a fixed time: a busy
  runner made two of them fail while the tool was right.
- tests/readme.sh is not a part of "make test": the "before" commands (ps, df, wait)
  look different on some systems. The release workflow runs it.

- ci/user.sh lets an ordinary user type the commands of README.md. CI does it with the
  source, the release workflow with the files of the draft.
- As an ordinary user waitsfor cannot read every process, so it must say "perhaps a
  deadlock" and exit 2. The test expects that, and does everything once more in a user
  namespace, where the tool can read all and must be certain.

- Hostile review, what was wrong and is fixed:
  - waitsfor could call a busy pair a deadlock on a loaded machine: a process that
    was just woken up has not switched yet. Now such a process counts as running.
  - waitsfor said DEADLOCK even if a process it could not read might hold the same
    pipe or lock. Now it says "perhaps" and exits 2.
  - With the mount option hidepid the tools said "no such process", and stillon
    "not mounted". Now they say that /proc hides processes.
  - stillon exits 2 instead of 0 in a container, or if the disk belongs to a btrfs
    in use whose mount was not found.
  - nsheld could report a namespace that ended, or got a process, while it looked.
  - sigwhy and exitof stay with one process if its number is used again.
- arm64 uses the "tiny" code model: waitsfor had grown beyond 16 KB. The linker's
  workaround for the Cortex-A53 stays on, in the form that adds no padding.
- Real-time signals are counted as glibc does (RTMIN is 34). musl has 35.

## Not tested
- nsheld on any kernel but 7.0 (x86_64, arm64) and 7.4 (x86_64).
- arm64 on Fedora, and 32-bit programs on arm64.
- arm64 kernels with 64 KB pages.
- Names were checked in Ubuntu 24.04 (all packages), PyPI, npm and crates.io and
  by web search. The Debian, Fedora, Arch and Alpine package lists could not be
  reached from the build machine.

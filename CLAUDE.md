# tiny: rules for working here

Ten very small Linux command-line tools by Ruvrel. Each answers one question.
docs/decisions.md says what was decided and why.

## Hard rules
1. No keys, passwords, .env files or personal data. Tests use fakes such as FAKE-123.
2. Tools only read and report: no change to the system, no network, no telemetry.
   Exceptions: likeit and secretfd start the command the user gives them.
3. Never guess. No permission or an old kernel: say so on stderr, exit 2.
4. Never print another process's command line or environment. Print only the PID
   and the name from /proc/PID/comm.
5. Never say "works" about something that was not run. Write "not tested".
6. Every command and wait has a time limit of at most 10 minutes.
7. Releases stay drafts until Ruvrel publishes them by hand.

## Engineering
- C11, one source file per tool, libc only.
- cc -Os -Wall -Wextra -Werror, no warnings. Stripped binary at most 16 KB.
- glibc and musl, x86_64 and arm64. SYS_* names; raw numbers only in an #ifndef
  fallback for a new syscall.
- Normal formatting, short comments that explain why. ASCII only.
- Exit codes: 0 nothing wrong, 1 problem found, 2 usage, permission or kernel.
  likeit, secretfd and exitof: the status of the command (128+signal), 125 for
  their own errors.
- --help (3 to 8 lines, one example) and --version in every tool.
- Processes disappear while /proc is read. Never crash, never answer falsely.
- Escape control characters in every printed name.
- Verify every kernel detail in the man pages or the kernel source.

## A new tool
Look for an existing tool with the same job or name first (web, GitHub, Debian,
Fedora, Arch, Alpine). Then test, tool, all tests, man page, README part and
docs/decisions.md.

## A new version
Change VERSION in the Makefile and the version in the install part of README.md in one
commit on main. The draft makes itself. When every job is green, give Ruvrel the link:
only Ruvrel presses "Publish release".

## Tests
- Make the real fault; the tool must name the exact cause and PID.
- Healthy case, ordinary user, process that ends midway, missing PID, wrong
  arguments, names with spaces, newlines and escape codes, ASan and UBSan.
- Stop only processes the test started, work only in its mktemp directory.
- Wait until a process is in the state that the test needs ("await" in
  tests/lib.sh), never for a fixed time.
- A test that searches a command line for a secret finds its own text: build the
  search text in two parts.
- A skipped test is shown as SKIP, never as passed.
- tests/readme.sh runs every example of README.md. Change both together.

/*
 * stuck MODE DIR - make processes that wait in a known way. Writes their PIDs
 * to DIR/pids, one per line, first the one to ask about, then stays alive.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef P_PIDFD
#define P_PIDFD 3
#endif
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

static char byte;
static FILE *out;
static char lock_a[4096], lock_b[4096];

static void forever(void) { for (;;) sleep(1000); }

/* fork() whose child dies with the parent, so that a test leaves nothing. */
static pid_t child(void)
{
	pid_t up = getpid(), p = fork();

	if (p == 0) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (getppid() != up)
			_exit(0);
	}
	return p;
}

static void tell(pid_t p) { fprintf(out, "%d\n", (int)p); }
static void told(void) { fclose(out); }

static void fill(int fd) { static char big[1 << 20]; for (;;) if (write(fd, big, sizeof big) < 0) forever(); }
static void drain(int fd) { while (read(fd, &byte, 1) == 1) ; forever(); }

static int lockfile(const char *name)
{
	int fd = open(name, O_RDWR | O_CREAT | O_CLOEXEC, 0600);

	if (fd < 0)
		exit(3);
	return fd;
}

static void setlk(int fd, int cmd)
{
	struct flock l = { .l_type = F_WRLCK, .l_whence = SEEK_SET };

	fcntl(fd, cmd, &l);
}

static void *sleeper(void *arg) { (void)arg; forever(); return NULL; }
static void *reader(void *arg) { drain(*(int *)arg); return NULL; }

int main(int argc, char **argv)
{
	int a[2], b[2], fd, st;
	pid_t p, q;
	const char *mode = argv[1];
	char tmp[4096], pids[4096];

	if (argc != 3)
		return 2;
	alarm(120);
	snprintf(tmp, sizeof tmp, "%s/pids.new", argv[2]);
	snprintf(pids, sizeof pids, "%s/pids", argv[2]);
	snprintf(lock_a, sizeof lock_a, "%s/lock_a", argv[2]);
	snprintf(lock_b, sizeof lock_b, "%s/lock_b", argv[2]);
	out = fopen(tmp, "w");
	if (!out || pipe(a) || pipe(b))
		return 3;
#define IS(x) (strcmp(mode, x) == 0)
#define READY() do { told(); rename(tmp, pids); } while (0)

	if (IS("popen")) {		/* parent waits, child fills the pipe */
		p = child();
		if (p == 0) { close(a[0]); close(b[0]); close(b[1]); fill(a[1]); }
		tell(getpid()); tell(p); READY();
		waitpid(p, &st, 0);
	} else if (IS("popen-ok")) {	/* the same, but a third process reads */
		p = child();
		if (p == 0) { close(a[0]); fill(a[1]); }
		q = child();
		if (q == 0) { close(a[1]); forever(); }
		tell(getpid()); tell(p); tell(q); READY();
		close(a[0]);
		waitpid(p, &st, 0);
	} else if (IS("ring")) {	/* three pipes in a circle */
		int c[2];
		if (pipe(c)) return 3;
		p = child();
		if (p == 0) { close(a[0]); close(b[1]); close(c[0]); close(c[1]); drain(b[0]); }
		q = child();
		if (q == 0) { close(b[0]); close(c[1]); close(a[0]); close(a[1]); drain(c[0]); }
		close(a[1]); close(b[0]); close(b[1]); close(c[0]);
		tell(getpid()); tell(p); tell(q); READY();
		drain(a[0]);
	} else if (IS("self")) {	/* forgot to close its own write end */
		tell(getpid()); READY();
		drain(a[0]);
	} else if (IS("reader")) {	/* two writers, one of them could write */
		p = child();
		if (p == 0) { close(a[0]); close(b[1]); drain(b[0]); }
		q = child();
		if (q == 0) { close(a[0]); forever(); }
		close(a[1]);
		tell(getpid()); tell(p); tell(q); READY();
		drain(a[0]);
	} else if (IS("flock") || IS("posix") || IS("ofd")) {
		p = child();
		fd = lockfile(lock_a);	/* each its own open file */
		if (p == 0) {
			if (IS("flock")) flock(fd, LOCK_EX);
			else setlk(fd, IS("ofd") ? F_OFD_SETLK : F_SETLK);
			if (write(a[1], "x", 1) != 1) _exit(3);
			forever();
		}
		if (read(a[0], &byte, 1) != 1) return 3;
		tell(getpid()); tell(p); READY();
		if (IS("flock")) flock(fd, LOCK_EX);
		else setlk(fd, IS("ofd") ? F_OFD_SETLKW : F_SETLKW);
	} else if (IS("flock-heir")) {	/* who locked is gone, a child holds on */
		p = fork();
		if (p == 0) {
			fd = lockfile(lock_a);
			flock(fd, LOCK_EX);
			q = fork();
			if (q == 0) {
				q = getpid();
				if (write(a[1], &q, sizeof q) != sizeof q) _exit(3);
				alarm(120);
				forever();
			}
			_exit(0);
		}
		waitpid(p, &st, 0);
		if (read(a[0], &q, sizeof q) != sizeof q) return 3;
		tell(getpid()); tell(q); READY();
		flock(lockfile(lock_a), LOCK_EX);
	} else if (IS("cross")) {	/* two locks taken in opposite order */
		p = child();
		fd = lockfile(p ? lock_a : lock_b);
		flock(fd, LOCK_EX);
		if (write(p ? a[1] : b[1], "x", 1) != 1 || read(p ? b[0] : a[0], &byte, 1) != 1)
			return 3;
		if (p) { tell(getpid()); tell(p); READY(); }
		flock(lockfile(p ? lock_b : lock_a), LOCK_EX);
	} else if (IS("threads")) {	/* one thread stuck on itself, one sleeps */
		pthread_t t;
		pthread_create(&t, NULL, sleeper, NULL);
		tell(getpid()); READY();
		drain(a[0]);
	} else if (IS("pool")) {	/* all threads wait for the same pipe */
		pthread_t t;
		close(b[0]);
		p = child();
		if (p == 0) { close(a[0]); forever(); }
		close(a[1]);
		for (int i = 0; i < 4; i++)
			pthread_create(&t, NULL, reader, &a[0]);
		tell(getpid()); tell(p); READY();
		drain(a[0]);
	} else if (IS("group")) {	/* wait for one process group only */
		p = child();
		if (p == 0) { setpgid(0, 0); forever(); }
		setpgid(p, p);
		q = child();
		if (q == 0) forever();
		tell(getpid()); tell(p); tell(q); READY();
		waitpid(-p, &st, 0);
	} else if (IS("one")) {		/* wait for the second child only */
		siginfo_t si;
		p = child();
		if (p == 0) forever();
		q = child();
		if (q == 0) forever();
		tell(getpid()); tell(q); tell(p); READY();
		waitid(P_PID, (id_t)q, &si, WEXITED);
	} else if (IS("pidfd")) {
		siginfo_t si;
		p = child();
		if (p == 0) forever();
		q = child();
		if (q == 0) forever();
		fd = (int)syscall(SYS_pidfd_open, p, 0);
		if (fd < 0) return 77;
		tell(getpid()); tell(p); tell(q); READY();
		if (syscall(SYS_waitid, P_PIDFD, fd, &si, WEXITED, NULL)) return 3;
	} else if (IS("stopped")) {	/* the writer is stopped */
		p = child();
		if (p == 0) { close(a[0]); raise(SIGSTOP); forever(); }
		close(a[1]);
		waitpid(p, &st, WUNTRACED);
		tell(getpid()); tell(p); READY();
		drain(a[0]);
	} else if (IS("zombie")) {
		p = child();
		if (p == 0) _exit(0);
		tell(p); READY();
		forever();
	} else if (IS("pingpong")) {	/* always one of them waits, never stuck */
		p = child();
		if (p == 0) { close(a[1]); close(b[0]);
			while (read(a[0], &byte, 1) == 1 && write(b[1], "x", 1) == 1) ;
			_exit(0); }
		close(a[0]); close(b[1]);
		tell(getpid()); tell(p); READY();
		while (write(a[1], "x", 1) == 1 && read(b[0], &byte, 1) == 1) ;
	} else if (IS("name")) {
		prctl(PR_SET_NAME, "a\033[31m\nb");
		tell(getpid()); READY();
		forever();
	} else if (IS("quit")) {	/* ends while it is looked at */
		p = child();
		if (p == 0) { close(a[0]); usleep(3000); _exit(0); }
		close(a[1]);
		tell(getpid()); tell(p); READY();
		if (read(a[0], &byte, 1) < 0) return 3;
	} else {
		return 2;
	}
	return 0;
}

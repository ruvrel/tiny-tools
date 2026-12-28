/*
 * exitof PID - how did a process end that is not my child?
 *
 * Only a parent can wait() for a process. Since Linux 6.15 a pidfd that was
 * opened while the process lived also tells everybody else how it ended.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "tiny.h"

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434	/* the same on every CPU */
#endif

#define OWN_ERROR 125

/* struct pidfd_info as first published, 64 bytes. See linux/pidfd.h. */
struct info {
	uint64_t mask, cgroupid;
	uint32_t pid, tgid, ppid, ids[8];
	int32_t exit_code;
};
_Static_assert(sizeof(struct info) == 64, "size of struct pidfd_info");

#define GET_INFO _IOWR(0xFF, 11, struct info)
#define INFO_EXIT 8	/* PIDFD_INFO_EXIT */

static int pidfd_open(int pid)
{
	return (int)syscall(SYS_pidfd_open, pid, 0);
}

/* 1 and the wait status if the kernel knows how it ended. */
static int get_exit(int fd, int *status)
{
	struct info i;

	memset(&i, 0, sizeof i);
	i.mask = INFO_EXIT;
	if (ioctl(fd, GET_INFO, &i) != 0 || !(i.mask & INFO_EXIT))
		return 0;
	*status = i.exit_code;
	return 1;
}

/*
 * Try it on a child of our own, because it would be bad to find out only after
 * hours of waiting that this kernel cannot tell.
 */
static int supported(void)
{
	int fd, status, works;
	pid_t child = fork();

	if (child == 0) {
		pause();
		_exit(0);
	}
	if (child < 0)
		return 0;
	fd = pidfd_open(child);
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	works = fd >= 0 && get_exit(fd, &status) && WIFSIGNALED(status) &&
		WTERMSIG(status) == SIGKILL;
	if (fd >= 0)
		close(fd);
	return works;
}

int main(int argc, char **argv)
{
	int pid = argc == 2 ? parse_pid(argv[1]) : -1, fd, status, comm, n;
	char path[40], name[64] = "?", buf[16];
	struct pollfd p;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("exitof " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: exitof PID\n"
		     "Waits until process PID ends and prints its exit code or signal.\n"
		     "Example: exitof 1234 && echo it went well\n"
		     "PID need not be a child. It must still run when exitof starts.\n"
		     "Needs Linux 6.15 or newer.\n"
		     "Exit status: that of PID, 128 + signal, or 125 if exitof failed.");
		return 0;
	}
	if (pid < 0) {
		fputs("Usage: exitof PID\n", stderr);
		return OWN_ERROR;
	}
	fd = pidfd_open(pid);
	if (fd < 0) {
		n = errno;
		snprintf(path, sizeof path, "/proc/%d", pid);
		fprintf(stderr, "exitof: %d: %s\n", pid,
			n == ENOSYS ? "needs Linux 6.15 or newer" :
			n == ESRCH ? "no such process" :
			access(path, F_OK) == 0 ? "is a thread, give the PID of its process" :
			strerror(n));
		return OWN_ERROR;
	}
	snprintf(path, sizeof path, "/proc/%d/comm", pid);
	comm = open(path, O_RDONLY | O_CLOEXEC);
	n = comm < 0 ? 0 : (int)read(comm, name, sizeof name - 1);
	if (n > 0)
		name[n - 1] = '\0';	/* ends with a newline */
	if (comm >= 0)
		close(comm);
	/* If its parent has collected it, the number may be somebody else's now. */
	p.fd = fd;
	p.events = POLLIN;
	if (poll(&p, 1, 0) > 0 && p.revents & POLLHUP)
		strcpy(name, "?");
	if (!supported()) {
		fprintf(stderr, "exitof: this kernel cannot tell, it needs Linux 6.15 or newer\n");
		return OWN_ERROR;
	}

	/*
	 * POLLIN: it has ended. POLLHUP: its parent has also collected it, and
	 * only from then on does the kernel tell how it ended.
	 */
	n = -1;
	while (!get_exit(fd, &status)) {
		p.revents = 0;
		if (poll(&p, 1, n) < 0 && errno != EINTR) {
			fprintf(stderr, "exitof: %d: %s\n", pid, strerror(errno));
			return OWN_ERROR;
		}
		if (p.revents & POLLHUP) {
			if (get_exit(fd, &status))
				break;
			fprintf(stderr, "exitof: %d: has ended, but the kernel does not tell how\n", pid);
			return OWN_ERROR;
		}
		if (!(p.revents & POLLIN))
			continue;
		if (n > 0)
			fprintf(stderr, "exitof: %d: has ended, waiting until its parent "
				"collects it\n", pid);
		/* From now on only POLLHUP is news, and it needs no request. */
		if (n > 0) {
			p.events = 0;
			n = -1;
		} else {
			n = 1000;
			poll(NULL, 0, 200);	/* normally that is enough */
		}
	}

	printf("%d ", pid);
	put_name(stdout, name);
	if (WIFSIGNALED(status)) {
		n = WTERMSIG(status);
		printf(": signal %d (%s)%s\n", n, sig_name(n, buf),
		       WCOREDUMP(status) ? ", core dumped" : "");
		return 128 + n;
	}
	printf(": exit %d\n", WEXITSTATUS(status));
	return WEXITSTATUS(status);
}

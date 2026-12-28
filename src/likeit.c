/*
 * likeit PID COMMAND... - why does it work in my shell but not in the service?
 *
 * Starts COMMAND with the environment, working directory, umask and resource
 * limits of a running process. It becomes COMMAND, so the exit status, signals
 * and terminal are those of COMMAND itself.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include "tiny.h"

#define OWN_ERROR 125

extern char **environ;

static const char *target;	/* the PID as the user wrote it */

static int fail(const char *what)
{
	fprintf(stderr, "likeit: %s: %s: %s\n", target, what, strerror(errno));
	return OWN_ERROR;
}

/* Read a whole file of /proc, however long. Adds a final NUL. */
static char *read_all(int dir, const char *name, size_t *len)
{
	size_t size = 4096;
	char *buf = malloc(size);
	int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
	ssize_t n = -1;

	*len = 0;
	while (fd >= 0 && buf) {
		n = read(fd, buf + *len, size - *len - 1);
		if (n <= 0)
			break;
		*len += (size_t)n;
		if (size - *len == 1) {
			char *more = realloc(buf, size *= 2);

			if (!more) {
				n = -1;
				break;
			}
			buf = more;
		}
	}
	if (n < 0 || !buf) {
		int err = errno;

		free(buf);
		if (fd >= 0)
			close(fd);
		errno = err;
		return NULL;
	}
	close(fd);
	buf[*len] = '\0';
	return buf;
}

/* Turn "A=1\0B=2\0" into the list that execve() wants. */
static char **split(char *text, size_t len)
{
	size_t n = 0, i = 0;
	char **list;

	for (size_t k = 0; k <= len; k++)
		n += text[k] == '\0';
	list = calloc(n + 1, sizeof *list);
	for (char *p = text; list && p < text + len; p += strlen(p) + 1)
		if (*p)
			list[i++] = p;
	return list;
}

/* 1 if both see the same files under the same names. */
static int same_files(int dir)
{
	struct stat a, b;

	if (fstatat(dir, "ns/mnt", &a, 0) != 0 || stat("/proc/self/ns/mnt", &b) != 0 ||
	    a.st_ino != b.st_ino || a.st_dev != b.st_dev)
		return 0;
	return fstatat(dir, "root", &a, 0) == 0 && stat("/", &b) == 0 &&
		a.st_ino == b.st_ino && a.st_dev == b.st_dev;
}

int main(int argc, char **argv)
{
	struct rlimit limits[RLIM_NLIMITS];
	int pid = argc > 1 ? parse_pid(argv[1]) : -1, dir, cwd, same, err;
	char path[32], *env, *status, *line;
	mode_t mask;
	size_t len, ignored;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("likeit " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: likeit PID COMMAND [ARGUMENT]...\n"
		     "Runs COMMAND with the environment, directory, umask and limits of process PID.\n"
		     "Example: likeit 1234 sh -c 'command -v node; ulimit -n'\n"
		     "The environment may hold passwords and keys: COMMAND gets those too.\n"
		     "It keeps your user, and does not enter a container.\n"
		     "Exit status: that of COMMAND; 125 likeit failed, 126 not executable, 127 not found.");
		return 0;
	}
	if (pid < 0 || argc < 3) {
		fputs("Usage: likeit PID COMMAND [ARGUMENT]...\n", stderr);
		return OWN_ERROR;
	}
	target = argv[1];

	/*
	 * This descriptor stays with one process: if it ends and the number is
	 * used again, reading through it fails instead of giving a mixture.
	 */
	snprintf(path, sizeof path, "/proc/%d", pid);
	dir = open(path, O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (dir < 0) {
		fprintf(stderr, "likeit: %s: %s\n", target, no_process(pid));
		return OWN_ERROR;
	}
	env = read_all(dir, "environ", &len);
	if (!env)
		return fail("cannot read its environment");
	cwd = openat(dir, "cwd", O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (cwd < 0)
		return fail("cannot open its directory");
	for (int i = 0; i < RLIM_NLIMITS; i++)
		if (prlimit(pid, i, NULL, &limits[i]) != 0)
			return fail("cannot read its limits");
	same = same_files(dir);
	/*
	 * Last, because a process that has ended shows no umask. So if there is
	 * one, everything above was read while the process was alive.
	 */
	status = read_all(dir, "status", &ignored);
	if (!status)
		return fail("it ended meanwhile");
	line = strstr(status, "\nUmask:\t");
	if (!line) {
		fprintf(stderr, "likeit: %s: cannot read its umask: it has ended, "
			"or the kernel is older than 4.7\n", target);
		return OWN_ERROR;
	}

	mask = (mode_t)strtoul(line + 8, NULL, 8);
	free(status);
	if (!same)
		fprintf(stderr, "likeit: %s: note: it sees other files than you "
			"(container or chroot); COMMAND sees yours\n", target);

	environ = split(env, len);
	if (!environ)
		return fail("out of memory");
	if (fchdir(cwd) != 0)
		return fail("cannot enter its directory");
	umask(mask);
	for (int i = 0; i < RLIM_NLIMITS; i++)
		if (setrlimit(i, &limits[i]) != 0)
			return fail("cannot take over its limits, root can");

	/* Looks in the PATH of the process, as it would do itself. */
	execvp(argv[2], argv + 2);
	err = errno;
	fputs("likeit: ", stderr);
	put_name(stderr, argv[2]);
	fprintf(stderr, ": %s\n", strerror(err));
	return err == ENOENT ? 127 : 126;
}

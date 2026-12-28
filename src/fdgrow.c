/*
 * fdgrow PID SECONDS - "too many open files": which ones?
 *
 * Looks at the open files of a process twice and prints only what grew.
 * Growth is not always a leak, so it never says so.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "tiny.h"

#define MAX_LINES 20	/* a program can open 100000 different files */

struct group { char *name; size_t count, before; };
struct list { struct group *g; size_t n, total; };

static const char *target;	/* the PID as the user wrote it */

static void die(const char *what)
{
	fprintf(stderr, "fdgrow: %s: %s\n", target, what);
	exit(2);
}

static void *need(void *p)
{
	if (!p)
		die("out of memory");
	return p;
}

/*
 * Files keep their path. The others have a number of their own, as in
 * "socket:[1234]", and only the kind can be counted.
 */
static void kind(char *s)
{
	char *p;

	if (*s == '/')
		return;
	if (strncmp(s, "anon_inode:", 11) == 0) {
		memmove(s, s + 11, strlen(s + 11) + 1);
		if (*s == '[' && (p = strrchr(s, ']'))) {
			*p = '\0';
			memmove(s, s + 1, strlen(s));
		}
	} else if ((p = strstr(s, ":["))) {
		*p = '\0';
	}
}

static int by_name(const void *a, const void *b)
{
	return strcmp(((const struct group *)a)->name, ((const struct group *)b)->name);
}

static int by_growth(const void *a, const void *b)
{
	const struct group *x = a, *y = b;
	size_t gx = x->count - x->before, gy = y->count - y->before;

	return gx != gy ? (gx < gy ? 1 : -1) : by_name(a, b);
}

/* A process that has ended but is still listed has no files. Not a real 0. */
static int ended(int proc)
{
	char buf[512], *p;
	int fd = openat(proc, "stat", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : read(fd, buf, sizeof buf - 1);

	if (fd >= 0)
		close(fd);
	if (n <= 0)
		return 1;
	buf[n] = '\0';
	p = strrchr(buf, ')');	/* the name may contain anything */
	return !p || p[1] != ' ' || p[2] == 'Z' || p[2] == 'X';
}

static struct list look(int proc)
{
	struct list l = { NULL, 0, 0 };
	char path[PATH_MAX + 1];
	size_t room = 0, k = 0;
	struct dirent *e;
	int fd = openat(proc, "fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *d = fd < 0 ? NULL : fdopendir(fd);

	if (!d)
		die(errno == ENOENT || errno == ESRCH ? "the process has ended" : strerror(errno));
	while (errno = 0, (e = readdir(d))) {
		ssize_t n;

		if (*e->d_name == '.')
			continue;
		n = readlinkat(fd, e->d_name, path, PATH_MAX);
		if (n < 0 && errno == ENOENT)
			continue;	/* closed just now */
		if (n < 0 && errno != ENAMETOOLONG)
			die(strerror(errno));
		if (n < 0)
			n = (ssize_t)strlen(strcpy(path, "(path too long to show)"));
		path[n] = '\0';
		kind(path);
		if (l.n == room) {
			room = room ? room * 2 : 256;
			l.g = need(realloc(l.g, room * sizeof *l.g));
		}
		l.g[l.n].before = 0;
		l.g[l.n].count = 1;
		l.g[l.n++].name = need(strdup(path));
	}
	if (errno && errno != ENOENT)
		die(strerror(errno));
	closedir(d);
	if (ended(proc))
		die("the process has ended");

	/* Join equal names. */
	l.total = l.n;
	if (l.n)
		qsort(l.g, l.n, sizeof *l.g, by_name);
	for (size_t i = 0; i < l.n; i++) {
		if (k && strcmp(l.g[k - 1].name, l.g[i].name) == 0) {
			l.g[k - 1].count++;
			free(l.g[i].name);
		} else {
			l.g[k++] = l.g[i];
		}
	}
	l.n = k;
	return l;
}

int main(int argc, char **argv)
{
	int pid = argc == 3 ? parse_pid(argv[1]) : -1, seconds = -1, proc;
	struct list old, now;
	struct timespec t;
	char path[32], name[64] = "?";
	size_t grew = 0;
	ssize_t n;
	int fd;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("fdgrow " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: fdgrow PID SECONDS\n"
		     "Shows which open files of process PID became more within SECONDS.\n"
		     "Example: fdgrow 1234 60\n"
		     "Files are counted by path, others by kind (socket, pipe, eventfd).\n"
		     "Exit status: 0 nothing grew, 1 something grew, 2 error.");
		return 0;
	}
	if (pid > 0)
		seconds = parse_pid(argv[2]);	/* also a whole number from 1 */
	if (seconds < 0) {
		fputs("Usage: fdgrow PID SECONDS\n", stderr);
		return 2;
	}
	target = argv[1];

	/* Stays with this process even if its number is used again. */
	snprintf(path, sizeof path, "/proc/%d", pid);
	proc = open(path, O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (proc < 0)
		die(no_process(pid));
	old = look(proc);
	t.tv_sec = seconds;
	t.tv_nsec = 0;
	while (nanosleep(&t, &t) != 0 && errno == EINTR)
		;
	now = look(proc);

	fd = openat(proc, "comm", O_RDONLY | O_CLOEXEC);
	n = fd < 0 ? 0 : read(fd, name, sizeof name - 1);
	if (n > 0)
		name[n - 1] = '\0';	/* ends with a newline */

	/* Both lists are sorted by name. Keep only what grew. */
	for (size_t i = 0, k = 0; i < now.n; i++) {
		struct group g = now.g[i];

		while (k < old.n && strcmp(old.g[k].name, g.name) < 0)
			k++;
		if (k < old.n && strcmp(old.g[k].name, g.name) == 0)
			g.before = old.g[k].count;
		if (g.count > g.before)
			now.g[grew++] = g;
	}
	printf("%d ", pid);
	put_name(stdout, name);
	printf(": %zu open files, %d s later %zu%s\n", old.total, seconds, now.total,
	       grew ? "" : "; nothing grew");
	if (!grew)
		return 0;
	qsort(now.g, grew, sizeof *now.g, by_growth);
	for (size_t i = 0; i < grew && i < MAX_LINES; i++) {
		printf("  grew by %zu, from %zu to %zu: ", now.g[i].count - now.g[i].before,
		       now.g[i].before, now.g[i].count);
		put_name(stdout, now.g[i].name);
		putchar('\n');
	}
	if (grew > MAX_LINES)
		printf("  and %zu more files that grew less or equally\n", grew - MAX_LINES);
	return 1;
}

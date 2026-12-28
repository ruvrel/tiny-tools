/*
 * waitsfor PID - this program is stuck, who is it waiting for?
 *
 * /proc/PID/task/TID/syscall names the system call a thread sleeps in. For
 * pipes, children and file locks this finds the processes that can end the
 * wait, looks at those too, and prints the tree.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include "tiny.h"

#define MAX_NODES 256
#define MAX_WAITS 1024
#define MAX_EDGES 4096
#define ANY (-1)

extern const ElfW(Ehdr) __ehdr_start __attribute__((visibility("hidden")));

/* A process. "free" means: it may continue without any other one shown here. */
static struct node {
	int pid, free, shown;
	uint64_t switches;	/* context switches of all threads, to see if it moved */
} nodes[MAX_NODES];

/* What one thread waits for, or several threads that wait for the same. */
static struct wait {
	int node, tid, threads;
	int by_fd;		/* a process that could not be read may end it too */
	long nr;
	int fd;
	const char *verb, *why;	/* why: a text if it cannot be followed */
	char name[256];		/* what the descriptor is */
} waits[MAX_WAITS];

/* Process "node" can end wait "wait". */
static struct edge { int wait, node; } edges[MAX_EDGES];

static int n_nodes, n_waits, n_edges;
static int full;		/* a table is full */
static int hidden;		/* some processes could not be read */

/* ---- small readers for /proc ---- */

static int read_proc(char *buf, size_t size, const char *fmt, int pid, int id)
{
	char path[96];
	int fd;
	ssize_t n;

	snprintf(path, sizeof path, fmt, pid, id);
	buf[0] = '\0';
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	n = read(fd, buf, size - 1);
	close(fd);
	if (n < 0)
		return -1;
	buf[n] = '\0';
	return (int)n;
}

/* The text after "KEY:<tab>" in a status or fdinfo file, or NULL. */
static char *field(char *buf, const char *key)
{
	size_t len = strlen(key);

	for (char *p = buf; p; p = strchr(p, '\n')) {
		if (*p == '\n')
			p++;
		if (strncmp(p, key, len) == 0 && p[len] == ':')
			return p + len + 1;
	}
	return NULL;
}

static long number(char *buf, const char *key, int base)
{
	char *p = field(buf, key);

	return p ? (long)strtoul(p, NULL, base) : -1;
}

/*
 * NSpid and NSpgid list one number for each nested PID namespace. System call
 * arguments use the numbers of the caller's own namespace, which is the last
 * column of the caller's list.
 */
static int columns(char *buf)
{
	char *p = field(buf, "NSpid");
	int n = 0;

	for (; p && *p && *p != '\n'; p++)
		n += *p == '\t';
	return n;
}

static long column(char *buf, const char *key, int want)
{
	char *p = field(buf, key);

	while (p && want-- > 1) {
		p += strcspn(p + 1, "\t\n") + 1;
		if (*p != '\t')
			return -1;
	}
	return p ? (long)strtoul(p, NULL, 10) : -1;
}

static int next_number(DIR *d)
{
	struct dirent *e;

	while ((e = readdir(d)))
		if (e->d_name[0] >= '0' && e->d_name[0] <= '9')
			return (int)strtoul(e->d_name, NULL, 10);
	return -1;
}

static DIR *open_list(const char *fmt, int pid)
{
	char path[64];

	snprintf(path, sizeof path, fmt, pid);
	return opendir(path);
}

/* ---- the graph ---- */

static int node_of(int pid)
{
	int i;

	for (i = 0; i < n_nodes; i++)
		if (nodes[i].pid == pid)
			return i;
	if (i == MAX_NODES) {
		full = 1;
		return -1;
	}
	nodes[n_nodes].pid = pid;
	return n_nodes++;
}

static void link_to(struct wait *w, int pid)
{
	int node = node_of(pid), wait = (int)(w - waits);

	for (int i = 0; i < n_edges; i++)
		if (edges[i].wait == wait && edges[i].node == node)
			return;
	if (node < 0 || n_edges == MAX_EDGES) {
		full = 1;
		return;
	}
	edges[n_edges].wait = wait;
	edges[n_edges++].node = node;
}

static int has_edges(const struct wait *w)
{
	for (int i = 0; i < n_edges; i++)
		if (edges[i].wait == w - waits)
			return 1;
	return 0;
}

static int stat_fd(int pid, int fd, struct stat *st)
{
	char path[64];

	snprintf(path, sizeof path, "/proc/%d/fd/%d", pid, fd);
	return stat(path, st);
}

/*
 * Call found(w, pid, fd, data) for every descriptor of every process. waitsfor
 * itself is left out: it may have inherited a pipe, but it ends soon.
 */
static void each_fd(struct wait *w, int (*found)(int, int, const void *), const void *data)
{
	DIR *procs = opendir("/proc"), *fds;
	int pid, fd;

	w->by_fd = 1;
	while (procs && (pid = next_number(procs)) >= 0) {
		if (pid == getpid())
			continue;
		fds = open_list("/proc/%d/fd", pid);
		if (!fds) {
			hidden |= errno == EACCES || errno == EPERM;
			continue;
		}
		while ((fd = next_number(fds)) >= 0)
			if (found(pid, fd, data)) {
				link_to(w, pid);
				break;
			}
		closedir(fds);
	}
	if (procs)
		closedir(procs);
}

struct pipe_end { struct stat st; int mode; };

static int is_other_end(int pid, int fd, const void *data)
{
	const struct pipe_end *want = data;
	struct stat st;
	char info[1024];
	long flags, ino;

	read_proc(info, sizeof info, "/proc/%d/fdinfo/%d", pid, fd);
	/*
	 * stat() can hang on a dead network file system, so ask it only about
	 * the right inode number. Kernels before 5.14 have no "ino" here.
	 */
	ino = number(info, "ino", 10);
	if ((ino >= 0 && (ino_t)ino != want->st.st_ino) || stat_fd(pid, fd, &st) != 0 ||
	    st.st_ino != want->st.st_ino || st.st_dev != want->st.st_dev)
		return 0;
	flags = number(info, "flags", 8);
	if (flags < 0 || flags & O_PATH)
		return 0;
	return (flags & O_ACCMODE) == O_RDWR || (flags & O_ACCMODE) == want->mode;
}

/* ---- file locks: /proc/locks and the "lock:" lines in fdinfo ---- */

struct lock { long id, ino; int waiting, pid; char type[8], where[80]; };

/* "1: POSIX  ADVISORY  WRITE 42 08:01:1234 0 EOF", with "->" before the type
 * of a lock that is still waited for. */
static int parse_lock(const char *line, struct lock *l)
{
	const char *arrow = strstr(line, "->");

	l->waiting = arrow != NULL && arrow < line + strcspn(line, "\n");
	return sscanf(line, "%ld:", &l->id) == 1 &&
		sscanf(l->waiting ? arrow + 2 : line + strcspn(line, " "),
		       " %7s %*s %*s %d %79[^\n]", l->type, &l->pid, l->where) == 3 &&
		sscanf(l->where, "%*x:%*x:%ld", &l->ino) == 1;
}

/*
 * Does this descriptor hold the lock? An empty "where" stands for a flock() on
 * the file want->st. For others it is the inode and the locked range.
 */
struct wanted { struct lock lock; struct stat st; };

static int holds_lock(int pid, int fd, const void *data)
{
	const struct wanted *want = data;
	struct lock have;
	struct stat st;
	char info[4096];

	if (read_proc(info, sizeof info, "/proc/%d/fdinfo/%d", pid, fd) < 0)
		return 0;
	for (char *p = info; (p = strstr(p, "lock:\t")); ) {
		p += 6;
		if (!parse_lock(p, &have) || strcmp(have.type, want->lock.type) != 0)
			continue;
		if (*want->lock.where ? strcmp(have.where, want->lock.where) == 0 :
		    stat_fd(pid, fd, &st) == 0 && st.st_ino == want->st.st_ino &&
		    st.st_dev == want->st.st_dev)
			return 1;
	}
	return 0;
}

static void follow_lock(struct wait *w, const char *type, int pid)
{
	struct wanted owner = { .lock = { .id = -1 } };
	struct lock l;
	char line[256], info[1024];
	int found = 0;
	long ino;
	FILE *f;

	w->verb = "file lock, held by";
	w->why = "file lock, and its owner cannot be found";
	/*
	 * The process that called flock() may be gone while its children still
	 * hold the lock, and inside a container /proc/locks then hides it. So
	 * ask the descriptors of every process.
	 */
	if (*type == 'F') {
		memcpy(owner.lock.type, "FLOCK", 6);
		if (stat_fd(pid, w->fd, &owner.st) == 0)
			each_fd(w, holds_lock, &owner);
		if (has_edges(w))
			w->why = NULL;
		return;
	}
	/* The inode number that /proc/locks prints is the one in fdinfo. */
	read_proc(info, sizeof info, "/proc/%d/fdinfo/%d", pid, w->fd);
	ino = number(info, "ino", 10);
	f = fopen("/proc/locks", "re");
	while (f && !found && fgets(line, sizeof line, f)) {
		if (!parse_lock(line, &l))
			continue;
		if (!l.waiting) {
			owner.lock = l;	/* those who wait for it come next */
			continue;
		}
		found = l.id == owner.lock.id && strcmp(l.type, type) == 0 &&
			(l.pid == pid || (l.pid == -1 && ino >= 0)) &&
			(ino < 0 || l.ino == ino);
	}
	if (f)
		fclose(f);
	if (found && owner.lock.pid > 0)
		link_to(w, owner.lock.pid);
	else if (found && *owner.lock.type == 'O')
		each_fd(w, holds_lock, &owner);
	if (has_edges(w))
		w->why = NULL;
}

/* ---- children ---- */

static void follow_child(struct wait *w, int pid, int type, long id, char *self)
{
	int depth = columns(self), child;
	char st[4096], *state;
	DIR *procs;

	w->verb = "the end of a child process:";
	w->why = "a child process, but none was found";
	if (type == P_PIDFD) {
		read_proc(st, sizeof st, "/proc/%d/fdinfo/%d", pid, (int)id);
		id = number(st, "Pid", 10);
		if (id > 0) {
			link_to(w, (int)id);
			w->why = NULL;
		}
		return;
	}
	procs = opendir("/proc");
	while (procs && (child = next_number(procs)) >= 0) {
		if (read_proc(st, sizeof st, "/proc/%d/status", child, 0) < 0 ||
		    number(st, "PPid", 10) != pid)
			continue;
		state = field(st, "State");
		if (!state || state[1] == 'Z' || state[1] == 'X')
			continue;
		if (type == P_PID && column(st, "NSpid", depth) != id)
			continue;
		if (type == P_PGID && column(st, "NSpgid", depth) != id)
			continue;
		link_to(w, child);
		w->why = NULL;
	}
	if (procs)
		closedir(procs);
}

/* ---- one thread ---- */

/* Calls that often wait, but whose other side /proc does not show. */
static const struct { short nr; char name[16]; } names[] = {
	{ SYS_futex, "futex" },
	{ SYS_ppoll, "ppoll" },
	{ SYS_pselect6, "pselect6" },
	{ SYS_epoll_pwait, "epoll_pwait" },
#ifdef SYS_poll
	{ SYS_poll, "poll" },
	{ SYS_select, "select" },
	{ SYS_epoll_wait, "epoll_wait" },
	{ SYS_pause, "pause" },
#endif
	{ SYS_nanosleep, "nanosleep" },
	{ SYS_clock_nanosleep, "clock_nanosleep" },
	{ SYS_rt_sigsuspend, "rt_sigsuspend" },
	{ SYS_rt_sigtimedwait, "rt_sigtimedwait" },
	{ SYS_connect, "connect" },
	{ SYS_openat, "openat" },
	{ SYS_splice, "splice" },
	{ SYS_sendfile, "sendfile" },
	{ SYS_restart_syscall, "restart_syscall" },
};

static void follow_call(struct wait *w, int pid, const uint64_t *arg, char *status)
{
	struct pipe_end end;
	char path[64];
	ssize_t n;
	int writes = w->nr == SYS_write || w->nr == SYS_writev;
	int cmd = (int)arg[1];
	long id;

	if (w->nr == SYS_wait4) {
		id = (int)arg[0];
		if (id == 0 || id < -1)
			follow_child(w, pid, P_PGID, id ? -id :
				     column(status, "NSpgid", columns(status)), status);
		else
			follow_child(w, pid, id > 0 ? P_PID : P_ALL, id, status);
		return;
	}
	if (w->nr == SYS_waitid) {
		id = (int)arg[1];
		if (arg[0] == P_PGID && id == 0)
			id = column(status, "NSpgid", columns(status));
		follow_child(w, pid, (int)arg[0], id, status);
		return;
	}
	switch (w->nr) {
	case SYS_read: case SYS_readv: case SYS_write: case SYS_writev:
	case SYS_flock: case SYS_fcntl: case SYS_accept: case SYS_accept4:
	case SYS_recvfrom: case SYS_recvmsg: case SYS_sendto: case SYS_sendmsg:
		break;
	default:
		w->why = "";	/* show() prints its name */
		return;
	}
	w->fd = (int)arg[0];
	snprintf(path, sizeof path, "/proc/%d/fd/%d", pid, w->fd);
	n = readlink(path, w->name, sizeof w->name - 1);
	w->name[n > 0 ? n : 0] = '\0';
	if (w->nr == SYS_flock) {
		follow_lock(w, "FLOCK", pid);
	} else if (w->nr == SYS_fcntl) {
		follow_lock(w, cmd == F_OFD_SETLKW ? "OFDLCK" : "POSIX", pid);
	} else if (stat_fd(pid, w->fd, &end.st) == 0 && S_ISFIFO(end.st.st_mode)) {
		end.mode = writes ? O_RDONLY : O_WRONLY;
		w->verb = writes ? "a full pipe, read by" : "data from a pipe, written by";
		each_fd(w, is_other_end, &end);
		if (!has_edges(w))
			w->why = writes ? "a full pipe, and no reader was found" :
				"data from a pipe, and no writer was found";
	} else {
		w->why = writes || w->nr == SYS_sendto || w->nr == SYS_sendmsg ?
			"room to write to" : w->nr == SYS_accept || w->nr == SYS_accept4 ?
			"a new connection on" : "data from";
	}
}

/* Same call with the same arguments: show such threads as one line. */
static struct wait *add_wait(int node, int tid, long nr, const uint64_t *arg)
{
	static uint64_t args[MAX_WAITS][2];
	struct wait *w;

	for (int i = 0; i < n_waits; i++)
		if (waits[i].node == node && waits[i].nr == nr &&
		    (nr < 0 || (args[i][0] == arg[0] && args[i][1] == arg[1]))) {
			waits[i].threads++;
			return NULL;
		}
	if (n_waits == MAX_WAITS) {
		full = 1;
		return NULL;
	}
	args[n_waits][0] = arg[0];
	args[n_waits][1] = arg[1];
	w = &waits[n_waits++];
	w->node = node;
	w->tid = tid;
	w->threads = 1;
	w->nr = nr;
	w->fd = -1;
	return w;
}

/*
 * Is there a reason not to trust the system call number? A 32-bit program uses
 * other numbers, and a kernel thread has none, but shows some.
 */
static const char *no_number(int pid)
{
	Elf32_Ehdr h;
	char path[64];
	int fd, n = 0;

	snprintf(path, sizeof path, "/proc/%d/exe", pid);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		n = (int)read(fd, &h, sizeof h);
		close(fd);
	}
	if (fd < 0 && errno == ENOENT)
		return "it is a thread of the kernel";
	if (n == (int)sizeof h && (h.e_machine != __ehdr_start.e_machine ||
	    h.e_ident[EI_CLASS] != __ehdr_start.e_ident[EI_CLASS]))
		return "it is a 32-bit program, which cannot be followed";
	return pid == getpid() ? "this is waitsfor itself" : NULL;
}

/*
 * Sum of the context switches of all threads: it changes if any of them ran.
 * 0 if one of them runs or was just woken up, which is not yet a switch.
 */
static uint64_t switches(int pid)
{
	DIR *d = open_list("/proc/%d/task", pid);
	uint64_t sum = 0;
	int tid, runs = 0;
	char st[4096];

	while (d && (tid = next_number(d)) >= 0) {
		sum += 1u << 20;	/* a new thread counts too */
		if (read_proc(st, sizeof st, "/proc/%d/task/%d/status", pid, tid) <= 0)
			continue;
		runs |= strstr(st, "\nState:\tR") != NULL;
		sum += (uint64_t)number(st, "voluntary_ctxt_switches", 10) +
			(uint64_t)number(st, "nonvoluntary_ctxt_switches", 10);
	}
	if (d)
		closedir(d);
	return runs ? 0 : sum;
}

/* Find out what every thread of the process does. Returns 0 or an errno. */
static int visit(int node)
{
	enum { RUNS = -2, NO_CALL = -3, STOPPED = -4, ENDED = -5, CLOSED = -6, NO_NUMBER = -7 };
	int pid = nodes[node].pid, tid, err = 0;
	DIR *d;

	nodes[node].switches = switches(pid);
	d = open_list("/proc/%d/task", pid);
	if (!d)
		return errno;
	while ((tid = next_number(d)) >= 0) {
		char st[4096], call[256], *state, *p = call;
		uint64_t arg[2] = { 0, 0 };
		const char *why = NULL;
		struct wait *w;
		long nr;

		if (read_proc(st, sizeof st, "/proc/%d/task/%d/status", pid, tid) < 0 ||
		    !(state = field(st, "State")))
			continue;	/* the thread ended */
		if (read_proc(call, sizeof call, "/proc/%d/task/%d/syscall", pid, tid) < 0 &&
		    errno != ESRCH && errno != ENOENT)
			err = errno;
		nr = (long)strtoul(call, &p, 10);
		if (state[1] == 'Z' || state[1] == 'X') {
			nr = ENDED;
			why = "it has ended; its parent has not noticed";
		} else if (state[1] == 'T' || state[1] == 't') {
			nr = STOPPED;
			why = "it is stopped, until SIGCONT or its debugger";
		} else if (!*call) {
			nr = CLOSED;
			why = "no permission to look inside";
		} else if (p == call) {
			nr = RUNS;
			why = "it is running, not waiting";
		} else if (nr < 0) {
			nr = NO_CALL;
			why = "it waits outside a system call";
		} else if ((why = no_number(pid))) {
			nr = NO_NUMBER;
		} else {
			arg[0] = strtoul(p, &p, 16);
			arg[1] = strtoul(p, &p, 16);
		}
		/* The first thread of a process may have ended before the others. */
		w = add_wait(node, tid, nr, arg);
		if (!w)
			continue;
		w->why = why;
		if (!why)
			follow_call(w, pid, arg, st);
	}
	closedir(d);
	return err;
}

/*
 * Who is really stuck? A wait ends if any one of its targets can continue. So
 * start with those that can and spread it backwards; the rest wait for each
 * other for ever. If "sure" is 0, processes that could not be read are ignored.
 * Returns how many are stuck.
 */
static int spread(int sure)
{
	int again = 1, stuck = 0;

	for (int i = 0; i < n_nodes; i++) {
		int any = 0;

		for (int j = 0; j < n_waits; j++)
			any |= waits[j].node == i;
		/*
		 * Not read, or it ran while we looked: then it is not stuck. All
		 * were visited before the first of these checks, so those that did
		 * not run were asleep at the same time.
		 */
		nodes[i].free = !any || !nodes[i].switches ||
			switches(nodes[i].pid) != nodes[i].switches;
	}
	while (again) {
		again = 0;
		for (int j = 0; j < n_waits; j++) {
			int go = waits[j].why || (sure && hidden && waits[j].by_fd);

			for (int i = 0; i < n_edges && !go; i++)
				go = edges[i].wait == j && nodes[edges[i].node].free;
			if (go && !nodes[waits[j].node].free)
				again = nodes[waits[j].node].free = 1;
		}
	}
	for (int i = 0; i < n_nodes; i++)
		stuck += !nodes[i].free;
	return stuck;
}

/* ---- output ---- */

static void put_process(int pid)
{
	char comm[80];
	int n = read_proc(comm, sizeof comm, "/proc/%d/comm", pid, 0);

	if (n > 0 && comm[n - 1] == '\n')
		comm[n - 1] = '\0';
	printf("%d ", pid);
	put_name(stdout, n > 0 ? comm : "(ended)");
}

static void show(int node, int depth)
{
	int groups = 0;

	printf("%*s", depth * 2, "");
	put_process(nodes[node].pid);
	if (nodes[node].shown) {
		puts(" (see above)");
		return;
	}
	nodes[node].shown = 1;
	for (int j = 0; j < n_waits; j++)
		groups += waits[j].node == node;
	putchar(groups == 1 ? ' ' : '\n');
	for (int j = 0; j < n_waits; j++) {
		const struct wait *w = &waits[j];

		if (w->node != node)
			continue;
		if (groups > 1) {
			printf("%*s", depth * 2 + 2, "");
			if (w->threads > 1)
				printf("%d threads, one is %d, ", w->threads, w->tid);
			else
				printf("thread %d ", w->tid);
		}
		if (w->nr < 0) {
			printf("- %s\n", w->why);
			continue;
		}
		if (w->why && !*w->why) {
			size_t i = 0;

			while (i < sizeof names / sizeof *names && names[i].nr != w->nr)
				i++;
			if (i < sizeof names / sizeof *names)
				printf("waits in %s()", names[i].name);
			else
				printf("waits in system call %ld", w->nr);
			puts(", which cannot be followed");
			continue;
		}
		printf("waits for %s", w->why ? w->why : w->verb);
		if (w->why && w->fd >= 0) {
			printf(" (descriptor %d, ", w->fd);
			put_name(stdout, w->name);
			putchar(')');
		}
		putchar('\n');
		for (int i = 0; i < n_edges; i++)
			if (edges[i].wait == j)
				show(edges[i].node, depth + 1 + (groups > 1));
	}
}

static int cannot(int pid, const char *why)
{
	fprintf(stderr, "waitsfor: %d: %s\n", pid, why);
	return 2;
}

int main(int argc, char **argv)
{
	char st[4096];
	int first = 0, err, pid, sure;

	if (argc == 2 && strcmp(argv[1], "--version") == 0)
		return puts("waitsfor " VERSION) < 0;
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: waitsfor PID\n"
		     "Shows which processes PID waits for: through pipes, children and file locks.\n"
		     "Example: waitsfor 1234\n"
		     "Exit status: 0 no deadlock found, 1 deadlock, 2 cannot tell.");
		return 0;
	}
	pid = argc == 2 ? parse_pid(argv[1]) : -1;
	if (pid < 0) {
		fputs("Usage: waitsfor PID\n", stderr);
		return 2;
	}
	if (read_proc(st, sizeof st, "/proc/%d/status", pid, 0) < 0)
		return cannot(pid, no_process(pid));
	if (faccessat(AT_FDCWD, "/proc/self/syscall", F_OK, 0) != 0)
		return cannot(pid, "this kernel has no /proc/PID/syscall");
	/* The number may be a thread; look at its whole process. */
	node_of((int)number(st, "Tgid", 10));
	err = visit(0);
	if (err)
		return cannot(pid, err == ENOENT || err == ESRCH ? "it has ended" :
			      "cannot look inside, root may look");
	/* Process 1 always exists. Without it, /proc hides others too. */
	hidden |= faccessat(AT_FDCWD, "/proc/1", F_OK, 0) != 0;
	/* visit() adds the processes it finds to the end of the list. */
	for (int i = 1; i < n_nodes; i++)
		visit(i);
	sure = spread(1) || !spread(0);
	show(0, 0);
	for (int i = 0; i < n_nodes && !full; i++) {
		if (nodes[i].free)
			continue;
		fputs(first++ ? ", " : sure ? "DEADLOCK: these wait only for each other: " :
		      "perhaps a deadlock, not everything could be read: ", stdout);
		put_process(nodes[i].pid);
	}
	if (first)
		putchar('\n');
	if (hidden)
		fputs("waitsfor: some processes could not be read and may belong here "
		      "too; root sees all\n", stderr);
	if (full)
		fputs("waitsfor: too many processes, the tree is not complete\n", stderr);
	return fflush(stdout) != 0 || !sure ? 2 : first > 0;
}

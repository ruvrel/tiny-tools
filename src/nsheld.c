/*
 * nsheld - which namespaces are alive although no process is in them?
 *
 * listns(), new in Linux 6.19, lists every namespace. Those that
 * no thread is in are printed, with what holds them: an open file, a bind mount
 * or another namespace.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "tiny.h"

#ifndef SYS_listns
#define SYS_listns 470		/* the same on every CPU */
#endif

/* From linux/nsfs.h, linux/fcntl.h and linux/exportfs.h of 6.19. */
#define GET_USERNS _IO(0xb7, 1)
#define GET_PARENT _IO(0xb7, 2)
#define GET_TYPE _IO(0xb7, 3)
#define NSFS_ROOT (-10003)
#define NSFS_HANDLE 0xf1
#define PID_NS_INIT_INO 0xEFFFFFFCU

struct request { uint32_t size, spare; uint64_t id; uint32_t type, spare2; uint64_t user_ns; };
struct handle { struct file_handle h; uint64_t id; uint32_t type, inum; };

struct ns {
	uint64_t id;
	ino_t ino, owner, parent;
	int type, used, looked;
};

static struct ns *list;
static size_t n_list;
static unsigned unread;

static const struct { int type; const char *name; } types[] = {
	{ 0x00000080, "time" }, { 0x00020000, "mnt" }, { 0x02000000, "cgroup" },
	{ 0x04000000, "uts" }, { 0x08000000, "ipc" }, { 0x10000000, "user" },
	{ 0x20000000, "pid" }, { 0x40000000, "net" },
};

static void die(const char *what)
{
	fprintf(stderr, "nsheld: %s\n", what);
	exit(2);
}

static const char *type_name(int type)
{
	for (size_t i = 0; i < sizeof types / sizeof *types; i++)
		if (types[i].type == type)
			return types[i].name;
	return "unknown";
}

static struct ns *by_ino(ino_t ino)
{
	for (size_t i = 0; i < n_list; i++)
		if (ino && list[i].ino == ino)
			return &list[i];
	return NULL;
}

/* The inode behind a descriptor that an ioctl returned. */
static ino_t related(int fd, unsigned long what)
{
	struct stat st = { .st_ino = 0 };
	int other = ioctl(fd, what);

	if (other >= 0) {
		if (fstat(other, &st) != 0)
			st.st_ino = 0;
		close(other);
	}
	return st.st_ino;
}

static void list_all(void)
{
	struct request r = { .size = sizeof r };
	uint64_t ids[256];
	long n;

	while ((n = syscall(SYS_listns, &r, ids, 256, 0)) > 0) {
		list = realloc(list, (n_list + (size_t)n) * sizeof *list);
		if (!list)
			die("out of memory");
		for (long i = 0; i < n; i++)
			list[n_list++] = (struct ns){ .id = ids[i] };
		r.id = ids[n - 1];
	}
	if (n < 0 && errno == ENOSYS)
		die("this kernel cannot list namespaces, it needs Linux 6.19 or newer");
	/* ENOENT: the last page ended exactly at the last namespace. */
	if (n < 0 && !(errno == ENOENT && n_list))
		die(strerror(errno));
}

static int open_ns(uint64_t id)
{
	struct handle h = { .h = { .handle_bytes = 16, .handle_type = NSFS_HANDLE }, .id = id };

	return open_by_handle_at(NSFS_ROOT, &h.h, O_RDONLY | O_CLOEXEC);
}

/* Open each one for its inode, which is the number that everybody shows. */
static void describe(void)
{
	size_t kept = 0;

	for (size_t i = 0; i < n_list; i++) {
		struct ns ns = list[i];
		int fd = open_ns(ns.id);
		struct stat st;

		if (fd < 0) {
			/* ESTALE: gone since it was listed. */
			unread += errno != ESTALE && errno != ENOENT;
			continue;
		}
		if (fstat(fd, &st) == 0) {
			ns.ino = st.st_ino;
			ns.type = ioctl(fd, GET_TYPE);
			ns.owner = related(fd, GET_USERNS);
			if (ns.type == 0x20000000 || ns.type == 0x10000000)
				ns.parent = related(fd, GET_PARENT);
			list[kept++] = ns;
		}
		close(fd);
	}
	n_list = kept;
}

/* Mark the namespaces that a thread is in, or that its children will be in. */
static void mark_used(void)
{
	static const char *const names[] = { "time", "time_for_children", "mnt", "cgroup", "uts",
		"ipc", "user", "pid", "pid_for_children", "net" };
	DIR *proc = opendir("/proc"), *tasks;
	struct dirent *p, *t;
	char path[128];

	if (!proc)
		die("cannot read /proc");
	while ((p = readdir(proc))) {
		int pid = parse_pid(p->d_name);

		if (pid < 0)
			continue;
		snprintf(path, sizeof path, "/proc/%d/task", pid);
		tasks = opendir(path);
		while (tasks && (t = readdir(tasks))) {
			if (*t->d_name == '.')
				continue;
			for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
				struct stat st;
				struct ns *ns;

				snprintf(path, sizeof path, "/proc/%d/task/%.12s/ns/%s", pid, t->d_name, names[i]);
				if (stat(path, &st) != 0) {
					if (errno == EACCES || errno == EPERM)
						die("needs root");
					continue;
				}
				if ((ns = by_ino(st.st_ino)))
					ns->used = 1;
			}
		}
		if (tasks)
			closedir(tasks);
	}
	closedir(proc);
}

/* The namespace in "net:[4026532001]", if it is the one we ask about. */
static int is_link(const char *text, const struct ns *ns)
{
	const char *p = strchr(text, '[');

	return p && strtoul(p + 1, NULL, 10) == ns->ino &&
		strncmp(text, type_name(ns->type), strlen(type_name(ns->type))) == 0;
}

static int fd_holders(int pid, const struct ns *ns)
{
	char path[40], text[PATH_MAX + 1];
	struct dirent *e;
	int found = 0;
	DIR *d;

	snprintf(path, sizeof path, "/proc/%d/fd", pid);
	d = opendir(path);
	while (d && (e = readdir(d))) {
		ssize_t n = readlinkat(dirfd(d), e->d_name, text, PATH_MAX);

		text[n > 0 ? n : 0] = '\0';
		if (*text == '/' || !is_link(text, ns))
			continue;
		printf("  held by %d ", pid);
		put_comm(stdout, pid);
		printf(", which has it open as descriptor %s\n", e->d_name);
		found = 1;
	}
	if (d)
		closedir(d);
	return found;
}

/* A bind mount: root is "net:[...]", the next field is the mount point. */
static int mount_holders(int pid, const struct ns *ns)
{
	char path[40], *line = NULL;
	size_t size = 0;
	int found = 0;
	FILE *f;

	snprintf(path, sizeof path, "/proc/%d/mountinfo", pid);
	f = fopen(path, "re");
	while (f && getline(&line, &size, f) > 0) {
		int root = 0, at = 0, end = 0;

		if (!strstr(line, " - nsfs ") ||
		    sscanf(line, "%*d %*d %*s %n%*s %n%*s%n", &root, &at, &end) < 0 || !end)
			continue;
		line[end] = '\0';
		if (!is_link(line + root, ns))
			continue;
		printf("  held by the mount ");
		put_name(stdout, line + at);
		printf(", seen by %d ", pid);
		put_comm(stdout, pid);
		putchar('\n');
		found = 1;
	}
	if (f)
		fclose(f);
	free(line);
	return found;
}

static int put_holders(const struct ns *ns)
{
	struct dirent *e;
	int found = 0;
	DIR *d = opendir("/proc");

	for (size_t i = 0; i < n_list; i++)
		list[i].looked = 0;
	while (d && (e = readdir(d))) {
		int pid = parse_pid(e->d_name);
		char path[40];
		struct stat st;
		struct ns *mnt;

		if (pid < 0)
			continue;
		found |= fd_holders(pid, ns);
		/* All processes of a mount namespace see the same mounts. */
		snprintf(path, sizeof path, "/proc/%d/ns/mnt", pid);
		mnt = stat(path, &st) == 0 ? by_ino(st.st_ino) : NULL;
		if (mnt && !mnt->looked) {
			mnt->looked = 1;
			found |= mount_holders(pid, ns);
		}
	}
	if (d)
		closedir(d);
	for (size_t i = 0; i < n_list; i++) {
		if (list[i].ino == ns->ino || (list[i].owner != ns->ino && list[i].parent != ns->ino))
			continue;
		printf("  held by the namespace %s:[%lu], which belongs to it\n",
		       type_name(list[i].type), (unsigned long)list[i].ino);
		found = 1;
	}
	return found;
}

int main(int argc, char **argv)
{
	struct stat st;
	int found = 0;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("nsheld " VERSION "");
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: nsheld\n"
		     "Lists namespaces that are alive without a process in them, and what holds them.\n"
		     "Example: nsheld\n"
		     "Needs Linux 6.19 or newer, and root outside of a container.\n"
		     "Exit status: 0 none, 1 some, 2 error.");
		return 0;
	}
	if (argc != 1) {
		fputs("Usage: nsheld\n", stderr);
		return 2;
	}
	list_all();
	/* In a container the kernel would only list our own, without an error. */
	if (stat("/proc/self/ns/pid", &st) != 0 || st.st_ino != PID_NS_INIT_INO)
		die("must run outside of a container, the kernel hides namespaces there");
	describe();
	if (!n_list || unread)
		die("needs root");
	mark_used();
	mark_used();	/* once more: a process may have started while we looked */

	for (size_t i = 0; i < n_list; i++) {
		int fd = list[i].used ? -1 : open_ns(list[i].id);

		if (fd < 0)	/* in use, or gone since it was listed */
			continue;
		close(fd);
		found = 1;
		printf("%s:[%lu] has no process\n", type_name(list[i].type), (unsigned long)list[i].ino);
		if (!put_holders(&list[i]))
			puts("  what holds it was not found");
	}
	if (!found)
		printf("all %zu namespaces have a process\n", n_list);
	return found;
}

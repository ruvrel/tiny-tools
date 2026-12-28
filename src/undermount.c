/*
 * undermount MOUNTPOINT - df says the disk is full, du does not find the files.
 *
 * Files that were in a directory before something was mounted on it still use
 * space, but cannot be seen. This makes a private copy of the mount below,
 * without what is mounted on it, and looks there. The copy is attached
 * nowhere, and the kernel drops it when this program ends.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "tiny.h"

#ifndef SYS_open_tree
#define SYS_open_tree 428	/* the same on every CPU */
#endif
#ifndef OPEN_TREE_CLONE
#define OPEN_TREE_CLONE 1
#endif

#define MAX_DEPTH 5000		/* each level needs a descriptor and some stack */

struct mount { int id, parent; char *where, *type; };
struct seen { dev_t dev; ino_t ino; };

static struct mount *mounts;
static size_t n_mounts;
static struct seen *seen;	/* hash table of files with several names */
static size_t seen_size, n_seen;
static unsigned long long files, dirs, bytes, unread;

static void die(const char *name, const char *what)
{
	fputs("undermount: ", stderr);
	put_name(stderr, name);
	fprintf(stderr, ": %s\n", what);
	exit(2);
}

static void *need(void *p)
{
	if (!p)
		die("error", "out of memory");
	return p;
}

/* mountinfo writes space, tab, newline and backslash as \ooo. */
static void decode(char *s)
{
	char *to = s;

	while (*s) {
		if (s[0] == '\\' && s[1] >= '0' && s[1] <= '3' && s[2] && s[3]) {
			*to++ = (char)((s[1] - '0') * 64 + (s[2] - '0') * 8 + s[3] - '0');
			s += 4;
		} else {
			*to++ = *s++;
		}
	}
	*to = '\0';
}

static void read_mounts(void)
{
	FILE *f = fopen("/proc/self/mountinfo", "re");
	char *line = NULL;
	size_t size = 0;

	if (!f)
		die("/proc/self/mountinfo", strerror(errno));
	while (getline(&line, &size, f) > 0) {
		struct mount m;
		char *dash = strstr(line, " - ");
		int at = 0, end = 0;

		if (!dash || sscanf(line, "%d %d %*s %*s %n%*s%n", &m.id, &m.parent, &at, &end) != 2 || !end)
			die("/proc/self/mountinfo", "unknown format");
		line[end] = '\0';
		dash[3 + strcspn(dash + 3, " ")] = '\0';
		m.where = need(strdup(line + at));
		m.type = need(strdup(dash + 3));
		decode(m.where);
		mounts = need(realloc(mounts, (n_mounts + 1) * sizeof *mounts));
		mounts[n_mounts++] = m;
	}
	fclose(f);
	free(line);
}

static struct mount *by_id(int id)
{
	for (size_t i = 0; i < n_mounts; i++)
		if (mounts[i].id == id)
			return &mounts[i];
	return NULL;
}

/* The number of the mount that an open file is on. */
static int mount_id(int fd)
{
	char path[40], line[256];
	int id = -1;
	FILE *f;

	snprintf(path, sizeof path, "/proc/self/fdinfo/%d", fd);
	f = fopen(path, "re");
	while (f && id < 0 && fgets(line, sizeof line, f))
		sscanf(line, "mnt_id: %d", &id);
	if (f)
		fclose(f);
	return id;
}

static size_t slot(const struct seen *table, size_t size, struct seen s)
{
	size_t i = (size_t)((s.ino * 0x9E3779B97F4A7C15ULL) ^ s.dev) & (size - 1);

	while (table[i].ino && (table[i].ino != s.ino || table[i].dev != s.dev))
		i = (i + 1) & (size - 1);
	return i;
}

/* 1 if this file was already counted under another name. */
static int counted(const struct stat *st)
{
	struct seen s = { st->st_dev, st->st_ino };
	size_t i;

	if (st->st_nlink < 2 || !st->st_ino)
		return 0;
	if (n_seen * 2 >= seen_size) {
		size_t size = seen_size ? seen_size * 2 : 256;
		struct seen *bigger = need(calloc(size, sizeof *bigger));

		for (i = 0; i < seen_size; i++)
			if (seen[i].ino)
				bigger[slot(bigger, size, seen[i])] = seen[i];
		free(seen);
		seen = bigger;
		seen_size = size;
	}
	i = slot(seen, seen_size, s);
	if (seen[i].ino)
		return 1;
	seen[i] = s;
	n_seen++;
	return 0;
}

static void walk(int dir, const char *name, int depth)
{
	const int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK;
	struct dirent *e;
	struct stat st;
	int fd = -1;
	DIR *d;

	if (depth < MAX_DEPTH) {
		/* Looking must not change the access time. */
		fd = openat(dir, name, flags | O_NOATIME);
		if (fd < 0 && errno == EPERM)
			fd = openat(dir, name, flags);
	} else {
		errno = ELOOP;
	}
	d = fd < 0 ? NULL : fdopendir(fd);
	if (!d) {
		if (fd >= 0)
			close(fd);
		unread += errno != ENOENT;
		return;
	}
	while (errno = 0, (e = readdir(d))) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		if (fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
			unread += errno != ENOENT;
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			dirs++;
			bytes += 512ULL * (unsigned long long)st.st_blocks;
			walk(fd, e->d_name, depth + 1);
		} else if (!counted(&st)) {
			files++;
			bytes += 512ULL * (unsigned long long)st.st_blocks;
		}
	}
	unread += errno != 0;
	closedir(d);
}

static void put_size(unsigned long long n)
{
	const char *unit = "KMGTPE";
	unsigned long long tenths = n * 10 / 1024;

	if (n < 1024) {
		printf("%llu bytes", n);
		return;
	}
	for (; tenths >= 10240 && unit[1]; unit++)
		tenths /= 1024;
	printf("%llu.%llu %ciB", tenths / 10, tenths % 10, *unit);
}

int main(int argc, char **argv)
{
	char *path, *base;
	struct mount *top, *m;
	struct rlimit files_limit;
	struct stat st;
	int fd, parent, tree, stacked = 1;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("undermount " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: undermount MOUNTPOINT\n"
		     "Shows how much is hidden in the directory under a mount. Needs root.\n"
		     "Example: undermount /mnt/backup\n"
		     "Exit status: 0 nothing is hidden, 1 something is hidden, 2 error.");
		return 0;
	}
	if (argc != 2 || *argv[1] == '-' || !*argv[1]) {
		fputs("Usage: undermount MOUNTPOINT\n", stderr);
		return 2;
	}
	path = realpath(argv[1], NULL);
	if (!path)
		die(argv[1], strerror(errno));
	if (strcmp(path, "/") == 0)
		die(path, "is the root, what is under it cannot be reached");
	fd = open(path, O_PATH | O_CLOEXEC);
	if (fd < 0)
		die(path, strerror(errno));

	/* Follow the mounts down from the one that is visible. */
	read_mounts();
	top = by_id(mount_id(fd));
	if (!top)
		die(path, "its mount is not in /proc/self/mountinfo");
	if (strcmp(top->where, path) != 0)
		die(path, "is not a mount point");
	for (m = top; by_id(m->parent) && by_id(m->parent) != m &&
	     strcmp(by_id(m->parent)->where, path) == 0; m = by_id(m->parent))
		stacked++;

	base = strrchr(path, '/');
	*base++ = '\0';
	parent = open(*path ? path : "/", O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (parent < 0)
		die(path, strerror(errno));
	if (mount_id(parent) != m->parent)
		die(base, "the mounts changed or are covered by another mount");

	tree = (int)syscall(SYS_open_tree, parent, "",
			    AT_EMPTY_PATH | OPEN_TREE_CLONE | O_CLOEXEC);
	if (tree < 0) {
		int err = errno;

		base[-1] = '/';
		die(path, err == EPERM ? "needs root" :
		    err == ENOSYS ? "needs Linux 5.2 or newer" :
		    err == EINVAL ? "the kernel refuses to copy the mount below (it is "
				    "unbindable, or belongs to another user namespace)" :
		    strerror(err));
	}
	if (fstatat(tree, base, &st, AT_SYMLINK_NOFOLLOW) != 0)
		die(base, strerror(errno));

	if (getrlimit(RLIMIT_NOFILE, &files_limit) == 0) {
		files_limit.rlim_cur = files_limit.rlim_max;
		setrlimit(RLIMIT_NOFILE, &files_limit);
	}
	if (S_ISDIR(st.st_mode)) {
		walk(tree, base, 0);
	} else {	/* a file can be mounted on a file */
		bytes = 512ULL * (unsigned long long)st.st_blocks;
		files = st.st_size > 0;
	}

	base[-1] = '/';
	put_name(stdout, path);
	if (files || dirs) {
		fputs(": ", stdout);
		put_size(bytes);
		printf(" in %llu file%s and %llu director%s hidden under the ", files,
		       files == 1 ? "" : "s", dirs, dirs == 1 ? "y" : "ies");
	} else {
		printf(": nothing %shidden under the ", unread ? "readable " : "");
	}
	put_name(stdout, m->type);
	puts(" mount");
	if (stacked > 1)
		printf("note: %d mounts are stacked here. This is about the directory "
		       "under all of them; what the lower mounts hold is not shown.\n", stacked);
	if (unread) {
		fflush(stdout);
		fprintf(stderr, "undermount: %llu directories or files could not be read, "
			"so there may be more\n", unread);
		return 2;
	}
	return files || dirs;
}

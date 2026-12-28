/*
 * stillon DEVICE - "device is busy", but it is mounted nowhere?
 *
 * A mount namespace, such as that of a container or a service, can still have
 * the device mounted when yours does not. Looks once into each of them.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include "tiny.h"

#define PID_NS_INIT_INO 0xEFFFFFFCU	/* include/linux/proc_ns.h */

static dev_t device;
static char dev_name[256];	/* as in /sys/class/block */
static char btrfs[PATH_MAX];	/* directory with all devices of its btrfs */
static ino_t *seen, own;	/* mount namespaces */
static size_t n_seen;
static unsigned found, unread;

static void die(const char *name, const char *what)
{
	fputs("stillon: ", stderr);
	put_name(stderr, name);
	fprintf(stderr, ": %s\n", what);
	exit(2);
}

/* The name in /sys of a block device, or 0. */
static int sys_name(dev_t dev, char *name, size_t size)
{
	char path[64], target[PATH_MAX];
	ssize_t n;

	snprintf(path, sizeof path, "/sys/dev/block/%u:%u", major(dev), minor(dev));
	n = readlink(path, target, sizeof target - 1);
	if (n <= 0)
		return 0;
	target[n] = '\0';
	snprintf(name, size, "%.255s", strrchr(target, '/') ? strrchr(target, '/') + 1 : target);
	return 1;
}

/* Is this the device, or a partition of it? */
static int is_it(dev_t dev)
{
	char name[256], path[600];

	if (dev == device)
		return 1;
	if (!major(dev) || !sys_name(dev, name, sizeof name))
		return 0;
	snprintf(path, sizeof path, "/sys/class/block/%s/%s/partition", dev_name, name);
	return access(path, F_OK) == 0;
}

/*
 * btrfs shows a number of its own instead of that of the device, and names only
 * one of its devices. /sys/fs/btrfs/UUID/devices has all of them.
 */
static void find_btrfs(void)
{
	DIR *d = opendir("/sys/fs/btrfs");
	struct dirent *e;

	while (d && (e = readdir(d))) {
		char path[PATH_MAX];

		snprintf(path, sizeof path, "/sys/fs/btrfs/%s/devices/%s", e->d_name, dev_name);
		if (*e->d_name != '.' && access(path, F_OK) == 0)
			snprintf(btrfs, sizeof btrfs, "/sys/fs/btrfs/%s/devices", e->d_name);
	}
	if (d)
		closedir(d);
}

static int is_source(const char *source)
{
	char name[256], path[PATH_MAX + 300];
	struct stat st;

	if (*source != '/' || stat(source, &st) != 0 || !S_ISBLK(st.st_mode))
		return 0;
	if (is_it(st.st_rdev))
		return 1;
	if (!*btrfs || !sys_name(st.st_rdev, name, sizeof name))
		return 0;
	snprintf(path, sizeof path, "%s/%s", btrfs, name);
	return access(path, F_OK) == 0;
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

/* 0 if the list could not be read, because the thread has just ended. */
static int look(int pid, const char *dir, ino_t ns)
{
	char path[300], *text = NULL;
	size_t size = 0;
	int lines = 0;
	FILE *f;

	snprintf(path, sizeof path, "%s/mountinfo", dir);
	f = fopen(path, "re");
	while (f && getline(&text, &size, f) > 0) {
		char *dash = strstr(text, " - "), *source;
		unsigned maj, min;
		int at = 0, end = 0;

		lines++;
		if (!dash || sscanf(text, "%*d %*d %u:%u %*s %n%*s%n", &maj, &min, &at, &end) != 2 ||
		    !end)
			die("mountinfo", "unknown format");
		text[end] = '\0';
		source = dash + 3 + strcspn(dash + 3, " ");
		source += *source == ' ';
		source[strcspn(source, " \n")] = '\0';
		decode(source);
		if (!is_it(makedev(maj, min)) && (maj || !is_source(source)))
			continue;
		found++;
		decode(text + at);
		put_name(stdout, text + at);
		printf(" in %s mnt:[%lu], seen by %d ", ns == own ? "your own namespace" : "namespace",
		       (unsigned long)ns, pid);
		put_comm(stdout, pid);
		putchar('\n');
	}
	if (f)
		fclose(f);
	free(text);
	return lines > 0;
}

/* 0 if there is no permission. */
static int thread(int pid, const char *dir)
{
	char path[300];
	struct stat st;

	snprintf(path, sizeof path, "%s/ns/mnt", dir);
	if (stat(path, &st) != 0)
		return errno != EACCES && errno != EPERM;
	for (size_t i = 0; i < n_seen; i++)
		if (seen[i] == st.st_ino)
			return 1;
	if (!look(pid, dir, st.st_ino))
		return 1;
	seen = realloc(seen, (n_seen + 1) * sizeof *seen);
	if (!seen)
		die("error", "out of memory");
	seen[n_seen++] = st.st_ino;
	return 1;
}

static void process(int pid)
{
	char path[64];
	struct dirent *e;
	int denied = 0;
	DIR *d;

	/* A thread can have a mount namespace of its own. */
	snprintf(path, sizeof path, "/proc/%d/task", pid);
	d = opendir(path);
	while (d && (e = readdir(d))) {
		char dir[280];

		if (*e->d_name == '.')
			continue;
		snprintf(dir, sizeof dir, "/proc/%d/task/%.12s", pid, e->d_name);
		denied |= !thread(pid, dir);
	}
	if (d)
		closedir(d);
	unread += (unsigned)denied;
}

/* LVM, encryption and RAID keep a device busy without mounting it. */
static void put_holders(void)
{
	char path[300];
	struct dirent *e;
	DIR *d;

	snprintf(path, sizeof path, "/sys/class/block/%s/holders", dev_name);
	d = opendir(path);
	while (d && (e = readdir(d)))
		if (*e->d_name != '.') {
			fputs("note: it is a part of ", stdout);
			put_name(stdout, e->d_name);
			fputs(", ask for that device too\n", stdout);
		}
	if (d)
		closedir(d);
}

int main(int argc, char **argv)
{
	const char *blind = NULL;
	struct dirent *e;
	struct stat st;
	DIR *d;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("stillon " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: stillon DEVICE\n"
		     "Shows where DEVICE or a partition of it is mounted, in every mount namespace\n"
		     "(containers, services). Needs root to see all of them.\n"
		     "Example: stillon /dev/sdb1\n"
		     "Exit status: 0 mounted nowhere, 1 mounted, 2 error or not everything was seen.");
		return 0;
	}
	if (argc != 2 || *argv[1] == '-') {
		fputs("Usage: stillon DEVICE\n", stderr);
		return 2;
	}
	if (stat(argv[1], &st) != 0)
		die(argv[1], strerror(errno));
	if (!S_ISBLK(st.st_mode))
		die(argv[1], "is not a block device");
	device = st.st_rdev;
	if (!sys_name(device, dev_name, sizeof dev_name))
		die(argv[1], "is not in /sys/dev/block");
	find_btrfs();

	if (stat("/proc/self/ns/mnt", &st) != 0)
		die("/proc/self/ns/mnt", strerror(errno));
	own = st.st_ino;
	d = opendir("/proc");
	if (!d)
		die("/proc", strerror(errno));
	/* Our own namespace first, so that it is always read. */
	process(getpid());
	while ((e = readdir(d)))
		if (parse_pid(e->d_name) > 0)
			process(parse_pid(e->d_name));
	closedir(d);

	if (!found) {
		put_name(stdout, argv[1]);
		printf(": not mounted in %zu namespace%s\n", n_seen, n_seen == 1 ? "" : "s");
	}
	put_holders();
	fflush(stdout);

	/* What could we have missed? Then "mounted nowhere" would be a guess. */
	if (stat("/proc/self/ns/pid", &st) != 0 || st.st_ino != PID_NS_INIT_INO)
		blind = "this is a container, processes outside of it were not seen";
	else if (access("/proc/1", F_OK) != 0)
		blind = "/proc hides processes from you; root can see them";
	else if (*btrfs && !found)
		blind = "it belongs to a btrfs in use, but the mount was not found";
	if (blind)
		fprintf(stderr, "stillon: %s\n", blind);
	if (unread) {
		fprintf(stderr, "stillon: could not read %u process%s, so there may be more%s\n",
			unread, unread == 1 ? "" : "es", geteuid() ? "; root can" : "");
	}
	return found ? 1 : unread || blind ? 2 : 0;
}

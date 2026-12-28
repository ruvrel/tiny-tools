/*
 * sigwhy PID - why do Ctrl-C and kill do nothing?
 *
 * Decodes the signal masks of /proc/PID/status and says in one sentence what
 * INT and TERM do. Sends nothing.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include "tiny.h"

#define PF_KTHREAD 0x00200000	/* include/linux/sched.h */
#define BIT(sig) (1ULL << ((sig) - 1))
#define INT 2
#define TERM 15

/* What is known about all threads that still run. */
static struct {
	int threads, uninterruptible, stopped, traced, tracer, init;
	uint64_t blocked_all, blocked_some, ignored, caught, pending;
} all = { .blocked_all = ~0ULL };

static const char *line(const char *status, const char *key)
{
	const char *p = strstr(status, key);

	return p ? p + strlen(key) : "";
}

static uint64_t mask(const char *status, const char *key)
{
	return strtoull(line(status, key), NULL, 16);
}

static int read_text(char *buf, size_t size, const char *path)
{
	FILE *f = fopen(path, "re");
	size_t n = f ? fread(buf, 1, size - 1, f) : 0;

	if (f)
		fclose(f);
	buf[n] = '\0';
	return n > 0;
}

/* 0 if the thread has ended. */
static int add_thread(const char *tid)
{
	char path[64], text[8192];
	const char *ns;
	uint64_t blocked;
	char state;

	snprintf(path, sizeof path, "task/%.12s/status", tid);
	if (!read_text(text, sizeof text, path) || !strstr(text, "\nSigCgt:"))
		return 0;
	state = *line(text, "\nState:\t");
	if (state == 'Z' || state == 'X')
		return 0;
	all.threads++;
	all.uninterruptible += state == 'D';
	all.stopped += state == 'T';
	all.traced += state == 't';
	if (atoi(line(text, "\nTracerPid:")) > 0)
		all.tracer = atoi(line(text, "\nTracerPid:"));
	blocked = mask(text, "\nSigBlk:");
	all.blocked_all &= blocked;
	all.blocked_some |= blocked;
	all.ignored = mask(text, "\nSigIgn:");
	all.caught = mask(text, "\nSigCgt:");
	all.pending |= mask(text, "\nSigPnd:") | mask(text, "\nShdPnd:");
	/* The last number is the PID in the innermost namespace. */
	ns = line(text, "\nNStgid:");
	for (; *ns && *ns != '\n'; ns++)
		if (*ns == '\t')
			all.init = strtol(ns, NULL, 10) == 1;
	return 1;
}

enum { ENDS, CAUGHT, IGNORED, BLOCKED, DROPPED };

static int effect(int sig)
{
	if (all.ignored & BIT(sig))
		return IGNORED;
	if (all.blocked_all & BIT(sig))
		return BLOCKED;
	if (all.caught & BIT(sig))
		return CAUGHT;
	/* The kernel protects process 1 of every PID namespace. */
	return all.init ? DROPPED : ENDS;
}

static void put_effect(const char *who, int many, int what)
{
	const char *is = many ? "are" : "is";

	printf("%s ", who);
	if (what == ENDS)
		printf("would end it.");
	else if (what == CAUGHT)
		printf("%s caught: the program decides what to do.", is);
	else if (what == IGNORED)
		printf("%s ignored.", is);
	else if (what == BLOCKED)
		printf("%s blocked and wait%s until the program unblocks %s.", is,
		       many ? "" : "s", many ? "them" : "it");
	else
		printf("%s dropped: it is process 1 of its PID namespace and has no handler.", is);
}

static void put_mask(const char *title, uint64_t m)
{
	char buf[16];

	if (!m)
		return;
	fputs(title, stdout);
	for (int sig = 1; sig <= 64; sig++) {
		int last = sig;

		if (!(m & BIT(sig)))
			continue;
		printf(" %s", sig_name(sig, buf));
		/* Real-time signals often come as a long row. */
		while (sig >= 34 && last < 64 && m & BIT(last + 1))
			last++;
		if (last > sig + 1) {
			printf("..%s", sig_name(last, buf));
			sig = last;
		}
	}
	putchar('\n');
}

/* A paused container: its processes look like sleeping ones. */
static int frozen(void)
{
	static const char *const roots[] = { "/sys/fs/cgroup", "/sys/fs/cgroup/unified" };
	char path[4500], text[4096], *p;

	read_text(text, sizeof text, "cgroup");
	p = strncmp(text, "0::", 3) == 0 ? text : strstr(text, "\n0::");
	if (!p)
		return 0;
	p = strstr(p, "0::") + 3;
	p[strcspn(p, "\n")] = '\0';
	for (int i = 0; i < 2; i++) {
		char events[256];

		snprintf(path, sizeof path, "%s%s/cgroup.events", roots[i], p);
		if (read_text(events, sizeof events, path))
			return strstr(events, "frozen 1") != NULL;
	}
	return 0;
}

int main(int argc, char **argv)
{
	int pid = argc == 2 ? parse_pid(argv[1]) : -1, bad, ctrl_c, term;
	int parent = 0, group = 0, tty = 0, foreground = 0;
	unsigned flags = 0;
	char path[32], stat[1024], state = 0, *p;
	struct dirent *e;
	DIR *d;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("sigwhy " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: sigwhy PID\n"
		     "Says what Ctrl-C (INT) and kill (TERM) do to process PID, and lists the signals\n"
		     "it blocks, ignores and catches. Sends nothing.\n"
		     "Example: sigwhy 1234\n"
		     "Exit status: 0 INT and TERM reach the program, 1 something is in the way, 2 error.");
		return 0;
	}
	if (pid < 0) {
		fputs("Usage: sigwhy PID\n", stderr);
		return 2;
	}
	/*
	 * This directory stays with one process: if it ends and the number is
	 * used again, reading fails instead of giving a mixture.
	 */
	snprintf(path, sizeof path, "/proc/%d", pid);
	if (chdir(path) != 0) {
		fprintf(stderr, "sigwhy: %d: %s\n", pid, no_process(pid));
		return 2;
	}
	d = opendir("task");
	while (d && (e = readdir(d)))
		if (*e->d_name != '.')
			add_thread(e->d_name);
	if (d)
		closedir(d);
	/* Last: if it can be read, the process was there all the time. */
	if (read_text(stat, sizeof stat, "stat") && (p = strrchr(stat, ')')))
		sscanf(p + 1, " %c %d %d %*d %d %d %u", &state, &parent, &group, &tty,
		       &foreground, &flags);
	if (!state) {
		fprintf(stderr, "sigwhy: %d: no such process\n", pid);
		return 2;
	}

	printf("%d ", pid);
	put_comm(stdout, pid);
	printf(": ");
	if (!all.threads) {
		printf("it has already ended, no signal does anything. Its parent %d ", parent);
		put_comm(stdout, parent);
		puts(" has not collected it yet.");
		return 1;
	}
	if (flags & PF_KTHREAD) {
		puts("it is a thread of the kernel, signals do not end it.");
		return 1;
	}
	ctrl_c = effect(INT);
	term = effect(TERM);
	if (ctrl_c == term) {
		put_effect("Ctrl-C (INT) and kill (TERM)", 1, term);
	} else {
		put_effect("Ctrl-C (INT)", 0, ctrl_c);
		putchar(' ');
		put_effect("kill (TERM)", 0, term);
	}
	putchar('\n');
	bad = ctrl_c >= IGNORED || term >= IGNORED;

	if (all.uninterruptible) {
		bad = 1;
		printf("%d of %d threads wait%s inside the kernel (state D), often for a disk or a "
		       "network file system. Until that ends, signals wait, often even KILL.\n",
		       all.uninterruptible, all.threads, all.uninterruptible == 1 ? "s" : "");
	}
	if (all.stopped) {
		bad = 1;
		puts("It is stopped (state T): signals other than KILL wait until it gets CONT.");
	}
	if (frozen()) {
		bad = 1;
		puts("Its control group is frozen (a paused container?): signals other than KILL wait.");
	}
	if (all.tracer) {
		bad |= all.traced > 0;
		printf("It is traced by %d ", all.tracer);
		put_comm(stdout, all.tracer);
		puts(all.traced ? " and stopped by it: signals other than KILL wait." :
		     ", which sees each signal first and may drop it.");
	}
	/* The terminal sends INT only to the group in the foreground. */
	if (!tty)
		puts("It has no terminal, so Ctrl-C cannot reach it.");
	else if (group != foreground)
		puts("It is in the background of its terminal, so Ctrl-C does not reach it.");

	put_mask("sent, but not delivered yet:", all.pending);
	put_mask("blocked:", all.blocked_all);
	put_mask("blocked in some threads only:", all.blocked_some & ~all.blocked_all);
	put_mask("ignored:", all.ignored);
	put_mask("caught:", all.caught);
	return bad;
}

/* tiny.h - the few helpers that more than one tool needs. */
#ifndef TINY_H
#define TINY_H

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

/* Length of the valid UTF-8 character at s, or 0. */
static inline int utf8_len(const unsigned char *s)
{
	int n = s[0] >= 0xf0 && s[0] <= 0xf4 ? 4 :
		s[0] >= 0xe0 && s[0] <= 0xef ? 3 :
		s[0] >= 0xc2 && s[0] <= 0xdf ? 2 : 0;

	for (int i = 1; i < n; i++)
		if ((s[i] & 0xc0) != 0x80)
			return 0;
	return n;
}

/*
 * Print a name that somebody else chose. Control characters could move the
 * cursor or fake a line of output, so they are shown as \xNN. That includes
 * U+0080 to U+009F, which some terminals obey too.
 */
static inline void put_name(FILE *f, const char *name)
{
	const unsigned char *s = (const unsigned char *)name;

	while (*s) {
		int n = utf8_len(s);

		if (n && !(n == 2 && s[0] == 0xc2 && s[1] < 0xa0)) {
			fwrite(s, 1, (size_t)n, f);
			s += n;
			continue;
		}
		if (*s < 0x20 || *s >= 0x7f || *s == '\\') {
			fputs("\\x", f);
			fputc("0123456789abcdef"[*s >> 4], f);
			fputc("0123456789abcdef"[*s & 15], f);
		} else {
			fputc(*s, f);
		}
		s++;
	}
}

/* A PID in plain digits, or -1. */
static inline int parse_pid(const char *s)
{
	char *end;
	unsigned long n;

	if (*s < '0' || *s > '9')
		return -1;
	errno = 0;
	n = strtoul(s, &end, 10);
	return *end || errno || n < 1 || n > INT_MAX ? -1 : (int)n;
}

/*
 * Why is there no /proc/PID? The mount option hidepid hides the processes of
 * others, and that must not be reported as "no such process". Signal 0 only
 * asks, it sends nothing.
 */
static inline const char *no_process(int pid)
{
	return kill(pid, 0) == 0 || errno == EPERM ?
		"it exists, but /proc hides it from you; root can see it" : "no such process";
}

/* The name of a process, without its arguments: those may hold secrets. */
static inline void put_comm(FILE *out, int pid)
{
	char path[32], name[64];
	size_t n = 0;
	FILE *f;

	snprintf(path, sizeof path, "/proc/%d/comm", pid);
	f = fopen(path, "re");
	if (f) {
		n = fread(name, 1, sizeof name - 1, f);
		fclose(f);
	}
	name[n ? n - 1 : 0] = '\0';	/* ends with a newline */
	put_name(out, n ? name : "?");
}

/* "TERM" for 15. The numbers are the same on x86_64 and arm64. */
static inline const char *sig_name(int n, char buf[16])
{
	static const char names[32][7] = {
		"0", "HUP", "INT", "QUIT", "ILL", "TRAP", "ABRT", "BUS", "FPE", "KILL",
		"USR1", "SEGV", "USR2", "PIPE", "ALRM", "TERM", "STKFLT", "CHLD", "CONT",
		"STOP", "TSTP", "TTIN", "TTOU", "URG", "XCPU", "XFSZ", "VTALRM", "PROF",
		"WINCH", "IO", "PWR", "SYS"
	};

	if (n >= 0 && n < 32)
		return names[n];
	/* As kill -l counts them. The C library keeps 32 and 33 for itself. */
	if (n < 34)
		snprintf(buf, 16, "%d", n & 63);
	else if (n == 34)
		return "RTMIN";
	else
		snprintf(buf, 16, "RTMIN+%d", (n - 34) & 31);
	return buf;
}

#endif

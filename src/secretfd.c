/*
 * secretfd COMMAND... - give a program a secret without argv, the environment
 * or a file on the disk.
 *
 * The secret is read from standard input into a file that exists only in memory
 * and cannot be changed any more. COMMAND finds its name in SECRET_FILE.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "tiny.h"

#ifndef MFD_NOEXEC_SEAL
#define MFD_NOEXEC_SEAL 8U	/* Linux 6.3 */
#endif

#define OWN_ERROR 125
#define MAX_SECRET 65536

static char secret[MAX_SECRET + 1];	/* one more, to notice "too large" */

static int fail(const char *what, int err)
{
	explicit_bzero(secret, sizeof secret);
	fprintf(stderr, "secretfd: %s%s%s\n", what, err ? ": " : "", err ? strerror(err) : "");
	return OWN_ERROR;
}

int main(int argc, char **argv)
{
	size_t len = 0, done = 0;
	char path[40];
	ssize_t n;
	int fd, low, null;

	if (argc == 2 && strcmp(argv[1], "--version") == 0) {
		puts("secretfd " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(argv[1], "--help") == 0) {
		puts("Usage: secretfd COMMAND [ARGUMENT]... < SECRET\n"
		     "Runs COMMAND with the secret in a memory file, named in SECRET_FILE.\n"
		     "Example: secretfd sh -c 'mydb --password-file \"$SECRET_FILE\"' < db.secret\n"
		     "Helps only programs that read the secret from a file. Bytes stay as they are,\n"
		     "also a newline at the end. Children of COMMAND inherit the file, and root or\n"
		     "your own user can still read it.\n"
		     "Exit status: that of COMMAND; 125 secretfd failed, 126 not executable,\n"
		     "127 not found.");
		return 0;
	}
	if (argc < 2 || *argv[1] == '-') {
		fputs("Usage: secretfd COMMAND [ARGUMENT]... < SECRET\n", stderr);
		return OWN_ERROR;
	}
	if (isatty(0))
		return fail("standard input is a terminal, the secret would be visible", 0);

	/* No core dump and no debugger while the secret is in our memory. */
	prctl(PR_SET_DUMPABLE, 0);

	while (len < sizeof secret) {
		n = read(0, secret + len, sizeof secret - len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return fail("cannot read standard input", errno);
		if (n == 0)
			break;
		len += (size_t)n;
	}
	if (len == 0)
		return fail("the secret is empty", 0);
	if (len > MAX_SECRET)
		return fail("the secret is larger than 65536 bytes", 0);

	low = memfd_create("secret", MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL);
	if (low < 0 && errno == EINVAL)
		low = memfd_create("secret", MFD_ALLOW_SEALING);
	if (low < 0)
		return fail("cannot make a memory file", errno);
	/* Never 0, 1 or 2, even if we were started with those closed. */
	fd = fcntl(low, F_DUPFD, 3);
	if (fd < 0)
		return fail("cannot make a memory file", errno);
	close(low);
	while (done < len) {
		n = write(fd, secret + done, len - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return fail("cannot write the memory file", errno);
		done += (size_t)n;
	}
	explicit_bzero(secret, sizeof secret);
	if (lseek(fd, 0, SEEK_SET) != 0 || fchmod(fd, 0400) != 0 ||
	    fcntl(fd, F_ADD_SEALS, F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE) != 0)
		return fail("cannot seal the memory file", errno);

	/* If standard input was a file, COMMAND could read the secret there. */
	null = open("/dev/null", O_RDONLY);
	if (null < 0 || dup2(null, 0) < 0)
		return fail("cannot open /dev/null", errno);
	if (null > 2)
		close(null);

	snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
	if (setenv("SECRET_FILE", path, 1) != 0)
		return fail("cannot set SECRET_FILE", errno);
	execvp(argv[1], argv + 1);
	low = errno;
	fputs("secretfd: ", stderr);
	put_name(stderr, argv[1]);
	fprintf(stderr, ": %s\n", strerror(low));
	return low == ENOENT ? 127 : 126;
}

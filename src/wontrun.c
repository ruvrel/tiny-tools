/*
 * wontrun FILE - the file is there, why will it not run?
 *
 * Follows the same steps as execve(2) in the kernel (fs/exec.c,
 * fs/binfmt_script.c, fs/binfmt_elf.c, fs/binfmt_misc.c) without starting
 * anything, and stops at the first step that would fail.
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
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "tiny.h"

#define HEAD 256		/* BINPRM_BUF_SIZE: all the kernel looks at */
#define MISC "/proc/sys/fs/binfmt_misc/"
#define AGAIN "copy or download it again"

/* The ELF header of wontrun itself says which programs are native here. */
extern const ElfW(Ehdr) __ehdr_start __attribute__((visibility("hidden")));

static const char *file;	/* what the user asked about */
static int is32, dynamic, skipped;	/* worth a note when nothing is wrong */
static int envs;		/* how often env was followed */

static const char INTERPRETER[] = "interpreter", LOADER[] = "loader";

static int check(const char *path, const char *role, int depth);

/* Print text; "@" stands for a name that somebody else chose. */
static void say(const char *text, const char *name)
{
	for (; *text; text++)
		if (*text == '@')
			put_name(stdout, name);
		else
			putchar(*text);
	putchar('\n');
}

/*
 * Print the reason and the fix, one line each. role is NULL for the file
 * itself, or says what path is to it: INTERPRETER or LOADER.
 */
static int bad(const char *path, const char *role, const char *name,
	       const char *reason, const char *fix)
{
	put_name(stdout, file);
	fputs(": ", stdout);
	if (role) {
		fputs("its ", stdout);
		fputs(role, stdout);
		putchar(' ');
		put_name(stdout, path);
		putchar(' ');
	}
	say(reason, name);
	fputs("fix: ", stdout);
	say(fix, name);
	return 1;
}

static int unknown(const char *path, const char *what)
{
	int err = errno;

	fputs("wontrun: ", stderr);
	put_name(stderr, path);
	fputs(what, stderr);
	fputs(strerror(err), stderr);
	fputc('\n', stderr);
	return 2;
}

/* A name that can be pasted into a shell as it is, or the word FILE. */
static const char *paste(const char *path)
{
	for (const char *p = path; *p; p++)
		if (!(*p >= '+' && *p <= ':') && !(*p >= '@' && *p <= 'Z') &&
		    !(*p >= 'a' && *p <= 'z') && *p != '_')
			return "FILE";
	return *path == '-' ? "FILE" : path;
}

/* pread() that does not stop half way. Returns the bytes read or -1. */
static ssize_t read_at(int fd, void *buf, size_t len, uint64_t off)
{
	size_t got = 0;
	ssize_t n;

	if (off > INT64_MAX - len)
		return 0;
	while (got < len) {
		n = pread(fd, (char *)buf + got, len - got, (off_t)(off + got));
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0)
			return -1;
		if (n == 0)
			break;
		got += (size_t)n;
	}
	return (ssize_t)got;
}

/* ---- binfmt_misc: other formats the system was told how to run ---- */

static int digit(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* Turn hex text into bytes in place. Returns how many. */
static int unhex(char *s)
{
	int n = 0;

	while (n < HEAD && digit(s[2 * n]) >= 0 && digit(s[2 * n + 1]) >= 0) {
		s[n] = (char)(digit(s[2 * n]) << 4 | digit(s[2 * n + 1]));
		n++;
	}
	return n;
}

static char *after(char *line, const char *word)
{
	size_t len = strlen(word);

	return strncmp(line, word, len) == 0 ? line + len : NULL;
}

/*
 * Does the rule in this file match? Then copy its interpreter, or leave interp
 * empty if the kernel already holds it open (flag F).
 */
static int misc_rule(int dir, const char *rule, const char *path,
		     const char *head, char *interp)
{
	char buf[PATH_MAX + 2048], *line, *next, *v;
	char *magic = NULL, *mask = NULL, *program = NULL;
	const char *dot = strrchr(path, '.');
	int fd = openat(dir, rule, O_RDONLY | O_CLOEXEC);
	int on = 0, held = 0, len = 0, masked = 0, off = 0, match = 0;
	ssize_t n;

	if (fd < 0)
		return 0;
	n = read_at(fd, buf, sizeof buf - 1, 0);
	close(fd);
	if (n <= 0)
		return 0;
	buf[n] = '\0';
	for (line = buf; *line; line = next) {
		next = line + strcspn(line, "\n");
		if (*next)
			*next++ = '\0';
		if (after(line, "enabled"))
			on = 1;
		else if ((v = after(line, "interpreter ")))
			program = v;
		else if ((v = after(line, "flags: ")))
			held = strchr(v, 'F') != NULL;
		else if ((v = after(line, "extension .")))
			match = dot && strcmp(dot + 1, v) == 0;
		else if ((v = after(line, "offset ")))
			off = atoi(v);
		else if ((v = after(line, "magic ")))
			len = unhex(magic = v);
		else if ((v = after(line, "mask ")))
			masked = unhex(mask = v);
	}
	if (magic && off >= 0 && off + len <= HEAD) {
		match = 1;
		for (int i = 0; i < len; i++)
			if ((head[off + i] ^ magic[i]) & (i < masked ? mask[i] : 0xff))
				match = 0;
	}
	if (!on || !match || !program || strlen(program) >= PATH_MAX)
		return 0;
	strcpy(interp, held ? "" : program);
	return 1;
}

/* 1 = a rule matches, 0 = none does, -1 = the rules cannot be seen. */
static int misc_match(const char *path, const char *head, char *interp)
{
	struct dirent *e;
	int found = 0;
	DIR *d;

	/* Without "status" it is only the empty place for the mount. */
	if (faccessat(AT_FDCWD, MISC "status", F_OK, 0) != 0 || !(d = opendir(MISC)))
		return -1;
	while (!found && (e = readdir(d)))
		found = misc_rule(dirfd(d), e->d_name, path, head, interp);
	closedir(d);
	return found;
}

/* ---- scripts ---- */

static char *skip_blanks(char *s) { return s + strspn(s, " \t"); }
static char *skip_word(char *s) { return s + strcspn(s, " \t"); }

/* "#!/usr/bin/env NAME": env looks for NAME in PATH and starts it. */
static int check_env(const char *path, const char *role, char *arg)
{
	const char *dirs = getenv("PATH"), *dir;
	char full[PATH_MAX], *v = after(arg, "-S");
	size_t len, need = strlen(arg);
	struct stat st;

	arg = skip_blanks(v ? v : arg);
	/* Options, variables and quotes: only env itself can read those. */
	if (!*arg || *arg == '-' || strpbrk(arg, "=\"'\\$")) {
		skipped = 1;
		return 0;
	}
	if (v)
		*skip_word(arg) = '\0';
	else if (*skip_word(arg))
		return bad(path, role, arg, "line 1 makes env look for one program "
			   "with the whole name \"@\"", "write env -S @ in line 1");
	if (++envs > 9)
		return bad(path, role, arg, "starts \"@\" again and again through env",
			   "name the real interpreter in line 1");
	if (strchr(arg, '/'))
		return check(arg, INTERPRETER, 1);
	if (!dirs)
		dirs = "/bin:/usr/bin";
	for (;; dirs++) {
		len = strcspn(dirs, ":");
		dir = dirs;
		dirs += len;
		if (len + need + 3 < sizeof full) {
			memcpy(full, dir, len);
			/* An empty entry in PATH means the current directory. */
			if (!len)
				full[len++] = '.';
			full[len] = '/';
			strcpy(full + len + 1, arg);
			if (stat(full, &st) == 0 && S_ISREG(st.st_mode) &&
			    faccessat(AT_FDCWD, full, X_OK, AT_EACCESS) == 0)
				return check(full, INTERPRETER, 1);
		}
		if (!*dirs)
			break;
	}
	return bad(path, role, arg, "needs \"@\", and your PATH has no such program",
		   "install \"@\", or change line 1");
}

/* head holds HEAD bytes and a final NUL. */
static int check_script(const char *path, const char *role, char *head, int depth)
{
	char *end = memchr(head, '\n', HEAD), *name = skip_blanks(head + 2), *arg, *base;
	int rc;

	if (end)
		*end = '\0';
	else
		head[HEAD - 1] = '\0';
	end = head + strlen(head);
	arg = skip_word(name);
	/* The kernel may cut the argument of a long line, never the interpreter. */
	if (end == head + HEAD - 1 && arg == end)
		return bad(path, role, "", "has a #! line that is too long: the kernel "
			   "reads only 255 bytes", "use a shorter path to the interpreter");
	if (end[-1] == '\r')
		return bad(path, role, paste(path), "has Windows line ends, so line 1 asks "
			   "for a program whose name ends in CR", "sed -i 's/\\r$//' @");
	if (!*name)
		return bad(path, role, "", "has a #! line without an interpreter",
			   "name one, for example #!/bin/sh");
	while (end[-1] == ' ' || end[-1] == '\t')
		*--end = '\0';
	if (*arg) {
		*arg++ = '\0';
		arg = skip_blanks(arg);
	}
	rc = check(name, INTERPRETER, depth + 1);
	base = strrchr(name, '/');
	if (rc == 0 && base && strcmp(base, "/env") == 0)
		rc = check_env(path, role, arg);
	return rc;
}

/* ---- ELF programs ---- */

static const char *cpu_name(unsigned machine)
{
	return machine == EM_386 ? "x86 32-bit" : machine == EM_X86_64 ? "x86_64" :
		machine == EM_ARM ? "ARM 32-bit" : machine == EM_AARCH64 ? "arm64" :
		machine == EM_RISCV ? "RISC-V" : "another CPU";
}

static int cut_off(const char *path, const char *role)
{
	return bad(path, role, "", "is cut off: a part of it is missing", AGAIN);
}

static int no_loader(const char *path, const char *role, const char *loader)
{
	const char *fix = "get a build for this system, or a static one";

	if (strstr(loader, "/ld-musl"))
		fix = "it was built for musl (Alpine); install musl, or get a glibc or static build";
	else if (strstr(loader, "/ld-linux"))
		fix = is32 ? "install 32-bit glibc (libc6:i386 on Debian, glibc.i686 on Fedora)" :
			"it was built for glibc (Debian, Fedora); get a musl or static build";
	return bad(path, role, loader, "needs the loader @, which is missing here", fix);
}

static int check_elf(const char *path, const char *role, int fd,
		     const char *head, uint64_t size, int depth, int misc)
{
	const ElfW(Ehdr) *own = &__ehdr_start;
	int is64 = head[EI_CLASS] == ELFCLASS64, compat, native;
	unsigned type, machine, phnum, phsize;
	union { Elf32_Ehdr h32; Elf64_Ehdr h64; } h;
	uint64_t phoff, entry;
	char loader[PATH_MAX] = "";
	struct utsname un;

	if (size < (is64 ? sizeof h.h64 : sizeof h.h32))
		return cut_off(path, role);
	memcpy(&h, head, sizeof h);
	/* Both classes keep e_type and e_machine in the same place. */
	type = h.h32.e_type;
	machine = h.h32.e_machine;
	uname(&un);
	native = machine == own->e_machine && head[EI_CLASS] == own->e_ident[EI_CLASS];
	/* wontrun may itself be a 32-bit program on a 64-bit kernel. */
	if ((own->e_machine == EM_386 && machine == EM_X86_64) ||
	    (own->e_machine == EM_ARM && machine == EM_AARCH64))
		native = strstr(un.machine, "64") != NULL;
	compat = (own->e_machine == EM_X86_64 && !is64 &&
		  (machine == EM_386 || machine == EM_X86_64)) ||
		(own->e_machine == EM_AARCH64 && machine == EM_ARM);
	/* The kernel ignores EI_DATA. In a file for the other byte order the
	 * CPU number is reversed, so it does not match either. */
	if (!(native || compat)) {
		bad(path, role, cpu_name(machine), "is built for @, not for this machine",
		    misc ? "get the right build (wontrun cannot see here "
		    "if there is an emulator)" : "get the right build");
		fputs("this machine: ", stdout);
		say("@", un.machine);
		return 1;
	}
	if (compat)
		is32 = 1;
	if (type != ET_EXEC && type != ET_DYN)
		return bad(path, role, "", type == ET_REL ? "is an object file, not a "
			   "finished program" : "is an ELF file, but not a program",
			   type == ET_REL ? "link it first, for example with cc" :
			   "name the program itself");

	phoff = is64 ? h.h64.e_phoff : h.h32.e_phoff;
	phnum = is64 ? h.h64.e_phnum : h.h32.e_phnum;
	phsize = is64 ? h.h64.e_phentsize : h.h32.e_phentsize;
	entry = is64 ? h.h64.e_entry : h.h32.e_entry;
	if (!phnum || phsize != (is64 ? sizeof(Elf64_Phdr) : sizeof(Elf32_Phdr)))
		return bad(path, role, "", "is damaged", AGAIN);
	for (unsigned i = 0; i < phnum; i++) {
		union { Elf32_Phdr p32; Elf64_Phdr p64; } p;
		ssize_t n = read_at(fd, &p, phsize, phoff + (uint64_t)i * phsize);
		uint64_t off, len;

		if (n < 0)
			return unknown(path, ": cannot read it: ");
		if ((size_t)n < phsize)
			return cut_off(path, role);
		off = is64 ? p.p64.p_offset : p.p32.p_offset;
		len = is64 ? p.p64.p_filesz : p.p32.p_filesz;
		/* p_type comes first in both classes. */
		type = p.p32.p_type;
		if ((type == PT_LOAD || type == PT_INTERP) && len &&
		    (off > size || len > size - off))
			return cut_off(path, role);
		if (type != PT_INTERP || *loader)
			continue;
		if (len < 2 || len > sizeof loader ||
		    read_at(fd, loader, len, off) != (ssize_t)len || loader[len - 1])
			return bad(path, role, "", "is damaged", AGAIN);
	}
	/* The kernel does not look for the loader of a loader. */
	if (role == LOADER)
		return 0;
	if (!*loader)
		return entry ? 0 : bad(path, role, "", "is a shared library, not a program",
				       "run the program that uses it");
	dynamic = 1;
	if (faccessat(AT_FDCWD, loader, F_OK, 0) != 0 && errno == ENOENT)
		return no_loader(path, role, loader);
	return check(loader, LOADER, depth);
}

/* ---- the steps of execve() ---- */

static int no_path(const char *path, const char *role)
{
	char target[PATH_MAX];
	ssize_t n;

	if (errno == EACCES)
		return bad(path, role, "", "is in a directory that you may not enter",
			   "get the x permission on every directory of the path");
	if (errno == ELOOP)
		return bad(path, role, "", "is a link that leads back to itself",
			   "make the link again");
	if (errno != ENOENT && errno != ENOTDIR)
		return unknown(path, ": cannot look at it: ");
	n = readlink(path, target, sizeof target - 1);
	if (n > 0) {
		target[n] = '\0';
		return bad(path, role, target, "is a link to @, which is missing",
			   "restore @, or make the link again");
	}
	if (role)
		return bad(path, role, path, "is missing", "install @, or change line 1");
	return bad(path, role, "", "there is no such file", "check the name and the directory");
}

static int check(const char *path, const char *role, int depth)
{
	char head[HEAD + 1] = "", interp[PATH_MAX];
	struct statvfs fs;
	struct stat st;
	int fd, rc, misc;
	ssize_t n;

	if (depth > 5)
		return bad(path, role, "", "is one interpreter too many: the kernel follows "
			   "only five", "name the last interpreter in line 1");
	if (stat(path, &st) != 0)
		return no_path(path, role);
	if (!S_ISREG(st.st_mode))
		return bad(path, role, "", S_ISDIR(st.st_mode) ? "is a directory" :
			   "is not a regular file", "name the program itself");
	if (!(st.st_mode & 0111))
		return bad(path, role, paste(path), "has no execute permission", "chmod +x @");
	if (statvfs(path, &fs) == 0 && fs.f_flag & ST_NOEXEC)
		return bad(path, role, "", "is on a file system mounted with noexec",
			   "copy it to another file system");
	if (faccessat(AT_FDCWD, path, X_OK, AT_EACCESS) != 0)
		return errno != EACCES ? unknown(path, ": cannot check the permission: ") :
			bad(path, role, "", "has execute permission, but not for you",
			    "ask its owner, or use an account that may");

	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return unknown(path, ": cannot look inside: ");
	n = read_at(fd, head, HEAD, 0);
	misc = role == LOADER ? 0 : misc_match(path, head, interp);
	if (n < 0)
		rc = unknown(path, ": cannot read it: ");
	else if (n == 0)
		rc = bad(path, role, "", "is empty", AGAIN);
	else if (misc == 1)
		rc = *interp ? check(interp, INTERPRETER, depth + 1) : 0;
	else if (after(head, ELFMAG))
		rc = check_elf(path, role, fd, head, (uint64_t)st.st_size, depth, misc);
	else if (role == LOADER)
		rc = bad(path, role, "", "is damaged", AGAIN);
	else if (after(head, "#!"))
		rc = check_script(path, role, head, depth);
	else if (after(head, "\xef\xbb\xbf#!"))
		rc = bad(path, role, paste(path), "has three invisible bytes (a UTF-8 BOM) "
			 "before the #!", "LC_ALL=C sed -i '1s/^...//' @");
	else if (after(head, "MZ"))
		rc = bad(path, role, "", "is a Windows program",
			 "get the Linux build");
	else
		rc = bad(path, role, "", "has no #! line and is not a Linux program, so "
			 "only a shell can start it",
			 "if it is a script, begin line 1 with #!/bin/sh or its interpreter");
	close(fd);
	return rc;
}

int main(int argc, char **argv)
{
	const char *opt = argc > 1 ? argv[1] : "";
	int rc;

	if (argc == 2 && strcmp(opt, "--version") == 0) {
		puts("wontrun " VERSION);
		return 0;
	}
	if (argc == 2 && strcmp(opt, "--help") == 0) {
		puts("Usage: wontrun FILE\n"
		     "Says why FILE will not run, and how to fix it. Starts nothing.\n"
		     "Example: wontrun ./install.sh\n"
		     "Exit status: 0 nothing wrong found, 1 problem found, 2 cannot tell.");
		return 0;
	}
	file = argv[argc - 1];
	if (argc != (strcmp(opt, "--") == 0 ? 3 : 2) || !*file || (argc == 2 && *file == '-')) {
		fputs("Usage: wontrun FILE\n", stderr);
		return 2;
	}
	rc = check(file, NULL, 0);
	if (rc == 0) {
		say("@: nothing wrong found, it should start", file);
		if (!strchr(file, '/'))
			say("note: a shell looks for it in PATH; from here, call it ./@", file);
		if (is32)
			puts("note: it is 32-bit; wontrun cannot see if this kernel runs that");
		if (skipped)
			puts("note: the options of env in line 1 were not checked");
		if (dynamic)
			puts("note: its shared libraries were not checked; ldd does that");
	}
	return fflush(stdout) == 0 ? rc : 2;
}

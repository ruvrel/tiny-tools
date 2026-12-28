/*
 * grow MODE FILE - opens files as MODE says after a line comes on stdin. Writes
 * "ready" to stdout before that and "finished" after it.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

static void *stay(void *x) { (void)x; for (;;) sleep(100); }
static int finished(void) { return write(1, "finished\n", 9) == 9 ? 0 : 3; }

int main(int argc, char **argv)
{
	const char *mode = argv[1];
	char c, name[4200];
	int p[2];

	if (argc != 3)
		return 2;
	alarm(120);
	if (strcmp(mode, "name") == 0)
		prctl(PR_SET_NAME, "x\033[1m\ny");
	if (strcmp(mode, "shrink") == 0)
		for (int i = 10; i < 20; i++)
			dup2(open(argv[2], O_RDONLY), i);
	if (write(1, "ready\n", 6) != 6 || read(0, &c, 1) != 1)
		return 3;
	if (strcmp(mode, "file") == 0) {
		for (int i = 0; i < 5; i++)
			if (open(argv[2], O_RDONLY) < 0) return 3;
	} else if (strcmp(mode, "kinds") == 0) {
		for (int i = 0; i < 4; i++)
			if (socket(AF_UNIX, SOCK_STREAM, 0) < 0) return 3;
		for (int i = 0; i < 3; i++)
			if (eventfd(0, 0) < 0) return 3;
		if (pipe(p)) return 3;
	} else if (strcmp(mode, "many") == 0) {
		for (int i = 0; i < 30; i++) {
			snprintf(name, sizeof name, "%s.%d", argv[2], i);
			if (open(name, O_CREAT | O_RDWR, 0600) < 0) return 3;
		}
	} else if (strcmp(mode, "shrink") == 0) {
		for (int i = 10; i < 20; i++)
			close(i);
	} else if (strcmp(mode, "quit") == 0) {
		return finished();
	} else if (strcmp(mode, "leader") == 0) {	/* only a thread is left */
		pthread_t t;
		pthread_create(&t, NULL, stay, NULL);
		finished();
		pthread_exit(NULL);
	} else if (strcmp(mode, "busy") == 0) {
		for (;;) { int fd = open(argv[2], O_RDONLY); close(fd); }
	}
	if (finished())
		return 3;
	for (;;)
		sleep(100);
}

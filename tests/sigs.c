/* sigs MODE - a process with a known signal state. Writes "ready". */
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>

static void handler(int s) { (void)s; }
static void block(int s) { sigset_t m; sigemptyset(&m); sigaddset(&m, s); pthread_sigmask(SIG_BLOCK, &m, NULL); }
static volatile int blocked;
static void *blocker(void *x) { block(SIGUSR1); block(SIGTERM); blocked = 1; for (;;) pause(); return x; }
static void *plain(void *x) { for (;;) pause(); return x; }

int main(int argc, char **argv)
{
	const char *mode = argc > 1 ? argv[1] : "";
	pthread_t t;
	pid_t p;

	alarm(120);
	signal(SIGINT, SIG_DFL);	/* a shell starts background jobs with INT ignored */
	signal(SIGQUIT, SIG_DFL);
	signal(SIGPIPE, SIG_DFL);	/* and services often start with PIPE ignored */
#define IS(x) (strcmp(mode, x) == 0)
	if (IS("ignore")) { signal(SIGINT, SIG_IGN); signal(SIGTERM, SIG_IGN); }
	if (IS("mixed")) { signal(SIGINT, SIG_IGN); block(SIGTERM); raise(SIGTERM); signal(37, handler); }
	if (IS("catch")) { signal(SIGINT, handler); signal(SIGTERM, handler); }
	if (IS("one")) { pthread_create(&t, NULL, blocker, NULL); while (!blocked) usleep(1000); }
	if (IS("all")) { block(SIGTERM); pthread_create(&t, NULL, blocker, NULL); while (!blocked) usleep(1000); }
	if (IS("leader")) { block(SIGTERM); pthread_create(&t, NULL, plain, NULL); }
	if (IS("name")) prctl(PR_SET_NAME, "x\033[1m\ny");
	if (IS("zombie") || IS("traced")) {
		p = fork();
		if (p == 0) {
			prctl(PR_SET_PDEATHSIG, SIGKILL);
			if (IS("zombie")) _exit(0);
			ptrace(PTRACE_TRACEME, 0, 0, 0);
			raise(SIGSTOP);
			pause();
		}
		if (IS("traced")) waitpid(p, NULL, WUNTRACED);
		printf("%d\n", (int)p);
	}
	if (IS("vfork")) {	/* the parent waits in state D until the child ends */
		printf("ready\n"); fflush(stdout);
		p = vfork();
		if (p == 0) { prctl(PR_SET_PDEATHSIG, SIGKILL); sleep(20); _exit(0); }
	}
	printf("ready\n");
	fflush(stdout);
	if (IS("stop")) raise(SIGSTOP);
	if (IS("leader")) pthread_exit(NULL);
	for (;;)
		pause();
}

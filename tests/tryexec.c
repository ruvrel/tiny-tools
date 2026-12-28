/* tryexec FILE - execve FILE for real and print why the kernel refused. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc != 2)
		return 99;
	execv(argv[1], argv + 1);
	printf("refused: %s\n", strerror(errno));
	return 98;
}

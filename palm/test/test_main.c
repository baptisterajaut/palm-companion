/* Host test runner. Each test_*.c file exposes one function, called from main().
 * Usage: host-tests <path to protocol/vectors.txt> */
#include "check.h"

int check_run = 0;
int check_failed = 0;

void test_proto(const char *vectors);
void test_session(void);

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: %s <vectors.txt>\n", argv[0]);
		return 2;
	}
	test_proto(argv[1]);
	test_session();
	printf("%d checks, %d failed\n", check_run, check_failed);
	return check_failed ? 1 : 0;
}

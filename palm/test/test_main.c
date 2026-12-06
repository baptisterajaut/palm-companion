/* Host test runner. Each test_*.c file exposes one function, called from main(). */
#include "check.h"

int check_run = 0;
int check_failed = 0;

static void test_smoke(void)
{
	/* Placeholder until phase 2 brings the protocol core and its vectors. */
	CHECK(1 + 1 == 2);
}

int main(void)
{
	test_smoke();
	printf("%d checks, %d failed\n", check_run, check_failed);
	return check_failed ? 1 : 0;
}

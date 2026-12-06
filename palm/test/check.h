/* Minimal host test harness: CHECK records a failure and keeps going. */
#ifndef CHECK_H
#define CHECK_H

#include <stdio.h>

extern int check_run;
extern int check_failed;

#define CHECK(cond) do { \
	check_run++; \
	if (!(cond)) { \
		check_failed++; \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
	} \
} while (0)

#endif

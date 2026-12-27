#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <limits.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

#define HC_UNUSED __attribute__((unused))

static HC_UNUSED _Noreturn void hc_panic(const char *msg)
{
	fflush(stdout);
	fprintf(stderr, "hermit: %s\n", msg);
	abort();
}

static HC_UNUSED void *hc_alloc(size_t size)
{
	void *p = malloc(size ? size : 1);
	if (!p) {
		hc_panic("out of memory");
	}
	return p;
}

static HC_UNUSED void hermit_assert(int cond)
{
	if (!cond) {
		fputs("assertion failed\n", stderr);
		exit(1);
	}
}

static int hc_argc;
static char **hc_argv;

static HC_UNUSED uintptr_t hc_process_argc(void)
{
	return (uintptr_t)hc_argc;
}

static HC_UNUSED void hc_process_exit(int32_t code)
{
	fflush(NULL);
	exit(code);
}

#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>

extern void hm__fail_assert(void);
extern int32_t hm__fail_div(int32_t a, int32_t b);

static jmp_buf panic_env;
static const char *last_panic;

_Noreturn void hermit_panic(const char *msg)
{
	last_panic = msg;
	longjmp(panic_env, 1);
}

int main(void)
{
	if (setjmp(panic_env) == 0) {
		hm__fail_assert();
		return 1;
	}
	printf("panic1=%s\n", last_panic);

	if (setjmp(panic_env) == 0) {
		(void)hm__fail_div(10, 0);
		return 1;
	}
	printf("panic2=%s\n", last_panic);
	return 0;
}

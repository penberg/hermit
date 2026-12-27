#include <stdint.h>
#include <stdio.h>

extern uint64_t hm__kcompute(void *arena, uintptr_t arena_len);

static uint8_t kernel_arena[4096];

int main(void)
{
	/* sum(1^2..10^2) = 385, plus len("boot") = 4 => 389 */
	uint64_t res = hm__kcompute(kernel_arena, sizeof(kernel_arena));
	if (res != 389) {
		fprintf(stderr, "unexpected result: %llu\n", (unsigned long long)res);
		return 1;
	}
	puts("freestanding kernel ok");
	return 0;
}

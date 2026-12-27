#include <stdint.h>

extern uint64_t hm__kmain(uint64_t seed);

void kstart(void)
{
	volatile uint64_t v = hm__kmain(41);
	(void)v;
	for (;;) {
	}
}

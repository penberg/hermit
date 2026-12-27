#ifndef FREESTANDING_HW_H
#define FREESTANDING_HW_H

#if !defined(__STDC_HOSTED__) || __STDC_HOSTED__ != 0
#error "freestanding_hw.h requires -ffreestanding (__STDC_HOSTED__ == 0)"
#endif

#include <stdint.h>

#define HW_MAGIC 0x1BADB002

typedef struct hw_boot_info {
	uint32_t magic;
	uint32_t flags;
} hw_boot_info_t;

static inline uint32_t hw_checksum(hw_boot_info_t info)
{
	return info.magic ^ info.flags;
}

#endif

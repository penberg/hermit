#ifndef C_ABI_TEST_H
#define C_ABI_TEST_H

#include <stddef.h>
#include <stdint.h>

/* xv6-style on-disk, hardware, and binary structs with inline fixed-size arrays. */
struct xv6_dinode {
	uint16_t kind;
	uint16_t major;
	uint16_t minor;
	uint16_t nlink;
	uint32_t size;
	uint32_t addrs[13];
};

struct xv6_dirent {
	uint16_t inum;
	char name[14];
};

struct xv6_ioapic {
	uint32_t reg;
	uint32_t pad[3];
	uint32_t data;
};

struct mat_holder {
	int m[2][3];
};

typedef uint32_t vec4_t[4];

struct uses_vec4 {
	vec4_t v;
};

extern unsigned char c_normalmap[256];
extern struct xv6_dirent c_dir_table[4];

size_t c_sizeof_dinode(void);
size_t c_offsetof_dinode_addrs(void);
size_t c_sizeof_dirent(void);
size_t c_offsetof_dirent_name(void);
size_t c_sizeof_ioapic(void);
size_t c_offsetof_ioapic_data(void);

int c_check_dinode_bytes(const void *raw);
int c_check_dirent_bytes(const void *raw);
int c_sum_dirent_name(const struct xv6_dirent *de);
void c_fill_ioapic(struct xv6_ioapic *io, uint32_t reg, uint32_t data);

#endif

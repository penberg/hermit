#include "c_abi_test.h"

#include <stddef.h>
#include <string.h>

unsigned char c_normalmap[256] = {
	[0] = 0,
	[1] = 27,
	[2] = '1',
	[3] = '2',
	[255] = 0xAA,
};

struct xv6_dirent c_dir_table[4] = {
	{ .inum = 1, .name = "." },
	{ .inum = 2, .name = "init" },
	{ .inum = 3, .name = "sh" },
	{ .inum = 4, .name = "console" },
};

size_t c_sizeof_dinode(void) { return sizeof(struct xv6_dinode); }
size_t c_offsetof_dinode_addrs(void) { return offsetof(struct xv6_dinode, addrs); }
size_t c_sizeof_dirent(void) { return sizeof(struct xv6_dirent); }
size_t c_offsetof_dirent_name(void) { return offsetof(struct xv6_dirent, name); }
size_t c_sizeof_ioapic(void) { return sizeof(struct xv6_ioapic); }
size_t c_offsetof_ioapic_data(void) { return offsetof(struct xv6_ioapic, data); }

int c_check_dinode_bytes(const void *raw)
{
	const struct xv6_dinode *d = (const struct xv6_dinode *)raw;
	if (d->kind != 2 || d->major != 1 || d->minor != 3 || d->nlink != 4 || d->size != 4096) {
		return 0;
	}
	for (uint32_t i = 0; i < 13; i++) {
		if (d->addrs[i] != 100 + i) {
			return 0;
		}
	}
	return 1;
}

int c_check_dirent_bytes(const void *raw)
{
	const struct xv6_dirent *de = (const struct xv6_dirent *)raw;
	return de->inum == 42 && strcmp(de->name, "README") == 0;
}

int c_sum_dirent_name(const struct xv6_dirent *de)
{
	int s = 0;
	for (int i = 0; i < 14; i++) {
		s += (unsigned char)de->name[i];
	}
	return s;
}

void c_fill_ioapic(struct xv6_ioapic *io, uint32_t reg, uint32_t data)
{
	io->reg = reg;
	io->pad[0] = 0;
	io->pad[1] = 0;
	io->pad[2] = 0;
	io->data = data;
}

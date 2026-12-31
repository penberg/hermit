/*
 * Standalone zero-libc Linux runtime for Hermit (`x86_64-linux`, `aarch64-linux`).
 *
 * Compiled with `-ffreestanding -nostdlib -fno-builtin` so pure Hermit binaries
 * (including `hermit` itself) link into static, zero-dependency ELFs without a
 * C library, CRT startup objects, or target sysroot.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern void hm_main(void);

static int hermit_argc;
static char **hermit_argv;
static char **hermit_envp;

/* ---- Linux syscall numbers and ABI constants ---- */

#define AT_FDCWD (-100)

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_CREAT 0100
#define O_TRUNC 01000

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define F_SETFD 2
#define FD_CLOEXEC 1

#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_PRIVATE 0x02
#define MAP_ANONYMOUS 0x20

#define SIGPIPE 13
#define SIGCHLD 17

#define EPERM 1
#define ENOENT 2
#define EINTR 4
#define EBADF 9
#define EACCES 13
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENAMETOOLONG 36

#if defined(__x86_64__)
#define SYS_read 0
#define SYS_write 1
#define SYS_close 3
#define SYS_lseek 8
#define SYS_mmap 9
#define SYS_munmap 11
#define SYS_rt_sigaction 13
#define SYS_clone 56
#define SYS_execve 59
#define SYS_wait4 61
#define SYS_fcntl 72
#define SYS_exit_group 231
#define SYS_openat 257
#define SYS_readlinkat 267
#define SYS_faccessat 269
#define SYS_dup3 292
#define SYS_pipe2 293

static inline long sys_call6(long n, long a1, long a2, long a3,
                             long a4, long a5, long a6) {
  long ret;
  register long r10 __asm__("r10") = a4;
  register long r8 __asm__("r8") = a5;
  register long r9 __asm__("r9") = a6;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(n), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8), "r"(r9)
                   : "rcx", "r11", "memory");
  return ret;
}

#elif defined(__aarch64__)
#define SYS_dup3 24
#define SYS_fcntl 25
#define SYS_faccessat 48
#define SYS_openat 56
#define SYS_close 57
#define SYS_pipe2 59
#define SYS_lseek 62
#define SYS_read 63
#define SYS_write 64
#define SYS_readlinkat 78
#define SYS_exit_group 94
#define SYS_rt_sigaction 134
#define SYS_munmap 215
#define SYS_clone 220
#define SYS_execve 221
#define SYS_mmap 222
#define SYS_wait4 260

static inline long sys_call6(long n, long a1, long a2, long a3,
                             long a4, long a5, long a6) {
  register long x8 __asm__("x8") = n;
  register long x0 __asm__("x0") = a1;
  register long x1 __asm__("x1") = a2;
  register long x2 __asm__("x2") = a3;
  register long x3 __asm__("x3") = a4;
  register long x4 __asm__("x4") = a5;
  register long x5 __asm__("x5") = a6;
  __asm__ volatile("svc #0"
                   : "+r"(x0)
                   : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                   : "memory");
  return x0;
}

#else
#error "hermit_rt_linux.c supports x86_64 and aarch64 Linux"
#endif

static inline long sys_call1(long n, long a1) {
  return sys_call6(n, a1, 0, 0, 0, 0, 0);
}

static inline long sys_call2(long n, long a1, long a2) {
  return sys_call6(n, a1, a2, 0, 0, 0, 0);
}

static inline long sys_call3(long n, long a1, long a2, long a3) {
  return sys_call6(n, a1, a2, a3, 0, 0, 0);
}

static inline long sys_call4(long n, long a1, long a2, long a3, long a4) {
  return sys_call6(n, a1, a2, a3, a4, 0, 0);
}

static inline long sys_call5(long n, long a1, long a2, long a3, long a4, long a5) {
  return sys_call6(n, a1, a2, a3, a4, a5, 0);
}

/* ---- Freestanding memory/string primitives ---- */

void *memcpy(void *dst, const void *src, size_t n) {
  uint8_t *d = (uint8_t *)dst;
  const uint8_t *s = (const uint8_t *)src;
  for (size_t i = 0; i < n; i++) {
    d[i] = s[i];
  }
  return dst;
}

void *memmove(void *dst, const void *src, size_t n) {
  uint8_t *d = (uint8_t *)dst;
  const uint8_t *s = (const uint8_t *)src;
  if (d < s) {
    for (size_t i = 0; i < n; i++) {
      d[i] = s[i];
    }
  } else if (d > s) {
    for (size_t i = n; i > 0; i--) {
      d[i - 1] = s[i - 1];
    }
  }
  return dst;
}

void *memset(void *dst, int c, size_t n) {
  uint8_t *d = (uint8_t *)dst;
  uint8_t b = (uint8_t)c;
  for (size_t i = 0; i < n; i++) {
    d[i] = b;
  }
  return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
  const uint8_t *pa = (const uint8_t *)a;
  const uint8_t *pb = (const uint8_t *)b;
  for (size_t i = 0; i < n; i++) {
    if (pa[i] != pb[i]) {
      return (int)pa[i] - (int)pb[i];
    }
  }
  return 0;
}

static size_t rt_strlen(const char *s) {
  size_t n = 0;
  while (s[n] != '\0') {
    n++;
  }
  return n;
}

static bool rt_has_nul(const void *ptr, size_t len) {
  const uint8_t *p = (const uint8_t *)ptr;
  for (size_t i = 0; i < len; i++) {
    if (p[i] == 0) {
      return true;
    }
  }
  return false;
}

static void rt_write_all(int fd, const void *buf, size_t len) {
  const uint8_t *p = (const uint8_t *)buf;
  size_t rem = len;
  while (rem > 0) {
    long n = sys_call3(SYS_write, fd, (long)p, (long)rem);
    if (n < 0) {
      if (n == -EINTR) {
        continue;
      }
      break;
    }
    if (n == 0) {
      break;
    }
    p += (size_t)n;
    rem -= (size_t)n;
  }
}

static _Noreturn void rt_exit_raw(int code) {
  sys_call1(SYS_exit_group, code);
  for (;;) {
#if defined(__x86_64__)
    __asm__ volatile("ud2");
#else
    __asm__ volatile("brk #0");
#endif
  }
}

/* ---- Segregated slab + mmap allocator ---- */

/*
 * Every returned user pointer is preceded immediately by an `alloc_hdr`
 * storing the underlying slot/mapping base and either a slab class index
 * (0..NUM_SLAB_CLASSES-1) or `LARGE_FLAG | map_len`. This lets `hermit_free`
 * release any allocation in O(1) without needing the original alignment.
 */
#define NUM_SLAB_CLASSES 8
#define SLAB_CHUNK_SIZE 65536UL
#define PAGE_SIZE 4096UL
#define LARGE_FLAG (1ULL << 63)

typedef struct {
  void *raw;
  uint64_t info;
} alloc_hdr;

typedef struct free_node {
  struct free_node *next;
} free_node;

/* Slot sizes: 32, 64, 128, 256, 512, 1024, 2048, 4096 bytes. */
static free_node *slab_free_lists[NUM_SLAB_CLASSES];

static size_t slab_slot_size(unsigned cls) {
  return (size_t)32 << cls;
}

static int slab_class_for(size_t total) {
  for (unsigned cls = 0; cls < NUM_SLAB_CLASSES; cls++) {
    if (total <= slab_slot_size(cls)) {
      return (int)cls;
    }
  }
  return -1;
}

static void *rt_mmap_anon(size_t len) {
  long r = sys_call6(SYS_mmap, 0, (long)len, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (r < 0 && r >= -4095) {
    return NULL;
  }
  return (void *)r;
}

static size_t rt_align_up(size_t v, size_t a) {
  size_t mask = a - 1;
  if (v > SIZE_MAX - mask) {
    return 0;
  }
  return (v + mask) & ~mask;
}

static void *slab_pop(unsigned cls) {
  free_node *head = slab_free_lists[cls];
  if (!head) {
    uint8_t *chunk = (uint8_t *)rt_mmap_anon(SLAB_CHUNK_SIZE);
    if (!chunk) {
      return NULL;
    }
    size_t step = slab_slot_size(cls);
    size_t count = SLAB_CHUNK_SIZE / step;
    for (size_t i = 0; i < count; i++) {
      free_node *node = (free_node *)(chunk + i * step);
      node->next = head;
      head = node;
    }
  }
  slab_free_lists[cls] = head->next;
  return (void *)head;
}

void *hermit_alloc(size_t size, size_t align) {
  if (align == 0 || (align & (align - 1)) != 0) {
    return NULL;
  }
  size_t req = size == 0 ? 1 : size;
  size_t extra = sizeof(alloc_hdr) + (align > 16 ? (align - 1) : 0);
  if (req > SIZE_MAX - extra) {
    return NULL;
  }
  size_t total = req + extra;
  int cls = slab_class_for(total);
  if (cls >= 0) {
    uint8_t *raw = (uint8_t *)slab_pop((unsigned)cls);
    if (!raw) {
      return NULL;
    }
    uintptr_t u = (uintptr_t)(raw + sizeof(alloc_hdr));
    if (align > 16) {
      u = (u + (align - 1)) & ~(uintptr_t)(align - 1);
    }
    alloc_hdr *hdr = ((alloc_hdr *)u) - 1;
    hdr->raw = raw;
    hdr->info = (uint64_t)cls;
    return (void *)u;
  }

  size_t map_len = rt_align_up(total, PAGE_SIZE);
  if (map_len == 0 || (map_len & LARGE_FLAG) != 0) {
    return NULL;
  }
  uint8_t *raw = (uint8_t *)rt_mmap_anon(map_len);
  if (!raw) {
    return NULL;
  }
  uintptr_t u = (uintptr_t)(raw + sizeof(alloc_hdr));
  if (align > 16) {
    u = (u + (align - 1)) & ~(uintptr_t)(align - 1);
  }
  alloc_hdr *hdr = ((alloc_hdr *)u) - 1;
  hdr->raw = raw;
  hdr->info = LARGE_FLAG | (uint64_t)map_len;
  return (void *)u;
}

void hermit_free(void *ptr, size_t size, size_t align) {
  (void)size;
  (void)align;
  if (!ptr) {
    return;
  }
  alloc_hdr *hdr = ((alloc_hdr *)ptr) - 1;
  void *raw = hdr->raw;
  uint64_t info = hdr->info;
  if ((info & LARGE_FLAG) != 0) {
    size_t map_len = (size_t)(info & ~LARGE_FLAG);
    sys_call2(SYS_munmap, (long)raw, (long)map_len);
    return;
  }
  unsigned cls = (unsigned)info;
  if (cls < NUM_SLAB_CLASSES) {
    free_node *node = (free_node *)raw;
    node->next = slab_free_lists[cls];
    slab_free_lists[cls] = node;
  }
}

void *hermit_realloc(void *ptr, size_t old_size, size_t new_size, size_t align) {
  if (align == 0 || (align & (align - 1)) != 0) {
    return NULL;
  }
  if (!ptr) {
    return hermit_alloc(new_size, align);
  }
  alloc_hdr *hdr = ((alloc_hdr *)ptr) - 1;
  uintptr_t u = (uintptr_t)ptr;
  if ((u & (align - 1)) == 0) {
    uint8_t *raw = (uint8_t *)hdr->raw;
    size_t cap;
    if ((hdr->info & LARGE_FLAG) != 0) {
      size_t map_len = (size_t)(hdr->info & ~LARGE_FLAG);
      cap = (size_t)((raw + map_len) - (uint8_t *)ptr);
      if (new_size <= cap && (new_size * 4 >= map_len || map_len <= SLAB_CHUNK_SIZE)) {
        return ptr;
      }
    } else {
      unsigned cls = (unsigned)hdr->info;
      cap = (size_t)((raw + slab_slot_size(cls)) - (uint8_t *)ptr);
      if (new_size <= cap) {
        return ptr;
      }
    }
  }
  void *next = hermit_alloc(new_size, align);
  if (!next) {
    return NULL;
  }
  size_t copy_len = old_size < new_size ? old_size : new_size;
  if (copy_len > 0) {
    memcpy(next, ptr, copy_len);
  }
  hermit_free(ptr, old_size, align);
  return next;
}

/* ---- Print / assertion / abort ---- */

void hermit_assert(int32_t cond) {
  if (!cond) {
    static const char msg[] = "assertion failed\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    rt_exit_raw(1);
  }
}

_Noreturn void hermit_div_zero(void) {
  static const char msg[] = "division by zero\n";
  rt_write_all(2, msg, sizeof(msg) - 1);
  rt_exit_raw(1);
}

void hermit_print(const uint8_t *ptr, uint64_t len) {
  if (len > 0 && ptr != NULL) {
    rt_write_all(1, ptr, (size_t)len);
  }
}

/* ---- Filesystem host intrinsics ---- */

static int64_t hermit_errno_to_io(long neg_err) {
  long err = -neg_err;
  switch (err) {
  case ENOENT:
    return -1;
  case EACCES:
  case EPERM:
    return -2;
  case EINVAL:
  case EBADF:
  case EISDIR:
  case ENOTDIR:
  case ENAMETOOLONG:
    return -3;
  default:
    return -4;
  }
}

static char *hermit_cstr(const void *ptr, size_t len) {
  if (len > 0 && (!ptr || rt_has_nul(ptr, len))) {
    return NULL;
  }
  char *buf = (char *)hermit_alloc(len + 1, 1);
  if (!buf) {
    return NULL;
  }
  if (len > 0) {
    memcpy(buf, ptr, len);
  }
  buf[len] = '\0';
  return buf;
}

int64_t hermit_fs_open(const void *path, size_t path_len, int32_t mode) {
  if (path_len == 0) {
    return -3;
  }
  char *p = hermit_cstr(path, path_len);
  if (!p) {
    return -3;
  }
  int flags = O_RDONLY;
  if (mode == 1) {
    flags = O_WRONLY | O_CREAT | O_TRUNC;
  } else if (mode == 2) {
    flags = O_RDWR | O_CREAT;
  }
  long fd;
  do {
    fd = sys_call4(SYS_openat, AT_FDCWD, (long)p, flags, 0666);
  } while (fd == -EINTR);
  hermit_free(p, path_len + 1, 1);
  if (fd < 0) {
    return hermit_errno_to_io(fd);
  }
  return (int64_t)fd;
}

int64_t hermit_fs_read(int32_t fd, void *buf, size_t len) {
  if (len == 0) {
    return 0;
  }
  long n;
  do {
    n = sys_call3(SYS_read, fd, (long)buf, (long)len);
  } while (n == -EINTR);
  if (n < 0) {
    return hermit_errno_to_io(n);
  }
  return (int64_t)n;
}

int64_t hermit_fs_write(int32_t fd, const void *data, size_t len) {
  if (len == 0) {
    return 0;
  }
  long n;
  do {
    n = sys_call3(SYS_write, fd, (long)data, (long)len);
  } while (n == -EINTR);
  if (n < 0) {
    return hermit_errno_to_io(n);
  }
  return (int64_t)n;
}

int64_t hermit_fs_seek(int32_t fd, int64_t offset, int32_t whence) {
  int w = SEEK_SET;
  if (whence == 1) {
    w = SEEK_CUR;
  } else if (whence == 2) {
    w = SEEK_END;
  }
  long pos = sys_call3(SYS_lseek, fd, (long)offset, w);
  if (pos < 0) {
    return hermit_errno_to_io(pos);
  }
  return (int64_t)pos;
}

bool hermit_fs_close(int32_t fd) {
  return sys_call1(SYS_close, fd) == 0;
}

bool hermit_fs_exists(const void *path, size_t path_len) {
  if (path_len == 0) {
    return false;
  }
  char *p = hermit_cstr(path, path_len);
  if (!p) {
    return false;
  }
  long r = sys_call4(SYS_faccessat, AT_FDCWD, (long)p, 0, 0);
  hermit_free(p, path_len + 1, 1);
  return r == 0;
}

/* ---- Process host intrinsics ---- */

static const char *rt_getenv_raw(const char *name, size_t name_len) {
  if (!hermit_envp || name_len == 0) {
    return NULL;
  }
  for (size_t i = 0; hermit_envp[i] != NULL; i++) {
    const char *e = hermit_envp[i];
    size_t j = 0;
    while (j < name_len && e[j] == name[j]) {
      j++;
    }
    if (j == name_len && e[j] == '=') {
      return e + j + 1;
    }
  }
  return NULL;
}

size_t hermit_process_arg_count(void) {
  return hermit_argc > 0 ? (size_t)hermit_argc : 0;
}

const void *hermit_process_arg_ptr(size_t index) {
  if (hermit_argc <= 0 || index >= (size_t)hermit_argc) {
    static const char msg[] = "Process.arg: index out of bounds\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    rt_exit_raw(1);
  }
  return hermit_argv[index];
}

size_t hermit_process_arg_len(size_t index) {
  if (hermit_argc <= 0 || index >= (size_t)hermit_argc) {
    static const char msg[] = "Process.arg: index out of bounds\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    rt_exit_raw(1);
  }
  return rt_strlen(hermit_argv[index]);
}

const void *hermit_process_env_ptr(const void *name, size_t name_len) {
  if (name_len == 0 || !name || rt_has_nul(name, name_len)) {
    return NULL;
  }
  return (const void *)rt_getenv_raw((const char *)name, name_len);
}

size_t hermit_process_env_len(const void *val) {
  return val ? rt_strlen((const char *)val) : 0;
}

struct kernel_sigaction {
  void (*sa_handler)(int);
  unsigned long sa_flags;
  void (*sa_restorer)(void);
  uint64_t sa_mask;
};

static void rt_sigpipe_ignore(struct kernel_sigaction *old_act) {
  struct kernel_sigaction act;
  act.sa_handler = (void (*)(int))1; /* SIG_IGN */
  act.sa_flags = 0;
  act.sa_restorer = NULL;
  act.sa_mask = 0;
  sys_call4(SYS_rt_sigaction, SIGPIPE, (long)&act, (long)old_act, 8);
}

static void rt_sigpipe_restore(const struct kernel_sigaction *old_act) {
  sys_call4(SYS_rt_sigaction, SIGPIPE, (long)old_act, 0, 8);
}

static long rt_dup2(int oldfd, int newfd) {
  if (oldfd == newfd) {
    return newfd;
  }
  long r;
  do {
    r = sys_call3(SYS_dup3, oldfd, newfd, 0);
  } while (r == -EINTR);
  return r;
}

static void rt_execvp(const char *file, char *const argv[]) {
  if (!file || file[0] == '\0') {
    return;
  }
  for (size_t i = 0; file[i] != '\0'; i++) {
    if (file[i] == '/') {
      sys_call3(SYS_execve, (long)file, (long)argv, (long)hermit_envp);
      return;
    }
  }
  const char *path = rt_getenv_raw("PATH", 4);
  if (!path || path[0] == '\0') {
    path = "/usr/local/bin:/usr/bin:/bin";
  }
  size_t flen = rt_strlen(file);
  char cand[4096];
  size_t pos = 0;
  for (;;) {
    size_t start = pos;
    while (path[pos] != '\0' && path[pos] != ':') {
      pos++;
    }
    size_t dlen = pos - start;
    const char *dir = dlen == 0 ? "." : path + start;
    size_t eff_dlen = dlen == 0 ? 1 : dlen;
    if (eff_dlen + 1 + flen + 1 <= sizeof(cand)) {
      memcpy(cand, dir, eff_dlen);
      cand[eff_dlen] = '/';
      memcpy(cand + eff_dlen + 1, file, flen);
      cand[eff_dlen + 1 + flen] = '\0';
      sys_call3(SYS_execve, (long)cand, (long)argv, (long)hermit_envp);
    }
    if (path[pos] == '\0') {
      break;
    }
    pos++;
  }
}

static long rt_fork(void) {
  /* clone(SIGCHLD, 0, 0, 0, 0) has identical argument order on x86_64 and aarch64
   * because all trailing pointers are NULL. */
  return sys_call5(SYS_clone, SIGCHLD, 0, 0, 0, 0);
}

typedef struct {
  const void *ptr;
  size_t len;
} hermit_slice_u8;

int32_t hermit_process_run(const void *argv_ptr, size_t argv_len,
                           const void *input_ptr, size_t input_len) {
  if (argv_len == 0) {
    static const char msg[] = "Process.run: empty argument list\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    rt_exit_raw(1);
  }
  const hermit_slice_u8 *items = (const hermit_slice_u8 *)argv_ptr;
  char **cargv = (char **)hermit_alloc((argv_len + 1) * sizeof(char *), sizeof(char *));
  if (!cargv) {
    return 127;
  }
  memset(cargv, 0, (argv_len + 1) * sizeof(char *));
  int r = 127;
  size_t built = 0;
  for (; built < argv_len; built++) {
    cargv[built] = hermit_cstr(items[built].ptr, items[built].len);
    if (!cargv[built]) {
      goto cleanup;
    }
  }
  int fds[2];
  if (sys_call2(SYS_pipe2, (long)fds, 0) < 0) {
    goto cleanup;
  }
  long pid = rt_fork();
  if (pid < 0) {
    sys_call1(SYS_close, fds[0]);
    sys_call1(SYS_close, fds[1]);
    goto cleanup;
  }
  if (pid == 0) {
    sys_call1(SYS_close, fds[1]);
    if (rt_dup2(fds[0], 0) < 0) {
      rt_exit_raw(127);
    }
    sys_call1(SYS_close, fds[0]);
    rt_execvp(cargv[0], cargv);
    rt_exit_raw(127);
  }
  sys_call1(SYS_close, fds[0]);
  struct kernel_sigaction old_pipe;
  rt_sigpipe_ignore(&old_pipe);
  const uint8_t *p = (const uint8_t *)input_ptr;
  size_t rem = input_len;
  while (rem > 0) {
    long n = sys_call3(SYS_write, fds[1], (long)p, (long)rem);
    if (n <= 0) {
      if (n == -EINTR) {
        continue;
      }
      break;
    }
    p += (size_t)n;
    rem -= (size_t)n;
  }
  sys_call1(SYS_close, fds[1]);
  rt_sigpipe_restore(&old_pipe);
  int status = 0;
  r = -1;
  long waited;
  do {
    waited = sys_call4(SYS_wait4, pid, (long)&status, 0, 0);
  } while (waited == -EINTR);
  if (waited == pid && (status & 0x7f) == 0) {
    r = (status >> 8) & 0xff;
  }
cleanup:
  for (size_t i = 0; i < built; i++) {
    hermit_free(cargv[i], items[i].len + 1, 1);
  }
  hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
  return (int32_t)r;
}

int32_t hermit_process_spawn(const void *argv_ptr, size_t argv_len,
                             void *stdin_fd_out, void *stdout_fd_out) {
  if (argv_len == 0) {
    static const char msg[] = "Process.spawn: empty argument list\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    rt_exit_raw(1);
  }
  const hermit_slice_u8 *items = (const hermit_slice_u8 *)argv_ptr;
  char **cargv = (char **)hermit_alloc((argv_len + 1) * sizeof(char *), sizeof(char *));
  if (!cargv) {
    return -1;
  }
  memset(cargv, 0, (argv_len + 1) * sizeof(char *));
  size_t built = 0;
  for (; built < argv_len; built++) {
    cargv[built] = hermit_cstr(items[built].ptr, items[built].len);
    if (!cargv[built]) {
      for (size_t j = 0; j < built; j++) {
        hermit_free(cargv[j], items[j].len + 1, 1);
      }
      hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
      return -1;
    }
  }
  int in_p[2], out_p[2], err_p[2];
  if (sys_call2(SYS_pipe2, (long)in_p, 0) < 0) {
    for (size_t i = 0; i < built; i++) {
      hermit_free(cargv[i], items[i].len + 1, 1);
    }
    hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
    return -1;
  }
  if (sys_call2(SYS_pipe2, (long)out_p, 0) < 0) {
    sys_call1(SYS_close, in_p[0]);
    sys_call1(SYS_close, in_p[1]);
    for (size_t i = 0; i < built; i++) {
      hermit_free(cargv[i], items[i].len + 1, 1);
    }
    hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
    return -1;
  }
  if (sys_call2(SYS_pipe2, (long)err_p, 0) < 0) {
    sys_call1(SYS_close, in_p[0]);
    sys_call1(SYS_close, in_p[1]);
    sys_call1(SYS_close, out_p[0]);
    sys_call1(SYS_close, out_p[1]);
    for (size_t i = 0; i < built; i++) {
      hermit_free(cargv[i], items[i].len + 1, 1);
    }
    hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
    return -1;
  }
  sys_call3(SYS_fcntl, err_p[1], F_SETFD, FD_CLOEXEC);
  long pid = rt_fork();
  if (pid < 0) {
    sys_call1(SYS_close, in_p[0]);
    sys_call1(SYS_close, in_p[1]);
    sys_call1(SYS_close, out_p[0]);
    sys_call1(SYS_close, out_p[1]);
    sys_call1(SYS_close, err_p[0]);
    sys_call1(SYS_close, err_p[1]);
    for (size_t i = 0; i < built; i++) {
      hermit_free(cargv[i], items[i].len + 1, 1);
    }
    hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
    return -1;
  }
  if (pid == 0) {
    sys_call1(SYS_close, in_p[1]);
    sys_call1(SYS_close, out_p[0]);
    sys_call1(SYS_close, err_p[0]);
    if (rt_dup2(in_p[0], 0) < 0 || rt_dup2(out_p[1], 1) < 0) {
      uint8_t b = 1;
      sys_call3(SYS_write, err_p[1], (long)&b, 1);
      rt_exit_raw(127);
    }
    long dn = sys_call4(SYS_openat, AT_FDCWD, (long)"/dev/null", O_WRONLY, 0);
    if (dn >= 0) {
      (void)rt_dup2((int)dn, 2);
      sys_call1(SYS_close, dn);
    }
    sys_call1(SYS_close, in_p[0]);
    sys_call1(SYS_close, out_p[1]);
    rt_execvp(cargv[0], cargv);
    uint8_t b = 1;
    sys_call3(SYS_write, err_p[1], (long)&b, 1);
    sys_call1(SYS_close, err_p[1]);
    rt_exit_raw(127);
  }
  sys_call1(SYS_close, in_p[0]);
  sys_call1(SYS_close, out_p[1]);
  sys_call1(SYS_close, err_p[1]);
  for (size_t i = 0; i < built; i++) {
    hermit_free(cargv[i], items[i].len + 1, 1);
  }
  hermit_free(cargv, (argv_len + 1) * sizeof(char *), sizeof(char *));
  uint8_t eb = 0;
  long en;
  do {
    en = sys_call3(SYS_read, err_p[0], (long)&eb, 1);
  } while (en == -EINTR);
  sys_call1(SYS_close, err_p[0]);
  if (en > 0) {
    sys_call1(SYS_close, in_p[1]);
    sys_call1(SYS_close, out_p[0]);
    int st = 0;
    while (sys_call4(SYS_wait4, pid, (long)&st, 0, 0) == -EINTR) {
    }
    return -1;
  }
  *(int32_t *)stdin_fd_out = (int32_t)in_p[1];
  *(int32_t *)stdout_fd_out = (int32_t)out_p[0];
  return (int32_t)pid;
}

int64_t hermit_process_write(int32_t fd, const void *data, size_t len) {
  struct kernel_sigaction old_pipe;
  rt_sigpipe_ignore(&old_pipe);
  long n;
  do {
    n = sys_call3(SYS_write, fd, (long)data, (long)len);
  } while (n == -EINTR);
  rt_sigpipe_restore(&old_pipe);
  return n < 0 ? -1 : (int64_t)n;
}

int64_t hermit_process_read(int32_t fd, void *buf, size_t len) {
  long n;
  do {
    n = sys_call3(SYS_read, fd, (long)buf, (long)len);
  } while (n == -EINTR);
  return n < 0 ? -1 : (int64_t)n;
}

int32_t hermit_process_wait(int32_t pid, int32_t stdin_fd, int32_t stdout_fd) {
  if (stdin_fd >= 0) {
    sys_call1(SYS_close, stdin_fd);
  }
  if (stdout_fd >= 0) {
    sys_call1(SYS_close, stdout_fd);
  }
  int status = 0;
  long waited;
  do {
    waited = sys_call4(SYS_wait4, pid, (long)&status, 0, 0);
  } while (waited == -EINTR);
  if (waited == pid && (status & 0x7f) == 0) {
    return (int32_t)((status >> 8) & 0xff);
  }
  return -1;
}

_Noreturn void hermit_process_exit(int32_t code) {
  rt_exit_raw(code);
}

uint32_t hermit_process_os(void) {
  return 1; /* Linux */
}

uint32_t hermit_process_arch(void) {
#if defined(__x86_64__)
  return 1; /* X86_64 */
#elif defined(__aarch64__)
  return 2; /* AArch64 */
#else
  return 0;
#endif
}

static char hermit_exe_buf[4096];
static size_t hermit_exe_len_cached;
static bool hermit_exe_loaded;

static void rt_load_exe_path(void) {
  if (hermit_exe_loaded) {
    return;
  }
  hermit_exe_loaded = true;
  long n = sys_call4(SYS_readlinkat, AT_FDCWD, (long)"/proc/self/exe",
                     (long)hermit_exe_buf, (long)(sizeof(hermit_exe_buf) - 1));
  if (n > 0) {
    hermit_exe_buf[n] = '\0';
    hermit_exe_len_cached = (size_t)n;
  } else {
    hermit_exe_len_cached = 0;
  }
}

const void *hermit_process_exe_ptr(void) {
  rt_load_exe_path();
  return hermit_exe_len_cached > 0 ? hermit_exe_buf : NULL;
}

size_t hermit_process_exe_len(void) {
  rt_load_exe_path();
  return hermit_exe_len_cached;
}

/* ---- Entry point ---- */

__attribute__((used))
_Noreturn void hermit_linux_start(uint64_t *sp) {
  hermit_argc = (int)sp[0];
  hermit_argv = (char **)(sp + 1);
  hermit_envp = hermit_argv + hermit_argc + 1;
  hm_main();
  rt_exit_raw(0);
}

#if defined(__x86_64__)
__asm__(
    ".text\n"
    ".global _start\n"
    ".type _start, @function\n"
    "_start:\n"
    "  xorl %ebp, %ebp\n"
    "  movq %rsp, %rdi\n"
    "  andq $-16, %rsp\n"
    "  call hermit_linux_start\n"
    "  ud2\n");
#elif defined(__aarch64__)
__asm__(
    ".text\n"
    ".global _start\n"
    ".type _start, @function\n"
    "_start:\n"
    "  mov x29, #0\n"
    "  mov x30, #0\n"
    "  mov x0, sp\n"
    "  mov x1, #-16\n"
    "  and x1, x0, x1\n"
    "  mov sp, x1\n"
    "  bl hermit_linux_start\n"
    "  brk #0\n");
#endif

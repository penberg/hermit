/*
 * Standalone Darwin/macOS runtime for Hermit (`aarch64-macos`, `x86_64-macos`).
 *
 * Uses only compiler built-in headers (`<stdbool.h>`, `<stddef.h>`, `<stdint.h>`)
 * and links solely against `/usr/lib/libSystem.B.dylib` (using the bundled
 * `libSystem.B.tbd` stub when cross-compiling from non-macOS hosts).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern void hm_main(void);

/* ---- Darwin libSystem.B.dylib extern declarations ---- */

extern int open(const char *path, int oflag, ...);
extern int64_t read(int fd, void *buf, size_t nbyte);
extern int64_t write(int fd, const void *buf, size_t nbyte);
extern int64_t lseek(int fd, int64_t offset, int whence);
extern int close(int fd);
extern int access(const char *path, int mode);
extern int pipe(int fds[2]);
extern int fork(void);
extern int dup2(int oldfd, int newfd);
extern int execvp(const char *file, char *const argv[]);
extern int waitpid(int pid, int *status, int options);
extern int fcntl(int fd, int cmd, ...);
extern void (*signal(int sig, void (*func)(int)))(int);
extern _Noreturn void _exit(int status);
extern _Noreturn void exit(int status);
extern _Noreturn void abort(void);
extern void *malloc(size_t size);
extern void *realloc(void *ptr, size_t size);
extern void free(void *ptr);
extern int posix_memalign(void **memptr, size_t alignment, size_t size);
extern char *getenv(const char *name);
extern size_t strlen(const char *s);
extern void *memcpy(void *dst, const void *src, size_t n);
extern void *memmove(void *dst, const void *src, size_t n);
extern void *memset(void *dst, int c, size_t n);
extern void *memchr(const void *s, int c, size_t n);
extern int *__error(void);
extern int _NSGetExecutablePath(char *buf, uint32_t *bufsize);
extern char *realpath(const char *path, char *resolved_path);

#define DARWIN_ERRNO (*__error())

#define O_RDONLY 0x0000
#define O_WRONLY 0x0001
#define O_RDWR 0x0002
#define O_CREAT 0x0200
#define O_TRUNC 0x0400

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define F_SETFD 2
#define FD_CLOEXEC 1

#define SIGPIPE 13
#define SIG_IGN ((void (*)(int))1)

#define EPERM 1
#define ENOENT 2
#define EINTR 4
#define EBADF 9
#define EACCES 13
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define ENAMETOOLONG 63

static int hermit_argc;
static char **hermit_argv;

static void rt_write_all(int fd, const void *buf, size_t len) {
  const uint8_t *p = (const uint8_t *)buf;
  size_t rem = len;
  while (rem > 0) {
    int64_t n = write(fd, p, rem);
    if (n < 0) {
      if (DARWIN_ERRNO == EINTR) {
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

void hermit_assert(int32_t cond) {
  if (!cond) {
    static const char msg[] = "assertion failed\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    exit(1);
  }
}

_Noreturn void hermit_div_zero(void) {
  static const char msg[] = "division by zero\n";
  rt_write_all(2, msg, sizeof(msg) - 1);
  exit(1);
}

void hermit_print(const uint8_t *ptr, uint64_t len) {
  if (len > 0 && ptr != NULL) {
    rt_write_all(1, ptr, (size_t)len);
  }
}

void *hermit_alloc(size_t size, size_t align) {
  if (align == 0 || (align & (align - 1)) != 0) {
    return NULL;
  }
  if (align <= 8) {
    return malloc(size);
  }
  void *out = NULL;
  if (posix_memalign(&out, align, size) != 0) {
    return NULL;
  }
  return out;
}

void *hermit_realloc(void *ptr, size_t old_size, size_t new_size, size_t align) {
  if (align == 0 || (align & (align - 1)) != 0) {
    return NULL;
  }
  if (align <= 8) {
    (void)old_size;
    return realloc(ptr, new_size);
  }
  void *next = hermit_alloc(new_size, align);
  if (!next) {
    return NULL;
  }
  if (ptr) {
    size_t copy_len = old_size < new_size ? old_size : new_size;
    if (copy_len > 0) {
      memcpy(next, ptr, copy_len);
    }
    free(ptr);
  }
  return next;
}

void hermit_free(void *ptr, size_t size, size_t align) {
  (void)size;
  (void)align;
  free(ptr);
}

static int64_t hermit_errno_to_io(int err) {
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
  if (len > 0 && (!ptr || memchr(ptr, '\0', len) != NULL)) {
    return NULL;
  }
  char *buf = (char *)malloc(len + 1);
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
  int fd;
  do {
    fd = open(p, flags, 0666);
  } while (fd < 0 && DARWIN_ERRNO == EINTR);
  int saved = DARWIN_ERRNO;
  free(p);
  if (fd < 0) {
    return hermit_errno_to_io(saved);
  }
  return (int64_t)fd;
}

int64_t hermit_fs_read(int32_t fd, void *buf, size_t len) {
  if (len == 0) {
    return 0;
  }
  int64_t n;
  do {
    n = read(fd, buf, len);
  } while (n < 0 && DARWIN_ERRNO == EINTR);
  if (n < 0) {
    return hermit_errno_to_io(DARWIN_ERRNO);
  }
  return n;
}

int64_t hermit_fs_write(int32_t fd, const void *data, size_t len) {
  if (len == 0) {
    return 0;
  }
  int64_t n;
  do {
    n = write(fd, data, len);
  } while (n < 0 && DARWIN_ERRNO == EINTR);
  if (n < 0) {
    return hermit_errno_to_io(DARWIN_ERRNO);
  }
  return n;
}

int64_t hermit_fs_seek(int32_t fd, int64_t offset, int32_t whence) {
  int w = SEEK_SET;
  if (whence == 1) {
    w = SEEK_CUR;
  } else if (whence == 2) {
    w = SEEK_END;
  }
  int64_t pos = lseek(fd, offset, w);
  if (pos < 0) {
    return hermit_errno_to_io(DARWIN_ERRNO);
  }
  return pos;
}

bool hermit_fs_close(int32_t fd) {
  return close(fd) == 0;
}

bool hermit_fs_exists(const void *path, size_t path_len) {
  if (path_len == 0) {
    return false;
  }
  char *p = hermit_cstr(path, path_len);
  if (!p) {
    return false;
  }
  bool ok = access(p, 0) == 0;
  free(p);
  return ok;
}

size_t hermit_process_arg_count(void) {
  return hermit_argc > 0 ? (size_t)hermit_argc : 0;
}

const void *hermit_process_arg_ptr(size_t index) {
  if (hermit_argc <= 0 || index >= (size_t)hermit_argc) {
    abort();
  }
  return hermit_argv[index];
}

size_t hermit_process_arg_len(size_t index) {
  if (hermit_argc <= 0 || index >= (size_t)hermit_argc) {
    abort();
  }
  return strlen(hermit_argv[index]);
}

const void *hermit_process_env_ptr(const void *name, size_t name_len) {
  if (name_len == 0) {
    return NULL;
  }
  char *k = hermit_cstr(name, name_len);
  if (!k) {
    return NULL;
  }
  const char *v = getenv(k);
  free(k);
  return (const void *)v;
}

size_t hermit_process_env_len(const void *val) {
  return val ? strlen((const char *)val) : 0;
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
    exit(1);
  }
  const hermit_slice_u8 *items = (const hermit_slice_u8 *)argv_ptr;
  char **cargv = (char **)malloc((argv_len + 1) * sizeof(char *));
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
  if (pipe(fds) < 0) {
    goto cleanup;
  }
  int pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    goto cleanup;
  }
  if (pid == 0) {
    close(fds[1]);
    if (dup2(fds[0], 0) < 0) {
      _exit(127);
    }
    close(fds[0]);
    execvp(cargv[0], cargv);
    _exit(127);
  }
  close(fds[0]);
  void (*old_pipe)(int) = signal(SIGPIPE, SIG_IGN);
  const uint8_t *p = (const uint8_t *)input_ptr;
  size_t rem = input_len;
  while (rem > 0) {
    int64_t n = write(fds[1], p, rem);
    if (n <= 0) {
      if (n < 0 && DARWIN_ERRNO == EINTR) {
        continue;
      }
      break;
    }
    p += (size_t)n;
    rem -= (size_t)n;
  }
  close(fds[1]);
  signal(SIGPIPE, old_pipe);
  int status = 0;
  r = -1;
  int waited;
  do {
    waited = waitpid(pid, &status, 0);
  } while (waited < 0 && DARWIN_ERRNO == EINTR);
  if (waited == pid && (status & 0x7f) == 0) {
    r = (status >> 8) & 0xff;
  }
cleanup:
  for (size_t i = 0; i < built; i++) {
    free(cargv[i]);
  }
  free(cargv);
  return (int32_t)r;
}

int32_t hermit_process_spawn(const void *argv_ptr, size_t argv_len,
                             void *stdin_fd_out, void *stdout_fd_out) {
  if (argv_len == 0) {
    static const char msg[] = "Process.spawn: empty argument list\n";
    rt_write_all(2, msg, sizeof(msg) - 1);
    exit(1);
  }
  const hermit_slice_u8 *items = (const hermit_slice_u8 *)argv_ptr;
  char **cargv = (char **)malloc((argv_len + 1) * sizeof(char *));
  if (!cargv) {
    return -1;
  }
  memset(cargv, 0, (argv_len + 1) * sizeof(char *));
  size_t built = 0;
  for (; built < argv_len; built++) {
    cargv[built] = hermit_cstr(items[built].ptr, items[built].len);
    if (!cargv[built]) {
      for (size_t j = 0; j < built; j++) {
        free(cargv[j]);
      }
      free(cargv);
      return -1;
    }
  }
  int in_p[2], out_p[2], err_p[2];
  if (pipe(in_p) < 0) {
    for (size_t i = 0; i < built; i++) {
      free(cargv[i]);
    }
    free(cargv);
    return -1;
  }
  if (pipe(out_p) < 0) {
    close(in_p[0]);
    close(in_p[1]);
    for (size_t i = 0; i < built; i++) {
      free(cargv[i]);
    }
    free(cargv);
    return -1;
  }
  if (pipe(err_p) < 0) {
    close(in_p[0]);
    close(in_p[1]);
    close(out_p[0]);
    close(out_p[1]);
    for (size_t i = 0; i < built; i++) {
      free(cargv[i]);
    }
    free(cargv);
    return -1;
  }
  fcntl(err_p[1], F_SETFD, FD_CLOEXEC);
  int pid = fork();
  if (pid < 0) {
    close(in_p[0]);
    close(in_p[1]);
    close(out_p[0]);
    close(out_p[1]);
    close(err_p[0]);
    close(err_p[1]);
    for (size_t i = 0; i < built; i++) {
      free(cargv[i]);
    }
    free(cargv);
    return -1;
  }
  if (pid == 0) {
    close(in_p[1]);
    close(out_p[0]);
    close(err_p[0]);
    if (dup2(in_p[0], 0) < 0 || dup2(out_p[1], 1) < 0) {
      uint8_t b = 1;
      (void)write(err_p[1], &b, 1);
      _exit(127);
    }
    int dn = open("/dev/null", O_WRONLY);
    if (dn >= 0) {
      (void)dup2(dn, 2);
      close(dn);
    }
    close(in_p[0]);
    close(out_p[1]);
    execvp(cargv[0], cargv);
    uint8_t b = 1;
    (void)write(err_p[1], &b, 1);
    close(err_p[1]);
    _exit(127);
  }
  close(in_p[0]);
  close(out_p[1]);
  close(err_p[1]);
  for (size_t i = 0; i < built; i++) {
    free(cargv[i]);
  }
  free(cargv);
  uint8_t eb = 0;
  int64_t en;
  do {
    en = read(err_p[0], &eb, 1);
  } while (en < 0 && DARWIN_ERRNO == EINTR);
  close(err_p[0]);
  if (en > 0) {
    close(in_p[1]);
    close(out_p[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && DARWIN_ERRNO == EINTR) {
    }
    return -1;
  }
  *(int32_t *)stdin_fd_out = (int32_t)in_p[1];
  *(int32_t *)stdout_fd_out = (int32_t)out_p[0];
  return (int32_t)pid;
}

int64_t hermit_process_write(int32_t fd, const void *data, size_t len) {
  void (*old_pipe)(int) = signal(SIGPIPE, SIG_IGN);
  int64_t n;
  do {
    n = write(fd, data, len);
  } while (n < 0 && DARWIN_ERRNO == EINTR);
  signal(SIGPIPE, old_pipe);
  return n < 0 ? -1 : n;
}

int64_t hermit_process_read(int32_t fd, void *buf, size_t len) {
  int64_t n;
  do {
    n = read(fd, buf, len);
  } while (n < 0 && DARWIN_ERRNO == EINTR);
  return n < 0 ? -1 : n;
}

int32_t hermit_process_wait(int32_t pid, int32_t stdin_fd, int32_t stdout_fd) {
  if (stdin_fd >= 0) {
    close(stdin_fd);
  }
  if (stdout_fd >= 0) {
    close(stdout_fd);
  }
  int status = 0;
  int waited;
  do {
    waited = waitpid(pid, &status, 0);
  } while (waited < 0 && DARWIN_ERRNO == EINTR);
  if (waited == pid && (status & 0x7f) == 0) {
    return (int32_t)((status >> 8) & 0xff);
  }
  return -1;
}

_Noreturn void hermit_process_exit(int32_t code) {
  exit(code);
}

uint32_t hermit_process_os(void) {
  return 2; /* Darwin */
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
  char raw[4096];
  uint32_t sz = (uint32_t)sizeof(raw);
  if (_NSGetExecutablePath(raw, &sz) == 0) {
    char *resolved = realpath(raw, hermit_exe_buf);
    if (resolved) {
      hermit_exe_len_cached = strlen(resolved);
    } else {
      size_t n = strlen(raw);
      if (n >= sizeof(hermit_exe_buf)) {
        n = sizeof(hermit_exe_buf) - 1;
      }
      memcpy(hermit_exe_buf, raw, n);
      hermit_exe_buf[n] = '\0';
      hermit_exe_len_cached = n;
    }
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

int main(int argc, char **argv) {
  hermit_argc = argc;
  hermit_argv = argv;
  hm_main();
  return 0;
}

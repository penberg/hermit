#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

extern void hm_main(void);

static int hermit_argc;
static char **hermit_argv;

#ifdef HERMIT_PBT_RT
extern void hermit_pbt_on_fail(const char *msg);
#endif

void hermit_assert(int32_t cond) {
  if (!cond) {
#ifdef HERMIT_PBT_RT
    hermit_pbt_on_fail("assertion failed");
#endif
    fputs("assertion failed\n", stderr);
    exit(1);
  }
}

_Noreturn void hermit_div_zero(void) {
#ifdef HERMIT_PBT_RT
  hermit_pbt_on_fail("division by zero");
#endif
  fputs("division by zero\n", stderr);
  exit(1);
}

void hermit_print(const uint8_t *ptr, uint64_t len) {
  if (len > 0 && ptr != NULL) {
    fwrite(ptr, 1, (size_t)len, stdout);
  }
}

void *hermit_alloc(size_t size, size_t align) {
  if (align == 0 || (align & (align - 1)) != 0) {
    return NULL;
  }
  if (align <= 8) {
    return malloc(size);
  }
  size_t eff = size;
  size_t rem = eff % align;
  if (rem != 0) {
    size_t pad = align - rem;
    if (eff > SIZE_MAX - pad) {
      return NULL;
    }
    eff += pad;
  }
  return aligned_alloc(align, eff);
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
  char *buf = malloc(len + 1);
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
  int fd = open(p, flags, 0666);
  free(p);
  if (fd < 0) {
    return hermit_errno_to_io(errno);
  }
  return (int64_t)fd;
}

int64_t hermit_fs_read(int32_t fd, void *buf, size_t len) {
  ssize_t n = read(fd, buf, len);
  if (n < 0) {
    return hermit_errno_to_io(errno);
  }
  return (int64_t)n;
}

int64_t hermit_fs_write(int32_t fd, const void *data, size_t len) {
  ssize_t n = write(fd, data, len);
  if (n < 0) {
    return hermit_errno_to_io(errno);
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
  off_t pos = lseek(fd, (off_t)offset, w);
  if (pos < 0) {
    return hermit_errno_to_io(errno);
  }
  return (int64_t)pos;
}

bool hermit_fs_close(int32_t fd) {
  return close(fd) == 0;
}

bool hermit_fs_exists(const void *path, size_t path_len) {
  char *p = hermit_cstr(path, path_len);
  if (!p) {
    return false;
  }
  struct stat st;
  bool ok = stat(p, &st) == 0;
  free(p);
  return ok;
}

size_t hermit_process_arg_count(void) {
  return hermit_argc > 0 ? (size_t)hermit_argc : 0;
}

const void *hermit_process_arg_ptr(size_t index) {
  if (index >= (size_t)hermit_argc) {
    abort();
  }
  return hermit_argv[index];
}

size_t hermit_process_arg_len(size_t index) {
  if (index >= (size_t)hermit_argc) {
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
    fputs("Process.run: empty argument list\n", stderr);
    exit(1);
  }
  const hermit_slice_u8 *items = (const hermit_slice_u8 *)argv_ptr;
  char **cargv = calloc(argv_len + 1, sizeof(char *));
  if (!cargv) {
    return 127;
  }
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
  fflush(NULL);
  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    goto cleanup;
  }
  if (pid == 0) {
    close(fds[1]);
    if (dup2(fds[0], STDIN_FILENO) < 0) {
      _exit(127);
    }
    close(fds[0]);
    execvp(cargv[0], cargv);
    _exit(127);
  }
  close(fds[0]);
  /* The child may exit before it reads all of its input, for example when
   * the program cannot be executed. Writing to the pipe then raises SIGPIPE,
   * which would kill this process, so ignore it and stop at EPIPE. */
  void (*old_pipe)(int) = signal(SIGPIPE, SIG_IGN);
  const uint8_t *p = (const uint8_t *)input_ptr;
  size_t rem = input_len;
  while (rem > 0) {
    ssize_t n = write(fds[1], p, rem);
    if (n <= 0) {
      if (n < 0 && errno == EINTR) {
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
  pid_t waited;
  do {
    waited = waitpid(pid, &status, 0);
  } while (waited < 0 && errno == EINTR);
  /* `status` is only meaningful when waitpid succeeded. */
  if (waited == pid && WIFEXITED(status)) {
    r = WEXITSTATUS(status);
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
    fputs("Process.spawn: empty argument list\n", stderr);
    exit(1);
  }
  const hermit_slice_u8 *items = (const hermit_slice_u8 *)argv_ptr;
  char **cargv = calloc(argv_len + 1, sizeof(char *));
  if (!cargv) {
    return -1;
  }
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
  fflush(NULL);
  pid_t pid = fork();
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
    if (dup2(in_p[0], STDIN_FILENO) < 0 || dup2(out_p[1], STDOUT_FILENO) < 0) {
      uint8_t b = 1;
      ssize_t _w = write(err_p[1], &b, 1);
      (void)_w;
      _exit(127);
    }
    int dn = open("/dev/null", O_WRONLY);
    if (dn >= 0) {
      (void)dup2(dn, STDERR_FILENO);
      close(dn);
    }
    close(in_p[0]);
    close(out_p[1]);
    execvp(cargv[0], cargv);
    uint8_t b = 1;
    ssize_t _w = write(err_p[1], &b, 1);
    (void)_w;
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
  ssize_t en;
  do {
    en = read(err_p[0], &eb, 1);
  } while (en < 0 && errno == EINTR);
  close(err_p[0]);
  if (en > 0) {
    close(in_p[1]);
    close(out_p[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    return -1;
  }
  *(int32_t *)stdin_fd_out = (int32_t)in_p[1];
  *(int32_t *)stdout_fd_out = (int32_t)out_p[0];
  return (int32_t)pid;
}

int64_t hermit_process_write(int32_t fd, const void *data, size_t len) {
  void (*old_pipe)(int) = signal(SIGPIPE, SIG_IGN);
  ssize_t n;
  do {
    n = write((int)fd, data, len);
  } while (n < 0 && errno == EINTR);
  signal(SIGPIPE, old_pipe);
  return n < 0 ? -1 : (int64_t)n;
}

int64_t hermit_process_read(int32_t fd, void *buf, size_t len) {
  ssize_t n;
  do {
    n = read((int)fd, buf, len);
  } while (n < 0 && errno == EINTR);
  return n < 0 ? -1 : (int64_t)n;
}

int32_t hermit_process_wait(int32_t pid, int32_t stdin_fd, int32_t stdout_fd) {
  if (stdin_fd >= 0) {
    close((int)stdin_fd);
  }
  if (stdout_fd >= 0) {
    close((int)stdout_fd);
  }
  int status = 0;
  pid_t waited;
  do {
    waited = waitpid((pid_t)pid, &status, 0);
  } while (waited < 0 && errno == EINTR);
  if (waited == (pid_t)pid && WIFEXITED(status)) {
    return (int32_t)WEXITSTATUS(status);
  }
  return -1;
}

_Noreturn void hermit_process_exit(int32_t code) {
  fflush(stdout);
  fflush(stderr);
  exit(code);
}

/* Operating system the program is compiled for. Keep the codes in sync with
 * std/process.hm. */
uint32_t hermit_process_os(void) {
#if defined(__linux__)
  return 1;
#elif defined(__APPLE__)
  return 2;
#else
  return 0;
#endif
}

uint32_t hermit_process_arch(void) {
#if defined(__x86_64__)
  return 1;
#elif defined(__aarch64__)
  return 2;
#else
  return 0;
#endif
}

static char hermit_exe_buf[4096];
static size_t hermit_exe_len_cached;
static bool hermit_exe_loaded;

static void hermit_load_exe_path(void) {
  if (hermit_exe_loaded) {
    return;
  }
  hermit_exe_loaded = true;
#if defined(__linux__)
  ssize_t n = readlink("/proc/self/exe", hermit_exe_buf, sizeof(hermit_exe_buf) - 1);
  if (n > 0) {
    hermit_exe_buf[n] = '\0';
    hermit_exe_len_cached = (size_t)n;
  }
#elif defined(__APPLE__)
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
#endif
}

const void *hermit_process_exe_ptr(void) {
  hermit_load_exe_path();
  return hermit_exe_len_cached > 0 ? hermit_exe_buf : NULL;
}

size_t hermit_process_exe_len(void) {
  hermit_load_exe_path();
  return hermit_exe_len_cached;
}

int main(int argc, char **argv) {
  hermit_argc = argc;
  hermit_argv = argv;
  hm_main();
  return 0;
}

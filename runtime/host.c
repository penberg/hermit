static HC_UNUSED void hermit_print(hc_bytes s)
{
	if (s.len > 0) {
		fwrite(s.ptr, 1, (size_t)s.len, stdout);
	}
}

static HC_UNUSED void hermit_eprint(hc_bytes s)
{
	fflush(stdout);
	if (s.len > 0) {
		fwrite(s.ptr, 1, (size_t)s.len, stderr);
	}
}

static HC_UNUSED char *hc_cstr(hc_bytes s)
{
	char *p = hc_alloc((size_t)s.len + 1);
	if (s.len) {
		memcpy(p, s.ptr, (size_t)s.len);
	}
	p[s.len] = '\0';
	return p;
}

static HC_UNUSED hc_bytes hc_fs_read(hc_bytes path)
{
	char *p = hc_cstr(path);
	FILE *f = fopen(p, "rb");
	if (!f) {
		fflush(stdout);
		fprintf(stderr, "hermit: Fs.read: cannot open '%s'\n", p);
		abort();
	}
	size_t cap = 4096;
	size_t len = 0;
	char *buf = hc_alloc(cap);
	for (;;) {
		size_t n = fread(buf + len, 1, cap - len, f);
		if (n == 0) {
			break;
		}
		len += n;
		if (len == cap) {
			cap *= 2;
			buf = realloc(buf, cap);
			if (!buf) {
				hc_panic("out of memory");
			}
		}
	}
	fclose(f);
	return (hc_bytes){ .ptr = (void *)buf, .len = (uintptr_t)len };
}

static HC_UNUSED int hc_fs_write(hc_bytes path, hc_bytes data)
{
	FILE *f = fopen(hc_cstr(path), "wb");
	if (!f) {
		return 0;
	}
	size_t n = data.len ? fwrite(data.ptr, 1, (size_t)data.len, f) : 0;
	return fclose(f) == 0 && n == (size_t)data.len;
}

static HC_UNUSED int hc_fs_exists(hc_bytes path)
{
	return access(hc_cstr(path), R_OK) == 0;
}

static HC_UNUSED hc_bytes hc_process_arg(uintptr_t index)
{
	if (index >= (uintptr_t)hc_argc) {
		hc_panic("Process.arg: index out of range");
	}
	return (hc_bytes){ .ptr = (void *)hc_argv[index], .len = (uintptr_t)strlen(hc_argv[index]) };
}

static HC_UNUSED hc_bytes hc_process_exe_path(void)
{
	char buf[PATH_MAX];
	ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
	if (n > 0) {
		char *p = hc_alloc((size_t)n);
		memcpy(p, buf, (size_t)n);
		return (hc_bytes){ .ptr = (void *)p, .len = (uintptr_t)n };
	}
	if (hc_argc > 0 && realpath(hc_argv[0], buf)) {
		size_t len = strlen(buf);
		char *p = hc_alloc(len);
		memcpy(p, buf, len);
		return (hc_bytes){ .ptr = (void *)p, .len = (uintptr_t)len };
	}
	return (hc_bytes){ .ptr = (void *)"", .len = 0 };
}

static HC_UNUSED hc_bytes hc_process_env(hc_bytes name)
{
	const char *value = getenv(hc_cstr(name));
	if (!value) {
		return (hc_bytes){ .ptr = (void *)"", .len = 0 };
	}
	return (hc_bytes){ .ptr = (void *)value, .len = (uintptr_t)strlen(value) };
}

static HC_UNUSED int32_t hc_process_run(const void *argv_ptr, size_t argc, hc_bytes input)
{
	if (argc == 0) {
		hc_panic("Process.run: empty argument list");
	}
	const hc_bytes *argv = (const hc_bytes *)argv_ptr;
	char **cargv = hc_alloc((argc + 1) * sizeof(char *));
	for (size_t i = 0; i < argc; i++) {
		cargv[i] = hc_cstr(argv[i]);
	}
	cargv[argc] = NULL;

	int fds[2];
	if (pipe(fds) < 0) {
		return -1;
	}
	fflush(NULL);
	signal(SIGPIPE, SIG_IGN);
	pid_t pid = fork();
	if (pid < 0) {
		return -1;
	}
	if (pid == 0) {
		close(fds[1]);
		dup2(fds[0], 0);
		close(fds[0]);
		execvp(cargv[0], cargv);
		perror(cargv[0]);
		_exit(127);
	}
	close(fds[0]);
	size_t off = 0;
	while (off < (size_t)input.len) {
		ssize_t n = write(fds[1], (const char *)input.ptr + off, (size_t)input.len - off);
		if (n <= 0) {
			break;
		}
		off += (size_t)n;
	}
	close(fds[1]);
	int status = 0;
	if (waitpid(pid, &status, 0) < 0) {
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

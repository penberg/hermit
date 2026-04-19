#include "ec.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <libgen.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *program;

_Noreturn void error(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	fprintf(stderr, "%s: ", program);
	vfprintf(stderr, fmt, args);
	fprintf(stderr, "\n");
	va_end(args);
	exit(1);
}

enum compile_mode {
	MODE_EMIT_C,
	MODE_BUILD,
};

static int build_with_gcc(struct module *mod, const char *output_path)
{
	int pipe_fds[2];
	if (pipe(pipe_fds) < 0) {
		error("failed to create pipe for gcc");
	}

	pid_t pid = fork();
	if (pid < 0) {
		error("failed to fork gcc process");
	}

	if (pid == 0) {
		close(pipe_fds[1]);
		if (dup2(pipe_fds[0], STDIN_FILENO) < 0) {
			perror("dup2");
			_exit(127);
		}
		close(pipe_fds[0]);
		execlp("gcc", "gcc", "-x", "c", "-", "-o", output_path, (char *)NULL);
		perror("gcc");
		_exit(127);
	}

	close(pipe_fds[0]);
	FILE *gcc_input = fdopen(pipe_fds[1], "w");
	if (!gcc_input) {
		close(pipe_fds[1]);
		error("failed to open gcc stdin stream");
	}

	emit_module(mod, gcc_input);
	if (fclose(gcc_input) != 0) {
		error("failed to write C source to gcc");
	}

	int status = 0;
	if (waitpid(pid, &status, 0) < 0) {
		error("failed to wait for gcc");
	}
	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	return 1;
}

int main(int argc, char *argv[])
{
	program = basename(argv[0]);

	enum compile_mode mode = MODE_EMIT_C;
	const char *input_file = NULL;
	const char *output_path = NULL;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--build") == 0) {
			mode = MODE_BUILD;
			continue;
		}
		if (strcmp(argv[i], "--emit-c") == 0) {
			mode = MODE_EMIT_C;
			continue;
		}
		if (strcmp(argv[i], "-o") == 0) {
			if (i + 1 >= argc) {
				error("missing output path after -o");
			}
			output_path = argv[++i];
			continue;
		}
		if (argv[i][0] == '-') {
			error("unknown option: %s", argv[i]);
		}
		if (input_file) {
			error("multiple input files are not supported");
		}
		input_file = argv[i];
	}

	if (!input_file) {
		error("no input file");
	}
	if (mode == MODE_BUILD && !output_path) {
		output_path = "a.out";
	}

	struct stream *stream = stream__open(input_file);
	if (!stream) {
		error("failed to open input file: %s", input_file);
	}

	struct module *mod = parse(stream);
	if (!mod) {
		error("failed to parse input file: %s", input_file);
	}
	strncpy(mod->path, input_file, sizeof(mod->path) - 1);
	mod->path[sizeof(mod->path) - 1] = '\0';

	if (mode == MODE_BUILD) {
		int exit_code = build_with_gcc(mod, output_path);
		if (exit_code != 0) {
			error("gcc failed with exit code %d", exit_code);
		}
	} else if (output_path) {
		FILE *out = fopen(output_path, "w");
		if (!out) {
			error("failed to open output file: %s", output_path);
		}
		emit_module(mod, out);
		if (fclose(out) != 0) {
			error("failed to write output file: %s", output_path);
		}
	} else {
		emit_module(mod, stdout);
	}

	module__delete(mod);
	stream__close(stream);
	return 0;
}

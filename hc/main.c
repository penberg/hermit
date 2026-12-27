#include "hc.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <libgen.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *program;

/* The directory of the entry module. Imports are resolved against it. */
static char root_dir[PATH_MAX];
/* The directory containing the `hc` binary, used to locate bundled libraries. */
static char exe_dir[PATH_MAX];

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
	MODE_BUILD,
	MODE_COMPILE_OBJ,
	MODE_EMIT_C,
	MODE_DUMP_IR,
	MODE_CHECK,
	MODE_INSPECT_C,
};

struct string_list {
	char **items;
	int nr_items;
};

static bool string_list_contains(struct string_list *list, const char *value)
{
	for (int i = 0; i < list->nr_items; i++) {
		if (strcmp(list->items[i], value) == 0) {
			return true;
		}
	}
	return false;
}

static void string_list_push(struct string_list *list, const char *value)
{
	char **new_items = realloc(list->items, sizeof(char *) * (list->nr_items + 1));
	if (!new_items) {
		error("out of memory");
	}
	list->items = new_items;

	size_t len = strlen(value);
	list->items[list->nr_items] = malloc(len + 1);
	if (!list->items[list->nr_items]) {
		error("out of memory");
	}
	memcpy(list->items[list->nr_items], value, len + 1);
	list->nr_items++;
}

static void string_list_pop(struct string_list *list)
{
	if (list->nr_items == 0) {
		return;
	}
	list->nr_items--;
	free(list->items[list->nr_items]);
	list->items[list->nr_items] = NULL;
}

static void string_list_delete(struct string_list *list)
{
	for (int i = 0; i < list->nr_items; i++) {
		free(list->items[i]);
	}
	free(list->items);
}

static void resolve_module_exports(struct module *mod)
{
	/* Reject duplicate export entries. */
	for (int i = 0; i < mod->nr_exports; i++) {
		struct export_item *a = &mod->exports[i];
		for (int j = 0; j < i; j++) {
			struct export_item *b = &mod->exports[j];
			if (strcmp(a->name, b->name) == 0 &&
			    strcmp(a->member, b->member) == 0) {
				if (a->member[0]) {
					error("%s:%d:%d: error: duplicate export '%s.%s'",
					      mod->path, a->line, a->column, a->name, a->member);
				}
				error("%s:%d:%d: error: duplicate export '%s'",
				      mod->path, a->line, a->column, a->name);
			}
		}
	}

	/* First pass: bare `Name` exports (functions, types, effects, interfaces). */
	for (int i = 0; i < mod->nr_exports; i++) {
		struct export_item *item = &mod->exports[i];
		if (item->member[0]) {
			continue;
		}
		bool found = false;
		for (int j = 0; j < mod->nr_functions; j++) {
			if (strcmp(mod->functions[j]->name, item->name) == 0) {
				mod->functions[j]->exported = true;
				found = true;
			}
		}
		for (int j = 0; j < mod->nr_types; j++) {
			struct type_decl *t = mod->types[j];
			if (strcmp(t->name, item->name) == 0) {
				int user_methods = t->nr_methods - (t->derives_eq ? 1 : 0);
				if (t->kind == TYPE_KIND_STRUCT && user_methods == 0 &&
				    t->universe_explicit && t->universe == UNIV_LINEAR) {
					error("%s:%d:%d: error: cannot export methodless struct '%s' with explicit ':Linear' universe; add methods so its fields are private",
					      mod->path, item->line, item->column, t->name);
				}
				t->exported = true;
				/* Synthesized `eq` from `: Eq` is exported along with its type. */
				if (t->derives_eq) {
					for (int k = 0; k < t->nr_methods; k++) {
						if (strcmp(t->methods[k]->intrinsic, "derive_eq") == 0) {
							t->methods[k]->exported = true;
						}
					}
				}
				found = true;
			}
		}
		for (int j = 0; j < mod->nr_effects; j++) {
			if (strcmp(mod->effects[j]->name, item->name) == 0) {
				mod->effects[j]->exported = true;
				found = true;
			}
		}
		for (int j = 0; j < mod->nr_interfaces; j++) {
			if (strcmp(mod->interfaces[j]->name, item->name) == 0) {
				mod->interfaces[j]->exported = true;
				found = true;
			}
		}
		for (int j = 0; j < mod->nr_consts; j++) {
			if (strcmp(mod->consts[j]->name, item->name) == 0) {
				mod->consts[j]->exported = true;
				found = true;
			}
		}
		if (!found) {
			error("%s:%d:%d: error: cannot export '%s': not declared in this module",
			      mod->path, item->line, item->column, item->name);
		}
	}

	/* Second pass: dotted `Type.method` exports. */
	for (int i = 0; i < mod->nr_exports; i++) {
		struct export_item *item = &mod->exports[i];
		if (!item->member[0]) {
			continue;
		}
		if (module__lookup_effect(mod, item->name)) {
			error("%s:%d:%d: error: cannot export operation '%s.%s': exporting effect '%s' exports all its operations",
			      mod->path, item->line, item->column, item->name, item->member, item->name);
		}
		if (module__lookup_interface(mod, item->name)) {
			error("%s:%d:%d: error: cannot export method '%s.%s': exporting interface '%s' exports all its methods",
			      mod->path, item->line, item->column, item->name, item->member, item->name);
		}
		if (module__lookup_const(mod, item->name)) {
			error("%s:%d:%d: error: cannot export '%s.%s': '%s' is a const, not a type",
			      mod->path, item->line, item->column, item->name, item->member, item->name);
		}
		struct type_decl *t = NULL;
		for (int j = 0; j < mod->nr_types; j++) {
			if (strcmp(mod->types[j]->name, item->name) == 0) {
				t = mod->types[j];
				break;
			}
		}
		if (!t) {
			error("%s:%d:%d: error: cannot export '%s.%s': type '%s' is not declared in this module",
			      mod->path, item->line, item->column, item->name, item->member, item->name);
		}
		if (!t->exported) {
			error("%s:%d:%d: error: cannot export method '%s.%s' without exporting type '%s'",
			      mod->path, item->line, item->column, item->name, item->member, item->name);
		}
		struct function_decl *m = NULL;
		for (int j = 0; j < t->nr_methods; j++) {
			if (strcmp(t->methods[j]->name, item->member) == 0) {
				m = t->methods[j];
				break;
			}
		}
		if (!m) {
			error("%s:%d:%d: error: cannot export '%s.%s': type '%s' has no method '%s'",
			      mod->path, item->line, item->column, item->name, item->member,
			      t->name, item->member);
		}
		m->exported = true;
	}
}

static struct module *parse_module_file(const char *path, bool is_prelude,
                                        bool is_unsafe_prelude,
                                        const struct string_list *cflags)
{
	struct stream *stream = stream__open(path);
	if (!stream) {
		error("failed to open input file: %s", path);
	}

	struct module *mod = is_prelude ? parse_prelude(stream) : parse(stream);
	if (!mod) {
		error("failed to parse input file: %s", path);
	}
	strncpy(mod->path, path, sizeof(mod->path) - 1);
	mod->path[sizeof(mod->path) - 1] = '\0';
	if (is_unsafe_prelude) {
		mod->import_unsafe = true;
	}

	if (mod->nr_c_headers > 0) {
		char path_copy[PATH_MAX];
		snprintf(path_copy, sizeof(path_copy), "%s", path);
		const char *mod_dir = dirname(path_copy);
		for (int i = 0; i < mod->nr_c_headers; i++) {
			snprintf(mod->c_headers[i].dir, sizeof(mod->c_headers[i].dir), "%s", mod_dir);
		}
		mod->c_env = c_env__load(mod->c_headers, mod->nr_c_headers,
		                         cflags ? cflags->items : NULL,
		                         cflags ? cflags->nr_items : 0);
	}

	for (int i = 0; i < mod->nr_functions; i++) {
		strncpy(mod->functions[i]->path, mod->path,
		        sizeof(mod->functions[i]->path) - 1);
		mod->functions[i]->path[sizeof(mod->functions[i]->path) - 1] = '\0';
		mod->functions[i]->import_c = mod->import_c;
		mod->functions[i]->c_env = mod->c_env;
		mod->functions[i]->import_unsafe = mod->import_unsafe;
		mod->functions[i]->requires_import_unsafe = is_unsafe_prelude;
	}
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		strncpy(t->path, mod->path, sizeof(t->path) - 1);
		t->path[sizeof(t->path) - 1] = '\0';
		t->import_unsafe = mod->import_unsafe;
		t->c_env = mod->c_env;
		t->requires_import_unsafe = is_unsafe_prelude;
		for (int j = 0; j < t->nr_methods; j++) {
			strncpy(t->methods[j]->path, mod->path,
			        sizeof(t->methods[j]->path) - 1);
			t->methods[j]->path[sizeof(t->methods[j]->path) - 1] = '\0';
			t->methods[j]->import_c = mod->import_c;
			t->methods[j]->c_env = mod->c_env;
			t->methods[j]->import_unsafe = mod->import_unsafe;
		}
	}

	for (int i = 0; i < mod->nr_effects; i++) {
		struct effect_decl *e = mod->effects[i];
		strncpy(e->path, mod->path, sizeof(e->path) - 1);
		e->path[sizeof(e->path) - 1] = '\0';
		e->import_unsafe = mod->import_unsafe;
		e->c_env = mod->c_env;
		for (int j = 0; j < e->nr_operations; j++) {
			strncpy(e->operations[j]->path, mod->path,
			        sizeof(e->operations[j]->path) - 1);
			e->operations[j]->path[sizeof(e->operations[j]->path) - 1] = '\0';
			e->operations[j]->import_unsafe = mod->import_unsafe;
		}
	}
	for (int i = 0; i < mod->nr_interfaces; i++) {
		struct interface_decl *iface = mod->interfaces[i];
		strncpy(iface->path, mod->path, sizeof(iface->path) - 1);
		iface->path[sizeof(iface->path) - 1] = '\0';
		iface->import_unsafe = mod->import_unsafe;
		iface->c_env = mod->c_env;
	}
	for (int i = 0; i < mod->nr_consts; i++) {
		struct const_decl *cd = mod->consts[i];
		strncpy(cd->path, mod->path, sizeof(cd->path) - 1);
		cd->path[sizeof(cd->path) - 1] = '\0';
		cd->import_c = mod->import_c;
		cd->import_unsafe = mod->import_unsafe;
	}

	resolve_module_exports(mod);

	stream__close(stream);
	return mod;
}

static bool try_import_candidate(const char *dir,
                                 const char *name,
                                 const char *ext,
                                 char *out_path,
                                 size_t out_size)
{
	char candidate[PATH_MAX];
	if (snprintf(candidate, sizeof(candidate), "%s/%s%s", dir, name, ext) >= (int)sizeof(candidate)) {
		return false;
	}
	if (access(candidate, R_OK) != 0) {
		return false;
	}

	if (realpath(candidate, out_path)) {
		return true;
	}
	strncpy(out_path, candidate, out_size - 1);
	out_path[out_size - 1] = '\0';
	return true;
}

static bool resolve_bundled_dir(const char *env_var,
                                const char *dir_name,
                                const char *sub,
                                char *out_path,
                                size_t out_size)
{
	const char *env_dir = getenv(env_var);
	if (env_dir && env_dir[0] &&
	    try_import_candidate(env_dir, sub, ".hm", out_path, out_size)) {
		return true;
	}
	if (exe_dir[0]) {
		char bundled[PATH_MAX];
		if (snprintf(bundled, sizeof(bundled), "%s/../%s", exe_dir, dir_name) < (int)sizeof(bundled) &&
		    try_import_candidate(bundled, sub, ".hm", out_path, out_size)) {
			return true;
		}
		if (snprintf(bundled, sizeof(bundled), "%s/../share/hermit/%s", exe_dir, dir_name) < (int)sizeof(bundled) &&
		    try_import_candidate(bundled, sub, ".hm", out_path, out_size)) {
			return true;
		}
	}
	return false;
}

static bool path_under_dir(const char *resolved_path, const char *dir)
{
	char resolved_dir[PATH_MAX];
	if (!realpath(dir, resolved_dir)) {
		return false;
	}
	size_t len = strlen(resolved_dir);
	return strncmp(resolved_path, resolved_dir, len) == 0 &&
	       resolved_path[len] == '/';
}

static bool path_in_bundled_std(const char *resolved_path)
{
	const char *env_dir = getenv("HERMIT_STD");
	if (env_dir && env_dir[0] && path_under_dir(resolved_path, env_dir)) {
		return true;
	}
	if (exe_dir[0]) {
		char bundled[PATH_MAX];
		if (snprintf(bundled, sizeof(bundled), "%s/../std", exe_dir) < (int)sizeof(bundled) &&
		    path_under_dir(resolved_path, bundled)) {
			return true;
		}
		if (snprintf(bundled, sizeof(bundled), "%s/../share/hermit/std", exe_dir) < (int)sizeof(bundled) &&
		    path_under_dir(resolved_path, bundled)) {
			return true;
		}
	}
	return false;
}

/*
 * `import a.b.c` names the file a/b/c.hm under the directory of the entry
 * module, whichever module the import appears in. `import std.*` resolves
 * against `HERMIT_STD`, `<exe_dir>/../std`, or `<exe_dir>/../share/hermit/std`.
 */
static bool resolve_import_path(const char *import_name,
                                char *out_path,
                                size_t out_size)
{
	char relative[MAX_IMPORT_LEN];
	strncpy(relative, import_name, sizeof(relative) - 1);
	relative[sizeof(relative) - 1] = '\0';
	for (char *p = relative; *p; p++) {
		if (*p == '.') {
			*p = '/';
		}
	}
	if (strncmp(import_name, "std.", 4) == 0 &&
	    resolve_bundled_dir("HERMIT_STD", "std", relative + 4, out_path, out_size)) {
		return true;
	}
	return try_import_candidate(root_dir, relative, ".hm", out_path, out_size);
}

static bool module_has_function(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_functions; i++) {
		if (strcmp(mod->functions[i]->name, name) == 0) {
			return true;
		}
	}
	return false;
}

static void move_module_decls(struct module *dst, struct module *src)
{
	for (int i = 0; i < src->nr_types; i++) {
		struct type_decl *t = src->types[i];
		if (module__has_type(dst, t->name)) {
			error("duplicate type '%s' while importing %s", t->name, src->path);
		}
		module__add_type(dst, t);
		src->types[i] = NULL;
	}
	free(src->types);
	src->types = NULL;
	src->nr_types = 0;

	for (int i = 0; i < src->nr_functions; i++) {
		struct function_decl *func = src->functions[i];
		if (module_has_function(dst, func->name)) {
			error("duplicate function '%s' while importing %s", func->name, src->path);
		}
		module__add_function(dst, func);
		src->functions[i] = NULL;
	}

	free(src->functions);
	src->functions = NULL;
	src->nr_functions = 0;

	for (int i = 0; i < src->nr_effects; i++) {
		struct effect_decl *e = src->effects[i];
		if (module__lookup_effect(dst, e->name)) {
			error("duplicate effect '%s' while importing %s", e->name, src->path);
		}
		module__add_effect(dst, e);
		src->effects[i] = NULL;
	}
	free(src->effects);
	src->effects = NULL;
	src->nr_effects = 0;

	for (int i = 0; i < src->nr_interfaces; i++) {
		struct interface_decl *iface = src->interfaces[i];
		if (module__lookup_interface(dst, iface->name)) {
			error("duplicate interface '%s' while importing %s", iface->name, src->path);
		}
		module__add_interface(dst, iface);
		src->interfaces[i] = NULL;
	}
	free(src->interfaces);
	src->interfaces = NULL;
	src->nr_interfaces = 0;

	for (int i = 0; i < src->nr_consts; i++) {
		struct const_decl *cd = src->consts[i];
		if (module__lookup_const(dst, cd->name)) {
			error("duplicate const '%s' while importing %s", cd->name, src->path);
		}
		module__add_const(dst, cd);
		src->consts[i] = NULL;
	}
	free(src->consts);
	src->consts = NULL;
	src->nr_consts = 0;
}

static bool is_hosted_std_module(const char *import_name)
{
	return strcmp(import_name, "std.alloc") == 0 ||
	       strcmp(import_name, "std.fs") == 0 ||
	       strcmp(import_name, "std.process") == 0;
}

static void load_module_recursive(const char *path,
                                  bool is_prelude,
                                  bool is_unsafe_prelude,
                                  const struct string_list *cflags,
                                  struct module *amalgamated,
                                  struct string_list *loaded,
                                  struct string_list *loading)
{
	char resolved_path[PATH_MAX];
	if (!realpath(path, resolved_path)) {
		error("failed to open input file: %s", path);
	}

	if (string_list_contains(loaded, resolved_path)) {
		return;
	}
	if (string_list_contains(loading, resolved_path)) {
		error("circular import detected at %s", resolved_path);
	}

	string_list_push(loading, resolved_path);

	struct module *mod = parse_module_file(resolved_path, is_prelude, is_unsafe_prelude, cflags);
	amalgamated->import_c = amalgamated->import_c || mod->import_c;
	if (mod->c_env) {
		module__add_c_env(amalgamated, mod->c_env);
		for (int i = 0; i < mod->c_env->nr_headers; i++) {
			const struct c_header_import *h = &mod->c_env->headers[i];
			module__add_c_header(amalgamated, h->header, h->dir);
			if (h->resolved[0]) {
				for (int j = 0; j < amalgamated->nr_c_headers; j++) {
					if (strcmp(amalgamated->c_headers[j].header, h->header) == 0 &&
					    strcmp(amalgamated->c_headers[j].dir, h->dir) == 0) {
						snprintf(amalgamated->c_headers[j].resolved,
						         sizeof(amalgamated->c_headers[j].resolved),
						         "%s", h->resolved);
					}
				}
			}
		}
		mod->c_env = NULL;
	}

	for (int i = 0; i < mod->nr_imports; i++) {
		if (amalgamated->freestanding && is_hosted_std_module(mod->imports[i].name)) {
			error("%s: cannot import hosted module '%s' in --freestanding mode",
			      mod->path, mod->imports[i].name);
		}
		char import_path[PATH_MAX];
		if (!resolve_import_path(mod->imports[i].name, import_path, sizeof(import_path))) {
			error("%s: failed to resolve import '%s'", mod->path, mod->imports[i].name);
		}
		bool is_std = strncmp(mod->imports[i].name, "std.", 4) == 0;
		load_module_recursive(import_path, is_std, false, cflags, amalgamated, loaded, loading);
	}

	move_module_decls(amalgamated, mod);
	module__delete(mod);

	string_list_pop(loading);
	string_list_push(loaded, resolved_path);
}

/* The system C compiler, overridable with the CC environment variable. */
static const char *c_compiler(void)
{
	const char *cc = getenv("CC");
	return cc && cc[0] ? cc : "cc";
}

static bool has_suffix(const char *s, const char *suffix)
{
	size_t slen = strlen(s);
	size_t suflen = strlen(suffix);
	return slen >= suflen && strcmp(s + slen - suflen, suffix) == 0;
}

static bool is_c_or_object_input(const char *path)
{
	return has_suffix(path, ".c") || has_suffix(path, ".s") ||
	       has_suffix(path, ".S") || has_suffix(path, ".o") ||
	       has_suffix(path, ".a") || has_suffix(path, ".so") ||
	       has_suffix(path, ".dylib");
}

static void run_pkg_config(const char *flag, const char *pkg, struct string_list *out)
{
	int pipe_fds[2];
	if (pipe(pipe_fds) < 0) {
		error("failed to create pipe for pkg-config");
	}
	pid_t pid = fork();
	if (pid < 0) {
		error("failed to fork pkg-config");
	}
	if (pid == 0) {
		close(pipe_fds[0]);
		if (dup2(pipe_fds[1], STDOUT_FILENO) < 0) {
			perror("dup2");
			_exit(127);
		}
		close(pipe_fds[1]);
		execlp("pkg-config", "pkg-config", flag, pkg, (char *)NULL);
		perror("pkg-config");
		_exit(127);
	}
	close(pipe_fds[1]);

	size_t cap = 1024;
	size_t len = 0;
	char *buf = malloc(cap);
	if (!buf) {
		error("out of memory");
	}
	for (;;) {
		if (len + 512 > cap) {
			cap *= 2;
			char *nb = realloc(buf, cap);
			if (!nb) {
				error("out of memory");
			}
			buf = nb;
		}
		ssize_t n = read(pipe_fds[0], buf + len, cap - len - 1);
		if (n <= 0) {
			break;
		}
		len += (size_t)n;
	}
	close(pipe_fds[0]);
	buf[len] = '\0';

	int status = 0;
	if (waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		free(buf);
		error("pkg-config %s '%s' failed", flag, pkg);
	}

	char *p = buf;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
			p++;
		}
		if (!*p) {
			break;
		}
		char *start = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
			p++;
		}
		if (*p) {
			*p++ = '\0';
		}
		string_list_push(out, start);
	}
	free(buf);
}

static int build_with_cc(struct module *mod, const char *cc, const char *output_path,
                         const struct string_list *cflags,
                         const struct string_list *extra_inputs,
                         const struct string_list *ldflags,
                         bool compile_only)
{
	int pipe_fds[2];
	if (pipe(pipe_fds) < 0) {
		error("failed to create pipe for %s", cc);
	}

	pid_t pid = fork();
	if (pid < 0) {
		error("failed to fork %s process", cc);
	}

	if (pid == 0) {
		close(pipe_fds[1]);
		if (dup2(pipe_fds[0], STDIN_FILENO) < 0) {
			perror("dup2");
			_exit(127);
		}
		close(pipe_fds[0]);

		int max_args = 14 + cflags->nr_items + extra_inputs->nr_items + ldflags->nr_items;
		char **cc_argv = malloc(sizeof(char *) * max_args);
		if (!cc_argv) {
			_exit(127);
		}
		int n = 0;
		cc_argv[n++] = (char *)cc;
		for (int i = 0; i < cflags->nr_items; i++) {
			cc_argv[n++] = cflags->items[i];
		}
		if (mod->freestanding) {
			cc_argv[n++] = "-fno-stack-protector";
		}
		if (compile_only) {
			cc_argv[n++] = "-c";
		}
		cc_argv[n++] = "-x";
		cc_argv[n++] = "c";
		cc_argv[n++] = "-";
		if (!compile_only && extra_inputs->nr_items > 0) {
			cc_argv[n++] = "-x";
			cc_argv[n++] = "none";
			for (int i = 0; i < extra_inputs->nr_items; i++) {
				cc_argv[n++] = extra_inputs->items[i];
			}
		}
		cc_argv[n++] = "-o";
		cc_argv[n++] = (char *)output_path;
		if (!compile_only) {
			if (mod->freestanding) {
				cc_argv[n++] = "-nostdlib";
			}
			for (int i = 0; i < ldflags->nr_items; i++) {
				cc_argv[n++] = ldflags->items[i];
			}
		}
		cc_argv[n] = NULL;

		execvp(cc, cc_argv);
		perror(cc);
		_exit(127);
	}

	close(pipe_fds[0]);
	FILE *cc_input = fdopen(pipe_fds[1], "w");
	if (!cc_input) {
		close(pipe_fds[1]);
		error("failed to open %s stdin stream", cc);
	}

	emit_module(mod, cc_input);
	if (fclose(cc_input) != 0) {
		error("failed to write C source to %s", cc);
	}

	int status = 0;
	if (waitpid(pid, &status, 0) < 0) {
		error("failed to wait for %s", cc);
	}
	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	return 1;
}

int main(int argc, char *argv[])
{
	program = basename(argv[0]);

	enum compile_mode mode = MODE_BUILD;
	const char *input_file = NULL;
	const char *output_path = NULL;
	const char *inspect_header = NULL;
	const char *inspect_filter = NULL;
	bool freestanding = false;
	bool sanitizer_requested = false;
	struct string_list cflags = {0};
	struct string_list ldflags = {0};
	struct string_list extra_inputs = {0};

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--freestanding") == 0) {
			freestanding = true;
			continue;
		}
		if (strcmp(argv[i], "-c") == 0) {
			mode = MODE_COMPILE_OBJ;
			continue;
		}
		if (strcmp(argv[i], "-E") == 0 || strcmp(argv[i], "--emit-c") == 0) {
			mode = MODE_EMIT_C;
			continue;
		}
		if (strcmp(argv[i], "--dump-ir") == 0) {
			mode = MODE_DUMP_IR;
			continue;
		}
		if (strcmp(argv[i], "--check") == 0) {
			mode = MODE_CHECK;
			continue;
		}
		if (strcmp(argv[i], "--inspect-c") == 0) {
			if (i + 1 >= argc) {
				error("missing header name after --inspect-c");
			}
			mode = MODE_INSPECT_C;
			inspect_header = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--filter") == 0) {
			if (i + 1 >= argc) {
				error("missing filter string after --filter");
			}
			inspect_filter = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "-o") == 0) {
			if (i + 1 >= argc) {
				error("missing output path after -o");
			}
			output_path = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "-I") == 0) {
			if (i + 1 >= argc) {
				error("missing include directory after -I");
			}
			string_list_push(&cflags, "-I");
			string_list_push(&cflags, argv[++i]);
			continue;
		}
		if (strncmp(argv[i], "-I", 2) == 0 && argv[i][2] != '\0') {
			string_list_push(&cflags, argv[i]);
			continue;
		}
		if (strcmp(argv[i], "-D") == 0) {
			if (i + 1 >= argc) {
				error("missing macro definition after -D");
			}
			string_list_push(&cflags, "-D");
			string_list_push(&cflags, argv[++i]);
			continue;
		}
		if (strncmp(argv[i], "-D", 2) == 0 && argv[i][2] != '\0') {
			string_list_push(&cflags, argv[i]);
			continue;
		}
		if (strcmp(argv[i], "-L") == 0) {
			if (i + 1 >= argc) {
				error("missing library directory after -L");
			}
			string_list_push(&ldflags, "-L");
			string_list_push(&ldflags, argv[++i]);
			continue;
		}
		if (strncmp(argv[i], "-L", 2) == 0 && argv[i][2] != '\0') {
			string_list_push(&ldflags, argv[i]);
			continue;
		}
		if (strcmp(argv[i], "-l") == 0) {
			if (i + 1 >= argc) {
				error("missing library name after -l");
			}
			string_list_push(&ldflags, "-l");
			string_list_push(&ldflags, argv[++i]);
			continue;
		}
		if (strncmp(argv[i], "-l", 2) == 0 && argv[i][2] != '\0') {
			string_list_push(&ldflags, argv[i]);
			continue;
		}
		if (strcmp(argv[i], "-T") == 0) {
			if (i + 1 >= argc) {
				error("missing linker script after -T");
			}
			string_list_push(&ldflags, "-T");
			string_list_push(&ldflags, argv[++i]);
			continue;
		}
		if (strncmp(argv[i], "-T", 2) == 0 && argv[i][2] != '\0') {
			string_list_push(&ldflags, argv[i]);
			continue;
		}
		if (strncmp(argv[i], "-Wl,", 4) == 0) {
			if (argv[i][4] == '\0') {
				error("missing linker argument after -Wl,");
			}
			string_list_push(&ldflags, argv[i]);
			continue;
		}
		if (strncmp(argv[i], "-fsanitize=", 11) == 0) {
			if (argv[i][11] == '\0') {
				error("missing sanitizer name after -fsanitize=");
			}
			sanitizer_requested = true;
			string_list_push(&cflags, argv[i]);
			continue;
		}
		if (strcmp(argv[i], "--pkg-config") == 0) {
			if (i + 1 >= argc) {
				error("missing package name after --pkg-config");
			}
			const char *pkg = argv[++i];
			run_pkg_config("--cflags", pkg, &cflags);
			run_pkg_config("--libs", pkg, &ldflags);
			continue;
		}
		if (argv[i][0] == '-') {
			error("unknown option: %s", argv[i]);
		}
		if (is_c_or_object_input(argv[i])) {
			string_list_push(&extra_inputs, argv[i]);
			continue;
		}
		if (input_file) {
			error("multiple input files are not supported");
		}
		input_file = argv[i];
	}

	if (freestanding) {
		string_list_push(&cflags, "-ffreestanding");
	}
	if (sanitizer_requested) {
		string_list_push(&cflags, "-g");
	}

	if (mode == MODE_INSPECT_C) {
		struct c_header_import h = {0};
		snprintf(h.header, sizeof(h.header), "%s", inspect_header);
		if (!getcwd(h.dir, sizeof(h.dir))) {
			h.dir[0] = '\0';
		}
		struct c_env *env = c_env__load(&h, 1, cflags.items, cflags.nr_items);
		c_env__inspect(env, inspect_filter, stdout);
		c_env__delete(env);
		string_list_delete(&cflags);
		string_list_delete(&ldflags);
		string_list_delete(&extra_inputs);
		return 0;
	}

	if (!input_file) {
		error("no input file");
	}
	if (mode == MODE_COMPILE_OBJ && extra_inputs.nr_items > 0) {
		error("cannot combine -c with extra input files");
	}
	char default_obj_path[PATH_MAX];
	if (mode == MODE_BUILD && !output_path) {
		output_path = "a.out";
	} else if (mode == MODE_COMPILE_OBJ && !output_path) {
		char input_copy[PATH_MAX];
		snprintf(input_copy, sizeof(input_copy), "%s", input_file);
		char *base = basename(input_copy);
		size_t blen = strlen(base);
		if (blen > 3 && strcmp(base + blen - 3, ".hm") == 0) {
			base[blen - 3] = '\0';
		}
		snprintf(default_obj_path, sizeof(default_obj_path), "%s.o", base);
		output_path = default_obj_path;
	}

	struct module *mod = module__new();
	mod->freestanding = freestanding;
	struct string_list loaded = {0};
	struct string_list loading = {0};

	char resolved_exe[PATH_MAX];
	ssize_t exe_len = readlink("/proc/self/exe", resolved_exe, sizeof(resolved_exe) - 1);
	if (exe_len > 0) {
		resolved_exe[exe_len] = '\0';
		strncpy(exe_dir, dirname(resolved_exe), sizeof(exe_dir) - 1);
		exe_dir[sizeof(exe_dir) - 1] = '\0';
	} else if (realpath(argv[0], resolved_exe)) {
		strncpy(exe_dir, dirname(resolved_exe), sizeof(exe_dir) - 1);
		exe_dir[sizeof(exe_dir) - 1] = '\0';
	}

	char resolved_input[PATH_MAX];
	char entry_path[PATH_MAX];
	if (!realpath(input_file, resolved_input)) {
		error("failed to open input file: %s", input_file);
	}
	snprintf(entry_path, sizeof(entry_path), "%s", resolved_input);
	strncpy(root_dir, dirname(resolved_input), sizeof(root_dir) - 1);
	root_dir[sizeof(root_dir) - 1] = '\0';

	const char *prelude_modules[] = { "unsafe", "allocator", "eq", "slice" };
	for (size_t i = 0; i < sizeof(prelude_modules) / sizeof(prelude_modules[0]); i++) {
		char prelude_path[PATH_MAX];
		if (!resolve_bundled_dir("HERMIT_PRELUDE", "prelude", prelude_modules[i],
		                         prelude_path, sizeof(prelude_path))) {
			error("failed to locate prelude/%s.hm (set HERMIT_PRELUDE if needed)",
			      prelude_modules[i]);
		}
		load_module_recursive(prelude_path, true,
		                      strcmp(prelude_modules[i], "unsafe") == 0,
		                      &cflags, mod, &loaded, &loading);
	}

	load_module_recursive(input_file, path_in_bundled_std(entry_path), false,
	                      &cflags, mod, &loaded, &loading);
	strncpy(mod->path, entry_path, sizeof(mod->path) - 1);
	mod->path[sizeof(mod->path) - 1] = '\0';

	if (mode == MODE_DUMP_IR) {
		check_module_no_lower(mod);
		if (output_path) {
			FILE *out = fopen(output_path, "w");
			if (!out) {
				error("failed to open output file: %s", output_path);
			}
			dump_ir_module(mod, out);
			if (fclose(out) != 0) {
				error("failed to write output file: %s", output_path);
			}
		} else {
			dump_ir_module(mod, stdout);
		}
		module__delete(mod);
		string_list_delete(&loaded);
		string_list_delete(&loading);
		string_list_delete(&cflags);
		string_list_delete(&ldflags);
		string_list_delete(&extra_inputs);
		return 0;
	}
	strncpy(mod->path, input_file, sizeof(mod->path) - 1);
	mod->path[sizeof(mod->path) - 1] = '\0';
	check_module(mod);

	if (mode == MODE_CHECK) {
		/* Parse and type check only. */
	} else if (mode == MODE_BUILD || mode == MODE_COMPILE_OBJ) {
		const char *cc = c_compiler();
		int exit_code = build_with_cc(mod, cc, output_path, &cflags, &extra_inputs, &ldflags,
		                              mode == MODE_COMPILE_OBJ);
		if (exit_code != 0) {
			error("%s failed with exit code %d", cc, exit_code);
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
	string_list_delete(&loaded);
	string_list_delete(&loading);
	string_list_delete(&cflags);
	string_list_delete(&ldflags);
	string_list_delete(&extra_inputs);
	return 0;
}

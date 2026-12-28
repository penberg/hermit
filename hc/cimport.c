#include "hc.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ======================================================================== */
/* Arena-backed minimal JSON parser (for `clang -Xclang -ast-dump=json`)    */
/* ======================================================================== */

enum json_kind {
	JSON_NULL,
	JSON_BOOL,
	JSON_NUM,
	JSON_STR,
	JSON_ARR,
	JSON_OBJ,
};

struct json_val;

struct json_kv {
	const char *key;
	struct json_val *val;
};

struct json_val {
	enum json_kind kind;
	union {
		bool b;
		double num;
		const char *str;
		struct {
			struct json_val **items;
			int len;
		} arr;
		struct {
			struct json_kv *entries;
			int len;
		} obj;
	};
};

struct arena_chunk {
	struct arena_chunk *next;
	size_t used;
	size_t cap;
	char data[];
};

struct arena {
	struct arena_chunk *head;
};

static void *arena_alloc(struct arena *a, size_t n)
{
	n = (n + 7) & ~(size_t)7;
	if (!a->head || a->head->used + n > a->head->cap) {
		size_t cap = n > (256 * 1024) ? n : (256 * 1024);
		struct arena_chunk *ch = malloc(sizeof(*ch) + cap);
		if (!ch) {
			error("out of memory");
		}
		ch->next = a->head;
		ch->used = 0;
		ch->cap = cap;
		a->head = ch;
	}
	void *p = a->head->data + a->head->used;
	a->head->used += n;
	return p;
}

static void arena_free(struct arena *a)
{
	struct arena_chunk *ch = a->head;
	while (ch) {
		struct arena_chunk *next = ch->next;
		free(ch);
		ch = next;
	}
	a->head = NULL;
}

struct json_parser {
	const char *p;
	struct arena *a;
};

static void json_skip_ws(struct json_parser *jp)
{
	while (*jp->p == ' ' || *jp->p == '\t' || *jp->p == '\r' || *jp->p == '\n') {
		jp->p++;
	}
}

static const char *json_parse_str(struct json_parser *jp)
{
	if (*jp->p != '"') {
		return NULL;
	}
	jp->p++;
	const char *start = jp->p;
	size_t cap = 64;
	size_t len = 0;
	/* Fast path for strings without escapes. */
	const char *scan = start;
	while (*scan && *scan != '"' && *scan != '\\') {
		scan++;
	}
	if (*scan == '"') {
		size_t n = (size_t)(scan - start);
		char *out = arena_alloc(jp->a, n + 1);
		memcpy(out, start, n);
		out[n] = '\0';
		jp->p = scan + 1;
		return out;
	}

	char *buf = malloc(cap);
	if (!buf) {
		error("out of memory");
	}
	while (*jp->p && *jp->p != '"') {
		if (len + 8 > cap) {
			cap *= 2;
			char *nb = realloc(buf, cap);
			if (!nb) {
				error("out of memory");
			}
			buf = nb;
		}
		if (*jp->p == '\\') {
			jp->p++;
			switch (*jp->p) {
			case '"': buf[len++] = '"'; jp->p++; break;
			case '\\': buf[len++] = '\\'; jp->p++; break;
			case '/': buf[len++] = '/'; jp->p++; break;
			case 'b': buf[len++] = '\b'; jp->p++; break;
			case 'f': buf[len++] = '\f'; jp->p++; break;
			case 'n': buf[len++] = '\n'; jp->p++; break;
			case 'r': buf[len++] = '\r'; jp->p++; break;
			case 't': buf[len++] = '\t'; jp->p++; break;
			case 'u': {
				unsigned int code = 0;
				jp->p++;
				for (int i = 0; i < 4 && isxdigit((unsigned char)*jp->p); i++) {
					char c = *jp->p++;
					code <<= 4;
					if (c >= '0' && c <= '9') code |= (unsigned int)(c - '0');
					else if (c >= 'a' && c <= 'f') code |= (unsigned int)(c - 'a' + 10);
					else code |= (unsigned int)(c - 'A' + 10);
				}
				if (code < 0x80) {
					buf[len++] = (char)code;
				} else {
					buf[len++] = '?';
				}
				break;
			}
			default:
				if (*jp->p) {
					buf[len++] = *jp->p++;
				}
				break;
			}
		} else {
			buf[len++] = *jp->p++;
		}
	}
	if (*jp->p == '"') {
		jp->p++;
	}
	char *out = arena_alloc(jp->a, len + 1);
	memcpy(out, buf, len);
	out[len] = '\0';
	free(buf);
	return out;
}

static struct json_val *json_parse_val(struct json_parser *jp);

static struct json_val *json_parse_arr(struct json_parser *jp)
{
	jp->p++; /* '[' */
	json_skip_ws(jp);
	struct json_val *v = arena_alloc(jp->a, sizeof(*v));
	v->kind = JSON_ARR;
	v->arr.items = NULL;
	v->arr.len = 0;
	if (*jp->p == ']') {
		jp->p++;
		return v;
	}
	int cap = 16;
	int len = 0;
	struct json_val **tmp = malloc(sizeof(*tmp) * cap);
	if (!tmp) {
		error("out of memory");
	}
	for (;;) {
		json_skip_ws(jp);
		struct json_val *elem = json_parse_val(jp);
		if (!elem) {
			free(tmp);
			return NULL;
		}
		if (len >= cap) {
			cap *= 2;
			struct json_val **nt = realloc(tmp, sizeof(*tmp) * cap);
			if (!nt) {
				error("out of memory");
			}
			tmp = nt;
		}
		tmp[len++] = elem;
		json_skip_ws(jp);
		if (*jp->p == ',') {
			jp->p++;
			continue;
		}
		if (*jp->p == ']') {
			jp->p++;
			break;
		}
		free(tmp);
		return NULL;
	}
	v->arr.items = arena_alloc(jp->a, sizeof(*tmp) * len);
	memcpy(v->arr.items, tmp, sizeof(*tmp) * len);
	v->arr.len = len;
	free(tmp);
	return v;
}

static struct json_val *json_parse_obj(struct json_parser *jp)
{
	jp->p++; /* '{' */
	json_skip_ws(jp);
	struct json_val *v = arena_alloc(jp->a, sizeof(*v));
	v->kind = JSON_OBJ;
	v->obj.entries = NULL;
	v->obj.len = 0;
	if (*jp->p == '}') {
		jp->p++;
		return v;
	}
	int cap = 16;
	int len = 0;
	struct json_kv *tmp = malloc(sizeof(*tmp) * cap);
	if (!tmp) {
		error("out of memory");
	}
	for (;;) {
		json_skip_ws(jp);
		const char *key = json_parse_str(jp);
		if (!key) {
			free(tmp);
			return NULL;
		}
		json_skip_ws(jp);
		if (*jp->p != ':') {
			free(tmp);
			return NULL;
		}
		jp->p++;
		json_skip_ws(jp);
		struct json_val *val = json_parse_val(jp);
		if (!val) {
			free(tmp);
			return NULL;
		}
		if (len >= cap) {
			cap *= 2;
			struct json_kv *nt = realloc(tmp, sizeof(*tmp) * cap);
			if (!nt) {
				error("out of memory");
			}
			tmp = nt;
		}
		tmp[len].key = key;
		tmp[len].val = val;
		len++;
		json_skip_ws(jp);
		if (*jp->p == ',') {
			jp->p++;
			continue;
		}
		if (*jp->p == '}') {
			jp->p++;
			break;
		}
		free(tmp);
		return NULL;
	}
	v->obj.entries = arena_alloc(jp->a, sizeof(*tmp) * len);
	memcpy(v->obj.entries, tmp, sizeof(*tmp) * len);
	v->obj.len = len;
	free(tmp);
	return v;
}

static struct json_val *json_parse_val(struct json_parser *jp)
{
	json_skip_ws(jp);
	if (*jp->p == '{') return json_parse_obj(jp);
	if (*jp->p == '[') return json_parse_arr(jp);
	if (*jp->p == '"') {
		const char *s = json_parse_str(jp);
		if (!s) return NULL;
		struct json_val *v = arena_alloc(jp->a, sizeof(*v));
		v->kind = JSON_STR;
		v->str = s;
		return v;
	}
	if (strncmp(jp->p, "true", 4) == 0) {
		jp->p += 4;
		struct json_val *v = arena_alloc(jp->a, sizeof(*v));
		v->kind = JSON_BOOL;
		v->b = true;
		return v;
	}
	if (strncmp(jp->p, "false", 5) == 0) {
		jp->p += 5;
		struct json_val *v = arena_alloc(jp->a, sizeof(*v));
		v->kind = JSON_BOOL;
		v->b = false;
		return v;
	}
	if (strncmp(jp->p, "null", 4) == 0) {
		jp->p += 4;
		struct json_val *v = arena_alloc(jp->a, sizeof(*v));
		v->kind = JSON_NULL;
		return v;
	}
	if (*jp->p == '-' || isdigit((unsigned char)*jp->p)) {
		char *end = NULL;
		double num = strtod(jp->p, &end);
		if (end == jp->p) return NULL;
		jp->p = end;
		struct json_val *v = arena_alloc(jp->a, sizeof(*v));
		v->kind = JSON_NUM;
		v->num = num;
		return v;
	}
	return NULL;
}

static const struct json_val *json_get(const struct json_val *obj, const char *key)
{
	if (!obj || obj->kind != JSON_OBJ) {
		return NULL;
	}
	for (int i = 0; i < obj->obj.len; i++) {
		if (strcmp(obj->obj.entries[i].key, key) == 0) {
			return obj->obj.entries[i].val;
		}
	}
	return NULL;
}

static const char *json_get_str(const struct json_val *obj, const char *key)
{
	const struct json_val *v = json_get(obj, key);
	return (v && v->kind == JSON_STR) ? v->str : NULL;
}

static bool json_get_bool(const struct json_val *obj, const char *key)
{
	const struct json_val *v = json_get(obj, key);
	return (v && v->kind == JSON_BOOL) ? v->b : false;
}

/* ======================================================================== */
/* Subprocess helper (writes input to temp file to avoid pipe deadlocks)    */
/* ======================================================================== */

static const char *clang_binary(void)
{
	const char *env = getenv("HC_CLANG");
	return env && env[0] ? env : "clang";
}

static char *read_all_fd(int fd)
{
	size_t cap = 65536;
	size_t len = 0;
	char *buf = malloc(cap);
	if (!buf) {
		error("out of memory");
	}
	for (;;) {
		if (len + 16384 > cap) {
			cap *= 2;
			char *nb = realloc(buf, cap);
			if (!nb) {
				error("out of memory");
			}
			buf = nb;
		}
		ssize_t n = read(fd, buf + len, cap - len - 1);
		if (n < 0) {
			if (errno == EINTR) continue;
			break;
		}
		if (n == 0) break;
		len += (size_t)n;
	}
	buf[len] = '\0';
	return buf;
}

static int run_clang_with_input(char *const *argv, const char *input_text,
                                char **stdout_out, char **stderr_out)
{
	char tmp_in[] = "/tmp/hc_cimport_in_XXXXXX";
	int in_fd = mkstemp(tmp_in);
	if (in_fd < 0) {
		error("failed to create temporary input file for clang");
	}
	size_t in_len = strlen(input_text);
	size_t written = 0;
	while (written < in_len) {
		ssize_t n = write(in_fd, input_text + written, in_len - written);
		if (n < 0) {
			if (errno == EINTR) continue;
			close(in_fd);
			unlink(tmp_in);
			error("failed to write temporary input file for clang");
		}
		written += (size_t)n;
	}
	lseek(in_fd, 0, SEEK_SET);

	char tmp_err[] = "/tmp/hc_cimport_err_XXXXXX";
	int err_fd = mkstemp(tmp_err);
	if (err_fd < 0) {
		close(in_fd);
		unlink(tmp_in);
		error("failed to create temporary stderr file for clang");
	}

	int out_pipe[2];
	if (pipe(out_pipe) < 0) {
		close(in_fd);
		close(err_fd);
		unlink(tmp_in);
		unlink(tmp_err);
		error("failed to create pipe for clang");
	}

	pid_t pid = fork();
	if (pid < 0) {
		close(in_fd);
		close(err_fd);
		close(out_pipe[0]);
		close(out_pipe[1]);
		unlink(tmp_in);
		unlink(tmp_err);
		error("failed to fork clang");
	}
	if (pid == 0) {
		dup2(in_fd, STDIN_FILENO);
		dup2(out_pipe[1], STDOUT_FILENO);
		dup2(err_fd, STDERR_FILENO);
		close(in_fd);
		close(err_fd);
		close(out_pipe[0]);
		close(out_pipe[1]);
		execvp(argv[0], argv);
		perror(argv[0]);
		_exit(127);
	}

	close(in_fd);
	close(out_pipe[1]);
	char *out_buf = read_all_fd(out_pipe[0]);
	close(out_pipe[0]);

	int status = 0;
	waitpid(pid, &status, 0);

	lseek(err_fd, 0, SEEK_SET);
	char *err_buf = read_all_fd(err_fd);
	close(err_fd);
	unlink(tmp_in);
	unlink(tmp_err);

	if (stdout_out) {
		*stdout_out = out_buf;
	} else {
		free(out_buf);
	}
	if (stderr_out) {
		*stderr_out = err_buf;
	} else {
		free(err_buf);
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* ======================================================================== */
/* c_env helpers                                                            */
/* ======================================================================== */

static struct c_env *c_env__new(void)
{
	struct c_env *env = calloc(1, sizeof(*env));
	if (!env) {
		error("out of memory");
	}
	return env;
}

void c_env__delete(struct c_env *env)
{
	if (!env) {
		return;
	}
	for (int i = 0; i < env->nr_records; i++) {
		free(env->records[i].fields);
	}
	free(env->headers);
	free(env->funcs);
	free(env->records);
	free(env->aliases);
	free(env->consts);
	free(env->vars);
	free(env);
}

const struct c_func_decl *c_env__lookup_func(const struct c_env *env, const char *name)
{
	if (!env) return NULL;
	for (int i = 0; i < env->nr_funcs; i++) {
		if (strcmp(env->funcs[i].name, name) == 0) {
			return &env->funcs[i];
		}
	}
	return NULL;
}

const struct c_record_decl *c_env__lookup_record(const struct c_env *env, const char *name)
{
	if (!env) return NULL;
	for (int i = 0; i < env->nr_records; i++) {
		if (strcmp(env->records[i].name, name) == 0) {
			return &env->records[i];
		}
	}
	return NULL;
}

const struct c_type_alias *c_env__lookup_alias(const struct c_env *env, const char *name)
{
	if (!env) return NULL;
	for (int i = 0; i < env->nr_aliases; i++) {
		if (strcmp(env->aliases[i].name, name) == 0) {
			return &env->aliases[i];
		}
	}
	return NULL;
}

const struct c_const_decl *c_env__lookup_const(const struct c_env *env, const char *name)
{
	if (!env) return NULL;
	for (int i = 0; i < env->nr_consts; i++) {
		if (strcmp(env->consts[i].name, name) == 0) {
			return &env->consts[i];
		}
	}
	return NULL;
}

const struct c_var_decl *c_env__lookup_var(const struct c_env *env, const char *name)
{
	if (!env) return NULL;
	for (int i = 0; i < env->nr_vars; i++) {
		if (strcmp(env->vars[i].name, name) == 0) {
			return &env->vars[i];
		}
	}
	return NULL;
}

static struct c_record_decl *c_env_upsert_record(struct c_env *env, const char *name)
{
	for (int i = 0; i < env->nr_records; i++) {
		if (strcmp(env->records[i].name, name) == 0) {
			return &env->records[i];
		}
	}
	env->records = realloc(env->records, sizeof(*env->records) * (env->nr_records + 1));
	if (!env->records) error("out of memory");
	struct c_record_decl *r = &env->records[env->nr_records++];
	memset(r, 0, sizeof(*r));
	snprintf(r->name, sizeof(r->name), "%s", name);
	return r;
}

static void c_record_add_field(struct c_record_decl *r, const char *name, struct type_ref ty)
{
	for (int i = 0; i < r->nr_fields; i++) {
		if (strcmp(r->fields[i].name, name) == 0) {
			return;
		}
	}
	r->fields = realloc(r->fields, sizeof(*r->fields) * (r->nr_fields + 1));
	if (!r->fields) error("out of memory");
	struct c_field_decl *f = &r->fields[r->nr_fields++];
	memset(f, 0, sizeof(*f));
	snprintf(f->name, sizeof(f->name), "%s", name);
	f->type = ty;
}

static void c_env_add_alias(struct c_env *env, const char *name, struct type_ref target)
{
	for (int i = 0; i < env->nr_aliases; i++) {
		if (strcmp(env->aliases[i].name, name) == 0) {
			env->aliases[i].target = target;
			return;
		}
	}
	env->aliases = realloc(env->aliases, sizeof(*env->aliases) * (env->nr_aliases + 1));
	if (!env->aliases) error("out of memory");
	struct c_type_alias *a = &env->aliases[env->nr_aliases++];
	memset(a, 0, sizeof(*a));
	snprintf(a->name, sizeof(a->name), "%s", name);
	a->target = target;
}

static void c_env_add_const(struct c_env *env, const char *name,
                            enum c_const_kind kind, struct type_ref type)
{
	for (int i = 0; i < env->nr_consts; i++) {
		if (strcmp(env->consts[i].name, name) == 0) {
			return;
		}
	}
	env->consts = realloc(env->consts, sizeof(*env->consts) * (env->nr_consts + 1));
	if (!env->consts) error("out of memory");
	struct c_const_decl *c = &env->consts[env->nr_consts++];
	memset(c, 0, sizeof(*c));
	snprintf(c->name, sizeof(c->name), "%s", name);
	c->kind = kind;
	c->type = type;
}

static void c_env_add_var(struct c_env *env, const char *name, struct type_ref type)
{
	for (int i = 0; i < env->nr_vars; i++) {
		if (strcmp(env->vars[i].name, name) == 0) {
			env->vars[i].type = type;
			return;
		}
	}
	env->vars = realloc(env->vars, sizeof(*env->vars) * (env->nr_vars + 1));
	if (!env->vars) error("out of memory");
	struct c_var_decl *v = &env->vars[env->nr_vars++];
	memset(v, 0, sizeof(*v));
	snprintf(v->name, sizeof(v->name), "%s", name);
	v->type = type;
}

static struct c_func_decl *c_env_upsert_func(struct c_env *env, const char *name)
{
	for (int i = 0; i < env->nr_funcs; i++) {
		if (strcmp(env->funcs[i].name, name) == 0) {
			return &env->funcs[i];
		}
	}
	env->funcs = realloc(env->funcs, sizeof(*env->funcs) * (env->nr_funcs + 1));
	if (!env->funcs) error("out of memory");
	struct c_func_decl *f = &env->funcs[env->nr_funcs++];
	memset(f, 0, sizeof(*f));
	snprintf(f->name, sizeof(f->name), "%s", name);
	return f;
}

/* ======================================================================== */
/* Clang AST -> Hermit type mapping                                         */
/* ======================================================================== */

struct raw_record {
	const char *id;
	const char *tag_name;     /* empty for anonymous struct/union */
	const char *typedef_name; /* set if typedef'd */
	bool is_union;
	bool complete;
	const struct json_val *node;
};

struct raw_typedef {
	const char *id;
	const char *name;
	const char *qual;
	const char *desugared;
	const char *record_id;    /* non-NULL if directly aliases a RecordDecl */
	bool is_enum;
};

struct ast_ctx {
	struct raw_record *records;
	int nr_records;
	struct raw_typedef *typedefs;
	int nr_typedefs;
	const char **enum_tags;
	int nr_enum_tags;
};

static struct raw_record *ast_find_record_by_id(struct ast_ctx *ctx, const char *id)
{
	if (!id) return NULL;
	for (int i = 0; i < ctx->nr_records; i++) {
		if (ctx->records[i].id && strcmp(ctx->records[i].id, id) == 0) {
			return &ctx->records[i];
		}
	}
	return NULL;
}

static struct raw_record *ast_find_record_by_tag(struct ast_ctx *ctx, bool is_union,
                                                 const char *tag_name)
{
	if (!tag_name || !tag_name[0]) return NULL;
	struct raw_record *best = NULL;
	for (int i = 0; i < ctx->nr_records; i++) {
		if (ctx->records[i].is_union == is_union &&
		    ctx->records[i].tag_name &&
		    strcmp(ctx->records[i].tag_name, tag_name) == 0) {
			if (!best || ctx->records[i].complete) {
				best = &ctx->records[i];
			}
		}
	}
	return best;
}

static struct raw_typedef *ast_find_typedef_by_name(struct ast_ctx *ctx, const char *name)
{
	for (int i = ctx->nr_typedefs - 1; i >= 0; i--) {
		if (strcmp(ctx->typedefs[i].name, name) == 0) {
			return &ctx->typedefs[i];
		}
	}
	return NULL;
}

static const char *record_hermit_name(const struct raw_record *r)
{
	if (r->typedef_name && r->typedef_name[0]) {
		return r->typedef_name;
	}
	if (r->tag_name && r->tag_name[0]) {
		return r->tag_name;
	}
	return NULL;
}

static void record_c_spelling(const struct raw_record *r, char *out, size_t size)
{
	if (r->typedef_name && r->typedef_name[0]) {
		snprintf(out, size, "%s", r->typedef_name);
	} else {
		snprintf(out, size, "%s %s", r->is_union ? "union" : "struct", r->tag_name);
	}
}

static bool is_valid_hermit_c_name(const char *name)
{
	if (!name || !name[0]) return false;
	if (strlen(name) >= MAX_IDENT_LEN) return false;
	if (!isalpha((unsigned char)name[0]) && name[0] != '_') return false;
	for (const char *p = name + 1; *p; p++) {
		if (!isalnum((unsigned char)*p) && *p != '_') return false;
	}
	return true;
}

static void trim_and_strip_qualifiers(const char *src, char *dst, size_t size,
                                      bool *saw_const)
{
	/* Tokenize and drop volatile/restrict/nullability; track leading/trailing const. */
	char tmp[MAX_TYPE_NAME * 2];
	snprintf(tmp, sizeof(tmp), "%s", src);

	/* Strip leading/trailing whitespace. */
	char *s = tmp;
	while (*s && isspace((unsigned char)*s)) s++;
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';

	/* Strip trailing qualifiers that follow the type (e.g. `int *restrict`, `void *const`). */
	for (;;) {
		bool stripped = false;
		const char *suffixes[] = {
			" restrict", " __restrict", " __restrict__",
			" _Nullable", " _Nonnull", " _Null_unspecified",
			" volatile", " const",
		};
		for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
			size_t slen = strlen(suffixes[i]);
			if (len >= slen && strcmp(s + len - slen, suffixes[i]) == 0) {
				if (strcmp(suffixes[i], " const") == 0 && saw_const) {
					*saw_const = true;
				}
				len -= slen;
				s[len] = '\0';
				while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
				stripped = true;
				break;
			}
		}
		/* Also handle `*restrict` with no space before qualifier. */
		const char *attached[] = { "restrict", "__restrict__", "__restrict" };
		if (!stripped) {
			for (size_t i = 0; i < sizeof(attached) / sizeof(attached[0]); i++) {
				size_t slen = strlen(attached[i]);
				if (len > slen && strcmp(s + len - slen, attached[i]) == 0 &&
				    s[len - slen - 1] == '*') {
					len -= slen;
					s[len] = '\0';
					while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
					stripped = true;
					break;
				}
			}
		}
		if (!stripped) break;
	}

	/* Strip leading qualifiers (const / volatile / restrict). */
	for (;;) {
		if (strncmp(s, "const ", 6) == 0) {
			if (saw_const) *saw_const = true;
			s += 6;
		} else if (strncmp(s, "volatile ", 9) == 0) {
			s += 9;
		} else if (strncmp(s, "restrict ", 9) == 0) {
			s += 9;
		} else if (strncmp(s, "__restrict ", 11) == 0) {
			s += 11;
		} else {
			break;
		}
		while (*s && isspace((unsigned char)*s)) s++;
	}

	snprintf(dst, size, "%s", s);
}

static bool map_builtin_scalar(const char *s, struct type_ref *out)
{
	memset(out, 0, sizeof(*out));
	if (strcmp(s, "void") == 0) { out->primitive = TYPE_VOID; return true; }
	if (strcmp(s, "_Bool") == 0 || strcmp(s, "bool") == 0) { out->primitive = TYPE_C_BOOL; return true; }
	if (strcmp(s, "size_t") == 0 || strcmp(s, "__size_t") == 0) { out->primitive = TYPE_C_SIZET; return true; }
	if (strcmp(s, "ptrdiff_t") == 0 || strcmp(s, "__ptrdiff_t") == 0) { out->primitive = TYPE_C_PTRDIFFT; return true; }
	if (strcmp(s, "int8_t") == 0) { out->primitive = TYPE_I8; return true; }
	if (strcmp(s, "int16_t") == 0) { out->primitive = TYPE_I16; return true; }
	if (strcmp(s, "int32_t") == 0) { out->primitive = TYPE_I32; return true; }
	if (strcmp(s, "int64_t") == 0) { out->primitive = TYPE_I64; return true; }
	if (strcmp(s, "intptr_t") == 0) { out->primitive = TYPE_ISIZE; return true; }
	if (strcmp(s, "uint8_t") == 0) { out->primitive = TYPE_U8; return true; }
	if (strcmp(s, "uint16_t") == 0) { out->primitive = TYPE_U16; return true; }
	if (strcmp(s, "uint32_t") == 0) { out->primitive = TYPE_U32; return true; }
	if (strcmp(s, "uint64_t") == 0) { out->primitive = TYPE_U64; return true; }
	if (strcmp(s, "uintptr_t") == 0) { out->primitive = TYPE_USIZE; return true; }
	if (strcmp(s, "char") == 0) { out->primitive = TYPE_C_CHAR; return true; }
	if (strcmp(s, "signed char") == 0) { out->primitive = TYPE_C_SCHAR; return true; }
	if (strcmp(s, "unsigned char") == 0) { out->primitive = TYPE_C_UCHAR; return true; }
	if (strcmp(s, "short") == 0 || strcmp(s, "short int") == 0 ||
	    strcmp(s, "signed short") == 0 || strcmp(s, "signed short int") == 0) {
		out->primitive = TYPE_C_SHORT;
		return true;
	}
	if (strcmp(s, "unsigned short") == 0 || strcmp(s, "unsigned short int") == 0) {
		out->primitive = TYPE_C_USHORT;
		return true;
	}
	if (strcmp(s, "int") == 0 || strcmp(s, "signed") == 0 || strcmp(s, "signed int") == 0) {
		out->primitive = TYPE_C_INT;
		return true;
	}
	if (strcmp(s, "unsigned") == 0 || strcmp(s, "unsigned int") == 0) {
		out->primitive = TYPE_C_UINT;
		return true;
	}
	if (strcmp(s, "long") == 0 || strcmp(s, "long int") == 0 ||
	    strcmp(s, "signed long") == 0 || strcmp(s, "signed long int") == 0) {
		out->primitive = TYPE_C_LONG;
		return true;
	}
	if (strcmp(s, "unsigned long") == 0 || strcmp(s, "unsigned long int") == 0) {
		out->primitive = TYPE_C_ULONG;
		return true;
	}
	if (strcmp(s, "long long") == 0 || strcmp(s, "long long int") == 0 ||
	    strcmp(s, "signed long long") == 0 || strcmp(s, "signed long long int") == 0) {
		out->primitive = TYPE_C_LONGLONG;
		return true;
	}
	if (strcmp(s, "unsigned long long") == 0 || strcmp(s, "unsigned long long int") == 0) {
		out->primitive = TYPE_C_ULONGLONG;
		return true;
	}
	if (strcmp(s, "float") == 0) { out->primitive = TYPE_C_FLOAT; return true; }
	if (strcmp(s, "double") == 0) { out->primitive = TYPE_C_DOUBLE; return true; }
	return false;
}

static bool map_c_type_depth(const char *qual, const char *desugared,
                             struct ast_ctx *ctx, struct type_ref *out, int depth);

static bool map_c_type(const char *qual, const char *desugared,
                       struct ast_ctx *ctx, struct type_ref *out)
{
	return map_c_type_depth(qual, desugared, ctx, out, 0);
}

static bool map_c_type_depth(const char *qual, const char *desugared,
                             struct ast_ctx *ctx, struct type_ref *out, int depth)
{
	if (!qual || !qual[0] || depth > 16) {
		return false;
	}

	/* Strip qualifiers on the outer type (for `const char *`, `const` belongs
	 * to the pointee, NOT the pointer itself, so inspect pointer suffix first!). */
	char clean[MAX_TYPE_NAME * 2];
	snprintf(clean, sizeof(clean), "%s", qual);
	/* Trim trailing whitespace and trailing pointer qualifiers (restrict/volatile/const after '*'). */
	char *s = clean;
	while (*s && isspace((unsigned char)*s)) s++;
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';

	/* Strip trailing restrict / nullability / const-pointer qualifiers after '*'. */
	for (;;) {
		bool stripped = false;
		const char *suffixes[] = {
			" restrict", " __restrict", " __restrict__",
			" _Nullable", " _Nonnull", " _Null_unspecified",
			" volatile",
		};
		for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
			size_t slen = strlen(suffixes[i]);
			if (len >= slen && strcmp(s + len - slen, suffixes[i]) == 0) {
				len -= slen;
				s[len] = '\0';
				while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
				stripped = true;
				break;
			}
		}
		if (!stripped && len > 6 && strcmp(s + len - 6, " const") == 0 &&
		    strchr(s, '*') && strrchr(s, '*') < s + len - 6) {
			/* Top-level const on the pointer itself (`int *const`): drop it. */
			len -= 6;
			s[len] = '\0';
			while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
			stripped = true;
		}
		const char *attached[] = { "restrict", "__restrict__", "__restrict" };
		if (!stripped) {
			for (size_t i = 0; i < sizeof(attached) / sizeof(attached[0]); i++) {
				size_t slen = strlen(attached[i]);
				if (len > slen && strcmp(s + len - slen, attached[i]) == 0 &&
				    s[len - slen - 1] == '*') {
					len -= slen;
					s[len] = '\0';
					while (len > 0 && isspace((unsigned char)s[len - 1])) s[--len] = '\0';
					stripped = true;
					break;
				}
			}
		}
		if (!stripped) break;
	}

	/* Pointer to array (`T (*)[N]`) vs function pointer (`void (*)(int)`). */
	const char *paren_star = strstr(s, "(*)");
	if (paren_star != NULL) {
		const char *after = paren_star + 3;
		while (*after && isspace((unsigned char)*after)) after++;
		if (*after == '[') {
			/* Pointer to fixed-size array: e.g. `int (*)[4]` -> `Ptr<[C.Int;4]>`. */
			char prefix[MAX_TYPE_NAME * 2];
			snprintf(prefix, sizeof(prefix), "%.*s", (int)(paren_star - s), s);
			bool is_const = false;
			char clean_prefix[MAX_TYPE_NAME * 2];
			trim_and_strip_qualifiers(prefix, clean_prefix, sizeof(clean_prefix), &is_const);
			char arr_c[MAX_TYPE_NAME * 2];
			int an = snprintf(arr_c, sizeof(arr_c), "%s%s", clean_prefix, after);
			if (an <= 0 || (size_t)an >= sizeof(arr_c)) {
				return false;
			}
			struct type_ref inner = {0};
			if (!map_c_type_depth(arr_c, NULL, ctx, &inner, depth + 1) ||
			    inner.primitive == TYPE_VOID) {
				return false;
			}
			memset(out, 0, sizeof(*out));
			out->primitive = TYPE_STRUCT;
			int wn = snprintf(out->struct_name, sizeof(out->struct_name), "%s<%s>",
			                  is_const ? "ConstPtr" : "Ptr", type_ref__name(&inner));
			return wn > 0 && (size_t)wn < sizeof(out->struct_name);
		}
		memset(out, 0, sizeof(*out));
		out->primitive = TYPE_STRUCT;
		snprintf(out->struct_name, sizeof(out->struct_name), "RawPtr");
		return true;
	}
	if (strstr(s, "(*") != NULL) {
		memset(out, 0, sizeof(*out));
		out->primitive = TYPE_STRUCT;
		snprintf(out->struct_name, sizeof(out->struct_name), "RawPtr");
		return true;
	}

	/* Fixed-size array `T[N]` (or multi-dimensional `T[N][M]`).
	 * Incomplete arrays (`T[]`), zero-length arrays (`T[0]`), and VLAs are skipped. */
	const char *lb = strchr(s, '[');
	if (lb != NULL) {
		const char *rb = strchr(lb + 1, ']');
		if (!rb || rb == lb + 1) {
			return false;
		}
		unsigned long long arr_len = 0;
		for (const char *p = lb + 1; p < rb; p++) {
			if (!isdigit((unsigned char)*p)) {
				return false;
			}
			if (arr_len > (ULLONG_MAX - (unsigned long long)(*p - '0')) / 10ULL) {
				return false;
			}
			arr_len = arr_len * 10ULL + (unsigned long long)(*p - '0');
		}
		if (arr_len == 0) {
			return false;
		}
		char elem_c[MAX_TYPE_NAME * 2];
		size_t plen = (size_t)(lb - s);
		while (plen > 0 && isspace((unsigned char)s[plen - 1])) {
			plen--;
		}
		int en = snprintf(elem_c, sizeof(elem_c), "%.*s%s", (int)plen, s, rb + 1);
		if (en <= 0 || (size_t)en >= sizeof(elem_c)) {
			return false;
		}
		struct type_ref elem = {0};
		if (!map_c_type_depth(elem_c, NULL, ctx, &elem, depth + 1) ||
		    elem.primitive == TYPE_VOID) {
			return false;
		}
		memset(out, 0, sizeof(*out));
		out->primitive = TYPE_STRUCT;
		int wn = snprintf(out->struct_name, sizeof(out->struct_name), "[%s;%llu]",
		                  type_ref__name(&elem), arr_len);
		return wn > 0 && (size_t)wn < sizeof(out->struct_name);
	}

	/* Pointer type ending with '*'. */
	if (len > 0 && s[len - 1] == '*') {
		char pointee_raw[MAX_TYPE_NAME * 2];
		snprintf(pointee_raw, sizeof(pointee_raw), "%.*s", (int)(len - 1), s);
		bool pointee_const = false;
		char pointee[MAX_TYPE_NAME * 2];
		trim_and_strip_qualifiers(pointee_raw, pointee, sizeof(pointee), &pointee_const);

		if (strcmp(pointee, "void") == 0) {
			memset(out, 0, sizeof(*out));
			out->primitive = TYPE_STRUCT;
			snprintf(out->struct_name, sizeof(out->struct_name), "%s",
			         pointee_const ? "ConstRawPtr" : "RawPtr");
			return true;
		}
		if (pointee_const && strcmp(pointee, "char") == 0) {
			memset(out, 0, sizeof(*out));
			out->primitive = TYPE_C_STR;
			return true;
		}

		struct type_ref inner = {0};
		/* Check if `pointee` is a typedef to void or char (only if pointee isn't a record). */
		if (!map_c_type_depth(pointee, NULL, ctx, &inner, depth + 1)) {
			return false;
		}
		if (inner.primitive == TYPE_VOID) {
			memset(out, 0, sizeof(*out));
			out->primitive = TYPE_STRUCT;
			snprintf(out->struct_name, sizeof(out->struct_name), "%s",
			         pointee_const ? "ConstRawPtr" : "RawPtr");
			return true;
		}
		const char *inner_name = type_ref__name(&inner);
		memset(out, 0, sizeof(*out));
		out->primitive = TYPE_STRUCT;
		int n = snprintf(out->struct_name, sizeof(out->struct_name), "%s<%s>",
		                 pointee_const ? "ConstPtr" : "Ptr", inner_name);
		return n > 0 && (size_t)n < sizeof(out->struct_name);
	}

	/* Strip leading/trailing const/volatile for non-pointer types. */
	char base[MAX_TYPE_NAME * 2];
	trim_and_strip_qualifiers(s, base, sizeof(base), NULL);

	/* 1. Standard scalars & fixed-width / size_t / ptrdiff_t names first! */
	if (map_builtin_scalar(base, out)) {
		return true;
	}

	/* 2. `enum ...` -> C.Int */
	if (strncmp(base, "enum ", 5) == 0) {
		memset(out, 0, sizeof(*out));
		out->primitive = TYPE_C_INT;
		return true;
	}

	/* 3. `struct Foo` or `union Foo` -> C.<name> */
	if (strncmp(base, "struct ", 7) == 0 || strncmp(base, "union ", 6) == 0) {
		bool is_union = strncmp(base, "union ", 6) == 0;
		const char *tag = base + (is_union ? 6 : 7);
		struct raw_record *r = ast_find_record_by_tag(ctx, is_union, tag);
		if (r) {
			const char *hname = record_hermit_name(r);
			if (hname && is_valid_hermit_c_name(hname)) {
				memset(out, 0, sizeof(*out));
				out->primitive = TYPE_STRUCT;
				snprintf(out->struct_name, sizeof(out->struct_name), "C.%s", hname);
				return true;
			}
		}
		if (is_valid_hermit_c_name(tag)) {
			memset(out, 0, sizeof(*out));
			out->primitive = TYPE_STRUCT;
			snprintf(out->struct_name, sizeof(out->struct_name), "C.%s", tag);
			return true;
		}
		return false;
	}

	/* 4. Known TypedefDecl (walk chain without losing stdint/size_t names!). */
	struct raw_typedef *td = ast_find_typedef_by_name(ctx, base);
	if (td) {
		if (td->record_id) {
			struct raw_record *r = ast_find_record_by_id(ctx, td->record_id);
			if (r && r->tag_name && r->tag_name[0]) {
				struct raw_record *best = ast_find_record_by_tag(ctx, r->is_union, r->tag_name);
				if (best) r = best;
			}
			const char *hname = r ? record_hermit_name(r) : td->name;
			if (hname && is_valid_hermit_c_name(hname)) {
				memset(out, 0, sizeof(*out));
				out->primitive = TYPE_STRUCT;
				snprintf(out->struct_name, sizeof(out->struct_name), "C.%s", hname);
				return true;
			}
		}
		if (td->is_enum) {
			memset(out, 0, sizeof(*out));
			out->primitive = TYPE_C_INT;
			return true;
		}
		if (td->qual && strcmp(td->qual, base) != 0) {
			if (map_c_type_depth(td->qual, td->desugared, ctx, out, depth + 1)) {
				return true;
			}
		}
	}

	/* 5. Fallback to Clang's desugared type if provided. */
	if (desugared && strcmp(desugared, base) != 0) {
		return map_c_type_depth(desugared, NULL, ctx, out, depth + 1);
	}
	return false;
}

/* Extract the return type string from a C function type like `int (int, void *)`. */
static bool extract_func_return_qual(const char *func_qual, char *out, size_t size)
{
	if (!func_qual) return false;
	const char *paren = strchr(func_qual, '(');
	if (!paren) return false;
	/* Function returning a function pointer looks like `void (*)(int)` or `void (*(...))(int)`. */
	if (paren[1] == '*') {
		snprintf(out, size, "void *");
		return true;
	}
	size_t n = (size_t)(paren - func_qual);
	while (n > 0 && isspace((unsigned char)func_qual[n - 1])) n--;
	if (n == 0 || n >= size) return false;
	memcpy(out, func_qual, n);
	out[n] = '\0';
	return true;
}

static void collect_record_fields(const struct json_val *rec_node, struct ast_ctx *ctx,
                                  struct c_record_decl *out_rec)
{
	const struct json_val *inner = json_get(rec_node, "inner");
	if (!inner || inner->kind != JSON_ARR) return;

	for (int i = 0; i < inner->arr.len; i++) {
		const struct json_val *ch = inner->arr.items[i];
		const char *kind = json_get_str(ch, "kind");
		if (!kind) continue;
		if (strcmp(kind, "RecordDecl") == 0) {
			/* Anonymous nested struct/union: hoist its fields (C11). */
			const char *rname = json_get_str(ch, "name");
			if (!rname || !rname[0]) {
				collect_record_fields(ch, ctx, out_rec);
			}
			continue;
		}
		if (strcmp(kind, "FieldDecl") != 0) continue;
		const char *fname = json_get_str(ch, "name");
		if (!fname || !fname[0] || !is_valid_hermit_c_name(fname)) continue;
		if (json_get_bool(ch, "isBitfield")) continue;
		const struct json_val *ty = json_get(ch, "type");
		const char *qual = json_get_str(ty, "qualType");
		const char *desug = json_get_str(ty, "desugaredQualType");
		struct type_ref mapped = {0};
		if (map_c_type(qual, desug, ctx, &mapped) && mapped.primitive != TYPE_VOID) {
			c_record_add_field(out_rec, fname, mapped);
		}
	}
}

static const char *find_inner_record_id(const struct json_val *node)
{
	const struct json_val *inner = json_get(node, "inner");
	if (!inner || inner->kind != JSON_ARR || inner->arr.len == 0) return NULL;
	const struct json_val *cur = inner->arr.items[0];
	while (cur && cur->kind == JSON_OBJ) {
		const char *k = json_get_str(cur, "kind");
		if (!k) break;
		if (strcmp(k, "RecordType") == 0) {
			const struct json_val *decl = json_get(cur, "decl");
			return json_get_str(decl, "id");
		}
		if (strcmp(k, "ElaboratedType") == 0) {
			const struct json_val *sub = json_get(cur, "inner");
			if (sub && sub->kind == JSON_ARR && sub->arr.len > 0) {
				cur = sub->arr.items[0];
				continue;
			}
		}
		break;
	}
	return NULL;
}

static bool is_inner_enum_type(const struct json_val *node)
{
	const struct json_val *inner = json_get(node, "inner");
	if (!inner || inner->kind != JSON_ARR || inner->arr.len == 0) return false;
	const struct json_val *cur = inner->arr.items[0];
	while (cur && cur->kind == JSON_OBJ) {
		const char *k = json_get_str(cur, "kind");
		if (!k) break;
		if (strcmp(k, "EnumType") == 0) return true;
		if (strcmp(k, "ElaboratedType") == 0) {
			const struct json_val *sub = json_get(cur, "inner");
			if (sub && sub->kind == JSON_ARR && sub->arr.len > 0) {
				cur = sub->arr.items[0];
				continue;
			}
		}
		break;
	}
	return false;
}

static void parse_clang_ast(const struct json_val *root, struct c_env *env)
{
	const struct json_val *inner = json_get(root, "inner");
	if (!inner || inner->kind != JSON_ARR) return;

	struct ast_ctx ctx = {0};

	/* Pass 1: gather RecordDecl, TypedefDecl, and EnumDecl constants. */
	for (int i = 0; i < inner->arr.len; i++) {
		const struct json_val *d = inner->arr.items[i];
		const char *kind = json_get_str(d, "kind");
		if (!kind) continue;

		if (strcmp(kind, "RecordDecl") == 0) {
			const char *tag_used = json_get_str(d, "tagUsed");
			if (!tag_used || (strcmp(tag_used, "struct") != 0 && strcmp(tag_used, "union") != 0)) {
				continue;
			}
			ctx.records = realloc(ctx.records, sizeof(*ctx.records) * (ctx.nr_records + 1));
			if (!ctx.records) error("out of memory");
			struct raw_record *r = &ctx.records[ctx.nr_records++];
			memset(r, 0, sizeof(*r));
			r->id = json_get_str(d, "id");
			r->tag_name = json_get_str(d, "name");
			r->is_union = strcmp(tag_used, "union") == 0;
			r->complete = json_get_bool(d, "completeDefinition");
			r->node = d;
		} else if (strcmp(kind, "TypedefDecl") == 0) {
			const char *name = json_get_str(d, "name");
			if (!name || !name[0]) continue;
			const struct json_val *ty = json_get(d, "type");
			const char *qual = json_get_str(ty, "qualType");
			const char *desug = json_get_str(ty, "desugaredQualType");
			const char *rec_id = find_inner_record_id(d);
			bool is_enum = is_inner_enum_type(d);

			ctx.typedefs = realloc(ctx.typedefs, sizeof(*ctx.typedefs) * (ctx.nr_typedefs + 1));
			if (!ctx.typedefs) error("out of memory");
			struct raw_typedef *td = &ctx.typedefs[ctx.nr_typedefs++];
			memset(td, 0, sizeof(*td));
			td->id = json_get_str(d, "id");
			td->name = name;
			td->qual = qual;
			td->desugared = desug;
			td->record_id = rec_id;
			td->is_enum = is_enum;

			if (rec_id) {
				struct raw_record *r = ast_find_record_by_id(&ctx, rec_id);
				if (r && (!r->typedef_name || !r->typedef_name[0] ||
				          (r->typedef_name[0] == '_' && name[0] != '_'))) {
					r->typedef_name = name;
				}
				/* Also link any complete record with the same tag name. */
				if (r && r->tag_name && r->tag_name[0]) {
					struct raw_record *best = ast_find_record_by_tag(&ctx, r->is_union, r->tag_name);
					if (best && (!best->typedef_name || !best->typedef_name[0] ||
					             (best->typedef_name[0] == '_' && name[0] != '_'))) {
						best->typedef_name = name;
					}
				}
			}
		} else if (strcmp(kind, "EnumDecl") == 0) {
			const struct json_val *einner = json_get(d, "inner");
			if (!einner || einner->kind != JSON_ARR) continue;
			for (int j = 0; j < einner->arr.len; j++) {
				const struct json_val *ec = einner->arr.items[j];
				const char *ek = json_get_str(ec, "kind");
				const char *ename = json_get_str(ec, "name");
				if (ek && strcmp(ek, "EnumConstantDecl") == 0 &&
				    is_valid_hermit_c_name(ename)) {
					struct type_ref cty = { .primitive = TYPE_C_INT };
					c_env_add_const(env, ename, C_CONST_INT, cty);
				}
			}
		}
	}

	/* Propagate typedef_name from earlier forward decls to later complete definitions. */
	for (int i = 0; i < ctx.nr_records; i++) {
		struct raw_record *r = &ctx.records[i];
		if (r->typedef_name && r->tag_name && r->tag_name[0]) {
			struct raw_record *best = ast_find_record_by_tag(&ctx, r->is_union, r->tag_name);
			if (best && (!best->typedef_name ||
			             (best->typedef_name[0] == '_' && r->typedef_name[0] != '_'))) {
				best->typedef_name = r->typedef_name;
			}
		}
	}

	/* Pass 2a: materialize records into c_env. */
	for (int i = 0; i < ctx.nr_records; i++) {
		struct raw_record *r = &ctx.records[i];
		/* If a complete definition exists for this tag, skip forward declarations. */
		if (!r->complete && r->tag_name && r->tag_name[0]) {
			struct raw_record *best = ast_find_record_by_tag(&ctx, r->is_union, r->tag_name);
			if (best && best->complete) {
				continue;
			}
		}
		const char *hname = record_hermit_name(r);
		if (!hname || !is_valid_hermit_c_name(hname)) {
			continue;
		}
		struct c_record_decl *cr = c_env_upsert_record(env, hname);
		cr->is_union = r->is_union;
		cr->is_opaque = !r->complete;
		record_c_spelling(r, cr->c_spelling, sizeof(cr->c_spelling));
		if (r->complete) {
			collect_record_fields(r->node, &ctx, cr);
		}
	}

	/* Pass 2b: materialize typedef aliases (non-record typedefs like Uint32, SDL_Keycode, etc.). */
	for (int i = 0; i < ctx.nr_typedefs; i++) {
		struct raw_typedef *td = &ctx.typedefs[i];
		if (!is_valid_hermit_c_name(td->name)) continue;
		if (c_env__lookup_record(env, td->name)) continue;
		struct type_ref target = {0};
		if (map_c_type(td->name, td->desugared, &ctx, &target) &&
		    target.primitive != TYPE_VOID) {
			c_env_add_alias(env, td->name, target);
		}
	}

	/* Pass 2c: materialize FunctionDecls and extern VarDecls. */
	for (int i = 0; i < inner->arr.len; i++) {
		const struct json_val *d = inner->arr.items[i];
		const char *kind = json_get_str(d, "kind");
		if (!kind) continue;

		if (strcmp(kind, "FunctionDecl") == 0) {
			const char *name = json_get_str(d, "name");
			if (!is_valid_hermit_c_name(name)) continue;
			const struct json_val *ty = json_get(d, "type");
			const char *qual = json_get_str(ty, "qualType");
			const char *desug = json_get_str(ty, "desugaredQualType");

			char ret_qual[MAX_TYPE_NAME * 2];
			char ret_desug[MAX_TYPE_NAME * 2];
			bool has_ret = extract_func_return_qual(qual, ret_qual, sizeof(ret_qual));
			bool has_desug = desug && extract_func_return_qual(desug, ret_desug, sizeof(ret_desug));

			struct c_func_decl *f = c_env_upsert_func(env, name);
			/* If an earlier non-implicit decl already succeeded and this one is implicit, skip. */
			if (json_get_bool(d, "isImplicit") && f->name[0] &&
			    (f->nr_params > 0 || f->return_type.primitive != TYPE_BOOL)) {
				/* Still overwrite when we haven't populated yet. */
			}
			f->nr_params = 0;
			f->is_variadic = json_get_bool(d, "variadic");
			f->unsupported = false;

			if (!has_ret || !map_c_type(ret_qual, has_desug ? ret_desug : NULL,
			                            &ctx, &f->return_type)) {
				f->unsupported = true;
			}

			const struct json_val *finner = json_get(d, "inner");
			if (finner && finner->kind == JSON_ARR) {
				for (int j = 0; j < finner->arr.len; j++) {
					const struct json_val *ch = finner->arr.items[j];
					const char *ck = json_get_str(ch, "kind");
					if (!ck || strcmp(ck, "ParmVarDecl") != 0) continue;
					if (f->nr_params >= MAX_ARGS) {
						f->unsupported = true;
						break;
					}
					const struct json_val *pty = json_get(ch, "type");
					const char *pq = json_get_str(pty, "qualType");
					const char *pd = json_get_str(pty, "desugaredQualType");
					if (!map_c_type(pq, pd, &ctx, &f->params[f->nr_params]) ||
					    f->params[f->nr_params].primitive == TYPE_VOID) {
						f->unsupported = true;
					}
					f->nr_params++;
				}
			}
		} else if (strcmp(kind, "VarDecl") == 0) {
			const char *name = json_get_str(d, "name");
			const char *storage = json_get_str(d, "storageClass");
			if (!is_valid_hermit_c_name(name) || name[0] == '_') continue;
			if (!storage || strcmp(storage, "extern") != 0) continue;
			const struct json_val *ty = json_get(d, "type");
			const char *qual = json_get_str(ty, "qualType");
			const char *desug = json_get_str(ty, "desugaredQualType");
			struct type_ref vty = {0};
			if (map_c_type(qual, desug, &ctx, &vty) && vty.primitive != TYPE_VOID) {
				c_env_add_var(env, name, vty);
			}
		}
	}

	free(ctx.records);
	free(ctx.typedefs);
	free(ctx.enum_tags);
}

/* ======================================================================== */
/* Macro constant extraction (`clang -dM -E` + `clang -E -P`)               */
/* ======================================================================== */

static bool is_c_int_cast_name(const char *s, size_t n)
{
	const char *names[] = {
		"int", "unsigned", "signed", "short", "long", "char",
		"int8_t", "int16_t", "int32_t", "int64_t", "intptr_t",
		"uint8_t", "uint16_t", "uint32_t", "uint64_t", "uintptr_t",
		"size_t", "ptrdiff_t", "Sint8", "Sint16", "Sint32", "Sint64",
		"Uint8", "Uint16", "Uint32", "Uint64",
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strlen(names[i]) == n && strncmp(s, names[i], n) == 0) {
			return true;
		}
	}
	return false;
}

static bool classify_macro_expansion(const char *expr, const struct c_env *env,
                                     enum c_const_kind *out_kind)
{
	const char *p = expr;
	while (*p && isspace((unsigned char)*p)) p++;
	if (!*p) return false;

	/* Pure string literal (possibly parenthesized or adjacent literals). */
	if (*p == '"') {
		while (*p) {
			while (*p && isspace((unsigned char)*p)) p++;
			if (!*p) {
				*out_kind = C_CONST_STR;
				return true;
			}
			if (*p != '"') return false;
			p++;
			while (*p && *p != '"') {
				if (*p == '\\' && p[1]) p += 2;
				else p++;
			}
			if (*p != '"') return false;
			p++;
		}
		*out_kind = C_CONST_STR;
		return true;
	}

	/* Scan tokens for a pure integer or floating-point constant expression. */
	int depth = 0;
	bool saw_int = false;
	bool saw_float = false;
	while (*p) {
		while (*p && isspace((unsigned char)*p)) p++;
		if (!*p) break;

		if (*p == '(') {
			depth++;
			p++;
			continue;
		}
		if (*p == ')') {
			depth--;
			if (depth < 0) return false;
			p++;
			continue;
		}
		if (*p == '+' || *p == '-' || *p == '~' || *p == '!' ||
		    *p == '*' || *p == '/' || *p == '%' ||
		    *p == '&' || *p == '^' || *p == '|') {
			p++;
			continue;
		}
		if ((p[0] == '<' && p[1] == '<') || (p[0] == '>' && p[1] == '>')) {
			p += 2;
			continue;
		}
		/* Character literal */
		if (*p == '\'') {
			p++;
			if (*p == '\\' && p[1]) p += 2;
			else if (*p) p++;
			else return false;
			if (*p != '\'') return false;
			p++;
			saw_int = true;
			continue;
		}
		/* Numeric literal (int or float) */
		if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) {
			bool is_hex = (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'));
			bool is_flt = false;
			if (is_hex) {
				p += 2;
				while (isxdigit((unsigned char)*p)) p++;
				if (*p == '.' || *p == 'p' || *p == 'P') {
					is_flt = true;
					while (*p && (isalnum((unsigned char)*p) || *p == '.' ||
					              (((*p == '+' || *p == '-') && (p[-1] == 'p' || p[-1] == 'P'))))) {
						p++;
					}
				}
			} else {
				while (isdigit((unsigned char)*p)) p++;
				if (*p == '.' || *p == 'e' || *p == 'E') {
					is_flt = true;
					if (*p == '.') {
						p++;
						while (isdigit((unsigned char)*p)) p++;
					}
					if (*p == 'e' || *p == 'E') {
						p++;
						if (*p == '+' || *p == '-') p++;
						while (isdigit((unsigned char)*p)) p++;
					}
				}
			}
			/* Suffixes: u/U/l/L for int; f/F/l/L for float. */
			if (is_flt) {
				while (*p == 'f' || *p == 'F' || *p == 'l' || *p == 'L') p++;
				saw_float = true;
			} else {
				while (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L') p++;
				saw_int = true;
			}
			continue;
		}
		/* Identifier: allowed if it's a known integer constant or an integer cast type. */
		if (isalpha((unsigned char)*p) || *p == '_') {
			const char *id_start = p;
			while (isalnum((unsigned char)*p) || *p == '_') p++;
			size_t id_len = (size_t)(p - id_start);
			if (is_c_int_cast_name(id_start, id_len)) {
				continue;
			}
			char id[MAX_IDENT_LEN];
			if (id_len < sizeof(id)) {
				memcpy(id, id_start, id_len);
				id[id_len] = '\0';
				const struct c_const_decl *cc = c_env__lookup_const(env, id);
				if (cc && cc->kind == C_CONST_INT) {
					saw_int = true;
					continue;
				}
			}
			return false;
		}
		return false;
	}
	if (depth != 0) return false;
	if (saw_float) {
		*out_kind = C_CONST_FLOAT;
		return true;
	}
	if (saw_int) {
		*out_kind = C_CONST_INT;
		return true;
	}
	return false;
}

static void extract_macro_constants(const char *includes_src,
                                    char *const *clang_base_argv, int base_argc,
                                    struct c_env *env)
{
	/* Step 1: `clang ... -dM -E -` to list object-like macro names. */
	char **argv = malloc(sizeof(char *) * (base_argc + 6));
	if (!argv) error("out of memory");
	int n = 0;
	for (int i = 0; i < base_argc; i++) argv[n++] = clang_base_argv[i];
	argv[n++] = "-dM";
	argv[n++] = "-E";
	argv[n++] = "-";
	argv[n] = NULL;

	char *dm_out = NULL;
	int rc = run_clang_with_input(argv, includes_src, &dm_out, NULL);
	free(argv);
	if (rc != 0 || !dm_out) {
		free(dm_out);
		return;
	}

	char **names = NULL;
	int nr_names = 0;
	int cap_names = 0;

	for (char *line = dm_out; *line; ) {
		char *nl = strchr(line, '\n');
		if (nl) *nl = '\0';
		if (strncmp(line, "#define ", 8) == 0) {
			const char *p = line + 8;
			const char *start = p;
			while (isalnum((unsigned char)*p) || *p == '_') p++;
			size_t len = (size_t)(p - start);
			/* Skip function-like macros (`NAME(`), internal `_` macros, and empty macros. */
			if (len > 0 && len < MAX_IDENT_LEN && start[0] != '_' && *p == ' ') {
				const char *body = p + 1;
				while (*body == ' ' || *body == '\t') body++;
				if (*body != '\0') {
					char name[MAX_IDENT_LEN];
					memcpy(name, start, len);
					name[len] = '\0';
					if (!c_env__lookup_const(env, name) &&
					    !c_env__lookup_func(env, name) &&
					    !c_env__lookup_var(env, name) &&
					    !c_env__lookup_record(env, name)) {
						if (nr_names >= cap_names) {
							cap_names = cap_names ? cap_names * 2 : 256;
							names = realloc(names, sizeof(*names) * cap_names);
							if (!names) error("out of memory");
						}
						names[nr_names++] = strdup(name);
					}
				}
			}
		}
		if (!nl) break;
		line = nl + 1;
	}
	free(dm_out);

	if (nr_names == 0) {
		free(names);
		return;
	}

	/* Step 2: expand each macro with a sentinel prefix `__HC_M__ <idx> = <NAME>`. */
	size_t probe_cap = strlen(includes_src) + (size_t)nr_names * 96 + 64;
	char *probe = malloc(probe_cap);
	if (!probe) error("out of memory");
	size_t plen = (size_t)snprintf(probe, probe_cap, "%s", includes_src);
	for (int i = 0; i < nr_names; i++) {
		int wrote = snprintf(probe + plen, probe_cap - plen, "__HC_M__ %d = %s\n", i, names[i]);
		if (wrote > 0) plen += (size_t)wrote;
	}

	argv = malloc(sizeof(char *) * (base_argc + 6));
	if (!argv) error("out of memory");
	n = 0;
	for (int i = 0; i < base_argc; i++) argv[n++] = clang_base_argv[i];
	argv[n++] = "-E";
	argv[n++] = "-P";
	argv[n++] = "-";
	argv[n] = NULL;

	char *exp_out = NULL;
	rc = run_clang_with_input(argv, probe, &exp_out, NULL);
	free(argv);
	free(probe);
	if (rc == 0 && exp_out) {
		for (char *line = exp_out; *line; ) {
			char *nl = strchr(line, '\n');
			if (nl) *nl = '\0';
			if (strncmp(line, "__HC_M__ ", 9) == 0) {
				char *eq = strstr(line + 9, " = ");
				if (eq) {
					int idx = atoi(line + 9);
					if (idx >= 0 && idx < nr_names) {
						enum c_const_kind kind;
						if (classify_macro_expansion(eq + 3, env, &kind)) {
							struct type_ref ty = {0};
							if (kind == C_CONST_INT) ty.primitive = TYPE_C_INT;
							else if (kind == C_CONST_FLOAT) ty.primitive = TYPE_C_DOUBLE;
							else ty.primitive = TYPE_C_STR;
							c_env_add_const(env, names[idx], kind, ty);
						}
					}
				}
			}
			if (!nl) break;
			line = nl + 1;
		}
	}
	free(exp_out);
	for (int i = 0; i < nr_names; i++) free(names[i]);
	free(names);
}

/* ======================================================================== */
/* Cache persistence (`~/.cache/hermit/c-headers/<hash>.cache`)             */
/* ======================================================================== */

static uint64_t fnv1a_update(uint64_t h, const char *s)
{
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		h ^= *p;
		h *= 1099511628211ULL;
	}
	h ^= 0xff;
	h *= 1099511628211ULL;
	return h;
}

static bool get_cache_path(const struct c_header_import *headers, int nr_headers,
                           char *const *cflags, int nr_cflags,
                           char *out, size_t out_size)
{
	uint64_t h = 14695981039346656037ULL;
	h = fnv1a_update(h, clang_binary());
	for (int i = 0; i < nr_headers; i++) {
		h = fnv1a_update(h, headers[i].header);
		h = fnv1a_update(h, headers[i].resolved[0] ? headers[i].resolved : headers[i].dir);
	}
	for (int i = 0; i < nr_cflags; i++) {
		h = fnv1a_update(h, cflags[i]);
	}

	char dir[PATH_MAX];
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
	if (xdg && xdg[0]) {
		snprintf(dir, sizeof(dir), "%s/hermit", xdg);
		mkdir(dir, 0755);
		snprintf(dir, sizeof(dir), "%s/hermit/c-headers", xdg);
	} else if (home && home[0]) {
		snprintf(dir, sizeof(dir), "%s/.cache", home);
		mkdir(dir, 0755);
		snprintf(dir, sizeof(dir), "%s/.cache/hermit", home);
		mkdir(dir, 0755);
		snprintf(dir, sizeof(dir), "%s/.cache/hermit/c-headers", home);
	} else {
		snprintf(dir, sizeof(dir), "/tmp/hermit-c-headers-%lu", (unsigned long)getuid());
	}
	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		snprintf(dir, sizeof(dir), "/tmp/hermit-c-headers-%lu", (unsigned long)getuid());
		if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
			return false;
		}
	}
	snprintf(out, out_size, "%s/%016llx.cache", dir, (unsigned long long)h);
	return true;
}

struct dep_entry {
	char path[PATH_MAX];
	long long mtime;
};

static bool load_cache(const char *path, struct c_env *env)
{
	FILE *fp = fopen(path, "r");
	if (!fp) return false;

	char line[4096];
	if (!fgets(line, sizeof(line), fp) || strncmp(line, "V 2", 3) != 0) {
		fclose(fp);
		return false;
	}

	struct c_record_decl *cur_rec = NULL;
	while (fgets(line, sizeof(line), fp)) {
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
			line[--len] = '\0';
		}
		if (strncmp(line, "D ", 2) == 0) {
			char *sp = strchr(line + 2, ' ');
			if (!sp) { fclose(fp); return false; }
			long long saved_mtime = strtoll(line + 2, NULL, 10);
			struct stat st;
			if (stat(sp + 1, &st) != 0 || (long long)st.st_mtime != saved_mtime) {
				fclose(fp);
				return false;
			}
		} else if (strncmp(line, "R ", 2) == 0) {
			char name[MAX_IDENT_LEN];
			int is_union = 0, is_opaque = 0;
			int off = 0;
			if (sscanf(line + 2, "%63s %d %d %n", name, &is_union, &is_opaque, &off) < 3) {
				fclose(fp);
				return false;
			}
			cur_rec = c_env_upsert_record(env, name);
			cur_rec->is_union = is_union != 0;
			cur_rec->is_opaque = is_opaque != 0;
			snprintf(cur_rec->c_spelling, sizeof(cur_rec->c_spelling), "%s", line + 2 + off);
		} else if (strncmp(line, "F ", 2) == 0 && cur_rec) {
			char fname[MAX_IDENT_LEN], tname[MAX_TYPE_NAME];
			if (sscanf(line + 2, "%63s %255s", fname, tname) == 2) {
				c_record_add_field(cur_rec, fname, type_ref__from_name(tname));
			}
		} else if (strncmp(line, "A ", 2) == 0) {
			char aname[MAX_IDENT_LEN], tname[MAX_TYPE_NAME];
			if (sscanf(line + 2, "%63s %255s", aname, tname) == 2) {
				c_env_add_alias(env, aname, type_ref__from_name(tname));
			}
		} else if (strncmp(line, "C ", 2) == 0) {
			char cname[MAX_IDENT_LEN], tname[MAX_TYPE_NAME];
			int kind = 0;
			if (sscanf(line + 2, "%63s %d %255s", cname, &kind, tname) == 3) {
				c_env_add_const(env, cname, (enum c_const_kind)kind,
				                type_ref__from_name(tname));
			}
		} else if (strncmp(line, "G ", 2) == 0) {
			char vname[MAX_IDENT_LEN], tname[MAX_TYPE_NAME];
			if (sscanf(line + 2, "%63s %255s", vname, tname) == 2) {
				c_env_add_var(env, vname, type_ref__from_name(tname));
			}
		} else if (strncmp(line, "FN ", 3) == 0) {
			char fname[MAX_IDENT_LEN], rname[MAX_TYPE_NAME];
			int is_var = 0, unsup = 0, nr_p = 0, off = 0;
			if (sscanf(line + 3, "%63s %d %d %255s %d%n",
			           fname, &is_var, &unsup, rname, &nr_p, &off) < 5) {
				fclose(fp);
				return false;
			}
			struct c_func_decl *f = c_env_upsert_func(env, fname);
			f->is_variadic = is_var != 0;
			f->unsupported = unsup != 0;
			if (strcmp(rname, "void") == 0) {
				f->return_type.primitive = TYPE_VOID;
			} else {
				f->return_type = type_ref__from_name(rname);
			}
			f->nr_params = 0;
			const char *p = line + 3 + off;
			for (int i = 0; i < nr_p && i < MAX_ARGS; i++) {
				char pname[MAX_TYPE_NAME];
				int poff = 0;
				if (sscanf(p, " %255s%n", pname, &poff) != 1) break;
				f->params[f->nr_params++] = type_ref__from_name(pname);
				p += poff;
			}
		}
	}
	fclose(fp);
	return true;
}

static void save_cache(const char *path, const struct dep_entry *deps, int nr_deps,
                       const struct c_env *env)
{
	char tmp[PATH_MAX];
	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid()) >= (int)sizeof(tmp)) {
		return;
	}
	FILE *fp = fopen(tmp, "w");
	if (!fp) return;

	fprintf(fp, "V 2\n");
	for (int i = 0; i < nr_deps; i++) {
		fprintf(fp, "D %lld %s\n", deps[i].mtime, deps[i].path);
	}
	for (int i = 0; i < env->nr_records; i++) {
		const struct c_record_decl *r = &env->records[i];
		fprintf(fp, "R %s %d %d %s\n", r->name, r->is_union ? 1 : 0,
		        r->is_opaque ? 1 : 0, r->c_spelling);
		for (int j = 0; j < r->nr_fields; j++) {
			fprintf(fp, "F %s %s\n", r->fields[j].name, type_ref__name(&r->fields[j].type));
		}
	}
	for (int i = 0; i < env->nr_aliases; i++) {
		fprintf(fp, "A %s %s\n", env->aliases[i].name, type_ref__name(&env->aliases[i].target));
	}
	for (int i = 0; i < env->nr_consts; i++) {
		fprintf(fp, "C %s %d %s\n", env->consts[i].name, (int)env->consts[i].kind,
		        type_ref__name(&env->consts[i].type));
	}
	for (int i = 0; i < env->nr_vars; i++) {
		fprintf(fp, "G %s %s\n", env->vars[i].name, type_ref__name(&env->vars[i].type));
	}
	for (int i = 0; i < env->nr_funcs; i++) {
		const struct c_func_decl *f = &env->funcs[i];
		const char *rname = f->return_type.primitive == TYPE_VOID
		                        ? "void" : type_ref__name(&f->return_type);
		fprintf(fp, "FN %s %d %d %s %d", f->name, f->is_variadic ? 1 : 0,
		        f->unsupported ? 1 : 0, rname, f->nr_params);
		for (int j = 0; j < f->nr_params; j++) {
			fprintf(fp, " %s", type_ref__name(&f->params[j]));
		}
		fprintf(fp, "\n");
	}
	if (fclose(fp) == 0) {
		rename(tmp, path);
	} else {
		unlink(tmp);
	}
}

static void collect_header_deps(const char *includes_src,
                                char *const *clang_base_argv, int base_argc,
                                struct dep_entry **out_deps, int *out_nr)
{
	char **argv = malloc(sizeof(char *) * (base_argc + 5));
	if (!argv) error("out of memory");
	int n = 0;
	for (int i = 0; i < base_argc; i++) argv[n++] = clang_base_argv[i];
	argv[n++] = "-M";
	argv[n++] = "-";
	argv[n] = NULL;

	char *m_out = NULL;
	int rc = run_clang_with_input(argv, includes_src, &m_out, NULL);
	free(argv);
	if (rc != 0 || !m_out) {
		free(m_out);
		return;
	}

	/* Parse Makefile dependency output `target.o: dep1 dep2 \\\n dep3 ...`. */
	char *p = strchr(m_out, ':');
	if (!p) {
		free(m_out);
		return;
	}
	p++;
	struct dep_entry *deps = NULL;
	int nr = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\\') p++;
		if (!*p) break;
		char *start = p;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
		char saved = *p;
		*p = '\0';
		struct stat st;
		if (start[0] && strcmp(start, "-") != 0 && stat(start, &st) == 0) {
			deps = realloc(deps, sizeof(*deps) * (nr + 1));
			if (!deps) error("out of memory");
			snprintf(deps[nr].path, sizeof(deps[nr].path), "%s", start);
			deps[nr].mtime = (long long)st.st_mtime;
			nr++;
		}
		if (!saved) break;
		p++;
	}
	free(m_out);
	*out_deps = deps;
	*out_nr = nr;
}

/* ======================================================================== */
/* Public entry points                                                      */
/* ======================================================================== */

struct c_env *c_env__load(const struct c_header_import *headers, int nr_headers,
                          char *const *cflags, int nr_cflags)
{
	struct c_env *env = c_env__new();
	env->headers = malloc(sizeof(*env->headers) * nr_headers);
	if (!env->headers) error("out of memory");
	env->nr_headers = nr_headers;
	memcpy(env->headers, headers, sizeof(*env->headers) * nr_headers);

	/* Resolve local `"foo.h"` headers relative to the importing module's dir. */
	for (int i = 0; i < nr_headers; i++) {
		struct c_header_import *h = &env->headers[i];
		if (h->header[0] != '<' && h->dir[0]) {
			char cand[PATH_MAX];
			if (snprintf(cand, sizeof(cand), "%s/%s", h->dir, h->header) < (int)sizeof(cand) &&
			    access(cand, R_OK) == 0) {
				if (!realpath(cand, h->resolved)) {
					snprintf(h->resolved, sizeof(h->resolved), "%s", cand);
				}
			}
		}
	}

	char cache_path[PATH_MAX];
	bool has_cache = get_cache_path(env->headers, nr_headers, cflags, nr_cflags,
	                                cache_path, sizeof(cache_path));
	if (has_cache && load_cache(cache_path, env)) {
		return env;
	}
	/* Reset partially loaded env on cache miss. */
	for (int i = 0; i < env->nr_records; i++) free(env->records[i].fields);
	free(env->funcs); env->funcs = NULL; env->nr_funcs = 0;
	free(env->records); env->records = NULL; env->nr_records = 0;
	free(env->aliases); env->aliases = NULL; env->nr_aliases = 0;
	free(env->consts); env->consts = NULL; env->nr_consts = 0;
	free(env->vars); env->vars = NULL; env->nr_vars = 0;

	/* Build synthetic `#include` buffer. */
	size_t inc_cap = (size_t)nr_headers * (PATH_MAX + 32) + 64;
	char *includes = malloc(inc_cap);
	if (!includes) error("out of memory");
	size_t inc_len = 0;
	includes[0] = '\0';
	for (int i = 0; i < nr_headers; i++) {
		const struct c_header_import *h = &env->headers[i];
		int w;
		if (h->header[0] == '<') {
			w = snprintf(includes + inc_len, inc_cap - inc_len, "#include %s\n", h->header);
		} else if (h->resolved[0]) {
			w = snprintf(includes + inc_len, inc_cap - inc_len, "#include \"%s\"\n", h->resolved);
		} else {
			w = snprintf(includes + inc_len, inc_cap - inc_len, "#include \"%s\"\n", h->header);
		}
		if (w > 0) inc_len += (size_t)w;
	}

	/* Build base clang argv: `clang -x c -std=c17 [-I dir ...] [cflags ...]`. */
	int max_base = 8 + nr_headers * 2 + nr_cflags;
	char **base_argv = malloc(sizeof(char *) * max_base);
	if (!base_argv) error("out of memory");
	int base_n = 0;
	base_argv[base_n++] = (char *)clang_binary();
	base_argv[base_n++] = "-x";
	base_argv[base_n++] = "c";
	base_argv[base_n++] = "-std=c17";
	for (int i = 0; i < nr_headers; i++) {
		if (env->headers[i].dir[0]) {
			base_argv[base_n++] = "-I";
			base_argv[base_n++] = env->headers[i].dir;
		}
	}
	for (int i = 0; i < nr_cflags; i++) {
		base_argv[base_n++] = cflags[i];
	}

	/* Run `clang ... -fsyntax-only -Xclang -ast-dump=json -`. */
	char **ast_argv = malloc(sizeof(char *) * (base_n + 8));
	if (!ast_argv) error("out of memory");
	int an = 0;
	for (int i = 0; i < base_n; i++) ast_argv[an++] = base_argv[i];
	ast_argv[an++] = "-fsyntax-only";
	ast_argv[an++] = "-Xclang";
	ast_argv[an++] = "-ast-dump=json";
	ast_argv[an++] = "-";
	ast_argv[an] = NULL;

	char *ast_json = NULL;
	char *ast_err = NULL;
	int rc = run_clang_with_input(ast_argv, includes, &ast_json, &ast_err);
	free(ast_argv);
	if (rc != 0) {
		if (ast_err && ast_err[0]) {
			fprintf(stderr, "%s", ast_err);
		}
		free(ast_json);
		free(ast_err);
		free(base_argv);
		free(includes);
		error("failed to import C header(s) via %s (exit code %d)", clang_binary(), rc);
	}
	free(ast_err);

	struct arena arena = {0};
	struct json_parser jp = { .p = ast_json, .a = &arena };
	struct json_val *root = json_parse_val(&jp);
	if (!root) {
		arena_free(&arena);
		free(ast_json);
		free(base_argv);
		free(includes);
		error("failed to parse clang JSON AST for imported C header(s)");
	}
	parse_clang_ast(root, env);
	arena_free(&arena);
	free(ast_json);

	extract_macro_constants(includes, base_argv, base_n, env);

	if (has_cache) {
		struct dep_entry *deps = NULL;
		int nr_deps = 0;
		collect_header_deps(includes, base_argv, base_n, &deps, &nr_deps);
		save_cache(cache_path, deps, nr_deps, env);
		free(deps);
	}

	free(base_argv);
	free(includes);
	return env;
}

void c_env__inspect(const struct c_env *env, const char *filter, FILE *out)
{
	for (int i = 0; i < env->nr_records; i++) {
		const struct c_record_decl *r = &env->records[i];
		if (filter && !strstr(r->name, filter)) continue;
		if (r->is_opaque) {
			fprintf(out, "type C.%s // opaque (%s)\n", r->name, r->c_spelling);
		} else {
			fprintf(out, "%s C.%s { // %s\n",
			        r->is_union ? "union" : "struct", r->name, r->c_spelling);
			for (int j = 0; j < r->nr_fields; j++) {
				fprintf(out, "  %s: %s,\n", r->fields[j].name,
				        type_ref__name(&r->fields[j].type));
			}
			fprintf(out, "}\n");
		}
	}
	for (int i = 0; i < env->nr_aliases; i++) {
		if (filter && !strstr(env->aliases[i].name, filter)) continue;
		fprintf(out, "type C.%s = %s\n", env->aliases[i].name,
		        type_ref__name(&env->aliases[i].target));
	}
	for (int i = 0; i < env->nr_consts; i++) {
		if (filter && !strstr(env->consts[i].name, filter)) continue;
		fprintf(out, "const C.%s: %s\n", env->consts[i].name,
		        type_ref__name(&env->consts[i].type));
	}
	for (int i = 0; i < env->nr_vars; i++) {
		if (filter && !strstr(env->vars[i].name, filter)) continue;
		fprintf(out, "var C.%s: %s\n", env->vars[i].name,
		        type_ref__name(&env->vars[i].type));
	}
	for (int i = 0; i < env->nr_funcs; i++) {
		const struct c_func_decl *f = &env->funcs[i];
		if (filter && !strstr(f->name, filter)) continue;
		if (f->unsupported || f->is_variadic) continue;
		fprintf(out, "unsafe fn C.%s(", f->name);
		for (int j = 0; j < f->nr_params; j++) {
			fprintf(out, "%s%s", j ? ", " : "", type_ref__name(&f->params[j]));
		}
		if (f->return_type.primitive == TYPE_VOID) {
			fprintf(out, ")\n");
		} else {
			fprintf(out, ") -> %s\n", type_ref__name(&f->return_type));
		}
	}
}

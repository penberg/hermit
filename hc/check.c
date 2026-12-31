#include "hc.h"

#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Move-semantics checker for Linear values.
 *
 * Walks every function body, tracks which Linear bindings are currently live
 * (not yet consumed), and rejects programs that violate the rules laid out in
 * LANGUAGE.md under "Move semantics". A Linear value must be consumed
 * explicitly on every path; leaving one unconsumed is a compile error.
 *
 * The checker is intentionally permissive about everything that isn't
 * about moves or effects: unknown identifiers, mismatched arities, and
 * other shape issues are still left to the C backend's diagnostics.
 *
 * It also enforces the rules under "Effects" in LANGUAGE.md: every effect a
 * call requires must be available at the call, every effect a function
 * names must be used, and a `with` statement must name real handlers.
 */

#define MAX_BINDINGS_PER_SCOPE 64
#define MAX_TRACKED_BINDINGS   256
#define MAX_ARMS               MAX_VARIANTS
/* How deeply type arguments may nest, which bounds runaway instantiation. */
#define MAX_TYPE_DEPTH         16
/* The most operands an expression has: field initializers or arguments. */
#define MAX_OPERANDS           (MAX_FIELDS > MAX_ARGS ? MAX_FIELDS : MAX_ARGS)

struct binding {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
	bool is_var;
	bool is_param;
	bool is_consumed;
	bool is_borrow;
	/* Canonical region name if this binding is a regional borrow (`with r = &x` or `Ref<T, R>`). */
	char region[MAX_C_NAME_LEN];
	/* Number of enclosing `with` statements using this binding as a handler. */
	int handling;
	/* Number of enclosing `with` statements borrowing this binding (shared / exclusive). */
	int borrow_shared;
	int borrow_mut;
	int line;
	int column;
};

struct scope {
	struct binding bindings[MAX_BINDINGS_PER_SCOPE];
	int nr_bindings;
	struct scope *parent;
};

#define MAX_HANDLED 64
#define MAX_REGIONS 64

struct active_region {
	char name[MAX_IDENT_LEN];
	char canon[MAX_C_NAME_LEN];
	bool is_param;
};

struct snap;

/* One enclosing `while` statement. */
struct loop {
	/* Consumption state of every moving binding when the loop was entered. */
	const struct snap *entry;
	/* The scope the loop statement sits in; the body's scopes are inside it. */
	struct scope *outer;
	struct loop *parent;
};

/* A read or a move of a moving binding by an expression. */
struct event {
	struct binding *b;
	bool is_move;
	int line;
	int column;
};

/* ======================================================================== */
/* Per-function Hindley-Milner local type inference state                   */
/* ======================================================================== */

struct infer_var {
	int parent;
	int rank;
	bool bound;
	struct type_ref value;
	bool has_literal;
	bool is_region;
	bool is_bitcast;
	char param_name[MAX_IDENT_LEN];
	char decl_name[MAX_TYPE_NAME];
	int line;
	int column;
};

struct infer_lit {
	struct expression *expr;
	int var_id;
};

enum ast_rewrite_kind {
	RW_BINDING,
	RW_STRUCT_LITERAL,
	RW_ENUM_CONSTRUCTOR,
	RW_ENUM_UNIT,
	RW_TYPE_METHOD,
	RW_GENERIC_CALL,
	RW_MATCH_STRUCT,
};

struct ast_rewrite {
	enum ast_rewrite_kind kind;
	void *node;
	struct type_ref ty;
};

enum infer_ob_kind {
	OB_FIELD_ACCESS,
	OB_METHOD_CALL,
};

struct infer_ob {
	enum infer_ob_kind kind;
	bool solved;
	struct expression *expr;
	struct type_ref recv_ty;
	char member[MAX_IDENT_LEN];
	struct type_ref result_ty;
	int argc;
	struct type_ref arg_tys[MAX_ARGS];
	struct expression *arg_exprs[MAX_ARGS];
};

struct fn_infer {
	bool active;
	struct infer_var *vars;
	int nr_vars;
	int cap_vars;
	struct infer_lit *lits;
	int nr_lits;
	int cap_lits;
	struct ast_rewrite *rewrites;
	int nr_rewrites;
	int cap_rewrites;
	struct infer_ob *obs;
	int nr_obs;
	int cap_obs;
};

struct checker {
	struct module *mod;
	struct scope *scope;
	/* The innermost `while` enclosing the current point, if any. */
	struct loop *loop;
	const char *path;
	/* Whether the module currently being checked imported `unsafe`. */
	bool import_unsafe;
	/* Imported C header declarations visible in the current module, if any. */
	struct c_env *c_env;
	/* The function being checked, and whether it is the entry point. */
	struct function_decl *func;
	bool is_main;
	/* Whether func is an instantiation, or a method of one. */
	bool in_instance;
	/* Whether we are currently checking/evaluating a module-level const. */
	bool in_const;
	/* Which effects of func's effect clause a call has required so far. */
	bool effect_used[MAX_EFFECTS];
	/* Effects handled by the `with` statements enclosing the current point. */
	const char *handled[MAX_HANDLED];
	int nr_handled;
	/* Active lexical regions (from generic `<R: Region>` params and `with r = &x`). */
	struct active_region regions[MAX_REGIONS];
	int nr_regions;
	int next_region_id;
	/* The generic declaration being checked, if any. Its type parameters,
	 * and the types that mention them, are visible only meanwhile. */
	const void *tscope;
	/* Where the checker is, for an error found while naming a type. */
	int line;
	int column;
	/* The type the context expects of the next expression checked, if it
	 * is known. Type arguments are inferred from it. */
	const struct type_ref *expected;
	/* What the expressions of the current statement did to moving
	 * bindings so far, in the order the checker met it. */
	struct event *events;
	int nr_events;
	int max_events;
	/* True while checking a contract (`requires`, `ensures`, `invariant`). */
	bool in_contract;
	/* True while checking inside `old(...)`. */
	bool in_old;
	/* Name of the return binding while checking `ensures`, if any. */
	const char *ensures_return_name;
	/* Per-function HM local inference table (zero-cost when nr_vars == 0). */
	struct fn_infer fn_inf;
};

struct snap_entry {
	struct binding *b;
	bool consumed;
};

struct snap {
	int n;
	struct snap_entry entries[MAX_TRACKED_BINDINGS];
};

static _Noreturn void check_error(struct checker *c, int line, int column,
                                  const char *fmt, ...)
{
	char buf[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	if (line == 0) {
		error("%s: error: %s", c->path, buf);
	}
	error("%s:%d:%d: error: %s", c->path, line, column, buf);
}

/*
 * The type of an expression the checker does not determine. It is Free,
 * and it is compatible with any type annotation.
 */
static struct type_ref free_type(void)
{
	struct type_ref t = {0};
	t.primitive = TYPE_UNKNOWN;
	return t;
}

static struct type_ref primitive_type_ref(enum primitive_type primitive)
{
	struct type_ref t = {0};
	t.primitive = primitive;
	return t;
}

/* The name of a type as written in source, for diagnostics. */
static const char *type_ref_name(const struct type_ref *ty)
{
	return type_ref__name(ty);
}

/* Whether a type is an integer type: a cast converts only between these. */
static bool type_is_integer(const struct type_ref *ty)
{
	switch (ty->primitive) {
	case TYPE_I8:
	case TYPE_I16:
	case TYPE_I32:
	case TYPE_I64:
	case TYPE_ISIZE:
	case TYPE_U8:
	case TYPE_U16:
	case TYPE_U32:
	case TYPE_U64:
	case TYPE_USIZE:
	case TYPE_C_CHAR:
	case TYPE_C_SCHAR:
	case TYPE_C_UCHAR:
	case TYPE_C_SHORT:
	case TYPE_C_USHORT:
	case TYPE_C_INT:
	case TYPE_C_UINT:
	case TYPE_C_LONG:
	case TYPE_C_ULONG:
	case TYPE_C_LONGLONG:
	case TYPE_C_ULONGLONG:
	case TYPE_C_SIZET:
	case TYPE_C_PTRDIFFT:
		return true;
	default:
		return false;
	}
}

static bool type_is_numeric(const struct type_ref *ty)
{
	return type_is_integer(ty) || ty->primitive == TYPE_C_FLOAT ||
	       ty->primitive == TYPE_C_DOUBLE;
}

/*
 * The largest value of a fixed-width integer type, and whether it is
 * unsigned. False for types whose range the checker does not know: `bool`,
 * structs, and the C ABI types, whose widths depend on the platform.
 */
static bool integer_type_range(enum primitive_type primitive,
                               unsigned long long *max, bool *is_unsigned)
{
	switch (primitive) {
	case TYPE_I8: *max = 127ULL; *is_unsigned = false; return true;
	case TYPE_I16: *max = 32767ULL; *is_unsigned = false; return true;
	case TYPE_I32: *max = 2147483647ULL; *is_unsigned = false; return true;
	case TYPE_I64:
	case TYPE_ISIZE: *max = 9223372036854775807ULL; *is_unsigned = false; return true;
	case TYPE_U8: *max = 255ULL; *is_unsigned = true; return true;
	case TYPE_U16: *max = 65535ULL; *is_unsigned = true; return true;
	case TYPE_U32: *max = 4294967295ULL; *is_unsigned = true; return true;
	case TYPE_U64:
	case TYPE_USIZE: *max = 18446744073709551615ULL; *is_unsigned = true; return true;
	default:
		return false;
	}
}

/*
 * Formats a type name for diagnostics, stripping internal `__r<digits>`
 * region disambiguators so `Slice<u8,h__r1>` prints as `Slice<u8,h>`.
 */
static const char *display_type_name(char *buf, size_t size, const char *name)
{
	size_t out = 0;
	for (const char *p = name; *p && out + 1 < size;) {
		if (p[0] == '_' && p[1] == '_' && p[2] == 'r' &&
		    p[3] >= '0' && p[3] <= '9') {
			const char *q = p + 3;
			while (*q >= '0' && *q <= '9') {
				q++;
			}
			if (*q == '\0' || *q == ',' || *q == '>') {
				p = q;
				continue;
			}
		}
		buf[out++] = *p++;
	}
	buf[out] = '\0';
	return buf;
}

static bool is_canonical_region_name(const char *name)
{
	const char *p = strstr(name, "__r");
	if (!p || p == name || p[3] < '0' || p[3] > '9') {
		return false;
	}
	for (const char *q = p + 3; *q; q++) {
		if (*q < '0' || *q > '9') {
			return false;
		}
	}
	return true;
}

static bool lookup_region(struct checker *c, const char *name,
                          char *out_canon, size_t out_size, bool *out_is_param)
{
	if (strcmp(name, "Static") == 0) {
		if (out_canon) {
			snprintf(out_canon, out_size, "Static");
		}
		if (out_is_param) {
			*out_is_param = false;
		}
		return true;
	}
	for (int i = c->nr_regions - 1; i >= 0; i--) {
		if (strcmp(c->regions[i].name, name) == 0 ||
		    strcmp(c->regions[i].canon, name) == 0) {
			if (out_canon) {
				snprintf(out_canon, out_size, "%s", c->regions[i].canon);
			}
			if (out_is_param) {
				*out_is_param = c->regions[i].is_param;
			}
			return true;
		}
	}
	if (c->in_instance && is_canonical_region_name(name)) {
		if (out_canon) {
			snprintf(out_canon, out_size, "%s", name);
		}
		if (out_is_param) {
			*out_is_param = false;
		}
		return true;
	}
	return false;
}

static void push_region(struct checker *c, const char *name, const char *canon, bool is_param)
{
	if (c->nr_regions >= MAX_REGIONS) {
		error("too many nested regions");
	}
	struct active_region *r = &c->regions[c->nr_regions++];
	snprintf(r->name, sizeof(r->name), "%s", name);
	snprintf(r->canon, sizeof(r->canon), "%s", canon);
	r->is_param = is_param;
}

static struct type_decl *lookup_generic_type_template(struct checker *c, const char *base)
{
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (strcmp(t->name, base) == 0 && t->nr_type_params > 0 &&
		    (!t->scope || t->scope == c->tscope)) {
			return t;
		}
	}
	return NULL;
}

/*
 * Canonicalizes active lexical region names inside a generic type name so
 * nested `with` blocks that shadow a region name stay distinct (`h__r1` vs
 * `h__r2`). Leaves non-region arguments untouched.
 */
static void canonicalize_type_name(struct checker *c, char *name, size_t size)
{
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(name, base, args, &nr_args)) {
		return;
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g || g->nr_type_params != nr_args) {
		return;
	}
	char out[MAX_TYPE_NAME];
	size_t len = (size_t)snprintf(out, sizeof(out), "%s<", base);
	for (int i = 0; i < nr_args; i++) {
		char arg_buf[MAX_TYPE_NAME];
		copy_str(arg_buf, sizeof(arg_buf), args[i]);
		if (g->type_params[i].is_region) {
			char canon[MAX_IDENT_LEN];
			if (lookup_region(c, arg_buf, canon, sizeof(canon), NULL)) {
				snprintf(arg_buf, sizeof(arg_buf), "%s", canon);
			}
		} else {
			canonicalize_type_name(c, arg_buf, sizeof(arg_buf));
		}
		len += (size_t)snprintf(out + len, sizeof(out) - len, "%s%s", i ? "," : "", arg_buf);
	}
	snprintf(out + len, sizeof(out) - len, ">");
	snprintf(name, size, "%s", out);
}

static void canonicalize_type_ref(struct checker *c, struct type_ref *ty)
{
	if (ty->primitive == TYPE_STRUCT && strchr(ty->struct_name, '<')) {
		canonicalize_type_name(c, ty->struct_name, sizeof(ty->struct_name));
	}
}

/* Whether a type carries any region argument (directly or in a nested type arg). */
static bool type_name_has_region(struct checker *c, const char *name)
{
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(name, base, args, &nr_args)) {
		return false;
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g) {
		return false;
	}
	for (int i = 0; i < nr_args && i < g->nr_type_params; i++) {
		if (g->type_params[i].is_region) {
			return true;
		}
		if (type_name_has_region(c, args[i])) {
			return true;
		}
	}
	return false;
}

static bool type_has_region(struct checker *c, const struct type_ref *ty)
{
	if (ty->primitive != TYPE_STRUCT) {
		return false;
	}
	return type_name_has_region(c, ty->struct_name);
}

static struct type_ref struct_type_ref(const char *name);
static struct type_decl *instantiate_type(struct checker *c, const char *name);
static struct function_decl *instantiate_function(struct checker *c, const char *name);
static struct type_decl *lookup_type(struct checker *c, const char *name);

static bool same_module(const char *a, const char *b)
{
	if (!a || !a[0] || !b || !b[0]) {
		return true;
	}
	return strcmp(a, b) == 0;
}

static bool struct_has_private_fields(const struct type_decl *t)
{
	return t && t->kind == TYPE_KIND_STRUCT && (t->nr_methods - (t->derives_eq ? 1 : 0)) > 0;
}

static void check_type_visible(struct checker *c, const struct type_decl *t,
                               int line, int column)
{
	if (c->in_instance || !t || t->is_param || t->scope) {
		return;
	}
	if (t->requires_import_unsafe && !c->import_unsafe) {
		check_error(c, line, column,
		            "type '%s' requires 'import unsafe'",
		            t->generic ? t->generic->name : t->name);
	}
	if (!same_module(c->path, t->path) && !t->exported) {
		check_error(c, line, column,
		            "type '%s' is not exported from its defining module",
		            t->generic ? t->generic->name : t->name);
	}
	for (int i = 0; i < t->nr_type_args; i++) {
		if (t->type_args[i].primitive == TYPE_STRUCT) {
			struct type_decl *arg = lookup_type(c, t->type_args[i].struct_name);
			check_type_visible(c, arg, line, column);
		}
	}
}

static void check_function_visible(struct checker *c, const struct function_decl *f,
                                   int line, int column)
{
	if (c->in_instance || !f || f->scope) {
		return;
	}
	if (f->requires_import_unsafe && !c->import_unsafe) {
		check_error(c, line, column,
		            "function '%s' requires 'import unsafe'", f->name);
	}
	if (!same_module(c->path, f->path) && !f->exported) {
		check_error(c, line, column,
		            "function '%s' is not exported from its defining module", f->name);
	}
}

static void check_unsafe_call(struct checker *c, struct expression *expr,
                              bool callee_is_unsafe, const char *what, const char *name)
{
	bool marked_unsafe = expr->call_expression.is_unsafe;
	if (c->in_contract && (callee_is_unsafe || marked_unsafe)) {
		check_error(c, expr->line, expr->column,
		            "cannot perform 'unsafe' %s '%s' inside a contract", what, name);
	}
	if (marked_unsafe && !c->in_instance && !c->import_unsafe) {
		check_error(c, expr->line, expr->column,
		            "'unsafe' calls require 'import unsafe'");
	}
	if (callee_is_unsafe && !marked_unsafe) {
		if (!c->import_unsafe && !c->in_instance) {
			check_error(c, expr->line, expr->column,
			            "%s '%s' is unsafe; add 'import unsafe' and call it with 'unsafe'",
			            what, name);
		}
		check_error(c, expr->line, expr->column,
		            "%s '%s' is unsafe; call it with 'unsafe'", what, name);
	}
	if (!callee_is_unsafe && marked_unsafe && !c->in_instance) {
		check_error(c, expr->line, expr->column,
		            "unnecessary 'unsafe': %s '%s' is not unsafe", what, name);
	}
}

static void check_method_visible(struct checker *c, const struct type_decl *t,
                                 const struct function_decl *m, int line, int column)
{
	if (c->in_instance || !t || !m || t->is_param || t->scope) {
		return;
	}
	if (!same_module(c->path, t->path) && !m->exported) {
		check_error(c, line, column,
		            "method '%s.%s' is not exported from its defining module",
		            t->generic ? t->generic->name : t->name, m->name);
	}
}

static void check_effect_visible(struct checker *c, const struct effect_decl *e,
                                 int line, int column)
{
	if (c->in_instance || !e) {
		return;
	}
	if (!same_module(c->path, e->path) && !e->exported) {
		check_error(c, line, column,
		            "effect '%s' is not exported from its defining module", e->name);
	}
}

static void check_interface_visible(struct checker *c, const struct interface_decl *iface,
                                    int line, int column)
{
	if (c->in_instance || !iface) {
		return;
	}
	if (!same_module(c->path, iface->path) && !iface->exported) {
		check_error(c, line, column,
		            "interface '%s' is not exported from its defining module", iface->name);
	}
}

static void check_const_visible(struct checker *c, const struct const_decl *cd,
                                int line, int column)
{
	if (c->in_instance || !cd) {
		return;
	}
	if (!same_module(c->path, cd->path) && !cd->exported) {
		check_error(c, line, column,
		            "const '%s' is not exported from its defining module", cd->name);
	}
}

static void check_const(struct checker *c, struct const_decl *cd);

static void check_field_visible(struct checker *c, const struct type_decl *t,
                                const char *field_name, int line, int column)
{
	if (c->in_instance || !t || t->is_param || t->scope) {
		return;
	}
	if (struct_has_private_fields(t) && !same_module(c->path, t->path)) {
		check_error(c, line, column,
		            "field '%s' of struct '%s' is private to its defining module",
		            field_name, t->generic ? t->generic->name : t->name);
	}
}

/*
 * A type parameter, and an instantiation that mentions one, belong to the
 * generic declaration being checked and are invisible outside it. The name
 * of an instantiation that does not exist yet creates it.
 */
static void resolve_c_type_ref(struct checker *c, struct type_ref *ty, int line, int column);

static struct type_decl *materialize_c_record(struct checker *c,
                                              const struct c_record_decl *rec)
{
	char full_name[MAX_TYPE_NAME];
	snprintf(full_name, sizeof(full_name), "C.%s", rec->name);
	for (int i = 0; i < c->mod->nr_types; i++) {
		if (strcmp(c->mod->types[i]->name, full_name) == 0) {
			return c->mod->types[i];
		}
	}
	struct type_decl *t = type_decl__new();
	snprintf(t->name, sizeof(t->name), "%s", full_name);
	t->kind = TYPE_KIND_STRUCT;
	t->universe = UNIV_FREE;
	t->universe_explicit = true;
	t->exported = true;
	t->is_c_type = true;
	t->is_c_union = rec->is_union;
	t->is_c_opaque = rec->is_opaque;
	t->c_env = c->c_env;
	snprintf(t->c_spelling, sizeof(t->c_spelling), "%s", rec->c_spelling);
	t->nr_variants = 1;
	module__add_type(c->mod, t);
	if (!rec->is_opaque) {
		struct variant_decl *body = &t->variants[0];
		int limit = rec->nr_fields < MAX_FIELDS ? rec->nr_fields : MAX_FIELDS;
		for (int i = 0; i < limit; i++) {
			struct field_decl *fd = &body->fields[body->nr_fields++];
			snprintf(fd->name, sizeof(fd->name), "%s", rec->fields[i].name);
			fd->type = rec->fields[i].type;
		}
	}
	return t;
}

static void resolve_c_type_ref(struct checker *c, struct type_ref *ty, int line, int column)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return;
	}
	if (strncmp(ty->struct_name, "C.", 2) == 0) {
		if (c->in_instance) {
			for (int i = 0; i < c->mod->nr_types; i++) {
				if (strcmp(c->mod->types[i]->name, ty->struct_name) == 0) {
					return;
				}
			}
		}
		const char *cname = ty->struct_name + 2;
		if (!c->c_env) {
			check_error(c, line, column,
			            "C type '%s' requires importing a C header with 'import C \"<header>\"'",
			            ty->struct_name);
		}
		const struct c_record_decl *rec = c_env__lookup_record(c->c_env, cname);
		if (rec) {
			materialize_c_record(c, rec);
			return;
		}
		const struct c_type_alias *alias = c_env__lookup_alias(c->c_env, cname);
		if (alias) {
			*ty = alias->target;
			resolve_c_type_ref(c, ty, line, column);
			return;
		}
		check_error(c, line, column, "unknown C type '%s'", ty->struct_name);
	}
	if (strchr(ty->struct_name, '<')) {
		char base[MAX_TYPE_NAME];
		char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
		int nr_args = 0;
		if (!type_name__split(ty->struct_name, base, arg_names, &nr_args)) {
			return;
		}
		bool changed = false;
		struct type_ref resolved[MAX_TYPE_PARAMS];
		for (int i = 0; i < nr_args; i++) {
			resolved[i] = type_ref__from_name(arg_names[i]);
			char before[MAX_TYPE_NAME];
			snprintf(before, sizeof(before), "%s", type_ref__name(&resolved[i]));
			resolve_c_type_ref(c, &resolved[i], line, column);
			if (strcmp(before, type_ref__name(&resolved[i])) != 0) {
				changed = true;
			}
		}
		if (changed) {
			char rebuilt[MAX_TYPE_NAME];
			size_t len = (size_t)snprintf(rebuilt, sizeof(rebuilt), "%s<", base);
			for (int i = 0; i < nr_args; i++) {
				len += (size_t)snprintf(rebuilt + len, sizeof(rebuilt) - len, "%s%s",
				                        i ? "," : "", type_ref__name(&resolved[i]));
			}
			snprintf(rebuilt + len, sizeof(rebuilt) - len, ">");
			snprintf(ty->struct_name, sizeof(ty->struct_name), "%s", rebuilt);
		}
	}
}

static void check_not_opaque_c_type(struct checker *c, const struct type_ref *ty,
                                    const char *where, int line, int column)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return;
	}
	if (c->fn_inf.nr_vars > 0 && strchr(ty->struct_name, '?')) {
		return;
	}
	struct type_decl *t = lookup_type(c, ty->struct_name);
	if (t && t->is_c_opaque) {
		check_error(c, line, column,
		            "opaque C type '%s' cannot be used %s; use 'Ptr<%s>' or 'ConstPtr<%s>'",
		            t->name, where, t->name, t->name);
	}
}

static struct type_decl *lookup_type(struct checker *c, const char *name)
{
	if (strchr(name, '?')) {
		return NULL;
	}
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (strcmp(t->name, name) == 0 && (!t->scope || t->scope == c->tscope)) {
			return t;
		}
	}
	if (strncmp(name, "C.", 2) == 0 && c->c_env) {
		const struct c_record_decl *rec = c_env__lookup_record(c->c_env, name + 2);
		if (rec) {
			return materialize_c_record(c, rec);
		}
	}
	return strchr(name, '<') ? instantiate_type(c, name) : NULL;
}

static struct function_decl *lookup_function(struct checker *c, const char *name)
{
	if (strchr(name, '?')) {
		return NULL;
	}
	for (int i = 0; i < c->mod->nr_functions; i++) {
		struct function_decl *f = c->mod->functions[i];
		if (strcmp(f->name, name) == 0 && (!f->scope || f->scope == c->tscope)) {
			return f;
		}
	}
	return strchr(name, '<') ? instantiate_function(c, name) : NULL;
}

static struct function_decl *lookup_method(struct type_decl *t, const char *name)
{
	if (!t) {
		return NULL;
	}
	for (int i = 0; i < t->nr_methods; i++) {
		if (strcmp(t->methods[i]->name, name) == 0) {
			return t->methods[i];
		}
	}
	return NULL;
}

static enum universe type_universe(struct checker *c, const struct type_ref *ty)
{
	if (ty->primitive != TYPE_STRUCT) {
		return UNIV_FREE;
	}
	struct type_decl *t = lookup_type(c, ty->struct_name);
	return t ? t->universe : UNIV_FREE;
}

/* The strictest universe among the fields of a type. */
static enum universe strictest_field_universe(struct checker *c, struct type_decl *t)
{
	enum universe strictest = UNIV_FREE;
	for (int v = 0; v < t->nr_variants; v++) {
		struct variant_decl *var = &t->variants[v];
		for (int f = 0; f < var->nr_fields; f++) {
			enum universe u = type_universe(c, &var->fields[f].type);
			if (u > strictest) {
				strictest = u;
			}
		}
	}
	return strictest;
}

static const char *universe_name(enum universe u);

/* A type argument may be no stricter than the bound of its type parameter. */
static void check_bound(struct checker *c, const char *arg_name, enum universe u,
                        const struct type_param *param, const char *base)
{
	if (u > param->bound) {
		check_error(c, c->line, c->column,
		            "type argument '%s' is %s, but type parameter '%s' of '%s' is bounded by %s",
		            arg_name, universe_name(u), param->name, base, universe_name(param->bound));
	}
}

/* A type argument must implement every interface bound on its type parameter. */
static void check_interface_bounds(struct checker *c, const char *arg_name,
                                   const struct type_ref *arg_type,
                                   struct type_decl *arg_decl,
                                   const struct type_param *param, const char *base)
{
	for (int i = 0; i < param->nr_interfaces; i++) {
		struct interface_decl *iface = module__lookup_interface(c->mod, param->interfaces[i]);
		if (!iface) {
			continue;
		}
		if (!arg_decl) {
			if (strcmp(iface->name, "Eq") == 0) {
				if (type_ref__is_primitive_eq(arg_type)) {
					continue;
				}
				check_error(c, c->line, c->column,
				            "type argument '%s' does not implement interface 'Eq' (required by type parameter '%s' of '%s')",
				            arg_name, param->name, base);
			}
			check_error(c, c->line, c->column,
			            "type argument '%s' does not implement interface '%s' (required by type parameter '%s' of '%s'): primitive and C ABI types have no methods",
			            arg_name, iface->name, param->name, base);
		}
		if (arg_decl->is_param) {
			if (!type_decl__implements(arg_decl, iface)) {
				check_error(c, c->line, c->column,
				            "type argument '%s' does not implement interface '%s' (required by type parameter '%s' of '%s')",
				            arg_name, iface->name, param->name, base);
			}
			continue;
		}
		char missing[512] = "";
		for (int j = 0; j < iface->nr_methods; j++) {
			struct function_decl *im = iface->methods[j];
			struct function_decl *m = type_decl__interface_method(arg_decl, im);
			if (!m) {
				size_t len = strlen(missing);
				snprintf(missing + len, sizeof(missing) - len, "%s'%s'",
				         len ? ", " : "", im->name);
			} else if (!c->in_instance && !same_module(c->path, arg_decl->path) && !m->exported) {
				check_error(c, c->line, c->column,
				            "type argument '%s' does not implement interface '%s' (required by type parameter '%s' of '%s'): method '%s.%s' is not exported from its defining module",
				            arg_name, iface->name, param->name, base,
				            arg_decl->generic ? arg_decl->generic->name : arg_decl->name,
				            m->name);
			}
		}
		if (missing[0]) {
			check_error(c, c->line, c->column,
			            "type argument '%s' does not implement interface '%s' (required by type parameter '%s' of '%s'): no matching method for %s",
			            arg_name, iface->name, param->name, base, missing);
		}
	}
}

/*
 * Resolves the type arguments of the instantiation `name` of the generic
 * declaration `base`. Each must be a type, and no stricter than the bound
 * of its type parameter. `abstract` is set if an argument mentions a type
 * parameter of the declaration being checked.
 */
static void resolve_type_args(struct checker *c, const char *name, const char *base,
                              const struct type_param *params, int nr_params,
                              char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME], int nr_args,
                              struct type_ref *args, bool *abstract)
{
	if (type_name__depth(name) > MAX_TYPE_DEPTH) {
		check_error(c, c->line, c->column,
		            "type arguments nest more than %d deep in '%s'; a program may use a generic declaration at finitely many types",
		            MAX_TYPE_DEPTH, name);
	}
	if (nr_args != nr_params) {
		check_error(c, c->line, c->column, "'%s' takes %d type argument%s, but '%s' gives %d",
		            base, nr_params, nr_params == 1 ? "" : "s", name, nr_args);
	}
	*abstract = false;
	for (int i = 0; i < nr_args; i++) {
		if (params[i].is_region) {
			char canon[MAX_IDENT_LEN];
			bool is_param = false;
			if (!lookup_region(c, arg_names[i], canon, sizeof(canon), &is_param)) {
				struct type_ref probe = type_ref__from_name(arg_names[i]);
				if (probe.primitive != TYPE_STRUCT || lookup_type(c, arg_names[i])) {
					check_error(c, c->line, c->column,
					            "type '%s' is not a region (required by region parameter '%s' of '%s')",
					            arg_names[i], params[i].name, base);
				}
				check_error(c, c->line, c->column,
				            "unknown region '%s' in the type arguments of '%s'",
				            arg_names[i], name);
			}
			args[i] = struct_type_ref(canon);
			if (is_param) {
				*abstract = true;
			}
			continue;
		}
		enum universe u = UNIV_FREE;
		struct type_decl *d = NULL;
		args[i] = type_ref__from_name(arg_names[i]);
		resolve_c_type_ref(c, &args[i], c->line, c->column);
		if (args[i].primitive == TYPE_STRUCT) {
			if (strcmp(args[i].struct_name, "Region") == 0 ||
			    lookup_region(c, args[i].struct_name, NULL, 0, NULL)) {
				check_error(c, c->line, c->column,
				            "region '%s' is not a type", args[i].struct_name);
			}
			d = lookup_type(c, args[i].struct_name);
			if (!d && module__lookup_effect(c->mod, args[i].struct_name)) {
				check_error(c, c->line, c->column, "effect '%s' is not a type", args[i].struct_name);
			}
			if (!d && module__lookup_interface(c->mod, args[i].struct_name)) {
				check_error(c, c->line, c->column, "interface '%s' is not a type", args[i].struct_name);
			}
			if (!d) {
				check_error(c, c->line, c->column, "unknown type '%s' in the type arguments of '%s'",
				            args[i].struct_name, name);
			}
			if (d->nr_type_params > 0) {
				check_error(c, c->line, c->column,
				            "generic type '%s' needs type arguments, as in '%s<...>'",
				            d->name, d->name);
			}
			if (d->is_c_opaque && strcmp(base, "Ptr") != 0 && strcmp(base, "ConstPtr") != 0) {
				check_error(c, c->line, c->column,
				            "opaque C type '%s' cannot be used as a type argument to '%s'; use 'Ptr<%s>' or 'ConstPtr<%s>'",
				            d->name, base, d->name, d->name);
			}
			check_type_visible(c, d, c->line, c->column);
			u = d->universe;
			if (d->scope) {
				*abstract = true;
			}
		}
		check_bound(c, arg_names[i], u, &params[i], base);
		check_interface_bounds(c, arg_names[i], &args[i], d, &params[i], base);
	}
}

/*
 * Creates the instantiation `Base<Args>` of a generic struct or enum: a
 * copy of the declaration with the type parameters replaced. Returns NULL
 * if `Base` is not a type at all.
 */
static struct type_decl *instantiate_type(struct checker *c, const char *name)
{
	char base[MAX_TYPE_NAME];
	char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(name, base, arg_names, &nr_args)) {
		return NULL;
	}
	struct type_decl *g = NULL;
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (strcmp(t->name, base) == 0 && (!t->scope || t->scope == c->tscope)) {
			g = t;
			break;
		}
	}
	if (!g) {
		return NULL;
	}
	if (g->is_param) {
		check_error(c, c->line, c->column, "type parameter '%s' takes no type arguments", base);
	}
	if (g->nr_type_params == 0) {
		check_error(c, c->line, c->column, "type '%s' is not generic and takes no type arguments",
		            base);
	}
	check_type_visible(c, g, c->line, c->column);

	struct type_ref args[MAX_TYPE_PARAMS];
	bool abstract;
	resolve_type_args(c, name, base, g->type_params, g->nr_type_params,
	                  arg_names, nr_args, args, &abstract);

	struct type_decl *t = type_decl__new();
	snprintf(t->name, sizeof(t->name), "%s", name);
	memcpy(t->path, g->path, sizeof(t->path));
	t->line = g->line;
	t->column = g->column;
	t->kind = g->kind;
	t->generic = g;
	t->import_unsafe = g->import_unsafe;
	t->requires_import_unsafe = g->requires_import_unsafe;
	t->exported = g->exported;
	snprintf(t->intrinsic, sizeof(t->intrinsic), "%s", g->intrinsic);
	t->nr_type_args = g->nr_type_params;
	for (int i = 0; i < g->nr_type_params; i++) {
		t->type_args[i] = args[i];
	}
	t->universe_explicit = g->universe_explicit;
	t->universe = g->universe_explicit ? g->universe : UNIV_FREE;
	t->derives_eq = g->derives_eq;
	t->derives_eq_line = g->derives_eq_line;
	t->derives_eq_column = g->derives_eq_column;
	t->scope = abstract ? c->tscope : NULL;
	t->nr_variants = g->nr_variants;
	for (int v = 0; v < g->nr_variants; v++) {
		struct variant_decl *src = &g->variants[v];
		struct variant_decl *dst = &t->variants[v];
		memcpy(dst->name, src->name, sizeof(dst->name));
		dst->has_payload = src->has_payload;
		dst->nr_fields = src->nr_fields;
		for (int f = 0; f < src->nr_fields; f++) {
			dst->fields[f] = src->fields[f];
			dst->fields[f].type = type_ref__subst(&src->fields[f].type, g->type_params,
			                                      args, g->nr_type_params);
		}
	}
	/* Registered before its fields are looked at, so that a type that
	 * mentions itself finds this one instead of instantiating forever. */
	module__add_type(c->mod, t);
	t->nr_invariants = g->nr_invariants;
	for (int k = 0; k < g->nr_invariants; k++) {
		t->invariants[k] = expression__clone_subst(g->invariants[k], g->type_params,
		                                           args, g->nr_type_params);
	}
	for (int j = 0; j < g->nr_methods; j++) {
		t->methods[t->nr_methods++] = function_decl__instantiate(
			g->methods[j], g->type_params, args, g->nr_type_params, !abstract);
	}
	/* Looking at each field also instantiates the types it names.
	 * Visibility of both `g`'s own fields and the caller's type arguments
	 * is checked in their respective modules, so skip visibility checks here. */
	bool saved_in_instance = c->in_instance;
	c->in_instance = true;
	enum universe strictest = strictest_field_universe(c, t);
	c->in_instance = saved_in_instance;
	if (!t->universe_explicit) {
		t->universe = strictest;
	}
	return t;
}

/* The same for a generic function. An abstract instantiation has no body. */
static struct function_decl *instantiate_function(struct checker *c, const char *name)
{
	char base[MAX_TYPE_NAME];
	char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(name, base, arg_names, &nr_args)) {
		return NULL;
	}
	struct function_decl *g = NULL;
	for (int i = 0; i < c->mod->nr_functions; i++) {
		struct function_decl *f = c->mod->functions[i];
		if (strcmp(f->name, base) == 0 && f->nr_type_params > 0) {
			g = f;
			break;
		}
	}
	if (!g) {
		return NULL;
	}
	struct type_ref args[MAX_TYPE_PARAMS];
	bool abstract;
	resolve_type_args(c, name, base, g->type_params, g->nr_type_params,
	                  arg_names, nr_args, args, &abstract);

	struct function_decl *f = function_decl__instantiate(g, g->type_params, args,
	                                                     g->nr_type_params, !abstract);
	snprintf(f->name, sizeof(f->name), "%s", name);
	f->is_instance = true;
	f->scope = abstract ? c->tscope : NULL;
	module__add_function(c->mod, f);
	return f;
}

/* Whether a type is a type parameter of the generic declaration being checked. */
static bool type_is_param(struct checker *c, const struct type_ref *ty)
{
	if (ty->primitive != TYPE_STRUCT) {
		return false;
	}
	struct type_decl *t = lookup_type(c, ty->struct_name);
	return t && t->is_param;
}

/* Linear values move; Free values are copied. */
static bool type_is_linear(struct checker *c, const struct type_ref *ty)
{
	return type_universe(c, ty) == UNIV_LINEAR;
}

static const char *universe_name(enum universe u)
{
	switch (u) {
	case UNIV_FREE:
		return "Free";
	case UNIV_LINEAR:
		return "Linear";
	}
	return "Free";
}

/* Universe name with its indefinite article, for diagnostics. */
static const char *universe_noun(enum universe u)
{
	switch (u) {
	case UNIV_FREE:
		return "a Free";
	case UNIV_LINEAR:
		return "a Linear";
	}
	return "a Free";
}

static struct binding *lookup_binding(struct checker *c, const char *name)
{
	for (struct scope *sc = c->scope; sc; sc = sc->parent) {
		for (int i = sc->nr_bindings - 1; i >= 0; i--) {
			if (strcmp(sc->bindings[i].name, name) == 0) {
				return &sc->bindings[i];
			}
		}
	}
	return NULL;
}

static void push_scope(struct checker *c)
{
	struct scope *sc = malloc(sizeof(*sc));
	if (!sc) {
		error("out of memory");
	}
	sc->nr_bindings = 0;
	sc->parent = c->scope;
	c->scope = sc;
}

static void pop_scope(struct checker *c)
{
	struct scope *sc = c->scope;
	c->scope = sc->parent;
	free(sc);
}

static struct binding *add_binding(struct checker *c, const char *name,
                                   struct type_ref type, bool is_var,
                                   int line, int column)
{
	if (c->scope->nr_bindings >= MAX_BINDINGS_PER_SCOPE) {
		error("too many bindings in scope");
	}
	struct binding *b = &c->scope->bindings[c->scope->nr_bindings++];
	strncpy(b->name, name, MAX_IDENT_LEN - 1);
	b->name[MAX_IDENT_LEN - 1] = '\0';
	b->type = type;
	b->is_var = is_var;
	b->is_param = false;
	b->is_consumed = false;
	b->is_borrow = false;
	b->region[0] = '\0';
	b->handling = 0;
	b->borrow_shared = 0;
	b->borrow_mut = 0;
	b->line = line;
	b->column = column;
	return b;
}

/*
 * Whether a binding's consumption state is tracked across statements, branches,
 * and loops: Linear values and mutable regional borrows
 * (`with m = &!x` / `Mut<T, R>`), which may be consumed at most once by
 * regional calls.
 */
static bool binding_is_tracked(struct checker *c, const struct binding *b)
{
	return type_is_linear(c, &b->type) || (b->is_borrow && b->is_var && b->region[0]);
}

static struct field_decl *lookup_struct_field(struct checker *c,
                                              const struct type_ref *ty,
                                              const char *field_name)
{
	if (ty->primitive != TYPE_STRUCT) {
		return NULL;
	}
	struct type_decl *t = lookup_type(c, ty->struct_name);
	if (!t || t->kind != TYPE_KIND_STRUCT) {
		return NULL;
	}
	struct variant_decl *body = &t->variants[0];
	for (int i = 0; i < body->nr_fields; i++) {
		if (strcmp(body->fields[i].name, field_name) == 0) {
			return &body->fields[i];
		}
	}
	return NULL;
}

static void snap_take(struct checker *c, struct snap *s)
{
	s->n = 0;
	for (struct scope *sc = c->scope; sc; sc = sc->parent) {
		for (int i = 0; i < sc->nr_bindings; i++) {
			struct binding *b = &sc->bindings[i];
			if (!binding_is_tracked(c, b)) {
				continue;
			}
			if (s->n >= MAX_TRACKED_BINDINGS) {
				error("too many Linear or regional borrow bindings");
			}
			s->entries[s->n].b = b;
			s->entries[s->n].consumed = b->is_consumed;
			s->n++;
		}
	}
}

/*
 * Re-read the current consumption state for the same bindings as a
 * baseline snap. Used to capture post-branch state without picking up
 * pointers into scopes that will be popped before the snap is consulted.
 */
static void snap_observe(const struct snap *baseline, struct snap *s)
{
	s->n = baseline->n;
	for (int i = 0; i < baseline->n; i++) {
		s->entries[i].b = baseline->entries[i].b;
		s->entries[i].consumed = baseline->entries[i].b->is_consumed;
	}
}

static void snap_restore(const struct snap *s)
{
	for (int i = 0; i < s->n; i++) {
		s->entries[i].b->is_consumed = s->entries[i].consumed;
	}
}

static bool snap_lookup(const struct snap *s, struct binding *b, bool fallback)
{
	for (int i = 0; i < s->n; i++) {
		if (s->entries[i].b == b) {
			return s->entries[i].consumed;
		}
	}
	return fallback;
}

static bool body_terminates(struct statement *stmt);

static bool stmt_terminates(struct statement *stmt)
{
	if (!stmt) {
		return false;
	}
	switch (stmt->type) {
	case STMT_RETURN:
	case STMT_BREAK:
	case STMT_CONTINUE:
		/* Control does not reach the statement after any of these. */
		return true;
	case STMT_WHILE:
		/* The body may not run, so control can always fall through. */
		return false;
	case STMT_IF:
		return stmt->if_statement.else_body
		    && body_terminates(stmt->if_statement.then_body)
		    && body_terminates(stmt->if_statement.else_body);
	case STMT_WITH:
		return body_terminates(stmt->with_statement.body);
	case STMT_MATCH: {
		struct match_statement *m = &stmt->match_statement;
		if (m->nr_arms == 0) {
			return false;
		}
		for (int i = 0; i < m->nr_arms; i++) {
			if (!body_terminates(m->arms[i].body)) {
				return false;
			}
		}
		return true;
	}
	default:
		return false;
	}
}

static bool body_terminates(struct statement *stmt)
{
	struct statement *last = NULL;
	while (stmt) {
		last = stmt;
		stmt = stmt->next;
	}
	return stmt_terminates(last);
}

/* Whether `stmt` or a statement nested in it, outside any inner loop, is a `break`. */
static bool body_breaks(struct statement *stmt)
{
	for (; stmt; stmt = stmt->next) {
		switch (stmt->type) {
		case STMT_BREAK:
			return true;
		case STMT_IF:
			if (body_breaks(stmt->if_statement.then_body) ||
			    body_breaks(stmt->if_statement.else_body)) {
				return true;
			}
			break;
		case STMT_WITH:
			if (body_breaks(stmt->with_statement.body)) {
				return true;
			}
			break;
		case STMT_MATCH:
			for (int i = 0; i < stmt->match_statement.nr_arms; i++) {
				if (body_breaks(stmt->match_statement.arms[i].body)) {
					return true;
				}
			}
			break;
		default:
			break;
		}
	}
	return false;
}

/*
 * Whether control can reach the end of a function body, where a function
 * with a return type would have no value to return. Unlike
 * body_terminates(), which is about what the next statement sees, this
 * knows that `while true` without a `break` never falls through.
 */
static bool body_falls_through(struct statement *stmt)
{
	struct statement *last = NULL;
	while (stmt) {
		last = stmt;
		stmt = stmt->next;
	}
	if (!last) {
		return true;
	}
	switch (last->type) {
	case STMT_RETURN:
		return false;
	case STMT_WHILE: {
		struct expression *cond = last->while_statement.condition;
		bool forever = cond->type == EXPR_BOOL && cond->bool_expression.value;
		return !forever || body_breaks(last->while_statement.body);
	}
	case STMT_IF:
		return !last->if_statement.else_body ||
		       body_falls_through(last->if_statement.then_body) ||
		       body_falls_through(last->if_statement.else_body);
	case STMT_WITH:
		return body_falls_through(last->with_statement.body);
	case STMT_MATCH: {
		struct match_statement *m = &last->match_statement;
		for (int i = 0; i < m->nr_arms; i++) {
			if (body_falls_through(m->arms[i].body)) {
				return true;
			}
		}
		return m->nr_arms == 0;
	}
	default:
		return true;
	}
}

static struct type_ref check_expr(struct checker *c, struct expression *expr);
static struct type_ref check_expr_any(struct checker *c, struct expression *expr);
static void check_block(struct checker *c, struct statement *stmt);

/*
 * A Linear binding has no implicit drop: one that is still live when its
 * scope ends was never consumed, which is a compile error. Callers skip this
 * for a block that ends in `return`; check_return covers those paths.
 */
static void check_scope_exit(struct checker *c)
{
	if (c->fn_inf.active && c->fn_inf.nr_vars > 0) {
		return;
	}
	struct scope *sc = c->scope;
	for (int i = 0; i < sc->nr_bindings; i++) {
		struct binding *b = &sc->bindings[i];
		if (b->is_borrow || b->is_consumed || !type_is_linear(c, &b->type)) {
			continue;
		}
		check_error(c, b->line, b->column,
		            "Linear binding '%s' is never consumed; move, return, or destructure it before its scope ends",
		            b->name);
	}
}

/* `return` leaves every enclosing scope at once, so none may hold a live Linear binding. */
static void check_return(struct checker *c, struct statement *stmt)
{
	if (c->fn_inf.active && c->fn_inf.nr_vars > 0) {
		return;
	}
	for (struct scope *sc = c->scope; sc; sc = sc->parent) {
		for (int i = 0; i < sc->nr_bindings; i++) {
			struct binding *b = &sc->bindings[i];
			if (b->is_borrow || b->is_consumed || !type_is_linear(c, &b->type)) {
				continue;
			}
			check_error(c, stmt->line, stmt->column,
			            "Linear binding '%s' is still live at return; consume it first",
			            b->name);
		}
	}
}

/*
 * A Linear value that is not held by a name has to be moved somewhere.
 * Reading through it (a field access or a borrowing method call) would
 * leave the temporary with no owner and silently discard it.
 */
static void check_linear_temporary(struct checker *c, struct expression *expr,
                                   const struct type_ref *type)
{
	if (c->fn_inf.active && c->fn_inf.nr_vars > 0) {
		return;
	}
	if (expr->type != EXPR_IDENT && type_is_linear(c, type)) {
		check_error(c, expr->line, expr->column,
		            "Linear temporary would be discarded; bind it to a name first");
	}
}

static void log_event(struct checker *c, struct binding *b, bool is_move, int line, int column)
{
	if (c->nr_events == c->max_events) {
		c->max_events = c->max_events ? c->max_events * 2 : 64;
		c->events = realloc(c->events, (size_t)c->max_events * sizeof(*c->events));
		if (!c->events) {
			error("out of memory");
		}
	}
	c->events[c->nr_events++] = (struct event){ b, is_move, line, column };
}

/* If expr is an identifier referring to a Linear binding, mark consumed. */
static void consume_if_ident(struct checker *c, struct expression *expr)
{
	if (c->fn_inf.active && c->fn_inf.nr_vars > 0) {
		return;
	}
	if (!expr || expr->type != EXPR_IDENT) {
		return;
	}
	struct binding *b = lookup_binding(c, expr->ident_expression.name);
	if (!b || !type_is_linear(c, &b->type)) {
		return;
	}
	if (c->in_contract) {
		check_error(c, expr->line, expr->column,
		            "cannot move value '%s' inside a contract", b->name);
	}
	if (b->is_borrow) {
		check_error(c, expr->line, expr->column,
		            "cannot move out of borrowed '%s'", b->name);
	}
	if (b->borrow_mut > 0) {
		check_error(c, expr->line, expr->column,
		            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
		            b->name);
	}
	if (b->borrow_shared > 0) {
		check_error(c, expr->line, expr->column,
		            "cannot move '%s' while it is borrowed by 'with'", b->name);
	}
	b->is_consumed = true;
	log_event(c, b, true, expr->line, expr->column);
}

/*
 * Consumes a mutable regional borrow when it is passed to a `Mut<T, R>` or `Ref<T, R>`
 * receiver or parameter, preventing two aliasing mutable slices or mutating a
 * container after taking a slice in the same region.
 */
static void consume_mut_regional_borrow(struct checker *c, struct expression *expr)
{
	if (!expr) {
		return;
	}
	struct expression *root_expr = expr;
	while (root_expr->type == EXPR_FIELD_ACCESS) {
		root_expr = root_expr->field_access_expression.object;
	}
	if (root_expr->type != EXPR_IDENT) {
		return;
	}
	struct binding *root = lookup_binding(c, root_expr->ident_expression.name);
	if (!root || !root->is_borrow || !root->is_var || !root->region[0]) {
		return;
	}
	if (root->is_consumed) {
		check_error(c, expr->line, expr->column,
		            "use of moved value '%s'", root->name);
	}
	root->is_consumed = true;
	log_event(c, root, true, expr->line, expr->column);
}

static const char *extract_expr_region(struct checker *c, struct expression *expr)
{
	if (!expr) {
		return NULL;
	}
	struct expression *root_expr = expr;
	while (root_expr->type == EXPR_FIELD_ACCESS) {
		root_expr = root_expr->field_access_expression.object;
	}
	if (root_expr->type != EXPR_IDENT) {
		return NULL;
	}
	struct binding *root = lookup_binding(c, root_expr->ident_expression.name);
	if (!root || !root->is_borrow || !root->region[0]) {
		return NULL;
	}
	return root->region;
}

/*
 * A call at (line, column) requires `effect`. It must be available there:
 * handled by an enclosing `with` or named in the enclosing function's effect
 * clause. `what` describes the call.
 */
static void require_effect(struct checker *c, const char *effect, int line, int column,
                           const char *what, const char *name)
{
	if (c->in_contract) {
		check_error(c, line, column,
		            "%s '%s' uses effect '%s', which is not allowed inside a contract; contracts must be pure",
		            what, name, effect);
	}
	for (int i = c->nr_handled - 1; i >= 0; i--) {
		if (strcmp(c->handled[i], effect) == 0) {
			return;
		}
	}
	for (int i = 0; i < c->func->nr_effects; i++) {
		if (strcmp(c->func->effects[i].name, effect) == 0) {
			c->effect_used[i] = true;
			return;
		}
	}
	if (c->is_main) {
		check_error(c, line, column,
		            "%s '%s' uses effect '%s', which is not available in 'main'; handle it with 'with ...: %s'",
		            what, name, effect, effect);
	}
	check_error(c, line, column,
	            "%s '%s' uses effect '%s', which is not available in '%s'; add 'uses %s' to its signature or handle it with 'with ...: %s'",
	            what, name, effect, c->func->name, effect, effect);
}

/* ======================================================================== */
/* Per-function Hindley-Milner local type inference                         */
/* ======================================================================== */

static void resolve_int_literal_expr(struct expression *expr, struct type_ref ty);

static void fn_infer_init(struct fn_infer *fi)
{
	memset(fi, 0, sizeof(*fi));
}

static void fn_infer_free(struct fn_infer *fi)
{
	free(fi->vars);
	free(fi->lits);
	free(fi->rewrites);
	free(fi->obs);
	memset(fi, 0, sizeof(*fi));
}

static int infer_var_id(const struct type_ref *ty)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return -1;
	}
	const char *s = ty->struct_name;
	if (s[0] != '?' || s[1] < '0' || s[1] > '9') {
		return -1;
	}
	int id = 0;
	for (int i = 1; s[i]; i++) {
		if (s[i] < '0' || s[i] > '9') {
			return -1;
		}
		id = id * 10 + (s[i] - '0');
	}
	return id;
}

static struct type_ref infer_var_type_ref(int id)
{
	struct type_ref t = {0};
	t.primitive = TYPE_STRUCT;
	snprintf(t.struct_name, sizeof(t.struct_name), "?%d", id);
	return t;
}

static bool type_has_infer_var(const struct checker *c, const struct type_ref *ty)
{
	if (c->fn_inf.nr_vars == 0 || !ty || ty->primitive != TYPE_STRUCT) {
		return false;
	}
	const char *p = strchr(ty->struct_name, '?');
	return p && p[1] >= '0' && p[1] <= '9';
}

static int fn_infer_fresh(struct checker *c, const char *param_name, const char *decl_name,
                          bool is_region, bool is_bitcast, int line, int column)
{
	struct fn_infer *fi = &c->fn_inf;
	if (fi->nr_vars == fi->cap_vars) {
		fi->cap_vars = fi->cap_vars ? fi->cap_vars * 2 : 16;
		fi->vars = realloc(fi->vars, (size_t)fi->cap_vars * sizeof(*fi->vars));
		if (!fi->vars) {
			error("out of memory");
		}
	}
	int id = fi->nr_vars++;
	struct infer_var *v = &fi->vars[id];
	memset(v, 0, sizeof(*v));
	v->parent = id;
	v->rank = 0;
	v->is_region = is_region;
	v->is_bitcast = is_bitcast;
	copy_str(v->param_name, sizeof(v->param_name), param_name ? param_name : "");
	copy_str(v->decl_name, sizeof(v->decl_name), decl_name ? decl_name : "");
	v->line = line;
	v->column = column;
	return id;
}

/* Iterative two-pass union-find root lookup with path compression. */
static int fn_infer_find(struct fn_infer *fi, int id)
{
	if (id < 0 || id >= fi->nr_vars) {
		return id;
	}
	int root = id;
	while (fi->vars[root].parent != root) {
		root = fi->vars[root].parent;
	}
	int cur = id;
	while (fi->vars[cur].parent != root) {
		int next = fi->vars[cur].parent;
		fi->vars[cur].parent = root;
		cur = next;
	}
	return root;
}

static void fn_infer_add_literal(struct checker *c, int id, struct expression *lit)
{
	if (!lit) {
		return;
	}
	struct fn_infer *fi = &c->fn_inf;
	int root = fn_infer_find(fi, id);
	if (root < 0 || root >= fi->nr_vars) {
		return;
	}
	fi->vars[root].has_literal = true;
	if (fi->nr_lits == fi->cap_lits) {
		fi->cap_lits = fi->cap_lits ? fi->cap_lits * 2 : 16;
		fi->lits = realloc(fi->lits, (size_t)fi->cap_lits * sizeof(*fi->lits));
		if (!fi->lits) {
			error("out of memory");
		}
	}
	fi->lits[fi->nr_lits].expr = lit;
	fi->lits[fi->nr_lits].var_id = root;
	fi->nr_lits++;
}

static void fn_infer_record_rewrite(struct checker *c, enum ast_rewrite_kind kind,
                                    void *node, struct type_ref ty)
{
	struct fn_infer *fi = &c->fn_inf;
	if (fi->nr_rewrites == fi->cap_rewrites) {
		fi->cap_rewrites = fi->cap_rewrites ? fi->cap_rewrites * 2 : 32;
		fi->rewrites = realloc(fi->rewrites, (size_t)fi->cap_rewrites * sizeof(*fi->rewrites));
		if (!fi->rewrites) {
			error("out of memory");
		}
	}
	fi->rewrites[fi->nr_rewrites].kind = kind;
	fi->rewrites[fi->nr_rewrites].node = node;
	fi->rewrites[fi->nr_rewrites].ty = ty;
	fi->nr_rewrites++;
}

static struct infer_ob *fn_infer_add_ob(struct checker *c, enum infer_ob_kind kind)
{
	struct fn_infer *fi = &c->fn_inf;
	if (fi->nr_obs == fi->cap_obs) {
		fi->cap_obs = fi->cap_obs ? fi->cap_obs * 2 : 16;
		fi->obs = realloc(fi->obs, (size_t)fi->cap_obs * sizeof(*fi->obs));
		if (!fi->obs) {
			error("out of memory");
		}
	}
	struct infer_ob *ob = &fi->obs[fi->nr_obs++];
	memset(ob, 0, sizeof(*ob));
	ob->kind = kind;
	return ob;
}

/* Follow head bindings of `ty` to a non-bound inference var or concrete head. */
static struct type_ref fn_infer_resolve(struct checker *c, const struct type_ref *ty)
{
	if (c->fn_inf.nr_vars == 0 || !ty || ty->primitive != TYPE_STRUCT) {
		return ty ? *ty : free_type();
	}
	struct type_ref cur = *ty;
	int hops = c->fn_inf.nr_vars + 2;
	while (hops-- > 0) {
		int vid = infer_var_id(&cur);
		if (vid < 0 || vid >= c->fn_inf.nr_vars) {
			break;
		}
		int root = fn_infer_find(&c->fn_inf, vid);
		if (c->fn_inf.vars[root].bound) {
			cur = c->fn_inf.vars[root].value;
		} else {
			return infer_var_type_ref(root);
		}
	}
	return cur;
}

/* Replace all bound `?k` recursively; unbound vars become their canonical `?root`. */
static struct type_ref fn_infer_zonk_depth(struct checker *c, const struct type_ref *ty, int depth)
{
	if (c->fn_inf.nr_vars == 0 || !ty || ty->primitive != TYPE_STRUCT || depth > MAX_TYPE_DEPTH * 2) {
		return ty ? *ty : free_type();
	}
	struct type_ref head = fn_infer_resolve(c, ty);
	if (head.primitive != TYPE_STRUCT) {
		return head;
	}
	if (!strchr(head.struct_name, '?')) {
		return head;
	}
	if (infer_var_id(&head) >= 0) {
		return head;
	}
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(head.struct_name, base, args, &nr_args)) {
		return head;
	}
	char out[MAX_TYPE_NAME];
	size_t len = (size_t)snprintf(out, sizeof(out), "%s<", base);
	for (int i = 0; i < nr_args; i++) {
		struct type_ref a = type_ref__from_name(args[i]);
		struct type_ref za = fn_infer_zonk_depth(c, &a, depth + 1);
		const char *aname = type_ref__name(&za);
		if (len + strlen(aname) + 2 >= sizeof(out)) {
			return head;
		}
		len += (size_t)snprintf(out + len, sizeof(out) - len, "%s%s", i ? "," : "", aname);
	}
	snprintf(out + len, sizeof(out) - len, ">");
	return struct_type_ref(out);
}

static struct type_ref fn_infer_zonk_partial(struct checker *c, const struct type_ref *ty)
{
	if (c->fn_inf.nr_vars == 0 || !ty || ty->primitive != TYPE_STRUCT) {
		return ty ? *ty : free_type();
	}
	if (!strchr(ty->struct_name, '?')) {
		return *ty;
	}
	return fn_infer_zonk_depth(c, ty, 0);
}

/* Occurs check: does `root_id` appear anywhere inside `ty`? */
static bool fn_infer_occurs_depth(struct checker *c, int root_id, const struct type_ref *ty,
                                  int depth)
{
	if (depth > MAX_TYPE_DEPTH * 2) {
		return true;
	}
	struct type_ref head = fn_infer_resolve(c, ty);
	if (head.primitive != TYPE_STRUCT) {
		return false;
	}
	int vid = infer_var_id(&head);
	if (vid >= 0) {
		return fn_infer_find(&c->fn_inf, vid) == root_id;
	}
	if (!strchr(head.struct_name, '?')) {
		return false;
	}
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(head.struct_name, base, args, &nr_args)) {
		return false;
	}
	for (int i = 0; i < nr_args; i++) {
		struct type_ref a = type_ref__from_name(args[i]);
		if (fn_infer_occurs_depth(c, root_id, &a, depth + 1)) {
			return true;
		}
	}
	return false;
}

static bool fn_infer_unify(struct checker *c, const struct type_ref *a, const struct type_ref *b,
                           struct expression *at);

static bool fn_infer_bind(struct checker *c, int var_id, const struct type_ref *ty,
                          struct expression *at)
{
	struct fn_infer *fi = &c->fn_inf;
	int root = fn_infer_find(fi, var_id);
	struct type_ref target = fn_infer_resolve(c, ty);
	int other = infer_var_id(&target);
	if (other >= 0) {
		int rother = fn_infer_find(fi, other);
		if (root == rother) {
			return true;
		}
		if (fi->vars[root].bound && fi->vars[rother].bound) {
			struct type_ref v1 = fi->vars[root].value;
			struct type_ref v2 = fi->vars[rother].value;
			return fn_infer_unify(c, &v1, &v2, at);
		}
		if (fi->vars[root].bound) {
			struct type_ref v1 = fi->vars[root].value;
			return fn_infer_bind(c, rother, &v1, at);
		}
		if (fi->vars[rother].bound) {
			struct type_ref v2 = fi->vars[rother].value;
			return fn_infer_bind(c, root, &v2, at);
		}
		/* Union by rank; preserve has_literal on surviving root. */
		if (fi->vars[root].rank < fi->vars[rother].rank) {
			int tmp = root;
			root = rother;
			rother = tmp;
		}
		fi->vars[rother].parent = root;
		if (fi->vars[rother].has_literal) {
			fi->vars[root].has_literal = true;
		}
		if (fi->vars[root].rank == fi->vars[rother].rank) {
			fi->vars[root].rank++;
		}
		return true;
	}
	if (fi->vars[root].bound) {
		struct type_ref existing = fi->vars[root].value;
		return fn_infer_unify(c, &existing, &target, at);
	}
	if (fn_infer_occurs_depth(c, root, &target, 0)) {
		if (at) {
			check_error(c, at->line, at->column,
			            "cannot infer infinite recursive type for type parameter '%s' of '%s'",
			            fi->vars[root].param_name, fi->vars[root].decl_name);
		}
		return false;
	}
	fi->vars[root].bound = true;
	fi->vars[root].value = target;
	return true;
}

static bool fn_infer_unify(struct checker *c, const struct type_ref *a, const struct type_ref *b,
                           struct expression *at)
{
	struct type_ref ra = fn_infer_resolve(c, a);
	struct type_ref rb = fn_infer_resolve(c, b);

	if (ra.primitive == TYPE_UNKNOWN || rb.primitive == TYPE_UNKNOWN ||
	    ra.primitive == TYPE_VOID || rb.primitive == TYPE_VOID) {
		return true;
	}
	int va = infer_var_id(&ra);
	int vb = infer_var_id(&rb);
	if (ra.primitive == TYPE_INT_LITERAL) {
		if (vb >= 0) {
			fn_infer_add_literal(c, vb, at);
			return true;
		}
		return type_is_numeric(&rb) || rb.primitive == TYPE_INT_LITERAL;
	}
	if (rb.primitive == TYPE_INT_LITERAL) {
		if (va >= 0) {
			fn_infer_add_literal(c, va, at);
			return true;
		}
		return type_is_numeric(&ra) || ra.primitive == TYPE_INT_LITERAL;
	}
	if (ra.primitive == TYPE_STRING_LITERAL || rb.primitive == TYPE_STRING_LITERAL) {
		return true;
	}
	if (va >= 0) {
		return fn_infer_bind(c, va, &rb, at);
	}
	if (vb >= 0) {
		return fn_infer_bind(c, vb, &ra, at);
	}
	if (type_ref__equal(&ra, &rb)) {
		return true;
	}
	if (ra.primitive != TYPE_STRUCT || rb.primitive != TYPE_STRUCT) {
		return false;
	}
	char abase[MAX_TYPE_NAME];
	char bbase[MAX_TYPE_NAME];
	char aargs[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	char bargs[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int an = 0;
	int bn = 0;
	if (!type_name__split(ra.struct_name, abase, aargs, &an) ||
	    !type_name__split(rb.struct_name, bbase, bargs, &bn) ||
	    strcmp(abase, bbase) != 0 || an != bn) {
		return false;
	}
	for (int i = 0; i < an; i++) {
		struct type_ref pa = type_ref__from_name(aargs[i]);
		struct type_ref pb = type_ref__from_name(bargs[i]);
		if (!fn_infer_unify(c, &pa, &pb, at)) {
			return false;
		}
	}
	return true;
}

/*
 * Template lookup helpers for headed generic types whose arguments still
 * contain open inference variables (e.g. `Vec<?0,SystemAllocator>`).
 * These never instantiate or mutate `c->mod->types`.
 */
static bool lookup_open_struct_field(struct checker *c, const struct type_ref *ty,
                                     const char *field_name, struct type_ref *out_ty)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return false;
	}
	char base[MAX_TYPE_NAME];
	char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(ty->struct_name, base, arg_names, &nr_args)) {
		return false;
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g || g->kind != TYPE_KIND_STRUCT || nr_args != g->nr_type_params) {
		return false;
	}
	struct type_ref args[MAX_TYPE_PARAMS];
	for (int i = 0; i < nr_args; i++) {
		args[i] = type_ref__from_name(arg_names[i]);
	}
	struct variant_decl *body = &g->variants[0];
	for (int i = 0; i < body->nr_fields; i++) {
		if (strcmp(body->fields[i].name, field_name) == 0) {
			*out_ty = type_ref__subst(&body->fields[i].type, g->type_params, args, nr_args);
			*out_ty = fn_infer_zonk_partial(c, out_ty);
			return true;
		}
	}
	return false;
}

static bool lookup_open_method(struct checker *c, const struct type_ref *ty, const char *member,
                               struct function_decl *out_sig, struct type_decl **out_template)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return false;
	}
	char base[MAX_TYPE_NAME];
	char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(ty->struct_name, base, arg_names, &nr_args)) {
		return false;
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g || nr_args != g->nr_type_params) {
		return false;
	}
	struct function_decl *m = lookup_method(g, member);
	if (!m) {
		return false;
	}
	struct type_ref args[MAX_TYPE_PARAMS];
	for (int i = 0; i < nr_args; i++) {
		args[i] = type_ref__from_name(arg_names[i]);
	}
	memset(out_sig, 0, sizeof(*out_sig));
	*out_sig = *m;
	out_sig->body = NULL;
	out_sig->nr_requires = 0;
	out_sig->nr_ensures = 0;
	for (int i = 0; i < out_sig->nr_params; i++) {
		out_sig->params[i].type = type_ref__subst(&m->params[i].type, g->type_params,
		                                          args, nr_args);
		out_sig->params[i].type = fn_infer_zonk_partial(c, &out_sig->params[i].type);
	}
	out_sig->return_type = type_ref__subst(&m->return_type, g->type_params, args, nr_args);
	out_sig->return_type = fn_infer_zonk_partial(c, &out_sig->return_type);
	if (out_template) {
		*out_template = g;
	}
	return true;
}

static bool lookup_open_variant(struct checker *c, const struct type_ref *ty,
                                const char *variant_name, struct variant_decl *out_v,
                                struct type_decl **out_template)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return false;
	}
	char base[MAX_TYPE_NAME];
	char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(ty->struct_name, base, arg_names, &nr_args)) {
		return false;
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g || nr_args != g->nr_type_params) {
		return false;
	}
	struct variant_decl *src = NULL;
	if (g->kind == TYPE_KIND_STRUCT) {
		if (strcmp(variant_name, g->name) == 0) {
			src = &g->variants[0];
		}
	} else {
		for (int i = 0; i < g->nr_variants; i++) {
			if (strcmp(g->variants[i].name, variant_name) == 0) {
				src = &g->variants[i];
				break;
			}
		}
	}
	if (!src) {
		return false;
	}
	struct type_ref args[MAX_TYPE_PARAMS];
	for (int i = 0; i < nr_args; i++) {
		args[i] = type_ref__from_name(arg_names[i]);
	}
	*out_v = *src;
	for (int f = 0; f < out_v->nr_fields; f++) {
		out_v->fields[f].type = type_ref__subst(&src->fields[f].type, g->type_params,
		                                        args, nr_args);
		out_v->fields[f].type = fn_infer_zonk_partial(c, &out_v->fields[f].type);
	}
	if (out_template) {
		*out_template = g;
	}
	return true;
}

/* ======================================================================== */
/* Inference of type arguments                                              */
/* ======================================================================== */

/*
 * Type arguments are never written in an expression. A struct literal, an
 * enum constructor, a type method call, and a call to a generic function
 * name the generic declaration alone, and each type parameter is determined
 * from the operands and from the type the context expects.
 */
struct inference {
	/* The generic declaration, for diagnostics. */
	const char *what;
	const struct type_param *params;
	int n;
	struct type_ref args[MAX_TYPE_PARAMS];
	bool bound[MAX_TYPE_PARAMS];
	/* Whether an integer literal operand has this parameter's type. */
	bool has_literal[MAX_TYPE_PARAMS];
	/* Every such operand, and the type parameter whose type it takes. */
	struct expression *literals[MAX_OPERANDS];
	int literal_param[MAX_OPERANDS];
	int nr_literals;
	/* Whether the expected type leaves this parameter to an integer literal. */
	bool literal_expected[MAX_TYPE_PARAMS];
};

/*
 * Stands in an expected type for a type parameter that only integer
 * literals have had so far: an operand that determines the type parameter
 * is free to, and one that does not takes the default of a literal, i32.
 * No type has this name.
 */
#define LITERAL_HOLE "?"

static bool type_has_literal_hole(const struct type_ref *ty)
{
	if (!ty || ty->primitive != TYPE_STRUCT) {
		return false;
	}
	for (const char *p = ty->struct_name; *p; p++) {
		if (*p == '?' && !(p[1] >= '0' && p[1] <= '9')) {
			return true;
		}
	}
	return false;
}

static bool is_literal_hole(const struct type_ref *ty)
{
	return ty->primitive == TYPE_STRUCT && strcmp(ty->struct_name, LITERAL_HOLE) == 0;
}

static void infer_init(struct inference *inf, const char *what,
                       const struct type_param *params, int n)
{
	memset(inf, 0, sizeof(*inf));
	inf->what = what;
	inf->params = params;
	inf->n = n;
}

static int infer_param_index(const struct inference *inf, const char *name)
{
	for (int i = 0; i < inf->n; i++) {
		if (strcmp(inf->params[i].name, name) == 0) {
			return i;
		}
	}
	return -1;
}

/*
 * Matches a declared type, which may mention type parameters, against the
 * type of a value. Returns false if the two cannot be the same type. `at`
 * is the operand, or NULL when `actual` is only the expected type, which
 * may differ without that being the fault of this expression.
 */
static bool infer_unify(struct checker *c, struct inference *inf, const struct type_ref *pattern,
                        const struct type_ref *actual, struct expression *at)
{
	if (pattern->primitive != TYPE_STRUCT) {
		if (c->fn_inf.active && infer_var_id(actual) >= 0) {
			return fn_infer_unify(c, pattern, actual, at);
		}
		return true;
	}
	if (actual->primitive == TYPE_UNKNOWN || actual->primitive == TYPE_VOID) {
		return true;
	}
	struct type_ref resolved_actual =
		c->fn_inf.nr_vars > 0 ? fn_infer_zonk_partial(c, actual) : *actual;
	actual = &resolved_actual;
	int idx = infer_param_index(inf, pattern->struct_name);
	if (idx >= 0) {
		if (is_literal_hole(actual) || type_has_literal_hole(actual)) {
			if (is_literal_hole(actual)) {
				inf->literal_expected[idx] = true;
			}
			/* A type that is still open with a literal hole determines nothing. */
			return true;
		}
		if (actual->primitive == TYPE_INT_LITERAL) {
			/* A literal has no type of its own and determines nothing, unless
			 * this parameter is already bound to an HM inference variable. */
			if (inf->bound[idx] && infer_var_id(&inf->args[idx]) >= 0) {
				fn_infer_add_literal(c, infer_var_id(&inf->args[idx]), at);
				return true;
			}
			if (at && inf->nr_literals < MAX_OPERANDS) {
				inf->has_literal[idx] = true;
				inf->literals[inf->nr_literals] = at;
				inf->literal_param[inf->nr_literals++] = idx;
			}
			return true;
		}
		if (!inf->bound[idx]) {
			inf->args[idx] = *actual;
			inf->bound[idx] = true;
			return true;
		}
		struct type_ref existing =
			c->fn_inf.nr_vars > 0 ? fn_infer_zonk_partial(c, &inf->args[idx]) : inf->args[idx];
		inf->args[idx] = existing;
		if (type_ref__equal(&inf->args[idx], actual)) {
			return true;
		}
		if (c->fn_inf.active &&
		    (type_has_infer_var(c, &inf->args[idx]) || type_has_infer_var(c, actual))) {
			if (fn_infer_unify(c, &inf->args[idx], actual, at)) {
				inf->args[idx] = fn_infer_zonk_partial(c, &inf->args[idx]);
				return true;
			}
		}
		if (at) {
			check_error(c, at->line, at->column,
			            "type parameter '%s' of '%s' is '%s' here, but '%s' elsewhere in the same expression",
			            inf->params[idx].name, inf->what, type_ref_name(actual),
			            type_ref_name(&inf->args[idx]));
		}
		return false;
	}

	/* If `actual` is a bare HM inference variable `?k`, materialize any
	 * unbound params of `inf` mentioned by `pattern` and unify `?k` with
	 * the instantiated pattern. */
	if (c->fn_inf.active && infer_var_id(actual) >= 0) {
		for (int i = 0; i < inf->n; i++) {
			if (!inf->bound[i] && type_name__mentions(pattern->struct_name, inf->params[i].name)) {
				int line = at ? at->line : c->line;
				int col = at ? at->column : c->column;
				int vid = fn_infer_fresh(c, inf->params[i].name, inf->what,
				                         inf->params[i].is_region, false, line, col);
				inf->args[i] = infer_var_type_ref(vid);
				inf->bound[i] = true;
			}
		}
		struct type_ref inst_pat = type_ref__subst(pattern, inf->params, inf->args, inf->n);
		return fn_infer_unify(c, &inst_pat, actual, at);
	}

	char pbase[MAX_TYPE_NAME];
	char abase[MAX_TYPE_NAME];
	char pargs[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	char aargs[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int pn = 0;
	int an = 0;
	if (!type_name__split(pattern->struct_name, pbase, pargs, &pn)) {
		return true;
	}
	if (actual->primitive != TYPE_STRUCT ||
	    !type_name__split(actual->struct_name, abase, aargs, &an) ||
	    strcmp(pbase, abase) != 0 || pn != an) {
		return false;
	}
	for (int i = 0; i < pn; i++) {
		struct type_ref p = type_ref__from_name(pargs[i]);
		struct type_ref a = type_ref__from_name(aargs[i]);
		if (!infer_unify(c, inf, &p, &a, at)) {
			return false;
		}
	}
	return true;
}

static void check_param_slot(struct checker *c, const struct type_ref *slot,
                             const struct type_ref *actual, struct expression *at);

/* An operand has to have the declared type of its field or parameter. */
static void infer_operand(struct checker *c, struct inference *inf, const struct type_ref *pattern,
                          const struct type_ref *actual, struct expression *at)
{
	if (!infer_unify(c, inf, pattern, actual, at)) {
		check_error(c, at->line, at->column, "expected a value of type '%s', found '%s'",
		            type_ref_name(pattern), type_ref_name(actual));
	}
	/* A slot whose type mentions no type parameter of the declaration
	 * determines nothing, but a value of parameter type still has to have
	 * its type; see check_param_slot. */
	bool generic_slot = false;
	for (int i = 0; i < inf->n && !generic_slot; i++) {
		generic_slot = pattern->primitive == TYPE_STRUCT &&
		               type_name__mentions(pattern->struct_name, inf->params[i].name);
	}
	if (!generic_slot) {
		check_param_slot(c, pattern, actual, at);
	}
}

/*
 * The type the declaration expects of an operand, once every type parameter
 * it mentions is determined. Until then it determines nothing. With
 * `literal_holes`, a type parameter that only integer literals have had so
 * far is left open in the expected type, for the operand to determine.
 */
static bool infer_expected(struct checker *c, struct inference *inf, const struct type_ref *pattern,
                           bool literal_holes, struct type_ref *out)
{
	struct type_ref args[MAX_TYPE_PARAMS];
	for (int i = 0; i < inf->n; i++) {
		args[i] = c->fn_inf.nr_vars > 0 ? fn_infer_zonk_partial(c, &inf->args[i]) : inf->args[i];
		if (inf->bound[i] || pattern->primitive != TYPE_STRUCT ||
		    !type_name__mentions(pattern->struct_name, inf->params[i].name)) {
			continue;
		}
		if (!literal_holes || (!inf->has_literal[i] && !inf->literal_expected[i])) {
			return false;
		}
		args[i] = struct_type_ref(LITERAL_HOLE);
	}
	*out = type_ref__subst(pattern, inf->params, args, inf->n);
	return true;
}

/*
 * `Base<P1,P2>`: a generic declaration applied to its own type parameters.
 * The parser has checked that the name of a generic type fits.
 */
static void generic_identity(char *out, size_t size, const char *base,
                             const struct type_param *params, int n)
{
	if (!type_name__identity(out, size, base, params, n)) {
		error("the type parameter names of '%s' are too long", base);
	}
}

/* An expected type that instantiates `base` gives its type arguments. */
static void infer_from_expected(struct checker *c, struct inference *inf, const char *base,
                                const struct type_ref *expected)
{
	if (!expected || expected->primitive != TYPE_STRUCT) {
		return;
	}
	struct type_ref pattern = {0};
	pattern.primitive = TYPE_STRUCT;
	generic_identity(pattern.struct_name, sizeof(pattern.struct_name), base, inf->params, inf->n);
	infer_unify(c, inf, &pattern, expected, NULL);
}

/*
 * Assigns a concrete integer type to an untyped integer-literal expression
 * tree once its context or sibling determines the type (for example `~0`
 * in `~0 == x` or `1 << 40` in `(1 << 40) | x`).
 */
static void resolve_int_literal_expr(struct expression *expr, struct type_ref ty)
{
	if (!expr) {
		return;
	}
	switch (expr->type) {
	case EXPR_BORROW:
		resolve_int_literal_expr(expr->borrow_expression.operand, ty);
		break;
	case EXPR_UNARY: {
		const char *op = expr->unary_expression.op;
		if (strcmp(op, "~") == 0) {
			expr->unary_expression.has_op_type = true;
			expr->unary_expression.op_type = ty;
			resolve_int_literal_expr(expr->unary_expression.operand, ty);
		} else if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0) {
			resolve_int_literal_expr(expr->unary_expression.operand, ty);
		}
		break;
	}
	case EXPR_BINARY: {
		const char *op = expr->binary_expression.op;
		if (strcmp(op, "&") == 0 || strcmp(op, "|") == 0 || strcmp(op, "^") == 0) {
			expr->binary_expression.has_op_type = true;
			expr->binary_expression.op_type = ty;
			resolve_int_literal_expr(expr->binary_expression.left, ty);
			resolve_int_literal_expr(expr->binary_expression.right, ty);
		} else if (strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) {
			expr->binary_expression.has_op_type = true;
			expr->binary_expression.op_type = ty;
			resolve_int_literal_expr(expr->binary_expression.left, ty);
		} else if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
		           strcmp(op, "*") == 0 || strcmp(op, "/") == 0 ||
		           strcmp(op, "%") == 0) {
			resolve_int_literal_expr(expr->binary_expression.left, ty);
			resolve_int_literal_expr(expr->binary_expression.right, ty);
		}
		break;
	}
	default:
		break;
	}
}

static void check_literal_against_type(struct checker *c, struct expression *lit,
                                       const struct type_ref *ty, const char *param_name,
                                       const char *what)
{
	unsigned long long max;
	bool is_unsigned;

	if (ty->primitive == TYPE_BOOL || ty->primitive == TYPE_C_BOOL ||
	    ty->primitive == TYPE_C_STR || ty->primitive == TYPE_STRUCT) {
		check_error(c, lit->line, lit->column,
		            "an integer cannot have type '%s', which is type parameter '%s' of '%s' here",
		            type_ref_name(ty), param_name, what);
	}
	if (type_is_integer(ty)) {
		resolve_int_literal_expr(lit, *ty);
	}
	if (!integer_type_range(ty->primitive, &max, &is_unsigned)) {
		return;
	}
	bool negated = lit->type == EXPR_UNARY && strcmp(lit->unary_expression.op, "-") == 0 &&
	               lit->unary_expression.operand->type == EXPR_INTEGER;
	if (negated && is_unsigned) {
		check_error(c, lit->line, lit->column,
		            "type parameter '%s' of '%s' is '%s', which is unsigned, but this value is negative",
		            param_name, what, type_ref_name(ty));
	}
	if (negated && lit->unary_expression.operand->integer_expression.value > max + 1) {
		check_error(c, lit->line, lit->column,
		            "integer literal -%llu does not fit '%s', the type of type parameter '%s' of '%s'",
		            lit->unary_expression.operand->integer_expression.value,
		            type_ref_name(ty), param_name, what);
	}
	if (lit->type == EXPR_INTEGER && lit->integer_expression.value > max) {
		check_error(c, lit->line, lit->column,
		            "integer literal %llu does not fit '%s', the type of type parameter '%s' of '%s'",
		            lit->integer_expression.value, type_ref_name(ty), param_name, what);
	}
}

/* An integer literal takes the type inferred for its type parameter. */
static void check_inferred_literal(struct checker *c, struct inference *inf,
                                   struct expression *lit, int idx)
{
	const struct type_ref *ty = &inf->args[idx];
	if (c->fn_inf.active && infer_var_id(ty) >= 0) {
		fn_infer_add_literal(c, infer_var_id(ty), lit);
		return;
	}
	check_literal_against_type(c, lit, ty, inf->params[idx].name, inf->what);
}

/*
 * Every type parameter must be determined by now, or (during Pass 1 of a
 * function body) left as an open inference variable `?k` to be constrained
 * by subsequent statements. Writes `Base<Args>` to `name`.
 */
static void infer_finish(struct checker *c, struct inference *inf, const char *base,
                         struct expression *at, char *name)
{
	for (int i = 0; i < inf->n; i++) {
		if (inf->bound[i] && c->fn_inf.nr_vars > 0) {
			inf->args[i] = fn_infer_zonk_partial(c, &inf->args[i]);
		}
		if (!inf->bound[i]) {
			if (!inf->has_literal[i] && !inf->literal_expected[i]) {
				if (c->fn_inf.active) {
					int vid = fn_infer_fresh(c, inf->params[i].name, inf->what,
					                         inf->params[i].is_region, false,
					                         at->line, at->column);
					inf->args[i] = infer_var_type_ref(vid);
					inf->bound[i] = true;
					continue;
				}
				check_error(c, at->line, at->column,
				            "cannot infer type parameter '%s' of '%s'; add a type annotation to the binding that receives this value",
				            inf->params[i].name, inf->what);
			}
			/* As for a `let` without an annotation. */
			inf->args[i] = primitive_type_ref(TYPE_I32);
			inf->bound[i] = true;
		}
	}
	/* Each literal has to fit, not only the first of a type parameter. */
	for (int i = 0; i < inf->nr_literals; i++) {
		check_inferred_literal(c, inf, inf->literals[i], inf->literal_param[i]);
	}
	size_t len = (size_t)snprintf(name, MAX_TYPE_NAME, "%s<", base);
	for (int i = 0; i < inf->n; i++) {
		const char *arg = type_ref_name(&inf->args[i]);
		if (len + strlen(arg) + 2 > MAX_TYPE_NAME) {
			check_error(c, at->line, at->column,
			            "type arguments nest too deeply in an instantiation of '%s'", inf->what);
		}
		len += (size_t)snprintf(name + len, MAX_TYPE_NAME - len, "%s%s", i ? "," : "", arg);
	}
	snprintf(name + len, MAX_TYPE_NAME - len, ">");
	c->line = at->line;
	c->column = at->column;
}

/*
 * Solves deferred field/method obligations on bare inference variables in a
 * bounded fixpoint loop, defaults literal-only variables to `i32`, rejects
 * any remaining unconstrained variables, checks deferred literals, and
 * rewrites all recorded AST sites to their concrete types before Pass 2.
 */
static void fn_infer_solve_obligations(struct checker *c)
{
	struct fn_infer *fi = &c->fn_inf;
	if (fi->nr_obs == 0) {
		return;
	}
	int max_passes = fi->nr_obs * 4 + 16;
	for (int pass = 0; pass < max_passes; pass++) {
		bool progress = false;
		for (int i = 0; i < fi->nr_obs; i++) {
			struct infer_ob *ob = &fi->obs[i];
			if (ob->solved) {
				continue;
			}
			struct type_ref rty = fn_infer_zonk_partial(c, &ob->recv_ty);
			if (infer_var_id(&rty) >= 0) {
				continue;
			}
			ob->solved = true;
			progress = true;
			if (ob->kind == OB_FIELD_ACCESS) {
				struct type_ref fty = free_type();
				bool ok = false;
				if (type_has_infer_var(c, &rty)) {
					ok = lookup_open_struct_field(c, &rty, ob->member, &fty);
				} else {
					struct field_decl *fd = lookup_struct_field(c, &rty, ob->member);
					if (fd) {
						fty = fd->type;
						ok = true;
					}
				}
				if (ok) {
					if (!fn_infer_unify(c, &ob->result_ty, &fty, ob->expr)) {
						struct type_ref zr = fn_infer_zonk_partial(c, &ob->result_ty);
						struct type_ref zf = fn_infer_zonk_partial(c, &fty);
						check_error(c, ob->expr->line, ob->expr->column,
						            "expected a value of type '%s', found '%s'",
						            type_ref_name(&zr), type_ref_name(&zf));
					}
				}
			} else if (ob->kind == OB_METHOD_CALL) {
				struct function_decl sig = {0};
				struct function_decl *fn = NULL;
				if (type_has_infer_var(c, &rty)) {
					if (lookup_open_method(c, &rty, ob->member, &sig, NULL)) {
						fn = &sig;
					}
				} else if (rty.primitive == TYPE_STRUCT) {
					struct type_decl *td = lookup_type(c, rty.struct_name);
					if (td) {
						fn = lookup_method(td, ob->member);
					}
				}
				if (fn) {
					for (int a = 0; a < ob->argc && a < fn->nr_params; a++) {
						if (!fn_infer_unify(c, &fn->params[a].type, &ob->arg_tys[a],
						                    ob->arg_exprs[a])) {
							struct type_ref zp = fn_infer_zonk_partial(c, &fn->params[a].type);
							struct type_ref za = fn_infer_zonk_partial(c, &ob->arg_tys[a]);
							check_error(c, ob->arg_exprs[a]->line, ob->arg_exprs[a]->column,
							            "expected a value of type '%s', found '%s'",
							            type_ref_name(&zp), type_ref_name(&za));
						}
					}
					if (fn->return_type.primitive != TYPE_VOID) {
						if (!fn_infer_unify(c, &ob->result_ty, &fn->return_type, ob->expr)) {
							struct type_ref zr = fn_infer_zonk_partial(c, &ob->result_ty);
							struct type_ref zf = fn_infer_zonk_partial(c, &fn->return_type);
							check_error(c, ob->expr->line, ob->expr->column,
							            "expected a value of type '%s', found '%s'",
							            type_ref_name(&zr), type_ref_name(&zf));
						}
					} else if (infer_var_id(&ob->result_ty) >= 0) {
						int rroot = fn_infer_find(fi, infer_var_id(&ob->result_ty));
						fi->vars[rroot].bound = true;
						fi->vars[rroot].value = primitive_type_ref(TYPE_VOID);
					}
				}
			}
		}
		if (!progress) {
			break;
		}
	}
}

static void fn_infer_finalize(struct checker *c)
{
	struct fn_infer *fi = &c->fn_inf;
	fn_infer_solve_obligations(c);

	/* Default any unbound equivalence class with integer literals to `i32`. */
	bool defaulted = false;
	for (int i = 0; i < fi->nr_vars; i++) {
		int root = fn_infer_find(fi, i);
		if (root == i && !fi->vars[i].bound && fi->vars[i].has_literal) {
			fi->vars[i].bound = true;
			fi->vars[i].value = primitive_type_ref(TYPE_I32);
			defaulted = true;
		}
	}
	if (defaulted) {
		fn_infer_solve_obligations(c);
	}

	/* Every inference variable must now be determined. */
	for (int i = 0; i < fi->nr_vars; i++) {
		int root = fn_infer_find(fi, i);
		if (!fi->vars[root].bound) {
			struct infer_var *v = &fi->vars[i];
			if (v->is_bitcast) {
				check_error(c, v->line, v->column,
				            "cannot infer target type of bitcast(); annotate the binding or return type");
			}
			if (v->is_region) {
				check_error(c, v->line, v->column,
				            "cannot infer region parameter '%s' of '%s'",
				            v->param_name, v->decl_name);
			}
			check_error(c, v->line, v->column,
			            "cannot infer type parameter '%s' of '%s'; add a type annotation to the binding that receives this value",
			            v->param_name, v->decl_name);
		}
	}

	/* Check every integer literal attached to an inference variable. */
	for (int i = 0; i < fi->nr_lits; i++) {
		int root = fn_infer_find(fi, fi->lits[i].var_id);
		struct type_ref resolved = fn_infer_zonk_partial(c, &fi->vars[root].value);
		struct infer_var *v = &fi->vars[fi->lits[i].var_id];
		check_literal_against_type(c, fi->lits[i].expr, &resolved, v->param_name, v->decl_name);
	}

	/* Stamp all concrete zonked types/names onto the AST before Pass 2. */
	for (int i = 0; i < fi->nr_rewrites; i++) {
		struct ast_rewrite *rw = &fi->rewrites[i];
		struct type_ref z = fn_infer_zonk_partial(c, &rw->ty);
		switch (rw->kind) {
		case RW_BINDING: {
			struct statement *stmt = (struct statement *)rw->node;
			if (z.primitive != TYPE_VOID && z.primitive != TYPE_UNKNOWN) {
				stmt->binding_statement.has_type = true;
				stmt->binding_statement.type = z;
			}
			break;
		}
		case RW_STRUCT_LITERAL: {
			struct expression *expr = (struct expression *)rw->node;
			snprintf(expr->struct_literal_expression.type_name,
			         sizeof(expr->struct_literal_expression.type_name),
			         "%s", z.struct_name);
			break;
		}
		case RW_ENUM_CONSTRUCTOR: {
			struct expression *expr = (struct expression *)rw->node;
			snprintf(expr->enum_constructor_expression.enum_name,
			         sizeof(expr->enum_constructor_expression.enum_name),
			         "%s", z.struct_name);
			break;
		}
		case RW_ENUM_UNIT: {
			struct expression *expr = (struct expression *)rw->node;
			struct expression *obj = expr->field_access_expression.object;
			snprintf(obj->ident_expression.name, sizeof(obj->ident_expression.name),
			         "%s", z.struct_name);
			break;
		}
		case RW_TYPE_METHOD: {
			struct expression *expr = (struct expression *)rw->node;
			struct expression *recv = expr->call_expression.callee->field_access_expression.object;
			snprintf(recv->ident_expression.name, sizeof(recv->ident_expression.name),
			         "%s", z.struct_name);
			break;
		}
		case RW_GENERIC_CALL: {
			struct expression *expr = (struct expression *)rw->node;
			struct expression *callee = expr->call_expression.callee;
			snprintf(callee->ident_expression.name, sizeof(callee->ident_expression.name),
			         "%s", z.struct_name);
			break;
		}
		case RW_MATCH_STRUCT: {
			struct match_arm *arm = (struct match_arm *)rw->node;
			snprintf(arm->variant_name, sizeof(arm->variant_name), "%s", z.struct_name);
			break;
		}
		}
	}
}

static struct type_ref check_expr_expecting(struct checker *c, struct expression *expr,
                                            const struct type_ref *expected)
{
	c->expected = expected;
	return check_expr(c, expr);
}

/*
 * Whether an expression names a generic declaration, so that its type may
 * depend on the type expected of it. Such operands are checked after the
 * others, which may determine the type parameters they need.
 */
static bool expr_wants_expected(struct checker *c, struct expression *e)
{
	struct type_decl *t = NULL;
	switch (e->type) {
	case EXPR_BORROW:
		return expr_wants_expected(c, e->borrow_expression.operand);
	case EXPR_STRUCT_LITERAL:
		t = lookup_type(c, e->struct_literal_expression.type_name);
		break;
	case EXPR_ENUM_CONSTRUCTOR:
		t = lookup_type(c, e->enum_constructor_expression.enum_name);
		break;
	case EXPR_FIELD_ACCESS: {
		struct expression *obj = e->field_access_expression.object;
		if (obj->type == EXPR_IDENT && !lookup_binding(c, obj->ident_expression.name)) {
			t = lookup_type(c, obj->ident_expression.name);
		}
		break;
	}
	case EXPR_CALL: {
		struct expression *callee = e->call_expression.callee;
		if (callee->type == EXPR_IDENT) {
			struct function_decl *f = lookup_function(c, callee->ident_expression.name);
			return f && f->nr_type_params > 0;
		}
		if (callee->type == EXPR_FIELD_ACCESS) {
			struct expression *recv = callee->field_access_expression.object;
			if (recv->type == EXPR_IDENT && !lookup_binding(c, recv->ident_expression.name)) {
				t = lookup_type(c, recv->ident_expression.name);
			}
		}
		break;
	}
	default:
		break;
	}
	return t && t->nr_type_params > 0;
}

/*
 * Inside a generic declaration, a slot whose type is a type parameter
 * takes only a value of that type. No literal has it, and no other type
 * converts to it. Nor does a value of parameter type convert to any other
 * type. A generic body that is never instantiated never reaches the C
 * compiler, so this is checked here.
 */
static void check_param_slot(struct checker *c, const struct type_ref *slot,
                             const struct type_ref *actual, struct expression *at)
{
	if (slot->primitive == TYPE_UNKNOWN || slot->primitive == TYPE_VOID ||
	    actual->primitive == TYPE_UNKNOWN || actual->primitive == TYPE_VOID ||
	    type_ref__equal(slot, actual)) {
		return;
	}
	if (c->fn_inf.active && (type_has_infer_var(c, slot) || type_has_infer_var(c, actual))) {
		if (!fn_infer_unify(c, slot, actual, at)) {
			char sbuf[MAX_TYPE_NAME];
			char abuf[MAX_TYPE_NAME];
			struct type_ref zs = fn_infer_zonk_partial(c, slot);
			struct type_ref za = fn_infer_zonk_partial(c, actual);
			check_error(c, at->line, at->column,
			            "expected a value of type '%s', found '%s'",
			            display_type_name(sbuf, sizeof(sbuf), type_ref_name(&zs)),
			            display_type_name(abuf, sizeof(abuf), type_ref_name(&za)));
		}
		return;
	}
	if (type_is_param(c, slot)) {
		check_error(c, at->line, at->column,
		            "expected a value of type parameter '%s', found %s%s%s", slot->struct_name,
		            actual->primitive == TYPE_INT_LITERAL ? "an integer" : "'",
		            actual->primitive == TYPE_INT_LITERAL ? "" : type_ref_name(actual),
		            actual->primitive == TYPE_INT_LITERAL ? "" : "'");
	}
	if (type_is_param(c, actual)) {
		check_error(c, at->line, at->column,
		            "expected a value of type '%s', found a value of type parameter '%s'",
		            type_ref_name(slot), actual->struct_name);
	}
	if ((slot->primitive == TYPE_BOOL && actual->primitive != TYPE_C_BOOL &&
	     actual->primitive != TYPE_INT_LITERAL) ||
	    (actual->primitive == TYPE_BOOL && slot->primitive != TYPE_C_BOOL &&
	     slot->primitive != TYPE_INT_LITERAL)) {
		check_error(c, at->line, at->column,
		            "expected a value of type '%s', found '%s'",
		            type_ref_name(slot), type_ref_name(actual));
	}
	if (type_has_region(c, slot) || type_has_region(c, actual)) {
		char sbuf[MAX_TYPE_NAME];
		char abuf[MAX_TYPE_NAME];
		check_error(c, at->line, at->column,
		            "expected a value of type '%s', found '%s'",
		            display_type_name(sbuf, sizeof(sbuf), type_ref_name(slot)),
		            display_type_name(abuf, sizeof(abuf), type_ref_name(actual)));
	}
}

/*
 * The operands of one expression: field initializers or arguments. They
 * are evaluated in source order, but checked in another: an operand that
 * names a generic declaration waits for the others, which may determine
 * its type parameters. Moves follow the source order all the same. Each
 * operand is checked with the bindings as the operands before it in the
 * source leave them, as far as those have been checked, and operands_end
 * accounts for the ones that had not.
 */
struct operands {
	/* The bindings before the first operand is evaluated. */
	struct snap before;
	int n;
	/* The events of each operand: [first, end) in the checker's log. */
	int first[MAX_OPERANDS];
	int end[MAX_OPERANDS];
	/* The position of each operand in the order of checking, from 1. */
	int order[MAX_OPERANDS];
	int nr_checked;
};

static void operands_begin(struct checker *c, struct operands *ops, int n)
{
	if (n > MAX_OPERANDS) {
		error("too many operands in one expression");
	}
	snap_take(c, &ops->before);
	ops->n = n;
	ops->nr_checked = 0;
	memset(ops->order, 0, sizeof(ops->order));
}

static void operand_apply_moves(struct checker *c, const struct operands *ops, int i)
{
	for (int e = ops->first[i]; e < ops->end[i]; e++) {
		if (c->events[e].is_move) {
			c->events[e].b->is_consumed = true;
		}
	}
}

/* Before operand `i` is checked. */
static void operand_begin(struct checker *c, struct operands *ops, int i)
{
	snap_restore(&ops->before);
	for (int j = 0; j < i; j++) {
		if (ops->order[j]) {
			operand_apply_moves(c, ops, j);
		}
	}
	ops->first[i] = c->nr_events;
}

/* After operand `i` is checked. */
static void operand_end(struct checker *c, struct operands *ops, int i)
{
	ops->end[i] = c->nr_events;
	ops->order[i] = ++ops->nr_checked;
}

/*
 * After every operand is checked. An operand checked before one that
 * precedes it in the source did not see what that one moved, so its reads
 * are checked against those moves here.
 */
static void operands_end(struct checker *c, struct operands *ops)
{
	for (int i = 0; i < ops->n; i++) {
		for (int j = 0; j < i; j++) {
			if (ops->order[j] < ops->order[i]) {
				continue;
			}
			for (int r = ops->first[i]; r < ops->end[i]; r++) {
				for (int m = ops->first[j]; m < ops->end[j]; m++) {
					if (c->events[m].is_move && c->events[m].b == c->events[r].b) {
						check_error(c, c->events[r].line, c->events[r].column,
						            "use of moved value '%s'", c->events[r].b->name);
					}
				}
			}
		}
	}
	snap_restore(&ops->before);
	for (int i = 0; i < ops->n; i++) {
		operand_apply_moves(c, ops, i);
	}
}

static struct field_decl *find_field(struct variant_decl *shape, const char *name)
{
	for (int i = 0; shape && i < shape->nr_fields; i++) {
		if (strcmp(shape->fields[i].name, name) == 0) {
			return &shape->fields[i];
		}
	}
	return NULL;
}

/*
 * Checks the field initializers of a struct literal or an enum constructor.
 * Each field's declared type is the type expected of its initializer. With
 * `inf`, the declaration is generic and the initializers determine its type
 * parameters.
 */
static void check_field_inits(struct checker *c, struct inference *inf, struct variant_decl *shape,
                              struct field_init *inits, int nr_inits, const char *owner)
{
	/* Every field is initialized: C would zero a field the literal leaves
	 * out, which makes a value of the field's type from nothing. */
	for (int k = 0; shape && k < shape->nr_fields; k++) {
		bool found = false;
		for (int i = 0; i < nr_inits; i++) {
			found = found || strcmp(inits[i].name, shape->fields[k].name) == 0;
		}
		if (!found) {
			check_error(c, c->line, c->column,
			            "missing field '%s' in '%s'",
			            shape->fields[k].name, owner);
		}
	}
	struct operands ops;
	operands_begin(c, &ops, nr_inits);
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < nr_inits; i++) {
			struct expression *v = inits[i].value;
			if (expr_wants_expected(c, v) != (pass == 1)) {
				continue;
			}
			struct field_decl *fd = find_field(shape, inits[i].name);
			if (!fd) {
				check_error(c, v->line, v->column, "'%s' has no field '%s'", owner, inits[i].name);
			}
			struct type_ref expected;
			bool has_expected = false;
			if (fd && inf) {
				has_expected = infer_expected(c, inf, &fd->type, pass == 1, &expected);
			} else if (fd) {
				expected = fd->type;
				has_expected = true;
			}
			operand_begin(c, &ops, i);
			struct type_ref vt = check_expr_expecting(c, v, has_expected ? &expected : NULL);
			if (type_is_linear(c, &vt)) {
				consume_if_ident(c, v);
			}
			operand_end(c, &ops, i);
			if (inf) {
				infer_operand(c, inf, &fd->type, &vt, v);
			} else if (fd) {
				check_param_slot(c, &fd->type, &vt, v);
			}
		}
	}
	operands_end(c, &ops);
}

/* Checks that an argument to an interface method matches its parameter type. */
static void check_interface_arg(struct checker *c, const struct type_ref *slot,
                                const struct type_ref *actual, struct expression *arg)
{
	if (actual->primitive == TYPE_UNKNOWN || actual->primitive == TYPE_VOID) {
		return;
	}
	if (actual->primitive == TYPE_INT_LITERAL) {
		if (slot->primitive == TYPE_BOOL || slot->primitive == TYPE_C_BOOL ||
		    slot->primitive == TYPE_C_STR || slot->primitive == TYPE_STRUCT) {
			check_error(c, arg->line, arg->column,
			            "expected a value of type '%s', found an integer",
			            type_ref_name(slot));
		}
		unsigned long long max;
		bool is_unsigned;
		if (!integer_type_range(slot->primitive, &max, &is_unsigned)) {
			return;
		}
		bool negated = arg->type == EXPR_UNARY &&
		               strcmp(arg->unary_expression.op, "-") == 0 &&
		               arg->unary_expression.operand->type == EXPR_INTEGER;
		if (negated && is_unsigned) {
			check_error(c, arg->line, arg->column,
			            "expected a value of unsigned type '%s', found a negative integer",
			            type_ref_name(slot));
		}
		if (negated && arg->unary_expression.operand->integer_expression.value > max + 1) {
			check_error(c, arg->line, arg->column,
			            "integer literal -%llu does not fit '%s'",
			            arg->unary_expression.operand->integer_expression.value,
			            type_ref_name(slot));
		}
		if (arg->type == EXPR_INTEGER && arg->integer_expression.value > max) {
			check_error(c, arg->line, arg->column,
			            "integer literal %llu does not fit '%s'",
			            arg->integer_expression.value, type_ref_name(slot));
		}
		return;
	}
	if (actual->primitive == TYPE_STRING_LITERAL) {
		if (slot->primitive == TYPE_C_STR) {
			return;
		}
		check_error(c, arg->line, arg->column,
		            "expected a value of type '%s', found a string literal",
		            type_ref_name(slot));
	}
	if (!type_ref__equal(slot, actual)) {
		check_error(c, arg->line, arg->column,
		            "expected a value of type '%s', found '%s'",
		            type_ref_name(slot), type_ref_name(actual));
	}
}

static struct type_ref check_borrow_expr_expecting(struct checker *c, struct expression *recv,
                                                   const struct type_ref *expected);
static void check_mut_borrow_arg(struct checker *c, struct expression *arg,
                                 const char *callee_name, const char *param_name,
                                 int line, int column);

/* The same for the arguments of a call to `fn`, which may be unknown. */
static void check_args(struct checker *c, struct inference *inf, struct function_decl *fn,
                       struct expression *call, bool strict_types)
{
	struct operands ops;
	operands_begin(c, &ops, call->call_expression.argc);
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < call->call_expression.argc; i++) {
			struct expression *arg = call->call_expression.args[i];
			if (expr_wants_expected(c, arg) != (pass == 1)) {
				continue;
			}
			const struct function_param *param =
				fn && i < fn->nr_params ? &fn->params[i] : NULL;
			const struct type_ref *pattern = param ? &param->type : NULL;
			bool param_is_borrow = param && param->is_borrow;
			struct type_ref expected;
			bool has_expected = false;
			if (pattern && inf) {
				has_expected = infer_expected(c, inf, pattern, pass == 1, &expected);
			} else if (pattern) {
				expected = *pattern;
				has_expected = true;
			}
			operand_begin(c, &ops, i);
			struct type_ref arg_type;
			struct expression *check_arg = arg;
			if (param_is_borrow) {
				if (arg->type == EXPR_BORROW) {
					if (param->is_mut && !arg->borrow_expression.is_mut) {
						check_error(c, arg->line, arg->column,
						            "expected mutable borrow '&!...' for parameter '%s' of '%s', got immutable borrow '&...'",
						            param->name, fn->name);
					}
					if (!param->is_mut && arg->borrow_expression.is_mut && !c->in_instance) {
						check_error(c, arg->line, arg->column,
						            "expected immutable borrow '&...' for parameter '%s' of '%s', got mutable borrow '&!...'",
						            param->name, fn->name);
					}
					check_arg = arg->borrow_expression.operand;
				} else {
					struct binding *existing = arg->type == EXPR_IDENT
						? lookup_binding(c, arg->ident_expression.name) : NULL;
					bool matches_existing = existing && existing->is_borrow &&
						(existing->is_var == param->is_mut ||
						 (c->in_instance && existing->is_var && !param->is_mut));
					if (!matches_existing) {
						if (param->is_mut) {
							check_error(c, arg->line, arg->column,
							            "expected 'Mut' borrow argument for parameter '%s' of '%s' (write '&!...' to mutably borrow)",
							            param->name, fn->name);
						} else {
							check_error(c, arg->line, arg->column,
							            "expected 'Ref' borrow argument for parameter '%s' of '%s' (write '&...' to borrow)",
							            param->name, fn->name);
						}
					}
				}
				arg_type = check_borrow_expr_expecting(
					c, check_arg, has_expected ? &expected : NULL);
				if (param->is_mut) {
					check_mut_borrow_arg(c, check_arg, fn->name, param->name,
					                     arg->line, arg->column);
				}
				if (param->region[0]) {
					const char *arg_reg = extract_expr_region(c, check_arg);
					if (!arg_reg) {
						check_error(c, arg->line, arg->column,
						            "argument for regional borrow parameter '%s' of '%s' must be borrowed in a 'with' block",
						            param->name, fn->name);
					}
					if (inf) {
						struct type_ref p_reg = struct_type_ref(param->region);
						struct type_ref a_reg = struct_type_ref(arg_reg);
						if (!infer_unify(c, inf, &p_reg, &a_reg, check_arg)) {
							char pbuf[MAX_TYPE_NAME];
							char abuf[MAX_TYPE_NAME];
							check_error(c, arg->line, arg->column,
							            "expected regional borrow in region '%s', found region '%s'",
							            display_type_name(pbuf, sizeof(pbuf), param->region),
							            display_type_name(abuf, sizeof(abuf), arg_reg));
						}
					} else {
						char expected_reg[MAX_IDENT_LEN];
						if (!lookup_region(c, param->region, expected_reg,
						                   sizeof(expected_reg), NULL)) {
							snprintf(expected_reg, sizeof(expected_reg), "%s", param->region);
						}
						if (strcmp(arg_reg, expected_reg) != 0) {
							char pbuf[MAX_TYPE_NAME];
							char abuf[MAX_TYPE_NAME];
							check_error(c, arg->line, arg->column,
							            "expected regional borrow in region '%s', found region '%s'",
							            display_type_name(pbuf, sizeof(pbuf), expected_reg),
							            display_type_name(abuf, sizeof(abuf), arg_reg));
						}
					}
					consume_mut_regional_borrow(c, check_arg);
				}
			} else {
				arg_type = check_expr_expecting(
					c, arg, has_expected ? &expected : NULL);
				if (type_is_linear(c, &arg_type)) {
					consume_if_ident(c, arg);
				}
			}
			operand_end(c, &ops, i);
			if (inf) {
				infer_operand(c, inf, pattern, &arg_type, check_arg);
			} else if (pattern) {
				check_param_slot(c, pattern, &arg_type, check_arg);
				if (strict_types) {
					check_interface_arg(c, pattern, &arg_type, check_arg);
				}
			}
		}
	}
	operands_end(c, &ops);
}

/*
 * A call to a generic function, or to a type method of a generic type:
 * infers the type parameters `params` from the expected type and the
 * arguments, and writes the name of the instantiation of `base` to `name`.
 */
static void check_generic_call(struct checker *c, struct expression *call, const char *base,
                               const struct type_param *params, int nr_params,
                               struct function_decl *fn, const struct type_ref *expected,
                               char *name, struct type_ref *out_ret)
{
	struct inference inf;
	infer_init(&inf, base, params, nr_params);
	if (call->call_expression.argc != fn->nr_params) {
		check_error(c, call->line, call->column, "'%s' takes %d argument(s), but %d given",
		            fn->name, fn->nr_params, call->call_expression.argc);
	}
	if (expected && fn->return_type.primitive != TYPE_VOID) {
		infer_unify(c, &inf, &fn->return_type, expected, NULL);
	}
	check_args(c, &inf, fn, call, false);
	infer_finish(c, &inf, base, call, name);
	if (out_ret) {
		*out_ret = type_ref__subst(&fn->return_type, inf.params, inf.args, inf.n);
		if (c->fn_inf.nr_vars > 0) {
			*out_ret = fn_infer_zonk_partial(c, out_ret);
		}
	}
}

static struct type_ref check_builtin_call(struct checker *c, struct expression *call,
                                          const char *name, const struct type_ref *params,
                                          int nr_params, struct type_ref ret)
{
	if (call->call_expression.argc != nr_params) {
		check_error(c, call->line, call->column,
		            "'%s' takes %d argument(s), but %d given",
		            name, nr_params, call->call_expression.argc);
	}
	struct function_decl sig = {0};
	snprintf(sig.name, sizeof(sig.name), "%s", name);
	sig.nr_params = nr_params;
	for (int i = 0; i < nr_params; i++) {
		sig.params[i].type = params[i];
	}
	sig.return_type = ret;
	check_args(c, NULL, &sig, call, false);
	return sig.return_type;
}

static void check_type_ref(struct checker *c, const struct type_ref *ty, int line, int column);

static struct type_ref check_c_str_type_call(struct checker *c, struct expression *expr,
                                             const char *member)
{
	if (!c->func || !c->func->import_c) {
		check_error(c, expr->line, expr->column, "C ABI types require 'import C'");
	}
	if (strcmp(member, "null") == 0) {
		check_unsafe_call(c, expr, false, "call to", "C.Str.null");
		return check_builtin_call(c, expr, "C.Str.null", NULL, 0,
		                          primitive_type_ref(TYPE_C_STR));
	}
	if (strcmp(member, "from_ptr") == 0) {
		check_unsafe_call(c, expr, false, "call to", "C.Str.from_ptr");
		struct type_ref pty = struct_type_ref("ConstPtr<C.Char>");
		check_type_ref(c, &pty, expr->line, expr->column);
		const struct type_ref p[] = { pty };
		return check_builtin_call(c, expr, "C.Str.from_ptr", p, 1,
		                          primitive_type_ref(TYPE_C_STR));
	}
	check_error(c, expr->line, expr->column, "type 'C.Str' has no type method '%s'", member);
}

static struct type_ref check_c_record_zeroed_call(struct checker *c, struct expression *expr,
                                                  const char *cname)
{
	if (!c->func || !c->func->import_c) {
		check_error(c, expr->line, expr->column, "C ABI types require 'import C'");
	}
	if (!c->c_env) {
		check_error(c, expr->line, expr->column,
		            "C type 'C.%s' requires importing a C header with 'import C \"<header>\"'",
		            cname);
	}
	struct type_ref ty = struct_type_ref("C.");
	snprintf(ty.struct_name, sizeof(ty.struct_name), "C.%s", cname);
	resolve_c_type_ref(c, &ty, expr->line, expr->column);
	if (ty.primitive != TYPE_STRUCT) {
		check_error(c, expr->line, expr->column,
		            "C.%s is not a C struct or union and has no 'zeroed' method", cname);
	}
	struct type_decl *td = lookup_type(c, ty.struct_name);
	if (!td || !td->is_c_type) {
		check_error(c, expr->line, expr->column, "unknown C type 'C.%s'", cname);
	}
	if (td->is_c_opaque) {
		check_error(c, expr->line, expr->column,
		            "cannot call 'zeroed' on opaque C type '%s'", td->name);
	}
	char call_name[MAX_TYPE_NAME + 16];
	snprintf(call_name, sizeof(call_name), "%s.zeroed", td->name);
	check_unsafe_call(c, expr, false, "call to", call_name);
	check_builtin_call(c, expr, call_name, NULL, 0, ty);
	expr->call_expression.is_c_zeroed = true;
	expr->call_expression.c_ret_type = ty;
	return ty;
}

static struct type_ref check_c_call(struct checker *c, struct expression *expr, const char *member)
{
	if (!c->func || !c->func->import_c) {
		check_error(c, expr->line, expr->column, "C operations require 'import C'");
	}
	if (c->c_env) {
		const struct c_func_decl *cf = c_env__lookup_func(c->c_env, member);
		if (cf) {
			char call_name[MAX_IDENT_LEN + 8];
			snprintf(call_name, sizeof(call_name), "C.%s", member);
			if (cf->is_variadic) {
				check_error(c, expr->line, expr->column,
				            "variadic C function '%s' is not supported", call_name);
			}
			if (cf->unsupported) {
				check_error(c, expr->line, expr->column,
				            "C function '%s' has an unsupported C signature", call_name);
			}
			check_unsafe_call(c, expr, true, "call to", call_name);
			struct type_ref params[MAX_ARGS];
			for (int i = 0; i < cf->nr_params; i++) {
				params[i] = cf->params[i];
				resolve_c_type_ref(c, &params[i], expr->line, expr->column);
				check_type_ref(c, &params[i], expr->line, expr->column);
			}
			struct type_ref ret = cf->return_type;
			if (ret.primitive != TYPE_VOID) {
				resolve_c_type_ref(c, &ret, expr->line, expr->column);
				check_type_ref(c, &ret, expr->line, expr->column);
			}
			if (expr->call_expression.argc != cf->nr_params) {
				check_error(c, expr->line, expr->column,
				            "'%s' takes %d argument(s), but %d given",
				            call_name, cf->nr_params, expr->call_expression.argc);
			}
			struct function_decl sig = {0};
			snprintf(sig.name, sizeof(sig.name), "%s", call_name);
			sig.nr_params = cf->nr_params;
			for (int i = 0; i < cf->nr_params; i++) {
				sig.params[i].type = params[i];
			}
			sig.return_type = ret;
			check_args(c, NULL, &sig, expr, true);
			expr->call_expression.is_c_call = true;
			expr->call_expression.c_ret_type = ret;
			return ret;
		}
	}
	check_error(c, expr->line, expr->column, "unknown C operation '%s'", member);
}

/*
 * Checks a borrowed expression (the receiver of an instance method call, or an
 * argument passed to a `Ref<T>`/`Mut<T>` parameter). A field access chain rooted at a
 * live binding (such as `self.alloc` in `self.alloc.alloc(...)`) is borrowed in
 * place without moving or copying any field along the chain, so intermediate
 * and target fields of moving type are permitted here.
 */
static struct type_ref check_borrow_expr_expecting(struct checker *c, struct expression *recv,
                                                   const struct type_ref *expected)
{
	if (recv->type == EXPR_FIELD_ACCESS) {
		struct expression *root = recv;
		while (root->type == EXPR_FIELD_ACCESS) {
			root = root->field_access_expression.object;
		}
		if (root->type == EXPR_IDENT && lookup_binding(c, root->ident_expression.name)) {
			struct type_ref obj_type = check_borrow_expr_expecting(
				c, recv->field_access_expression.object, NULL);
			if (c->fn_inf.active && type_has_infer_var(c, &obj_type)) {
				obj_type = fn_infer_zonk_partial(c, &obj_type);
				if (infer_var_id(&obj_type) >= 0) {
					int rvid = fn_infer_fresh(c, recv->field_access_expression.field_name,
					                          "field", false, false, recv->line, recv->column);
					struct type_ref res = infer_var_type_ref(rvid);
					struct infer_ob *ob = fn_infer_add_ob(c, OB_FIELD_ACCESS);
					ob->expr = recv;
					ob->recv_ty = obj_type;
					copy_str(ob->member, sizeof(ob->member),
					         recv->field_access_expression.field_name);
					ob->result_ty = res;
					return res;
				}
				struct type_ref fty;
				if (lookup_open_struct_field(c, &obj_type,
				                             recv->field_access_expression.field_name, &fty)) {
					return fty;
				}
				return free_type();
			}
			if (type_is_param(c, &obj_type)) {
				check_error(c, recv->line, recv->column,
				            "a value of type parameter '%s' has no fields",
				            obj_type.struct_name);
			}
			if (obj_type.primitive == TYPE_STRUCT) {
				struct type_decl *ot = lookup_type(c, obj_type.struct_name);
				if (ot && ot->is_c_union && !c->import_unsafe) {
					check_error(c, recv->line, recv->column,
					            "accessing field '%s' of C union '%s' requires 'import unsafe'",
					            recv->field_access_expression.field_name, ot->name);
				}
				check_field_visible(c, ot, recv->field_access_expression.field_name,
				                    recv->line, recv->column);
			}
			struct field_decl *fd = lookup_struct_field(
				c, &obj_type, recv->field_access_expression.field_name);
			if (fd && obj_type.primitive == TYPE_STRUCT) {
				struct type_decl *ot = lookup_type(c, obj_type.struct_name);
				if (ot && ot->is_c_type) {
					recv->field_access_expression.is_c_field = true;
					resolve_c_type_ref(c, &fd->type, recv->line, recv->column);
					check_type_ref(c, &fd->type, recv->line, recv->column);
				}
			}
			return fd ? fd->type : free_type();
		}
	}
	struct type_ref rt = check_expr_expecting(c, recv, expected);
	check_linear_temporary(c, recv, &rt);
	return rt;
}

static struct type_ref check_method_receiver(struct checker *c, struct expression *recv)
{
	return check_borrow_expr_expecting(c, recv, NULL);
}

static void check_mut_receiver(struct checker *c, struct expression *recv,
                               const char *type_name, const char *method_name,
                               int line, int column)
{
	if (c->in_contract) {
		check_error(c, line, column,
		            "cannot call mutating method '%s.%s' inside a contract; contracts must be read-only",
		            type_name, method_name);
	}
	struct expression *root_expr = recv;
	while (root_expr->type == EXPR_FIELD_ACCESS) {
		root_expr = root_expr->field_access_expression.object;
	}
	struct binding *root = root_expr->type == EXPR_IDENT
		? lookup_binding(c, root_expr->ident_expression.name) : NULL;
	if (!root) {
		struct const_decl *cd = root_expr->type == EXPR_IDENT
			? module__lookup_const(c->mod, root_expr->ident_expression.name) : NULL;
		if (cd) {
			check_error(c, line, column,
			            "cannot call mutating method '%s.%s' on const '%s'",
			            type_name, method_name, cd->name);
		}
		check_error(c, line, column,
		            "cannot call mutating method '%s.%s' on a non-lvalue receiver",
		            type_name, method_name);
	}
	if (root->borrow_mut > 0) {
		check_error(c, line, column,
		            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
		            root->name);
	}
	if (root->borrow_shared > 0) {
		check_error(c, line, column,
		            "cannot mutate '%s' while it is borrowed by 'with'",
		            root->name);
	}
	if (!root->is_var) {
		if (root->is_borrow) {
			if (strcmp(root->name, "self") == 0) {
				check_error(c, line, column,
				            "cannot call mutating method '%s.%s' through immutable 'Ref<Self>' receiver",
				            type_name, method_name);
			}
			check_error(c, line, column,
			            "cannot call mutating method '%s.%s' through immutable borrow '%s'",
			            type_name, method_name, root->name);
		}
		if (root->is_param) {
			check_error(c, line, column,
			            "cannot call mutating method '%s.%s' on value parameter '%s'",
			            type_name, method_name, root->name);
		}
		check_error(c, line, column,
		            "cannot call mutating method '%s.%s' on let binding '%s'",
		            type_name, method_name, root->name);
	}
}

static void check_mut_borrow_arg(struct checker *c, struct expression *arg,
                                 const char *callee_name, const char *param_name,
                                 int line, int column)
{
	if (c->in_contract) {
		check_error(c, line, column,
		            "cannot pass mutable borrow to parameter '%s' of '%s' inside a contract; contracts must be read-only",
		            param_name, callee_name);
	}
	struct expression *root_expr = arg;
	while (root_expr->type == EXPR_FIELD_ACCESS) {
		root_expr = root_expr->field_access_expression.object;
	}
	struct binding *root = root_expr->type == EXPR_IDENT
		? lookup_binding(c, root_expr->ident_expression.name) : NULL;
	if (!root) {
		struct const_decl *cd = root_expr->type == EXPR_IDENT
			? module__lookup_const(c->mod, root_expr->ident_expression.name) : NULL;
		if (cd) {
			check_error(c, line, column,
			            "cannot pass const '%s' as mutable borrow parameter '%s' of '%s'",
			            cd->name, param_name, callee_name);
		}
		check_error(c, line, column,
		            "cannot pass non-lvalue as mutable borrow parameter '%s' of '%s'",
		            param_name, callee_name);
	}
	if (root->borrow_mut > 0) {
		check_error(c, line, column,
		            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
		            root->name);
	}
	if (root->borrow_shared > 0) {
		check_error(c, line, column,
		            "cannot mutate '%s' while it is borrowed by 'with'",
		            root->name);
	}
	if (!root->is_var) {
		if (root->is_borrow) {
			if (strcmp(root->name, "self") == 0) {
				check_error(c, line, column,
				            "cannot pass immutable 'Ref<Self>' as mutable borrow parameter '%s' of '%s'",
				            param_name, callee_name);
			}
			check_error(c, line, column,
			            "cannot pass immutable borrow '%s' as mutable borrow parameter '%s' of '%s'",
			            root->name, param_name, callee_name);
		}
		if (root->is_param) {
			check_error(c, line, column,
			            "cannot pass value parameter '%s' as mutable borrow parameter '%s' of '%s'",
			            root->name, param_name, callee_name);
		}
		check_error(c, line, column,
		            "cannot pass let binding '%s' as mutable borrow parameter '%s' of '%s'",
		            root->name, param_name, callee_name);
	}
}

struct borrow_place {
	struct binding *root;
	const char *fields[MAX_FIELDS];
	int nr_fields;
	bool is_mut;
	int line;
	int column;
};

static bool extract_borrow_place(struct checker *c, struct expression *expr,
                                 struct borrow_place *out)
{
	const char *rev[MAX_FIELDS];
	int n = 0;
	struct expression *cur = expr;
	if (cur->type == EXPR_BORROW) {
		cur = cur->borrow_expression.operand;
	}
	while (cur->type == EXPR_FIELD_ACCESS) {
		if (n >= MAX_FIELDS) {
			return false;
		}
		rev[n++] = cur->field_access_expression.field_name;
		cur = cur->field_access_expression.object;
	}
	if (cur->type != EXPR_IDENT) {
		return false;
	}
	struct binding *root = lookup_binding(c, cur->ident_expression.name);
	if (!root) {
		return false;
	}
	out->root = root;
	out->nr_fields = n;
	for (int i = 0; i < n; i++) {
		out->fields[i] = rev[n - 1 - i];
	}
	out->line = expr->line;
	out->column = expr->column;
	return true;
}

static bool borrow_places_overlap(const struct borrow_place *a, const struct borrow_place *b)
{
	if (!a->root || a->root != b->root) {
		return false;
	}
	int min = a->nr_fields < b->nr_fields ? a->nr_fields : b->nr_fields;
	for (int i = 0; i < min; i++) {
		if (strcmp(a->fields[i], b->fields[i]) != 0) {
			return false;
		}
	}
	return true;
}

/*
 * Rejects aliasing mutable borrows in a single call (such as `swap(x, x)` or
 * `v.append(v)`). Multiple immutable borrows of the same place are allowed, as
 * are mutable borrows of disjoint struct fields (`swap(p.x, p.y)`).
 */
static void check_call_borrow_aliasing(struct checker *c, struct expression *recv,
                                       bool recv_is_borrow, bool recv_is_mut,
                                       struct function_decl *fn, struct expression *call)
{
	struct borrow_place places[MAX_ARGS + 1];
	int nr_places = 0;

	if (recv && recv_is_borrow) {
		struct borrow_place p = {0};
		if (extract_borrow_place(c, recv, &p)) {
			p.is_mut = recv_is_mut;
			places[nr_places++] = p;
		}
	}
	if (fn) {
		for (int i = 0; i < call->call_expression.argc && i < fn->nr_params; i++) {
			if (!fn->params[i].is_borrow) {
				continue;
			}
			struct borrow_place p = {0};
			if (extract_borrow_place(c, call->call_expression.args[i], &p)) {
				p.is_mut = fn->params[i].is_mut;
				places[nr_places++] = p;
			}
		}
	}
	for (int i = 0; i < nr_places; i++) {
		for (int j = i + 1; j < nr_places; j++) {
			if ((places[i].is_mut || places[j].is_mut) &&
			    borrow_places_overlap(&places[i], &places[j])) {
				check_error(c, places[j].line, places[j].column,
				            "cannot borrow '%s' mutably while it is also borrowed in the same call",
				            places[j].root->name);
			}
		}
	}
}

static void check_type_ref(struct checker *c, const struct type_ref *ty, int line, int column);

/*
 * Looks up a method on a type parameter `param` across all of its interface
 * bounds. Multiple bounds declaring the same method name must agree on
 * parameter types, return type, and effects; if one bound guarantees `Ref<Self>`,
 * that signature is selected so immutable callers are accepted. Any `Self`
 * occurrences in the matched signature are substituted with `param->name` and
 * written into `out`.
 */
static struct function_decl *lookup_param_method(struct checker *c, struct type_decl *param,
                                                 const char *method_name, bool want_self,
                                                 int line, int column,
                                                 struct function_decl *out)
{
	struct function_decl *found = NULL;
	const char *found_iface = NULL;
	bool saw_wrong_kind = false;

	for (int i = 0; i < param->nr_interfaces; i++) {
		struct interface_decl *iface = module__lookup_interface(c->mod, param->interfaces[i]);
		if (!iface) {
			continue;
		}
		struct function_decl *m = interface_decl__lookup_method(iface, method_name);
		if (!m) {
			continue;
		}
		if (m->has_self != want_self) {
			saw_wrong_kind = true;
			continue;
		}
		if (!found) {
			found = m;
			found_iface = iface->name;
			continue;
		}
		bool same = m->nr_params == found->nr_params &&
		            type_ref__equal(&m->return_type, &found->return_type) &&
		            m->nr_effects == found->nr_effects;
		for (int j = 0; same && j < m->nr_params; j++) {
			same = m->params[j].is_borrow == found->params[j].is_borrow &&
			       m->params[j].is_mut == found->params[j].is_mut &&
			       type_ref__equal(&m->params[j].type, &found->params[j].type);
		}
		for (int j = 0; same && j < m->nr_effects; j++) {
			same = function_decl__has_effect(found, m->effects[j].name);
		}
		if (!same) {
			check_error(c, line, column,
			            "method '%s' on type parameter '%s' has conflicting signatures in interfaces '%s' and '%s'",
			            method_name, param->name, found_iface, iface->name);
		}
		if (want_self && found->self_mut && !m->self_mut) {
			found = m;
			found_iface = iface->name;
		}
		if (found->is_unsafe && !m->is_unsafe) {
			found = m;
			found_iface = iface->name;
		}
	}

	if (!found) {
		if (param->nr_interfaces == 0) {
			if (want_self) {
				check_error(c, line, column,
				            "a value of type parameter '%s' has no methods", param->name);
			}
			check_error(c, line, column,
			            "type parameter '%s' has no methods", param->name);
		}
		if (saw_wrong_kind) {
			if (want_self) {
				check_error(c, line, column,
				            "'%s.%s' is a type method, not an instance method; call it as '%s.%s(...)'",
				            param->name, method_name, param->name, method_name);
			}
			check_error(c, line, column,
			            "'%s.%s' is an instance method and requires a receiver value",
			            param->name, method_name);
		}
		check_error(c, line, column,
		            "type parameter '%s' has no %s method '%s' in its interface bounds",
		            param->name, want_self ? "instance" : "type", method_name);
	}
	*out = *found;
	struct type_param self_param = {0};
	snprintf(self_param.name, sizeof(self_param.name), "Self");
	struct type_ref self_arg = struct_type_ref(param->name);
	for (int j = 0; j < out->nr_params; j++) {
		out->params[j].type = type_ref__subst(&out->params[j].type, &self_param, &self_arg, 1);
		check_type_ref(c, &out->params[j].type, line, column);
	}
	out->return_type = type_ref__subst(&out->return_type, &self_param, &self_arg, 1);
	check_type_ref(c, &out->return_type, line, column);
	return out;
}

static struct type_ref check_call(struct checker *c, struct expression *expr,
                                  const struct type_ref *expected)
{
	struct expression *callee = expr->call_expression.callee;
	struct expression *method_recv = NULL;
	struct function_decl *fn = NULL;
	struct function_decl param_method_sig = {0};
	struct function_decl open_method_sig = {0};
	/* Set once the arguments of a generic call have been checked. */
	bool args_done = false;
	bool strict_args = false;
	bool is_print = callee->type == EXPR_IDENT &&
	                strcmp(callee->ident_expression.name, "print") == 0 &&
	                !lookup_binding(c, "print") && !lookup_function(c, "print");
	char call_name[2 * MAX_TYPE_NAME + 2] = "";

	if (callee->type == EXPR_FIELD_ACCESS) {
		/*
		 * Method call. The receiver may be a type name (`Point.origin()`),
		 * an effect name (`Clock.now()`), or a value expression
		 * (`p.translate(...)`). Type and effect names aren't bindings, so
		 * don't walk them through check_expr. A local binding shadows both.
		 */
		struct expression *recv = callee->field_access_expression.object;
		const char *member = callee->field_access_expression.field_name;
		struct type_decl *recv_type = NULL;
		struct effect_decl *effect = NULL;
		bool recv_is_binding = recv->type == EXPR_IDENT &&
		                       lookup_binding(c, recv->ident_expression.name) != NULL;
		if (recv->type == EXPR_FIELD_ACCESS &&
		    recv->field_access_expression.object->type == EXPR_IDENT &&
		    strcmp(recv->field_access_expression.object->ident_expression.name, "C") == 0 &&
		    !lookup_binding(c, "C")) {
			if (strcmp(recv->field_access_expression.field_name, "Str") == 0) {
				return check_c_str_type_call(c, expr, member);
			}
			if (strcmp(member, "zeroed") == 0) {
				return check_c_record_zeroed_call(
					c, expr, recv->field_access_expression.field_name);
			}
		}
		if (recv->type == EXPR_IDENT && !recv_is_binding) {
			if (strcmp(recv->ident_expression.name, "C") == 0) {
				return check_c_call(c, expr, member);
			}
			effect = module__lookup_effect(c->mod, recv->ident_expression.name);
		}
		if (effect) {
			/* Operation call: requires the effect itself. */
			check_effect_visible(c, effect, expr->line, expr->column);
			struct function_decl *op = effect_decl__lookup_operation(effect, member);
			if (!op) {
				check_error(c, expr->line, expr->column,
				            "effect '%s' has no operation '%s'", effect->name, member);
			}
			if (expr->call_expression.argc != op->nr_params) {
				check_error(c, expr->line, expr->column,
				            "operation '%s.%s' takes %d argument(s), but %d given",
				            effect->name, member, op->nr_params,
				            expr->call_expression.argc);
			}
			snprintf(call_name, sizeof(call_name), "%s.%s", effect->name, member);
			require_effect(c, effect->name, expr->line, expr->column,
			               "operation", call_name);
			check_unsafe_call(c, expr, op->is_unsafe, "operation", call_name);
			if (op->nr_type_params > 0) {
				struct inference inf;
				infer_init(&inf, call_name, op->type_params, op->nr_type_params);
				if (expected && op->return_type.primitive != TYPE_VOID) {
					infer_unify(c, &inf, &op->return_type, expected, NULL);
				}
				check_args(c, &inf, op, expr, false);
				for (int i = 0; i < inf.n; i++) {
					if (!inf.bound[i]) {
						check_error(c, expr->line, expr->column,
						            "cannot infer region parameter '%s' of '%s'",
						            inf.params[i].name, call_name);
					}
				}
				check_call_borrow_aliasing(c, NULL, false, false, op, expr);
				struct type_ref ret = type_ref__subst(&op->return_type, inf.params, inf.args, inf.n);
				check_type_ref(c, &ret, expr->line, expr->column);
				return ret;
			}
			check_args(c, NULL, op, expr, false);
			check_call_borrow_aliasing(c, NULL, false, false, op, expr);
			return op->return_type;
		}
		if (recv->type == EXPR_IDENT && !recv_is_binding) {
			struct interface_decl *iface =
				module__lookup_interface(c->mod, recv->ident_expression.name);
			if (iface) {
				check_error(c, expr->line, expr->column,
				            "interface '%s' is not a type or effect; call '%s' on a value or type parameter bounded by '%s'",
				            iface->name, member, iface->name);
			}
		}
		const char *recv_name = NULL;
		if (recv->type == EXPR_IDENT && !recv_is_binding &&
		    (recv_type = lookup_type(c, recv->ident_expression.name))) {
			/* Type method: nothing to check on the receiver side. */
			check_type_visible(c, recv_type, expr->line, expr->column);
			if (recv_type->is_param) {
				fn = lookup_param_method(c, recv_type, member, false,
				                         expr->line, expr->column,
				                         &param_method_sig);
				strict_args = true;
			} else if (recv_type->nr_type_params > 0) {
				/* The call names the generic type alone; its type
				 * arguments come from the arguments and the context. */
				struct function_decl *tm = lookup_method(recv_type, member);
				if (!tm || tm->has_self) {
					check_error(c, expr->line, expr->column,
					            "generic type '%s' has no type method '%s'",
					            recv_type->name, member);
				}
				check_method_visible(c, recv_type, tm, expr->line, expr->column);
				char name[MAX_TYPE_NAME];
				struct type_ref open_ret = free_type();
				check_generic_call(c, expr, recv_type->name, recv_type->type_params,
				                   recv_type->nr_type_params, tm, expected, name, &open_ret);
				if (c->fn_inf.active && strchr(name, '?')) {
					fn_infer_record_rewrite(c, RW_TYPE_METHOD, expr, struct_type_ref(name));
					return open_ret;
				}
				recv_type = lookup_type(c, name);
				snprintf(recv->ident_expression.name, sizeof(recv->ident_expression.name),
				         "%s", name);
				args_done = true;
				fn = lookup_method(recv_type, member);
			} else {
				fn = lookup_method(recv_type, member);
				check_method_visible(c, recv_type, fn, expr->line, expr->column);
			}
			if (recv_type) {
				recv_name = recv_type->name;
			}
		} else {
			struct type_ref rt = check_method_receiver(c, recv);
			if (c->fn_inf.nr_vars > 0) {
				rt = fn_infer_zonk_partial(c, &rt);
			}
			method_recv = recv;
			if (c->fn_inf.active && infer_var_id(&rt) >= 0) {
				/* Receiver is a bare unbound inference variable `?k`: check
				 * arguments now and defer method resolution to fixpoint. */
				struct infer_ob *ob = fn_infer_add_ob(c, OB_METHOD_CALL);
				ob->expr = expr;
				ob->recv_ty = rt;
				copy_str(ob->member, sizeof(ob->member), member);
				ob->argc = expr->call_expression.argc;
				for (int a = 0; a < ob->argc; a++) {
					struct expression *arg = expr->call_expression.args[a];
					struct expression *inner =
						arg->type == EXPR_BORROW ? arg->borrow_expression.operand : arg;
					ob->arg_exprs[a] = inner;
					ob->arg_tys[a] = arg->type == EXPR_BORROW
						? check_borrow_expr_expecting(c, inner, NULL)
						: check_expr(c, inner);
				}
				int rvid = fn_infer_fresh(c, member, "method", false, false,
				                          expr->line, expr->column);
				struct type_ref res = infer_var_type_ref(rvid);
				ob->result_ty = res;
				if (expected && expected->primitive != TYPE_VOID &&
				    expected->primitive != TYPE_UNKNOWN) {
					fn_infer_unify(c, &res, expected, expr);
				}
				return res;
			}
			if (c->fn_inf.active && type_has_infer_var(c, &rt)) {
				struct type_decl *tmpl = NULL;
				if (lookup_open_method(c, &rt, member, &open_method_sig, &tmpl)) {
					fn = &open_method_sig;
					recv_name = tmpl->name;
				}
			} else if (rt.primitive == TYPE_STRUCT) {
				recv_type = lookup_type(c, rt.struct_name);
			}
			if (recv_type && recv_type->is_param) {
				fn = lookup_param_method(c, recv_type, member, true,
				                         expr->line, expr->column,
				                         &param_method_sig);
				strict_args = true;
				recv_name = recv_type->name;
			} else if (recv_type) {
				fn = lookup_method(recv_type, member);
				check_method_visible(c, recv_type, fn, expr->line, expr->column);
				recv_name = recv_type->name;
			} else if (rt.primitive == TYPE_C_STR && strcmp(member, "is_null") == 0) {
				check_unsafe_call(c, expr, false, "method", "C.Str.is_null");
				return check_builtin_call(c, expr, "C.Str.is_null", NULL, 0,
				                          primitive_type_ref(TYPE_BOOL));
			} else if (rt.primitive == TYPE_C_STR && strcmp(member, "as_ptr") == 0) {
				check_unsafe_call(c, expr, false, "method", "C.Str.as_ptr");
				struct type_ref pty = struct_type_ref("ConstPtr<C.Char>");
				check_type_ref(c, &pty, expr->line, expr->column);
				return check_builtin_call(c, expr, "C.Str.as_ptr", NULL, 0, pty);
			} else if (rt.primitive == TYPE_C_STR && strcmp(member, "to_raw") == 0) {
				check_unsafe_call(c, expr, false, "method", "C.Str.to_raw");
				struct type_ref rty = struct_type_ref("ConstRawPtr");
				check_type_ref(c, &rty, expr->line, expr->column);
				return check_builtin_call(c, expr, "C.Str.to_raw", NULL, 0, rty);
			} else if (strcmp(member, "eq") == 0 && type_ref__is_primitive_eq(&rt)) {
				/* Built-in `Eq` conformance for primitive/C integer types and `bool`. */
				memset(&param_method_sig, 0, sizeof(param_method_sig));
				snprintf(param_method_sig.name, sizeof(param_method_sig.name), "eq");
				param_method_sig.has_self = true;
				param_method_sig.self_mut = false;
				param_method_sig.nr_params = 1;
				snprintf(param_method_sig.params[0].name,
				         sizeof(param_method_sig.params[0].name), "other");
				param_method_sig.params[0].type = rt;
				param_method_sig.params[0].is_borrow = true;
				param_method_sig.params[0].is_mut = false;
				param_method_sig.return_type = primitive_type_ref(TYPE_BOOL);
				fn = &param_method_sig;
				strict_args = true;
				recv_name = type_ref_name(&rt);
			}
		}
		if (fn) {
			if (strict_args && expr->call_expression.argc != fn->nr_params) {
				check_error(c, expr->line, expr->column,
				            "method '%s.%s' takes %d argument(s), but %d given",
				            recv_name, member, fn->nr_params,
				            expr->call_expression.argc);
			}
			if (fn->has_self && fn->self_mut) {
				check_mut_receiver(c, recv, recv_name, member,
				                   expr->line, expr->column);
			}
			if (recv_type &&
			    (strcmp(recv_type->intrinsic, "ptr") == 0 ||
			     strcmp(recv_type->intrinsic, "constptr") == 0) &&
			    recv_type->nr_type_args >= 1 &&
			    recv_type->type_args[0].primitive == TYPE_STRUCT &&
			    (strcmp(member, "read") == 0 || strcmp(member, "write") == 0 ||
			     strcmp(member, "elem_size") == 0 || strcmp(member, "elem_align") == 0)) {
				struct type_decl *elem = lookup_type(c, recv_type->type_args[0].struct_name);
				if (elem && elem->is_c_opaque) {
					check_error(c, expr->line, expr->column,
					            "cannot call '%s' on pointer to opaque C type '%s'",
					            member, elem->name);
				}
			}
			snprintf(call_name, sizeof(call_name), "%s.%s", recv_name, member);
		}
	} else if (callee->type == EXPR_IDENT && !is_print) {
		if (c->in_contract && strcmp(callee->ident_expression.name, "assert") == 0) {
			check_error(c, expr->line, expr->column,
			            "cannot call 'assert' inside a contract; contracts must be pure");
		}
		fn = lookup_function(c, callee->ident_expression.name);
		if (!fn && !lookup_binding(c, callee->ident_expression.name)) {
			struct const_decl *cd = module__lookup_const(c->mod, callee->ident_expression.name);
			if (cd) {
				check_error(c, expr->line, expr->column,
				            "cannot call const '%s': it is a constant, not a function",
				            cd->name);
			}
		}
		check_function_visible(c, fn, expr->line, expr->column);
		if (!fn && strcmp(callee->ident_expression.name, "assert") == 0 &&
		    !lookup_binding(c, "assert")) {
			check_unsafe_call(c, expr, false, "call to", "assert");
			struct type_ref p = primitive_type_ref(TYPE_BOOL);
			return check_builtin_call(c, expr, "assert", &p, 1,
			                          primitive_type_ref(TYPE_VOID));
		}
		if (fn && strcmp(fn->intrinsic, "unsafe_forget") == 0) {
			check_unsafe_call(c, expr, fn->is_unsafe, "call to", fn->name);
			if (expr->call_expression.argc != 1) {
				check_error(c, expr->line, expr->column,
				            "forget() takes 1 argument(s), but %d given",
				            expr->call_expression.argc);
			}
			struct expression *arg = expr->call_expression.args[0];
			struct type_ref arg_type = check_expr(c, arg);
			if (!type_has_infer_var(c, &arg_type) &&
			    type_universe(c, &arg_type) == UNIV_FREE && !c->in_instance) {
				check_error(c, arg->line, arg->column,
				            "forget() requires a Linear value");
			}
			if (type_is_linear(c, &arg_type)) {
				consume_if_ident(c, arg);
			}
			expr->call_expression.is_forget = true;
			return primitive_type_ref(TYPE_VOID);
		}
		if (fn && strcmp(fn->intrinsic, "unsafe_bitcast") == 0) {
			check_unsafe_call(c, expr, fn->is_unsafe, "call to", fn->name);
			if (expr->call_expression.argc != 1) {
				check_error(c, expr->line, expr->column,
				            "bitcast() takes 1 argument(s), but %d given",
				            expr->call_expression.argc);
			}
			struct type_ref target_ty;
			bool open_target = false;
			if (!expected || expected->primitive == TYPE_UNKNOWN || expected->primitive == TYPE_VOID) {
				if (c->fn_inf.active) {
					int vid = fn_infer_fresh(c, "T", "bitcast", false, true,
					                         expr->line, expr->column);
					target_ty = infer_var_type_ref(vid);
					open_target = true;
				} else {
					check_error(c, expr->line, expr->column,
					            "cannot infer target type of bitcast(); annotate the binding or return type");
				}
			} else {
				target_ty = *expected;
			}
			struct expression *arg = expr->call_expression.args[0];
			struct type_ref arg_type = check_expr(c, arg);
			if (arg_type.primitive == TYPE_INT_LITERAL) {
				check_error(c, arg->line, arg->column,
				            "cannot bitcast an untyped integer literal; bind it with a type annotation first");
			}
			if (arg_type.primitive == TYPE_UNKNOWN || arg_type.primitive == TYPE_VOID) {
				check_error(c, arg->line, arg->column,
				            "cannot determine source type of bitcast()");
			}
			if (type_is_linear(c, &arg_type)) {
				consume_if_ident(c, arg);
			}
			if (!open_target && !type_has_infer_var(c, &arg_type) &&
			    !type_has_infer_var(c, &target_ty)) {
				expr->call_expression.is_bitcast = true;
				expr->call_expression.bitcast_from = arg_type;
				expr->call_expression.bitcast_to = target_ty;
			}
			return target_ty;
		}
		if (fn && fn->nr_type_params > 0) {
			char name[MAX_TYPE_NAME];
			struct type_ref open_ret = free_type();
			check_generic_call(c, expr, fn->name, fn->type_params, fn->nr_type_params,
			                   fn, expected, name, &open_ret);
			if (c->fn_inf.active && strchr(name, '?')) {
				fn_infer_record_rewrite(c, RW_GENERIC_CALL, expr, struct_type_ref(name));
				return open_ret;
			}
			fn = lookup_function(c, name);
			snprintf(callee->ident_expression.name, sizeof(callee->ident_expression.name),
			         "%s", name);
			args_done = true;
		}
		snprintf(call_name, sizeof(call_name), "%s", callee->ident_expression.name);
	} else if (!is_print) {
		check_expr(c, callee);
	}

	if (is_print) {
		if (c->mod->freestanding) {
			check_error(c, expr->line, expr->column,
			            "print() is not available in --freestanding mode");
		}
		if (c->in_contract) {
			check_error(c, expr->line, expr->column,
			            "cannot call 'print' inside a contract; contracts must be pure");
		}
		check_unsafe_call(c, expr, false, "call to", "print");
		if (expr->call_expression.argc != 1) {
			check_error(c, expr->line, expr->column,
			            "print() takes 1 argument(s), but %d given",
			            expr->call_expression.argc);
		}
		struct expression *arg = expr->call_expression.args[0];
		struct type_ref arg_type = check_expr(c, arg);
		if (c->fn_inf.active && type_has_infer_var(c, &arg_type)) {
			arg_type = fn_infer_zonk_partial(c, &arg_type);
			if (infer_var_id(&arg_type) >= 0) {
				return primitive_type_ref(TYPE_VOID);
			}
			char pbase[MAX_TYPE_NAME];
			char pargs[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
			int pnr = 0;
			if (type_name__split(arg_type.struct_name, pbase, pargs, &pnr) &&
			    strcmp(pbase, "Slice") == 0 && pnr == 2) {
				struct type_ref elem = type_ref__from_name(pargs[0]);
				struct type_ref u8_ty = primitive_type_ref(TYPE_U8);
				if (fn_infer_unify(c, &elem, &u8_ty, arg)) {
					return primitive_type_ref(TYPE_VOID);
				}
			}
		}
		char base[MAX_TYPE_NAME];
		char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
		int nr_args = 0;
		bool is_u8_slice = arg_type.primitive == TYPE_STRUCT &&
		                   type_name__split(arg_type.struct_name, base, arg_names, &nr_args) &&
		                   strcmp(base, "Slice") == 0 && nr_args == 2 &&
		                   strcmp(arg_names[0], "u8") == 0;
		if (!is_u8_slice) {
			char abuf[MAX_TYPE_NAME];
			check_error(c, arg->line, arg->column,
			            "print() expects a 'Slice<u8, ...>', found '%s'",
			            display_type_name(abuf, sizeof(abuf), type_ref_name(&arg_type)));
		}
		return primitive_type_ref(TYPE_VOID);
	}

	if (!args_done && method_recv && fn && fn->nr_type_params > 0) {
		/* Instance method with region parameters (such as `as_slice<R: Region>`). */
		struct inference inf;
		infer_init(&inf, call_name, fn->type_params, fn->nr_type_params);
		if (expr->call_expression.argc != fn->nr_params) {
			check_error(c, expr->line, expr->column,
			            "method '%s' takes %d argument(s), but %d given",
			            call_name, fn->nr_params, expr->call_expression.argc);
		}
		if (fn->self_region[0]) {
			const char *recv_reg = extract_expr_region(c, method_recv);
			if (!recv_reg) {
				check_error(c, expr->line, expr->column,
				            "method '%s' requires a regional borrow receiver; wrap it in 'with r = &... { ... }'",
				            call_name);
			}
			struct type_ref p_reg = struct_type_ref(fn->self_region);
			struct type_ref a_reg = struct_type_ref(recv_reg);
			infer_unify(c, &inf, &p_reg, &a_reg, method_recv);
		}
		if (expected && fn->return_type.primitive != TYPE_VOID) {
			infer_unify(c, &inf, &fn->return_type, expected, NULL);
		}
		check_args(c, &inf, fn, expr, false);
		for (int i = 0; i < inf.n; i++) {
			if (!inf.bound[i]) {
				check_error(c, expr->line, expr->column,
				            "cannot infer region parameter '%s' of '%s'",
				            inf.params[i].name, call_name);
			}
		}
		check_call_borrow_aliasing(c, method_recv, fn->has_self, fn->self_mut, fn, expr);
		if (fn->self_region[0]) {
			consume_mut_regional_borrow(c, method_recv);
		}
		check_unsafe_call(c, expr, fn->is_unsafe, "call to", call_name);
		for (int i = 0; i < fn->nr_effects; i++) {
			require_effect(c, fn->effects[i].name, expr->line, expr->column,
			               "call to", call_name);
		}
		struct type_ref ret = type_ref__subst(&fn->return_type, inf.params, inf.args, inf.n);
		if (!type_has_infer_var(c, &ret)) {
			check_type_ref(c, &ret, expr->line, expr->column);
		} else {
			ret = fn_infer_zonk_partial(c, &ret);
		}
		return ret;
	}

	if (!args_done) {
		check_args(c, NULL, fn, expr, strict_args);
	}
	if (fn) {
		check_call_borrow_aliasing(c, method_recv, fn->has_self, fn->self_mut, fn, expr);
		if (method_recv && fn->self_region[0]) {
			const char *recv_reg = extract_expr_region(c, method_recv);
			if (!recv_reg) {
				check_error(c, expr->line, expr->column,
				            "method '%s' requires a regional borrow receiver; wrap it in 'with r = &... { ... }'",
				            call_name);
			}
			char expected_reg[MAX_IDENT_LEN];
			if (!lookup_region(c, fn->self_region, expected_reg,
			                   sizeof(expected_reg), NULL)) {
				snprintf(expected_reg, sizeof(expected_reg), "%s", fn->self_region);
			}
			if (strcmp(recv_reg, expected_reg) != 0) {
				char pbuf[MAX_TYPE_NAME];
				char abuf[MAX_TYPE_NAME];
				check_error(c, expr->line, expr->column,
				            "method '%s' expects receiver in region '%s', found region '%s'",
				            call_name,
				            display_type_name(pbuf, sizeof(pbuf), expected_reg),
				            display_type_name(abuf, sizeof(abuf), recv_reg));
			}
			consume_mut_regional_borrow(c, method_recv);
		}
	}

	if (fn) {
		check_unsafe_call(c, expr, fn->is_unsafe, "call to", call_name);
		for (int i = 0; i < fn->nr_effects; i++) {
			require_effect(c, fn->effects[i].name, expr->line, expr->column,
			               "call to", call_name);
		}
		return fn->return_type;
	}
	/* The callee did not resolve. Emitting the call anyway would let it
	 * bind to any C function in scope of the generated translation unit. */
	if (callee->type == EXPR_FIELD_ACCESS) {
		check_error(c, expr->line, expr->column,
		            "unknown method '%s'",
		            callee->field_access_expression.field_name);
	}
	if (callee->type == EXPR_IDENT) {
		check_error(c, expr->line, expr->column,
		            "unknown function '%s'",
		            callee->ident_expression.name);
	}
	check_error(c, expr->line, expr->column,
	            "this expression is not a function and cannot be called");
}

static struct type_ref struct_type_ref(const char *name)
{
	struct type_ref t = {0};
	t.primitive = TYPE_STRUCT;
	snprintf(t.struct_name, sizeof(t.struct_name), "%s", name);
	return t;
}

static struct type_ref check_struct_literal(struct checker *c, struct expression *expr,
                                            const struct type_ref *expected)
{
	struct struct_literal_expression *lit = &expr->struct_literal_expression;
	struct type_decl *t = lookup_type(c, lit->type_name);

	if (t && t->is_param) {
		check_error(c, expr->line, expr->column,
		            "cannot construct a value of type parameter '%s'", t->name);
	}
	if (!t && module__lookup_interface(c->mod, lit->type_name)) {
		check_error(c, expr->line, expr->column,
		            "interface '%s' is not a type and cannot be constructed", lit->type_name);
	}
	if (!t && module__lookup_const(c->mod, lit->type_name)) {
		check_error(c, expr->line, expr->column,
		            "const '%s' is not a type and cannot be constructed", lit->type_name);
	}
	check_type_visible(c, t, expr->line, expr->column);
	if (t && t->intrinsic[0]) {
		check_error(c, expr->line, expr->column,
		            "cannot construct opaque intrinsic type '%s' with a struct literal", t->name);
	}
	if (!c->in_instance && struct_has_private_fields(t) && !same_module(c->path, t->path)) {
		check_error(c, expr->line, expr->column,
		            "cannot construct struct '%s' outside its defining module because it has methods and its fields are private",
		            t->name);
	}
	if (!t) {
		check_error(c, expr->line, expr->column,
		            "unknown struct '%s' in struct literal", lit->type_name);
	}
	if (t->kind != TYPE_KIND_STRUCT) {
		check_error(c, expr->line, expr->column,
		            "'%s' is an enum; construct it with '%s.Variant'", t->name, t->name);
	}
	if (t->nr_type_params == 0) {
		check_field_inits(c, NULL, &t->variants[0],
		                  lit->fields, lit->nr_fields, lit->type_name);
		return struct_type_ref(lit->type_name);
	}

	struct inference inf;
	char name[MAX_TYPE_NAME];
	infer_init(&inf, t->name, t->type_params, t->nr_type_params);
	infer_from_expected(c, &inf, t->name, expected);
	check_field_inits(c, &inf, &t->variants[0], lit->fields, lit->nr_fields, t->name);
	infer_finish(c, &inf, t->name, expr, name);
	if (c->fn_inf.active && strchr(name, '?')) {
		struct type_ref open_ty = struct_type_ref(name);
		fn_infer_record_rewrite(c, RW_STRUCT_LITERAL, expr, open_ty);
		return open_ty;
	}
	lookup_type(c, name);
	snprintf(lit->type_name, sizeof(lit->type_name), "%s", name);
	return struct_type_ref(name);
}

static struct variant_decl *find_variant(struct type_decl *t, const char *name)
{
	for (int i = 0; t && t->kind == TYPE_KIND_ENUM && i < t->nr_variants; i++) {
		if (strcmp(t->variants[i].name, name) == 0) {
			return &t->variants[i];
		}
	}
	return NULL;
}

/* `Enum.Variant { ... }`, or `Enum.Variant` when `nr_inits` is zero. */
static struct type_ref check_enum_value(struct checker *c, struct expression *expr,
                                        char *enum_name, size_t enum_name_size,
                                        const char *variant_name, struct field_init *inits,
                                        int nr_inits, const struct type_ref *expected)
{
	struct type_decl *t = lookup_type(c, enum_name);
	struct variant_decl *v = find_variant(t, variant_name);
	check_type_visible(c, t, expr->line, expr->column);

	if (!t || t->kind != TYPE_KIND_ENUM) {
		check_error(c, expr->line, expr->column,
		            "unknown enum '%s' in constructor", enum_name);
	}
	if (!v) {
		check_error(c, expr->line, expr->column,
		            "'%s' has no variant '%s'", enum_name, variant_name);
	}
	if (nr_inits == 0 && v->nr_fields > 0) {
		check_error(c, expr->line, expr->column,
		            "variant '%s' of enum '%s' requires payload fields",
		            variant_name, enum_name);
	}
	if (t->nr_type_params == 0) {
		check_field_inits(c, NULL, v, inits, nr_inits, enum_name);
		return struct_type_ref(enum_name);
	}
	if (!v) {
		check_error(c, expr->line, expr->column, "'%s' has no variant '%s'",
		            t->name, variant_name);
	}

	struct inference inf;
	char name[MAX_TYPE_NAME];
	infer_init(&inf, t->name, t->type_params, t->nr_type_params);
	infer_from_expected(c, &inf, t->name, expected);
	check_field_inits(c, &inf, v, inits, nr_inits, variant_name);
	infer_finish(c, &inf, t->name, expr, name);
	if (c->fn_inf.active && strchr(name, '?')) {
		struct type_ref open_ty = struct_type_ref(name);
		fn_infer_record_rewrite(c,
		                        expr->type == EXPR_ENUM_CONSTRUCTOR ? RW_ENUM_CONSTRUCTOR : RW_ENUM_UNIT,
		                        expr, open_ty);
		return open_ty;
	}
	lookup_type(c, name);
	snprintf(enum_name, enum_name_size, "%s", name);
	return struct_type_ref(name);
}

/* Whether a type satisfies the prelude `Eq` interface. */
static bool type_implements_eq(struct checker *c, const struct type_ref *ty)
{
	if (ty->primitive != TYPE_STRUCT) {
		return type_ref__is_primitive_eq(ty);
	}
	struct type_decl *td = lookup_type(c, ty->struct_name);
	struct interface_decl *eq = module__lookup_interface(c->mod, "Eq");
	return td && eq && type_decl__implements(td, eq);
}

/*
 * Equality (`==` and `!=`) desugars through the prelude `Eq` interface.
 * Both operands are borrowed without consuming moving bindings; one operand's
 * concrete type provides the expected type for the other so expressions such
 * as `o == Option.None` and `Option.None == o` infer type arguments.
 */
static struct type_ref check_eq_expr(struct checker *c, struct expression *expr)
{
	const char *op = expr->binary_expression.op;
	struct expression *lhs = expr->binary_expression.left;
	struct expression *rhs = expr->binary_expression.right;
	struct type_ref left;
	struct type_ref right;

	struct operands ops;
	operands_begin(c, &ops, 2);
	if (expr_wants_expected(c, lhs) && !expr_wants_expected(c, rhs)) {
		operand_begin(c, &ops, 1);
		right = check_borrow_expr_expecting(c, rhs, NULL);
		operand_end(c, &ops, 1);

		const struct type_ref *exp =
			(right.primitive != TYPE_UNKNOWN && right.primitive != TYPE_INT_LITERAL)
				? &right : NULL;
		operand_begin(c, &ops, 0);
		left = check_borrow_expr_expecting(c, lhs, exp);
		operand_end(c, &ops, 0);
	} else {
		operand_begin(c, &ops, 0);
		left = check_borrow_expr_expecting(c, lhs, NULL);
		operand_end(c, &ops, 0);

		const struct type_ref *exp =
			(left.primitive != TYPE_UNKNOWN && left.primitive != TYPE_INT_LITERAL)
				? &left : NULL;
		operand_begin(c, &ops, 1);
		right = check_borrow_expr_expecting(c, rhs, exp);
		operand_end(c, &ops, 1);
	}
	operands_end(c, &ops);

	if (left.primitive == TYPE_UNKNOWN || right.primitive == TYPE_UNKNOWN) {
		return primitive_type_ref(TYPE_BOOL);
	}
	if (c->fn_inf.active &&
	    (type_has_infer_var(c, &left) || type_has_infer_var(c, &right))) {
		struct expression *lit_at = left.primitive == TYPE_INT_LITERAL ? lhs :
		                            (right.primitive == TYPE_INT_LITERAL ? rhs : expr);
		if (!fn_infer_unify(c, &left, &right, lit_at)) {
			struct type_ref zl = fn_infer_zonk_partial(c, &left);
			struct type_ref zr = fn_infer_zonk_partial(c, &right);
			check_error(c, expr->line, expr->column,
			            "cannot compare values of different types '%s' and '%s'",
			            type_ref_name(&zl), type_ref_name(&zr));
		}
		return primitive_type_ref(TYPE_BOOL);
	}
	if (left.primitive == TYPE_STRING_LITERAL && right.primitive == TYPE_STRING_LITERAL) {
		return primitive_type_ref(TYPE_BOOL);
	}
	if ((left.primitive == TYPE_STRING_LITERAL && right.primitive == TYPE_C_STR) ||
	    (right.primitive == TYPE_STRING_LITERAL && left.primitive == TYPE_C_STR)) {
		return primitive_type_ref(TYPE_BOOL);
	}
	if (left.primitive == TYPE_INT_LITERAL && right.primitive == TYPE_INT_LITERAL) {
		return primitive_type_ref(TYPE_BOOL);
	}
	if (left.primitive == TYPE_INT_LITERAL || right.primitive == TYPE_INT_LITERAL) {
		struct expression *lit = left.primitive == TYPE_INT_LITERAL ? lhs : rhs;
		struct type_ref lit_type = primitive_type_ref(TYPE_INT_LITERAL);
		const struct type_ref *other = left.primitive == TYPE_INT_LITERAL ? &right : &left;
		if (type_is_integer(other)) {
			resolve_int_literal_expr(lit, *other);
			check_interface_arg(c, other, &lit_type, lit);
			return primitive_type_ref(TYPE_BOOL);
		}
		if (type_is_param(c, other)) {
			check_error(c, expr->line, expr->column,
			            "cannot compare type parameter '%s' with an integer",
			            other->struct_name);
		}
		check_error(c, expr->line, expr->column,
		            "cannot compare '%s' with an integer", type_ref_name(other));
	}
	if (!type_ref__equal(&left, &right)) {
		check_error(c, expr->line, expr->column,
		            "cannot compare values of different types '%s' and '%s'",
		            type_ref_name(&left), type_ref_name(&right));
	}
	if (!type_implements_eq(c, &left)) {
		if (type_is_param(c, &left)) {
			check_error(c, lhs->line, lhs->column,
			            "operator '%s' cannot be applied to a value of type parameter '%s': '%s' is not bounded by 'Eq'",
			            op, left.struct_name, left.struct_name);
		}
		check_error(c, expr->line, expr->column,
		            "type '%s' does not implement interface 'Eq' and cannot be compared with '%s'",
		            type_ref_name(&left), op);
	}
	if (left.primitive == TYPE_STRUCT) {
		if (c->in_const) {
			check_error(c, expr->line, expr->column,
			            "operator '%s' on '%s' calls method 'eq', which is not allowed in a const initializer",
			            op, type_ref_name(&left));
		}
		struct type_decl *td = lookup_type(c, left.struct_name);
		if (td && !td->is_param) {
			struct function_decl *eq_m = lookup_method(td, "eq");
			check_method_visible(c, td, eq_m, expr->line, expr->column);
		}
	}
	return primitive_type_ref(TYPE_BOOL);
}

/* Nothing is known of a type parameter but its universe: it has no operators. */
static void check_operand_not_param(struct checker *c, const struct type_ref *ty,
                                    struct expression *operand, const char *op)
{
	if (type_is_param(c, ty)) {
		check_error(c, operand->line, operand->column,
		            "operator '%s' cannot be applied to a value of type parameter '%s'",
		            op, ty->struct_name);
	}
}

/*
 * Checks an expression whose value is used. A call to a function without a
 * return type has no value, so it is rejected here; only an expression
 * statement may hold one, and it goes through check_expr_any.
 */
/*
 * The operands of an arithmetic or ordering operator are numbers of one
 * type; an integer literal takes the type of the other operand. Nothing
 * converts between two types, so the C backend never sees operands that
 * it would promote or convert on its own.
 */
static void check_numeric_operands(struct checker *c, struct expression *expr,
                                   const char *op, const struct type_ref *left,
                                   const struct type_ref *right)
{
	bool left_lit = left->primitive == TYPE_INT_LITERAL;
	bool right_lit = right->primitive == TYPE_INT_LITERAL;
	if ((!left_lit && !type_is_numeric(left)) ||
	    (!right_lit && !type_is_numeric(right))) {
		check_error(c, expr->line, expr->column,
		            "operator '%s' cannot be applied to values of type '%s' and '%s'",
		            op, type_ref_name(left), type_ref_name(right));
	}
	if (!left_lit && !right_lit && !type_ref__equal(left, right)) {
		check_error(c, expr->line, expr->column,
		            "cannot apply operator '%s' to values of different types '%s' and '%s'; convert one with 'as'",
		            op, type_ref_name(left), type_ref_name(right));
	}
}

static struct type_ref check_expr(struct checker *c, struct expression *expr)
{
	struct type_ref t = check_expr_any(c, expr);
	if (t.primitive == TYPE_VOID) {
		check_error(c, expr->line, expr->column,
		            "this call returns no value and cannot be used as one; the function it calls has no return type");
	}
	return t;
}

static struct type_ref check_expr_any(struct checker *c, struct expression *expr)
{
	/* The expected type is for this expression alone, not its operands. */
	const struct type_ref *expected = c->expected;
	c->expected = NULL;
	c->line = expr->line;
	c->column = expr->column;

	switch (expr->type) {
	case EXPR_IDENT: {
		if (c->in_old && c->ensures_return_name &&
		    strcmp(expr->ident_expression.name, c->ensures_return_name) == 0) {
			check_error(c, expr->line, expr->column,
			            "cannot refer to return binding '%s' inside 'old()'",
			            c->ensures_return_name);
		}
		struct binding *b = lookup_binding(c, expr->ident_expression.name);
		if (!b) {
			struct const_decl *cd = module__lookup_const(c->mod, expr->ident_expression.name);
			if (cd) {
				check_const_visible(c, cd, expr->line, expr->column);
				if (c->in_const) {
					check_const(c, cd);
				}
				return cd->type;
			}
			if (c->in_const) {
				check_error(c, expr->line, expr->column,
				            "identifier '%s' is not a const; only compile-time constant expressions are allowed in const initializers",
				            expr->ident_expression.name);
			}
			/* Nothing is deferred to the C backend: a name the checker
			 * does not know would otherwise resolve against whatever
			 * the generated C happens to declare. */
			check_error(c, expr->line, expr->column,
			            "unknown identifier '%s'",
			            expr->ident_expression.name);
		}
		if (b->handling > 0) {
			check_error(c, expr->line, expr->column,
			            "'%s' is in use as a handler and cannot be accessed inside the 'with' block",
			            expr->ident_expression.name);
		}
		if (b->borrow_mut > 0) {
			check_error(c, expr->line, expr->column,
			            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
			            expr->ident_expression.name);
		}
		if (binding_is_tracked(c, b) && b->is_consumed) {
			check_error(c, expr->line, expr->column,
			            "use of moved value '%s'",
			            expr->ident_expression.name);
		}
		if (binding_is_tracked(c, b)) {
			log_event(c, b, false, expr->line, expr->column);
		}
		return c->fn_inf.nr_vars > 0 ? fn_infer_zonk_partial(c, &b->type) : b->type;
	}
	case EXPR_STRING: {
		if (c->in_const) {
			check_error(c, expr->line, expr->column,
			            "string literals are not supported in const initializers");
		}
		if (expected && expected->primitive == TYPE_C_STR) {
			expr->string_expression.is_c_str = true;
			return primitive_type_ref(TYPE_C_STR);
		}
		struct type_ref st = struct_type_ref("Slice<u8,Static>");
		lookup_type(c, st.struct_name);
		return st;
	}
	case EXPR_INTEGER:
		return primitive_type_ref(TYPE_INT_LITERAL);
	case EXPR_BOOL:
		if (expected && expected->primitive == TYPE_C_BOOL) {
			return primitive_type_ref(TYPE_C_BOOL);
		}
		return primitive_type_ref(TYPE_BOOL);
	case EXPR_BORROW:
		check_error(c, expr->line, expr->column,
		            "'&' and '&!' borrow expressions may only be used for borrow parameters or in 'with' statements");
		return primitive_type_ref(TYPE_UNKNOWN);
	case EXPR_UNARY: {
		const char *op = expr->unary_expression.op;
		const struct type_ref *op_expected = NULL;
		if ((strcmp(op, "~") == 0 || strcmp(op, "+") == 0 || strcmp(op, "-") == 0) &&
		    expected && type_is_integer(expected)) {
			op_expected = expected;
		}
		struct type_ref operand = check_expr_expecting(c, expr->unary_expression.operand, op_expected);
		if (c->fn_inf.active && infer_var_id(&operand) >= 0) {
			if (strcmp(op, "!") == 0) {
				struct type_ref bty = primitive_type_ref(TYPE_BOOL);
				fn_infer_unify(c, &operand, &bty, expr->unary_expression.operand);
				return bty;
			}
			if (op_expected) {
				fn_infer_unify(c, &operand, op_expected, expr->unary_expression.operand);
				return *op_expected;
			}
			return operand;
		}
		check_operand_not_param(c, &operand, expr->unary_expression.operand, op);
		if (strcmp(op, "!") == 0) {
			return primitive_type_ref(TYPE_BOOL);
		}
		if (operand.primitive != TYPE_INT_LITERAL && !type_is_numeric(&operand)) {
			check_error(c, expr->line, expr->column,
			            "operator '%s' cannot be applied to a value of type '%s'",
			            op, type_ref_name(&operand));
		}
		if (strcmp(op, "-") == 0 && type_is_integer(&operand)) {
			/* Negation wraps at the operand's width. */
			expr->unary_expression.has_op_type = true;
			expr->unary_expression.op_type = operand;
		}
		if (strcmp(op, "~") == 0) {
			if (operand.primitive != TYPE_UNKNOWN && operand.primitive != TYPE_INT_LITERAL &&
			    !type_is_integer(&operand)) {
				check_error(c, expr->line, expr->column,
				            "operator '~' cannot be applied to a value of type '%s'",
				            type_ref_name(&operand));
			}
			if (type_is_integer(&operand)) {
				expr->unary_expression.has_op_type = true;
				expr->unary_expression.op_type = operand;
			} else if (operand.primitive == TYPE_INT_LITERAL) {
				expr->unary_expression.has_op_type = true;
				expr->unary_expression.op_type =
					op_expected ? *op_expected : primitive_type_ref(TYPE_I32);
			}
		}
		return operand;
	}
	case EXPR_CAST: {
		resolve_c_type_ref(c, &expr->cast_expression.type, expr->line, expr->column);
		const struct type_ref *target = &expr->cast_expression.type;
		struct type_ref operand = check_expr(c, expr->cast_expression.operand);
		if (!type_is_integer(target)) {
			check_error(c, expr->line, expr->column,
			            "cannot cast to '%s': a cast converts between integer types",
			            type_ref_name(target));
		}
		/* An operand whose type is not determined is left to the C backend. */
		if (c->fn_inf.active && infer_var_id(&operand) >= 0) {
			return *target;
		}
		if (operand.primitive != TYPE_UNKNOWN && operand.primitive != TYPE_INT_LITERAL &&
		    !type_is_integer(&operand)) {
			check_error(c, expr->cast_expression.operand->line,
			            expr->cast_expression.operand->column,
			            "cannot cast a value of type '%s': a cast converts between integer types",
			            type_ref_name(&operand));
		}
		return *target;
	}
	case EXPR_BINARY: {
		const char *op = expr->binary_expression.op;
		struct expression *lhs = expr->binary_expression.left;
		struct expression *rhs = expr->binary_expression.right;
		if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) {
			return check_eq_expr(c, expr);
		}
		if (strcmp(op, "<") == 0 && lhs->type == EXPR_IDENT &&
		    !lookup_binding(c, lhs->ident_expression.name)) {
			/* `Pair<i32, bool> { ... }` parses as a comparison. */
			struct type_decl *gt = lookup_type(c, lhs->ident_expression.name);
			struct function_decl *gf = lookup_function(c, lhs->ident_expression.name);
			if ((gt && gt->nr_type_params > 0) || (gf && gf->nr_type_params > 0)) {
				check_error(c, lhs->line, lhs->column,
				            "type arguments are not written in an expression; '%s' takes them from its operands and from the type expected of it",
				            lhs->ident_expression.name);
			}
		}
		bool is_bitwise = strcmp(op, "&") == 0 || strcmp(op, "|") == 0 || strcmp(op, "^") == 0;
		bool is_shift = strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0;
		bool is_arith = strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
		                strcmp(op, "*") == 0 || strcmp(op, "/") == 0 ||
		                strcmp(op, "%") == 0;
		const struct type_ref *int_expected =
			(expected && type_is_integer(expected)) ? expected : NULL;

		struct type_ref left = check_expr_expecting(
			c, lhs, (is_bitwise || is_shift || is_arith) ? int_expected : NULL);
		const struct type_ref *rhs_expected = NULL;
		if (is_bitwise || is_arith) {
			rhs_expected = type_is_integer(&left) ? &left : int_expected;
		} else if (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
		           strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
			rhs_expected = type_is_integer(&left) ? &left : NULL;
		}
		bool short_circuit = strcmp(op, "&&") == 0 || strcmp(op, "||") == 0;
		struct snap before_rhs;
		if (short_circuit) {
			snap_take(c, &before_rhs);
		}
		struct type_ref right = check_expr_expecting(c, rhs, rhs_expected);
		if (short_circuit) {
			/* The right operand may not run, so a move in it would leave
			 * the binding consumed on one path and live on the other. */
			for (int i = 0; i < before_rhs.n; i++) {
				struct binding *b = before_rhs.entries[i].b;
				if (b->is_consumed != before_rhs.entries[i].consumed) {
					check_error(c, rhs->line, rhs->column,
					            "'%s' is consumed in the right operand of '%s', which is evaluated only if the left operand does not decide the result",
					            b->name, op);
				}
			}
		}
		check_operand_not_param(c, &left, lhs, op);
		check_operand_not_param(c, &right, rhs, op);
		if (c->fn_inf.active && (infer_var_id(&left) >= 0 || infer_var_id(&right) >= 0)) {
			if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
				struct type_ref bty = primitive_type_ref(TYPE_BOOL);
				if (infer_var_id(&left) >= 0) {
					fn_infer_unify(c, &left, &bty, lhs);
				}
				if (infer_var_id(&right) >= 0) {
					fn_infer_unify(c, &right, &bty, rhs);
				}
				return bty;
			}
			if (is_shift) {
				if (infer_var_id(&left) >= 0 && int_expected) {
					fn_infer_unify(c, &left, int_expected, lhs);
					left = fn_infer_zonk_partial(c, &left);
				}
				return left;
			}
			struct expression *lit_at = left.primitive == TYPE_INT_LITERAL ? lhs :
			                            (right.primitive == TYPE_INT_LITERAL ? rhs : expr);
			if (!fn_infer_unify(c, &left, &right, lit_at)) {
				struct type_ref zl = fn_infer_zonk_partial(c, &left);
				struct type_ref zr = fn_infer_zonk_partial(c, &right);
				check_error(c, expr->line, expr->column,
				            "cannot apply operator '%s' to values of different types '%s' and '%s'",
				            op, type_ref_name(&zl), type_ref_name(&zr));
			}
			left = fn_infer_zonk_partial(c, &left);
			if (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
			    strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
				return primitive_type_ref(TYPE_BOOL);
			}
			if (infer_var_id(&left) >= 0 && int_expected) {
				fn_infer_unify(c, &left, int_expected, expr);
				left = fn_infer_zonk_partial(c, &left);
			}
			return left.primitive == TYPE_INT_LITERAL ? fn_infer_zonk_partial(c, &right) : left;
		}
		if (left.primitive == TYPE_STRUCT) {
			check_error(c, expr->line, expr->column,
			            "operator '%s' is not defined for type '%s'",
			            op, type_ref_name(&left));
		}
		if (right.primitive == TYPE_STRUCT) {
			check_error(c, expr->line, expr->column,
			            "operator '%s' is not defined for type '%s'",
			            op, type_ref_name(&right));
		}
		if (is_bitwise || is_shift) {
			/* The bitwise and shift operators apply only to integer types. */
			if (left.primitive != TYPE_UNKNOWN && left.primitive != TYPE_INT_LITERAL &&
			    !type_is_integer(&left)) {
				check_error(c, expr->line, expr->column,
				            "operator '%s' cannot be applied to a value of type '%s'",
				            op, type_ref_name(&left));
			}
			if (right.primitive != TYPE_UNKNOWN && right.primitive != TYPE_INT_LITERAL &&
			    !type_is_integer(&right)) {
				check_error(c, expr->line, expr->column,
				            "operator '%s' cannot be applied to a value of type '%s'",
				            op, type_ref_name(&right));
			}
		}
		if (is_bitwise) {
			if (type_is_integer(&left) && type_is_integer(&right) &&
			    !type_ref__equal(&left, &right)) {
				check_error(c, expr->line, expr->column,
				            "cannot apply operator '%s' to values of different types '%s' and '%s'",
				            op, type_ref_name(&left), type_ref_name(&right));
			}
			if (type_is_integer(&left)) {
				if (right.primitive == TYPE_INT_LITERAL) {
					resolve_int_literal_expr(rhs, left);
				}
				expr->binary_expression.has_op_type = true;
				expr->binary_expression.op_type = left;
				return left;
			}
			if (type_is_integer(&right)) {
				if (left.primitive == TYPE_INT_LITERAL) {
					resolve_int_literal_expr(lhs, right);
				}
				expr->binary_expression.has_op_type = true;
				expr->binary_expression.op_type = right;
				return right;
			}
			if (left.primitive == TYPE_STRING_LITERAL && right.primitive == TYPE_STRING_LITERAL) {
		return primitive_type_ref(TYPE_BOOL);
	}
	if ((left.primitive == TYPE_STRING_LITERAL && right.primitive == TYPE_C_STR) ||
	    (right.primitive == TYPE_STRING_LITERAL && left.primitive == TYPE_C_STR)) {
		return primitive_type_ref(TYPE_BOOL);
	}
	if (left.primitive == TYPE_INT_LITERAL && right.primitive == TYPE_INT_LITERAL) {
				struct type_ref resolved =
					int_expected ? *int_expected : primitive_type_ref(TYPE_I32);
				resolve_int_literal_expr(lhs, resolved);
				resolve_int_literal_expr(rhs, resolved);
				expr->binary_expression.has_op_type = true;
				expr->binary_expression.op_type = resolved;
				return primitive_type_ref(TYPE_INT_LITERAL);
			}
			return free_type();
		}
		if (is_shift) {
			if (type_is_integer(&left)) {
				expr->binary_expression.has_op_type = true;
				expr->binary_expression.op_type = left;
				return left;
			}
			if (left.primitive == TYPE_INT_LITERAL) {
				struct type_ref resolved =
					int_expected ? *int_expected : primitive_type_ref(TYPE_I32);
				resolve_int_literal_expr(lhs, resolved);
				expr->binary_expression.has_op_type = true;
				expr->binary_expression.op_type = resolved;
				return primitive_type_ref(TYPE_INT_LITERAL);
			}
			return free_type();
		}
		if (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
		    strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
			check_numeric_operands(c, expr, op, &left, &right);
			if (left.primitive == TYPE_INT_LITERAL && type_is_integer(&right)) {
				resolve_int_literal_expr(lhs, right);
			} else if (right.primitive == TYPE_INT_LITERAL && type_is_integer(&left)) {
				resolve_int_literal_expr(rhs, left);
			}
			return primitive_type_ref(TYPE_BOOL);
		}
		if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
			return primitive_type_ref(TYPE_BOOL);
		}
		check_numeric_operands(c, expr, op, &left, &right);
		/* Arithmetic has the type of its operands; an integer literal
		 * takes the type of the other operand. The backend wraps the
		 * result at the width of `op_type`. */
		if (left.primitive == TYPE_INT_LITERAL && right.primitive == TYPE_INT_LITERAL) {
			struct type_ref resolved =
				int_expected ? *int_expected : primitive_type_ref(TYPE_I32);
			expr->binary_expression.has_op_type = true;
			expr->binary_expression.op_type = resolved;
			return right;
		}
		if (left.primitive == TYPE_INT_LITERAL) {
			if (type_is_integer(&right)) {
				resolve_int_literal_expr(lhs, right);
				expr->binary_expression.has_op_type = true;
				expr->binary_expression.op_type = right;
			}
			return right;
		}
		if (right.primitive == TYPE_INT_LITERAL && type_is_integer(&left)) {
			resolve_int_literal_expr(rhs, left);
		}
		if (type_is_integer(&left)) {
			expr->binary_expression.has_op_type = true;
			expr->binary_expression.op_type = left;
		}
		/* check_numeric_operands() rejected operands of two types. */
		return left;
	}
	case EXPR_FIELD_ACCESS: {
		struct expression *obj = expr->field_access_expression.object;
		if (obj->type == EXPR_IDENT && !lookup_binding(c, obj->ident_expression.name)) {
			if (strcmp(obj->ident_expression.name, "C") == 0) {
				const char *cname = expr->field_access_expression.field_name;
				if (!c->func || !c->func->import_c) {
					check_error(c, expr->line, expr->column,
					            "C operations require 'import C'");
				}
				if (!c->c_env) {
					check_error(c, expr->line, expr->column,
					            "C symbol 'C.%s' requires importing a C header with 'import C \"<header>\"'",
					            cname);
				}
				const struct c_const_decl *cc = c_env__lookup_const(c->c_env, cname);
				if (cc) {
					expr->field_access_expression.is_c_value = true;
					if (cc->kind == C_CONST_INT) {
						expr->field_access_expression.c_value_type =
							(expected && type_is_integer(expected)) ? *expected : cc->type;
						return primitive_type_ref(TYPE_INT_LITERAL);
					}
					expr->field_access_expression.c_value_type = cc->type;
					return cc->type;
				}
				const struct c_var_decl *cv = c_env__lookup_var(c->c_env, cname);
				if (cv) {
					struct type_ref vty = cv->type;
					resolve_c_type_ref(c, &vty, expr->line, expr->column);
					check_type_ref(c, &vty, expr->line, expr->column);
					expr->field_access_expression.is_c_value = true;
					expr->field_access_expression.c_value_type = vty;
					return vty;
				}
				check_error(c, expr->line, expr->column, "unknown C symbol 'C.%s'", cname);
			}
			/* `Enum.Variant` constructs a unit variant of the enum. */
			struct type_decl *e = lookup_type(c, obj->ident_expression.name);
			if (e && !e->is_param && e->kind == TYPE_KIND_ENUM) {
				return check_enum_value(c, expr, obj->ident_expression.name,
				                        sizeof(obj->ident_expression.name),
				                        expr->field_access_expression.field_name,
				                        NULL, 0, expected);
			}
		}
		struct type_ref obj_type = check_expr(c, expr->field_access_expression.object);
		check_linear_temporary(c, expr->field_access_expression.object, &obj_type);
		if (c->fn_inf.active && type_has_infer_var(c, &obj_type)) {
			obj_type = fn_infer_zonk_partial(c, &obj_type);
			if (infer_var_id(&obj_type) >= 0) {
				int rvid = fn_infer_fresh(c, expr->field_access_expression.field_name,
				                          "field", false, false, expr->line, expr->column);
				struct type_ref res = infer_var_type_ref(rvid);
				struct infer_ob *ob = fn_infer_add_ob(c, OB_FIELD_ACCESS);
				ob->expr = expr;
				ob->recv_ty = obj_type;
				copy_str(ob->member, sizeof(ob->member),
				         expr->field_access_expression.field_name);
				ob->result_ty = res;
				if (expected && expected->primitive != TYPE_VOID &&
				    expected->primitive != TYPE_UNKNOWN) {
					fn_infer_unify(c, &res, expected, expr);
				}
				return res;
			}
			struct type_ref fty;
			if (lookup_open_struct_field(c, &obj_type,
			                             expr->field_access_expression.field_name, &fty)) {
				return fty;
			}
			char tbuf[MAX_TYPE_NAME];
			check_error(c, expr->line, expr->column,
			            "a value of type '%s' has no field '%s'",
			            display_type_name(tbuf, sizeof(tbuf), type_ref_name(&obj_type)),
			            expr->field_access_expression.field_name);
		}
		if (type_is_param(c, &obj_type)) {
			check_error(c, expr->line, expr->column,
			            "a value of type parameter '%s' has no fields", obj_type.struct_name);
		}
		if (obj_type.primitive == TYPE_STRUCT) {
			struct type_decl *ot = lookup_type(c, obj_type.struct_name);
			if (ot && ot->is_c_union && !c->import_unsafe) {
				check_error(c, expr->line, expr->column,
				            "accessing field '%s' of C union '%s' requires 'import unsafe'",
				            expr->field_access_expression.field_name, ot->name);
			}
			check_field_visible(c, ot, expr->field_access_expression.field_name,
			                    expr->line, expr->column);
		}
		struct field_decl *fd = lookup_struct_field(c, &obj_type,
		                                            expr->field_access_expression.field_name);
		if (fd && obj_type.primitive == TYPE_STRUCT) {
			struct type_decl *ot = lookup_type(c, obj_type.struct_name);
			if (ot && ot->is_c_type) {
				expr->field_access_expression.is_c_field = true;
				resolve_c_type_ref(c, &fd->type, expr->line, expr->column);
				check_type_ref(c, &fd->type, expr->line, expr->column);
			}
		}
		if (fd && type_is_linear(c, &fd->type)) {
			check_error(c, expr->line, expr->column,
			            "cannot access %s field '%s' by '.'; use match to destructure",
			            universe_name(type_universe(c, &fd->type)),
			            expr->field_access_expression.field_name);
		}
		if (fd) {
			return fd->type;
		}
		/* An enum has no fields, and neither does a primitive. The tag
		 * and payload of the generated C representation are not fields. */
		char tbuf[MAX_TYPE_NAME];
		check_error(c, expr->line, expr->column,
		            "a value of type '%s' has no field '%s'",
		            display_type_name(tbuf, sizeof(tbuf), type_ref_name(&obj_type)),
		            expr->field_access_expression.field_name);
	}
	case EXPR_CALL:
		if (c->in_const) {
			check_error(c, expr->line, expr->column,
			            "function and method calls are not allowed in const initializers");
		}
		return check_call(c, expr, expected);
	case EXPR_STRUCT_LITERAL:
		return check_struct_literal(c, expr, expected);
	case EXPR_ENUM_CONSTRUCTOR: {
		struct enum_constructor_expression *ctor = &expr->enum_constructor_expression;
		if (strcmp(ctor->enum_name, "C") == 0 && !lookup_binding(c, "C")) {
			if (!c->func || !c->func->import_c) {
				check_error(c, expr->line, expr->column, "C ABI types require 'import C'");
			}
			if (!c->c_env) {
				check_error(c, expr->line, expr->column,
				            "C type 'C.%s' requires importing a C header with 'import C \"<header>\"'",
				            ctor->variant_name);
			}
			struct type_ref ty = {0};
			ty.primitive = TYPE_STRUCT;
			snprintf(ty.struct_name, sizeof(ty.struct_name), "C.%s", ctor->variant_name);
			resolve_c_type_ref(c, &ty, expr->line, expr->column);
			struct type_decl *td = ty.primitive == TYPE_STRUCT ? lookup_type(c, ty.struct_name) : NULL;
			if (!td || !td->is_c_type) {
				check_error(c, expr->line, expr->column,
				            "'C.%s' is not a C struct", ctor->variant_name);
			}
			if (td->is_c_opaque) {
				check_error(c, expr->line, expr->column,
				            "cannot construct opaque C type '%s' with a struct literal", td->name);
			}
			if (td->is_c_union) {
				check_error(c, expr->line, expr->column,
				            "cannot construct C union '%s' with a struct literal; use '%s.zeroed()'",
				            td->name, td->name);
			}
			/* Canonicalize variant_name if constructed through a C typedef alias. */
			if (strncmp(td->name, "C.", 2) == 0) {
				snprintf(ctor->variant_name, sizeof(ctor->variant_name), "%s", td->name + 2);
			}
			for (int i = 0; i < ctor->nr_fields; i++) {
				struct field_decl *fd = find_field(&td->variants[0], ctor->fields[i].name);
				if (!fd) {
					check_error(c, ctor->fields[i].value->line, ctor->fields[i].value->column,
					            "'%s' has no field '%s'", td->name, ctor->fields[i].name);
				}
				resolve_c_type_ref(c, &fd->type, ctor->fields[i].value->line,
				                   ctor->fields[i].value->column);
				check_type_ref(c, &fd->type, ctor->fields[i].value->line,
				               ctor->fields[i].value->column);
			}
			check_field_inits(c, NULL, &td->variants[0], ctor->fields, ctor->nr_fields, td->name);
			return ty;
		}
		return check_enum_value(c, expr, ctor->enum_name, sizeof(ctor->enum_name),
		                        ctor->variant_name, ctor->fields, ctor->nr_fields, expected);
	}
	case EXPR_OLD: {
		bool saved_in_old = c->in_old;
		c->in_old = true;
		struct type_ref rt = check_expr_expecting(c, expr->old_expression.operand, expected);
		c->in_old = saved_in_old;
		return rt;
	}
	}
	return free_type();
}

static void check_contract_expr(struct checker *c, struct expression *expr, const char *kind)
{
	struct type_ref bool_ty = primitive_type_ref(TYPE_BOOL);
	bool saved_in_contract = c->in_contract;
	c->in_contract = true;
	c->nr_events = 0;
	struct type_ref rt = check_expr_expecting(c, expr, &bool_ty);
	c->in_contract = saved_in_contract;
	if (rt.primitive != TYPE_BOOL && rt.primitive != TYPE_UNKNOWN) {
		check_error(c, expr->line, expr->column,
		            "%s expression must have type 'bool', found '%s'",
		            kind, type_ref_name(&rt));
	}
}

static void check_struct_invariants(struct checker *c, struct type_decl *t,
                                    const char *self_name)
{
	if (t->nr_invariants == 0) {
		return;
	}
	push_scope(c);
	struct binding *b = add_binding(c, "self", struct_type_ref(self_name), false, 0, 0);
	b->is_borrow = true;
	for (int i = 0; i < t->nr_invariants; i++) {
		check_contract_expr(c, t->invariants[i], "invariant");
	}
	pop_scope(c);
}

static void check_function_contracts(struct checker *c, struct function_decl *func,
                                     const char *self_type_name)
{
	if (func->nr_requires == 0 && func->nr_ensures == 0) {
		return;
	}
	push_scope(c);
	if (func->has_self && self_type_name) {
		struct binding *b = add_binding(c, "self",
		                                struct_type_ref(self_type_name),
		                                false, 0, 0);
		b->is_borrow = true;
	} else if (func->has_self) {
		struct binding *b = add_binding(c, "self", free_type(), false, 0, 0);
		b->is_borrow = true;
	}
	for (int i = 0; i < func->nr_params; i++) {
		struct binding *b = add_binding(c, func->params[i].name, func->params[i].type,
		                                false,
		                                func->params[i].line, func->params[i].column);
		b->is_param = true;
		b->is_borrow = true;
	}
	for (int i = 0; i < func->nr_requires; i++) {
		check_contract_expr(c, func->requires[i], "requires");
	}
	if (func->nr_ensures > 0) {
		if (func->return_name[0]) {
			struct binding *rb = add_binding(c, func->return_name, func->return_type,
			                                 false, func->return_name_line,
			                                 func->return_name_column);
			rb->is_borrow = true;
			c->ensures_return_name = func->return_name;
		}
		for (int i = 0; i < func->nr_ensures; i++) {
			check_contract_expr(c, func->ensures[i], "ensures");
		}
		c->ensures_return_name = NULL;
	}
	pop_scope(c);
}

static void check_if(struct checker *c, struct if_statement *iff)
{
	struct type_ref cond_ty = check_expr(c, iff->condition);
	if (c->fn_inf.active && infer_var_id(&cond_ty) >= 0) {
		struct type_ref bty = primitive_type_ref(TYPE_BOOL);
		fn_infer_unify(c, &cond_ty, &bty, iff->condition);
	}

	struct snap pre;
	snap_take(c, &pre);

	push_scope(c);
	check_block(c, iff->then_body);
	bool then_terminates = body_terminates(iff->then_body);
	if (!then_terminates) {
		check_scope_exit(c);
	}
	struct snap post_then;
	snap_observe(&pre, &post_then);
	pop_scope(c);

	snap_restore(&pre);

	struct snap post_else;
	bool else_terminates = false;
	bool has_else = iff->else_body != NULL;
	if (has_else) {
		push_scope(c);
		check_block(c, iff->else_body);
		else_terminates = body_terminates(iff->else_body);
		if (!else_terminates) {
			check_scope_exit(c);
		}
		snap_observe(&pre, &post_else);
		pop_scope(c);
		snap_restore(&pre);
	} else {
		/* No else: the empty branch consumes nothing and never terminates. */
		post_else = pre;
	}

	for (int i = 0; i < pre.n; i++) {
		if (pre.entries[i].consumed) {
			continue;
		}
		struct binding *b = pre.entries[i].b;
		bool then_state = snap_lookup(&post_then, b, false);
		bool else_state = snap_lookup(&post_else, b, false);

		if (!then_terminates && !else_terminates && then_state != else_state) {
			const char *univ = universe_name(type_universe(c, &b->type));
			if (!has_else) {
				check_error(c, iff->condition->line, iff->condition->column,
				            "%s binding '%s' consumed inside if without else; the branch may not run",
				            univ, b->name);
			}
			check_error(c, iff->condition->line, iff->condition->column,
			            "%s binding '%s' consumed in only one branch of if/else",
			            univ, b->name);
		}

		bool final;
		if (!then_terminates && !else_terminates) {
			final = then_state;
		} else if (!then_terminates) {
			final = then_state;
		} else if (!else_terminates) {
			final = else_state;
		} else {
			continue; /* both branches terminate; no post-flow */
		}
		b->is_consumed = final;
	}
}

/*
 * Resolves a match pattern to the shape it destructures: the named variant
 * of an enum subject, or the single shape of a struct subject when the
 * pattern names the struct itself.
 */
static struct variant_decl *find_pattern_shape(struct type_decl *subject_decl, const char *name)
{
	if (!subject_decl) {
		return NULL;
	}
	if (subject_decl->kind == TYPE_KIND_STRUCT) {
		/* The pattern for an instantiation names the generic struct. */
		if (strcmp(subject_decl->name, name) == 0 ||
		    (subject_decl->generic && strcmp(subject_decl->generic->name, name) == 0)) {
			return &subject_decl->variants[0];
		}
		return NULL;
	}
	for (int i = 0; i < subject_decl->nr_variants; i++) {
		if (strcmp(subject_decl->variants[i].name, name) == 0) {
			return &subject_decl->variants[i];
		}
	}
	return NULL;
}

static bool arm_binds_field(const struct match_arm *arm, const char *field_name)
{
	for (int i = 0; i < arm->nr_bindings; i++) {
		if (strcmp(arm->bindings[i].field_name, field_name) == 0) {
			return true;
		}
	}
	return false;
}

static void check_match(struct checker *c, struct match_statement *m)
{
	struct type_ref st = check_expr(c, m->subject);
	if (type_is_linear(c, &st)) {
		consume_if_ident(c, m->subject);
	}

	bool open_subject = c->fn_inf.active && type_has_infer_var(c, &st);
	if (open_subject) {
		st = fn_infer_zonk_partial(c, &st);
		if (infer_var_id(&st) >= 0 && m->nr_arms == 1 &&
		    strcmp(m->arms[0].variant_name, "_") != 0) {
			/* Struct pattern on a bare `?k`: instantiate its params as fresh vars. */
			struct type_decl *g = lookup_generic_type_template(c, m->arms[0].variant_name);
			if (g && g->kind == TYPE_KIND_STRUCT) {
				char sname[MAX_TYPE_NAME];
				size_t len = (size_t)snprintf(sname, sizeof(sname), "%s<", g->name);
				for (int p = 0; p < g->nr_type_params; p++) {
					int vid = fn_infer_fresh(c, g->type_params[p].name, g->name,
					                         g->type_params[p].is_region, false,
					                         m->subject->line, m->subject->column);
					len += (size_t)snprintf(sname + len, sizeof(sname) - len, "%s?%d",
					                        p ? "," : "", vid);
				}
				snprintf(sname + len, sizeof(sname) - len, ">");
				struct type_ref pattern_ty = struct_type_ref(sname);
				fn_infer_unify(c, &st, &pattern_ty, m->subject);
				st = fn_infer_zonk_partial(c, &st);
			} else {
				struct type_decl *plain = lookup_type(c, m->arms[0].variant_name);
				if (plain && plain->kind == TYPE_KIND_STRUCT && plain->nr_type_params == 0) {
					struct type_ref pattern_ty = struct_type_ref(plain->name);
					fn_infer_unify(c, &st, &pattern_ty, m->subject);
					st = fn_infer_zonk_partial(c, &st);
					open_subject = false;
				}
			}
		}
		open_subject = type_has_infer_var(c, &st);
	}

	struct type_decl *subject_decl = NULL;
	if (!open_subject && st.primitive == TYPE_STRUCT) {
		subject_decl = lookup_type(c, st.struct_name);
	}
	if (subject_decl && subject_decl->is_param) {
		check_error(c, m->subject->line, m->subject->column,
		            "cannot match on a value of type parameter '%s'", subject_decl->name);
	}
	if (subject_decl && subject_decl->intrinsic[0]) {
		check_error(c, m->subject->line, m->subject->column,
		            "cannot match on opaque intrinsic type '%s'", subject_decl->name);
	}
	if (subject_decl && (subject_decl->is_c_opaque || subject_decl->is_c_union)) {
		check_error(c, m->subject->line, m->subject->column,
		            "cannot match on %s C type '%s'",
		            subject_decl->is_c_opaque ? "opaque" : "union", subject_decl->name);
	}
	if (!c->in_instance && struct_has_private_fields(subject_decl) &&
	    !same_module(c->path, subject_decl->path)) {
		check_error(c, m->subject->line, m->subject->column,
		            "cannot destructure struct '%s' outside its defining module because it has methods and its fields are private",
		            subject_decl->generic ? subject_decl->generic->name : subject_decl->name);
	}

	struct snap pre;
	snap_take(c, &pre);

	struct snap post[MAX_ARMS];
	bool terminates[MAX_ARMS] = {0};

	for (int i = 0; i < m->nr_arms; i++) {
		struct match_arm *arm = &m->arms[i];
		push_scope(c);

		if (strcmp(arm->variant_name, "_") == 0 && type_is_linear(c, &st)) {
			/* A wildcard arm would discard whatever it matched. */
			check_error(c, m->subject->line, m->subject->column,
			            "a wildcard arm cannot match a value of %s type '%s'; name every variant",
			            universe_name(type_universe(c, &st)), st.struct_name);
		}

		struct variant_decl open_v = {0};
		struct type_decl *open_tmpl = NULL;
		struct variant_decl *v = NULL;
		if (open_subject) {
			if (strcmp(arm->variant_name, "_") != 0 &&
			    lookup_open_variant(c, &st, arm->variant_name, &open_v, &open_tmpl)) {
				v = &open_v;
			}
		} else {
			v = find_pattern_shape(subject_decl, arm->variant_name);
		}
		if (!v && strcmp(arm->variant_name, "_") != 0) {
			if (open_subject && infer_var_id(&st) >= 0) {
				/* Bare unresolved enum subject: check arm body without bindings
				 * so constraints inside can still fire, or let finalize report. */
				check_block(c, arm->body);
				terminates[i] = body_terminates(arm->body);
				pop_scope(c);
				snap_restore(&pre);
				continue;
			}
			/* Without a shape the pattern binds nothing, and the arm
			 * body could not be checked against its bindings. */
			struct type_decl *diag_decl = open_subject ? open_tmpl : subject_decl;
			if (!diag_decl) {
				check_error(c, m->subject->line, m->subject->column,
				            "match subject is not an enum or struct type");
			}
			if (diag_decl->kind == TYPE_KIND_STRUCT) {
				check_error(c, m->subject->line, m->subject->column,
				            "match on struct '%s' takes exactly one arm, with pattern '%s { ... }'",
				            diag_decl->name, diag_decl->name);
			}
			check_error(c, m->subject->line, m->subject->column,
			            "unknown variant '%s' in match on enum '%s'",
			            arm->variant_name, diag_decl->name);
		}
		if (v && open_subject && open_tmpl && open_tmpl->kind == TYPE_KIND_STRUCT) {
			fn_infer_record_rewrite(c, RW_MATCH_STRUCT, arm, st);
		} else if (v && subject_decl && subject_decl->kind == TYPE_KIND_STRUCT) {
			/* From here on the pattern names the instantiation itself. */
			snprintf(arm->variant_name, sizeof(arm->variant_name), "%s", subject_decl->name);
		}
		if (v) {
			/* A field the pattern leaves unbound is discarded, which a
			 * Linear field does not allow. */
			for (int k = 0; k < v->nr_fields; k++) {
				if (type_is_linear(c, &v->fields[k].type) &&
				    !arm_binds_field(arm, v->fields[k].name)) {
					check_error(c, m->subject->line, m->subject->column,
					            "pattern '%s' ignores Linear field '%s'; bind it so it can be consumed",
					            arm->variant_name, v->fields[k].name);
				}
			}
		}
		if (v && arm->has_bindings) {
			for (int j = 0; j < arm->nr_bindings; j++) {
				const char *fname = arm->bindings[j].field_name;
				const char *bname = arm->bindings[j].binding_name[0]
				                        ? arm->bindings[j].binding_name
				                        : fname;
				bool bound = false;
				for (int k = 0; k < v->nr_fields; k++) {
					if (strcmp(v->fields[k].name, fname) == 0) {
						add_binding(c, bname, v->fields[k].type, false,
						            m->subject->line, m->subject->column);
						bound = true;
						break;
					}
				}
				struct type_decl *diag_decl = open_subject ? open_tmpl : subject_decl;
				if (!bound && diag_decl && diag_decl->kind == TYPE_KIND_STRUCT) {
					check_error(c, m->subject->line, m->subject->column,
					            "unknown field '%s' in struct '%s'",
					            fname, diag_decl->name);
				}
				if (!bound && v->nr_fields == 0) {
					check_error(c, m->subject->line, m->subject->column,
					            "unit variant '%s' of enum '%s' takes no pattern braces — write '%s' instead",
					            arm->variant_name, diag_decl ? diag_decl->name : "", arm->variant_name);
				}
				if (!bound) {
					check_error(c, m->subject->line, m->subject->column,
					            "unknown field '%s' in variant '%s' of enum '%s'",
					            fname, arm->variant_name, diag_decl ? diag_decl->name : "");
				}
			}
		}

		check_block(c, arm->body);
		terminates[i] = body_terminates(arm->body);
		if (!terminates[i]) {
			check_scope_exit(c);
		}
		snap_observe(&pre, &post[i]);
		pop_scope(c);
		snap_restore(&pre);
	}

	for (int i = 0; i < pre.n; i++) {
		if (pre.entries[i].consumed) {
			continue;
		}
		struct binding *b = pre.entries[i].b;
		int first = -1;
		bool first_state = false;
		for (int a = 0; a < m->nr_arms; a++) {
			if (terminates[a]) {
				continue;
			}
			bool s = snap_lookup(&post[a], b, false);
			if (first < 0) {
				first = a;
				first_state = s;
			} else if (s != first_state) {
				check_error(c, m->subject->line, m->subject->column,
				            "%s binding '%s' consumed inconsistently across match branches",
				            universe_name(type_universe(c, &b->type)), b->name);
			}
		}
		if (first >= 0) {
			b->is_consumed = first_state;
		}
	}
}

/*
 * A loop body runs zero or more times, so wherever control leaves it other
 * than by `return`, every moving binding from outside the loop must be in
 * the state it had on entry: consuming one would either happen twice or
 * leave it consumed on some paths and live on others.
 */
static void check_loop_state(struct checker *c, const struct snap *entry,
                             int line, int column, const char *where)
{
	if (c->fn_inf.active && c->fn_inf.nr_vars > 0) {
		return;
	}
	for (int i = 0; i < entry->n; i++) {
		struct binding *b = entry->entries[i].b;
		if (b->is_consumed != entry->entries[i].consumed) {
			check_error(c, line, column,
			            "%s binding '%s' is consumed in %s; a loop body may run zero or many times",
			            universe_name(type_universe(c, &b->type)), b->name, where);
		}
	}
}

/*
 * `break` and `continue` leave every scope between them and the loop body,
 * so none may hold a live Linear binding, and the outer bindings must be
 * as the loop found them.
 */
static void check_loop_exit(struct checker *c, struct statement *stmt)
{
	const char *keyword = stmt->type == STMT_BREAK ? "break" : "continue";
	if (!c->loop) {
		check_error(c, stmt->line, stmt->column, "'%s' outside of a loop", keyword);
	}
	for (struct scope *sc = c->scope; sc && sc != c->loop->outer; sc = sc->parent) {
		for (int i = 0; i < sc->nr_bindings; i++) {
			struct binding *b = &sc->bindings[i];
			if (b->is_borrow || b->is_consumed || !type_is_linear(c, &b->type)) {
				continue;
			}
			check_error(c, stmt->line, stmt->column,
			            "Linear binding '%s' is still live at %s; consume it first",
			            b->name, keyword);
		}
	}
	check_loop_state(c, c->loop->entry, stmt->line, stmt->column, "a loop body");
}

static void check_while(struct checker *c, struct statement *stmt)
{
	struct while_statement *w = &stmt->while_statement;

	struct snap entry;
	snap_take(c, &entry);

	/* The condition is evaluated before every iteration. */
	struct type_ref cond_ty = check_expr(c, w->condition);
	if (c->fn_inf.active && infer_var_id(&cond_ty) >= 0) {
		struct type_ref bty = primitive_type_ref(TYPE_BOOL);
		fn_infer_unify(c, &cond_ty, &bty, w->condition);
	}
	check_loop_state(c, &entry, w->condition->line, w->condition->column, "a loop condition");

	for (int i = 0; i < w->nr_invariants; i++) {
		check_contract_expr(c, w->invariants[i], "invariant");
	}

	struct loop loop = { .entry = &entry, .outer = c->scope, .parent = c->loop };
	c->loop = &loop;
	push_scope(c);
	check_block(c, w->body);
	if (!body_terminates(w->body)) {
		check_scope_exit(c);
		check_loop_state(c, &entry, stmt->line, stmt->column, "a loop body");
	}
	pop_scope(c);
	c->loop = loop.parent;

	/* Paths that consumed an outer binding ended in `return`; every path
	 * that reaches the code after the loop left the bindings as they were. */
	snap_restore(&entry);
}

/*
 * `with b: E1 + E2, ... { block }`: each `b` must be a handler for each `E`
 * listed after it. Inside the block the effects are available and the handler
 * bindings are inaccessible by name, so each handler has one user at a time.
 */
static void check_with(struct checker *c, struct with_statement *w)
{
	struct binding *bindings[MAX_EFFECTS];
	struct borrow_place borrow_places[MAX_EFFECTS];
	int nr_borrow_places = 0;

	for (int i = 0; i < w->nr_handlers; i++) {
		struct handler_binding *h = &w->handlers[i];

		struct effect_decl *effect = module__lookup_effect(c->mod, h->effect);
		if (!effect) {
			if (module__lookup_interface(c->mod, h->effect)) {
				check_error(c, h->line, h->column,
				            "'%s' is an interface, not an effect", h->effect);
			}
			if (module__lookup_const(c->mod, h->effect)) {
				check_error(c, h->line, h->column,
				            "'%s' is a const, not an effect", h->effect);
			}
			check_error(c, h->line, h->column, "unknown effect '%s'", h->effect);
		}
		check_effect_visible(c, effect, h->line, h->column);

		struct binding *b = lookup_binding(c, h->binding);
		if (strcmp(h->binding, "self") == 0) {
			check_error(c, h->line, h->column, "'self' cannot be used as a handler");
		}
		if (b && b->is_borrow) {
			check_error(c, h->line, h->column,
			            "borrowed binding '%s' cannot be used as a handler", h->binding);
		}
		if (!b) {
			if (module__lookup_const(c->mod, h->binding)) {
				check_error(c, h->line, h->column,
				            "const '%s' cannot be used as a handler; bind it to a local variable first",
				            h->binding);
			}
			check_error(c, h->line, h->column,
			            "unknown binding '%s' in 'with' statement; a handler must be a local binding or parameter",
			            h->binding);
		}
		if (b->handling > 0) {
			check_error(c, h->line, h->column,
			            "'%s' is in use as a handler and cannot be accessed inside the 'with' block",
			            h->binding);
		}
		if (b->borrow_mut > 0) {
			check_error(c, h->line, h->column,
			            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
			            h->binding);
		}
		if (binding_is_tracked(c, b) && b->is_consumed) {
			check_error(c, h->line, h->column, "use of moved value '%s'", h->binding);
		}

		if (c->fn_inf.active && type_has_infer_var(c, &b->type)) {
			/* Handler type still has open inference variables; Pass 2 verifies it. */
			bindings[i] = b;
			continue;
		}
		struct type_decl *t = b->type.primitive == TYPE_STRUCT
		                          ? lookup_type(c, b->type.struct_name) : NULL;
		if (!t) {
			check_error(c, h->line, h->column,
			            "'%s' cannot handle effect '%s': a handler must be a struct or enum value",
			            h->binding, effect->name);
		}

		char missing[512] = "";
		const char *mut_op = NULL;
		for (int j = 0; j < effect->nr_operations; j++) {
			struct function_decl *op = effect->operations[j];
			struct function_decl *m = type_decl__handler_method(t, op);
			if (!m) {
				size_t len = strlen(missing);
				snprintf(missing + len, sizeof(missing) - len, "%s'%s'",
				         len ? ", " : "", op->name);
			} else if (!c->in_instance && !same_module(c->path, t->path) && !m->exported) {
				check_error(c, h->line, h->column,
				            "type '%s' cannot handle effect '%s': method '%s.%s' is not exported from its defining module",
				            t->generic ? t->generic->name : t->name, effect->name,
				            t->generic ? t->generic->name : t->name, m->name);
			} else if (m->self_mut && !mut_op) {
				mut_op = op->name;
			}
		}
		if (missing[0]) {
			check_error(c, h->line, h->column,
			            "type '%s' is not a handler for effect '%s': no matching method for operation %s",
			            t->name, effect->name, missing);
		}
		if (mut_op && !b->is_var) {
			check_error(c, h->line, h->column,
			            "handler '%s' must be a 'var' binding: operation '%s.%s' is implemented by a 'Mut<Self>' method",
			            h->binding, effect->name, mut_op);
		}
		if (mut_op && b->borrow_shared > 0) {
			check_error(c, h->line, h->column,
			            "cannot use '%s' as a mutable handler while it is borrowed by 'with'",
			            h->binding);
		}
		bindings[i] = b;
	}

	/* Check regional borrow items: `r = &target` / `m = &!target`. */
	struct binding *borrow_roots[MAX_EFFECTS];
	for (int i = 0; i < w->nr_borrows; i++) {
		struct borrow_binding *bb = &w->borrows[i];
		struct expression *root_expr = bb->target;
		while (root_expr->type == EXPR_FIELD_ACCESS) {
			root_expr = root_expr->field_access_expression.object;
		}
		struct binding *root = root_expr->type == EXPR_IDENT
			? lookup_binding(c, root_expr->ident_expression.name) : NULL;
		if (!root) {
			check_error(c, bb->target->line, bb->target->column,
			            "unknown binding '%s' in 'with' borrow",
			            root_expr->type == EXPR_IDENT ? root_expr->ident_expression.name : "");
		}
		if (root->handling > 0) {
			check_error(c, bb->target->line, bb->target->column,
			            "'%s' is in use as a handler and cannot be accessed inside the 'with' block",
			            root->name);
		}
		if (root->borrow_mut > 0) {
			check_error(c, bb->target->line, bb->target->column,
			            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
			            root->name);
		}
		if (binding_is_tracked(c, root) && root->is_consumed) {
			check_error(c, bb->target->line, bb->target->column,
			            "use of moved value '%s'", root->name);
		}
		if (bb->is_mut) {
			if (root->borrow_shared > 0) {
				check_error(c, bb->target->line, bb->target->column,
				            "cannot mutably borrow '%s' while it is borrowed by 'with'",
				            root->name);
			}
			if (!root->is_var) {
				if (root->is_borrow) {
					if (strcmp(root->name, "self") == 0) {
						check_error(c, bb->target->line, bb->target->column,
						            "cannot mutably borrow immutable 'Ref<Self>' in 'with'");
					}
					check_error(c, bb->target->line, bb->target->column,
					            "cannot mutably borrow immutable borrow '%s' in 'with'",
					            root->name);
				}
				if (root->is_param) {
					check_error(c, bb->target->line, bb->target->column,
					            "cannot mutably borrow value parameter '%s' in 'with'",
					            root->name);
				}
				check_error(c, bb->target->line, bb->target->column,
				            "cannot mutably borrow let binding '%s' in 'with'",
				            root->name);
			}
		}
		for (int j = 0; j < w->nr_handlers; j++) {
			if (bindings[j] == root) {
				check_error(c, bb->target->line, bb->target->column,
				            "cannot both handle an effect with and borrow '%s' in the same 'with' statement",
				            root->name);
			}
		}
		struct borrow_place p = {0};
		if (extract_borrow_place(c, bb->target, &p)) {
			p.is_mut = bb->is_mut;
			for (int j = 0; j < nr_borrow_places; j++) {
				if ((p.is_mut || borrow_places[j].is_mut) &&
				    borrow_places_overlap(&p, &borrow_places[j])) {
					check_error(c, bb->target->line, bb->target->column,
					            "cannot borrow '%s' mutably while it is also borrowed in the same 'with' statement",
					            root->name);
				}
			}
			borrow_places[nr_borrow_places++] = p;
		}
		bb->type = check_borrow_expr_expecting(c, bb->target, NULL);
		borrow_roots[i] = root;
	}

	if (c->nr_handled + w->nr_handlers > MAX_HANDLED) {
		error("'with' statements nested too deeply");
	}
	for (int i = 0; i < w->nr_handlers; i++) {
		bindings[i]->handling++;
		c->handled[c->nr_handled++] = w->handlers[i].effect;
	}
	for (int i = 0; i < w->nr_borrows; i++) {
		if (w->borrows[i].is_mut) {
			borrow_roots[i]->borrow_mut++;
		} else {
			borrow_roots[i]->borrow_shared++;
		}
	}

	int saved_regions = c->nr_regions;
	push_scope(c);
	for (int i = 0; i < w->nr_borrows; i++) {
		struct borrow_binding *bb = &w->borrows[i];
		char canon[MAX_C_NAME_LEN];
		snprintf(canon, sizeof(canon), "%s__r%d", bb->name, c->next_region_id++);
		push_region(c, bb->name, canon, false);
		struct binding *rb = add_binding(c, bb->name, bb->type, bb->is_mut,
		                                 bb->line, bb->column);
		rb->is_borrow = true;
		snprintf(rb->region, sizeof(rb->region), "%s", canon);
	}
	check_block(c, w->body);
	if (!body_terminates(w->body)) {
		check_scope_exit(c);
	}
	pop_scope(c);
	c->nr_regions = saved_regions;

	for (int i = 0; i < w->nr_borrows; i++) {
		if (w->borrows[i].is_mut) {
			borrow_roots[i]->borrow_mut--;
		} else {
			borrow_roots[i]->borrow_shared--;
		}
	}
	for (int i = 0; i < w->nr_handlers; i++) {
		bindings[i]->handling--;
	}
	c->nr_handled -= w->nr_handlers;
}

static void check_not_effect_type(struct checker *c, const char *path,
                                  const struct type_ref *ty, int line, int column);
static void check_type_ref(struct checker *c, const struct type_ref *ty, int line, int column);

/*
 * `let name: T = init`: T must be a type, and the initializer must have it.
 * An integer literal takes the type T, if T is numeric and the value fits.
 */
static void check_annotation(struct checker *c, struct statement *stmt,
                             const struct type_ref *init_type)
{
	const struct type_ref *ann = &stmt->binding_statement.type;
	const char *keyword = stmt->type == STMT_VAR ? "var" : "let";
	const char *name = stmt->binding_statement.name;
	struct expression *init = stmt->binding_statement.initializer;

	check_not_effect_type(c, c->path, ann, stmt->line, stmt->column);
	if (ann->primitive == TYPE_STRUCT && !lookup_type(c, ann->struct_name)) {
		check_error(c, stmt->line, stmt->column,
		            "unknown type '%s' in the annotation of %s binding '%s'",
		            ann->struct_name, keyword, name);
	}

	if (init_type->primitive == TYPE_UNKNOWN) {
		return;
	}
	if (c->fn_inf.active && type_has_infer_var(c, init_type)) {
		if (!fn_infer_unify(c, ann, init_type, init)) {
			char abuf[MAX_TYPE_NAME];
			char ibuf[MAX_TYPE_NAME];
			struct type_ref zi = fn_infer_zonk_partial(c, init_type);
			check_error(c, init->line, init->column,
			            "%s binding '%s' is annotated '%s' but its initializer has type '%s'",
			            keyword, name,
			            display_type_name(abuf, sizeof(abuf), type_ref_name(ann)),
			            display_type_name(ibuf, sizeof(ibuf), type_ref_name(&zi)));
		}
		return;
	}

	if (init_type->primitive == TYPE_INT_LITERAL) {
		if (ann->primitive == TYPE_BOOL || ann->primitive == TYPE_C_BOOL ||
		    ann->primitive == TYPE_C_STR || ann->primitive == TYPE_STRUCT) {
			check_error(c, init->line, init->column,
			            "%s binding '%s' is annotated '%s' but its initializer is an integer",
			            keyword, name, type_ref_name(ann));
		}
		unsigned long long max;
		bool is_unsigned;
		if (!integer_type_range(ann->primitive, &max, &is_unsigned)) {
			return;
		}
		bool negated = init->type == EXPR_UNARY &&
		               strcmp(init->unary_expression.op, "-") == 0 &&
		               init->unary_expression.operand->type == EXPR_INTEGER;
		if (negated && is_unsigned) {
			check_error(c, init->line, init->column,
			            "%s binding '%s' is annotated '%s', which is unsigned, but its initializer is negative",
			            keyword, name, type_ref_name(ann));
		}
		if (negated && init->unary_expression.operand->integer_expression.value > max + 1) {
			check_error(c, init->line, init->column,
			            "integer literal -%llu does not fit '%s', the annotated type of %s binding '%s'",
			            init->unary_expression.operand->integer_expression.value,
			            type_ref_name(ann), keyword, name);
		}
		if (init->type == EXPR_INTEGER && init->integer_expression.value > max) {
			check_error(c, init->line, init->column,
			            "integer literal %llu does not fit '%s', the annotated type of %s binding '%s'",
			            init->integer_expression.value, type_ref_name(ann), keyword, name);
		}
		return;
	}
	if (init_type->primitive == TYPE_STRING_LITERAL) {
		if (ann->primitive == TYPE_C_STR) {
			return;
		}
		check_error(c, init->line, init->column,
		            "%s binding '%s' is annotated '%s' but its initializer is a string literal",
		            keyword, name, type_ref_name(ann));
	}

	if (!type_ref__equal(ann, init_type)) {
		char abuf[MAX_TYPE_NAME];
		char ibuf[MAX_TYPE_NAME];
		check_error(c, init->line, init->column,
		            "%s binding '%s' is annotated '%s' but its initializer has type '%s'",
		            keyword, name,
		            display_type_name(abuf, sizeof(abuf), type_ref_name(ann)),
		            display_type_name(ibuf, sizeof(ibuf), type_ref_name(init_type)));
	}
}

static void check_statement(struct checker *c, struct statement *stmt)
{
	c->line = stmt->line;
	c->column = stmt->column;
	/* No expression is being checked here, so nothing refers to the log. */
	c->nr_events = 0;
	switch (stmt->type) {
	case STMT_LET:
	case STMT_VAR: {
		bool annotated = stmt->binding_statement.has_type;
		if (annotated) {
			canonicalize_type_ref(c, &stmt->binding_statement.type);
			resolve_c_type_ref(c, &stmt->binding_statement.type, stmt->line, stmt->column);
			check_type_ref(c, &stmt->binding_statement.type, stmt->line, stmt->column);
			check_not_opaque_c_type(c, &stmt->binding_statement.type, "as a binding type",
			                        stmt->line, stmt->column);
		}
		struct type_ref rt = check_expr_expecting(c, stmt->binding_statement.initializer,
		                                          annotated ? &stmt->binding_statement.type : NULL);
		if (type_is_linear(c, &rt)) {
			consume_if_ident(c, stmt->binding_statement.initializer);
		}
		if (annotated) {
			check_annotation(c, stmt, &rt);
			rt = stmt->binding_statement.type;
		} else if (rt.primitive == TYPE_INT_LITERAL) {
			if (stmt->binding_statement.initializer->type == EXPR_FIELD_ACCESS &&
			    stmt->binding_statement.initializer->field_access_expression.is_c_value) {
				rt = stmt->binding_statement.initializer->field_access_expression.c_value_type;
			} else {
				/* An integer literal with no annotation is an i32. */
				rt = primitive_type_ref(TYPE_I32);
			}
		} else if (rt.primitive == TYPE_STRING_LITERAL && c->func && c->func->import_c) {
			rt = primitive_type_ref(TYPE_C_STR);
		} else if (c->fn_inf.active && type_has_infer_var(c, &rt)) {
			fn_infer_record_rewrite(c, RW_BINDING, stmt, rt);
		} else if (rt.primitive == TYPE_STRUCT && strchr(rt.struct_name, '<')) {
			/* Record the inferred instantiation, so the emitter need
			 * not work it out again. */
			stmt->binding_statement.has_type = true;
			stmt->binding_statement.type = rt;
		}
		check_not_opaque_c_type(c, &rt, "as a binding type", stmt->line, stmt->column);
		add_binding(c, stmt->binding_statement.name, rt, stmt->type == STMT_VAR,
		            stmt->line, stmt->column);
		break;
	}
	case STMT_ASSIGN: {
		struct expression *lhs = stmt->assign_statement.lhs;
		struct expression *root_expr = lhs;
		while (root_expr->type == EXPR_FIELD_ACCESS) {
			root_expr = root_expr->field_access_expression.object;
		}
		if (root_expr->type == EXPR_IDENT) {
			struct binding *root = lookup_binding(c, root_expr->ident_expression.name);
			if (!root) {
				struct const_decl *cd = module__lookup_const(c->mod, root_expr->ident_expression.name);
				if (cd) {
					check_error(c, lhs->line, lhs->column,
					            "cannot assign to const '%s'", cd->name);
				}
			}
			if (root && root->borrow_mut > 0) {
				check_error(c, lhs->line, lhs->column,
				            "'%s' is mutably borrowed by 'with' and cannot be accessed inside the block",
				            root->name);
			}
			if (root && root->borrow_shared > 0) {
				check_error(c, lhs->line, lhs->column,
				            "cannot mutate '%s' while it is borrowed by 'with'",
				            root->name);
			}
			if (root && !root->is_var && root->is_borrow && strcmp(root->name, "self") != 0) {
				check_error(c, lhs->line, lhs->column,
				            "cannot assign through immutable borrow '%s'", root->name);
			}
		}
		if (lhs->type == EXPR_IDENT) {
			struct binding *b = lookup_binding(c, lhs->ident_expression.name);
			if (b && type_is_linear(c, &b->type)) {
				check_error(c, lhs->line, lhs->column,
				            "cannot assign to %s binding",
				            universe_name(type_universe(c, &b->type)));
			}
		}
		struct type_ref lt = check_expr(c, lhs);
		const struct type_ref *lhs_expected =
			(lt.primitive != TYPE_UNKNOWN && lt.primitive != TYPE_VOID) ? &lt : NULL;
		struct type_ref rt = check_expr_expecting(c, stmt->assign_statement.rhs, lhs_expected);
		check_param_slot(c, &lt, &rt, stmt->assign_statement.rhs);
		if (type_is_linear(c, &rt)) {
			consume_if_ident(c, stmt->assign_statement.rhs);
		}
		break;
	}
	case STMT_RETURN: {
		/* A function without a return type has a bare `return`. */
		if (stmt->return_statement.expr) {
			const struct type_ref *declared = &c->func->return_type;
			struct type_ref rt = check_expr_expecting(
				c, stmt->return_statement.expr,
				declared->primitive == TYPE_VOID ? NULL : declared);
			if (type_is_linear(c, &rt)) {
				consume_if_ident(c, stmt->return_statement.expr);
			}
			check_param_slot(c, declared, &rt, stmt->return_statement.expr);
		}
		check_return(c, stmt);
		break;
	}
	case STMT_EXPRESSION: {
		struct expression *e = stmt->expression_statement.expr;
		struct type_ref t = check_expr_any(c, e);
		if (!(c->fn_inf.active && c->fn_inf.nr_vars > 0) && type_is_linear(c, &t)) {
			check_error(c, e->line, e->column,
			            "Linear value discarded by expression statement");
		}
		break;
	}
	case STMT_IF:
		check_if(c, &stmt->if_statement);
		break;
	case STMT_MATCH:
		check_match(c, &stmt->match_statement);
		break;
	case STMT_WHILE:
		check_while(c, stmt);
		break;
	case STMT_BREAK:
	case STMT_CONTINUE:
		check_loop_exit(c, stmt);
		break;
	case STMT_WITH:
		check_with(c, &stmt->with_statement);
		break;
	}
}

static void check_block(struct checker *c, struct statement *stmt)
{
	while (stmt) {
		check_statement(c, stmt);
		stmt = stmt->next;
	}
}

/*
 * A type reference must name a type. Naming an instantiation creates it; a
 * generic type without type arguments is not a type.
 */
static void check_type_regions_in_scope(struct checker *c, const char *name,
                                        int line, int column)
{
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(name, base, args, &nr_args)) {
		return;
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g) {
		return;
	}
	for (int i = 0; i < nr_args && i < g->nr_type_params; i++) {
		if (g->type_params[i].is_region) {
			if (!lookup_region(c, args[i], NULL, 0, NULL)) {
				char rbuf[MAX_TYPE_NAME];
				char tbuf[MAX_TYPE_NAME];
				check_error(c, line, column,
				            "unknown region '%s' in the type arguments of '%s'",
				            display_type_name(rbuf, sizeof(rbuf), args[i]),
				            display_type_name(tbuf, sizeof(tbuf), name));
			}
		} else {
			check_type_regions_in_scope(c, args[i], line, column);
		}
	}
}

static void check_type_ref(struct checker *c, const struct type_ref *ty, int line, int column)
{
	if (ty->primitive != TYPE_STRUCT) {
		return;
	}
	c->line = line;
	c->column = column;
	check_not_effect_type(c, c->path, ty, line, column);
	struct type_decl *t = lookup_type(c, ty->struct_name);
	if (!t && strchr(ty->struct_name, '<')) {
		char base[MAX_TYPE_NAME];
		snprintf(base, sizeof(base), "%.*s", (int)strcspn(ty->struct_name, "<"), ty->struct_name);
		check_error(c, line, column, "unknown type '%s' in '%s'", base, ty->struct_name);
	}
	if (t && t->nr_type_params > 0) {
		check_error(c, line, column, "generic type '%s' needs type arguments, as in '%s<...>'",
		            t->name, t->name);
	}
	check_type_visible(c, t, line, column);
	if (!c->in_instance && strchr(ty->struct_name, '<')) {
		check_type_regions_in_scope(c, ty->struct_name, line, column);
	}
	if (!c->in_instance && t && t->generic) {
		for (int i = 0; i < t->nr_type_args && i < t->generic->nr_type_params; i++) {
			if (t->generic->type_params[i].is_region) {
				continue;
			}
			struct type_decl *arg_decl = t->type_args[i].primitive == TYPE_STRUCT
			                                 ? lookup_type(c, t->type_args[i].struct_name) : NULL;
			check_interface_bounds(c, type_ref_name(&t->type_args[i]), &t->type_args[i],
			                       arg_decl, &t->generic->type_params[i], t->generic->name);
		}
	}
}

static void check_function(struct checker *c, struct function_decl *func,
                           const char *self_type_name)
{
	c->path = func->path[0] ? func->path : c->mod->path;
	c->import_unsafe = func->import_unsafe;
	c->c_env = func->c_env;
	bool skip_opaque_check = c->in_instance && func->intrinsic[0] != '\0';
	c->next_region_id = 0;
	int saved_regions = c->nr_regions;
	const void *saved_tscope = c->tscope;
	if (self_type_name && func->nr_type_params > 0) {
		if (!c->tscope) {
			c->tscope = func;
		}
		for (int i = 0; i < func->nr_type_params; i++) {
			if (func->type_params[i].is_region) {
				push_region(c, func->type_params[i].name,
				            func->type_params[i].name, true);
			}
		}
	}
	char self_reg_canon[MAX_IDENT_LEN] = "";
	if (func->self_region[0]) {
		if (!lookup_region(c, func->self_region, self_reg_canon,
		                   sizeof(self_reg_canon), NULL)) {
			check_error(c, func->line, func->column,
			            "unknown region '%s' on receiver of '%s'",
			            func->self_region, func->name);
		}
	}
	char param_reg_canon[MAX_ARGS][MAX_IDENT_LEN];
	for (int i = 0; i < func->nr_params; i++) {
		param_reg_canon[i][0] = '\0';
		if (func->params[i].region[0]) {
			if (!lookup_region(c, func->params[i].region, param_reg_canon[i],
			                   sizeof(param_reg_canon[i]), NULL)) {
				check_error(c, func->params[i].line, func->params[i].column,
				            "unknown region '%s' on parameter '%s' of '%s'",
				            func->params[i].region, func->params[i].name, func->name);
			}
		}
		resolve_c_type_ref(c, &func->params[i].type, func->params[i].line, func->params[i].column);
		check_type_ref(c, &func->params[i].type, func->params[i].line, func->params[i].column);
		if (!skip_opaque_check) {
			check_not_opaque_c_type(c, &func->params[i].type, "as a parameter type",
			                        func->params[i].line, func->params[i].column);
		}
	}
	resolve_c_type_ref(c, &func->return_type, func->line, func->column);
	check_type_ref(c, &func->return_type, func->line, func->column);
	if (!skip_opaque_check) {
		check_not_opaque_c_type(c, &func->return_type, "as a return type",
		                        func->line, func->column);
	}
	c->func = func;
	c->is_main = !self_type_name && strcmp(func->name, "main") == 0;
	c->loop = NULL;
	c->nr_handled = 0;
	for (int i = 0; i < func->nr_effects; i++) {
		struct effect_ref *ref = &func->effects[i];
		c->effect_used[i] = false;
		struct effect_decl *eff = module__lookup_effect(c->mod, ref->name);
		if (!eff) {
			if (module__lookup_interface(c->mod, ref->name)) {
				check_error(c, ref->line, ref->column,
				            "'%s' is an interface, not an effect", ref->name);
			}
			check_error(c, ref->line, ref->column, "unknown effect '%s'", ref->name);
		}
		check_effect_visible(c, eff, ref->line, ref->column);
	}
	check_function_contracts(c, func, self_type_name);
	if (func->intrinsic[0]) {
		if (c->mod->freestanding &&
		    (strncmp(func->intrinsic, "host_fs_", 8) == 0 ||
		     strncmp(func->intrinsic, "host_process_", 13) == 0)) {
			check_error(c, func->line, func->column,
			            "hosted intrinsic '%s' is not available in --freestanding mode",
			            func->intrinsic);
		}
		c->nr_regions = saved_regions;
		c->tscope = saved_tscope;
		return;
	}
	int regions_after_header = c->nr_regions;
	fn_infer_init(&c->fn_inf);
	c->fn_inf.active = true;

	push_scope(c);
	if (func->has_self && self_type_name) {
		struct binding *b = add_binding(c, "self",
		                                struct_type_ref(self_type_name),
		                                func->self_mut, 0, 0);
		b->is_borrow = true;
		snprintf(b->region, sizeof(b->region), "%s", self_reg_canon);
	}
	for (int i = 0; i < func->nr_params; i++) {
		bool is_mut_borrow = func->params[i].is_borrow && func->params[i].is_mut;
		struct binding *b = add_binding(c, func->params[i].name, func->params[i].type,
		                                is_mut_borrow,
		                                func->params[i].line, func->params[i].column);
		b->is_param = true;
		b->is_borrow = func->params[i].is_borrow;
		copy_str(b->region, sizeof(b->region), param_reg_canon[i]);
	}
	check_block(c, func->body);
	bool had_open_vars = (c->fn_inf.nr_vars > 0);
	if (!had_open_vars) {
		if (func->return_type.primitive != TYPE_VOID && body_falls_through(func->body)) {
			check_error(c, func->line, func->column,
			            "function '%s' can reach the end of its body without returning a value of type '%s'",
			            func->name, type_ref_name(&func->return_type));
		}
		if (!body_terminates(func->body)) {
			check_scope_exit(c);
		}
		pop_scope(c);
		fn_infer_free(&c->fn_inf);
	} else {
		pop_scope(c);
		fn_infer_finalize(c);
		fn_infer_free(&c->fn_inf);

		/* Pass 2: exact concrete check on the now-fully-typed AST. */
		c->next_region_id = 0;
		c->nr_regions = regions_after_header;
		c->loop = NULL;
		c->nr_handled = 0;
		c->nr_events = 0;
		for (int i = 0; i < func->nr_effects; i++) {
			c->effect_used[i] = false;
		}
		push_scope(c);
		if (func->has_self && self_type_name) {
			struct binding *b = add_binding(c, "self",
			                                struct_type_ref(self_type_name),
			                                func->self_mut, 0, 0);
			b->is_borrow = true;
			snprintf(b->region, sizeof(b->region), "%s", self_reg_canon);
		}
		for (int i = 0; i < func->nr_params; i++) {
			bool is_mut_borrow = func->params[i].is_borrow && func->params[i].is_mut;
			struct binding *b = add_binding(c, func->params[i].name, func->params[i].type,
			                                is_mut_borrow,
			                                func->params[i].line, func->params[i].column);
			b->is_param = true;
			b->is_borrow = func->params[i].is_borrow;
			copy_str(b->region, sizeof(b->region), param_reg_canon[i]);
		}
		check_block(c, func->body);
		if (func->return_type.primitive != TYPE_VOID && body_falls_through(func->body)) {
			check_error(c, func->line, func->column,
			            "function '%s' can reach the end of its body without returning a value of type '%s'",
			            func->name, type_ref_name(&func->return_type));
		}
		if (!body_terminates(func->body)) {
			check_scope_exit(c);
		}
		pop_scope(c);
	}
	c->nr_regions = saved_regions;
	c->tscope = saved_tscope;

	/* An effect clause is exact: it may not name an effect no call requires.
	 * Concrete instantiations are exempt because an interface method's effect
	 * clause is an upper bound and a concrete implementation may use fewer effects. */
	if (!c->in_instance) {
		for (int i = 0; i < func->nr_effects; i++) {
			struct effect_ref *ref = &func->effects[i];
			if (!c->effect_used[i]) {
				check_error(c, ref->line, ref->column,
				            "effect '%s' is named in the effect clause of '%s' but never used; remove it",
				            ref->name, func->name);
			}
		}
	}
}

/* Neither an effect, an interface, nor a region is a type. */
static void check_not_effect_type(struct checker *c, const char *path,
                                  const struct type_ref *ty, int line, int column)
{
	if (ty->primitive != TYPE_STRUCT) {
		return;
	}
	const char *kind = NULL;
	if (module__lookup_effect(c->mod, ty->struct_name)) {
		kind = "effect";
	} else if (module__lookup_interface(c->mod, ty->struct_name)) {
		kind = "interface";
	} else if (module__lookup_const(c->mod, ty->struct_name)) {
		kind = "const";
	} else if (strcmp(ty->struct_name, "Region") == 0 ||
	           lookup_region(c, ty->struct_name, NULL, 0, NULL)) {
		kind = "region";
	}
	if (kind) {
		if (line == 0) {
			/* Field declarations carry no source position. */
			error("%s: error: %s '%s' is not a type",
			      path[0] ? path : c->mod->path, kind, ty->struct_name);
		}
		error("%s:%d:%d: error: %s '%s' is not a type",
		      path[0] ? path : c->mod->path, line, column, kind, ty->struct_name);
	}
}

static void check_signature_types(struct checker *c, const char *path, struct function_decl *f)
{
	for (int i = 0; i < f->nr_params; i++) {
		check_not_effect_type(c, path, &f->params[i].type,
		                      f->params[i].line, f->params[i].column);
	}
	check_not_effect_type(c, path, &f->return_type, f->line, f->column);
}

/* Effects share a namespace with types. */
static void check_effect_decls(struct checker *c)
{
	for (int i = 0; i < c->mod->nr_effects; i++) {
		struct effect_decl *e = c->mod->effects[i];
		const char *path = e->path[0] ? e->path : c->mod->path;
		if (lookup_type(c, e->name)) {
			error("%s:%d:%d: error: effect '%s' has the same name as a type",
			      path, e->line, e->column, e->name);
		}
		for (int j = 0; j < e->nr_operations; j++) {
			struct function_decl *op = e->operations[j];
			int saved_regions = c->nr_regions;
			const void *saved_tscope = c->tscope;
			if (op->nr_type_params > 0) {
				c->tscope = op;
				for (int k = 0; k < op->nr_type_params; k++) {
					push_region(c, op->type_params[k].name,
					            op->type_params[k].name, true);
				}
			}
			check_signature_types(c, e->path, op);
			c->nr_regions = saved_regions;
			c->tscope = saved_tscope;
		}
	}
	for (int i = 0; i < c->mod->nr_functions; i++) {
		if (c->mod->functions[i]->intrinsic[0]) {
			continue;
		}
		check_signature_types(c, c->mod->functions[i]->path, c->mod->functions[i]);
	}
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (t->intrinsic[0]) {
			continue;
		}
		for (int v = 0; v < t->nr_variants; v++) {
			for (int f = 0; f < t->variants[v].nr_fields; f++) {
				check_not_effect_type(c, t->path, &t->variants[v].fields[f].type, 0, 0);
			}
		}
		for (int j = 0; j < t->nr_methods; j++) {
			check_signature_types(c, t->path, t->methods[j]);
		}
	}
}

/* Interfaces share a namespace with types and effects. */
static void check_interface_decls(struct checker *c)
{
	for (int i = 0; i < c->mod->nr_interfaces; i++) {
		struct interface_decl *iface = c->mod->interfaces[i];
		const char *path = iface->path[0] ? iface->path : c->mod->path;
		if (lookup_type(c, iface->name)) {
			error("%s:%d:%d: error: interface '%s' has the same name as a type",
			      path, iface->line, iface->column, iface->name);
		}
		if (module__lookup_effect(c->mod, iface->name)) {
			error("%s:%d:%d: error: interface '%s' has the same name as an effect",
			      path, iface->line, iface->column, iface->name);
		}
		for (int j = 0; j < iface->nr_methods; j++) {
			struct function_decl *m = iface->methods[j];
			check_signature_types(c, iface->path, m);
			for (int k = 0; k < m->nr_effects; k++) {
				struct effect_ref *ref = &m->effects[k];
				struct effect_decl *eff = module__lookup_effect(c->mod, ref->name);
				if (!eff) {
					if (module__lookup_interface(c->mod, ref->name)) {
						error("%s:%d:%d: error: '%s' is an interface, not an effect",
						      path, ref->line, ref->column, ref->name);
					}
					error("%s:%d:%d: error: unknown effect '%s'",
					      path, ref->line, ref->column, ref->name);
				}
				c->path = path;
				check_effect_visible(c, eff, ref->line, ref->column);
			}
		}
	}
}

/*
 * Viral universe propagation: a struct or enum takes the strictest
 * universe among its fields. An explicit annotation that is weaker than a
 * field's universe is a compile error; implicit (unannotated) types are
 * promoted silently. Iterates to a fixed point so a chain of containment
 * converges in one call.
 */
static void finalize_universes(struct checker *c)
{
	bool changed = true;
	while (changed) {
		changed = false;
		for (int i = 0; i < c->mod->nr_types; i++) {
			struct type_decl *t = c->mod->types[i];
			/* A generic type has no universe of its own: each
			 * instantiation has one. Naming one in a field creates it,
			 * so the list may grow as this loop runs. */
			if (t->nr_type_params > 0 || t->scope) {
				continue;
			}
			c->path = t->path[0] ? t->path : c->mod->path;
			c->import_unsafe = t->import_unsafe;
			c->c_env = t->c_env;
			c->line = t->line;
			c->column = t->column;
			enum universe strictest = strictest_field_universe(c, t);
			if (strictest <= t->universe) {
				continue;
			}
			/* An annotation on a generic type is checked once, against
			 * the bounds of its type parameters; see check_generic_type. */
			if (t->universe_explicit && !t->generic) {
				error("%s: error: type '%s' has %s field; cannot annotate as %s",
				      t->path[0] ? t->path : c->mod->path, t->name,
				      universe_noun(strictest), universe_name(t->universe));
			}
			t->universe = strictest;
			changed = true;
		}
	}
}

/*
 * A type parameter is a type name, so it may not hide a declared type or
 * effect. All modules share one namespace.
 */
static void check_type_params(struct checker *c, const struct type_param *params, int n)
{
	for (int i = 0; i < n; i++) {
		const struct type_param *p = &params[i];
		if (module__lookup_effect(c->mod, p->name)) {
			check_error(c, p->line, p->column, "type parameter '%s' has the name of an effect",
			            p->name);
		}
		if (module__lookup_interface(c->mod, p->name)) {
			check_error(c, p->line, p->column, "type parameter '%s' has the name of an interface",
			            p->name);
		}
		if (module__lookup_const(c->mod, p->name)) {
			check_error(c, p->line, p->column, "type parameter '%s' has the name of a const",
			            p->name);
		}
		for (int j = 0; j < c->mod->nr_types; j++) {
			struct type_decl *t = c->mod->types[j];
			if (!t->scope && strcmp(t->name, p->name) == 0) {
				check_error(c, p->line, p->column, "type parameter '%s' has the name of a type",
				            p->name);
			}
		}
		for (int k = 0; k < p->nr_interfaces; k++) {
			const char *bname = p->interfaces[k];
			struct interface_decl *iface = module__lookup_interface(c->mod, bname);
			if (iface) {
				check_interface_visible(c, iface, p->interface_lines[k],
				                        p->interface_columns[k]);
				continue;
			}
			if (module__lookup_effect(c->mod, bname)) {
				check_error(c, p->interface_lines[k], p->interface_columns[k],
				            "effect '%s' is not an interface; only 'Free' and interfaces may bound a type parameter",
				            bname);
			}
			for (int j = 0; j < c->mod->nr_types; j++) {
				struct type_decl *t = c->mod->types[j];
				if (!t->scope && strcmp(t->name, bname) == 0) {
					check_error(c, p->interface_lines[k], p->interface_columns[k],
					            "type '%s' is not an interface; only 'Free' and interfaces may bound a type parameter",
					            bname);
				}
			}
			check_error(c, p->interface_lines[k], p->interface_columns[k],
			            "unknown interface '%s' in bound of type parameter '%s'",
			            bname, p->name);
		}
	}
}

/*
 * A generic declaration is checked once, with each type parameter standing
 * for an unknown type of the universe of its bound. While it is checked,
 * its type parameters are types.
 */
static int enter_generic(struct checker *c, const void *decl, const char *path,
                         const struct type_param *params, int n)
{
	int saved_regions = c->nr_regions;
	c->tscope = decl;
	for (int i = 0; i < n; i++) {
		if (params[i].is_region) {
			push_region(c, params[i].name, params[i].name, true);
			continue;
		}
		struct type_decl *t = type_decl__new();
		snprintf(t->name, sizeof(t->name), "%s", params[i].name);
		snprintf(t->path, sizeof(t->path), "%s", path);
		t->kind = TYPE_KIND_STRUCT;
		t->is_param = true;
		t->universe = params[i].bound;
		t->universe_explicit = true;
		t->nr_interfaces = params[i].nr_interfaces;
		for (int k = 0; k < params[i].nr_interfaces; k++) {
			snprintf(t->interfaces[k], sizeof(t->interfaces[k]), "%s",
			         params[i].interfaces[k]);
		}
		t->scope = decl;
		module__add_type(c->mod, t);
	}
	return saved_regions;
}

static void check_synthesized_eq(struct checker *c, struct type_decl *t)
{
	if (!t->derives_eq) {
		return;
	}
	for (int v = 0; v < t->nr_variants; v++) {
		struct variant_decl *var = &t->variants[v];
		for (int f = 0; f < var->nr_fields; f++) {
			struct field_decl *fd = &var->fields[f];
			if (!type_implements_eq(c, &fd->type)) {
				int line = fd->line ? fd->line : t->derives_eq_line;
				int col = fd->column ? fd->column : t->derives_eq_column;
				if (type_is_param(c, &fd->type)) {
					check_error(c, line, col,
					            "cannot synthesize 'Eq' for '%s': field '%s' of type parameter '%s' does not implement 'Eq'; add an 'Eq' bound to '%s'",
					            t->name, fd->name, fd->type.struct_name,
					            fd->type.struct_name);
				}
				check_error(c, line, col,
				            "cannot synthesize 'Eq' for '%s': field '%s' of type '%s' does not implement 'Eq'",
				            t->name, fd->name, type_ref_name(&fd->type));
			}
		}
	}
}

/*
 * Verifies every interface and effect declared in `t`'s `:` conformance
 * clause against `target` (`t` itself for concrete types, or its identity
 * instantiation `Base<T...>` for generic declarations).
 */
static void check_declared_conformances(struct checker *c, struct type_decl *t,
                                        struct type_decl *target)
{
	for (int i = 0; i < t->nr_interfaces; i++) {
		const char *iname = t->interfaces[i];
		int line = t->interface_lines[i];
		int col = t->interface_columns[i];
		struct interface_decl *iface = module__lookup_interface(c->mod, iname);
		if (iface) {
			check_interface_visible(c, iface, line, col);
			char missing[512] = "";
			for (int j = 0; j < iface->nr_methods; j++) {
				struct function_decl *im = iface->methods[j];
				if (!type_decl__interface_method(target, im)) {
					size_t len = strlen(missing);
					snprintf(missing + len, sizeof(missing) - len, "%s'%s'",
					         len ? ", " : "", im->name);
				}
			}
			if (missing[0]) {
				check_error(c, line, col,
				            "type '%s' does not implement interface '%s': no matching method for %s",
				            t->name, iface->name, missing);
			}
			continue;
		}
		struct effect_decl *effect = module__lookup_effect(c->mod, iname);
		if (effect) {
			check_effect_visible(c, effect, line, col);
			char missing[512] = "";
			for (int j = 0; j < effect->nr_operations; j++) {
				struct function_decl *op = effect->operations[j];
				if (!type_decl__handler_method(target, op)) {
					size_t len = strlen(missing);
					snprintf(missing + len, sizeof(missing) - len, "%s'%s'",
					         len ? ", " : "", op->name);
				}
			}
			if (missing[0]) {
				check_error(c, line, col,
				            "type '%s' is not a handler for effect '%s': no matching method for operation %s",
				            t->name, effect->name, missing);
			}
			continue;
		}
		for (int j = 0; j < c->mod->nr_types; j++) {
			struct type_decl *other = c->mod->types[j];
			if (!other->scope && strcmp(other->name, iname) == 0) {
				check_error(c, line, col,
				            "type '%s' is not an interface or effect", iname);
			}
		}
		check_error(c, line, col,
		            "unknown interface or effect '%s' in declaration of '%s'",
		            iname, t->name);
	}
}

static void check_generic_type(struct checker *c, struct type_decl *t)
{
	c->path = t->path[0] ? t->path : c->mod->path;
	c->import_unsafe = t->import_unsafe;
	c->c_env = t->c_env;
	int saved_regions = enter_generic(c, t, t->path, t->type_params, t->nr_type_params);

	for (int v = 0; v < t->nr_variants; v++) {
		for (int f = 0; f < t->variants[v].nr_fields; f++) {
			struct field_decl *fd = &t->variants[v].fields[f];
			resolve_c_type_ref(c, &fd->type, fd->line, fd->column);
			check_type_ref(c, &fd->type, fd->line, fd->column);
			check_not_opaque_c_type(c, &fd->type, "as a field type", fd->line, fd->column);
		}
	}
	check_synthesized_eq(c, t);
	/* The annotation has to hold for every instantiation, so a field
	 * whose type is a type parameter counts at the universe of its bound. */
	enum universe strictest = strictest_field_universe(c, t);
	if (t->universe_explicit && strictest > t->universe) {
		check_error(c, t->line, t->column,
		            "type '%s' has %s field; cannot annotate as %s; bound its type parameters, as in '<T: %s>'",
		            t->name, universe_noun(strictest), universe_name(t->universe),
		            universe_name(t->universe));
	}

	/* Inside the declaration, `self` has the type applied to its own
	 * type parameters. */
	char self_name[MAX_TYPE_NAME];
	generic_identity(self_name, sizeof(self_name), t->name, t->type_params, t->nr_type_params);
	c->line = t->line;
	c->column = t->column;
	struct type_decl *self_inst = lookup_type(c, self_name);
	if (self_inst) {
		check_declared_conformances(c, t, self_inst);
	}
	check_struct_invariants(c, t, self_name);
	for (int j = 0; j < t->nr_methods; j++) {
		check_function(c, t->methods[j], self_name);
	}
	c->nr_regions = saved_regions;
	c->tscope = NULL;
}

static void check_generic_function(struct checker *c, struct function_decl *f)
{
	c->path = f->path[0] ? f->path : c->mod->path;
	c->import_unsafe = f->import_unsafe;
	c->c_env = f->c_env;
	for (int i = 0; i < f->nr_type_params; i++) {
		const struct type_param *p = &f->type_params[i];
		bool used = f->return_type.primitive == TYPE_STRUCT &&
		            type_name__mentions(f->return_type.struct_name, p->name);
		for (int j = 0; j < f->nr_params && !used; j++) {
			used = (f->params[j].type.primitive == TYPE_STRUCT &&
			        type_name__mentions(f->params[j].type.struct_name, p->name)) ||
			       (f->params[j].region[0] && strcmp(f->params[j].region, p->name) == 0);
		}
		if (!used) {
			check_error(c, p->line, p->column,
			            "type parameter '%s' of '%s' appears in neither a parameter type nor the return type, so no call can determine it",
			            p->name, f->name);
		}
	}
	int saved_regions = enter_generic(c, f, f->path, f->type_params, f->nr_type_params);
	check_function(c, f, NULL);
	c->nr_regions = saved_regions;
	c->tscope = NULL;
}

/*
 * Checks the bounds of the instantiation `name`, and of those among its
 * type arguments, again. A field that names an instantiation creates it
 * while the universes of the declared types are still being worked out, so
 * a type argument may have turned out stricter than it was then.
 */
static void check_final_bounds(struct checker *c, const char *name)
{
	char base[MAX_TYPE_NAME];
	char arg_names[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(name, base, arg_names, &nr_args)) {
		return;
	}
	struct type_decl *t = lookup_type(c, name);
	if (!t || !t->generic) {
		return;
	}
	for (int i = 0; i < nr_args && i < t->generic->nr_type_params; i++) {
		if (t->generic->type_params[i].is_region) {
			continue;
		}
		struct type_ref arg = type_ref__from_name(arg_names[i]);
		check_final_bounds(c, arg_names[i]);
		check_bound(c, arg_names[i], type_universe(c, &arg), &t->generic->type_params[i],
		            base);
	}
}

/* Naming an instantiation in a declared type creates it. */
static void check_declared_types(struct checker *c)
{
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (t->nr_type_params > 0 || t->scope || t->generic || t->is_c_type) {
			continue;
		}
		c->path = t->path[0] ? t->path : c->mod->path;
		c->import_unsafe = t->import_unsafe;
		c->c_env = t->c_env;
		for (int v = 0; v < t->nr_variants; v++) {
			for (int f = 0; f < t->variants[v].nr_fields; f++) {
				struct field_decl *fd = &t->variants[v].fields[f];
				resolve_c_type_ref(c, &fd->type, fd->line, fd->column);
				check_type_ref(c, &fd->type, fd->line, fd->column);
				check_not_opaque_c_type(c, &fd->type, "as a field type", fd->line, fd->column);
				if (fd->type.primitive == TYPE_STRUCT) {
					check_final_bounds(c, fd->type.struct_name);
				}
			}
		}
	}
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (t->nr_type_params > 0 || t->scope || t->generic || t->is_c_type) {
			continue;
		}
		c->path = t->path[0] ? t->path : c->mod->path;
		c->import_unsafe = t->import_unsafe;
		c->c_env = t->c_env;
		check_synthesized_eq(c, t);
		check_declared_conformances(c, t, t);
		check_struct_invariants(c, t, t->name);
	}
	for (int i = 0; i < c->mod->nr_effects; i++) {
		struct effect_decl *e = c->mod->effects[i];
		c->path = e->path[0] ? e->path : c->mod->path;
		c->import_unsafe = e->import_unsafe;
		c->c_env = e->c_env;
		for (int j = 0; j < e->nr_operations; j++) {
			struct function_decl *op = e->operations[j];
			int saved_regions = c->nr_regions;
			const void *saved_tscope = c->tscope;
			if (op->nr_type_params > 0) {
				c->tscope = op;
				for (int k = 0; k < op->nr_type_params; k++) {
					push_region(c, op->type_params[k].name,
					            op->type_params[k].name, true);
				}
			}
			for (int k = 0; k < op->nr_params; k++) {
				resolve_c_type_ref(c, &op->params[k].type, op->params[k].line,
				                   op->params[k].column);
				if (op->params[k].region[0] &&
				    !lookup_region(c, op->params[k].region, NULL, 0, NULL)) {
					check_error(c, op->params[k].line, op->params[k].column,
					            "unknown region '%s' on parameter '%s' of '%s.%s'",
					            op->params[k].region, op->params[k].name,
					            e->name, op->name);
				}
				check_type_ref(c, &op->params[k].type, op->params[k].line,
				               op->params[k].column);
				check_not_opaque_c_type(c, &op->params[k].type, "as a parameter type",
				                        op->params[k].line, op->params[k].column);
			}
			resolve_c_type_ref(c, &op->return_type, op->line, op->column);
			check_type_ref(c, &op->return_type, op->line, op->column);
			check_not_opaque_c_type(c, &op->return_type, "as a return type",
			                        op->line, op->column);
			check_function_contracts(c, op, NULL);
			c->nr_regions = saved_regions;
			c->tscope = saved_tscope;

			/* Materialize concrete Static-substituted types so C handler
			 * vtable typedefs always have instantiated types even if an
			 * operation is never called directly. */
			if (op->nr_type_params > 0) {
				struct type_ref static_args[MAX_TYPE_PARAMS];
				for (int k = 0; k < op->nr_type_params; k++) {
					static_args[k] = struct_type_ref("Static");
				}
				for (int k = 0; k < op->nr_params; k++) {
					struct type_ref concrete =
						type_ref__subst(&op->params[k].type, op->type_params,
						                static_args, op->nr_type_params);
					check_type_ref(c, &concrete, op->params[k].line,
					               op->params[k].column);
				}
				struct type_ref concrete_ret =
					type_ref__subst(&op->return_type, op->type_params,
					                static_args, op->nr_type_params);
				check_type_ref(c, &concrete_ret, op->line, op->column);
			}
		}
	}
	for (int i = 0; i < c->mod->nr_interfaces; i++) {
		struct interface_decl *iface = c->mod->interfaces[i];
		c->path = iface->path[0] ? iface->path : c->mod->path;
		c->import_unsafe = iface->import_unsafe;
		c->c_env = iface->c_env;
		for (int j = 0; j < iface->nr_methods; j++) {
			struct function_decl *m = iface->methods[j];
			for (int k = 0; k < m->nr_params; k++) {
				if (m->params[k].type.primitive == TYPE_STRUCT &&
				    type_name__mentions(m->params[k].type.struct_name, "Self")) {
					continue;
				}
				resolve_c_type_ref(c, &m->params[k].type, m->params[k].line,
				                   m->params[k].column);
				check_type_ref(c, &m->params[k].type, m->params[k].line,
				               m->params[k].column);
				check_not_opaque_c_type(c, &m->params[k].type, "as a parameter type",
				                        m->params[k].line, m->params[k].column);
			}
			if (m->return_type.primitive == TYPE_STRUCT &&
			    type_name__mentions(m->return_type.struct_name, "Self")) {
				check_function_contracts(c, m, NULL);
				continue;
			}
			resolve_c_type_ref(c, &m->return_type, m->line, m->column);
			check_type_ref(c, &m->return_type, m->line, m->column);
			check_not_opaque_c_type(c, &m->return_type, "as a return type",
			                        m->line, m->column);
			check_function_contracts(c, m, NULL);
		}
	}
}

static bool is_builtin_or_primitive_name(const char *name)
{
	return strcmp(name, "print") == 0 ||
	       strcmp(name, "assert") == 0 ||
	       strcmp(name, "drop") == 0 ||
	       strcmp(name, "C") == 0 ||
	       strcmp(name, "bool") == 0 ||
	       strcmp(name, "i8") == 0 ||
	       strcmp(name, "i16") == 0 ||
	       strcmp(name, "i32") == 0 ||
	       strcmp(name, "i64") == 0 ||
	       strcmp(name, "isize") == 0 ||
	       strcmp(name, "u8") == 0 ||
	       strcmp(name, "u16") == 0 ||
	       strcmp(name, "u32") == 0 ||
	       strcmp(name, "u64") == 0 ||
	       strcmp(name, "usize") == 0;
}

/* Constants share the module-level namespace with types, functions, effects, and interfaces. */
static void check_const_names(struct checker *c)
{
	for (int i = 0; i < c->mod->nr_consts; i++) {
		struct const_decl *cd = c->mod->consts[i];
		const char *path = cd->path[0] ? cd->path : c->mod->path;
		if (is_builtin_or_primitive_name(cd->name)) {
			error("%s:%d:%d: error: const '%s' uses a reserved built-in or primitive name",
			      path, cd->line, cd->column, cd->name);
		}
		if (lookup_type(c, cd->name)) {
			error("%s:%d:%d: error: const '%s' has the same name as a type",
			      path, cd->line, cd->column, cd->name);
		}
		if (lookup_function(c, cd->name)) {
			error("%s:%d:%d: error: const '%s' has the same name as a function",
			      path, cd->line, cd->column, cd->name);
		}
		if (module__lookup_effect(c->mod, cd->name)) {
			error("%s:%d:%d: error: const '%s' has the same name as an effect",
			      path, cd->line, cd->column, cd->name);
		}
		if (module__lookup_interface(c->mod, cd->name)) {
			error("%s:%d:%d: error: const '%s' has the same name as an interface",
			      path, cd->line, cd->column, cd->name);
		}
	}
}

static bool int_type_info(enum primitive_type ty, int *bits, bool *is_signed)
{
	switch (ty) {
	case TYPE_I8: *bits = 8; *is_signed = true; return true;
	case TYPE_I16: *bits = 16; *is_signed = true; return true;
	case TYPE_I32: *bits = 32; *is_signed = true; return true;
	case TYPE_I64: *bits = 64; *is_signed = true; return true;
	case TYPE_ISIZE: *bits = (int)(sizeof(intptr_t) * 8); *is_signed = true; return true;
	case TYPE_U8: *bits = 8; *is_signed = false; return true;
	case TYPE_U16: *bits = 16; *is_signed = false; return true;
	case TYPE_U32: *bits = 32; *is_signed = false; return true;
	case TYPE_U64: *bits = 64; *is_signed = false; return true;
	case TYPE_USIZE: *bits = (int)(sizeof(uintptr_t) * 8); *is_signed = false; return true;
	case TYPE_C_CHAR: *bits = (int)(sizeof(char) * 8); *is_signed = ((char)-1 < 0); return true;
	case TYPE_C_SCHAR: *bits = (int)(sizeof(signed char) * 8); *is_signed = true; return true;
	case TYPE_C_UCHAR: *bits = (int)(sizeof(unsigned char) * 8); *is_signed = false; return true;
	case TYPE_C_SHORT: *bits = (int)(sizeof(short) * 8); *is_signed = true; return true;
	case TYPE_C_USHORT: *bits = (int)(sizeof(unsigned short) * 8); *is_signed = false; return true;
	case TYPE_C_INT: *bits = (int)(sizeof(int) * 8); *is_signed = true; return true;
	case TYPE_C_UINT: *bits = (int)(sizeof(unsigned int) * 8); *is_signed = false; return true;
	case TYPE_C_LONG: *bits = (int)(sizeof(long) * 8); *is_signed = true; return true;
	case TYPE_C_ULONG: *bits = (int)(sizeof(unsigned long) * 8); *is_signed = false; return true;
	case TYPE_C_LONGLONG: *bits = (int)(sizeof(long long) * 8); *is_signed = true; return true;
	case TYPE_C_ULONGLONG: *bits = (int)(sizeof(unsigned long long) * 8); *is_signed = false; return true;
	case TYPE_C_SIZET: *bits = (int)(sizeof(size_t) * 8); *is_signed = false; return true;
	case TYPE_C_PTRDIFFT: *bits = (int)(sizeof(ptrdiff_t) * 8); *is_signed = true; return true;
	default:
		return false;
	}
}

static struct const_val const_val_bool(bool b)
{
	struct const_val v = {0};
	v.kind = CONST_VAL_BOOL;
	v.bool_val = b;
	return v;
}

static struct const_val const_val_from_bits(uint64_t raw, enum primitive_type ty)
{
	struct const_val v = {0};
	int bits = 64;
	bool is_signed = true;
	if (!int_type_info(ty, &bits, &is_signed)) {
		error("internal error: non-integer primitive type in const evaluator");
	}
	uint64_t mask = (bits == 64) ? ~0ULL : ((1ULL << bits) - 1ULL);
	uint64_t masked = raw & mask;
	v.kind = CONST_VAL_INT;
	v.int_type = ty;
	v.bits = bits;
	v.is_signed = is_signed;
	v.u64 = masked;
	if (is_signed) {
		if (bits == 64) {
			v.i64 = (int64_t)masked;
		} else if (masked & (1ULL << (bits - 1))) {
			v.i64 = (int64_t)(masked | ~mask);
		} else {
			v.i64 = (int64_t)masked;
		}
	} else {
		v.i64 = (int64_t)masked;
	}
	return v;
}

static struct const_val const_val_coerce(struct checker *c, struct const_val val,
                                         const struct type_ref *target, int line, int column)
{
	if (target->primitive == TYPE_BOOL) {
		if (val.kind != CONST_VAL_BOOL) {
			check_error(c, line, column,
			            "expected a constant value of type 'bool'");
		}
		return val;
	}
	if (target->primitive == TYPE_C_FLOAT || target->primitive == TYPE_C_DOUBLE) {
		if (val.kind == CONST_VAL_FLOAT) {
			return val;
		}
		if (val.kind == CONST_VAL_INT) {
			struct const_val f = {0};
			f.kind = CONST_VAL_FLOAT;
			f.float_val = val.is_signed ? (double)val.i64 : (double)val.u64;
			return f;
		}
		check_error(c, line, column, "expected a numeric constant for '%s'",
		            type_ref_name(target));
	}
	if (type_is_integer(target)) {
		if (val.kind != CONST_VAL_INT) {
			check_error(c, line, column, "expected an integer constant for '%s'",
			            type_ref_name(target));
		}
		if (val.int_type == TYPE_INT_LITERAL) {
			unsigned long long max;
			bool is_unsigned;
			if (integer_type_range(target->primitive, &max, &is_unsigned)) {
				if (is_unsigned) {
					if (val.is_signed && val.i64 < 0) {
						check_error(c, line, column,
						            "constant value %lld cannot initialize unsigned type '%s'",
						            (long long)val.i64, type_ref_name(target));
					}
					if (val.u64 > max) {
						check_error(c, line, column,
						            "constant value %llu does not fit '%s'",
						            (unsigned long long)val.u64, type_ref_name(target));
					}
				} else {
					int64_t min_val = -(int64_t)max - 1;
					if (!val.is_signed) {
						check_error(c, line, column,
						            "constant value %llu does not fit '%s'",
						            (unsigned long long)val.u64, type_ref_name(target));
					}
					if (val.i64 > (int64_t)max || val.i64 < min_val) {
						check_error(c, line, column,
						            "constant value %lld does not fit '%s'",
						            (long long)val.i64, type_ref_name(target));
					}
				}
			}
			return const_val_from_bits(val.u64, target->primitive);
		}
		if (val.int_type != target->primitive) {
			struct type_ref actual = primitive_type_ref(val.int_type);
			check_error(c, line, column,
			            "expected a constant value of type '%s', found '%s'",
			            type_ref_name(target), type_ref_name(&actual));
		}
		return val;
	}
	if (target->primitive == TYPE_STRUCT) {
		if ((val.kind != CONST_VAL_STRUCT && val.kind != CONST_VAL_ENUM) ||
		    !val.type_decl || strcmp(val.type_decl->name, target->struct_name) != 0) {
			check_error(c, line, column,
			            "expected a constant value of type '%s'",
			            type_ref_name(target));
		}
		return val;
	}
	return val;
}

static int const_cmp_int(const struct const_val *a, const struct const_val *b)
{
	if (a->is_signed && b->is_signed) {
		return (a->i64 < b->i64) ? -1 : (a->i64 > b->i64 ? 1 : 0);
	}
	if (!a->is_signed && !b->is_signed) {
		return (a->u64 < b->u64) ? -1 : (a->u64 > b->u64 ? 1 : 0);
	}
	if (a->is_signed && a->i64 < 0) {
		return -1;
	}
	if (b->is_signed && b->i64 < 0) {
		return 1;
	}
	uint64_t au = a->is_signed ? (uint64_t)a->i64 : a->u64;
	uint64_t bu = b->is_signed ? (uint64_t)b->i64 : b->u64;
	return (au < bu) ? -1 : (au > bu ? 1 : 0);
}

static struct const_val const_eval(struct checker *c, struct expression *expr);

static void const_eval_fields(struct checker *c, struct variant_decl *shape,
                              const char *owner, struct field_init *inits, int nr_inits,
                              int line, int column, struct const_val **out_fields, int *out_nr)
{
	int nf = shape->nr_fields;
	*out_nr = nf;
	if (nf == 0) {
		if (nr_inits > 0) {
			check_error(c, inits[0].value->line, inits[0].value->column,
			            "'%s' has no field '%s'", owner, inits[0].name);
		}
		*out_fields = NULL;
		return;
	}
	struct const_val *vals = calloc((size_t)nf, sizeof(*vals));
	bool seen[MAX_FIELDS] = {0};
	if (!vals) {
		error("out of memory");
	}
	for (int i = 0; i < nr_inits; i++) {
		int idx = -1;
		for (int k = 0; k < nf; k++) {
			if (strcmp(shape->fields[k].name, inits[i].name) == 0) {
				idx = k;
				break;
			}
		}
		if (idx < 0) {
			for (int k = 0; k < nf; k++) {
				const_val__free(&vals[k]);
			}
			free(vals);
			check_error(c, inits[i].value->line, inits[i].value->column,
			            "'%s' has no field '%s'", owner, inits[i].name);
		}
		if (seen[idx]) {
			for (int k = 0; k < nf; k++) {
				const_val__free(&vals[k]);
			}
			free(vals);
			check_error(c, inits[i].value->line, inits[i].value->column,
			            "duplicate field '%s' in '%s'", inits[i].name, owner);
		}
		seen[idx] = true;
		struct const_val fv = const_eval(c, inits[i].value);
		vals[idx] = const_val_coerce(c, fv, &shape->fields[idx].type,
		                             inits[i].value->line, inits[i].value->column);
	}
	for (int k = 0; k < nf; k++) {
		if (!seen[k]) {
			for (int j = 0; j < nf; j++) {
				const_val__free(&vals[j]);
			}
			free(vals);
			check_error(c, line, column,
			            "missing field '%s' in '%s'", shape->fields[k].name, owner);
		}
	}
	*out_fields = vals;
}

static struct const_val const_eval(struct checker *c, struct expression *expr)
{
	switch (expr->type) {
	case EXPR_BOOL:
		return const_val_bool(expr->bool_expression.value);
	case EXPR_INTEGER: {
		struct const_val v = {0};
		v.kind = CONST_VAL_INT;
		v.int_type = TYPE_INT_LITERAL;
		v.u64 = expr->integer_expression.value;
		v.is_signed = (v.u64 <= (uint64_t)INT64_MAX);
		v.i64 = (int64_t)v.u64;
		v.bits = 64;
		return v;
	}
	case EXPR_IDENT: {
		struct const_decl *cd = module__lookup_const(c->mod, expr->ident_expression.name);
		if (!cd || cd->check_state != 2) {
			check_error(c, expr->line, expr->column,
			            "identifier '%s' is not a const", expr->ident_expression.name);
		}
		return const_val__clone(&cd->val);
	}
	case EXPR_UNARY: {
		const char *op = expr->unary_expression.op;
		struct const_val v = const_eval(c, expr->unary_expression.operand);
		if (strcmp(op, "!") == 0) {
			if (v.kind == CONST_VAL_BOOL) {
				return const_val_bool(!v.bool_val);
			}
			if (v.kind == CONST_VAL_INT) {
				return const_val_bool(v.u64 == 0);
			}
			const_val__free(&v);
			check_error(c, expr->line, expr->column,
			            "operator '!' cannot be applied to this constant");
		}
		if (strcmp(op, "+") == 0) {
			if (v.kind != CONST_VAL_INT && v.kind != CONST_VAL_FLOAT) {
				const_val__free(&v);
				check_error(c, expr->line, expr->column,
				            "operator '+' requires a numeric operand");
			}
			return v;
		}
		if (strcmp(op, "-") == 0) {
			if (v.kind == CONST_VAL_FLOAT) {
				v.float_val = -v.float_val;
				return v;
			}
			if (v.kind != CONST_VAL_INT) {
				const_val__free(&v);
				check_error(c, expr->line, expr->column,
				            "operator '-' requires a numeric operand");
			}
			if (v.int_type == TYPE_INT_LITERAL) {
				if (!v.is_signed) {
					if (v.u64 == (uint64_t)INT64_MAX + 1ULL) {
						v.is_signed = true;
						v.i64 = INT64_MIN;
						v.u64 = (uint64_t)INT64_MIN;
						return v;
					}
					check_error(c, expr->line, expr->column,
					            "negated integer literal -%llu overflows 64-bit signed integer",
					            (unsigned long long)v.u64);
				}
				if (v.i64 == INT64_MIN) {
					v.is_signed = false;
					v.u64 = (uint64_t)INT64_MAX + 1ULL;
					return v;
				}
				v.i64 = -v.i64;
				v.u64 = (uint64_t)v.i64;
				return v;
			}
			return const_val_from_bits(0ULL - v.u64, v.int_type);
		}
		if (strcmp(op, "~") == 0) {
			if (v.kind != CONST_VAL_INT) {
				const_val__free(&v);
				check_error(c, expr->line, expr->column,
				            "operator '~' requires an integer operand");
			}
			struct type_ref ty = expr->unary_expression.has_op_type
				? expr->unary_expression.op_type
				: primitive_type_ref(v.int_type == TYPE_INT_LITERAL ? TYPE_I32 : v.int_type);
			v = const_val_coerce(c, v, &ty, expr->line, expr->column);
			return const_val_from_bits(~v.u64, ty.primitive);
		}
		const_val__free(&v);
		check_error(c, expr->line, expr->column,
		            "unsupported unary operator '%s' in const initializer", op);
	}
	case EXPR_CAST: {
		struct const_val v = const_eval(c, expr->cast_expression.operand);
		if (v.kind != CONST_VAL_INT) {
			const_val__free(&v);
			check_error(c, expr->line, expr->column,
			            "cannot cast non-integer constant");
		}
		uint64_t raw = v.is_signed ? (uint64_t)v.i64 : v.u64;
		return const_val_from_bits(raw, expr->cast_expression.type.primitive);
	}
	case EXPR_BINARY: {
		const char *op = expr->binary_expression.op;
		struct expression *lhs = expr->binary_expression.left;
		struct expression *rhs = expr->binary_expression.right;

		if (strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
			struct const_val lv = const_eval(c, lhs);
			if (lv.kind != CONST_VAL_BOOL && lv.kind != CONST_VAL_INT) {
				const_val__free(&lv);
				check_error(c, lhs->line, lhs->column,
				            "operator '%s' requires boolean or integer operands", op);
			}
			bool lb = (lv.kind == CONST_VAL_BOOL) ? lv.bool_val : (lv.u64 != 0);
			if (strcmp(op, "&&") == 0 && !lb) {
				return const_val_bool(false);
			}
			if (strcmp(op, "||") == 0 && lb) {
				return const_val_bool(true);
			}
			struct const_val rv = const_eval(c, rhs);
			if (rv.kind != CONST_VAL_BOOL && rv.kind != CONST_VAL_INT) {
				const_val__free(&rv);
				check_error(c, rhs->line, rhs->column,
				            "operator '%s' requires boolean or integer operands", op);
			}
			bool rb = (rv.kind == CONST_VAL_BOOL) ? rv.bool_val : (rv.u64 != 0);
			return const_val_bool(rb);
		}

		struct const_val lv = const_eval(c, lhs);
		struct const_val rv = const_eval(c, rhs);

		if (strcmp(op, "&") == 0 || strcmp(op, "|") == 0 || strcmp(op, "^") == 0) {
			if (lv.kind != CONST_VAL_INT || rv.kind != CONST_VAL_INT) {
				const_val__free(&lv);
				const_val__free(&rv);
				check_error(c, expr->line, expr->column,
				            "operator '%s' requires integer operands", op);
			}
			struct type_ref ty = expr->binary_expression.has_op_type
				? expr->binary_expression.op_type
				: primitive_type_ref(lv.int_type != TYPE_INT_LITERAL ? lv.int_type :
				                     (rv.int_type != TYPE_INT_LITERAL ? rv.int_type : TYPE_I32));
			lv = const_val_coerce(c, lv, &ty, lhs->line, lhs->column);
			rv = const_val_coerce(c, rv, &ty, rhs->line, rhs->column);
			uint64_t res = (op[0] == '&') ? (lv.u64 & rv.u64) :
			               (op[0] == '|') ? (lv.u64 | rv.u64) : (lv.u64 ^ rv.u64);
			return const_val_from_bits(res, ty.primitive);
		}

		if (strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) {
			if (lv.kind != CONST_VAL_INT || rv.kind != CONST_VAL_INT) {
				const_val__free(&lv);
				const_val__free(&rv);
				check_error(c, expr->line, expr->column,
				            "operator '%s' requires integer operands", op);
			}
			struct type_ref ty = expr->binary_expression.has_op_type
				? expr->binary_expression.op_type
				: primitive_type_ref(lv.int_type != TYPE_INT_LITERAL ? lv.int_type : TYPE_I32);
			lv = const_val_coerce(c, lv, &ty, lhs->line, lhs->column);
			bool rhs_neg = rv.is_signed && rv.i64 < 0;
			if (rhs_neg || rv.u64 >= (uint64_t)lv.bits) {
				if (strcmp(op, "<<") == 0) {
					return const_val_from_bits(0, ty.primitive);
				}
				return const_val_from_bits((lv.is_signed && lv.i64 < 0) ? ~0ULL : 0ULL,
				                           ty.primitive);
			}
			uint64_t shift = rv.u64;
			if (strcmp(op, "<<") == 0) {
				return const_val_from_bits(lv.u64 << shift, ty.primitive);
			}
			if (lv.is_signed && lv.i64 < 0 && shift > 0) {
				uint64_t mask = (lv.bits == 64) ? ~0ULL : ((1ULL << lv.bits) - 1ULL);
				uint64_t fill = ~0ULL << (lv.bits - (int)shift);
				return const_val_from_bits(((lv.u64 & mask) >> shift) | fill, ty.primitive);
			}
			return const_val_from_bits(lv.u64 >> shift, ty.primitive);
		}

		if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
		    strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
		    strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
			bool is_eq = strcmp(op, "==") == 0 || strcmp(op, "!=") == 0;
			if (lv.kind == CONST_VAL_BOOL && rv.kind == CONST_VAL_BOOL) {
				if (!is_eq) {
					check_error(c, expr->line, expr->column,
					            "operator '%s' cannot be applied to 'bool'", op);
				}
				bool eq = (lv.bool_val == rv.bool_val);
				return const_val_bool(strcmp(op, "==") == 0 ? eq : !eq);
			}
			if (lv.kind == CONST_VAL_INT && rv.kind == CONST_VAL_INT) {
				if (lv.int_type != TYPE_INT_LITERAL && rv.int_type != TYPE_INT_LITERAL &&
				    lv.int_type != rv.int_type) {
					struct type_ref lt = primitive_type_ref(lv.int_type);
					struct type_ref rt = primitive_type_ref(rv.int_type);
					check_error(c, expr->line, expr->column,
					            "cannot compare values of different types '%s' and '%s'",
					            type_ref_name(&lt), type_ref_name(&rt));
				}
				int cmp = const_cmp_int(&lv, &rv);
				if (strcmp(op, "==") == 0) return const_val_bool(cmp == 0);
				if (strcmp(op, "!=") == 0) return const_val_bool(cmp != 0);
				if (strcmp(op, "<") == 0) return const_val_bool(cmp < 0);
				if (strcmp(op, "<=") == 0) return const_val_bool(cmp <= 0);
				if (strcmp(op, ">") == 0) return const_val_bool(cmp > 0);
				return const_val_bool(cmp >= 0);
			}
			const_val__free(&lv);
			const_val__free(&rv);
			check_error(c, expr->line, expr->column,
			            "operator '%s' cannot be applied to these constant operands", op);
		}

		/* Arithmetic: +, -, *, /, % */
		if (lv.kind != CONST_VAL_INT || rv.kind != CONST_VAL_INT) {
			const_val__free(&lv);
			const_val__free(&rv);
			check_error(c, expr->line, expr->column,
			            "operator '%s' requires integer operands in const initializer", op);
		}
		if (lv.int_type == TYPE_INT_LITERAL && rv.int_type == TYPE_INT_LITERAL) {
			struct const_val out = {0};
			out.kind = CONST_VAL_INT;
			out.int_type = TYPE_INT_LITERAL;
			out.bits = 64;
			bool use_unsigned = (!lv.is_signed || !rv.is_signed) &&
			                    (!lv.is_signed || lv.i64 >= 0) &&
			                    (!rv.is_signed || rv.i64 >= 0);
			if (use_unsigned) {
				uint64_t a = lv.u64;
				uint64_t b = rv.u64;
				uint64_t res = 0;
				if (op[0] == '+') res = a + b;
				else if (op[0] == '-') res = a - b;
				else if (op[0] == '*') res = a * b;
				else {
					if (b == 0) {
						check_error(c, expr->line, expr->column,
						            "%s by zero in const initializer",
						            op[0] == '/' ? "division" : "modulo");
					}
					res = (op[0] == '/') ? (a / b) : (a % b);
				}
				out.u64 = res;
				out.is_signed = (res <= (uint64_t)INT64_MAX);
				out.i64 = (int64_t)res;
				return out;
			}
			int64_t a = lv.i64;
			int64_t b = rv.i64;
			if (op[0] == '/' || op[0] == '%') {
				if (b == 0) {
					check_error(c, expr->line, expr->column,
					            "%s by zero in const initializer",
					            op[0] == '/' ? "division" : "modulo");
				}
				if (a == INT64_MIN && b == -1) {
					check_error(c, expr->line, expr->column,
					            "integer overflow in const %s",
					            op[0] == '/' ? "division" : "modulo");
				}
				int64_t res = (op[0] == '/') ? (a / b) : (a % b);
				out.is_signed = true;
				out.i64 = res;
				out.u64 = (uint64_t)res;
				return out;
			}
			uint64_t res_u = 0;
			if (op[0] == '+') res_u = (uint64_t)a + (uint64_t)b;
			else if (op[0] == '-') res_u = (uint64_t)a - (uint64_t)b;
			else res_u = (uint64_t)a * (uint64_t)b;
			out.is_signed = true;
			out.i64 = (int64_t)res_u;
			out.u64 = res_u;
			return out;
		}
		if (lv.int_type != TYPE_INT_LITERAL && rv.int_type != TYPE_INT_LITERAL &&
		    lv.int_type != rv.int_type) {
			struct type_ref lt = primitive_type_ref(lv.int_type);
			struct type_ref rt = primitive_type_ref(rv.int_type);
			check_error(c, expr->line, expr->column,
			            "cannot apply operator '%s' to values of different types '%s' and '%s'",
			            op, type_ref_name(&lt), type_ref_name(&rt));
		}
		enum primitive_type op_prim =
			lv.int_type != TYPE_INT_LITERAL ? lv.int_type : rv.int_type;
		struct type_ref op_ty = primitive_type_ref(op_prim);
		lv = const_val_coerce(c, lv, &op_ty, lhs->line, lhs->column);
		rv = const_val_coerce(c, rv, &op_ty, rhs->line, rhs->column);
		if (op[0] == '+') return const_val_from_bits(lv.u64 + rv.u64, op_prim);
		if (op[0] == '-') return const_val_from_bits(lv.u64 - rv.u64, op_prim);
		if (op[0] == '*') return const_val_from_bits(lv.u64 * rv.u64, op_prim);
		if (rv.u64 == 0) {
			check_error(c, expr->line, expr->column,
			            "%s by zero in const initializer",
			            op[0] == '/' ? "division" : "modulo");
		}
		if (lv.is_signed) {
			int64_t min_val = (lv.bits == 64) ? INT64_MIN : -(1LL << (lv.bits - 1));
			if (lv.i64 == min_val && rv.i64 == -1) {
				check_error(c, expr->line, expr->column,
				            "integer overflow in const %s",
				            op[0] == '/' ? "division" : "modulo");
			}
			int64_t res = (op[0] == '/') ? (lv.i64 / rv.i64) : (lv.i64 % rv.i64);
			return const_val_from_bits((uint64_t)res, op_prim);
		}
		uint64_t res = (op[0] == '/') ? (lv.u64 / rv.u64) : (lv.u64 % rv.u64);
		return const_val_from_bits(res, op_prim);
	}
	case EXPR_STRUCT_LITERAL: {
		struct struct_literal_expression *lit = &expr->struct_literal_expression;
		struct type_decl *t = lookup_type(c, lit->type_name);
		if (!t || t->kind != TYPE_KIND_STRUCT) {
			check_error(c, expr->line, expr->column,
			            "unknown struct '%s' in const initializer", lit->type_name);
		}
		struct const_val v = {0};
		v.kind = CONST_VAL_STRUCT;
		v.type_decl = t;
		v.variant_idx = 0;
		const_eval_fields(c, &t->variants[0], t->name, lit->fields, lit->nr_fields,
		                  expr->line, expr->column, &v.fields, &v.nr_fields);
		return v;
	}
	case EXPR_ENUM_CONSTRUCTOR: {
		struct enum_constructor_expression *ctor = &expr->enum_constructor_expression;
		struct type_decl *e = lookup_type(c, ctor->enum_name);
		if (!e || e->kind != TYPE_KIND_ENUM) {
			check_error(c, expr->line, expr->column,
			            "unknown enum '%s' in const initializer", ctor->enum_name);
		}
		int vidx = -1;
		for (int i = 0; i < e->nr_variants; i++) {
			if (strcmp(e->variants[i].name, ctor->variant_name) == 0) {
				vidx = i;
				break;
			}
		}
		if (vidx < 0) {
			check_error(c, expr->line, expr->column,
			            "unknown variant '%s' in enum '%s'", ctor->variant_name, e->name);
		}
		struct const_val v = {0};
		v.kind = CONST_VAL_ENUM;
		v.type_decl = e;
		v.variant_idx = vidx;
		char owner[2 * MAX_TYPE_NAME];
		snprintf(owner, sizeof(owner), "%s.%s", e->name, ctor->variant_name);
		const_eval_fields(c, &e->variants[vidx], owner, ctor->fields, ctor->nr_fields,
		                  expr->line, expr->column, &v.fields, &v.nr_fields);
		return v;
	}
	case EXPR_FIELD_ACCESS: {
		struct expression *obj = expr->field_access_expression.object;
		const char *fname = expr->field_access_expression.field_name;
		if (obj->type == EXPR_IDENT) {
			struct type_decl *e = lookup_type(c, obj->ident_expression.name);
			if (e && !e->is_param && e->kind == TYPE_KIND_ENUM) {
				int vidx = -1;
				for (int i = 0; i < e->nr_variants; i++) {
					if (strcmp(e->variants[i].name, fname) == 0) {
						vidx = i;
						break;
					}
				}
				if (vidx < 0) {
					check_error(c, expr->line, expr->column,
					            "unknown variant '%s' in enum '%s'", fname, e->name);
				}
				struct const_val v = {0};
				v.kind = CONST_VAL_ENUM;
				v.type_decl = e;
				v.variant_idx = vidx;
				return v;
			}
		}
		struct const_val ov = const_eval(c, obj);
		if (ov.kind != CONST_VAL_STRUCT || !ov.type_decl) {
			const_val__free(&ov);
			check_error(c, expr->line, expr->column,
			            "cannot access field '%s' on non-struct constant", fname);
		}
		struct variant_decl *body = &ov.type_decl->variants[0];
		for (int i = 0; i < body->nr_fields; i++) {
			if (strcmp(body->fields[i].name, fname) == 0) {
				struct const_val field_copy = const_val__clone(&ov.fields[i]);
				const_val__free(&ov);
				return field_copy;
			}
		}
		const char *tname = ov.type_decl->name;
		const_val__free(&ov);
		check_error(c, expr->line, expr->column,
		            "struct '%s' has no field '%s'", tname, fname);
	}
	case EXPR_STRING:
	case EXPR_CALL:
		check_error(c, expr->line, expr->column,
		            "expression is not a compile-time constant");
	}
	check_error(c, expr->line, expr->column, "expression is not a compile-time constant");
}

static void check_const(struct checker *c, struct const_decl *cd)
{
	if (cd->check_state == 2) {
		return;
	}
	if (cd->check_state == 1) {
		check_error(c, cd->line, cd->column,
		            "circular constant definition involving '%s'", cd->name);
	}
	cd->check_state = 1;

	const char *saved_path = c->path;
	bool saved_unsafe = c->import_unsafe;
	bool saved_in_const = c->in_const;
	struct scope *saved_scope = c->scope;
	const void *saved_tscope = c->tscope;
	const struct type_ref *saved_expected = c->expected;

	c->path = cd->path[0] ? cd->path : c->mod->path;
	c->import_unsafe = cd->import_unsafe;
	c->in_const = true;
	c->scope = NULL;
	c->tscope = NULL;
	c->expected = NULL;

	check_not_effect_type(c, c->path, &cd->type, cd->line, cd->column);
	if (cd->type.primitive == TYPE_STRUCT && !lookup_type(c, cd->type.struct_name)) {
		check_error(c, cd->line, cd->column,
		            "unknown type '%s' in const '%s'", cd->type.struct_name, cd->name);
	}
	check_type_ref(c, &cd->type, cd->line, cd->column);

	enum universe u = type_universe(c, &cd->type);
	if (u != UNIV_FREE) {
		check_error(c, cd->line, cd->column,
		            "const '%s' has %s type '%s'; constants must have a Free type",
		            cd->name, universe_name(u), type_ref_name(&cd->type));
	}

	struct type_ref init_type = check_expr_expecting(c, cd->initializer, &cd->type);
	if (init_type.primitive == TYPE_INT_LITERAL) {
		if (cd->type.primitive == TYPE_BOOL || cd->type.primitive == TYPE_STRUCT) {
			check_error(c, cd->initializer->line, cd->initializer->column,
			            "const '%s' is annotated '%s' but its initializer is an integer",
			            cd->name, type_ref_name(&cd->type));
		}
	} else if (init_type.primitive != TYPE_UNKNOWN && !type_ref__equal(&cd->type, &init_type)) {
		check_error(c, cd->initializer->line, cd->initializer->column,
		            "const '%s' is annotated '%s' but its initializer has type '%s'",
		            cd->name, type_ref_name(&cd->type), type_ref_name(&init_type));
	}

	struct const_val raw = const_eval(c, cd->initializer);
	cd->val = const_val_coerce(c, raw, &cd->type, cd->initializer->line, cd->initializer->column);
	cd->check_state = 2;

	c->path = saved_path;
	c->import_unsafe = saved_unsafe;
	c->in_const = saved_in_const;
	c->scope = saved_scope;
	c->tscope = saved_tscope;
	c->expected = saved_expected;
}

static void check_all_consts(struct checker *c)
{
	for (int i = 0; i < c->mod->nr_consts; i++) {
		check_const(c, c->mod->consts[i]);
	}
}

/*
 * Region elision in function signatures:
 * - Each omitted trailing Region argument on a parameter type (such as
 *   `Slice<u8>` for `Slice<T: Free, R: Region>`) synthesizes a fresh
 *   region parameter on the function.
 * - An omitted trailing Region argument on the return type reuses the single
 *   input region parameter, or is a compile error if there are zero or two+.
 */
static bool elide_type_name(struct checker *c, struct function_decl *f,
                            char *name, size_t size, bool is_return,
                            const char *single_input_region, int nr_input_regions,
                            int *next_synth, int line, int column)
{
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	bool has_args = type_name__split(name, base, args, &nr_args);
	if (!has_args) {
		snprintf(base, sizeof(base), "%s", name);
	}
	struct type_decl *g = lookup_generic_type_template(c, base);
	if (!g) {
		return false;
	}

	bool changed = false;
	for (int i = 0; i < nr_args; i++) {
		if (elide_type_name(c, f, args[i], sizeof(args[i]), is_return,
		                    single_input_region, nr_input_regions,
		                    next_synth, line, column)) {
			changed = true;
		}
	}

	int non_region = 0;
	while (non_region < g->nr_type_params && !g->type_params[non_region].is_region) {
		non_region++;
	}
	bool trailing_all_regions = non_region < g->nr_type_params;
	for (int i = non_region; i < g->nr_type_params; i++) {
		if (!g->type_params[i].is_region) {
			trailing_all_regions = false;
			break;
		}
	}

	if (trailing_all_regions && nr_args == non_region) {
		int missing = g->nr_type_params - nr_args;
		for (int k = 0; k < missing; k++) {
			if (is_return) {
				if (nr_input_regions != 1) {
					check_error(c, line, column,
					            "cannot elide region in return type of '%s'; specify the region explicitly (for example 'Static' or '<R: Region>')",
					            f->name);
				}
				snprintf(args[nr_args++], MAX_TYPE_NAME, "%s", single_input_region);
			} else {
				if (f->nr_type_params >= MAX_TYPE_PARAMS) {
					check_error(c, line, column,
					            "too many type and region parameters on '%s'", f->name);
				}
				struct type_param *p = &f->type_params[f->nr_type_params++];
				memset(p, 0, sizeof(*p));
				snprintf(p->name, sizeof(p->name), "__R%d", (*next_synth)++);
				p->is_region = true;
				p->bound = UNIV_FREE;
				p->line = line;
				p->column = column;
				snprintf(args[nr_args++], MAX_TYPE_NAME, "%s", p->name);
			}
		}
		changed = true;
	}

	if (!changed) {
		return false;
	}
	size_t len = (size_t)snprintf(name, size, "%s<", base);
	for (int i = 0; i < nr_args; i++) {
		len += (size_t)snprintf(name + len, size - len, "%s%s", i ? "," : "", args[i]);
	}
	snprintf(name + len, size - len, ">");
	return true;
}

static void elide_function_regions(struct checker *c, struct function_decl *f)
{
	c->path = f->path[0] ? f->path : c->mod->path;
	int next_synth = 0;
	for (int i = 0; i < f->nr_params; i++) {
		if (f->params[i].type.primitive == TYPE_STRUCT) {
			elide_type_name(c, f, f->params[i].type.struct_name,
			                sizeof(f->params[i].type.struct_name),
			                false, NULL, 0, &next_synth,
			                f->params[i].line, f->params[i].column);
		}
	}
	int nr_input_regions = 0;
	const char *single_input_region = NULL;
	for (int i = 0; i < f->nr_type_params; i++) {
		if (f->type_params[i].is_region) {
			nr_input_regions++;
			single_input_region = f->type_params[i].name;
		}
	}
	if (f->return_type.primitive == TYPE_STRUCT) {
		elide_type_name(c, f, f->return_type.struct_name,
		                sizeof(f->return_type.struct_name),
		                true, single_input_region, nr_input_regions,
		                &next_synth, f->line, f->column);
	}
}

void check_module_no_lower(struct module *mod)
{
	struct checker c = { .mod = mod, .scope = NULL, .path = mod->path };
	for (int i = 0; i < mod->nr_functions; i++) {
		if (!mod->functions[i]->intrinsic[0]) {
			elide_function_regions(&c, mod->functions[i]);
		}
	}
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (t->intrinsic[0]) {
			continue;
		}
		for (int j = 0; j < t->nr_methods; j++) {
			if (!t->methods[j]->intrinsic[0]) {
				elide_function_regions(&c, t->methods[j]);
			}
		}
	}
	for (int i = 0; i < mod->nr_effects; i++) {
		struct effect_decl *e = mod->effects[i];
		for (int j = 0; j < e->nr_operations; j++) {
			elide_function_regions(&c, e->operations[j]);
		}
	}
	/* Before anything reads a type name, which a type parameter may be. */
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (t->intrinsic[0]) {
			continue;
		}
		c.path = t->path[0] ? t->path : mod->path;
		check_type_params(&c, t->type_params, t->nr_type_params);
		for (int j = 0; j < t->nr_methods; j++) {
			if (t->methods[j]->nr_type_params > 0) {
				check_type_params(&c, t->methods[j]->type_params,
				                  t->methods[j]->nr_type_params);
			}
		}
	}
	for (int i = 0; i < mod->nr_functions; i++) {
		struct function_decl *f = mod->functions[i];
		if (f->intrinsic[0]) {
			continue;
		}
		c.path = f->path[0] ? f->path : mod->path;
		check_type_params(&c, f->type_params, f->nr_type_params);
	}
	for (int i = 0; i < mod->nr_effects; i++) {
		struct effect_decl *e = mod->effects[i];
		c.path = e->path[0] ? e->path : mod->path;
		for (int j = 0; j < e->nr_operations; j++) {
			if (e->operations[j]->nr_type_params > 0) {
				check_type_params(&c, e->operations[j]->type_params,
				                  e->operations[j]->nr_type_params);
			}
		}
	}
	c.path = mod->path;
	check_effect_decls(&c);
	check_interface_decls(&c);
	check_const_names(&c);
	finalize_universes(&c);
	check_declared_types(&c);
	check_all_consts(&c);

	/* Generic declarations first, each once and whether or not it is used. */
	int nr_types = mod->nr_types;
	for (int i = 0; i < nr_types; i++) {
		if (mod->types[i]->nr_type_params > 0) {
			check_generic_type(&c, mod->types[i]);
		}
	}
	int nr_functions = mod->nr_functions;
	for (int i = 0; i < nr_functions; i++) {
		if (mod->functions[i]->nr_type_params > 0 && !mod->functions[i]->intrinsic[0]) {
			check_generic_function(&c, mod->functions[i]);
		}
	}

	/*
	 * Then everything a program can run. Checking a body may instantiate
	 * a generic declaration, which adds a function or a type with methods
	 * to check in turn, so go round until nothing is left.
	 */
	bool progress = true;
	while (progress) {
		progress = false;
		for (int i = 0; i < mod->nr_functions; i++) {
			struct function_decl *f = mod->functions[i];
			if (f->nr_type_params > 0 || f->scope || f->checked) {
				continue;
			}
			f->checked = true;
			c.in_instance = f->is_instance;
			check_function(&c, f, NULL);
			progress = true;
		}
		for (int i = 0; i < mod->nr_types; i++) {
			struct type_decl *t = mod->types[i];
			if (t->nr_type_params > 0 || t->scope) {
				continue;
			}
			for (int j = 0; j < t->nr_methods; j++) {
				struct function_decl *m = t->methods[j];
				if (m->checked) {
					continue;
				}
				m->checked = true;
				c.in_instance = t->generic != NULL;
				if (m->nr_type_params > 0) {
					/* Check abstractly with the method's region params, then
					 * materialize a concrete body with Static so C codegen has
					 * every referenced generic instantiation. */
					check_function(&c, m, t->name);
					if (m->body) {
						struct type_ref static_args[MAX_TYPE_PARAMS];
						for (int k = 0; k < m->nr_type_params; k++) {
							static_args[k] = struct_type_ref("Static");
						}
						struct function_decl *inst = function_decl__instantiate(
							m, m->type_params, static_args,
							m->nr_type_params, true);
						c.in_instance = true;
						check_function(&c, inst, t->name);
						struct statement *old_body = m->body;
						m->body = inst->body;
						inst->body = old_body;
						function_decl__delete(inst);
					}
				} else {
					check_function(&c, m, t->name);
				}
				progress = true;
			}
		}
	}

	free(c.events);
}

void check_module(struct module *mod)
{
	check_module_no_lower(mod);
	lower_generics(mod);
}

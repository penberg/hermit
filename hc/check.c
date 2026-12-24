#include "hc.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Move-semantics checker for Affine and Linear values.
 *
 * Walks every function body, tracks which Affine and Linear bindings are
 * currently live (not yet consumed), and rejects programs that violate
 * the rules laid out in SPEC.md under "Move semantics". Both universes
 * move; they differ in what happens to a value nobody consumed: an
 * Affine value is dropped implicitly, a Linear value is a compile error.
 *
 * The checker is intentionally permissive about everything that isn't
 * about moves or effects: unknown identifiers, mismatched arities, and
 * other shape issues are still left to the C backend's diagnostics.
 *
 * It also enforces the rules under "Effects" in SPEC.md: every effect a
 * call requires must be available at the call, every effect a function
 * names must be used, and a `with` statement must name real handlers.
 */

#define MAX_BINDINGS_PER_SCOPE 64
#define MAX_TRACKED_BINDINGS   256
#define MAX_ARMS               MAX_VARIANTS

struct binding {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
	bool is_var;
	bool is_consumed;
	bool is_borrow;
	/* Number of enclosing `with` statements using this binding as a handler. */
	int handling;
	int line;
	int column;
};

struct scope {
	struct binding bindings[MAX_BINDINGS_PER_SCOPE];
	int nr_bindings;
	struct scope *parent;
};

#define MAX_HANDLED 64

struct snap;

/* One enclosing `while` statement. */
struct loop {
	/* Consumption state of every moving binding when the loop was entered. */
	const struct snap *entry;
	/* The scope the loop statement sits in; the body's scopes are inside it. */
	struct scope *outer;
	struct loop *parent;
};

struct checker {
	struct module *mod;
	struct scope *scope;
	/* The innermost `while` enclosing the current point, if any. */
	struct loop *loop;
	const char *path;
	/* The function being checked, and whether it is the entry point. */
	struct function_decl *func;
	bool is_main;
	/* Which effects of func's effect clause a call has required so far. */
	bool effect_used[MAX_EFFECTS];
	/* Effects handled by the `with` statements enclosing the current point. */
	const char *handled[MAX_HANDLED];
	int nr_handled;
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
	switch (ty->primitive) {
	case TYPE_STR: return "str";
	case TYPE_BOOL: return "bool";
	case TYPE_I8: return "i8";
	case TYPE_I16: return "i16";
	case TYPE_I32: return "i32";
	case TYPE_I64: return "i64";
	case TYPE_ISIZE: return "isize";
	case TYPE_U8: return "u8";
	case TYPE_U16: return "u16";
	case TYPE_U32: return "u32";
	case TYPE_U64: return "u64";
	case TYPE_USIZE: return "usize";
	case TYPE_C_CHAR: return "C.Char";
	case TYPE_C_SCHAR: return "C.SChar";
	case TYPE_C_UCHAR: return "C.UChar";
	case TYPE_C_SHORT: return "C.Short";
	case TYPE_C_USHORT: return "C.UShort";
	case TYPE_C_INT: return "C.Int";
	case TYPE_C_UINT: return "C.UInt";
	case TYPE_C_LONG: return "C.Long";
	case TYPE_C_ULONG: return "C.ULong";
	case TYPE_C_LONGLONG: return "C.LongLong";
	case TYPE_C_ULONGLONG: return "C.ULongLong";
	case TYPE_C_SIZET: return "C.SizeT";
	case TYPE_C_PTRDIFFT: return "C.PtrDiffT";
	case TYPE_C_FLOAT: return "C.Float";
	case TYPE_C_DOUBLE: return "C.Double";
	case TYPE_STRUCT: return ty->struct_name;
	case TYPE_VOID: return "no value";
	case TYPE_UNKNOWN: return "unknown";
	case TYPE_INT_LITERAL: return "integer literal";
	}
	return "unknown";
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

static struct type_decl *lookup_type(struct checker *c, const char *name)
{
	for (int i = 0; i < c->mod->nr_types; i++) {
		if (strcmp(c->mod->types[i]->name, name) == 0) {
			return c->mod->types[i];
		}
	}
	return NULL;
}

static struct function_decl *lookup_function(struct checker *c, const char *name)
{
	for (int i = 0; i < c->mod->nr_functions; i++) {
		if (strcmp(c->mod->functions[i]->name, name) == 0) {
			return c->mod->functions[i];
		}
	}
	return NULL;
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

/* Affine and Linear values move; Free values are copied. */
static bool type_moves(struct checker *c, const struct type_ref *ty)
{
	return type_universe(c, ty) != UNIV_FREE;
}

static bool type_is_linear(struct checker *c, const struct type_ref *ty)
{
	return type_universe(c, ty) == UNIV_LINEAR;
}

static const char *universe_name(enum universe u)
{
	switch (u) {
	case UNIV_FREE:
		return "Free";
	case UNIV_AFFINE:
		return "Affine";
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
	case UNIV_AFFINE:
		return "an Affine";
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
	b->is_consumed = false;
	b->is_borrow = false;
	b->handling = 0;
	b->line = line;
	b->column = column;
	return b;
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
			if (!type_moves(c, &b->type)) {
				continue;
			}
			if (s->n >= MAX_TRACKED_BINDINGS) {
				error("too many Affine or Linear bindings");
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

static struct type_ref check_expr(struct checker *c, struct expression *expr);
static struct type_ref check_expr_any(struct checker *c, struct expression *expr);
static void check_block(struct checker *c, struct statement *stmt);

/*
 * A Linear binding has no implicit drop: one that is still live when its
 * scope ends was never consumed, which is a compile error. Affine
 * bindings are dropped implicitly and need no check. Callers skip this
 * for a block that ends in `return`; check_return covers those paths.
 */
static void check_scope_exit(struct checker *c)
{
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
	if (expr->type != EXPR_IDENT && type_is_linear(c, type)) {
		check_error(c, expr->line, expr->column,
		            "Linear temporary would be discarded; bind it to a name first");
	}
}

/* If expr is an identifier referring to an Affine or Linear binding, mark consumed. */
static void consume_if_ident(struct checker *c, struct expression *expr)
{
	if (!expr || expr->type != EXPR_IDENT) {
		return;
	}
	struct binding *b = lookup_binding(c, expr->ident_expression.name);
	if (!b || !type_moves(c, &b->type)) {
		return;
	}
	if (b->is_borrow) {
		check_error(c, expr->line, expr->column,
		            "cannot move out of borrowed '%s'", b->name);
	}
	b->is_consumed = true;
}

/*
 * A call at (line, column) requires `effect`. It must be available there:
 * handled by an enclosing `with`, named in the enclosing function's effect
 * clause, or built-in and inside `main`. `what` describes the call.
 */
static void require_effect(struct checker *c, const char *effect, int line, int column,
                           const char *what, const char *name)
{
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
	if (effect_is_builtin(effect)) {
		if (c->is_main) {
			return;
		}
		check_error(c, line, column,
		            "%s '%s' uses effect '%s', which is not available in '%s'; add '/ %s' to its signature",
		            what, name, effect, c->func->name, effect);
	}
	if (c->is_main) {
		check_error(c, line, column,
		            "%s '%s' uses effect '%s', which is not available in 'main'; handle it with 'with %s = ...'",
		            what, name, effect, effect);
	}
	check_error(c, line, column,
	            "%s '%s' uses effect '%s', which is not available in '%s'; add '/ %s' to its signature or handle it with 'with %s = ...'",
	            what, name, effect, c->func->name, effect, effect);
}

static struct type_ref check_call(struct checker *c, struct expression *expr)
{
	struct expression *callee = expr->call_expression.callee;
	struct function_decl *fn = NULL;
	bool is_drop = callee->type == EXPR_IDENT &&
	               strcmp(callee->ident_expression.name, "drop") == 0;
	bool is_print = callee->type == EXPR_IDENT &&
	                strcmp(callee->ident_expression.name, "print") == 0;
	char call_name[2 * MAX_IDENT_LEN + 2] = "";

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
		if (recv->type == EXPR_IDENT && !lookup_binding(c, recv->ident_expression.name)) {
			effect = module__lookup_effect(c->mod, recv->ident_expression.name);
		}
		if (recv->type == EXPR_IDENT && strcmp(recv->ident_expression.name, "str") == 0 &&
		    !lookup_binding(c, "str") && !lookup_type(c, "str")) {
			check_error(c, expr->line, expr->column,
			            "type 'str' has no method '%s'", member);
		}
		if (effect) {
			/* Operation call: requires the effect itself. */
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
			for (int i = 0; i < expr->call_expression.argc; i++) {
				struct expression *arg = expr->call_expression.args[i];
				struct type_ref arg_type = check_expr(c, arg);
				if (type_moves(c, &arg_type)) {
					consume_if_ident(c, arg);
				}
			}
			return op->return_type;
		}
		if (recv->type == EXPR_IDENT &&
		    (recv_type = lookup_type(c, recv->ident_expression.name))) {
			/* Type method: nothing to check on the receiver side. */
		} else {
			struct type_ref rt = check_expr(c, recv);
			check_linear_temporary(c, recv, &rt);
			if (rt.primitive == TYPE_STRUCT) {
				recv_type = lookup_type(c, rt.struct_name);
			}
			if (rt.primitive == TYPE_STR) {
				/* Built-in method of a string. */
				int nr_params = 0;
				struct type_ref ret;
				if (!str_method(member, &nr_params, &ret)) {
					check_error(c, expr->line, expr->column,
					            "type 'str' has no method '%s'", member);
				}
				if (expr->call_expression.argc != nr_params) {
					check_error(c, expr->line, expr->column,
					            "method '%s' of 'str' takes %d argument(s), but %d given",
					            member, nr_params, expr->call_expression.argc);
				}
				for (int i = 0; i < expr->call_expression.argc; i++) {
					struct expression *arg = expr->call_expression.args[i];
					struct type_ref at = check_expr(c, arg);
					if (at.primitive != TYPE_UNKNOWN && at.primitive != TYPE_INT_LITERAL &&
					    !type_is_integer(&at)) {
						check_error(c, arg->line, arg->column,
						            "method '%s' of 'str' takes integer arguments, not a value of type '%s'",
						            member, type_ref_name(&at));
					}
				}
				return ret;
			}
		}
		fn = lookup_method(recv_type, member);
		if (fn) {
			snprintf(call_name, sizeof(call_name), "%s.%s", recv_type->name, member);
		}
	} else if (callee->type == EXPR_IDENT && !is_drop) {
		fn = lookup_function(c, callee->ident_expression.name);
		snprintf(call_name, sizeof(call_name), "%s", callee->ident_expression.name);
	} else if (!is_drop) {
		check_expr(c, callee);
	}

	if (is_drop) {
		if (expr->call_expression.argc != 1) {
			check_error(c, expr->line, expr->column,
			            "drop() takes exactly one argument");
		}
		struct expression *arg = expr->call_expression.args[0];
		struct type_ref arg_type = check_expr(c, arg);
		switch (type_universe(c, &arg_type)) {
		case UNIV_FREE:
			check_error(c, arg->line, arg->column,
			            "drop() requires an Affine value");
		case UNIV_LINEAR:
			check_error(c, arg->line, arg->column,
			            "cannot drop() a Linear value; it must be consumed explicitly");
		case UNIV_AFFINE:
			break;
		}
		consume_if_ident(c, arg);
		return free_type();
	}

	for (int i = 0; i < expr->call_expression.argc; i++) {
		struct expression *arg = expr->call_expression.args[i];
		struct type_ref arg_type = check_expr(c, arg);
		if (type_moves(c, &arg_type)) {
			consume_if_ident(c, arg);
		}
		if (is_print && !fn && arg_type.primitive != TYPE_UNKNOWN &&
		    arg_type.primitive != TYPE_STR) {
			check_error(c, arg->line, arg->column,
			            "print takes a 'str', not %s",
			            arg_type.primitive == TYPE_INT_LITERAL ? "an integer" :
			            type_ref_name(&arg_type));
		}
	}
	if (is_print && !fn && expr->call_expression.argc != 1) {
		check_error(c, expr->line, expr->column, "print takes exactly one argument");
	}

	/* The prelude's `print` writes to standard output. */
	if (is_print && !fn) {
		require_effect(c, BUILTIN_EFFECT_STDIO, expr->line, expr->column, "call to", "print");
	}

	if (fn) {
		for (int i = 0; i < fn->nr_effects; i++) {
			require_effect(c, fn->effects[i].name, expr->line, expr->column,
			               "call to", call_name);
		}
		return fn->return_type;
	}
	return free_type();
}

static struct type_ref struct_type_ref(const char *name)
{
	struct type_ref t = {0};
	t.primitive = TYPE_STRUCT;
	strncpy(t.struct_name, name, MAX_IDENT_LEN - 1);
	t.struct_name[MAX_IDENT_LEN - 1] = '\0';
	return t;
}

/*
 * Checks an expression whose value is used. A call to a function without a
 * return type has no value, so it is rejected here; only an expression
 * statement may hold one, and it goes through check_expr_any.
 */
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
	switch (expr->type) {
	case EXPR_IDENT: {
		struct binding *b = lookup_binding(c, expr->ident_expression.name);
		if (!b) {
			/* Unknown identifier — could be a type or function name.
			 * Defer to the C backend. */
			return free_type();
		}
		if (b->handling > 0) {
			check_error(c, expr->line, expr->column,
			            "'%s' is in use as a handler and cannot be accessed inside the 'with' block",
			            expr->ident_expression.name);
		}
		if (type_moves(c, &b->type) && b->is_consumed) {
			check_error(c, expr->line, expr->column,
			            "use of moved value '%s'",
			            expr->ident_expression.name);
		}
		return b->type;
	}
	case EXPR_STRING:
		return primitive_type_ref(TYPE_STR);
	case EXPR_INDEX: {
		struct expression *obj = expr->index_expression.object;
		struct expression *index = expr->index_expression.index;
		struct type_ref obj_type = check_expr(c, obj);
		struct type_ref index_type = check_expr(c, index);
		if (index_type.primitive != TYPE_UNKNOWN && index_type.primitive != TYPE_INT_LITERAL &&
		    !type_is_integer(&index_type)) {
			check_error(c, index->line, index->column,
			            "an index must be an integer, not a value of type '%s'",
			            type_ref_name(&index_type));
		}
		if (obj_type.primitive == TYPE_STR) {
			return primitive_type_ref(TYPE_U8);
		}
		if (obj_type.primitive != TYPE_UNKNOWN) {
			check_error(c, obj->line, obj->column,
			            "cannot index a value of type '%s': only a 'str' is indexed",
			            obj_type.primitive == TYPE_INT_LITERAL ? "integer" :
			            type_ref_name(&obj_type));
		}
		return free_type();
	}
	case EXPR_INTEGER:
		return primitive_type_ref(TYPE_INT_LITERAL);
	case EXPR_BOOL:
		return primitive_type_ref(TYPE_BOOL);
	case EXPR_UNARY: {
		struct type_ref operand = check_expr(c, expr->unary_expression.operand);
		if (strcmp(expr->unary_expression.op, "!") == 0) {
			return primitive_type_ref(TYPE_BOOL);
		}
		return operand;
	}
	case EXPR_CAST: {
		const struct type_ref *target = &expr->cast_expression.type;
		struct type_ref operand = check_expr(c, expr->cast_expression.operand);
		if (!type_is_integer(target)) {
			check_error(c, expr->line, expr->column,
			            "cannot cast to '%s': a cast converts between integer types",
			            type_ref_name(target));
		}
		/* An operand whose type is not determined is left to the C backend. */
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
		struct type_ref left = check_expr(c, expr->binary_expression.left);
		struct type_ref right = check_expr(c, expr->binary_expression.right);
		const char *op = expr->binary_expression.op;
		if (left.primitive == TYPE_STR || right.primitive == TYPE_STR) {
			/* Strings concatenate with `+` and compare with `==` and `!=`. */
			struct expression *other_expr = left.primitive == TYPE_STR
			                                        ? expr->binary_expression.right
			                                        : expr->binary_expression.left;
			struct type_ref *other = left.primitive == TYPE_STR ? &right : &left;
			if (strcmp(op, "+") != 0 && strcmp(op, "==") != 0 && strcmp(op, "!=") != 0) {
				check_error(c, expr->line, expr->column,
				            "operator '%s' is not defined for 'str'", op);
			}
			if (other->primitive != TYPE_UNKNOWN && other->primitive != TYPE_STR) {
				check_error(c, other_expr->line, other_expr->column,
				            "operator '%s' needs a 'str' on both sides, not %s", op,
				            other->primitive == TYPE_INT_LITERAL ? "an integer" :
				            type_ref_name(other));
			}
			return primitive_type_ref(strcmp(op, "+") == 0 ? TYPE_STR : TYPE_BOOL);
		}
		if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
		    strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
		    strcmp(op, ">") == 0 || strcmp(op, ">=") == 0 ||
		    strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
			return primitive_type_ref(TYPE_BOOL);
		}
		/* Arithmetic has the type of its operands; an integer literal
		 * takes the type of the other operand. Operands of two different
		 * types are left to the C backend. */
		if (left.primitive == TYPE_INT_LITERAL) {
			return right;
		}
		if (right.primitive == TYPE_INT_LITERAL || type_ref__equal(&left, &right)) {
			return left;
		}
		return free_type();
	}
	case EXPR_FIELD_ACCESS: {
		struct expression *obj = expr->field_access_expression.object;
		if (obj->type == EXPR_IDENT && !lookup_binding(c, obj->ident_expression.name)) {
			/* `Enum.Variant` constructs a unit variant of the enum. */
			struct type_decl *e = lookup_type(c, obj->ident_expression.name);
			if (e && e->kind == TYPE_KIND_ENUM) {
				return struct_type_ref(e->name);
			}
		}
		struct type_ref obj_type = check_expr(c, expr->field_access_expression.object);
		check_linear_temporary(c, expr->field_access_expression.object, &obj_type);
		struct field_decl *fd = lookup_struct_field(c, &obj_type,
		                                            expr->field_access_expression.field_name);
		if (fd && type_moves(c, &fd->type)) {
			check_error(c, expr->line, expr->column,
			            "cannot access %s field '%s' by '.'; use match to destructure",
			            universe_name(type_universe(c, &fd->type)),
			            expr->field_access_expression.field_name);
		}
		if (fd) {
			return fd->type;
		}
		return free_type();
	}
	case EXPR_CALL:
		return check_call(c, expr);
	case EXPR_STRUCT_LITERAL: {
		for (int i = 0; i < expr->struct_literal_expression.nr_fields; i++) {
			struct expression *v = expr->struct_literal_expression.fields[i].value;
			struct type_ref vt = check_expr(c, v);
			if (type_moves(c, &vt)) {
				consume_if_ident(c, v);
			}
		}
		return struct_type_ref(expr->struct_literal_expression.type_name);
	}
	case EXPR_ENUM_CONSTRUCTOR: {
		for (int i = 0; i < expr->enum_constructor_expression.nr_fields; i++) {
			struct expression *v = expr->enum_constructor_expression.fields[i].value;
			struct type_ref vt = check_expr(c, v);
			if (type_moves(c, &vt)) {
				consume_if_ident(c, v);
			}
		}
		return struct_type_ref(expr->enum_constructor_expression.enum_name);
	}
	}
	return free_type();
}

static void check_if(struct checker *c, struct if_statement *iff)
{
	check_expr(c, iff->condition);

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
		return strcmp(subject_decl->name, name) == 0 ? &subject_decl->variants[0] : NULL;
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
	if (type_moves(c, &st)) {
		consume_if_ident(c, m->subject);
	}

	struct type_decl *subject_decl = NULL;
	if (st.primitive == TYPE_STRUCT) {
		subject_decl = lookup_type(c, st.struct_name);
	}

	struct snap pre;
	snap_take(c, &pre);

	struct snap post[MAX_ARMS];
	bool terminates[MAX_ARMS] = {0};

	for (int i = 0; i < m->nr_arms; i++) {
		struct match_arm *arm = &m->arms[i];
		push_scope(c);

		struct variant_decl *v = find_pattern_shape(subject_decl, arm->variant_name);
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
				for (int k = 0; k < v->nr_fields; k++) {
					if (strcmp(v->fields[k].name, fname) == 0) {
						add_binding(c, bname, v->fields[k].type, false,
						            m->subject->line, m->subject->column);
						break;
					}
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
	check_expr(c, w->condition);
	check_loop_state(c, &entry, w->condition->line, w->condition->column, "a loop condition");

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
 * `with E = b, ... { block }`: each `b` must be a handler for `E`. Inside
 * the block the effects are available and the handler bindings are
 * inaccessible by name, so each handler has one user at a time.
 */
static void check_with(struct checker *c, struct with_statement *w)
{
	struct binding *bindings[MAX_EFFECTS];

	for (int i = 0; i < w->nr_handlers; i++) {
		struct handler_binding *h = &w->handlers[i];

		if (effect_is_builtin(h->effect)) {
			check_error(c, h->line, h->column,
			            "built-in effect '%s' cannot be handled; only 'main' provides it",
			            h->effect);
		}
		struct effect_decl *effect = module__lookup_effect(c->mod, h->effect);
		if (!effect) {
			check_error(c, h->line, h->column, "unknown effect '%s'", h->effect);
		}

		struct binding *b = lookup_binding(c, h->binding);
		if (strcmp(h->binding, "self") == 0 || (b && b->is_borrow)) {
			check_error(c, h->line, h->column, "'self' cannot be used as a handler");
		}
		if (!b) {
			check_error(c, h->line, h->column,
			            "unknown binding '%s' in 'with' statement; a handler must be a local binding or parameter",
			            h->binding);
		}
		if (b->handling > 0) {
			check_error(c, h->line, h->column,
			            "'%s' is in use as a handler and cannot be accessed inside the 'with' block",
			            h->binding);
		}
		if (type_moves(c, &b->type) && b->is_consumed) {
			check_error(c, h->line, h->column, "use of moved value '%s'", h->binding);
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
			            "handler '%s' must be a 'var' binding: operation '%s.%s' is implemented by a '&!self' method",
			            h->binding, effect->name, mut_op);
		}
		bindings[i] = b;
	}

	if (c->nr_handled + w->nr_handlers > MAX_HANDLED) {
		error("'with' statements nested too deeply");
	}
	for (int i = 0; i < w->nr_handlers; i++) {
		bindings[i]->handling++;
		c->handled[c->nr_handled++] = w->handlers[i].effect;
	}

	push_scope(c);
	check_block(c, w->body);
	if (!body_terminates(w->body)) {
		check_scope_exit(c);
	}
	pop_scope(c);

	for (int i = 0; i < w->nr_handlers; i++) {
		bindings[i]->handling--;
	}
	c->nr_handled -= w->nr_handlers;
}

static void check_not_effect_type(struct checker *c, const char *path,
                                  const struct type_ref *ty, int line, int column);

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

	if (init_type->primitive == TYPE_INT_LITERAL) {
		if (ann->primitive == TYPE_BOOL || ann->primitive == TYPE_STRUCT ||
		    ann->primitive == TYPE_STR) {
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

	if (!type_ref__equal(ann, init_type)) {
		check_error(c, init->line, init->column,
		            "%s binding '%s' is annotated '%s' but its initializer has type '%s'",
		            keyword, name, type_ref_name(ann), type_ref_name(init_type));
	}
}

static void check_statement(struct checker *c, struct statement *stmt)
{
	switch (stmt->type) {
	case STMT_LET:
	case STMT_VAR: {
		struct type_ref rt = check_expr(c, stmt->binding_statement.initializer);
		if (type_moves(c, &rt)) {
			consume_if_ident(c, stmt->binding_statement.initializer);
		}
		if (stmt->binding_statement.has_type) {
			check_annotation(c, stmt, &rt);
			rt = stmt->binding_statement.type;
		} else if (rt.primitive == TYPE_INT_LITERAL) {
			/* An integer literal with no annotation is an i32. */
			rt = primitive_type_ref(TYPE_I32);
		}
		add_binding(c, stmt->binding_statement.name, rt, stmt->type == STMT_VAR,
		            stmt->line, stmt->column);
		break;
	}
	case STMT_ASSIGN: {
		struct expression *lhs = stmt->assign_statement.lhs;
		if (lhs->type == EXPR_IDENT) {
			struct binding *b = lookup_binding(c, lhs->ident_expression.name);
			if (b && type_moves(c, &b->type)) {
				check_error(c, lhs->line, lhs->column,
				            "cannot assign to %s binding",
				            universe_name(type_universe(c, &b->type)));
			}
		}
		check_expr(c, lhs);
		if (lhs->type == EXPR_INDEX) {
			check_error(c, lhs->line, lhs->column,
			            "cannot assign to a byte of a 'str'; strings are immutable");
		}
		struct type_ref rt = check_expr(c, stmt->assign_statement.rhs);
		if (type_moves(c, &rt)) {
			consume_if_ident(c, stmt->assign_statement.rhs);
		}
		break;
	}
	case STMT_RETURN: {
		/* A function without a return type has a bare `return`. */
		if (stmt->return_statement.expr) {
			struct type_ref rt = check_expr(c, stmt->return_statement.expr);
			if (type_moves(c, &rt)) {
				consume_if_ident(c, stmt->return_statement.expr);
			}
		}
		check_return(c, stmt);
		break;
	}
	case STMT_EXPRESSION: {
		struct expression *e = stmt->expression_statement.expr;
		struct type_ref t = check_expr_any(c, e);
		if (type_is_linear(c, &t)) {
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

static void check_function(struct checker *c, struct function_decl *func,
                           const char *self_type_name)
{
	c->path = func->path[0] ? func->path : c->mod->path;
	c->func = func;
	c->is_main = !self_type_name && strcmp(func->name, "main") == 0;
	c->loop = NULL;
	c->nr_handled = 0;
	for (int i = 0; i < func->nr_effects; i++) {
		struct effect_ref *ref = &func->effects[i];
		c->effect_used[i] = false;
		if (!effect_is_builtin(ref->name) && !module__lookup_effect(c->mod, ref->name)) {
			check_error(c, ref->line, ref->column, "unknown effect '%s'", ref->name);
		}
	}
	push_scope(c);
	if (func->has_self && self_type_name) {
		struct binding *b = add_binding(c, "self",
		                                struct_type_ref(self_type_name),
		                                func->self_mut, 0, 0);
		b->is_borrow = true;
	}
	for (int i = 0; i < func->nr_params; i++) {
		add_binding(c, func->params[i].name, func->params[i].type, false,
		            func->params[i].line, func->params[i].column);
	}
	check_block(c, func->body);
	if (!body_terminates(func->body)) {
		check_scope_exit(c);
	}
	pop_scope(c);

	/* An effect clause is exact: it may not name an effect no call requires. */
	for (int i = 0; i < func->nr_effects; i++) {
		struct effect_ref *ref = &func->effects[i];
		if (!c->effect_used[i]) {
			check_error(c, ref->line, ref->column,
			            "effect '%s' is named in the effect clause of '%s' but never used; remove it",
			            ref->name, func->name);
		}
	}
}

/* An effect is not a type: its name may not appear as a type reference. */
static void check_not_effect_type(struct checker *c, const char *path,
                                  const struct type_ref *ty, int line, int column)
{
	if (ty->primitive != TYPE_STRUCT) {
		return;
	}
	if (effect_is_builtin(ty->struct_name) || module__lookup_effect(c->mod, ty->struct_name)) {
		if (line == 0) {
			/* Field declarations carry no source position. */
			error("%s: error: effect '%s' is not a type",
			      path[0] ? path : c->mod->path, ty->struct_name);
		}
		error("%s:%d:%d: error: effect '%s' is not a type",
		      path[0] ? path : c->mod->path, line, column, ty->struct_name);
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

/* Effects share a namespace with types, and built-in effect names are taken. */
static void check_effect_decls(struct checker *c)
{
	for (int i = 0; i < c->mod->nr_effects; i++) {
		struct effect_decl *e = c->mod->effects[i];
		const char *path = e->path[0] ? e->path : c->mod->path;
		if (effect_is_builtin(e->name)) {
			error("%s:%d:%d: error: '%s' is a built-in effect and cannot be declared",
			      path, e->line, e->column, e->name);
		}
		if (lookup_type(c, e->name)) {
			error("%s:%d:%d: error: effect '%s' has the same name as a type",
			      path, e->line, e->column, e->name);
		}
		for (int j = 0; j < e->nr_operations; j++) {
			check_signature_types(c, e->path, e->operations[j]);
		}
	}
	for (int i = 0; i < c->mod->nr_functions; i++) {
		check_signature_types(c, c->mod->functions[i]->path, c->mod->functions[i]);
	}
	for (int i = 0; i < c->mod->nr_types; i++) {
		struct type_decl *t = c->mod->types[i];
		if (effect_is_builtin(t->name)) {
			error("%s: error: type '%s' has the name of a built-in effect",
			      t->path[0] ? t->path : c->mod->path, t->name);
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
			if (strictest <= t->universe) {
				continue;
			}
			if (t->universe_explicit) {
				error("%s: error: type '%s' has %s field; cannot annotate as %s",
				      t->path[0] ? t->path : c->mod->path, t->name,
				      universe_noun(strictest), universe_name(t->universe));
			}
			t->universe = strictest;
			changed = true;
		}
	}
}

void check_module(struct module *mod)
{
	struct checker c = { .mod = mod, .scope = NULL, .path = mod->path };
	finalize_universes(&c);
	check_effect_decls(&c);
	for (int i = 0; i < mod->nr_functions; i++) {
		check_function(&c, mod->functions[i], NULL);
	}
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		for (int j = 0; j < t->nr_methods; j++) {
			check_function(&c, t->methods[j], t->name);
		}
	}
}

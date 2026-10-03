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
 * about moves: unknown identifiers, mismatched arities, and other
 * shape issues are still left to the C backend's diagnostics. Only the
 * move discipline is enforced here.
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
	int line;
	int column;
};

struct scope {
	struct binding bindings[MAX_BINDINGS_PER_SCOPE];
	int nr_bindings;
	struct scope *parent;
};

struct checker {
	struct module *mod;
	struct scope *scope;
	const char *path;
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

static struct type_ref free_type(void)
{
	struct type_ref t = {0};
	t.primitive = TYPE_U64;
	return t;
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
		return true;
	case STMT_IF:
		return stmt->if_statement.else_body
		    && body_terminates(stmt->if_statement.then_body)
		    && body_terminates(stmt->if_statement.else_body);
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

static struct type_ref check_call(struct checker *c, struct expression *expr)
{
	struct expression *callee = expr->call_expression.callee;
	struct function_decl *fn = NULL;
	bool is_drop = callee->type == EXPR_IDENT &&
	               strcmp(callee->ident_expression.name, "drop") == 0;

	if (callee->type == EXPR_FIELD_ACCESS) {
		/*
		 * Method call. The receiver may be a type name (`Point.origin()`)
		 * or a value expression (`p.translate(...)`). Type names aren't
		 * bindings, so don't walk them through check_expr.
		 */
		struct expression *recv = callee->field_access_expression.object;
		struct type_decl *recv_type = NULL;
		if (recv->type == EXPR_IDENT &&
		    (recv_type = lookup_type(c, recv->ident_expression.name))) {
			/* Type method: nothing to check on the receiver side. */
		} else {
			struct type_ref rt = check_expr(c, recv);
			check_linear_temporary(c, recv, &rt);
			if (rt.primitive == TYPE_STRUCT) {
				recv_type = lookup_type(c, rt.struct_name);
			}
		}
		fn = lookup_method(recv_type, callee->field_access_expression.field_name);
	} else if (callee->type == EXPR_IDENT && !is_drop) {
		fn = lookup_function(c, callee->ident_expression.name);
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
	}

	if (fn) {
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

static struct type_ref check_expr(struct checker *c, struct expression *expr)
{
	switch (expr->type) {
	case EXPR_IDENT: {
		struct binding *b = lookup_binding(c, expr->ident_expression.name);
		if (!b) {
			/* Unknown identifier — could be a type or function name.
			 * Defer to the C backend. */
			return free_type();
		}
		if (type_moves(c, &b->type) && b->is_consumed) {
			check_error(c, expr->line, expr->column,
			            "use of moved value '%s'",
			            expr->ident_expression.name);
		}
		return b->type;
	}
	case EXPR_STRING:
	case EXPR_INTEGER:
	case EXPR_BOOL:
		return free_type();
	case EXPR_UNARY:
		check_expr(c, expr->unary_expression.operand);
		return free_type();
	case EXPR_BINARY:
		check_expr(c, expr->binary_expression.left);
		check_expr(c, expr->binary_expression.right);
		return free_type();
	case EXPR_FIELD_ACCESS: {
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

static void check_statement(struct checker *c, struct statement *stmt)
{
	switch (stmt->type) {
	case STMT_LET:
	case STMT_VAR: {
		struct type_ref rt = check_expr(c, stmt->binding_statement.initializer);
		if (type_moves(c, &rt)) {
			consume_if_ident(c, stmt->binding_statement.initializer);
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
		struct type_ref rt = check_expr(c, stmt->assign_statement.rhs);
		if (type_moves(c, &rt)) {
			consume_if_ident(c, stmt->assign_statement.rhs);
		}
		break;
	}
	case STMT_RETURN: {
		struct type_ref rt = check_expr(c, stmt->return_statement.expr);
		if (type_moves(c, &rt)) {
			consume_if_ident(c, stmt->return_statement.expr);
		}
		check_return(c, stmt);
		break;
	}
	case STMT_EXPRESSION: {
		struct expression *e = stmt->expression_statement.expr;
		struct type_ref t = check_expr(c, e);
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

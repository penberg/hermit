#include "hc.h"

#include <stdlib.h>
#include <string.h>

struct module *module__new(void)
{
	struct module *mod = malloc(sizeof(*mod));
	if (!mod) {
		error("out of memory");
	}
	memset(mod, 0, sizeof(*mod));
	return mod;
}

void module__delete(struct module *mod)
{
	for (int i = 0; i < mod->nr_functions; i++) {
		if (mod->functions[i]) {
			function_decl__delete(mod->functions[i]);
		}
	}
	for (int i = 0; i < mod->nr_types; i++) {
		if (mod->types[i]) {
			type_decl__delete(mod->types[i]);
		}
	}
	for (int i = 0; i < mod->nr_effects; i++) {
		if (mod->effects[i]) {
			effect_decl__delete(mod->effects[i]);
		}
	}
	free(mod->imports);
	free(mod->functions);
	free(mod->types);
	free(mod->effects);
	free(mod);
}

void module__add_function(struct module *mod, struct function_decl *func)
{
	mod->functions = realloc(mod->functions, sizeof(struct function_decl *) * (mod->nr_functions + 1));
	if (!mod->functions) {
		error("out of memory");
	}
	mod->functions[mod->nr_functions++] = func;
}

void module__add_import(struct module *mod, const char *name)
{
	mod->imports = realloc(mod->imports, sizeof(struct import_decl) * (mod->nr_imports + 1));
	if (!mod->imports) {
		error("out of memory");
	}
	strncpy(mod->imports[mod->nr_imports].name, name, MAX_IDENT_LEN - 1);
	mod->imports[mod->nr_imports].name[MAX_IDENT_LEN - 1] = '\0';
	mod->nr_imports++;
}

void module__add_type(struct module *mod, struct type_decl *t)
{
	mod->types = realloc(mod->types, sizeof(struct type_decl *) * (mod->nr_types + 1));
	if (!mod->types) {
		error("out of memory");
	}
	mod->types[mod->nr_types++] = t;
}

bool module__has_type(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_types; i++) {
		if (strcmp(mod->types[i]->name, name) == 0) {
			return true;
		}
	}
	return false;
}

void module__add_effect(struct module *mod, struct effect_decl *e)
{
	mod->effects = realloc(mod->effects, sizeof(struct effect_decl *) * (mod->nr_effects + 1));
	if (!mod->effects) {
		error("out of memory");
	}
	mod->effects[mod->nr_effects++] = e;
}

struct effect_decl *module__lookup_effect(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_effects; i++) {
		if (strcmp(mod->effects[i]->name, name) == 0) {
			return mod->effects[i];
		}
	}
	return NULL;
}

struct effect_decl *effect_decl__new(void)
{
	struct effect_decl *e = malloc(sizeof(*e));
	if (!e) {
		error("out of memory");
	}
	memset(e, 0, sizeof(*e));
	return e;
}

void effect_decl__delete(struct effect_decl *e)
{
	for (int i = 0; i < e->nr_operations; i++) {
		function_decl__delete(e->operations[i]);
	}
	free(e);
}

struct function_decl *effect_decl__lookup_operation(struct effect_decl *e, const char *name)
{
	for (int i = 0; i < e->nr_operations; i++) {
		if (strcmp(e->operations[i]->name, name) == 0) {
			return e->operations[i];
		}
	}
	return NULL;
}

bool type_ref__equal(const struct type_ref *a, const struct type_ref *b)
{
	if (a->primitive != b->primitive) {
		return false;
	}
	return a->primitive != TYPE_STRUCT || strcmp(a->struct_name, b->struct_name) == 0;
}

bool str_method(const char *name, int *nr_params, struct type_ref *ret)
{
	struct type_ref t = {0};
	if (strcmp(name, "len") == 0) {
		*nr_params = 0;
		t.primitive = TYPE_USIZE;
		*ret = t;
		return true;
	}
	if (strcmp(name, "slice") == 0) {
		*nr_params = 2;
		t.primitive = TYPE_STR;
		*ret = t;
		return true;
	}
	return false;
}

bool effect_is_builtin(const char *name)
{
	return strcmp(name, BUILTIN_EFFECT_STDIO) == 0;
}

bool function_decl__has_effect(const struct function_decl *f, const char *name)
{
	for (int i = 0; i < f->nr_effects; i++) {
		if (strcmp(f->effects[i].name, name) == 0) {
			return true;
		}
	}
	return false;
}

struct function_decl *type_decl__handler_method(struct type_decl *t, struct function_decl *op)
{
	for (int i = 0; i < t->nr_methods; i++) {
		struct function_decl *m = t->methods[i];
		if (strcmp(m->name, op->name) != 0) {
			continue;
		}
		if (!m->has_self || m->nr_effects != 0 || m->nr_params != op->nr_params ||
		    !type_ref__equal(&m->return_type, &op->return_type)) {
			return NULL;
		}
		for (int j = 0; j < m->nr_params; j++) {
			if (!type_ref__equal(&m->params[j].type, &op->params[j].type)) {
				return NULL;
			}
		}
		return m;
	}
	return NULL;
}

bool type_decl__handles(struct type_decl *t, struct effect_decl *e)
{
	for (int i = 0; i < e->nr_operations; i++) {
		if (!type_decl__handler_method(t, e->operations[i])) {
			return false;
		}
	}
	return true;
}

struct type_decl *type_decl__new(void)
{
	struct type_decl *t = malloc(sizeof(*t));
	if (!t) {
		error("out of memory");
	}
	memset(t, 0, sizeof(*t));
	return t;
}

void type_decl__delete(struct type_decl *t)
{
	for (int i = 0; i < t->nr_methods; i++) {
		function_decl__delete(t->methods[i]);
	}
	free(t);
}

struct function_decl *function_decl__new(void)
{
	struct function_decl *f = malloc(sizeof(*f));
	if (!f) {
		error("out of memory");
	}
	memset(f, 0, sizeof(*f));
	return f;
}

static void statement_list__delete(struct statement *stmt)
{
	while (stmt) {
		struct statement *next = stmt->next;
		statement__delete(stmt);
		stmt = next;
	}
}

void function_decl__delete(struct function_decl *f)
{
	statement_list__delete(f->body);
	free(f);
}

struct statement *statement__new(void)
{
	struct statement *stmt = malloc(sizeof(*stmt));
	if (!stmt) {
		error("out of memory");
	}
	memset(stmt, 0, sizeof(*stmt));
	return stmt;
}

void statement__delete(struct statement *stmt)
{
	switch (stmt->type) {
	case STMT_LET:
	case STMT_VAR:
		expression__delete(stmt->binding_statement.initializer);
		break;
	case STMT_ASSIGN:
		expression__delete(stmt->assign_statement.lhs);
		expression__delete(stmt->assign_statement.rhs);
		break;
	case STMT_IF:
		expression__delete(stmt->if_statement.condition);
		statement_list__delete(stmt->if_statement.then_body);
		statement_list__delete(stmt->if_statement.else_body);
		break;
	case STMT_WHILE:
		expression__delete(stmt->while_statement.condition);
		statement_list__delete(stmt->while_statement.body);
		break;
	case STMT_BREAK:
	case STMT_CONTINUE:
		break;
	case STMT_MATCH:
		expression__delete(stmt->match_statement.subject);
		for (int i = 0; i < stmt->match_statement.nr_arms; i++) {
			statement_list__delete(stmt->match_statement.arms[i].body);
		}
		break;
	case STMT_WITH:
		statement_list__delete(stmt->with_statement.body);
		break;
	case STMT_RETURN:
		expression__delete(stmt->return_statement.expr);
		break;
	case STMT_EXPRESSION:
		expression__delete(stmt->expression_statement.expr);
		break;
	}
	free(stmt);
}

struct expression *expression__new(void)
{
	struct expression *expr = malloc(sizeof(*expr));
	if (!expr) {
		error("out of memory");
	}
	memset(expr, 0, sizeof(*expr));
	return expr;
}

void expression__delete(struct expression *expr)
{
	if (!expr) {
		return;
	}

	switch (expr->type) {
	case EXPR_CALL:
		expression__delete(expr->call_expression.callee);
		for (int i = 0; i < expr->call_expression.argc; i++) {
			expression__delete(expr->call_expression.args[i]);
		}
		break;
	case EXPR_UNARY:
		expression__delete(expr->unary_expression.operand);
		break;
	case EXPR_CAST:
		expression__delete(expr->cast_expression.operand);
		break;
	case EXPR_INDEX:
		expression__delete(expr->index_expression.object);
		expression__delete(expr->index_expression.index);
		break;
	case EXPR_BINARY:
		expression__delete(expr->binary_expression.left);
		expression__delete(expr->binary_expression.right);
		break;
	case EXPR_STRUCT_LITERAL:
		for (int i = 0; i < expr->struct_literal_expression.nr_fields; i++) {
			expression__delete(expr->struct_literal_expression.fields[i].value);
		}
		break;
	case EXPR_ENUM_CONSTRUCTOR:
		for (int i = 0; i < expr->enum_constructor_expression.nr_fields; i++) {
			expression__delete(expr->enum_constructor_expression.fields[i].value);
		}
		break;
	case EXPR_FIELD_ACCESS:
		expression__delete(expr->field_access_expression.object);
		break;
	case EXPR_IDENT:
	case EXPR_STRING:
	case EXPR_INTEGER:
	case EXPR_BOOL:
		break;
	}

	free(expr);
}

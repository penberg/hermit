#include "hc.h"

#include <stdlib.h>
#include <string.h>

static struct array_len_entry *array_len_entries;
static int nr_array_len_entries;

int array_len_expr__register(struct expression *expr, const char *path,
                             bool import_c, bool import_unsafe)
{
	array_len_entries = realloc(array_len_entries,
	                            sizeof(*array_len_entries) * (nr_array_len_entries + 1));
	if (!array_len_entries) {
		error("out of memory");
	}
	int id = nr_array_len_entries++;
	struct array_len_entry *e = &array_len_entries[id];
	memset(e, 0, sizeof(*e));
	e->expr = expr;
	if (path) {
		snprintf(e->path, sizeof(e->path), "%s", path);
	}
	e->import_c = import_c;
	e->import_unsafe = import_unsafe;
	return id;
}

const struct array_len_entry *array_len_expr__get(int id)
{
	if (id < 0 || id >= nr_array_len_entries) {
		return NULL;
	}
	return &array_len_entries[id];
}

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
	for (int i = 0; i < mod->nr_interfaces; i++) {
		if (mod->interfaces[i]) {
			interface_decl__delete(mod->interfaces[i]);
		}
	}
	for (int i = 0; i < mod->nr_consts; i++) {
		if (mod->consts[i]) {
			const_decl__delete(mod->consts[i]);
		}
	}
	for (int i = 0; i < mod->nr_c_envs; i++) {
		if (mod->c_envs[i]) {
			c_env__delete(mod->c_envs[i]);
		}
	}
	free(mod->c_headers);
	free(mod->c_envs);
	free(mod->exports);
	free(mod->imports);
	free(mod->functions);
	free(mod->types);
	free(mod->effects);
	free(mod->interfaces);
	free(mod->consts);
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
	strncpy(mod->imports[mod->nr_imports].name, name, sizeof(mod->imports[0].name) - 1);
	mod->imports[mod->nr_imports].name[sizeof(mod->imports[0].name) - 1] = '\0';
	mod->nr_imports++;
}

void module__add_c_header(struct module *mod, const char *header, const char *dir)
{
	for (int i = 0; i < mod->nr_c_headers; i++) {
		if (strcmp(mod->c_headers[i].header, header) == 0 &&
		    strcmp(mod->c_headers[i].dir, dir ? dir : "") == 0) {
			return;
		}
	}
	mod->c_headers = realloc(mod->c_headers,
	                         sizeof(struct c_header_import) * (mod->nr_c_headers + 1));
	if (!mod->c_headers) {
		error("out of memory");
	}
	struct c_header_import *h = &mod->c_headers[mod->nr_c_headers++];
	memset(h, 0, sizeof(*h));
	snprintf(h->header, sizeof(h->header), "%s", header);
	if (dir) {
		snprintf(h->dir, sizeof(h->dir), "%s", dir);
	}
}

void module__add_c_env(struct module *mod, struct c_env *env)
{
	if (!env) {
		return;
	}
	mod->c_envs = realloc(mod->c_envs, sizeof(struct c_env *) * (mod->nr_c_envs + 1));
	if (!mod->c_envs) {
		error("out of memory");
	}
	mod->c_envs[mod->nr_c_envs++] = env;
}

void module__add_export(struct module *mod, const char *name, const char *member,
                        int line, int column)
{
	mod->exports = realloc(mod->exports, sizeof(struct export_item) * (mod->nr_exports + 1));
	if (!mod->exports) {
		error("out of memory");
	}
	struct export_item *item = &mod->exports[mod->nr_exports++];
	memset(item, 0, sizeof(*item));
	strncpy(item->name, name, sizeof(item->name) - 1);
	strncpy(item->member, member, sizeof(item->member) - 1);
	item->line = line;
	item->column = column;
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

void module__add_interface(struct module *mod, struct interface_decl *iface)
{
	mod->interfaces = realloc(mod->interfaces,
	                          sizeof(struct interface_decl *) * (mod->nr_interfaces + 1));
	if (!mod->interfaces) {
		error("out of memory");
	}
	mod->interfaces[mod->nr_interfaces++] = iface;
}

struct interface_decl *module__lookup_interface(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_interfaces; i++) {
		if (strcmp(mod->interfaces[i]->name, name) == 0) {
			return mod->interfaces[i];
		}
	}
	return NULL;
}

struct interface_decl *interface_decl__new(void)
{
	struct interface_decl *iface = malloc(sizeof(*iface));
	if (!iface) {
		error("out of memory");
	}
	memset(iface, 0, sizeof(*iface));
	return iface;
}

void interface_decl__delete(struct interface_decl *iface)
{
	for (int i = 0; i < iface->nr_methods; i++) {
		function_decl__delete(iface->methods[i]);
	}
	free(iface);
}

struct function_decl *interface_decl__lookup_method(struct interface_decl *iface, const char *name)
{
	for (int i = 0; i < iface->nr_methods; i++) {
		if (strcmp(iface->methods[i]->name, name) == 0) {
			return iface->methods[i];
		}
	}
	return NULL;
}

void module__add_const(struct module *mod, struct const_decl *cd)
{
	mod->consts = realloc(mod->consts,
	                      sizeof(struct const_decl *) * (mod->nr_consts + 1));
	if (!mod->consts) {
		error("out of memory");
	}
	mod->consts[mod->nr_consts++] = cd;
}

struct const_decl *module__lookup_const(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_consts; i++) {
		if (strcmp(mod->consts[i]->name, name) == 0) {
			return mod->consts[i];
		}
	}
	return NULL;
}

void const_val__free(struct const_val *val)
{
	if (!val) {
		return;
	}
	for (int i = 0; i < val->nr_fields; i++) {
		const_val__free(&val->fields[i]);
	}
	free(val->fields);
	val->fields = NULL;
	val->nr_fields = 0;
}

struct const_val const_val__clone(const struct const_val *val)
{
	struct const_val copy = *val;
	if (val->nr_fields > 0) {
		copy.fields = malloc(sizeof(struct const_val) * (size_t)val->nr_fields);
		if (!copy.fields) {
			error("out of memory");
		}
		for (int i = 0; i < val->nr_fields; i++) {
			copy.fields[i] = const_val__clone(&val->fields[i]);
		}
	} else {
		copy.fields = NULL;
	}
	return copy;
}

struct const_decl *const_decl__new(void)
{
	struct const_decl *cd = malloc(sizeof(*cd));
	if (!cd) {
		error("out of memory");
	}
	memset(cd, 0, sizeof(*cd));
	return cd;
}

void const_decl__delete(struct const_decl *cd)
{
	if (!cd) {
		return;
	}
	expression__delete(cd->initializer);
	const_val__free(&cd->val);
	free(cd);
}

bool type_ref__equal(const struct type_ref *a, const struct type_ref *b)
{
	if (a->primitive != b->primitive) {
		return false;
	}
	return a->primitive != TYPE_STRUCT || strcmp(a->struct_name, b->struct_name) == 0;
}

bool type_ref__is_primitive_eq(const struct type_ref *ty)
{
	switch (ty->primitive) {
	case TYPE_BOOL:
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
	case TYPE_C_BOOL:
	case TYPE_C_STR:
		return true;
	default:
		return false;
	}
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
		if (!m->has_self || m->self_region[0] ||
		    m->nr_type_params != op->nr_type_params ||
		    m->nr_params != op->nr_params) {
			return NULL;
		}
		struct type_ref op_regs[MAX_TYPE_PARAMS];
		for (int k = 0; k < m->nr_type_params; k++) {
			if (!m->type_params[k].is_region || !op->type_params[k].is_region) {
				return NULL;
			}
			op_regs[k] = type_ref__from_name(op->type_params[k].name);
		}
		struct type_ref m_ret = m->nr_type_params > 0
			? type_ref__subst(&m->return_type, m->type_params, op_regs, m->nr_type_params)
			: m->return_type;
		if (!type_ref__equal(&m_ret, &op->return_type)) {
			return NULL;
		}
		if (m->is_unsafe && !op->is_unsafe) {
			return NULL;
		}
		if (m->nr_effects > 0) {
			return NULL;
		}
		for (int j = 0; j < m->nr_params; j++) {
			struct type_ref m_pt = m->nr_type_params > 0
				? type_ref__subst(&m->params[j].type, m->type_params, op_regs, m->nr_type_params)
				: m->params[j].type;
			char m_reg[MAX_IDENT_LEN];
			snprintf(m_reg, sizeof(m_reg), "%s", m->params[j].region);
			if (m_reg[0] && m->nr_type_params > 0) {
				type_name__subst(m_reg, sizeof(m_reg), m_reg,
				                 m->type_params, op_regs, m->nr_type_params);
			}
			if (m->params[j].is_borrow != op->params[j].is_borrow ||
			    (op->params[j].is_borrow && !op->params[j].is_mut && m->params[j].is_mut) ||
			    strcmp(m_reg, op->params[j].region) != 0 ||
			    !type_ref__equal(&m_pt, &op->params[j].type)) {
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

struct function_decl *type_decl__interface_method(struct type_decl *t, struct function_decl *im)
{
	struct type_param self_param = {0};
	snprintf(self_param.name, sizeof(self_param.name), "Self");
	struct type_ref self_arg = { .primitive = TYPE_STRUCT };
	snprintf(self_arg.struct_name, sizeof(self_arg.struct_name), "%s", t->name);

	struct type_ref expected_ret = type_ref__subst(&im->return_type, &self_param, &self_arg, 1);

	for (int i = 0; i < t->nr_methods; i++) {
		struct function_decl *m = t->methods[i];
		if (strcmp(m->name, im->name) != 0) {
			continue;
		}
		if (m->has_self != im->has_self ||
		    strcmp(m->self_region, im->self_region) != 0 ||
		    m->nr_type_params != im->nr_type_params) {
			return NULL;
		}
		if (im->has_self && !im->self_mut && m->self_mut) {
			return NULL;
		}
		if (m->nr_params != im->nr_params ||
		    !type_ref__equal(&m->return_type, &expected_ret)) {
			return NULL;
		}
		if (m->is_unsafe && !im->is_unsafe) {
			return NULL;
		}
		for (int j = 0; j < m->nr_effects; j++) {
			if (!function_decl__has_effect(im, m->effects[j].name)) {
				return NULL;
			}
		}
		for (int j = 0; j < m->nr_params; j++) {
			struct type_ref expected_param =
				type_ref__subst(&im->params[j].type, &self_param, &self_arg, 1);
			if (m->params[j].is_borrow != im->params[j].is_borrow ||
			    (im->params[j].is_borrow && !im->params[j].is_mut && m->params[j].is_mut) ||
			    strcmp(m->params[j].region, im->params[j].region) != 0 ||
			    !type_ref__equal(&m->params[j].type, &expected_param)) {
				return NULL;
			}
		}
		return m;
	}
	return NULL;
}

bool type_decl__implements(struct type_decl *t, struct interface_decl *iface)
{
	if (t->is_param) {
		for (int i = 0; i < t->nr_interfaces; i++) {
			if (strcmp(t->interfaces[i], iface->name) == 0) {
				return true;
			}
		}
		return false;
	}
	for (int i = 0; i < iface->nr_methods; i++) {
		if (!type_decl__interface_method(t, iface->methods[i])) {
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
	for (int i = 0; i < t->nr_invariants; i++) {
		expression__delete(t->invariants[i]);
	}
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
	for (int i = 0; i < f->nr_requires; i++) {
		expression__delete(f->requires[i]);
	}
	for (int i = 0; i < f->nr_ensures; i++) {
		expression__delete(f->ensures[i]);
	}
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
		for (int i = 0; i < stmt->while_statement.nr_invariants; i++) {
			expression__delete(stmt->while_statement.invariants[i]);
		}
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
		for (int i = 0; i < stmt->with_statement.nr_borrows; i++) {
			expression__delete(stmt->with_statement.borrows[i].target);
		}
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
	case EXPR_ARRAY_LITERAL:
		for (int i = 0; i < expr->array_literal_expression.nr_elements; i++) {
			expression__delete(expr->array_literal_expression.elements[i]);
		}
		free(expr->array_literal_expression.elements);
		expression__delete(expr->array_literal_expression.repeat_value);
		expression__delete(expr->array_literal_expression.repeat_len_expr);
		break;
	case EXPR_INDEX:
		expression__delete(expr->index_expression.object);
		expression__delete(expr->index_expression.index);
		break;
	case EXPR_OLD:
		expression__delete(expr->old_expression.operand);
		break;
	case EXPR_IDENT:
	case EXPR_STRING:
	case EXPR_INTEGER:
	case EXPR_BOOL:
		break;
	}

	free(expr);
}

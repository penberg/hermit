#include "hc.h"

#include <stdlib.h>
#include <string.h>

/*
 * Generics are compiled by instantiation. The checker names each
 * instantiation by its declaration and type arguments, as in `Option<i32>`,
 * and creates it as an ordinary declaration: a copy of the generic one in
 * which the type parameters are replaced. This file has the parts that do
 * not need the checker: the names, the copying, and the final pass that
 * leaves only the instantiations for the emitter.
 */

const char *type_ref__name(const struct type_ref *ty)
{
	switch (ty->primitive) {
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
	case TYPE_C_BOOL: return "C.Bool";
	case TYPE_C_STR: return "C.Str";
	case TYPE_STRUCT: return ty->struct_name;
	case TYPE_VOID: return "no value";
	case TYPE_UNKNOWN: return "unknown";
	case TYPE_INT_LITERAL: return "integer literal";
	case TYPE_STRING_LITERAL: return "string literal";
	}
	return "unknown";
}

struct type_ref type_ref__from_name(const char *name)
{
	struct type_ref ty = {0};
	for (int p = TYPE_BOOL; p < TYPE_STRUCT; p++) {
		ty.primitive = p;
		if (strcmp(type_ref__name(&ty), name) == 0) {
			return ty;
		}
	}
	ty.primitive = TYPE_STRUCT;
	snprintf(ty.struct_name, sizeof(ty.struct_name), "%s", name);
	return ty;
}

bool array_type__split(const char *name, char *elem, size_t elem_size,
                       char *len_str, size_t len_size)
{
	size_t len = strlen(name);
	if (len < 4 || name[0] != '[' || name[len - 1] != ']') {
		return false;
	}
	int angle_depth = 0;
	int bracket_depth = 0;
	const char *semi = NULL;
	for (const char *p = name + 1; p < name + len - 1; p++) {
		if (*p == '<') {
			angle_depth++;
		} else if (*p == '>') {
			angle_depth--;
		} else if (*p == '[') {
			bracket_depth++;
		} else if (*p == ']') {
			bracket_depth--;
		} else if (*p == ';' && angle_depth == 0 && bracket_depth == 0) {
			semi = p;
			break;
		}
	}
	if (!semi || semi == name + 1 || semi == name + len - 2) {
		return false;
	}
	if (elem) {
		snprintf(elem, elem_size, "%.*s", (int)(semi - (name + 1)), name + 1);
	}
	if (len_str) {
		snprintf(len_str, len_size, "%.*s", (int)((name + len - 1) - (semi + 1)), semi + 1);
	}
	return true;
}

bool type_name__split(const char *name, char *base,
                      char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME], int *nr_args)
{
	if (!name || name[0] == '[') {
		return false;
	}
	const char *open = strchr(name, '<');
	size_t len = strlen(name);
	if (!open || len == 0 || name[len - 1] != '>') {
		return false;
	}
	snprintf(base, MAX_TYPE_NAME, "%.*s", (int)(open - name), name);

	int n = 0;
	int depth = 0;
	int bdepth = 0;
	const char *start = open + 1;
	for (const char *p = open + 1; p < name + len; p++) {
		bool last = p == name + len - 1;
		if (*p == '<') {
			depth++;
		} else if (*p == '>' && !last) {
			depth--;
		} else if (*p == '[') {
			bdepth++;
		} else if (*p == ']') {
			bdepth--;
		}
		if ((*p == ',' && depth == 0 && bdepth == 0) || last) {
			if (n >= MAX_TYPE_PARAMS) {
				return false;
			}
			snprintf(args[n++], MAX_TYPE_NAME, "%.*s", (int)(p - start), start);
			start = p + 1;
		}
	}
	*nr_args = n;
	return true;
}

int type_name__depth(const char *name)
{
	int depth = 0;
	int max = 0;
	for (const char *p = name; *p; p++) {
		if (*p == '<' || *p == '[') {
			depth++;
			if (depth > max) {
				max = depth;
			}
		} else if (*p == '>' || *p == ']') {
			depth--;
		}
	}
	return max;
}

/* A C ABI type is named `C.Int`, so a dot is part of a name here. */
static bool is_name_char(char ch)
{
	return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
	       (ch >= '0' && ch <= '9') || ch == '_' || ch == '.';
}

bool type_name__mentions(const char *name, const char *ident)
{
	size_t len = strlen(ident);
	for (const char *p = name; *p;) {
		if (!is_name_char(*p)) {
			p++;
			continue;
		}
		const char *end = p;
		while (is_name_char(*end)) {
			end++;
		}
		if ((size_t)(end - p) == len && strncmp(p, ident, len) == 0) {
			return true;
		}
		p = end;
	}
	return false;
}

bool type_name__subst(char *dst, size_t size, const char *src,
                      const struct type_param *params, const struct type_ref *args, int n)
{
	char buf[MAX_TYPE_NAME * 2];
	size_t out = 0;

	for (const char *p = src; *p;) {
		const char *end = p;
		while (is_name_char(*end)) {
			end++;
		}
		const char *piece = p;
		size_t piece_len = end > p ? (size_t)(end - p) : 1;
		for (int i = 0; i < n && end > p; i++) {
			if (strlen(params[i].name) == piece_len &&
			    strncmp(params[i].name, p, piece_len) == 0) {
				piece = type_ref__name(&args[i]);
				piece_len = strlen(piece);
				break;
			}
		}
		if (out + piece_len >= sizeof(buf)) {
			return false;
		}
		memcpy(buf + out, piece, piece_len);
		out += piece_len;
		p = end > p ? end : p + 1;
	}
	buf[out] = '\0';
	if (out >= size) {
		return false;
	}
	memcpy(dst, buf, out + 1);
	return true;
}

bool type_name__identity(char *out, size_t size, const char *base,
                         const struct type_param *params, int n)
{
	size_t len = strlen(base);
	if (len >= size) {
		return false;
	}
	memcpy(out, base, len + 1);
	for (int i = 0; i < n; i++) {
		/* A separator, the name, and room for the closing `>`. */
		size_t name_len = strlen(params[i].name);
		if (len + 1 + name_len + 1 >= size) {
			return false;
		}
		out[len++] = i ? ',' : '<';
		memcpy(out + len, params[i].name, name_len);
		len += name_len;
	}
	if (n > 0) {
		out[len++] = '>';
	}
	out[len] = '\0';
	return true;
}

/* Names in a copied body were checked to fit when the copy was named. */
static void subst_name(char *name, size_t size, const struct type_param *params,
                       const struct type_ref *args, int n)
{
	if (!type_name__subst(name, size, name, params, args, n)) {
		error("type arguments nest too deeply in '%s'", name);
	}
}

struct type_ref type_ref__subst(const struct type_ref *ty, const struct type_param *params,
                                const struct type_ref *args, int n)
{
	if (ty->primitive != TYPE_STRUCT) {
		return *ty;
	}
	char name[MAX_TYPE_NAME];
	snprintf(name, sizeof(name), "%s", ty->struct_name);
	subst_name(name, sizeof(name), params, args, n);
	return type_ref__from_name(name);
}

struct subst {
	const struct type_param *params;
	const struct type_ref *args;
	int n;
	/* Local names currently in scope that shadow a type parameter name. */
	const char *shadowed[MAX_LOCALS];
	int nr_shadowed;
};

static void subst_push_shadow(struct subst *s, const char *name)
{
	for (int i = 0; i < s->n; i++) {
		if (strcmp(s->params[i].name, name) == 0) {
			if (s->nr_shadowed < MAX_LOCALS) {
				s->shadowed[s->nr_shadowed++] = name;
			}
			return;
		}
	}
}

static bool subst_is_unshadowed_param(const struct subst *s, const char *name)
{
	bool is_param = false;
	for (int i = 0; i < s->n; i++) {
		if (strcmp(s->params[i].name, name) == 0) {
			is_param = true;
			break;
		}
	}
	if (!is_param) {
		return false;
	}
	for (int i = 0; i < s->nr_shadowed; i++) {
		if (strcmp(s->shadowed[i], name) == 0) {
			return false;
		}
	}
	return true;
}

static void subst_type(struct type_ref *ty, const struct subst *s)
{
	*ty = type_ref__subst(ty, s->params, s->args, s->n);
}

static struct statement *statement_list__clone(const struct statement *stmt, struct subst *s);

static struct expression *expression__clone(const struct expression *expr, const struct subst *s)
{
	if (!expr) {
		return NULL;
	}
	struct expression *c = expression__new();
	*c = *expr;

	switch (c->type) {
	case EXPR_IDENT:
		/* A plain identifier may be a local that shares a type
		 * parameter's name; only a name the checker resolved to an
		 * instantiation holds type arguments. */
		if (strchr(c->ident_expression.name, '<')) {
			subst_name(c->ident_expression.name, sizeof(c->ident_expression.name),
			           s->params, s->args, s->n);
		}
		break;
	case EXPR_STRING:
	case EXPR_INTEGER:
	case EXPR_BOOL:
		break;
	case EXPR_UNARY:
		c->unary_expression.operand = expression__clone(expr->unary_expression.operand, s);
		break;
	case EXPR_CAST:
		c->cast_expression.operand = expression__clone(expr->cast_expression.operand, s);
		subst_type(&c->cast_expression.type, s);
		break;
	case EXPR_BINARY:
		c->binary_expression.left = expression__clone(expr->binary_expression.left, s);
		c->binary_expression.right = expression__clone(expr->binary_expression.right, s);
		break;
	case EXPR_CALL:
		c->call_expression.callee = expression__clone(expr->call_expression.callee, s);
		/* A type method call `T.method(...)` on a type parameter `T`
		 * has no `<` in `T`, so substitute it here unless shadowed. */
		if (c->call_expression.callee &&
		    c->call_expression.callee->type == EXPR_FIELD_ACCESS &&
		    c->call_expression.callee->field_access_expression.object &&
		    c->call_expression.callee->field_access_expression.object->type == EXPR_IDENT) {
			char *obj_name =
				c->call_expression.callee->field_access_expression.object->ident_expression.name;
			if (!strchr(obj_name, '<') && subst_is_unshadowed_param(s, obj_name)) {
				subst_name(obj_name,
				           sizeof(c->call_expression.callee->field_access_expression.object->ident_expression.name),
				           s->params, s->args, s->n);
			}
		}
		for (int i = 0; i < c->call_expression.argc; i++) {
			c->call_expression.args[i] = expression__clone(expr->call_expression.args[i], s);
		}
		if (c->call_expression.is_bitcast) {
			subst_type(&c->call_expression.bitcast_from, s);
			subst_type(&c->call_expression.bitcast_to, s);
		}
		break;
	case EXPR_STRUCT_LITERAL:
		subst_name(c->struct_literal_expression.type_name,
		           sizeof(c->struct_literal_expression.type_name), s->params, s->args, s->n);
		for (int i = 0; i < c->struct_literal_expression.nr_fields; i++) {
			c->struct_literal_expression.fields[i].value =
				expression__clone(expr->struct_literal_expression.fields[i].value, s);
		}
		break;
	case EXPR_ENUM_CONSTRUCTOR:
		subst_name(c->enum_constructor_expression.enum_name,
		           sizeof(c->enum_constructor_expression.enum_name), s->params, s->args, s->n);
		for (int i = 0; i < c->enum_constructor_expression.nr_fields; i++) {
			c->enum_constructor_expression.fields[i].value =
				expression__clone(expr->enum_constructor_expression.fields[i].value, s);
		}
		break;
	case EXPR_FIELD_ACCESS:
		c->field_access_expression.object =
			expression__clone(expr->field_access_expression.object, s);
		break;
	case EXPR_ARRAY_LITERAL:
		if (c->array_literal_expression.is_repeat) {
			c->array_literal_expression.elements = NULL;
			c->array_literal_expression.repeat_value =
				expression__clone(expr->array_literal_expression.repeat_value, s);
			c->array_literal_expression.repeat_len_expr =
				expression__clone(expr->array_literal_expression.repeat_len_expr, s);
		} else {
			int nr = expr->array_literal_expression.nr_elements;
			c->array_literal_expression.elements =
				nr > 0 ? malloc(sizeof(struct expression *) * nr) : NULL;
			if (nr > 0 && !c->array_literal_expression.elements) {
				error("out of memory");
			}
			for (int i = 0; i < nr; i++) {
				c->array_literal_expression.elements[i] =
					expression__clone(expr->array_literal_expression.elements[i], s);
			}
			c->array_literal_expression.repeat_value = NULL;
			c->array_literal_expression.repeat_len_expr = NULL;
		}
		if (c->array_literal_expression.array_type.primitive == TYPE_STRUCT &&
		    c->array_literal_expression.array_type.struct_name[0]) {
			subst_type(&c->array_literal_expression.array_type, s);
		}
		if (c->array_literal_expression.elem_type.primitive == TYPE_STRUCT &&
		    c->array_literal_expression.elem_type.struct_name[0]) {
			subst_type(&c->array_literal_expression.elem_type, s);
		}
		break;
	case EXPR_INDEX:
		c->index_expression.object = expression__clone(expr->index_expression.object, s);
		c->index_expression.index = expression__clone(expr->index_expression.index, s);
		if (c->index_expression.elem_type.primitive == TYPE_STRUCT &&
		    c->index_expression.elem_type.struct_name[0]) {
			subst_type(&c->index_expression.elem_type, s);
		}
		break;
	case EXPR_OLD:
		c->old_expression.operand = expression__clone(expr->old_expression.operand, s);
		break;
	}
	return c;
}

struct expression *expression__clone_subst(const struct expression *expr,
                                           const struct type_param *params,
                                           const struct type_ref *args, int n)
{
	struct subst s = { .params = params, .args = args, .n = n };
	return expression__clone(expr, &s);
}

static struct statement *statement__clone(const struct statement *stmt, struct subst *s)
{
	struct statement *c = statement__new();
	*c = *stmt;
	c->next = NULL;

	switch (c->type) {
	case STMT_LET:
	case STMT_VAR:
		c->binding_statement.initializer =
			expression__clone(stmt->binding_statement.initializer, s);
		if (c->binding_statement.has_type) {
			subst_type(&c->binding_statement.type, s);
		}
		subst_push_shadow(s, stmt->binding_statement.name);
		break;
	case STMT_ASSIGN:
		c->assign_statement.lhs = expression__clone(stmt->assign_statement.lhs, s);
		c->assign_statement.rhs = expression__clone(stmt->assign_statement.rhs, s);
		break;
	case STMT_IF:
		c->if_statement.condition = expression__clone(stmt->if_statement.condition, s);
		c->if_statement.then_body = statement_list__clone(stmt->if_statement.then_body, s);
		c->if_statement.else_body = statement_list__clone(stmt->if_statement.else_body, s);
		break;
	case STMT_WHILE:
		c->while_statement.condition = expression__clone(stmt->while_statement.condition, s);
		for (int i = 0; i < c->while_statement.nr_invariants; i++) {
			c->while_statement.invariants[i] =
				expression__clone(stmt->while_statement.invariants[i], s);
		}
		c->while_statement.body = statement_list__clone(stmt->while_statement.body, s);
		break;
	case STMT_BREAK:
	case STMT_CONTINUE:
		break;
	case STMT_MATCH:
		c->match_statement.subject = expression__clone(stmt->match_statement.subject, s);
		for (int i = 0; i < c->match_statement.nr_arms; i++) {
			struct match_arm *arm = &c->match_statement.arms[i];
			if (strchr(arm->variant_name, '<')) {
				subst_name(arm->variant_name, sizeof(arm->variant_name),
				           s->params, s->args, s->n);
			}
			int saved_shadowed = s->nr_shadowed;
			for (int j = 0; j < arm->nr_bindings; j++) {
				subst_push_shadow(s, arm->bindings[j].binding_name);
			}
			arm->body = statement_list__clone(stmt->match_statement.arms[i].body, s);
			s->nr_shadowed = saved_shadowed;
		}
		break;
	case STMT_WITH: {
		int saved_shadowed = s->nr_shadowed;
		for (int i = 0; i < c->with_statement.nr_borrows; i++) {
			c->with_statement.borrows[i].target =
				expression__clone(stmt->with_statement.borrows[i].target, s);
			subst_type(&c->with_statement.borrows[i].type, s);
			subst_push_shadow(s, stmt->with_statement.borrows[i].name);
		}
		c->with_statement.body = statement_list__clone(stmt->with_statement.body, s);
		s->nr_shadowed = saved_shadowed;
		break;
	}
	case STMT_RETURN:
		c->return_statement.expr = expression__clone(stmt->return_statement.expr, s);
		break;
	case STMT_EXPRESSION:
		c->expression_statement.expr = expression__clone(stmt->expression_statement.expr, s);
		break;
	}
	return c;
}

static struct statement *statement_list__clone(const struct statement *stmt, struct subst *s)
{
	int saved_shadowed = s->nr_shadowed;
	struct statement *head = NULL;
	struct statement **tail = &head;
	for (; stmt; stmt = stmt->next) {
		*tail = statement__clone(stmt, s);
		tail = &(*tail)->next;
	}
	s->nr_shadowed = saved_shadowed;
	return head;
}

struct function_decl *function_decl__instantiate(const struct function_decl *f,
                                                 const struct type_param *params,
                                                 const struct type_ref *args, int n,
                                                 bool with_body)
{
	struct subst s = { .params = params, .args = args, .n = n };
	struct function_decl *c = function_decl__new();
	*c = *f;
	/* Keep any method-level region parameters that are not in `params`. */
	int kept = 0;
	for (int i = 0; i < f->nr_type_params; i++) {
		bool substituted = false;
		for (int j = 0; j < n; j++) {
			if (strcmp(f->type_params[i].name, params[j].name) == 0) {
				substituted = true;
				break;
			}
		}
		if (!substituted) {
			c->type_params[kept++] = f->type_params[i];
		}
	}
	c->nr_type_params = kept;
	c->checked = false;
	c->scope = NULL;
	for (int i = 0; i < c->nr_params; i++) {
		subst_type(&c->params[i].type, &s);
		if (c->params[i].region[0]) {
			subst_name(c->params[i].region, sizeof(c->params[i].region), params, args, n);
		}
		subst_push_shadow(&s, c->params[i].name);
	}
	subst_type(&c->return_type, &s);
	if (c->self_type[0]) {
		subst_name(c->self_type, sizeof(c->self_type), params, args, n);
	}
	if (c->self_region[0]) {
		subst_name(c->self_region, sizeof(c->self_region), params, args, n);
	}
	for (int i = 0; i < c->nr_requires; i++) {
		c->requires[i] = expression__clone(f->requires[i], &s);
	}
	if (c->return_name[0]) {
		subst_push_shadow(&s, c->return_name);
	}
	for (int i = 0; i < c->nr_ensures; i++) {
		c->ensures[i] = expression__clone(f->ensures[i], &s);
	}
	c->body = with_body ? statement_list__clone(f->body, &s) : NULL;
	return c;
}

/* ======================================================================== */
/* Lowering                                                                 */
/* ======================================================================== */

struct region_mask {
	char base[MAX_TYPE_NAME];
	int nr_params;
	bool is_region[MAX_TYPE_PARAMS];
};

struct rename {
	char from[MAX_TYPE_NAME];
	char to[MAX_TYPE_NAME];
};

struct lowering {
	struct module *mod;
	struct region_mask *masks;
	int nr_masks;
	struct rename *renames;
	int nr_renames;
};

static void add_mask(struct lowering *l, const char *base,
                     const struct type_param *params, int nr_params)
{
	if (nr_params <= 0) {
		return;
	}
	for (int i = 0; i < l->nr_masks; i++) {
		if (strcmp(l->masks[i].base, base) == 0) {
			return;
		}
	}
	l->masks = realloc(l->masks, sizeof(*l->masks) * (l->nr_masks + 1));
	if (!l->masks) {
		error("out of memory");
	}
	struct region_mask *m = &l->masks[l->nr_masks++];
	memset(m, 0, sizeof(*m));
	snprintf(m->base, sizeof(m->base), "%s", base);
	m->nr_params = nr_params;
	for (int i = 0; i < nr_params; i++) {
		m->is_region[i] = params[i].is_region;
	}
}

static const struct region_mask *find_mask(const struct lowering *l, const char *base)
{
	for (int i = 0; i < l->nr_masks; i++) {
		if (strcmp(l->masks[i].base, base) == 0) {
			return &l->masks[i];
		}
	}
	return NULL;
}

/*
 * Erases all Region arguments recursively from an instantiation name, so
 * `Slice<u8,Static>` and `Slice<u8,h__r1>` both become `Slice<u8>`, and
 * `Header<h__r1>` becomes `Header`.
 */
static void erase_regions_name(const struct lowering *l, const char *src,
                               char *dst, size_t size)
{
	char elem[MAX_TYPE_NAME];
	char len_str[64];
	if (array_type__split(src, elem, sizeof(elem), len_str, sizeof(len_str))) {
		char erased_elem[MAX_TYPE_NAME];
		erase_regions_name(l, elem, erased_elem, sizeof(erased_elem));
		snprintf(dst, size, "[%s;%s]", erased_elem, len_str);
		return;
	}
	char base[MAX_TYPE_NAME];
	char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_args = 0;
	if (!type_name__split(src, base, args, &nr_args)) {
		snprintf(dst, size, "%s", src);
		return;
	}
	const struct region_mask *mask = find_mask(l, base);
	char kept[MAX_TYPE_PARAMS][MAX_TYPE_NAME];
	int nr_kept = 0;
	for (int i = 0; i < nr_args; i++) {
		if (mask && i < mask->nr_params && mask->is_region[i]) {
			continue;
		}
		erase_regions_name(l, args[i], kept[nr_kept], sizeof(kept[nr_kept]));
		nr_kept++;
	}
	if (nr_kept == 0) {
		snprintf(dst, size, "%s", base);
		return;
	}
	size_t len = (size_t)snprintf(dst, size, "%s<", base);
	for (int i = 0; i < nr_kept; i++) {
		len += (size_t)snprintf(dst + len, size - len, "%s%s", i ? "," : "", kept[i]);
	}
	snprintf(dst + len, size - len, ">");
}

static const char *lookup_rename(const struct lowering *l, const char *erased)
{
	for (int i = 0; i < l->nr_renames; i++) {
		if (strcmp(l->renames[i].from, erased) == 0) {
			return l->renames[i].to;
		}
	}
	return NULL;
}

static void add_rename(struct lowering *l, const char *erased, const char *base)
{
	l->renames = realloc(l->renames, sizeof(*l->renames) * (l->nr_renames + 1));
	if (!l->renames) {
		error("out of memory");
	}
	struct rename *r = &l->renames[l->nr_renames];
	snprintf(r->from, sizeof(r->from), "%s", erased);
	/* `__g<n>` marks an instantiation, as `__l<n>` marks a local. */
	snprintf(r->to, sizeof(r->to), "%s__g%d", base, l->nr_renames);
	l->nr_renames++;
}

static void rename_name(struct lowering *l, char *name, size_t size)
{
	if (!strchr(name, '<') && !strchr(name, '[')) {
		return;
	}
	char erased[MAX_TYPE_NAME];
	erase_regions_name(l, name, erased, sizeof(erased));
	const char *to = lookup_rename(l, erased);
	if (to) {
		snprintf(name, size, "%s", to);
		return;
	}
	error("internal error: '%s' was never instantiated", name);
}

static void rename_type(struct lowering *l, struct type_ref *ty)
{
	if (ty->primitive == TYPE_STRUCT) {
		rename_name(l, ty->struct_name, sizeof(ty->struct_name));
	}
}

static void rename_type_if_known(struct lowering *l, struct type_ref *ty)
{
	if (ty->primitive != TYPE_STRUCT ||
	    (!strchr(ty->struct_name, '<') && !strchr(ty->struct_name, '['))) {
		return;
	}
	char erased[MAX_TYPE_NAME];
	erase_regions_name(l, ty->struct_name, erased, sizeof(erased));
	const char *to = lookup_rename(l, erased);
	if (to) {
		snprintf(ty->struct_name, sizeof(ty->struct_name), "%s", to);
	}
}

static void rename_statements(struct lowering *l, struct statement *stmt);

static void rename_expression(struct lowering *l, struct expression *expr)
{
	if (!expr) {
		return;
	}
	switch (expr->type) {
	case EXPR_IDENT:
		rename_name(l, expr->ident_expression.name, sizeof(expr->ident_expression.name));
		break;
	case EXPR_STRING:
	case EXPR_INTEGER:
	case EXPR_BOOL:
		break;
	case EXPR_UNARY:
		rename_expression(l, expr->unary_expression.operand);
		break;
	case EXPR_CAST:
		rename_expression(l, expr->cast_expression.operand);
		rename_type(l, &expr->cast_expression.type);
		break;
	case EXPR_BINARY:
		rename_expression(l, expr->binary_expression.left);
		rename_expression(l, expr->binary_expression.right);
		break;
	case EXPR_CALL:
		rename_expression(l, expr->call_expression.callee);
		for (int i = 0; i < expr->call_expression.argc; i++) {
			rename_expression(l, expr->call_expression.args[i]);
		}
		if (expr->call_expression.is_bitcast) {
			rename_type(l, &expr->call_expression.bitcast_from);
			rename_type(l, &expr->call_expression.bitcast_to);
		}
		if (expr->call_expression.is_c_call || expr->call_expression.is_c_zeroed) {
			rename_type(l, &expr->call_expression.c_ret_type);
		}
		break;
	case EXPR_STRUCT_LITERAL:
		rename_name(l, expr->struct_literal_expression.type_name,
		            sizeof(expr->struct_literal_expression.type_name));
		for (int i = 0; i < expr->struct_literal_expression.nr_fields; i++) {
			rename_expression(l, expr->struct_literal_expression.fields[i].value);
		}
		break;
	case EXPR_ENUM_CONSTRUCTOR:
		rename_name(l, expr->enum_constructor_expression.enum_name,
		            sizeof(expr->enum_constructor_expression.enum_name));
		for (int i = 0; i < expr->enum_constructor_expression.nr_fields; i++) {
			rename_expression(l, expr->enum_constructor_expression.fields[i].value);
		}
		break;
	case EXPR_FIELD_ACCESS:
		if (expr->field_access_expression.is_c_value) {
			rename_type(l, &expr->field_access_expression.c_value_type);
		}
		rename_expression(l, expr->field_access_expression.object);
		break;
	case EXPR_ARRAY_LITERAL:
		rename_type(l, &expr->array_literal_expression.array_type);
		rename_type(l, &expr->array_literal_expression.elem_type);
		if (expr->array_literal_expression.is_repeat) {
			rename_expression(l, expr->array_literal_expression.repeat_value);
			rename_expression(l, expr->array_literal_expression.repeat_len_expr);
		} else {
			for (int i = 0; i < expr->array_literal_expression.nr_elements; i++) {
				rename_expression(l, expr->array_literal_expression.elements[i]);
			}
		}
		break;
	case EXPR_INDEX:
		rename_type(l, &expr->index_expression.elem_type);
		rename_expression(l, expr->index_expression.object);
		rename_expression(l, expr->index_expression.index);
		break;
	case EXPR_OLD:
		rename_expression(l, expr->old_expression.operand);
		break;
	}
}

static void rename_statements(struct lowering *l, struct statement *stmt)
{
	for (; stmt; stmt = stmt->next) {
		switch (stmt->type) {
		case STMT_LET:
		case STMT_VAR:
			rename_expression(l, stmt->binding_statement.initializer);
			if (stmt->binding_statement.has_type) {
				rename_type(l, &stmt->binding_statement.type);
			}
			break;
		case STMT_ASSIGN:
			rename_expression(l, stmt->assign_statement.lhs);
			rename_expression(l, stmt->assign_statement.rhs);
			break;
		case STMT_IF:
			rename_expression(l, stmt->if_statement.condition);
			rename_statements(l, stmt->if_statement.then_body);
			rename_statements(l, stmt->if_statement.else_body);
			break;
		case STMT_WHILE:
			rename_expression(l, stmt->while_statement.condition);
			for (int i = 0; i < stmt->while_statement.nr_invariants; i++) {
				rename_expression(l, stmt->while_statement.invariants[i]);
			}
			rename_statements(l, stmt->while_statement.body);
			break;
		case STMT_BREAK:
		case STMT_CONTINUE:
			break;
		case STMT_MATCH:
			rename_expression(l, stmt->match_statement.subject);
			for (int i = 0; i < stmt->match_statement.nr_arms; i++) {
				struct match_arm *arm = &stmt->match_statement.arms[i];
				rename_name(l, arm->variant_name, sizeof(arm->variant_name));
				rename_statements(l, arm->body);
			}
			break;
		case STMT_WITH:
			for (int i = 0; i < stmt->with_statement.nr_borrows; i++) {
				rename_expression(l, stmt->with_statement.borrows[i].target);
				rename_type(l, &stmt->with_statement.borrows[i].type);
			}
			rename_statements(l, stmt->with_statement.body);
			break;
		case STMT_RETURN:
			rename_expression(l, stmt->return_statement.expr);
			break;
		case STMT_EXPRESSION:
			rename_expression(l, stmt->expression_statement.expr);
			break;
		}
	}
}

static void rename_function(struct lowering *l, struct function_decl *f)
{
	rename_name(l, f->name, sizeof(f->name));
	rename_name(l, f->self_type, sizeof(f->self_type));
	for (int i = 0; i < f->nr_params; i++) {
		rename_type(l, &f->params[i].type);
	}
	rename_type(l, &f->return_type);
	for (int i = 0; i < f->nr_requires; i++) {
		rename_expression(l, f->requires[i]);
	}
	for (int i = 0; i < f->nr_ensures; i++) {
		rename_expression(l, f->ensures[i]);
	}
	rename_statements(l, f->body);
}

static int find_type(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_types; i++) {
		if (strcmp(mod->types[i]->name, name) == 0) {
			return i;
		}
	}
	return -1;
}

/*
 * C needs a struct to be complete before another holds it by value, and an
 * instantiation is created where it is first used, which may be after the
 * type that holds it. Depth-first, in declaration order, keeps the order
 * of a program that was already in order.
 */
static void order_type(struct module *mod, int i, int *state, struct type_decl **out, int *nr_out)
{
	struct type_decl *t = mod->types[i];
	state[i] = 1;
	if (t->is_array && t->array_elem.primitive == TYPE_STRUCT) {
		int j = find_type(mod, t->array_elem.struct_name);
		if (j >= 0 && state[j] != 2) {
			if (state[j] == 1) {
				error("%s: error: type '%s' contains itself through array type",
				      t->path[0] ? t->path : mod->path, mod->types[j]->name);
			}
			order_type(mod, j, state, out, nr_out);
		}
	}
	for (int v = 0; v < t->nr_variants; v++) {
		for (int f = 0; f < t->variants[v].nr_fields; f++) {
			struct type_ref *ty = &t->variants[v].fields[f].type;
			int j = ty->primitive == TYPE_STRUCT ? find_type(mod, ty->struct_name) : -1;
			if (j < 0 || state[j] == 2) {
				continue;
			}
			if (state[j] == 1) {
				error("%s: error: type '%s' contains itself through field '%s'",
				      t->path[0] ? t->path : mod->path, mod->types[j]->name,
				      t->variants[v].fields[f].name);
			}
			order_type(mod, j, state, out, nr_out);
		}
	}
	state[i] = 2;
	out[(*nr_out)++] = t;
}

void lower_generics(struct module *mod)
{
	struct lowering l = { .mod = mod };

	/* Record which parameters of each generic declaration are regions before
	 * removing the generic templates. */
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (t->nr_type_params > 0) {
			add_mask(&l, t->name, t->type_params, t->nr_type_params);
		}
	}
	for (int i = 0; i < mod->nr_functions; i++) {
		struct function_decl *f = mod->functions[i];
		if (f->nr_type_params > 0) {
			add_mask(&l, f->name, f->type_params, f->nr_type_params);
		}
	}

	/* Only what a program can run is left: no generic declaration, and no
	 * type or function that mentions a type parameter. Deduplicate concrete
	 * instantiations that differ only in erased region arguments. */
	int n = 0;
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (t->nr_type_params > 0 || t->scope) {
			type_decl__delete(t);
			continue;
		}
		if (t->is_array) {
			char erased[MAX_TYPE_NAME];
			erase_regions_name(&l, t->name, erased, sizeof(erased));
			if (lookup_rename(&l, erased)) {
				type_decl__delete(t);
				continue;
			}
			add_rename(&l, erased, "arr");
			/* Drop synthesized methods whose return types were never used. */
			int kept_m = 0;
			for (int j = 0; j < t->nr_methods; j++) {
				if (t->methods[j]->is_synthesized && !t->methods[j]->used) {
					function_decl__delete(t->methods[j]);
					continue;
				}
				t->methods[kept_m++] = t->methods[j];
			}
			t->nr_methods = kept_m;
		} else {
			const char *open = strchr(t->name, '<');
			if (open) {
				char erased[MAX_TYPE_NAME];
				erase_regions_name(&l, t->name, erased, sizeof(erased));
				if (lookup_rename(&l, erased)) {
					type_decl__delete(t);
					continue;
				}
				char base[MAX_TYPE_NAME];
				snprintf(base, sizeof(base), "%.*s", (int)(open - t->name), t->name);
				add_rename(&l, erased, base);
				if (strcmp(erased, "Slice<u8>") == 0) {
					snprintf(mod->slice_u8_type, sizeof(mod->slice_u8_type),
					         "%s", lookup_rename(&l, erased));
				}
			}
		}
		t->generic = NULL;
		mod->types[n++] = t;
	}
	mod->nr_types = n;

	n = 0;
	for (int i = 0; i < mod->nr_functions; i++) {
		struct function_decl *f = mod->functions[i];
		if (f->nr_type_params > 0 || f->scope) {
			function_decl__delete(f);
			continue;
		}
		const char *open = strchr(f->name, '<');
		if (open) {
			char erased[MAX_TYPE_NAME];
			erase_regions_name(&l, f->name, erased, sizeof(erased));
			if (lookup_rename(&l, erased)) {
				function_decl__delete(f);
				continue;
			}
			char base[MAX_TYPE_NAME];
			snprintf(base, sizeof(base), "%.*s", (int)(open - f->name), f->name);
			add_rename(&l, erased, base);
		}
		mod->functions[n++] = f;
	}
	mod->nr_functions = n;

	if (l.nr_renames > 0) {
		for (int i = 0; i < mod->nr_types; i++) {
			struct type_decl *t = mod->types[i];
			rename_name(&l, t->name, sizeof(t->name));
			if (t->is_array) {
				rename_type(&l, &t->array_elem);
			}
			for (int k = 0; k < t->nr_type_args; k++) {
				rename_type(&l, &t->type_args[k]);
			}
			for (int v = 0; v < t->nr_variants; v++) {
				for (int f = 0; f < t->variants[v].nr_fields; f++) {
					if (t->is_c_type) {
						rename_type_if_known(&l, &t->variants[v].fields[f].type);
					} else {
						rename_type(&l, &t->variants[v].fields[f].type);
					}
				}
			}
			for (int k = 0; k < t->nr_invariants; k++) {
				rename_expression(&l, t->invariants[k]);
			}
			for (int j = 0; j < t->nr_methods; j++) {
				rename_function(&l, t->methods[j]);
			}
		}
		for (int i = 0; i < mod->nr_functions; i++) {
			rename_function(&l, mod->functions[i]);
		}
		for (int i = 0; i < mod->nr_effects; i++) {
			for (int j = 0; j < mod->effects[i]->nr_operations; j++) {
				rename_function(&l, mod->effects[i]->operations[j]);
			}
		}
		for (int i = 0; i < mod->nr_consts; i++) {
			rename_type(&l, &mod->consts[i]->type);
			rename_expression(&l, mod->consts[i]->initializer);
		}
	}

	if (mod->nr_types > 0) {
		int *state = calloc(mod->nr_types, sizeof(*state));
		struct type_decl **ordered = calloc(mod->nr_types, sizeof(*ordered));
		if (!state || !ordered) {
			error("out of memory");
		}
		int nr_ordered = 0;
		for (int i = 0; i < mod->nr_types; i++) {
			if (state[i] == 0) {
				order_type(mod, i, state, ordered, &nr_ordered);
			}
		}
		memcpy(mod->types, ordered, sizeof(*ordered) * mod->nr_types);
		free(state);
		free(ordered);
	}

	free(l.renames);
	free(l.masks);
}

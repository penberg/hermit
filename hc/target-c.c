#include "hc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Binding kinds drive both the mutability check at assignment statements
 * and the choice of C-side name for the binding (param/self keep their
 * source name; let/var get a per-function mangled name so same-scope
 * shadowing is legal C).
 */
enum binding_kind {
	BINDING_LET,
	BINDING_VAR,
	BINDING_PARAM,
	BINDING_BORROW_IMMUT,
	BINDING_BORROW_MUT,
	BINDING_SELF_IMMUT,
	BINDING_SELF_MUT,
};

struct symbol {
	char name[MAX_IDENT_LEN];
	char c_name[MAX_C_NAME_LEN];
	struct type_ref type;
	bool is_pointer;
	enum binding_kind kind;
};

#define MAX_LOOP_DEPTH 64
#define MAX_BITCASTS 128
#define MAX_SHIFT_HELPERS 64

struct bitcast_pair {
	char from[MAX_TYPE_NAME + 8];
	char to[MAX_TYPE_NAME + 8];
};

struct bitcast_list {
	struct bitcast_pair items[MAX_BITCASTS];
	int n;
};

struct shift_helper {
	bool is_right;
	enum primitive_type type;
};

struct shift_list {
	struct shift_helper items[MAX_SHIFT_HELPERS];
	int n;
};

struct emit_ctx {
	struct module *mod;
	struct function_decl *func;
	const struct bitcast_list *bitcasts;
	/* Whether the function being emitted is the entry point, which is a
	 * C `main` returning `int` whatever its Hermit signature says. */
	bool is_main;
	struct symbol locals[MAX_LOCALS];
	int nr_locals;
	int next_local_id;
	/* Enclosing `while` statements: each one's label id and whether a
	 * `break` targeted it, so the label is emitted only when used. */
	int loop_ids[MAX_LOOP_DEPTH];
	bool loop_breaks[MAX_LOOP_DEPTH];
	int nr_loops;
	int next_loop_id;
};

static void ctx__push(struct emit_ctx *ctx, const char *name, const char *c_name,
                      struct type_ref type, bool is_pointer, enum binding_kind kind)
{
	if (ctx->nr_locals >= MAX_LOCALS) {
		error("too many local symbols");
	}
	struct symbol *sym = &ctx->locals[ctx->nr_locals];
	copy_str(sym->name, sizeof(sym->name), name);
	copy_str(sym->c_name, sizeof(sym->c_name), c_name);
	sym->type = type;
	sym->is_pointer = is_pointer;
	sym->kind = kind;
	ctx->nr_locals++;
}

/*
 * Returns a fresh per-function local id used to mangle let/var/match-binding
 * names so same-scope shadowing produces legal C.
 */
static int ctx__next_local_id(struct emit_ctx *ctx)
{
	return ctx->next_local_id++;
}

static struct symbol *ctx__lookup(struct emit_ctx *ctx, const char *name)
{
	for (int i = ctx->nr_locals - 1; i >= 0; i--) {
		if (strcmp(ctx->locals[i].name, name) == 0) {
			return &ctx->locals[i];
		}
	}
	return NULL;
}

static struct module *current_emit_mod;

static struct type_decl *module__lookup_type(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_types; i++) {
		if (strcmp(mod->types[i]->name, name) == 0) {
			return mod->types[i];
		}
	}
	return NULL;
}

static struct type_decl *module__lookup_struct(struct module *mod, const char *name)
{
	struct type_decl *t = module__lookup_type(mod, name);
	return (t && t->kind == TYPE_KIND_STRUCT) ? t : NULL;
}

static struct type_decl *module__lookup_enum(struct module *mod, const char *name)
{
	struct type_decl *t = module__lookup_type(mod, name);
	return (t && t->kind == TYPE_KIND_ENUM) ? t : NULL;
}

static int enum_decl__variant_index(struct type_decl *e, const char *name)
{
	for (int i = 0; i < e->nr_variants; i++) {
		if (strcmp(e->variants[i].name, name) == 0) {
			return i;
		}
	}
	return -1;
}

static bool enum_decl__has_any_payload(struct type_decl *e)
{
	for (int i = 0; i < e->nr_variants; i++) {
		if (e->variants[i].has_payload) {
			return true;
		}
	}
	return false;
}

static struct function_decl *module__lookup_function(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_functions; i++) {
		if (strcmp(mod->functions[i]->name, name) == 0) {
			return mod->functions[i];
		}
	}
	return NULL;
}

static struct function_decl *type_decl__lookup_method(struct type_decl *t, const char *name)
{
	for (int i = 0; i < t->nr_methods; i++) {
		if (strcmp(t->methods[i]->name, name) == 0) {
			return t->methods[i];
		}
	}
	return NULL;
}

static const char *primitive_type_c_name(enum primitive_type type)
{
	switch (type) {
	case TYPE_STRUCT:
		error("primitive_type_c_name called with TYPE_STRUCT");
	case TYPE_VOID:
		return "void";
	case TYPE_UNKNOWN:
	case TYPE_INT_LITERAL:
		error("primitive_type_c_name called with a checker-only type");
	case TYPE_STRING_LITERAL:
	case TYPE_C_STR:
		return "hm__c_str";
	case TYPE_C_BOOL:
		return "_Bool";
	case TYPE_BOOL:
		return "int";
	case TYPE_I8:
		return "int8_t";
	case TYPE_I16:
		return "int16_t";
	case TYPE_I32:
		return "int32_t";
	case TYPE_I64:
		return "int64_t";
	case TYPE_ISIZE:
		return "intptr_t";
	case TYPE_U8:
		return "uint8_t";
	case TYPE_U16:
		return "uint16_t";
	case TYPE_U32:
		return "uint32_t";
	case TYPE_U64:
		return "uint64_t";
	case TYPE_USIZE:
		return "uintptr_t";
	case TYPE_C_CHAR:
		return "char";
	case TYPE_C_SCHAR:
		return "signed char";
	case TYPE_C_UCHAR:
		return "unsigned char";
	case TYPE_C_SHORT:
		return "short";
	case TYPE_C_USHORT:
		return "unsigned short";
	case TYPE_C_INT:
		return "int";
	case TYPE_C_UINT:
		return "unsigned int";
	case TYPE_C_LONG:
		return "long";
	case TYPE_C_ULONG:
		return "unsigned long";
	case TYPE_C_LONGLONG:
		return "long long";
	case TYPE_C_ULONGLONG:
		return "unsigned long long";
	case TYPE_C_SIZET:
		return "size_t";
	case TYPE_C_PTRDIFFT:
		return "ptrdiff_t";
	case TYPE_C_FLOAT:
		return "float";
	case TYPE_C_DOUBLE:
		return "double";
	}
	error("unknown primitive type");
}

static const char *type_ref_c_name(const struct type_ref *type)
{
	if (type->primitive == TYPE_STRUCT) {
		struct type_decl *td = current_emit_mod
		                           ? module__lookup_type(current_emit_mod, type->struct_name)
		                           : NULL;
		if (td && td->is_c_type) {
			return td->c_spelling;
		}
		static char bufs[4][MAX_TYPE_NAME + 8];
		static int idx = 0;
		char *buf = bufs[idx++ & 3];
		snprintf(buf, MAX_TYPE_NAME + 8, "hm__%s", type->struct_name);
		return buf;
	}
	return primitive_type_c_name(type->primitive);
}

static const char *primitive_type_helper_suffix(enum primitive_type type)
{
	switch (type) {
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
	case TYPE_C_CHAR: return "c_char";
	case TYPE_C_SCHAR: return "c_schar";
	case TYPE_C_UCHAR: return "c_uchar";
	case TYPE_C_SHORT: return "c_short";
	case TYPE_C_USHORT: return "c_ushort";
	case TYPE_C_INT: return "c_int";
	case TYPE_C_UINT: return "c_uint";
	case TYPE_C_LONG: return "c_long";
	case TYPE_C_ULONG: return "c_ulong";
	case TYPE_C_LONGLONG: return "c_longlong";
	case TYPE_C_ULONGLONG: return "c_ulonglong";
	case TYPE_C_SIZET: return "c_sizet";
	case TYPE_C_PTRDIFFT: return "c_ptrdifft";
	default:
		error("non-integer primitive type in shift helper");
	}
}

static const char *primitive_type_unsigned_c_name(enum primitive_type type)
{
	switch (type) {
	case TYPE_I8:
	case TYPE_U8: return "uint8_t";
	case TYPE_I16:
	case TYPE_U16: return "uint16_t";
	case TYPE_I32:
	case TYPE_U32: return "uint32_t";
	case TYPE_I64:
	case TYPE_U64: return "uint64_t";
	case TYPE_ISIZE:
	case TYPE_USIZE: return "uintptr_t";
	case TYPE_C_CHAR:
	case TYPE_C_SCHAR:
	case TYPE_C_UCHAR: return "unsigned char";
	case TYPE_C_SHORT:
	case TYPE_C_USHORT: return "unsigned short";
	case TYPE_C_INT:
	case TYPE_C_UINT: return "unsigned int";
	case TYPE_C_LONG:
	case TYPE_C_ULONG: return "unsigned long";
	case TYPE_C_LONGLONG:
	case TYPE_C_ULONGLONG: return "unsigned long long";
	case TYPE_C_SIZET:
	case TYPE_C_PTRDIFFT: return "size_t";
	default:
		error("non-integer primitive type in unsigned type lookup");
	}
}

static bool primitive_type_is_unsigned(enum primitive_type type)
{
	switch (type) {
	case TYPE_U8:
	case TYPE_U16:
	case TYPE_U32:
	case TYPE_U64:
	case TYPE_USIZE:
	case TYPE_C_UCHAR:
	case TYPE_C_USHORT:
	case TYPE_C_UINT:
	case TYPE_C_ULONG:
	case TYPE_C_ULONGLONG:
	case TYPE_C_SIZET:
		return true;
	default:
		return false;
	}
}

static bool function_is_method(struct function_decl *func)
{
	return func->self_type[0] != '\0';
}

/*
 * Effects lower to evidence passing. A function receives one hidden
 * `const E__handler *E__h` parameter per effect in its effect clause, after
 * the receiver and before its own parameters. A `with` block declares a
 * local of the same name, so inside any function the handler in effect for
 * `E` is always reachable as `E__h`.
 */
static void emit_handler_params(struct function_decl *func, struct module *mod,
                                bool *first, FILE *out)
{
	(void)mod;
	for (int i = 0; i < func->nr_effects; i++) {
		const char *effect = func->effects[i].name;
		fprintf(out, "%sconst hm__%s__handler *hm__%s__h", *first ? "" : ", ", effect, effect);
		*first = false;
	}
}

/* The handler arguments a call to `callee` passes, matching emit_handler_params. */
static void emit_handler_args(struct function_decl *callee, struct module *mod,
                              bool *first, FILE *out)
{
	(void)mod;
	for (int i = 0; i < callee->nr_effects; i++) {
		const char *effect = callee->effects[i].name;
		fprintf(out, "%shm__%s__h", *first ? "" : ", ", effect);
		*first = false;
	}
}

/*
 * C names.
 *
 * A Hermit name must not mean something else in the generated C, where
 * `default` is a keyword and `stdout` is a macro. Top-level names carry
 * an `hm__` prefix. A parameter `x` is emitted as `x__p`, a field, variant
 * payload, or effect operation `v` as `v__f`, and a local `x` as `x__lN`.
 * The lexer reserves `__`, so no program name equals a generated one. The
 * parameters of an intrinsic keep their names, because the intrinsic
 * bodies are written against them, and so do the fields of a C struct.
 */
static const char *field_suffix(const struct type_decl *t)
{
	return t && t->is_c_type ? "" : "__f";
}

static void emit_param_decl(const struct function_param *p, bool raw, FILE *out)
{
	const char *suffix = raw ? "" : "__p";
	if (p->is_borrow) {
		fprintf(out, "%s%s *%s%s", p->is_mut ? "" : "const ",
		        type_ref_c_name(&p->type), p->name, suffix);
	} else {
		fprintf(out, "%s %s%s", type_ref_c_name(&p->type), p->name, suffix);
	}
}

static bool module_has_intrinsic_prefix(struct module *mod, const char *prefix);

static void emit_return_type_c(struct function_decl *func, FILE *out)
{
	if (func->return_is_borrow) {
		fprintf(out, "%s%s *", func->return_is_mut ? "" : "const ",
		        type_ref_c_name(&func->return_type));
	} else {
		fprintf(out, "%s", type_ref_c_name(&func->return_type));
	}
}

static void emit_function_signature(struct function_decl *func, struct module *mod, FILE *out)
{
	bool is_main = strcmp(func->name, "main") == 0 && !function_is_method(func);

	if (is_main) {
		if (module_has_intrinsic_prefix(mod, "host_process_")) {
			fprintf(out, "int %s(int argc, char **argv)", func->name);
		} else {
			fprintf(out, "int %s(void)", func->name);
		}
		return;
	}

	bool first = true;
	if (function_is_method(func)) {
		emit_return_type_c(func, out);
		fprintf(out, " hm__%s__%s(", func->self_type, func->name);
		if (func->has_self) {
			/* `Ref<Self>` lowers to `const T *self` so any future Hermit-side
			 * mutation hole is caught a second time by the C compiler. */
			fprintf(out, "%shm__%s *self", func->self_mut ? "" : "const ", func->self_type);
			first = false;
		}
	} else {
		emit_return_type_c(func, out);
		fprintf(out, " hm__%s(", func->name);
	}
	emit_handler_params(func, mod, &first, out);
	for (int i = 0; i < func->nr_params; i++) {
		fprintf(out, "%s", first ? "" : ", ");
		emit_param_decl(&func->params[i], func->intrinsic[0] != '\0', out);
		first = false;
	}
	if (first) {
		fprintf(out, "void");
	}
	fprintf(out, ")");
}

static struct type_ref unknown_type(void)
{
	struct type_ref t = {0};
	t.primitive = TYPE_U64;
	return t;
}

static struct type_ref infer_type(struct expression *expr, struct emit_ctx *ctx);

static struct type_decl *module__find_ptr_type(struct module *mod, const char *intrinsic,
                                               enum primitive_type elem_prim)
{
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (strcmp(t->intrinsic, intrinsic) == 0 && t->nr_type_args == 1 &&
		    t->type_args[0].primitive == elem_prim) {
			return t;
		}
	}
	return NULL;
}

static struct type_ref infer_method_call_return(struct expression *call_expr, struct emit_ctx *ctx)
{
	if (call_expr->call_expression.is_c_call || call_expr->call_expression.is_c_zeroed) {
		return call_expr->call_expression.c_ret_type;
	}
	struct expression *callee = call_expr->call_expression.callee;
	struct expression *recv = callee->field_access_expression.object;
	const char *method_name = callee->field_access_expression.field_name;

	if (recv->type == EXPR_FIELD_ACCESS &&
	    recv->field_access_expression.object->type == EXPR_IDENT &&
	    strcmp(recv->field_access_expression.object->ident_expression.name, "C") == 0 &&
	    !ctx__lookup(ctx, "C") &&
	    strcmp(recv->field_access_expression.field_name, "Str") == 0) {
		struct type_ref out = {0};
		out.primitive = TYPE_C_STR;
		return out;
	}

	if (recv->type == EXPR_IDENT) {
		/* Value symbols shadow type and effect names in expression position. */
		struct symbol *sym = ctx__lookup(ctx, recv->ident_expression.name);
		struct effect_decl *e = sym ? NULL : module__lookup_effect(ctx->mod, recv->ident_expression.name);
		if (e) {
			struct function_decl *op = effect_decl__lookup_operation(e, method_name);
			return op ? op->return_type : unknown_type();
		}
		struct type_decl *t = sym ? NULL : module__lookup_type(ctx->mod, recv->ident_expression.name);
		if (t) {
			struct function_decl *m = type_decl__lookup_method(t, method_name);
			if (m && !m->has_self) {
				return m->return_type;
			}
		}
	}

	struct type_ref recv_type = infer_type(recv, ctx);
	if (recv_type.primitive == TYPE_C_STR) {
		struct type_ref out = {0};
		if (strcmp(method_name, "is_null") == 0 || strcmp(method_name, "eq") == 0) {
			out.primitive = TYPE_BOOL;
			return out;
		}
		if (strcmp(method_name, "as_ptr") == 0) {
			struct type_decl *pt = module__find_ptr_type(ctx->mod, "constptr", TYPE_C_CHAR);
			if (pt) {
				out.primitive = TYPE_STRUCT;
				snprintf(out.struct_name, sizeof(out.struct_name), "%s", pt->name);
				return out;
			}
		}
		if (strcmp(method_name, "to_raw") == 0) {
			out.primitive = TYPE_STRUCT;
			snprintf(out.struct_name, sizeof(out.struct_name), "ConstRawPtr");
			return out;
		}
	}
	if (recv_type.primitive != TYPE_STRUCT &&
	    strcmp(method_name, "eq") == 0 && type_ref__is_primitive_eq(&recv_type)) {
		struct type_ref out = {0};
		out.primitive = TYPE_BOOL;
		return out;
	}
	if (recv_type.primitive == TYPE_STRUCT) {
		struct type_decl *t = module__lookup_type(ctx->mod, recv_type.struct_name);
		if (t) {
			struct function_decl *m = type_decl__lookup_method(t, method_name);
			if (m && m->has_self) {
				return m->return_type;
			}
		}
	}
	return unknown_type();
}

static struct type_ref infer_type(struct expression *expr, struct emit_ctx *ctx)
{
	struct type_ref out = unknown_type();
	switch (expr->type) {
	case EXPR_INTEGER:
		out.primitive = TYPE_I32;
		return out;
	case EXPR_BOOL:
		out.primitive = TYPE_BOOL;
		return out;
	case EXPR_STRING:
		if (expr->string_expression.is_c_str) {
			out.primitive = TYPE_C_STR;
		} else if (ctx->mod->slice_u8_type[0]) {
			out.primitive = TYPE_STRUCT;
			snprintf(out.struct_name, sizeof(out.struct_name), "%s",
			         ctx->mod->slice_u8_type);
		} else {
			out.primitive = TYPE_C_STR;
		}
		return out;
	case EXPR_IDENT: {
		struct symbol *sym = ctx__lookup(ctx, expr->ident_expression.name);
		if (sym) {
			return sym->type;
		}
		struct const_decl *cd = module__lookup_const(ctx->mod, expr->ident_expression.name);
		if (cd) {
			return cd->type;
		}
		return out;
	}
	case EXPR_STRUCT_LITERAL:
		out.primitive = TYPE_STRUCT;
		snprintf(out.struct_name, sizeof(out.struct_name), "%s",
		         expr->struct_literal_expression.type_name);
		return out;
	case EXPR_ENUM_CONSTRUCTOR:
		if (strcmp(expr->enum_constructor_expression.enum_name, "C") == 0 &&
		    !ctx__lookup(ctx, "C")) {
			out.primitive = TYPE_STRUCT;
			snprintf(out.struct_name, sizeof(out.struct_name), "C.%s",
			         expr->enum_constructor_expression.variant_name);
			return out;
		}
		out.primitive = TYPE_STRUCT;
		snprintf(out.struct_name, sizeof(out.struct_name), "%s",
		         expr->enum_constructor_expression.enum_name);
		return out;
	case EXPR_MATCH:
		if (expr->match_expression && expr->match_expression->has_result) {
			return expr->match_expression->result_type;
		}
		return out;
	case EXPR_FIELD_ACCESS: {
		if (expr->field_access_expression.is_c_value) {
			return expr->field_access_expression.c_value_type;
		}
		struct expression *obj = expr->field_access_expression.object;
		if (obj->type == EXPR_IDENT && !ctx__lookup(ctx, obj->ident_expression.name)) {
			struct type_decl *e = module__lookup_enum(ctx->mod, obj->ident_expression.name);
			if (e) {
				out.primitive = TYPE_STRUCT;
				snprintf(out.struct_name, sizeof(out.struct_name), "%s", e->name);
				return out;
			}
		}
		struct type_ref obj_type = infer_type(obj, ctx);
		if (obj_type.primitive == TYPE_STRUCT) {
			struct type_decl *s = module__lookup_struct(ctx->mod, obj_type.struct_name);
			if (s) {
				struct variant_decl *body = &s->variants[0];
				for (int i = 0; i < body->nr_fields; i++) {
					if (strcmp(body->fields[i].name, expr->field_access_expression.field_name) == 0) {
						return body->fields[i].type;
					}
				}
			}
		}
		return out;
	}
	case EXPR_CALL: {
		if (expr->call_expression.is_bitcast) {
			return expr->call_expression.bitcast_to;
		}
		struct expression *callee = expr->call_expression.callee;
		if (callee->type == EXPR_IDENT) {
			struct function_decl *f = module__lookup_function(ctx->mod, callee->ident_expression.name);
			if (f) {
				return f->return_type;
			}
			return out;
		}
		if (callee->type == EXPR_FIELD_ACCESS) {
			return infer_method_call_return(expr, ctx);
		}
		return out;
	}
	case EXPR_BINARY: {
		const char *op = expr->binary_expression.op;
		if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0 ||
		    strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
		    strcmp(op, ">") == 0 || strcmp(op, ">=") == 0 ||
		    strcmp(op, "&&") == 0 || strcmp(op, "||") == 0) {
			out.primitive = TYPE_BOOL;
			return out;
		}
		if (expr->binary_expression.has_op_type) {
			return expr->binary_expression.op_type;
		}
		return infer_type(expr->binary_expression.left, ctx);
	}
	case EXPR_BORROW:
		return infer_type(expr->borrow_expression.operand, ctx);
	case EXPR_UNARY:
		if (strcmp(expr->unary_expression.op, "!") == 0) {
			out.primitive = TYPE_BOOL;
			return out;
		}
		if (expr->unary_expression.has_op_type) {
			return expr->unary_expression.op_type;
		}
		return infer_type(expr->unary_expression.operand, ctx);
	case EXPR_CAST:
		return expr->cast_expression.type;
	}
	return out;
}

static bool ident_is_pointer(struct expression *expr, struct emit_ctx *ctx)
{
	if (expr->type != EXPR_IDENT) {
		return false;
	}
	struct symbol *sym = ctx__lookup(ctx, expr->ident_expression.name);
	return sym && sym->is_pointer;
}

static bool expression_is_lvalue(struct expression *expr, struct emit_ctx *ctx)
{
	if (expr->is_borrow_result) {
		return true;
	}
	switch (expr->type) {
	case EXPR_IDENT:
		/* A bare identifier is an lvalue if it names a local or a const. Type
		 * names (structs, enums) appearing in expression position produce
		 * rvalues — e.g. `Light.Red` is a constructed enum value, not a
		 * place. */
		return ctx__lookup(ctx, expr->ident_expression.name) != NULL ||
		       module__lookup_const(ctx->mod, expr->ident_expression.name) != NULL;
	case EXPR_STRUCT_LITERAL:
		return true;
	case EXPR_FIELD_ACCESS:
		return expression_is_lvalue(expr->field_access_expression.object, ctx);
	default:
		return false;
	}
}

/*
 * Walks an lvalue chain to its root identifier symbol. Returns NULL when the
 * chain doesn't bottom out in a local — for instance because the root is a
 * literal, a call result, or a binary expression.
 */
static struct symbol *lvalue_root_symbol(struct expression *expr, struct emit_ctx *ctx)
{
	while (expr->type == EXPR_FIELD_ACCESS) {
		expr = expr->field_access_expression.object;
	}
	if (expr->type != EXPR_IDENT) {
		return NULL;
	}
	return ctx__lookup(ctx, expr->ident_expression.name);
}

static int bitcast_list__find(const struct bitcast_list *list,
                              const char *from, const char *to)
{
	for (int i = 0; i < list->n; i++) {
		if (strcmp(list->items[i].from, from) == 0 &&
		    strcmp(list->items[i].to, to) == 0) {
			return i;
		}
	}
	return -1;
}

static void bitcast_list__add(struct bitcast_list *list,
                              const char *from, const char *to)
{
	if (bitcast_list__find(list, from, to) >= 0) {
		return;
	}
	if (list->n >= MAX_BITCASTS) {
		error("too many distinct bitcast() pairs");
	}
	snprintf(list->items[list->n].from, sizeof(list->items[list->n].from), "%s", from);
	snprintf(list->items[list->n].to, sizeof(list->items[list->n].to), "%s", to);
	list->n++;
}

static void shift_list__add(struct shift_list *list, bool is_right, enum primitive_type type)
{
	for (int i = 0; i < list->n; i++) {
		if (list->items[i].is_right == is_right && list->items[i].type == type) {
			return;
		}
	}
	if (list->n >= MAX_SHIFT_HELPERS) {
		error("too many distinct shift helpers");
	}
	list->items[list->n].is_right = is_right;
	list->items[list->n].type = type;
	list->n++;
}

static void collect_helpers_stmts(struct statement *stmt, struct bitcast_list *bitcasts,
                                  struct shift_list *shifts);

static void collect_helpers_stmts(struct statement *stmt, struct bitcast_list *bitcasts,
                                  struct shift_list *shifts);

static void collect_helpers_expr(struct expression *expr, struct bitcast_list *bitcasts,
                                 struct shift_list *shifts)
{
	if (!expr) {
		return;
	}
	switch (expr->type) {
	case EXPR_BORROW:
		collect_helpers_expr(expr->borrow_expression.operand, bitcasts, shifts);
		break;
	case EXPR_UNARY:
		collect_helpers_expr(expr->unary_expression.operand, bitcasts, shifts);
		break;
	case EXPR_CAST:
		collect_helpers_expr(expr->cast_expression.operand, bitcasts, shifts);
		break;
	case EXPR_BINARY: {
		const char *op = expr->binary_expression.op;
		if (expr->binary_expression.has_op_type &&
		    (strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0)) {
			shift_list__add(shifts, strcmp(op, ">>") == 0,
			                expr->binary_expression.op_type.primitive);
		}
		collect_helpers_expr(expr->binary_expression.left, bitcasts, shifts);
		collect_helpers_expr(expr->binary_expression.right, bitcasts, shifts);
		break;
	}
	case EXPR_CALL:
		if (expr->call_expression.is_bitcast) {
			bitcast_list__add(bitcasts,
			                  type_ref_c_name(&expr->call_expression.bitcast_from),
			                  type_ref_c_name(&expr->call_expression.bitcast_to));
		}
		collect_helpers_expr(expr->call_expression.callee, bitcasts, shifts);
		for (int i = 0; i < expr->call_expression.argc; i++) {
			collect_helpers_expr(expr->call_expression.args[i], bitcasts, shifts);
		}
		break;
	case EXPR_STRUCT_LITERAL:
		for (int i = 0; i < expr->struct_literal_expression.nr_fields; i++) {
			collect_helpers_expr(expr->struct_literal_expression.fields[i].value,
			                     bitcasts, shifts);
		}
		break;
	case EXPR_ENUM_CONSTRUCTOR:
		for (int i = 0; i < expr->enum_constructor_expression.nr_fields; i++) {
			collect_helpers_expr(expr->enum_constructor_expression.fields[i].value,
			                     bitcasts, shifts);
		}
		break;
	case EXPR_FIELD_ACCESS:
		collect_helpers_expr(expr->field_access_expression.object, bitcasts, shifts);
		break;
	case EXPR_MATCH:
		if (expr->match_expression) {
			collect_helpers_expr(expr->match_expression->subject, bitcasts, shifts);
			for (int i = 0; i < expr->match_expression->nr_arms; i++) {
				struct match_arm *arm = &expr->match_expression->arms[i];
				if (arm->is_expr) {
					collect_helpers_expr(arm->expr, bitcasts, shifts);
				} else {
					collect_helpers_stmts(arm->body, bitcasts, shifts);
				}
			}
		}
		break;
	case EXPR_IDENT:
	case EXPR_STRING:
	case EXPR_INTEGER:
	case EXPR_BOOL:
		break;
	}
}

static void collect_helpers_stmts(struct statement *stmt, struct bitcast_list *bitcasts,
                                  struct shift_list *shifts)
{
	for (; stmt; stmt = stmt->next) {
		switch (stmt->type) {
		case STMT_LET:
		case STMT_VAR:
			collect_helpers_expr(stmt->binding_statement.initializer, bitcasts, shifts);
			break;
		case STMT_ASSIGN:
			collect_helpers_expr(stmt->assign_statement.lhs, bitcasts, shifts);
			collect_helpers_expr(stmt->assign_statement.rhs, bitcasts, shifts);
			break;
		case STMT_IF:
			collect_helpers_expr(stmt->if_statement.condition, bitcasts, shifts);
			collect_helpers_stmts(stmt->if_statement.then_body, bitcasts, shifts);
			collect_helpers_stmts(stmt->if_statement.else_body, bitcasts, shifts);
			break;
		case STMT_WHILE:
			collect_helpers_expr(stmt->while_statement.condition, bitcasts, shifts);
			collect_helpers_stmts(stmt->while_statement.body, bitcasts, shifts);
			break;
		case STMT_MATCH:
			collect_helpers_expr(stmt->match_statement.subject, bitcasts, shifts);
			for (int i = 0; i < stmt->match_statement.nr_arms; i++) {
				struct match_arm *arm = &stmt->match_statement.arms[i];
				if (arm->is_expr) {
					collect_helpers_expr(arm->expr, bitcasts, shifts);
				} else {
					collect_helpers_stmts(arm->body, bitcasts, shifts);
				}
			}
			break;
		case STMT_WITH:
			collect_helpers_stmts(stmt->with_statement.body, bitcasts, shifts);
			break;
		case STMT_RETURN:
			collect_helpers_expr(stmt->return_statement.expr, bitcasts, shifts);
			break;
		case STMT_EXPRESSION:
			collect_helpers_expr(stmt->expression_statement.expr, bitcasts, shifts);
			break;
		case STMT_BREAK:
		case STMT_CONTINUE:
			break;
		}
	}
}

static void emit_shift_helper(const struct shift_helper *h, FILE *out)
{
	const char *ty = primitive_type_c_name(h->type);
	const char *uty = primitive_type_unsigned_c_name(h->type);
	const char *suffix = primitive_type_helper_suffix(h->type);

	if (!h->is_right) {
		fprintf(out, "static %s hermit_shl_%s(%s lhs, uint64_t rhs)\n", ty, suffix, ty);
		fprintf(out, "{\n");
		fprintf(out, "\tif (rhs >= sizeof(%s) * 8) {\n", ty);
		fprintf(out, "\t\treturn 0;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\treturn (%s)((uint64_t)(%s)lhs << rhs);\n", ty, uty);
		fprintf(out, "}\n\n");
		return;
	}

	fprintf(out, "static %s hermit_shr_%s(%s lhs, uint64_t rhs)\n", ty, suffix, ty);
	fprintf(out, "{\n");
	if (primitive_type_is_unsigned(h->type)) {
		fprintf(out, "\tif (rhs >= sizeof(%s) * 8) {\n", ty);
		fprintf(out, "\t\treturn 0;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\treturn (%s)((uint64_t)lhs >> rhs);\n", ty);
	} else {
		fprintf(out, "\tif (rhs >= sizeof(%s) * 8) {\n", ty);
		fprintf(out, "\t\treturn lhs < 0 ? (%s)-1 : (%s)0;\n", ty, ty);
		fprintf(out, "\t}\n");
		fprintf(out, "\tif (lhs < 0) {\n");
		fprintf(out, "\t\t%s u = (%s)(~(%s)lhs);\n", uty, uty, uty);
		fprintf(out, "\t\treturn (%s)(~(%s)((uint64_t)u >> rhs));\n", ty, uty);
		fprintf(out, "\t}\n");
		fprintf(out, "\treturn (%s)((uint64_t)(%s)lhs >> rhs);\n", ty, uty);
	}
	fprintf(out, "}\n\n");
}

static void emit_match(struct match_statement *m, const char *result_var,
                       struct emit_ctx *ctx, int indent, FILE *out);

static void emit_expression(struct expression *expr, struct emit_ctx *ctx, FILE *out);

static void emit_borrow_arg(struct expression *expr, const struct type_ref *param_type,
                            struct emit_ctx *ctx, FILE *out)
{
	if (expr->type == EXPR_BORROW) {
		expr = expr->borrow_expression.operand;
	}
	if (ident_is_pointer(expr, ctx)) {
		struct symbol *sym = ctx__lookup(ctx, expr->ident_expression.name);
		fprintf(out, "%s", sym->c_name);
	} else if (expression_is_lvalue(expr, ctx)) {
		fprintf(out, "&");
		emit_expression(expr, ctx, out);
	} else {
		/*
		 * Argument is an rvalue (for example a function call or literal).
		 * Materialize it in a compound-literal array slot of the expected
		 * parameter type to get a stable address for the call.
		 */
		fprintf(out, "&((%s[]){", type_ref_c_name(param_type));
		emit_expression(expr, ctx, out);
		fprintf(out, "})[0]");
	}
}

static void emit_call_arg(struct expression *arg, struct function_decl *fn, int idx,
                          struct emit_ctx *ctx, FILE *out)
{
	if (fn && idx < fn->nr_params && fn->params[idx].is_borrow) {
		emit_borrow_arg(arg, &fn->params[idx].type, ctx, out);
	} else {
		emit_expression(arg, ctx, out);
	}
}

/*
 * Operand sequencing.
 *
 * Hermit evaluates the operands of a call, a binary operator, a struct
 * literal, and an enum constructor in source order, and the checker tracks
 * moves in that order. C leaves the order unspecified, so `f(v.get(0),
 * Vec.free(v))` could free `v` before reading it. When operand order can be
 * observed, the operands are evaluated into temporaries, in source order,
 * inside a statement expression that then performs the operation.
 */
struct operand {
	struct expression *expr;
	/* The declaration that says which operands are borrowed, if any. */
	struct function_decl *fn;
	int param;
	/* A borrowed receiver or `==` operand, with the type it borrows. */
	const struct type_ref *borrow_type;
};

static bool expression_has_call(struct expression *expr)
{
	switch (expr->type) {
	case EXPR_CALL:
		return true;
	case EXPR_BORROW:
		return expression_has_call(expr->borrow_expression.operand);
	case EXPR_UNARY:
		return expression_has_call(expr->unary_expression.operand);
	case EXPR_CAST:
		return expression_has_call(expr->cast_expression.operand);
	case EXPR_BINARY:
		return expression_has_call(expr->binary_expression.left) ||
		       expression_has_call(expr->binary_expression.right);
	case EXPR_FIELD_ACCESS:
		return expression_has_call(expr->field_access_expression.object);
	case EXPR_STRUCT_LITERAL:
		for (int i = 0; i < expr->struct_literal_expression.nr_fields; i++) {
			if (expression_has_call(expr->struct_literal_expression.fields[i].value)) {
				return true;
			}
		}
		return false;
	case EXPR_ENUM_CONSTRUCTOR:
		for (int i = 0; i < expr->enum_constructor_expression.nr_fields; i++) {
			if (expression_has_call(expr->enum_constructor_expression.fields[i].value)) {
				return true;
			}
		}
		return false;
	case EXPR_MATCH:
		return true;
	case EXPR_OLD:
		return expression_has_call(expr->old_expression.operand);
	default:
		return false;
	}
}

/* A literal has the same value whenever it is evaluated. */
static bool operand_is_literal(const struct operand *op)
{
	return op->expr->type == EXPR_INTEGER || op->expr->type == EXPR_BOOL ||
	       op->expr->type == EXPR_STRING;
}

static void emit_operand_value(const struct operand *op, struct emit_ctx *ctx, FILE *out)
{
	if (op->borrow_type) {
		emit_borrow_arg(op->expr, op->borrow_type, ctx, out);
	} else {
		emit_call_arg(op->expr, op->fn, op->param, ctx, out);
	}
}

/*
 * Opens a sequenced operation over `ops` and returns its id, or -1 if the
 * order of the operands cannot be observed and they are emitted in place.
 */
static int seq_open(const struct operand *ops, int n, struct emit_ctx *ctx, FILE *out)
{
	static int next_id;
	int movable = 0;
	bool has_call = false;
	for (int i = 0; i < n; i++) {
		if (!operand_is_literal(&ops[i])) {
			movable++;
		}
		has_call = has_call || expression_has_call(ops[i].expr);
	}
	if (movable < 2 || !has_call) {
		return -1;
	}
	int id = next_id++;
	fprintf(out, "({ ");
	for (int i = 0; i < n; i++) {
		if (operand_is_literal(&ops[i])) {
			continue;
		}
		fprintf(out, "__auto_type __hc_s%d_%d = ", id, i);
		emit_operand_value(&ops[i], ctx, out);
		fprintf(out, "; ");
	}
	return id;
}

static void seq_operand(const struct operand *ops, int i, int id,
                        struct emit_ctx *ctx, FILE *out)
{
	if (id >= 0 && !operand_is_literal(&ops[i])) {
		fprintf(out, "__hc_s%d_%d", id, i);
	} else {
		emit_operand_value(&ops[i], ctx, out);
	}
}

static void seq_close(int id, FILE *out)
{
	if (id >= 0) {
		fprintf(out, "; })");
	}
}

/* The arguments of `call` as operands, after `first` operands already set. */
static int call_operands(struct operand *ops, int first, struct expression *call,
                         struct function_decl *fn)
{
	for (int i = 0; i < call->call_expression.argc; i++) {
		ops[first + i] = (struct operand){
			.expr = call->call_expression.args[i], .fn = fn, .param = i,
		};
	}
	return first + call->call_expression.argc;
}

static void emit_method_call(struct expression *expr, struct emit_ctx *ctx, FILE *out)
{
	struct operand ops[MAX_ARGS + 1] = {0};
	int nr_ops;
	int seq;
	struct expression *callee = expr->call_expression.callee;
	struct expression *recv = callee->field_access_expression.object;
	const char *method_name = callee->field_access_expression.field_name;

	if (expr->call_expression.is_c_zeroed) {
		fprintf(out, "((%s){0})", type_ref_c_name(&expr->call_expression.c_ret_type));
		return;
	}
	if (expr->call_expression.is_c_call) {
		nr_ops = call_operands(ops, 0, expr, NULL);
		seq = seq_open(ops, nr_ops, ctx, out);
		fprintf(out, "%s(", method_name);
		for (int i = 0; i < nr_ops; i++) {
			fprintf(out, "%s", i ? ", " : "");
			seq_operand(ops, i, seq, ctx, out);
		}
		fprintf(out, ")");
		seq_close(seq, out);
		return;
	}

	if (recv->type == EXPR_FIELD_ACCESS &&
	    recv->field_access_expression.object->type == EXPR_IDENT &&
	    strcmp(recv->field_access_expression.object->ident_expression.name, "C") == 0 &&
	    !ctx__lookup(ctx, "C") &&
	    strcmp(recv->field_access_expression.field_name, "Str") == 0) {
		if (strcmp(method_name, "null") == 0) {
			fprintf(out, "((hm__c_str)NULL)");
			return;
		}
		if (strcmp(method_name, "from_ptr") == 0) {
			fprintf(out, "((hm__c_str)(");
			emit_expression(expr->call_expression.args[0], ctx, out);
			fprintf(out, "))");
			return;
		}
		error("unknown C.Str method: %s", method_name);
	}

	if (recv->type == EXPR_IDENT) {
		/* Value symbols shadow type and effect names in expression position. */
		struct symbol *sym = ctx__lookup(ctx, recv->ident_expression.name);
		struct effect_decl *e = sym ? NULL : module__lookup_effect(ctx->mod, recv->ident_expression.name);
		if (e) {
			struct function_decl *op = effect_decl__lookup_operation(e, method_name);
			/* Operation call: dispatch through the handler in effect. */
			nr_ops = call_operands(ops, 0, expr, op);
			seq = seq_open(ops, nr_ops, ctx, out);
			fprintf(out, "hm__%s__h->%s__f(hm__%s__h->__hc_self", e->name, method_name, e->name);
			for (int i = 0; i < nr_ops; i++) {
				fprintf(out, ", ");
				seq_operand(ops, i, seq, ctx, out);
			}
			fprintf(out, ")");
			seq_close(seq, out);
			return;
		}
		struct type_decl *t = sym ? NULL : module__lookup_type(ctx->mod, recv->ident_expression.name);
		if (t) {
			struct function_decl *m = type_decl__lookup_method(t, method_name);
			if (m && !m->has_self) {
				bool first = true;
				nr_ops = call_operands(ops, 0, expr, m);
				seq = seq_open(ops, nr_ops, ctx, out);
				fprintf(out, "hm__%s__%s(", t->name, method_name);
				emit_handler_args(m, ctx->mod, &first, out);
				for (int i = 0; i < nr_ops; i++) {
					fprintf(out, "%s", first ? "" : ", ");
					seq_operand(ops, i, seq, ctx, out);
					first = false;
				}
				fprintf(out, ")");
				seq_close(seq, out);
				return;
			}
		}
	}

	struct type_ref recv_type = infer_type(recv, ctx);
	if (recv_type.primitive == TYPE_C_STR) {
		if (strcmp(method_name, "is_null") == 0) {
			fprintf(out, "((");
			emit_expression(recv, ctx, out);
			fprintf(out, ") == NULL)");
			return;
		}
		if (strcmp(method_name, "as_ptr") == 0) {
			fprintf(out, "(");
			emit_expression(recv, ctx, out);
			fprintf(out, ")");
			return;
		}
		if (strcmp(method_name, "to_raw") == 0) {
			fprintf(out, "((const void *)(");
			emit_expression(recv, ctx, out);
			fprintf(out, "))");
			return;
		}
	}
	if (recv_type.primitive != TYPE_STRUCT &&
	    strcmp(method_name, "eq") == 0 && type_ref__is_primitive_eq(&recv_type)) {
		ops[0] = (struct operand){ .expr = recv };
		nr_ops = call_operands(ops, 1, expr, NULL);
		seq = seq_open(ops, nr_ops, ctx, out);
		fprintf(out, "((");
		seq_operand(ops, 0, seq, ctx, out);
		fprintf(out, ") == (");
		seq_operand(ops, 1, seq, ctx, out);
		fprintf(out, "))");
		seq_close(seq, out);
		return;
	}
	if (recv_type.primitive != TYPE_STRUCT) {
		error("method call receiver has no resolved type: .%s", method_name);
	}
	struct type_decl *t = module__lookup_type(ctx->mod, recv_type.struct_name);
	if (!t) {
		error("unknown type for method call: %s", recv_type.struct_name);
	}
	struct function_decl *m = type_decl__lookup_method(t, method_name);
	if (!m || !m->has_self) {
		error("unknown instance method %s on %s", method_name, t->name);
	}

	if (m->self_mut) {
		/* Same mutability rule as assignment: the receiver's root must be a
		 * mutable binding or a mutable borrow-returning expression. */
		struct expression *root_expr = recv;
		while (root_expr->type == EXPR_FIELD_ACCESS) {
			root_expr = root_expr->field_access_expression.object;
		}
		if (root_expr->is_borrow_result) {
			if (!root_expr->is_mut_borrow_result) {
				error("cannot call mutating method '%s.%s' through immutable borrow",
				      t->name, method_name);
			}
		} else {
			struct symbol *root = lvalue_root_symbol(recv, ctx);
			if (!root) {
				error("cannot call mutating method '%s.%s' on a non-lvalue receiver",
				      t->name, method_name);
			}
			switch (root->kind) {
			case BINDING_LET:
				error("cannot call mutating method '%s.%s' on let binding '%s'",
				      t->name, method_name, root->name);
			case BINDING_PARAM:
				error("cannot call mutating method '%s.%s' on value parameter '%s'",
				      t->name, method_name, root->name);
			case BINDING_BORROW_IMMUT:
				error("cannot call mutating method '%s.%s' through immutable borrow '%s'",
				      t->name, method_name, root->name);
			case BINDING_SELF_IMMUT:
				error("cannot call mutating method '%s.%s' through immutable 'Ref<Self>' receiver",
				      t->name, method_name);
			case BINDING_VAR:
			case BINDING_BORROW_MUT:
			case BINDING_SELF_MUT:
				break;
			}
		}
	}

	ops[0] = (struct operand){ .expr = recv, .borrow_type = &recv_type };
	nr_ops = call_operands(ops, 1, expr, m);
	seq = seq_open(ops, nr_ops, ctx, out);
	fprintf(out, "hm__%s__%s(", t->name, method_name);
	seq_operand(ops, 0, seq, ctx, out);
	bool first = false;
	emit_handler_args(m, ctx->mod, &first, out);
	for (int i = 1; i < nr_ops; i++) {
		fprintf(out, ", ");
		seq_operand(ops, i, seq, ctx, out);
	}
	fprintf(out, ")");
	seq_close(seq, out);
}

static void emit_match(struct match_statement *m, const char *result_var,
                       struct emit_ctx *ctx, int indent, FILE *out);

static void emit_expression(struct expression *expr, struct emit_ctx *ctx, FILE *out)
{
	switch (expr->type) {
	case EXPR_IDENT: {
		const char *name = expr->ident_expression.name;
		if (strcmp(name, "print") == 0 && !ctx__lookup(ctx, name) &&
		    !module__lookup_function(ctx->mod, name)) {
			fprintf(out, "hermit_print");
			break;
		}
		if (strcmp(name, "assert") == 0 && !ctx__lookup(ctx, name) &&
		    !module__lookup_function(ctx->mod, name)) {
			fprintf(out, "hermit_assert");
			break;
		}
		struct symbol *sym = ctx__lookup(ctx, name);
		if (sym) {
			if (sym->is_pointer) {
				fprintf(out, "(*%s)", sym->c_name);
			} else {
				fprintf(out, "%s", sym->c_name);
			}
			break;
		}
		struct const_decl *cd = module__lookup_const(ctx->mod, name);
		if (cd) {
			fprintf(out, "hc_const__%s", cd->name);
			break;
		}
		if (strcmp(name, "main") == 0) {
			fprintf(out, "main");
		} else {
			fprintf(out, "hm__%s", name);
		}
		break;
	}
	case EXPR_STRING:
		if (expr->string_expression.is_c_str) {
			fprintf(out, "\"");
		} else {
			fprintf(out, "(hm__%s){ .ptr__f = (void *)\"", ctx->mod->slice_u8_type);
		}
		for (int i = 0; expr->string_expression.value[i]; i++) {
			switch (expr->string_expression.value[i]) {
			case '\n':
				fprintf(out, "\\n");
				break;
			case '\t':
				fprintf(out, "\\t");
				break;
			case '\r':
				fprintf(out, "\\r");
				break;
			case '\\':
				fprintf(out, "\\\\");
				break;
			case '"':
				fprintf(out, "\\\"");
				break;
			default:
				fprintf(out, "%c", expr->string_expression.value[i]);
				break;
			}
		}
		if (expr->string_expression.is_c_str) {
			fprintf(out, "\"");
		} else {
			fprintf(out, "\", .len__f = %zuULL }", strlen(expr->string_expression.value));
		}
		break;
	case EXPR_INTEGER:
		/* A value above the signed 64-bit range has no signed C type;
		 * say so, or the C compiler warns that it picked unsigned. */
		fprintf(out, expr->integer_expression.value > 9223372036854775807ULL ? "%lluULL" : "%llu",
		        expr->integer_expression.value);
		break;
	case EXPR_BOOL:
		fprintf(out, "%d", expr->bool_expression.value ? 1 : 0);
		break;
	case EXPR_BORROW:
		emit_expression(expr->borrow_expression.operand, ctx, out);
		break;
	case EXPR_UNARY:
		if (strcmp(expr->unary_expression.op, "~") == 0 &&
		    expr->unary_expression.has_op_type) {
			const char *ty = type_ref_c_name(&expr->unary_expression.op_type);
			fprintf(out, "((%s)(~(%s)(", ty, ty);
			emit_expression(expr->unary_expression.operand, ctx, out);
			fprintf(out, ")))");
			break;
		}
		if (strcmp(expr->unary_expression.op, "-") == 0 &&
		    expr->unary_expression.has_op_type) {
			/* Negate in unsigned arithmetic, where overflow wraps. */
			const char *ty = type_ref_c_name(&expr->unary_expression.op_type);
			fprintf(out, "((%s)(0 - (uint64_t)(", ty);
			emit_expression(expr->unary_expression.operand, ctx, out);
			fprintf(out, ")))");
			break;
		}
		fprintf(out, "(%s", expr->unary_expression.op);
		emit_expression(expr->unary_expression.operand, ctx, out);
		fprintf(out, ")");
		break;
	case EXPR_CAST:
		/* A C cast between integer types wraps as the spec requires;
		 * narrowing to a signed type does so on every compiler hc targets. */
		fprintf(out, "((%s)", type_ref_c_name(&expr->cast_expression.type));
		emit_expression(expr->cast_expression.operand, ctx, out);
		fprintf(out, ")");
		break;
	case EXPR_BINARY: {
		const char *op = expr->binary_expression.op;
		struct expression *left = expr->binary_expression.left;
		struct expression *right = expr->binary_expression.right;
		/* `&&` and `||` evaluate their right operand conditionally, and C
		 * already sequences them. */
		bool short_circuit = strcmp(op, "&&") == 0 || strcmp(op, "||") == 0;
		struct operand ops[2] = { { .expr = left }, { .expr = right } };
		struct type_ref lt = infer_type(left, ctx);
		if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) {
			if (lt.primitive == TYPE_STRUCT) {
				struct type_decl *td = module__lookup_type(ctx->mod, lt.struct_name);
				if (td) {
					bool is_ne = strcmp(op, "!=") == 0;
					ops[0].borrow_type = &lt;
					ops[1].borrow_type = &lt;
					int seq = seq_open(ops, 2, ctx, out);
					if (is_ne) {
						fprintf(out, "(!");
					}
					fprintf(out, "hm__%s__eq(", td->name);
					seq_operand(ops, 0, seq, ctx, out);
					fprintf(out, ", ");
					seq_operand(ops, 1, seq, ctx, out);
					fprintf(out, ")");
					if (is_ne) {
						fprintf(out, ")");
					}
					seq_close(seq, out);
					break;
				}
			}
		}
		int seq = short_circuit ? -1 : seq_open(ops, 2, ctx, out);
		if ((strcmp(op, "&") == 0 || strcmp(op, "|") == 0 || strcmp(op, "^") == 0) &&
		    expr->binary_expression.has_op_type) {
			const char *ty = type_ref_c_name(&expr->binary_expression.op_type);
			fprintf(out, "((%s)((%s)(", ty, ty);
			seq_operand(ops, 0, seq, ctx, out);
			fprintf(out, ") %s (%s)(", op, ty);
			seq_operand(ops, 1, seq, ctx, out);
			fprintf(out, ")))");
			seq_close(seq, out);
			break;
		}
		if ((strcmp(op, "<<") == 0 || strcmp(op, ">>") == 0) &&
		    expr->binary_expression.has_op_type) {
			bool is_right = strcmp(op, ">>") == 0;
			const char *suffix =
				primitive_type_helper_suffix(expr->binary_expression.op_type.primitive);
			fprintf(out, "hermit_%s_%s((", is_right ? "shr" : "shl", suffix);
			seq_operand(ops, 0, seq, ctx, out);
			fprintf(out, "), (uint64_t)(");
			seq_operand(ops, 1, seq, ctx, out);
			fprintf(out, "))");
			seq_close(seq, out);
			break;
		}
		bool is_wrapping = strcmp(op, "+") == 0 || strcmp(op, "-") == 0 ||
		                   strcmp(op, "*") == 0;
		bool is_division = strcmp(op, "/") == 0 || strcmp(op, "%") == 0;
		if (is_wrapping && expr->binary_expression.has_op_type) {
			/*
			 * Signed overflow is undefined in C, and operands narrower
			 * than int are promoted. Compute in 64-bit unsigned
			 * arithmetic and truncate to the operand type, which is the
			 * result modulo 2^N for every width.
			 */
			const char *ty = type_ref_c_name(&expr->binary_expression.op_type);
			fprintf(out, "((%s)((uint64_t)(", ty);
			seq_operand(ops, 0, seq, ctx, out);
			fprintf(out, ") %s (uint64_t)(", op);
			seq_operand(ops, 1, seq, ctx, out);
			fprintf(out, ")))");
			seq_close(seq, out);
			break;
		}
		if (is_division && expr->binary_expression.has_op_type) {
			const char *ty = type_ref_c_name(&expr->binary_expression.op_type);
			fprintf(out, "HERMIT_%s(%s, ", op[0] == '/' ? "DIV" : "REM", ty);
			seq_operand(ops, 0, seq, ctx, out);
			fprintf(out, ", ");
			seq_operand(ops, 1, seq, ctx, out);
			fprintf(out, ")");
			seq_close(seq, out);
			break;
		}
		fprintf(out, "(");
		seq_operand(ops, 0, seq, ctx, out);
		fprintf(out, " %s ", op);
		seq_operand(ops, 1, seq, ctx, out);
		fprintf(out, ")");
		seq_close(seq, out);
		break;
	}
	case EXPR_CALL:
		if (expr->call_expression.is_bitcast) {
			const char *from = type_ref_c_name(&expr->call_expression.bitcast_from);
			const char *to = type_ref_c_name(&expr->call_expression.bitcast_to);
			int id = bitcast_list__find(ctx->bitcasts, from, to);
			if (id < 0) {
				error("internal error: missing bitcast helper");
			}
			fprintf(out, "hermit_bitcast_%d(", id);
			emit_expression(expr->call_expression.args[0], ctx, out);
			fprintf(out, ")");
			break;
		}
		if (expr->call_expression.is_forget) {
			fprintf(out, "((void)(");
			emit_expression(expr->call_expression.args[0], ctx, out);
			fprintf(out, "))");
			break;
		}
		if (expr->call_expression.callee->type == EXPR_FIELD_ACCESS) {
			if (expr->is_borrow_result) {
				fprintf(out, "(*(");
				emit_method_call(expr, ctx, out);
				fprintf(out, "))");
			} else {
				emit_method_call(expr, ctx, out);
			}
			break;
		}
		{
			bool first = true;
			struct expression *callee = expr->call_expression.callee;
			struct function_decl *f = NULL;
			if (callee->type == EXPR_IDENT && !ctx__lookup(ctx, callee->ident_expression.name)) {
				f = module__lookup_function(ctx->mod, callee->ident_expression.name);
			}
			struct operand ops[MAX_ARGS] = {0};
			int nr_ops = call_operands(ops, 0, expr, f);
			if (expr->is_borrow_result) {
				fprintf(out, "(*(");
			}
			int seq = seq_open(ops, nr_ops, ctx, out);
			emit_expression(callee, ctx, out);
			fprintf(out, "(");
			if (f) {
				emit_handler_args(f, ctx->mod, &first, out);
			}
			for (int i = 0; i < nr_ops; i++) {
				fprintf(out, "%s", first ? "" : ", ");
				seq_operand(ops, i, seq, ctx, out);
				first = false;
			}
			fprintf(out, ")");
			seq_close(seq, out);
			if (expr->is_borrow_result) {
				fprintf(out, "))");
			}
		}
		break;
	case EXPR_STRUCT_LITERAL:
		if (expr->struct_literal_expression.nr_fields == 0) {
			/* Empty braces are a GNU extension / C23; use {0} for C17. */
			fprintf(out, "((hm__%s){0})", expr->struct_literal_expression.type_name);
			break;
		}
		{
			int n = expr->struct_literal_expression.nr_fields;
			struct operand ops[MAX_FIELDS] = {0};
			for (int i = 0; i < n; i++) {
				ops[i] = (struct operand){
					.expr = expr->struct_literal_expression.fields[i].value,
				};
			}
			int seq = seq_open(ops, n, ctx, out);
			fprintf(out, "((hm__%s){", expr->struct_literal_expression.type_name);
			for (int i = 0; i < n; i++) {
				struct field_init *f = &expr->struct_literal_expression.fields[i];
				fprintf(out, ".%s__f = ", f->name);
				seq_operand(ops, i, seq, ctx, out);
				if (i < n - 1) {
					fprintf(out, ", ");
				}
			}
			fprintf(out, "})");
			seq_close(seq, out);
		}
		break;
	case EXPR_ENUM_CONSTRUCTOR: {
		const char *enum_name = expr->enum_constructor_expression.enum_name;
		const char *variant_name = expr->enum_constructor_expression.variant_name;
		if (strcmp(enum_name, "C") == 0 && !ctx__lookup(ctx, "C")) {
			char cname[MAX_TYPE_NAME];
			snprintf(cname, sizeof(cname), "C.%s", variant_name);
			struct type_decl *ct = module__lookup_type(ctx->mod, cname);
			if (!ct || !ct->is_c_type) {
				error("unknown C struct '%s' in literal", cname);
			}
			if (expr->enum_constructor_expression.nr_fields == 0) {
				fprintf(out, "((%s){0})", ct->c_spelling);
				break;
			}
			int nc = expr->enum_constructor_expression.nr_fields;
			struct operand cops[MAX_FIELDS] = {0};
			for (int i = 0; i < nc; i++) {
				cops[i] = (struct operand){
					.expr = expr->enum_constructor_expression.fields[i].value,
				};
			}
			int cseq = seq_open(cops, nc, ctx, out);
			fprintf(out, "((%s){", ct->c_spelling);
			for (int i = 0; i < nc; i++) {
				struct field_init *f = &expr->enum_constructor_expression.fields[i];
				fprintf(out, ".%s = ", f->name);
				seq_operand(cops, i, cseq, ctx, out);
				if (i < nc - 1) {
					fprintf(out, ", ");
				}
			}
			fprintf(out, "})");
			seq_close(cseq, out);
			break;
		}
		if (ctx__lookup(ctx, enum_name)) {
			error("local '%s' shadows enum type", enum_name);
		}
		struct type_decl *e = module__lookup_enum(ctx->mod, enum_name);
		if (!e) {
			error("unknown enum '%s' in constructor", enum_name);
		}
		int idx = enum_decl__variant_index(e, variant_name);
		if (idx < 0) {
			error("unknown variant '%s' in enum '%s'", variant_name, enum_name);
		}
		int n = expr->enum_constructor_expression.nr_fields;
		struct operand ops[MAX_FIELDS] = {0};
		for (int i = 0; i < n; i++) {
			ops[i] = (struct operand){
				.expr = expr->enum_constructor_expression.fields[i].value,
			};
		}
		int seq = seq_open(ops, n, ctx, out);
		fprintf(out, "((hm__%s){.tag = hm__%s__%s", enum_name, enum_name, variant_name);
		if (n > 0) {
			fprintf(out, ", .payload.%s__f = {", variant_name);
			for (int i = 0; i < n; i++) {
				struct field_init *f = &expr->enum_constructor_expression.fields[i];
				fprintf(out, ".%s__f = ", f->name);
				seq_operand(ops, i, seq, ctx, out);
				if (i < n - 1) {
					fprintf(out, ", ");
				}
			}
			fprintf(out, "}");
		}
		fprintf(out, "})");
		seq_close(seq, out);
		break;
	}
	case EXPR_FIELD_ACCESS: {
		if (expr->field_access_expression.is_c_value) {
			fprintf(out, "(%s)", expr->field_access_expression.field_name);
			break;
		}
		struct expression *obj = expr->field_access_expression.object;
		if (obj->type == EXPR_IDENT) {
			const char *name = obj->ident_expression.name;
			struct type_decl *e = module__lookup_enum(ctx->mod, name);
			if (e && ctx__lookup(ctx, name)) {
				error("local '%s' shadows enum type", name);
			}
			if (e && !ctx__lookup(ctx, name)) {
				const char *variant_name = expr->field_access_expression.field_name;
				int idx = enum_decl__variant_index(e, variant_name);
				if (idx < 0) {
					error("unknown variant '%s' in enum '%s'", variant_name, e->name);
				}
				if (e->variants[idx].has_payload) {
					error("variant '%s' of enum '%s' requires payload fields",
					      variant_name, e->name);
				}
				fprintf(out, "((hm__%s){.tag = hm__%s__%s})", e->name, e->name, variant_name);
				break;
			}
		}
		if (ident_is_pointer(obj, ctx)) {
			struct symbol *sym = ctx__lookup(ctx, obj->ident_expression.name);
			fprintf(out, "%s->%s%s", sym->c_name, expr->field_access_expression.field_name,
			        expr->field_access_expression.is_c_field ? "" : "__f");
			break;
		}
		emit_expression(obj, ctx, out);
		fprintf(out, ".%s%s", expr->field_access_expression.field_name,
		        expr->field_access_expression.is_c_field ? "" : "__f");
		break;
	}
	case EXPR_MATCH: {
		struct match_statement *m = expr->match_expression;
		int rid = ctx__next_local_id(ctx);
		char res_var[64];
		snprintf(res_var, sizeof(res_var), "__hc_mres_%d", rid);
		fprintf(out, "({\n");
		fprintf(out, "\t%s %s;\n", type_ref_c_name(&m->result_type), res_var);
		emit_match(m, res_var, ctx, 1, out);
		if (m->all_diverge) {
			fprintf(out, "\t__builtin_unreachable();\n");
		}
		fprintf(out, "\t%s;\n})", res_var);
		break;
	}
	}
}

static void emit_statement(struct statement *stmt, struct emit_ctx *ctx, int indent, FILE *out);

static void emit_match_arm_body(struct match_arm *arm, const char *result_var,
                                struct emit_ctx *ctx, int indent, FILE *out)
{
	if (!result_var) {
		if (arm->is_expr) {
			for (int k = 0; k < indent; k++) {
				fprintf(out, "\t");
			}
			emit_expression(arm->expr, ctx, out);
			fprintf(out, ";\n");
		} else {
			for (struct statement *body = arm->body; body; body = body->next) {
				emit_statement(body, ctx, indent, out);
			}
		}
		return;
	}

	if (arm->is_expr) {
		for (int k = 0; k < indent; k++) {
			fprintf(out, "\t");
		}
		fprintf(out, "%s = ", result_var);
		emit_expression(arm->expr, ctx, out);
		fprintf(out, ";\n");
		return;
	}

	struct statement *last = arm->body;
	while (last && last->next) {
		last = last->next;
	}
	if (last && last->type == STMT_EXPRESSION) {
		for (struct statement *s = arm->body; s != last; s = s->next) {
			emit_statement(s, ctx, indent, out);
		}
		for (int k = 0; k < indent; k++) {
			fprintf(out, "\t");
		}
		fprintf(out, "%s = ", result_var);
		emit_expression(last->expression_statement.expr, ctx, out);
		fprintf(out, ";\n");
		return;
	}
	if (last && last->type == STMT_MATCH && last->match_statement.has_result) {
		for (struct statement *s = arm->body; s != last; s = s->next) {
			emit_statement(s, ctx, indent, out);
		}
		for (int k = 0; k < indent; k++) {
			fprintf(out, "\t");
		}
		emit_match(&last->match_statement, result_var, ctx, indent, out);
		return;
	}
	for (struct statement *body = arm->body; body; body = body->next) {
		emit_statement(body, ctx, indent, out);
	}
}

/*
 * A struct has a single shape, so a match on it is a plain destructuring:
 * one arm whose pattern names the struct and binds its fields as locals.
 */
static void emit_struct_match(struct match_statement *m, struct type_decl *s,
                              const char *result_var, struct emit_ctx *ctx,
                              int indent, FILE *out)
{
	struct expression *subject = m->subject;
	struct match_arm *arm = &m->arms[0];
	struct variant_decl *v = &s->variants[0];

	if (m->nr_arms != 1 || strcmp(arm->variant_name, s->name) != 0) {
		error("match on struct '%s' takes exactly one arm, with pattern '%s { ... }'",
		      s->name, s->name);
	}
	if (!arm->has_bindings) {
		error("struct pattern '%s' needs braces: write '{ .. }' to ignore or '{ field, ... }' to bind",
		      s->name);
	}
	if (arm->nr_bindings == 0 && !arm->has_rest && v->nr_fields > 0) {
		error("empty pattern braces for struct '%s': use '{ .. }' to ignore all fields or list bindings",
		      s->name);
	}
	if (!arm->has_rest) {
		for (int j = 0; j < v->nr_fields; j++) {
			bool bound = false;
			for (int k = 0; k < arm->nr_bindings; k++) {
				if (strcmp(v->fields[j].name, arm->bindings[k].field_name) == 0) {
					bound = true;
					break;
				}
			}
			if (!bound) {
				error("missing field '%s' of struct '%s' in pattern: bind it or add '..'",
				      v->fields[j].name, s->name);
			}
		}
	}

	/* Borrowed matches alias via pointer; owned matches materialize by value. */
	bool subject_is_pointer = m->is_borrow || ident_is_pointer(subject, ctx);
	const char *deref = subject_is_pointer ? "->" : ".";
	int mid = ctx__next_local_id(ctx);
	fprintf(out, "{\n");
	for (int i = 0; i < indent + 1; i++) {
		fprintf(out, "\t");
	}
	struct type_ref st = { .primitive = TYPE_STRUCT };
	snprintf(st.struct_name, sizeof(st.struct_name), "%s", s->name);
	if (m->is_borrow) {
		fprintf(out, "%s%s *__hc_match_%d = ",
		        m->is_mut_borrow ? "" : "const ",
		        s->is_c_type ? s->c_spelling : type_ref_c_name(&st), mid);
		emit_borrow_arg(subject, &st, ctx, out);
		fprintf(out, ";\n");
	} else if (subject_is_pointer) {
		struct symbol *sym = ctx__lookup(ctx, subject->ident_expression.name);
		fprintf(out, "const %s *__hc_match_%d = %s;\n",
		        s->is_c_type ? s->c_spelling : type_ref_c_name(&sym->type), mid, sym->c_name);
	} else {
		fprintf(out, "%s __hc_match_%d = ", type_ref_c_name(&st), mid);
		emit_expression(subject, ctx, out);
		fprintf(out, ";\n");
	}

	int saved_locals = ctx->nr_locals;
	for (int j = 0; j < arm->nr_bindings; j++) {
		struct field_binding *b = &arm->bindings[j];
		struct type_ref field_type = {0};
		bool found = false;
		for (int k = 0; k < v->nr_fields; k++) {
			if (strcmp(v->fields[k].name, b->field_name) == 0) {
				field_type = v->fields[k].type;
				found = true;
				break;
			}
		}
		if (!found) {
			error("unknown field '%s' in struct '%s'", b->field_name, s->name);
		}
		for (int k = 0; k < indent + 1; k++) {
			fprintf(out, "\t");
		}
		char binding_c_name[MAX_C_NAME_LEN];
		snprintf(binding_c_name, MAX_C_NAME_LEN, "%s__l%d",
		         b->binding_name, ctx__next_local_id(ctx));
		if (m->is_borrow) {
			fprintf(out, "%s%s *%s = &__hc_match_%d%s%s%s;\n",
			        m->is_mut_borrow ? "" : "const ",
			        type_ref_c_name(&field_type),
			        binding_c_name, mid, deref, b->field_name, field_suffix(s));
			ctx__push(ctx, b->binding_name, binding_c_name, field_type, true,
			          m->is_mut_borrow ? BINDING_BORROW_MUT : BINDING_BORROW_IMMUT);
		} else {
			fprintf(out, "__auto_type %s = __hc_match_%d%s%s%s;\n",
			        binding_c_name, mid, deref, b->field_name, field_suffix(s));
			ctx__push(ctx, b->binding_name, binding_c_name, field_type, false, BINDING_LET);
		}
	}

	emit_match_arm_body(arm, result_var, ctx, indent + 1, out);
	ctx->nr_locals = saved_locals;

	for (int i = 0; i < indent; i++) {
		fprintf(out, "\t");
	}
	fprintf(out, "}\n");
}

static void emit_match(struct match_statement *m, const char *result_var,
                       struct emit_ctx *ctx, int indent, FILE *out)
{
	struct expression *subject = m->subject;
	struct type_ref subject_type = infer_type(subject, ctx);
	if (subject_type.primitive != TYPE_STRUCT) {
		error("match subject is not an enum or struct type");
	}
	struct type_decl *s = module__lookup_struct(ctx->mod, subject_type.struct_name);
	if (s) {
		emit_struct_match(m, s, result_var, ctx, indent, out);
		return;
	}
	struct type_decl *e = module__lookup_enum(ctx->mod, subject_type.struct_name);
	if (!e) {
		error("match subject is not an enum or struct type: %s", subject_type.struct_name);
	}
	bool subject_is_pointer = ident_is_pointer(subject, ctx);

	bool seen[MAX_VARIANTS] = {0};
	bool has_wildcard = false;
	for (int i = 0; i < m->nr_arms; i++) {
		struct match_arm *arm = &m->arms[i];
		if (strcmp(arm->variant_name, "_") == 0) {
			/* The wildcard arm takes every variant not named before it. */
			if (arm->has_bindings) {
				error("the wildcard arm '_' takes no pattern braces");
			}
			if (i != m->nr_arms - 1) {
				error("the wildcard arm '_' must be the last arm of the match");
			}
			has_wildcard = true;
			continue;
		}
		int idx = enum_decl__variant_index(e, arm->variant_name);
		if (idx < 0) {
			error("unknown variant '%s' in match on enum '%s'",
			      arm->variant_name, e->name);
		}
		if (seen[idx]) {
			error("duplicate match arm for variant '%s'", arm->variant_name);
		}
		struct variant_decl *v = &e->variants[idx];
		if (arm->has_bindings && !v->has_payload) {
			error("unit variant '%s' of enum '%s' takes no pattern braces — write '%s' instead",
			      arm->variant_name, e->name, arm->variant_name);
		}
		if (v->has_payload && !arm->has_bindings) {
			error("variant '%s' of enum '%s' has a payload: write '{ .. }' to ignore or '{ field, ... }' to bind",
			      arm->variant_name, e->name);
		}
		if (arm->has_bindings && v->has_payload && arm->nr_bindings == 0 && !arm->has_rest) {
			error("empty pattern braces for record variant '%s' of enum '%s': use '{ .. }' to ignore all fields or list bindings",
			      arm->variant_name, e->name);
		}
		if (arm->has_bindings && v->has_payload && !arm->has_rest) {
			for (int j = 0; j < v->nr_fields; j++) {
				bool bound = false;
				for (int k = 0; k < arm->nr_bindings; k++) {
					if (strcmp(v->fields[j].name, arm->bindings[k].field_name) == 0) {
						bound = true;
						break;
					}
				}
				if (!bound) {
					error("missing field '%s' of variant '%s' in pattern: bind it or add '..'",
					      v->fields[j].name, arm->variant_name);
				}
			}
		}
		seen[idx] = true;
	}
	for (int i = 0; i < e->nr_variants; i++) {
		if (!seen[i] && !has_wildcard) {
			error("non-exhaustive match: missing variant '%s' of enum '%s'",
			      e->variants[i].name, e->name);
		}
	}

	/* Borrowed matches alias via pointer; owned matches materialize by value. */
	subject_is_pointer = m->is_borrow || subject_is_pointer;
	const char *deref = subject_is_pointer ? "->" : ".";
	int mid = ctx__next_local_id(ctx);
	fprintf(out, "{\n");
	for (int i = 0; i < indent + 1; i++) {
		fprintf(out, "\t");
	}
	if (m->is_borrow) {
		fprintf(out, "%shm__%s *__hc_match_%d = ",
		        m->is_mut_borrow ? "" : "const ", e->name, mid);
		emit_borrow_arg(subject, &subject_type, ctx, out);
		fprintf(out, ";\n");
	} else if (subject_is_pointer) {
		struct symbol *sym = ctx__lookup(ctx, subject->ident_expression.name);
		fprintf(out, "const hm__%s *__hc_match_%d = %s;\n", e->name, mid, sym->c_name);
	} else {
		fprintf(out, "hm__%s __hc_match_%d = ", e->name, mid);
		emit_expression(subject, ctx, out);
		fprintf(out, ";\n");
	}

	for (int i = 0; i < indent + 1; i++) {
		fprintf(out, "\t");
	}
	fprintf(out, "switch (__hc_match_%d%stag) {\n", mid, deref);

	for (int i = 0; i < m->nr_arms; i++) {
		struct match_arm *arm = &m->arms[i];
		bool is_wildcard = strcmp(arm->variant_name, "_") == 0;
		int idx = is_wildcard ? 0 : enum_decl__variant_index(e, arm->variant_name);
		struct variant_decl *v = &e->variants[idx];

		for (int j = 0; j < indent + 1; j++) {
			fprintf(out, "\t");
		}
		if (is_wildcard) {
			fprintf(out, "default: {\n");
		} else {
			fprintf(out, "case hm__%s__%s: {\n", e->name, v->name);
		}

		int saved_locals = ctx->nr_locals;
		for (int j = 0; j < arm->nr_bindings; j++) {
			struct field_binding *b = &arm->bindings[j];
			struct type_ref field_type = {0};
			bool found = false;
			for (int k = 0; k < v->nr_fields; k++) {
				if (strcmp(v->fields[k].name, b->field_name) == 0) {
					field_type = v->fields[k].type;
					found = true;
					break;
				}
			}
			if (!found) {
				error("unknown field '%s' in variant '%s' of enum '%s'",
				      b->field_name, v->name, e->name);
			}
			for (int k = 0; k < indent + 2; k++) {
				fprintf(out, "\t");
			}
			char binding_c_name[MAX_C_NAME_LEN];
			snprintf(binding_c_name, MAX_C_NAME_LEN, "%s__l%d",
			         b->binding_name, ctx__next_local_id(ctx));
			if (m->is_borrow) {
				fprintf(out, "%s%s *%s = &__hc_match_%d%spayload.%s__f.%s__f;\n",
				        m->is_mut_borrow ? "" : "const ",
				        type_ref_c_name(&field_type),
				        binding_c_name, mid, deref, v->name, b->field_name);
				ctx__push(ctx, b->binding_name, binding_c_name, field_type, true,
				          m->is_mut_borrow ? BINDING_BORROW_MUT : BINDING_BORROW_IMMUT);
			} else {
				fprintf(out, "__auto_type %s = __hc_match_%d%spayload.%s__f.%s__f;\n",
				        binding_c_name, mid, deref, v->name, b->field_name);
				ctx__push(ctx, b->binding_name, binding_c_name, field_type, false, BINDING_LET);
			}
		}

		emit_match_arm_body(arm, result_var, ctx, indent + 2, out);
		ctx->nr_locals = saved_locals;

		for (int j = 0; j < indent + 2; j++) {
			fprintf(out, "\t");
		}
		fprintf(out, "break;\n");
		for (int j = 0; j < indent + 1; j++) {
			fprintf(out, "\t");
		}
		fprintf(out, "}\n");
	}

	for (int i = 0; i < indent + 1; i++) {
		fprintf(out, "\t");
	}
	fprintf(out, has_wildcard ? ";\n" :
	        (ctx->mod->freestanding ? "default: hermit_panic(\"unreachable\");\n"
	                                : "default: abort();\n"));
	for (int i = 0; i < indent + 1; i++) {
		fprintf(out, "\t");
	}
	fprintf(out, "}\n");
	for (int i = 0; i < indent; i++) {
		fprintf(out, "\t");
	}
	fprintf(out, "}\n");
}

static void emit_statement(struct statement *stmt, struct emit_ctx *ctx, int indent, FILE *out)
{
	for (int i = 0; i < indent; i++) {
		fprintf(out, "\t");
	}

	switch (stmt->type) {
	case STMT_LET:
	case STMT_VAR: {
		enum binding_kind kind = stmt->type == STMT_VAR ? BINDING_VAR : BINDING_LET;
		bool annotated = stmt->binding_statement.has_type;
		struct expression *init = stmt->binding_statement.initializer;
		struct type_ref t = annotated ? stmt->binding_statement.type
		                              : infer_type(init, ctx);
		char c_name[MAX_C_NAME_LEN];
		snprintf(c_name, MAX_C_NAME_LEN, "%s__l%d", stmt->binding_statement.name,
		         ctx__next_local_id(ctx));
		if (init->is_borrow_result) {
			fprintf(out, "%s%s *%s = ",
			        init->is_mut_borrow_result ? "" : "const ",
			        type_ref_c_name(&t), c_name);
			emit_borrow_arg(init, &t, ctx, out);
			fprintf(out, ";\n");
			ctx__push(ctx, stmt->binding_statement.name, c_name, t, true,
			          init->is_mut_borrow_result ? BINDING_BORROW_MUT : BINDING_BORROW_IMMUT);
			break;
		}
		if (annotated) {
			/* The annotation fixes the C type, so an integer literal
			 * initializer is stored at the declared width. */
			fprintf(out, "%s %s = ", type_ref_c_name(&t), c_name);
		} else {
			fprintf(out, "__auto_type %s = ", c_name);
		}
		emit_expression(init, ctx, out);
		fprintf(out, ";\n");
		ctx__push(ctx, stmt->binding_statement.name, c_name, t, false, kind);
		break;
	}
	case STMT_ASSIGN: {
		struct expression *lhs = stmt->assign_statement.lhs;
		int line = stmt->assign_statement.line;
		struct expression *root = lhs;
		while (root->type == EXPR_FIELD_ACCESS) {
			root = root->field_access_expression.object;
		}
		if (root->is_borrow_result) {
			if (!root->is_mut_borrow_result) {
				error("%s:%d: error: cannot assign through immutable borrow",
				      ctx->mod->path, line);
			}
		} else {
			if (root->type != EXPR_IDENT) {
				error("%s:%d: error: left-hand side is not an lvalue", ctx->mod->path, line);
			}
			struct symbol *sym = ctx__lookup(ctx, root->ident_expression.name);
			if (!sym) {
				error("%s:%d: error: left-hand side is not an lvalue", ctx->mod->path, line);
			}
			bool root_is_bare = (lhs == root);
			switch (sym->kind) {
			case BINDING_LET:
				error("%s:%d: error: cannot assign to let binding '%s'",
				      ctx->mod->path, line, sym->name);
			case BINDING_PARAM:
				error("%s:%d: error: cannot assign to value parameter '%s'",
				      ctx->mod->path, line, sym->name);
			case BINDING_BORROW_IMMUT:
				error("%s:%d: error: cannot assign through immutable borrow '%s'",
				      ctx->mod->path, line, sym->name);
			case BINDING_SELF_IMMUT:
				error("%s:%d: error: cannot assign through immutable 'Ref<Self>' receiver",
				      ctx->mod->path, line);
			case BINDING_SELF_MUT:
				if (root_is_bare) {
					error("%s:%d: error: cannot assign to receiver 'self'; assign to a field instead",
					      ctx->mod->path, line);
				}
				break;
			case BINDING_BORROW_MUT:
			case BINDING_VAR:
				break;
			}
		}
		emit_expression(lhs, ctx, out);
		fprintf(out, " = ");
		emit_expression(stmt->assign_statement.rhs, ctx, out);
		fprintf(out, ";\n");
		break;
	}
	case STMT_IF: {
		fprintf(out, "if (");
		emit_expression(stmt->if_statement.condition, ctx, out);
		fprintf(out, ") {\n");
		int saved = ctx->nr_locals;
		for (struct statement *body = stmt->if_statement.then_body; body; body = body->next) {
			emit_statement(body, ctx, indent + 1, out);
		}
		ctx->nr_locals = saved;
		for (int i = 0; i < indent; i++) {
			fprintf(out, "\t");
		}
		if (stmt->if_statement.else_body) {
			fprintf(out, "} else {\n");
			for (struct statement *body = stmt->if_statement.else_body; body; body = body->next) {
				emit_statement(body, ctx, indent + 1, out);
			}
			ctx->nr_locals = saved;
			for (int i = 0; i < indent; i++) {
				fprintf(out, "\t");
			}
		}
		fprintf(out, "}\n");
		break;
	}
	case STMT_WHILE: {
		if (ctx->nr_loops >= MAX_LOOP_DEPTH) {
			error("loops nested too deeply");
		}
		int depth = ctx->nr_loops++;
		ctx->loop_ids[depth] = ctx->next_loop_id++;
		ctx->loop_breaks[depth] = false;

		fprintf(out, "while (");
		emit_expression(stmt->while_statement.condition, ctx, out);
		fprintf(out, ") {\n");
		int saved = ctx->nr_locals;
		for (struct statement *body = stmt->while_statement.body; body; body = body->next) {
			emit_statement(body, ctx, indent + 1, out);
		}
		ctx->nr_locals = saved;
		for (int i = 0; i < indent; i++) {
			fprintf(out, "\t");
		}
		fprintf(out, "}\n");

		ctx->nr_loops--;
		if (ctx->loop_breaks[depth]) {
			for (int i = 0; i < indent; i++) {
				fprintf(out, "\t");
			}
			fprintf(out, "__hc_break_%d:;\n", ctx->loop_ids[depth]);
		}
		break;
	}
	case STMT_BREAK:
		/* A `match` on an enum lowers to a C `switch`, where a C `break`
		 * would only leave the switch. Jump to the end of the loop instead. */
		if (ctx->nr_loops == 0) {
			error("'break' outside of a loop");
		}
		ctx->loop_breaks[ctx->nr_loops - 1] = true;
		fprintf(out, "goto __hc_break_%d;\n", ctx->loop_ids[ctx->nr_loops - 1]);
		break;
	case STMT_CONTINUE:
		/* C's `continue` already skips an enclosing `switch`. */
		fprintf(out, "continue;\n");
		break;
	case STMT_MATCH:
		emit_match(&stmt->match_statement, NULL, ctx, indent, out);
		break;
	case STMT_WITH: {
		struct with_statement *w = &stmt->with_statement;
		fprintf(out, "{\n");
		for (int i = 0; i < w->nr_handlers; i++) {
			struct handler_binding *h = &w->handlers[i];
			struct effect_decl *e = module__lookup_effect(ctx->mod, h->effect);
			struct symbol *sym = ctx__lookup(ctx, h->binding);
			if (!e || !sym || sym->type.primitive != TYPE_STRUCT) {
				error("cannot resolve handler '%s' for effect '%s'", h->binding, h->effect);
			}
			struct type_decl *t = module__lookup_type(ctx->mod, sym->type.struct_name);
			if (!t || !type_decl__handles(t, e)) {
				error("type '%s' is not a handler for effect '%s'",
				      sym->type.struct_name, h->effect);
			}
			for (int k = 0; k < indent + 1; k++) {
				fprintf(out, "\t");
			}
			/* The compound literal lives as long as this block, and the new
			 * `E__h` shadows any handler from the caller or an outer `with`. */
			fprintf(out, "const hm__%s__handler *hm__%s__h = &(hm__%s__handler){ .__hc_self = (void *)%s%s",
			        e->name, e->name, e->name, sym->is_pointer ? "" : "&", sym->c_name);
			for (int j = 0; j < e->nr_operations; j++) {
				const char *op = e->operations[j]->name;
				fprintf(out, ", .%s__f = hm__%s__%s__%s", op, e->name, t->name, op);
			}
			fprintf(out, " };\n");
		}
		int saved = ctx->nr_locals;
		char borrow_c_names[MAX_EFFECTS][MAX_C_NAME_LEN];
		struct type_ref borrow_types[MAX_EFFECTS];
		for (int i = 0; i < w->nr_borrows; i++) {
			struct borrow_binding *bb = &w->borrows[i];
			borrow_types[i] = bb->type.primitive != TYPE_UNKNOWN
			                      ? bb->type
			                      : infer_type(bb->target, ctx);
			snprintf(borrow_c_names[i], sizeof(borrow_c_names[i]), "%s__l%d",
			         bb->name, ctx__next_local_id(ctx));
			for (int k = 0; k < indent + 1; k++) {
				fprintf(out, "\t");
			}
			fprintf(out, "%s%s *%s = ", bb->is_mut ? "" : "const ",
			        type_ref_c_name(&borrow_types[i]), borrow_c_names[i]);
			emit_borrow_arg(bb->target, &borrow_types[i], ctx, out);
			fprintf(out, ";\n");
		}
		for (int i = 0; i < w->nr_borrows; i++) {
			struct borrow_binding *bb = &w->borrows[i];
			ctx__push(ctx, bb->name, borrow_c_names[i], borrow_types[i], true,
			          bb->is_mut ? BINDING_BORROW_MUT : BINDING_BORROW_IMMUT);
		}
		for (struct statement *body = w->body; body; body = body->next) {
			emit_statement(body, ctx, indent + 1, out);
		}
		ctx->nr_locals = saved;
		for (int i = 0; i < indent; i++) {
			fprintf(out, "\t");
		}
		fprintf(out, "}\n");
		break;
	}
	case STMT_RETURN:
		if (!stmt->return_statement.expr) {
			fprintf(out, ctx->is_main ? "return 0;\n" : "return;\n");
			break;
		}
		fprintf(out, "return ");
		if (ctx->func && ctx->func->return_is_borrow) {
			emit_borrow_arg(stmt->return_statement.expr, &ctx->func->return_type, ctx, out);
		} else {
			emit_expression(stmt->return_statement.expr, ctx, out);
		}
		fprintf(out, ";\n");
		break;
	case STMT_EXPRESSION:
		emit_expression(stmt->expression_statement.expr, ctx, out);
		fprintf(out, ";\n");
		break;
	}
}

static const char *ptr_elem_c_name(struct function_decl *func, struct module *mod)
{
	struct type_decl *owner = module__lookup_type(mod, func->self_type);
	if (!owner || owner->nr_type_args < 1) {
		error("internal error: missing element type for '%s'", func->self_type);
	}
	return type_ref_c_name(&owner->type_args[0]);
}

static void emit_intrinsic_body(struct function_decl *func, struct module *mod, FILE *out)
{
	const char *intr = func->intrinsic;
	if (strcmp(intr, "rawptr_null") == 0) {
		fprintf(out, "\treturn NULL;\n");
	} else if (strcmp(intr, "rawptr_from_addr") == 0) {
		fprintf(out, "\treturn (void *)addr;\n");
	} else if (strcmp(intr, "rawptr_copy") == 0) {
		fprintf(out, "\tif (len > 0) {\n\t\t%s(dst, src, (size_t)len);\n\t}\n",
		        mod->freestanding ? "hermit_memmove" : "memmove");
	} else if (strcmp(intr, "rawptr_as_const") == 0) {
		fprintf(out, "\treturn *self;\n");
	} else if (strcmp(intr, "rawptr_is_null") == 0) {
		fprintf(out, "\treturn *self == NULL;\n");
	} else if (strcmp(intr, "rawptr_eq") == 0) {
		fprintf(out, "\treturn (*self) == (*other);\n");
	} else if (strcmp(intr, "rawptr_addr") == 0) {
		fprintf(out, "\treturn (uintptr_t)(*self);\n");
	} else if (strcmp(intr, "rawptr_add") == 0) {
		fprintf(out, "\treturn offset == 0 ? *self : (void *)((uint8_t *)(*self) + offset);\n");
	} else if (strcmp(intr, "rawptr_read_u8") == 0) {
		fprintf(out, "\treturn ((const uint8_t *)(*self))[offset];\n");
	} else if (strcmp(intr, "rawptr_write_u8") == 0) {
		fprintf(out, "\t((uint8_t *)(*self))[offset] = value;\n");
	} else if (strcmp(intr, "constrawptr_null") == 0) {
		fprintf(out, "\treturn NULL;\n");
	} else if (strcmp(intr, "constrawptr_from_raw") == 0) {
		fprintf(out, "\treturn raw;\n");
	} else if (strcmp(intr, "constrawptr_is_null") == 0) {
		fprintf(out, "\treturn *self == NULL;\n");
	} else if (strcmp(intr, "constrawptr_eq") == 0) {
		fprintf(out, "\treturn (*self) == (*other);\n");
	} else if (strcmp(intr, "constrawptr_addr") == 0) {
		fprintf(out, "\treturn (uintptr_t)(*self);\n");
	} else if (strcmp(intr, "constrawptr_add") == 0) {
		fprintf(out, "\treturn offset == 0 ? *self : (const void *)((const uint8_t *)(*self) + offset);\n");
	} else if (strcmp(intr, "constrawptr_read_u8") == 0) {
		fprintf(out, "\treturn ((const uint8_t *)(*self))[offset];\n");
	} else if (strcmp(intr, "constrawptr_cast_mut") == 0) {
		fprintf(out, "\treturn (void *)(*self);\n");
	} else if (strcmp(intr, "ptr_null") == 0) {
		fprintf(out, "\treturn NULL;\n");
	} else if (strcmp(intr, "ptr_from_raw") == 0) {
		fprintf(out, "\treturn (hm__%s)raw;\n", func->self_type);
	} else if (strcmp(intr, "ptr_of") == 0) {
		fprintf(out, "\treturn value;\n");
	} else if (strcmp(intr, "ptr_to_raw") == 0) {
		fprintf(out, "\treturn (void *)(*self);\n");
	} else if (strcmp(intr, "ptr_as_const") == 0) {
		fprintf(out, "\treturn *self;\n");
	} else if (strcmp(intr, "ptr_is_null") == 0) {
		fprintf(out, "\treturn *self == NULL;\n");
	} else if (strcmp(intr, "ptr_eq") == 0) {
		fprintf(out, "\treturn (*self) == (*other);\n");
	} else if (strcmp(intr, "ptr_elem_size") == 0 || strcmp(intr, "constptr_elem_size") == 0) {
		const char *elem = ptr_elem_c_name(func, mod);
		fprintf(out, "\t(void)self;\n");
		fprintf(out, "\treturn sizeof(%s);\n", elem);
	} else if (strcmp(intr, "ptr_elem_align") == 0 || strcmp(intr, "constptr_elem_align") == 0) {
		const char *elem = ptr_elem_c_name(func, mod);
		fprintf(out, "\t(void)self;\n");
		fprintf(out, "\treturn _Alignof(%s);\n", elem);
	} else if (strcmp(intr, "ptr_read") == 0 || strcmp(intr, "constptr_read") == 0) {
		const char *elem = ptr_elem_c_name(func, mod);
		fprintf(out, "\t%s value;\n", elem);
		fprintf(out, "\t%s(&value, (const uint8_t *)(*self) + index * sizeof(%s), sizeof(%s));\n",
		        mod->freestanding ? "hermit_memcpy" : "memcpy", elem, elem);
		fprintf(out, "\treturn value;\n");
	} else if (strcmp(intr, "ptr_write") == 0) {
		const char *elem = ptr_elem_c_name(func, mod);
		fprintf(out, "\t%s((uint8_t *)(*self) + index * sizeof(%s), &value, sizeof(%s));\n",
		        mod->freestanding ? "hermit_memcpy" : "memcpy", elem, elem);
	} else if (strcmp(intr, "ptr_as_ref") == 0 || strcmp(intr, "constptr_as_ref") == 0) {
		fprintf(out, "\treturn &((*self)[index]);\n");
	} else if (strcmp(intr, "ptr_as_mut") == 0) {
		fprintf(out, "\treturn &((*self)[index]);\n");
	} else if (strcmp(intr, "constptr_null") == 0) {
		fprintf(out, "\treturn NULL;\n");
	} else if (strcmp(intr, "constptr_from_raw") == 0) {
		fprintf(out, "\treturn (hm__%s)raw;\n", func->self_type);
	} else if (strcmp(intr, "constptr_from_ptr") == 0) {
		fprintf(out, "\treturn ptr;\n");
	} else if (strcmp(intr, "constptr_of") == 0) {
		fprintf(out, "\treturn value;\n");
	} else if (strcmp(intr, "constptr_to_raw") == 0) {
		fprintf(out, "\treturn (const void *)(*self);\n");
	} else if (strcmp(intr, "constptr_is_null") == 0) {
		fprintf(out, "\treturn *self == NULL;\n");
	} else if (strcmp(intr, "constptr_eq") == 0) {
		fprintf(out, "\treturn (*self) == (*other);\n");
	} else if (strcmp(intr, "constptr_cast_mut") == 0) {
		fprintf(out, "\treturn (%s)(*self);\n", type_ref_c_name(&func->return_type));
	} else if (strcmp(intr, "derive_eq") == 0) {
		struct type_decl *owner = module__lookup_type(mod, func->self_type);
		if (!owner) {
			error("internal error: missing owner type '%s' for derive_eq", func->self_type);
		}
		fprintf(out, "\t(void)self;\n\t(void)other;\n");
		if (owner->kind == TYPE_KIND_STRUCT) {
			struct variant_decl *body = &owner->variants[0];
			for (int i = 0; i < body->nr_fields; i++) {
				struct field_decl *fd = &body->fields[i];
				if (fd->type.primitive == TYPE_STRUCT) {
					fprintf(out, "\tif (!hm__%s__eq(&self->%s__f, &other->%s__f)) return 0;\n",
					        fd->type.struct_name, fd->name, fd->name);
				} else {
					fprintf(out, "\tif (self->%s__f != other->%s__f) return 0;\n",
					        fd->name, fd->name);
				}
			}
			fprintf(out, "\treturn 1;\n");
		} else {
			fprintf(out, "\tif (self->tag != other->tag) return 0;\n");
			if (enum_decl__has_any_payload(owner)) {
				fprintf(out, "\tswitch (self->tag) {\n");
				for (int v = 0; v < owner->nr_variants; v++) {
					struct variant_decl *var = &owner->variants[v];
					fprintf(out, "\tcase hm__%s__%s:\n", owner->name, var->name);
					for (int i = 0; i < var->nr_fields; i++) {
						struct field_decl *fd = &var->fields[i];
						if (fd->type.primitive == TYPE_STRUCT) {
							fprintf(out, "\t\tif (!hm__%s__eq(&self->payload.%s__f.%s__f, &other->payload.%s__f.%s__f)) return 0;\n",
							        fd->type.struct_name, var->name, fd->name, var->name, fd->name);
						} else {
							fprintf(out, "\t\tif (self->payload.%s__f.%s__f != other->payload.%s__f.%s__f) return 0;\n",
							        var->name, fd->name, var->name, fd->name);
						}
					}
					fprintf(out, "\t\treturn 1;\n");
				}
				fprintf(out, mod->freestanding
				             ? "\tdefault:\n\t\thermit_panic(\"unreachable\");\n"
				             : "\tdefault:\n\t\tabort();\n");
				fprintf(out, "\t}\n");
			} else {
				fprintf(out, "\treturn 1;\n");
			}
		}
	} else if (strcmp(intr, "host_fs_open") == 0) {
		fprintf(out, "\tif (path_len == 0) return -3;\n");
		fprintf(out, "\tchar *p = hermit_cstr(path, (size_t)path_len);\n");
		fprintf(out, "\tif (!p) return -3;\n");
		fprintf(out, "\tint flags;\n");
		fprintf(out, "\tif (mode == 0) {\n");
		fprintf(out, "\t\tflags = O_RDONLY;\n");
		fprintf(out, "\t} else if (mode == 1) {\n");
		fprintf(out, "\t\tflags = O_WRONLY | O_CREAT | O_TRUNC;\n");
		fprintf(out, "\t} else if (mode == 2) {\n");
		fprintf(out, "\t\tflags = O_RDWR | O_CREAT;\n");
		fprintf(out, "\t} else {\n");
		fprintf(out, "\t\tfree(p);\n");
		fprintf(out, "\t\treturn -3;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tint fd;\n");
		fprintf(out, "\tdo {\n");
		fprintf(out, "\t\tfd = open(p, flags, 0666);\n");
		fprintf(out, "\t} while (fd < 0 && errno == EINTR);\n");
		fprintf(out, "\tint saved = errno;\n");
		fprintf(out, "\tfree(p);\n");
		fprintf(out, "\treturn fd < 0 ? hermit_errno_to_io(saved) : (int64_t)fd;\n");
	} else if (strcmp(intr, "host_fs_read") == 0) {
		fprintf(out, "\tif (len == 0) return 0;\n");
		fprintf(out, "\tssize_t n;\n");
		fprintf(out, "\tdo {\n");
		fprintf(out, "\t\tn = read(fd, buf, (size_t)len);\n");
		fprintf(out, "\t} while (n < 0 && errno == EINTR);\n");
		fprintf(out, "\treturn n < 0 ? hermit_errno_to_io(errno) : (int64_t)n;\n");
	} else if (strcmp(intr, "host_fs_write") == 0) {
		fprintf(out, "\tif (len == 0) return 0;\n");
		fprintf(out, "\tssize_t n;\n");
		fprintf(out, "\tdo {\n");
		fprintf(out, "\t\tn = write(fd, data, (size_t)len);\n");
		fprintf(out, "\t} while (n < 0 && errno == EINTR);\n");
		fprintf(out, "\treturn n < 0 ? hermit_errno_to_io(errno) : (int64_t)n;\n");
	} else if (strcmp(intr, "host_fs_seek") == 0) {
		fprintf(out, "\tint w = whence == 0 ? SEEK_SET : (whence == 1 ? SEEK_CUR : (whence == 2 ? SEEK_END : -1));\n");
		fprintf(out, "\tif (w < 0) return -3;\n");
		fprintf(out, "\toff_t pos = lseek(fd, (off_t)offset, w);\n");
		fprintf(out, "\treturn pos < 0 ? hermit_errno_to_io(errno) : (int64_t)pos;\n");
	} else if (strcmp(intr, "host_fs_close") == 0) {
		fprintf(out, "\treturn close(fd) == 0;\n");
	} else if (strcmp(intr, "host_fs_exists") == 0) {
		fprintf(out, "\tif (path_len == 0) return 0;\n");
		fprintf(out, "\tchar *p = hermit_cstr(path, (size_t)path_len);\n");
		fprintf(out, "\tif (!p) return 0;\n");
		fprintf(out, "\tint ok = access(p, F_OK) == 0;\n");
		fprintf(out, "\tfree(p);\n");
		fprintf(out, "\treturn ok;\n");
	} else if (strcmp(intr, "host_process_arg_count") == 0) {
		fprintf(out, "\treturn hermit_argc > 0 ? (size_t)hermit_argc : 0;\n");
	} else if (strcmp(intr, "host_process_arg_ptr") == 0) {
		fprintf(out, "\tif (hermit_argc <= 0 || index >= (size_t)hermit_argc) {\n");
		fprintf(out, "\t\tfputs(\"Process.arg: index out of bounds\\n\", stderr);\n");
		fprintf(out, "\t\texit(1);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\treturn (void *)hermit_argv[index];\n");
	} else if (strcmp(intr, "host_process_arg_len") == 0) {
		fprintf(out, "\tif (hermit_argc <= 0 || index >= (size_t)hermit_argc) {\n");
		fprintf(out, "\t\tfputs(\"Process.arg: index out of bounds\\n\", stderr);\n");
		fprintf(out, "\t\texit(1);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\treturn strlen(hermit_argv[index]);\n");
	} else if (strcmp(intr, "host_process_env_ptr") == 0) {
		fprintf(out, "\tif (name_len == 0) return NULL;\n");
		fprintf(out, "\tchar *k = hermit_cstr(name, (size_t)name_len);\n");
		fprintf(out, "\tif (!k) return NULL;\n");
		fprintf(out, "\tconst char *v = getenv(k);\n");
		fprintf(out, "\tfree(k);\n");
		fprintf(out, "\treturn (void *)v;\n");
	} else if (strcmp(intr, "host_process_env_len") == 0) {
		fprintf(out, "\treturn val ? strlen((const char *)val) : 0;\n");
	} else if (strcmp(intr, "host_process_run") == 0) {
		if (!mod->slice_u8_type[0]) {
			error("internal error: Slice<u8> not instantiated for host_process_run");
		}
		fprintf(out, "\tif (argv_len == 0) {\n");
		fprintf(out, "\t\tfputs(\"Process.run: empty argument list\\n\", stderr);\n");
		fprintf(out, "\t\texit(1);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tconst hm__%s *items = (const hm__%s *)argv_ptr;\n",
		        mod->slice_u8_type, mod->slice_u8_type);
		fprintf(out, "\tchar **cargv = calloc((size_t)argv_len + 1, sizeof(char *));\n");
		fprintf(out, "\tif (!cargv) return 127;\n");
		fprintf(out, "\tfor (size_t i = 0; i < (size_t)argv_len; i++) {\n");
		fprintf(out, "\t\tcargv[i] = hermit_cstr(items[i].ptr__f, items[i].len__f);\n");
		fprintf(out, "\t\tif (!cargv[i]) {\n");
		fprintf(out, "\t\t\tfor (size_t j = 0; j < i; j++) free(cargv[j]);\n");
		fprintf(out, "\t\t\tfree(cargv);\n");
		fprintf(out, "\t\t\treturn 127;\n");
		fprintf(out, "\t\t}\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tint fds[2];\n");
		fprintf(out, "\tif (pipe(fds) < 0) {\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\t\tfree(cargv);\n");
		fprintf(out, "\t\treturn 127;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tfflush(NULL);\n");
		fprintf(out, "\tpid_t pid = fork();\n");
		fprintf(out, "\tif (pid < 0) {\n");
		fprintf(out, "\t\tclose(fds[0]);\n");
		fprintf(out, "\t\tclose(fds[1]);\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\t\tfree(cargv);\n");
		fprintf(out, "\t\treturn 127;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tif (pid == 0) {\n");
		fprintf(out, "\t\tclose(fds[1]);\n");
		fprintf(out, "\t\tif (dup2(fds[0], STDIN_FILENO) < 0) _exit(127);\n");
		fprintf(out, "\t\tclose(fds[0]);\n");
		fprintf(out, "\t\texecvp(cargv[0], cargv);\n");
		fprintf(out, "\t\t_exit(127);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tclose(fds[0]);\n");
		fprintf(out, "\tvoid (*old_pipe)(int) = signal(SIGPIPE, SIG_IGN);\n");
		fprintf(out, "\tsize_t off = 0;\n");
		fprintf(out, "\twhile (off < (size_t)input_len) {\n");
		fprintf(out, "\t\tssize_t w = write(fds[1], (const uint8_t *)input_ptr + off, (size_t)input_len - off);\n");
		fprintf(out, "\t\tif (w < 0) {\n");
		fprintf(out, "\t\t\tif (errno == EINTR) continue;\n");
		fprintf(out, "\t\t\tbreak;\n");
		fprintf(out, "\t\t}\n");
		fprintf(out, "\t\toff += (size_t)w;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tclose(fds[1]);\n");
		fprintf(out, "\tsignal(SIGPIPE, old_pipe);\n");
		fprintf(out, "\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\tfree(cargv);\n");
		fprintf(out, "\tint status = 0;\n");
		fprintf(out, "\tpid_t waited;\n");
		fprintf(out, "\tdo { waited = waitpid(pid, &status, 0); } while (waited < 0 && errno == EINTR);\n");
		fprintf(out, "\tif (waited < 0) return -1;\n");
		fprintf(out, "\treturn WIFEXITED(status) ? (int32_t)WEXITSTATUS(status) : -1;\n");
	} else if (strcmp(intr, "host_process_spawn") == 0) {
		if (!mod->slice_u8_type[0]) {
			error("internal error: Slice<u8> not instantiated for host_process_spawn");
		}
		fprintf(out, "\tif (argv_len == 0) {\n");
		fprintf(out, "\t\tfputs(\"Process.spawn: empty argument list\\n\", stderr);\n");
		fprintf(out, "\t\texit(1);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tconst hm__%s *items = (const hm__%s *)argv_ptr;\n",
		        mod->slice_u8_type, mod->slice_u8_type);
		fprintf(out, "\tchar **cargv = calloc((size_t)argv_len + 1, sizeof(char *));\n");
		fprintf(out, "\tif (!cargv) return -1;\n");
		fprintf(out, "\tfor (size_t i = 0; i < (size_t)argv_len; i++) {\n");
		fprintf(out, "\t\tcargv[i] = hermit_cstr(items[i].ptr__f, items[i].len__f);\n");
		fprintf(out, "\t\tif (!cargv[i]) {\n");
		fprintf(out, "\t\t\tfor (size_t j = 0; j < i; j++) free(cargv[j]);\n");
		fprintf(out, "\t\t\tfree(cargv);\n");
		fprintf(out, "\t\t\treturn -1;\n");
		fprintf(out, "\t\t}\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tint in_p[2], out_p[2], err_p[2];\n");
		fprintf(out, "\tif (pipe(in_p) < 0) {\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\t\tfree(cargv);\n");
		fprintf(out, "\t\treturn -1;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tif (pipe(out_p) < 0) {\n");
		fprintf(out, "\t\tclose(in_p[0]); close(in_p[1]);\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\t\tfree(cargv);\n");
		fprintf(out, "\t\treturn -1;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tif (pipe(err_p) < 0) {\n");
		fprintf(out, "\t\tclose(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]);\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\t\tfree(cargv);\n");
		fprintf(out, "\t\treturn -1;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tfcntl(err_p[1], F_SETFD, FD_CLOEXEC);\n");
		fprintf(out, "\tfflush(NULL);\n");
		fprintf(out, "\tpid_t pid = fork();\n");
		fprintf(out, "\tif (pid < 0) {\n");
		fprintf(out, "\t\tclose(in_p[0]); close(in_p[1]); close(out_p[0]); close(out_p[1]); close(err_p[0]); close(err_p[1]);\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\t\tfree(cargv);\n");
		fprintf(out, "\t\treturn -1;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tif (pid == 0) {\n");
		fprintf(out, "\t\tclose(in_p[1]); close(out_p[0]); close(err_p[0]);\n");
		fprintf(out, "\t\tif (dup2(in_p[0], STDIN_FILENO) < 0 || dup2(out_p[1], STDOUT_FILENO) < 0) {\n");
		fprintf(out, "\t\t\tuint8_t b = 1; (void)write(err_p[1], &b, 1); _exit(127);\n");
		fprintf(out, "\t\t}\n");
		fprintf(out, "\t\tint dn = open(\"/dev/null\", O_WRONLY);\n");
		fprintf(out, "\t\tif (dn >= 0) { (void)dup2(dn, STDERR_FILENO); close(dn); }\n");
		fprintf(out, "\t\tclose(in_p[0]); close(out_p[1]);\n");
		fprintf(out, "\t\texecvp(cargv[0], cargv);\n");
		fprintf(out, "\t\tuint8_t b = 1; (void)write(err_p[1], &b, 1);\n");
		fprintf(out, "\t\tclose(err_p[1]);\n");
		fprintf(out, "\t\t_exit(127);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\tclose(in_p[0]); close(out_p[1]); close(err_p[1]);\n");
		fprintf(out, "\tfor (size_t i = 0; i < (size_t)argv_len; i++) free(cargv[i]);\n");
		fprintf(out, "\tfree(cargv);\n");
		fprintf(out, "\tuint8_t eb = 0;\n");
		fprintf(out, "\tssize_t en;\n");
		fprintf(out, "\tdo { en = read(err_p[0], &eb, 1); } while (en < 0 && errno == EINTR);\n");
		fprintf(out, "\tclose(err_p[0]);\n");
		fprintf(out, "\tif (en > 0) {\n");
		fprintf(out, "\t\tclose(in_p[1]); close(out_p[0]);\n");
		fprintf(out, "\t\tint st = 0;\n");
		fprintf(out, "\t\twhile (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}\n");
		fprintf(out, "\t\treturn -1;\n");
		fprintf(out, "\t}\n");
		fprintf(out, "\t*(int32_t *)stdin_fd_out = (int32_t)in_p[1];\n");
		fprintf(out, "\t*(int32_t *)stdout_fd_out = (int32_t)out_p[0];\n");
		fprintf(out, "\treturn (int32_t)pid;\n");
	} else if (strcmp(intr, "host_process_write") == 0) {
		fprintf(out, "\tvoid (*old_pipe)(int) = signal(SIGPIPE, SIG_IGN);\n");
		fprintf(out, "\tssize_t n;\n");
		fprintf(out, "\tdo { n = write((int)fd, data_ptr, (size_t)data_len); } while (n < 0 && errno == EINTR);\n");
		fprintf(out, "\tsignal(SIGPIPE, old_pipe);\n");
		fprintf(out, "\treturn n < 0 ? -1 : (int64_t)n;\n");
	} else if (strcmp(intr, "host_process_read") == 0) {
		fprintf(out, "\tssize_t n;\n");
		fprintf(out, "\tdo { n = read((int)fd, buf_ptr, (size_t)buf_len); } while (n < 0 && errno == EINTR);\n");
		fprintf(out, "\treturn n < 0 ? -1 : (int64_t)n;\n");
	} else if (strcmp(intr, "host_process_wait") == 0) {
		fprintf(out, "\tif (stdin_fd >= 0) close((int)stdin_fd);\n");
		fprintf(out, "\tif (stdout_fd >= 0) close((int)stdout_fd);\n");
		fprintf(out, "\tint status = 0;\n");
		fprintf(out, "\tpid_t waited;\n");
		fprintf(out, "\tdo { waited = waitpid((pid_t)pid, &status, 0); } while (waited < 0 && errno == EINTR);\n");
		fprintf(out, "\tif (waited < 0) return -1;\n");
		fprintf(out, "\treturn WIFEXITED(status) ? (int32_t)WEXITSTATUS(status) : -1;\n");
	} else if (strcmp(intr, "host_process_exit") == 0) {
		fprintf(out, "\tfflush(NULL);\n");
		fprintf(out, "\texit((int)code);\n");
	} else if (strcmp(intr, "host_process_os") == 0) {
		/* Keep the codes in sync with std/process.hm and hermit_rt.c. */
		fprintf(out, "#if defined(__linux__)\n");
		fprintf(out, "\treturn 1;\n");
		fprintf(out, "#elif defined(__APPLE__)\n");
		fprintf(out, "\treturn 2;\n");
		fprintf(out, "#else\n");
		fprintf(out, "\treturn 0;\n");
		fprintf(out, "#endif\n");
	} else {
		error("unknown compiler intrinsic '%s'", intr);
	}
}

static void emit_function(struct function_decl *func, struct module *mod,
                          const struct bitcast_list *bitcasts, FILE *out)
{
	emit_function_signature(func, mod, out);
	fprintf(out, "\n");
	fprintf(out, "{\n");
	if (func->intrinsic[0]) {
		emit_intrinsic_body(func, mod, out);
		fprintf(out, "}\n\n");
		return;
	}

	struct emit_ctx ctx = { .mod = mod, .func = func, .bitcasts = bitcasts, .nr_locals = 0, .next_local_id = 0 };
	ctx.is_main = strcmp(func->name, "main") == 0 && !function_is_method(func);
	if (ctx.is_main && module_has_intrinsic_prefix(mod, "host_process_")) {
		fprintf(out, "\thermit_argc = argc;\n");
		fprintf(out, "\thermit_argv = argv;\n");
	}
	if (func->has_self) {
		struct type_ref self_type = {0};
		self_type.primitive = TYPE_STRUCT;
		snprintf(self_type.struct_name, sizeof(self_type.struct_name), "%s", func->self_type);
		ctx__push(&ctx, "self", "self", self_type, true,
		          func->self_mut ? BINDING_SELF_MUT : BINDING_SELF_IMMUT);
	}
	for (int i = 0; i < func->nr_params; i++) {
		enum binding_kind kind = BINDING_PARAM;
		if (func->params[i].is_borrow) {
			kind = func->params[i].is_mut ? BINDING_BORROW_MUT : BINDING_BORROW_IMMUT;
		}
		char param_c_name[MAX_C_NAME_LEN];
		snprintf(param_c_name, sizeof(param_c_name), "%s%s", func->params[i].name,
		         func->intrinsic[0] ? "" : "__p");
		ctx__push(&ctx, func->params[i].name, param_c_name,
		          func->params[i].type, func->params[i].is_borrow, kind);
	}

	struct statement *stmt = func->body;
	while (stmt) {
		emit_statement(stmt, &ctx, 1, out);
		stmt = stmt->next;
	}

	if (!ctx.is_main && func->return_type.primitive == TYPE_VOID) {
		/* Nothing to return when control reaches the end of the body. */
	} else if (func->return_is_borrow) {
		fprintf(out, "\treturn NULL;\n");
	} else if (ctx.is_main || func->return_type.primitive != TYPE_STRUCT) {
		fprintf(out, "\treturn 0;\n");
	} else {
		fprintf(out, "\treturn (%s){0};\n", type_ref_c_name(&func->return_type));
	}
	fprintf(out, "}\n\n");
}

static void emit_struct_decl(struct type_decl *t, FILE *out)
{
	struct variant_decl *body = &t->variants[0];
	fprintf(out, "typedef struct hm__%s {\n", t->name);
	if (body->nr_fields == 0) {
		fprintf(out, "\tchar _unused;\n");
	}
	for (int i = 0; i < body->nr_fields; i++) {
		fprintf(out, "\t%s %s__f;\n", type_ref_c_name(&body->fields[i].type), body->fields[i].name);
	}
	fprintf(out, "} hm__%s;\n\n", t->name);
}

static void emit_enum_decl(struct type_decl *e, FILE *out)
{
	for (int i = 0; i < e->nr_variants; i++) {
		struct variant_decl *v = &e->variants[i];
		if (!v->has_payload) {
			continue;
		}
		fprintf(out, "typedef struct hm__%s__%s_payload {\n", e->name, v->name);
		if (v->nr_fields == 0) {
			fprintf(out, "\tchar _unused;\n");
		}
		for (int j = 0; j < v->nr_fields; j++) {
			fprintf(out, "\t%s %s__f;\n", type_ref_c_name(&v->fields[j].type), v->fields[j].name);
		}
		fprintf(out, "} hm__%s__%s_payload;\n", e->name, v->name);
	}

	/* Tag macros and method symbols share the `hm__Type__name` namespace
	 * (e.g. `hm__Color__Red` here vs `hm__Palette__Red` for a method). Safe only
	 * because parse-time rejects any struct/enum sharing a name; if that
	 * invariant is ever relaxed, this scheme needs revisiting. */
	for (int i = 0; i < e->nr_variants; i++) {
		fprintf(out, "#define hm__%s__%s %d\n", e->name, e->variants[i].name, i);
	}

	fprintf(out, "typedef struct hm__%s {\n", e->name);
	fprintf(out, "\tint tag;\n");
	if (enum_decl__has_any_payload(e)) {
		fprintf(out, "\tunion {\n");
		for (int i = 0; i < e->nr_variants; i++) {
			struct variant_decl *v = &e->variants[i];
			if (!v->has_payload) {
				continue;
			}
			fprintf(out, "\t\thm__%s__%s_payload %s__f;\n", e->name, v->name, v->name);
		}
		fprintf(out, "\t} payload;\n");
	}
	fprintf(out, "} hm__%s;\n\n", e->name);
}

/*
 * A handler is a pointer to the handling value plus one function pointer
 * per operation.
 */
static void emit_effect_decl(struct effect_decl *e, FILE *out)
{
	fprintf(out, "typedef struct hm__%s__handler {\n", e->name);
	fprintf(out, "\tvoid *__hc_self;\n");
	for (int i = 0; i < e->nr_operations; i++) {
		struct function_decl *op = e->operations[i];
		fprintf(out, "\t%s (*%s__f)(void *__hc_self", type_ref_c_name(&op->return_type), op->name);
		for (int j = 0; j < op->nr_params; j++) {
			fprintf(out, ", ");
			emit_param_decl(&op->params[j], false, out);
		}
		fprintf(out, ");\n");
	}
	fprintf(out, "} hm__%s__handler;\n\n", e->name);
}

/*
 * A handler method takes a typed receiver, while a handler's function
 * pointers take `void *`. One thunk per (effect, handling type, operation)
 * bridges the two without calling through an incompatible pointer type.
 * Conformance is structural, so thunks are emitted for every type that
 * could handle the effect, whether or not a `with` statement uses it.
 */
static void emit_handler_thunks(struct effect_decl *e, struct type_decl *t, FILE *out)
{
	for (int i = 0; i < e->nr_operations; i++) {
		struct function_decl *op = e->operations[i];
		fprintf(out, "static %s hm__%s__%s__%s(void *__hc_self", type_ref_c_name(&op->return_type),
		        e->name, t->name, op->name);
		for (int j = 0; j < op->nr_params; j++) {
			fprintf(out, ", ");
			emit_param_decl(&op->params[j], false, out);
		}
		fprintf(out, ")\n{\n\t%shm__%s__%s((hm__%s *)__hc_self",
		        op->return_type.primitive == TYPE_VOID ? "" : "return ",
		        t->name, op->name, t->name);
		for (int j = 0; j < op->nr_params; j++) {
			fprintf(out, ", %s__p", op->params[j].name);
		}
		fprintf(out, ");\n}\n\n");
	}
}

static void emit_const_val(const struct const_val *val, const struct type_ref *ty, FILE *out)
{
	switch (val->kind) {
	case CONST_VAL_BOOL:
		fprintf(out, "%d", val->bool_val ? 1 : 0);
		break;
	case CONST_VAL_INT: {
		const char *c_ty = type_ref_c_name(ty);
		if (val->is_signed) {
			if (val->i64 == INT64_MIN) {
				fprintf(out, "((%s)(-9223372036854775807LL - 1))", c_ty);
			} else {
				fprintf(out, "((%s)%lldLL)", c_ty, (long long)val->i64);
			}
		} else {
			fprintf(out, "((%s)%lluULL)", c_ty, (unsigned long long)val->u64);
		}
		break;
	}
	case CONST_VAL_FLOAT:
		fprintf(out, "((%s)%.17g)", type_ref_c_name(ty), val->float_val);
		break;
	case CONST_VAL_STRUCT: {
		if (val->nr_fields == 0) {
			fprintf(out, "{0}");
			break;
		}
		struct variant_decl *body = &val->type_decl->variants[0];
		fprintf(out, "{");
		for (int i = 0; i < val->nr_fields; i++) {
			if (i > 0) {
				fprintf(out, ", ");
			}
			fprintf(out, ".%s__f = ", body->fields[i].name);
			emit_const_val(&val->fields[i], &body->fields[i].type, out);
		}
		fprintf(out, "}");
		break;
	}
	case CONST_VAL_ENUM: {
		struct type_decl *e = val->type_decl;
		struct variant_decl *v = &e->variants[val->variant_idx];
		fprintf(out, "{.tag = hm__%s__%s", e->name, v->name);
		if (val->nr_fields > 0) {
			fprintf(out, ", .payload.%s__f = {", v->name);
			for (int i = 0; i < val->nr_fields; i++) {
				if (i > 0) {
					fprintf(out, ", ");
				}
				fprintf(out, ".%s__f = ", v->fields[i].name);
				emit_const_val(&val->fields[i], &v->fields[i].type, out);
			}
			fprintf(out, "}");
		}
		fprintf(out, "}");
		break;
	}
	case CONST_VAL_NONE:
		error("internal error: unevaluated const value");
	}
}

static void emit_const_decl(const struct const_decl *cd, FILE *out)
{
	fprintf(out, "const %s hc_const__%s = ", type_ref_c_name(&cd->type), cd->name);
	emit_const_val(&cd->val, &cd->type, out);
	fprintf(out, ";\n");
}

static bool method_skipped_for_opaque_ptr(struct type_decl *owner, struct function_decl *m,
                                          struct module *mod)
{
	if (!owner || !m || !m->intrinsic[0]) {
		return false;
	}
	if (strcmp(owner->intrinsic, "ptr") != 0 && strcmp(owner->intrinsic, "constptr") != 0) {
		return false;
	}
	if (owner->nr_type_args < 1 || owner->type_args[0].primitive != TYPE_STRUCT) {
		return false;
	}
	struct type_decl *elem = module__lookup_type(mod, owner->type_args[0].struct_name);
	if (!elem || !elem->is_c_opaque) {
		return false;
	}
	return strcmp(m->intrinsic, "ptr_elem_size") == 0 ||
	       strcmp(m->intrinsic, "ptr_elem_align") == 0 ||
	       strcmp(m->intrinsic, "ptr_read") == 0 ||
	       strcmp(m->intrinsic, "ptr_write") == 0 ||
	       strcmp(m->intrinsic, "ptr_as_ref") == 0 ||
	       strcmp(m->intrinsic, "ptr_as_mut") == 0 ||
	       strcmp(m->intrinsic, "constptr_elem_size") == 0 ||
	       strcmp(m->intrinsic, "constptr_elem_align") == 0 ||
	       strcmp(m->intrinsic, "constptr_read") == 0 ||
	       strcmp(m->intrinsic, "constptr_as_ref") == 0;
}

static bool module_has_intrinsic_prefix(struct module *mod, const char *prefix)
{
	size_t len = strlen(prefix);
	for (int i = 0; i < mod->nr_functions; i++) {
		if (strncmp(mod->functions[i]->intrinsic, prefix, len) == 0) {
			return true;
		}
	}
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		for (int j = 0; j < t->nr_methods; j++) {
			if (strncmp(t->methods[j]->intrinsic, prefix, len) == 0) {
				return true;
			}
		}
	}
	return false;
}

void emit_module(struct module *mod, FILE *out)
{
	current_emit_mod = mod;
	bool needs_host_fs = !mod->freestanding && module_has_intrinsic_prefix(mod, "host_fs_");
	bool needs_host_process = !mod->freestanding && module_has_intrinsic_prefix(mod, "host_process_");
	if (mod->freestanding) {
		fprintf(out, "#include <stdbool.h>\n");
		fprintf(out, "#include <stdint.h>\n");
		fprintf(out, "#include <stddef.h>\n");
	} else {
		fprintf(out, "#include <stdio.h>\n");
		fprintf(out, "#include <stdlib.h>\n");
		fprintf(out, "#include <stdbool.h>\n");
		fprintf(out, "#include <stdint.h>\n");
		fprintf(out, "#include <stddef.h>\n");
		fprintf(out, "#include <string.h>\n");
		if (needs_host_fs || needs_host_process) {
			fprintf(out, "#include <errno.h>\n");
			fprintf(out, "#include <fcntl.h>\n");
			fprintf(out, "#include <unistd.h>\n");
		}
		if (needs_host_process) {
			fprintf(out, "#include <signal.h>\n");
			fprintf(out, "#include <sys/types.h>\n");
			fprintf(out, "#include <sys/wait.h>\n");
		}
	}
	for (int i = 0; i < mod->nr_c_headers; i++) {
		const struct c_header_import *h = &mod->c_headers[i];
		if (h->header[0] == '<') {
			fprintf(out, "#include %s\n", h->header);
		} else if (h->resolved[0]) {
			fprintf(out, "#include \"%s\"\n", h->resolved);
		} else {
			fprintf(out, "#include \"%s\"\n", h->header);
		}
	}
	fprintf(out, "\ntypedef const char *hm__c_str;\n\n");
	if (mod->freestanding) {
		fprintf(out, "_Noreturn void hermit_panic(const char *msg);\n");
		fprintf(out, "__attribute__((weak)) _Noreturn void hermit_panic(const char *msg)\n");
		fprintf(out, "{\n");
		fprintf(out, "\t(void)msg;\n");
		fprintf(out, "\t__builtin_trap();\n");
		fprintf(out, "\tfor (;;) {\n");
		fprintf(out, "\t}\n");
		fprintf(out, "}\n\n");
		fprintf(out, "static inline void hermit_memcpy(void *dst, const void *src, size_t len)\n");
		fprintf(out, "{\n");
		fprintf(out, "\tuint8_t *d = (uint8_t *)dst;\n");
		fprintf(out, "\tconst uint8_t *s = (const uint8_t *)src;\n");
		fprintf(out, "\tfor (size_t i = 0; i < len; i++) {\n");
		fprintf(out, "\t\td[i] = s[i];\n");
		fprintf(out, "\t}\n");
		fprintf(out, "}\n\n");
		fprintf(out, "static inline void hermit_memmove(void *dst, const void *src, size_t len)\n");
		fprintf(out, "{\n");
		fprintf(out, "\tuint8_t *d = (uint8_t *)dst;\n");
		fprintf(out, "\tconst uint8_t *s = (const uint8_t *)src;\n");
		fprintf(out, "\tif ((uintptr_t)d < (uintptr_t)s) {\n");
		fprintf(out, "\t\tfor (size_t i = 0; i < len; i++) {\n");
		fprintf(out, "\t\t\td[i] = s[i];\n");
		fprintf(out, "\t\t}\n");
		fprintf(out, "\t} else if ((uintptr_t)d > (uintptr_t)s) {\n");
		fprintf(out, "\t\tfor (size_t i = len; i > 0; i--) {\n");
		fprintf(out, "\t\t\td[i - 1] = s[i - 1];\n");
		fprintf(out, "\t\t}\n");
		fprintf(out, "\t}\n");
		fprintf(out, "}\n\n");
		fprintf(out, "static inline void hermit_assert(int cond)\n");
		fprintf(out, "{\n");
		fprintf(out, "\tif (!cond) {\n");
		fprintf(out, "\t\thermit_panic(\"assertion failed\");\n");
		fprintf(out, "\t}\n");
		fprintf(out, "}\n\n");
	} else {
		if (needs_host_process) {
			fprintf(out, "static int hermit_argc;\n");
			fprintf(out, "static char **hermit_argv;\n\n");
		}
		fprintf(out, "static void hermit_assert(int cond)\n");
		fprintf(out, "{\n");
		fprintf(out, "\tif (!cond) {\n");
		fprintf(out, "\t\tfputs(\"assertion failed\\n\", stderr);\n");
		fprintf(out, "\t\texit(1);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "}\n\n");
		if (needs_host_fs) {
			fprintf(out, "static int64_t hermit_errno_to_io(int err)\n");
			fprintf(out, "{\n");
			fprintf(out, "\tswitch (err) {\n");
			fprintf(out, "\tcase ENOENT:\n\t\treturn -1;\n");
			fprintf(out, "\tcase EACCES:\n\tcase EPERM:\n\t\treturn -2;\n");
			fprintf(out, "\tcase EINVAL:\n\tcase EBADF:\n\tcase EISDIR:\n\tcase ENOTDIR:\n\tcase ENAMETOOLONG:\n\t\treturn -3;\n");
			fprintf(out, "\tdefault:\n\t\treturn -4;\n");
			fprintf(out, "\t}\n");
			fprintf(out, "}\n\n");
		}
		if (needs_host_fs || needs_host_process) {
			fprintf(out, "static char *hermit_cstr(const void *ptr, size_t len)\n");
			fprintf(out, "{\n");
			fprintf(out, "\tif (len > 0 && (!ptr || memchr(ptr, '\\0', len) != NULL)) {\n");
			fprintf(out, "\t\treturn NULL;\n");
			fprintf(out, "\t}\n");
			fprintf(out, "\tchar *buf = malloc(len + 1);\n");
			fprintf(out, "\tif (!buf) {\n");
			fprintf(out, "\t\treturn NULL;\n");
			fprintf(out, "\t}\n");
			fprintf(out, "\tif (len > 0) {\n");
			fprintf(out, "\t\tmemcpy(buf, ptr, len);\n");
			fprintf(out, "\t}\n");
			fprintf(out, "\tbuf[len] = '\\0';\n");
			fprintf(out, "\treturn buf;\n");
			fprintf(out, "}\n\n");
		}
	}
	/*
	 * Division and remainder. A zero divisor ends the program instead of
	 * being undefined, and MIN / -1, which overflows and traps in C,
	 * wraps to MIN with remainder 0.
	 */
	if (mod->freestanding) {
		fprintf(out, "static inline _Noreturn void hermit_div_zero(void)\n");
		fprintf(out, "{\n");
		fprintf(out, "\thermit_panic(\"division by zero\");\n");
		fprintf(out, "}\n\n");
	} else {
		fprintf(out, "static _Noreturn void hermit_div_zero(void)\n");
		fprintf(out, "{\n");
		fprintf(out, "\tfputs(\"division by zero\\n\", stderr);\n");
		fprintf(out, "\texit(1);\n");
		fprintf(out, "}\n\n");
	}
	fprintf(out, "#define HERMIT_DIV(T, a, b) ({ T __hc_a = (a); T __hc_b = (b); \\\n");
	fprintf(out, "\tif (__hc_b == 0) hermit_div_zero(); \\\n");
	fprintf(out, "\t((T)-1 < 0 && __hc_b == (T)-1) ? (T)(0 - (uint64_t)__hc_a) : (T)(__hc_a / __hc_b); })\n");
	fprintf(out, "#define HERMIT_REM(T, a, b) ({ T __hc_a = (a); T __hc_b = (b); \\\n");
	fprintf(out, "\tif (__hc_b == 0) hermit_div_zero(); \\\n");
	fprintf(out, "\t((T)-1 < 0 && __hc_b == (T)-1) ? (T)0 : (T)(__hc_a %% __hc_b); })\n\n");

	/* Emit non-pointer type forward declarations first, then typed Ptr/ConstPtr
	 * typedefs in dependency order so nested pointers like Ptr<Ptr<T>> resolve. */
	bool *emitted_fwd = mod->nr_types > 0 ? calloc(mod->nr_types, sizeof(bool)) : NULL;
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (t->is_c_type) {
			emitted_fwd[i] = true;
		} else if (strcmp(t->intrinsic, "rawptr") == 0) {
			fprintf(out, "typedef void *hm__%s;\n", t->name);
			emitted_fwd[i] = true;
		} else if (strcmp(t->intrinsic, "constrawptr") == 0) {
			fprintf(out, "typedef const void *hm__%s;\n", t->name);
			emitted_fwd[i] = true;
		} else if (strcmp(t->intrinsic, "ptr") != 0 &&
		           strcmp(t->intrinsic, "constptr") != 0) {
			fprintf(out, "typedef struct hm__%s hm__%s;\n", t->name, t->name);
			emitted_fwd[i] = true;
		}
	}
	bool fwd_progress = true;
	while (fwd_progress) {
		fwd_progress = false;
		for (int i = 0; i < mod->nr_types; i++) {
			if (emitted_fwd[i]) {
				continue;
			}
			struct type_decl *t = mod->types[i];
			bool ready = true;
			if (t->nr_type_args >= 1 && t->type_args[0].primitive == TYPE_STRUCT) {
				for (int j = 0; j < mod->nr_types; j++) {
					if (strcmp(mod->types[j]->name, t->type_args[0].struct_name) == 0) {
						if (!emitted_fwd[j]) {
							ready = false;
						}
						break;
					}
				}
			}
			if (!ready) {
				continue;
			}
			const char *elem = type_ref_c_name(&t->type_args[0]);
			if (strcmp(t->intrinsic, "ptr") == 0) {
				fprintf(out, "typedef %s *hm__%s;\n", elem, t->name);
			} else {
				fprintf(out, "typedef const %s *hm__%s;\n", elem, t->name);
			}
			emitted_fwd[i] = true;
			fwd_progress = true;
		}
	}
	free(emitted_fwd);
	if (mod->nr_types > 0) {
		fprintf(out, "\n");
	}

	/* Emit struct and enum definitions in topological dependency order so
	 * generic instantiations like Box<Expr> or List<Expr> (whose fields do
	 * not embed Expr inline) precede the recursive type that uses them. */
	bool *emitted_def = mod->nr_types > 0 ? calloc(mod->nr_types, sizeof(bool)) : NULL;
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		if (t->intrinsic[0] || t->is_c_type) {
			emitted_def[i] = true;
		}
	}
	bool def_progress = true;
	while (def_progress) {
		def_progress = false;
		for (int i = 0; i < mod->nr_types; i++) {
			if (emitted_def[i]) {
				continue;
			}
			struct type_decl *t = mod->types[i];
			bool ready = true;
			for (int v = 0; v < t->nr_variants && ready; v++) {
				for (int f = 0; f < t->variants[v].nr_fields && ready; f++) {
					struct type_ref *ft = &t->variants[v].fields[f].type;
					if (ft->primitive != TYPE_STRUCT) {
						continue;
					}
					for (int j = 0; j < mod->nr_types; j++) {
						if (strcmp(mod->types[j]->name, ft->struct_name) == 0) {
							if (!emitted_def[j]) {
								ready = false;
							}
							break;
						}
					}
				}
			}
			if (!ready) {
				continue;
			}
			if (t->kind == TYPE_KIND_ENUM) {
				emit_enum_decl(t, out);
			} else {
				emit_struct_decl(t, out);
			}
			emitted_def[i] = true;
			def_progress = true;
		}
	}
	for (int i = 0; i < mod->nr_types; i++) {
		if (emitted_def && emitted_def[i]) {
			continue;
		}
		struct type_decl *t = mod->types[i];
		if (t->kind == TYPE_KIND_ENUM) {
			emit_enum_decl(t, out);
		} else {
			emit_struct_decl(t, out);
		}
	}
	free(emitted_def);

	if (!mod->freestanding && mod->slice_u8_type[0]) {
		fprintf(out, "static void hermit_print(hm__%s s)\n", mod->slice_u8_type);
		fprintf(out, "{\n");
		fprintf(out, "\tif (s.len__f > 0) {\n");
		fprintf(out, "\t\tfwrite(s.ptr__f, 1, s.len__f, stdout);\n");
		fprintf(out, "\t}\n");
		fprintf(out, "}\n\n");
	}

	for (int i = 0; i < mod->nr_effects; i++) {
		emit_effect_decl(mod->effects[i], out);
	}

	for (int i = 0; i < mod->nr_consts; i++) {
		emit_const_decl(mod->consts[i], out);
	}
	if (mod->nr_consts > 0) {
		fprintf(out, "\n");
	}

	/* Forward-declare top-level functions and methods. */
	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function_signature(mod->functions[i], mod, out);
		fprintf(out, ";\n");
	}
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		for (int j = 0; j < t->nr_methods; j++) {
			if (method_skipped_for_opaque_ptr(t, t->methods[j], mod)) {
				continue;
			}
			emit_function_signature(t->methods[j], mod, out);
			fprintf(out, ";\n");
		}
	}
	fprintf(out, "\n");

	for (int i = 0; i < mod->nr_effects; i++) {
		for (int j = 0; j < mod->nr_types; j++) {
			if (type_decl__handles(mod->types[j], mod->effects[i])) {
				emit_handler_thunks(mod->effects[i], mod->types[j], out);
			}
		}
	}

	struct bitcast_list bitcasts = {0};
	struct shift_list shifts = {0};
	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		for (int j = 0; j < t->nr_methods; j++) {
			collect_helpers_stmts(t->methods[j]->body, &bitcasts, &shifts);
		}
	}
	for (int i = 0; i < mod->nr_functions; i++) {
		collect_helpers_stmts(mod->functions[i]->body, &bitcasts, &shifts);
	}
	for (int i = 0; i < shifts.n; i++) {
		emit_shift_helper(&shifts.items[i], out);
	}
	for (int i = 0; i < bitcasts.n; i++) {
		const char *from = bitcasts.items[i].from;
		const char *to = bitcasts.items[i].to;
		fprintf(out, "static %s hermit_bitcast_%d(%s src)\n", to, i, from);
		fprintf(out, "{\n");
		fprintf(out, "\t_Static_assert(sizeof(%s) == sizeof(%s), \"bitcast requires types of equal size\");\n",
		        from, to);
		fprintf(out, "\t%s dst;\n", to);
		fprintf(out, "\t%s(&dst, &src, sizeof(dst));\n",
		        mod->freestanding ? "hermit_memcpy" : "memcpy");
		fprintf(out, "\treturn dst;\n");
		fprintf(out, "}\n\n");
	}

	for (int i = 0; i < mod->nr_types; i++) {
		struct type_decl *t = mod->types[i];
		for (int j = 0; j < t->nr_methods; j++) {
			if (method_skipped_for_opaque_ptr(t, t->methods[j], mod)) {
				continue;
			}
			emit_function(t->methods[j], mod, &bitcasts, out);
		}
	}

	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function(mod->functions[i], mod, &bitcasts, out);
	}
	current_emit_mod = NULL;
}

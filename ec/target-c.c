#include "ec.h"

#include <string.h>

struct symbol {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
	bool is_pointer;
};

struct emit_ctx {
	struct module *mod;
	struct symbol locals[MAX_LOCALS];
	int nr_locals;
};

static void ctx__push(struct emit_ctx *ctx, const char *name, struct type_ref type, bool is_pointer)
{
	if (ctx->nr_locals >= MAX_LOCALS) {
		error("too many local symbols");
	}
	strncpy(ctx->locals[ctx->nr_locals].name, name, MAX_IDENT_LEN - 1);
	ctx->locals[ctx->nr_locals].name[MAX_IDENT_LEN - 1] = '\0';
	ctx->locals[ctx->nr_locals].type = type;
	ctx->locals[ctx->nr_locals].is_pointer = is_pointer;
	ctx->nr_locals++;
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

static struct struct_decl *module__lookup_struct(struct module *mod, const char *name)
{
	for (int i = 0; i < mod->nr_structs; i++) {
		if (strcmp(mod->structs[i]->name, name) == 0) {
			return mod->structs[i];
		}
	}
	return NULL;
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

static struct function_decl *struct_decl__lookup_method(struct struct_decl *s, const char *name)
{
	for (int i = 0; i < s->nr_methods; i++) {
		if (strcmp(s->methods[i]->name, name) == 0) {
			return s->methods[i];
		}
	}
	return NULL;
}

static const char *primitive_type_c_name(enum primitive_type type)
{
	switch (type) {
	case TYPE_STRUCT:
		error("primitive_type_c_name called with TYPE_STRUCT");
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
		return type->struct_name;
	}
	return primitive_type_c_name(type->primitive);
}

static bool function_is_method(struct function_decl *func)
{
	return func->self_type[0] != '\0';
}

static void emit_function_signature(struct function_decl *func, FILE *out)
{
	bool is_main = strcmp(func->name, "main") == 0;

	if (is_main) {
		fprintf(out, "int %s(void)", func->name);
		return;
	}

	if (function_is_method(func)) {
		fprintf(out, "%s %s__%s(", type_ref_c_name(&func->return_type), func->self_type, func->name);
		bool first = true;
		if (func->has_self) {
			fprintf(out, "%s *self", func->self_type);
			first = false;
		}
		if (func->nr_params == 0 && first) {
			fprintf(out, "void");
		}
		for (int i = 0; i < func->nr_params; i++) {
			if (!first) {
				fprintf(out, ", ");
			}
			fprintf(out, "%s %s",
			        type_ref_c_name(&func->params[i].type),
			        func->params[i].name);
			first = false;
		}
		fprintf(out, ")");
		return;
	}

	fprintf(out, "%s %s(", type_ref_c_name(&func->return_type), func->name);
	if (func->nr_params == 0) {
		fprintf(out, "void");
	} else {
		for (int i = 0; i < func->nr_params; i++) {
			fprintf(out, "%s %s",
			        type_ref_c_name(&func->params[i].type),
			        func->params[i].name);
			if (i < func->nr_params - 1) {
				fprintf(out, ", ");
			}
		}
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

static struct type_ref infer_method_call_return(struct expression *call_expr, struct emit_ctx *ctx)
{
	struct expression *callee = call_expr->call_expression.callee;
	struct expression *recv = callee->field_access_expression.object;
	const char *method_name = callee->field_access_expression.field_name;

	if (recv->type == EXPR_IDENT) {
		/* Value symbols shadow type names in expression position. */
		struct symbol *sym = ctx__lookup(ctx, recv->ident_expression.name);
		struct struct_decl *s = sym ? NULL : module__lookup_struct(ctx->mod, recv->ident_expression.name);
		if (s) {
			struct function_decl *m = struct_decl__lookup_method(s, method_name);
			if (m && !m->has_self) {
				return m->return_type;
			}
		}
	}

	struct type_ref recv_type = infer_type(recv, ctx);
	if (recv_type.primitive == TYPE_STRUCT) {
		struct struct_decl *s = module__lookup_struct(ctx->mod, recv_type.struct_name);
		if (s) {
			struct function_decl *m = struct_decl__lookup_method(s, method_name);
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
		out.primitive = TYPE_C_CHAR;
		return out;
	case EXPR_IDENT: {
		struct symbol *sym = ctx__lookup(ctx, expr->ident_expression.name);
		if (sym) {
			return sym->type;
		}
		return out;
	}
	case EXPR_STRUCT_LITERAL:
		out.primitive = TYPE_STRUCT;
		strncpy(out.struct_name, expr->struct_literal_expression.type_name, MAX_IDENT_LEN - 1);
		out.struct_name[MAX_IDENT_LEN - 1] = '\0';
		return out;
	case EXPR_FIELD_ACCESS: {
		struct type_ref obj_type = infer_type(expr->field_access_expression.object, ctx);
		if (obj_type.primitive == TYPE_STRUCT) {
			struct struct_decl *s = module__lookup_struct(ctx->mod, obj_type.struct_name);
			if (s) {
				for (int i = 0; i < s->nr_fields; i++) {
					if (strcmp(s->fields[i].name, expr->field_access_expression.field_name) == 0) {
						return s->fields[i].type;
					}
				}
			}
		}
		return out;
	}
	case EXPR_CALL: {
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
	case EXPR_BINARY:
		return infer_type(expr->binary_expression.left, ctx);
	case EXPR_UNARY:
		return infer_type(expr->unary_expression.operand, ctx);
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

static bool expression_is_lvalue(struct expression *expr)
{
	switch (expr->type) {
	case EXPR_IDENT:
		return true;
	case EXPR_STRUCT_LITERAL:
		return true;
	case EXPR_FIELD_ACCESS:
		return expression_is_lvalue(expr->field_access_expression.object);
	default:
		return false;
	}
}

static void emit_expression(struct expression *expr, struct emit_ctx *ctx, FILE *out);

static void emit_method_call(struct expression *expr, struct emit_ctx *ctx, FILE *out)
{
	struct expression *callee = expr->call_expression.callee;
	struct expression *recv = callee->field_access_expression.object;
	const char *method_name = callee->field_access_expression.field_name;

	if (recv->type == EXPR_IDENT) {
		/* Value symbols shadow type names in expression position. */
		struct symbol *sym = ctx__lookup(ctx, recv->ident_expression.name);
		struct struct_decl *s = sym ? NULL : module__lookup_struct(ctx->mod, recv->ident_expression.name);
		if (s) {
			struct function_decl *m = struct_decl__lookup_method(s, method_name);
			if (m && !m->has_self) {
				fprintf(out, "%s__%s(", s->name, method_name);
				for (int i = 0; i < expr->call_expression.argc; i++) {
					emit_expression(expr->call_expression.args[i], ctx, out);
					if (i < expr->call_expression.argc - 1) {
						fprintf(out, ", ");
					}
				}
				fprintf(out, ")");
				return;
			}
		}
	}

	struct type_ref recv_type = infer_type(recv, ctx);
	if (recv_type.primitive != TYPE_STRUCT) {
		error("method call receiver has no resolved struct type: .%s", method_name);
	}
	struct struct_decl *s = module__lookup_struct(ctx->mod, recv_type.struct_name);
	if (!s) {
		error("unknown struct type for method call: %s", recv_type.struct_name);
	}
	struct function_decl *m = struct_decl__lookup_method(s, method_name);
	if (!m || !m->has_self) {
		error("unknown instance method %s on %s", method_name, s->name);
	}

	fprintf(out, "%s__%s(", s->name, method_name);
	if (ident_is_pointer(recv, ctx)) {
		emit_expression(recv, ctx, out);
	} else if (expression_is_lvalue(recv)) {
		fprintf(out, "&");
		emit_expression(recv, ctx, out);
	} else {
		/*
		 * Receiver is an rvalue (for example a function call). Materialize it in
		 * a compound-literal array slot to get a stable address for the call.
		 */
		fprintf(out, "&((%s[]){", recv_type.struct_name);
		emit_expression(recv, ctx, out);
		fprintf(out, "})[0]");
	}
	for (int i = 0; i < expr->call_expression.argc; i++) {
		fprintf(out, ", ");
		emit_expression(expr->call_expression.args[i], ctx, out);
	}
	fprintf(out, ")");
}

static void emit_expression(struct expression *expr, struct emit_ctx *ctx, FILE *out)
{
	switch (expr->type) {
	case EXPR_IDENT:
		if (strcmp(expr->ident_expression.name, "print") == 0) {
			fprintf(out, "emerald_print");
		} else if (strcmp(expr->ident_expression.name, "assert") == 0) {
			fprintf(out, "emerald_assert");
		} else {
			fprintf(out, "%s", expr->ident_expression.name);
		}
		break;
	case EXPR_STRING:
		fprintf(out, "\"");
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
		fprintf(out, "\"");
		break;
	case EXPR_INTEGER:
		fprintf(out, "%llu", expr->integer_expression.value);
		break;
	case EXPR_BOOL:
		fprintf(out, "%d", expr->bool_expression.value ? 1 : 0);
		break;
	case EXPR_UNARY:
		fprintf(out, "(%s", expr->unary_expression.op);
		emit_expression(expr->unary_expression.operand, ctx, out);
		fprintf(out, ")");
		break;
	case EXPR_BINARY:
		fprintf(out, "(");
		emit_expression(expr->binary_expression.left, ctx, out);
		fprintf(out, " %s ", expr->binary_expression.op);
		emit_expression(expr->binary_expression.right, ctx, out);
		fprintf(out, ")");
		break;
	case EXPR_CALL:
		if (expr->call_expression.callee->type == EXPR_FIELD_ACCESS) {
			emit_method_call(expr, ctx, out);
			break;
		}
		emit_expression(expr->call_expression.callee, ctx, out);
		fprintf(out, "(");
		for (int i = 0; i < expr->call_expression.argc; i++) {
			emit_expression(expr->call_expression.args[i], ctx, out);
			if (i < expr->call_expression.argc - 1) {
				fprintf(out, ", ");
			}
		}
		fprintf(out, ")");
		break;
	case EXPR_STRUCT_LITERAL:
		fprintf(out, "((%s){", expr->struct_literal_expression.type_name);
		for (int i = 0; i < expr->struct_literal_expression.nr_fields; i++) {
			struct field_init *f = &expr->struct_literal_expression.fields[i];
			fprintf(out, ".%s = ", f->name);
			emit_expression(f->value, ctx, out);
			if (i < expr->struct_literal_expression.nr_fields - 1) {
				fprintf(out, ", ");
			}
		}
		fprintf(out, "})");
		break;
	case EXPR_FIELD_ACCESS: {
		struct expression *obj = expr->field_access_expression.object;
		emit_expression(obj, ctx, out);
		fprintf(out, "%s%s",
		        ident_is_pointer(obj, ctx) ? "->" : ".",
		        expr->field_access_expression.field_name);
		break;
	}
	}
}

static void emit_statement(struct statement *stmt, struct emit_ctx *ctx, int indent, FILE *out)
{
	for (int i = 0; i < indent; i++) {
		fprintf(out, "\t");
	}

	switch (stmt->type) {
	case STMT_LET: {
		struct type_ref t = infer_type(stmt->let_statement.initializer, ctx);
		bool is_ptr = ident_is_pointer(stmt->let_statement.initializer, ctx);
		fprintf(out, "__auto_type %s = ", stmt->let_statement.name);
		emit_expression(stmt->let_statement.initializer, ctx, out);
		fprintf(out, ";\n");
		ctx__push(ctx, stmt->let_statement.name, t, is_ptr);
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
	case STMT_RETURN:
		fprintf(out, "return ");
		emit_expression(stmt->return_statement.expr, ctx, out);
		fprintf(out, ";\n");
		break;
	case STMT_EXPRESSION:
		emit_expression(stmt->expression_statement.expr, ctx, out);
		fprintf(out, ";\n");
		break;
	}
}

static void emit_function(struct function_decl *func, struct module *mod, FILE *out)
{
	emit_function_signature(func, out);
	fprintf(out, "\n");
	fprintf(out, "{\n");

	struct emit_ctx ctx = { .mod = mod, .nr_locals = 0 };
	if (func->has_self) {
		struct type_ref self_type = {0};
		self_type.primitive = TYPE_STRUCT;
		strncpy(self_type.struct_name, func->self_type, MAX_IDENT_LEN - 1);
		self_type.struct_name[MAX_IDENT_LEN - 1] = '\0';
		ctx__push(&ctx, "self", self_type, true);
	}
	for (int i = 0; i < func->nr_params; i++) {
		ctx__push(&ctx, func->params[i].name, func->params[i].type, false);
	}

	struct statement *stmt = func->body;
	while (stmt) {
		emit_statement(stmt, &ctx, 1, out);
		stmt = stmt->next;
	}

	bool is_main = strcmp(func->name, "main") == 0;
	if (is_main || func->return_type.primitive != TYPE_STRUCT) {
		fprintf(out, "\treturn 0;\n");
	} else {
		fprintf(out, "\treturn (%s){0};\n", func->return_type.struct_name);
	}
	fprintf(out, "}\n\n");
}

static void emit_struct_decl(struct struct_decl *s, FILE *out)
{
	fprintf(out, "typedef struct %s {\n", s->name);
	if (s->nr_fields == 0) {
		fprintf(out, "\tchar _unused;\n");
	}
	for (int i = 0; i < s->nr_fields; i++) {
		fprintf(out, "\t%s %s;\n", type_ref_c_name(&s->fields[i].type), s->fields[i].name);
	}
	fprintf(out, "} %s;\n\n", s->name);
}

void emit_module(struct module *mod, FILE *out)
{
	fprintf(out, "#include <stdio.h>\n");
	fprintf(out, "#include <stdlib.h>\n\n");
	fprintf(out, "#include <stdint.h>\n\n");
	fprintf(out, "#include <stddef.h>\n\n");
	fprintf(out, "static void emerald_print(const char *s)\n");
	fprintf(out, "{\n");
	fprintf(out, "\tfputs(s, stdout);\n");
	fprintf(out, "}\n\n");
	fprintf(out, "static void emerald_assert(int cond)\n");
	fprintf(out, "{\n");
	fprintf(out, "\tif (!cond) {\n");
	fprintf(out, "\t\tfputs(\"assertion failed\\n\", stderr);\n");
	fprintf(out, "\t\texit(1);\n");
	fprintf(out, "\t}\n");
	fprintf(out, "}\n\n");

	for (int i = 0; i < mod->nr_structs; i++) {
		fprintf(out, "typedef struct %s %s;\n", mod->structs[i]->name, mod->structs[i]->name);
	}
	if (mod->nr_structs > 0) {
		fprintf(out, "\n");
	}

	for (int i = 0; i < mod->nr_structs; i++) {
		emit_struct_decl(mod->structs[i], out);
	}

	/* Forward-declare top-level functions and methods. */
	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function_signature(mod->functions[i], out);
		fprintf(out, ";\n");
	}
	for (int i = 0; i < mod->nr_structs; i++) {
		struct struct_decl *s = mod->structs[i];
		for (int j = 0; j < s->nr_methods; j++) {
			emit_function_signature(s->methods[j], out);
			fprintf(out, ";\n");
		}
	}
	fprintf(out, "\n");

	for (int i = 0; i < mod->nr_structs; i++) {
		struct struct_decl *s = mod->structs[i];
		for (int j = 0; j < s->nr_methods; j++) {
			emit_function(s->methods[j], mod, out);
		}
	}

	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function(mod->functions[i], mod, out);
	}
}

#include "ec.h"

#include <string.h>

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

static void emit_function_signature(struct function_decl *func, FILE *out)
{
	bool is_main = strcmp(func->name, "main") == 0;

	if (is_main) {
		fprintf(out, "int %s(void)", func->name);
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

static void emit_expression(struct expression *expr, FILE *out)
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
		emit_expression(expr->unary_expression.operand, out);
		fprintf(out, ")");
		break;
	case EXPR_BINARY:
		fprintf(out, "(");
		emit_expression(expr->binary_expression.left, out);
		fprintf(out, " %s ", expr->binary_expression.op);
		emit_expression(expr->binary_expression.right, out);
		fprintf(out, ")");
		break;
	case EXPR_CALL:
		emit_expression(expr->call_expression.callee, out);
		fprintf(out, "(");
		for (int i = 0; i < expr->call_expression.argc; i++) {
			emit_expression(expr->call_expression.args[i], out);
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
			emit_expression(f->value, out);
			if (i < expr->struct_literal_expression.nr_fields - 1) {
				fprintf(out, ", ");
			}
		}
		fprintf(out, "})");
		break;
	case EXPR_FIELD_ACCESS:
		emit_expression(expr->field_access_expression.object, out);
		fprintf(out, ".%s", expr->field_access_expression.field_name);
		break;
	}
}

static void emit_statement(struct statement *stmt, int indent, FILE *out)
{
	for (int i = 0; i < indent; i++) {
		fprintf(out, "\t");
	}

	switch (stmt->type) {
	case STMT_LET:
		fprintf(out, "__auto_type %s = ", stmt->let_statement.name);
		emit_expression(stmt->let_statement.initializer, out);
		fprintf(out, ";\n");
		break;
	case STMT_IF:
		fprintf(out, "if (");
		emit_expression(stmt->if_statement.condition, out);
		fprintf(out, ") {\n");
		for (struct statement *body = stmt->if_statement.then_body; body; body = body->next) {
			emit_statement(body, indent + 1, out);
		}
		for (int i = 0; i < indent; i++) {
			fprintf(out, "\t");
		}
		if (stmt->if_statement.else_body) {
			fprintf(out, "} else {\n");
			for (struct statement *body = stmt->if_statement.else_body; body; body = body->next) {
				emit_statement(body, indent + 1, out);
			}
			for (int i = 0; i < indent; i++) {
				fprintf(out, "\t");
			}
		}
		fprintf(out, "}\n");
		break;
	case STMT_RETURN:
		fprintf(out, "return ");
		emit_expression(stmt->return_statement.expr, out);
		fprintf(out, ";\n");
		break;
	case STMT_EXPRESSION:
		emit_expression(stmt->expression_statement.expr, out);
		fprintf(out, ";\n");
		break;
	}
}

static void emit_function(struct function_decl *func, FILE *out)
{
	emit_function_signature(func, out);
	fprintf(out, "\n");
	fprintf(out, "{\n");

	struct statement *stmt = func->body;
	while (stmt) {
		emit_statement(stmt, 1, out);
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

	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function_signature(mod->functions[i], out);
		fprintf(out, ";\n");
	}
	fprintf(out, "\n");

	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function(mod->functions[i], out);
	}
}

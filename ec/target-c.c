#include "ec.h"

#include <string.h>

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
	bool is_main = strcmp(func->name, "main") == 0;

	if (is_main) {
		fprintf(out, "int %s(void)\n", func->name);
	} else {
		fprintf(out, "unsigned long long %s(", func->name);
		if (func->nr_params == 0) {
			fprintf(out, "void");
		} else {
			for (int i = 0; i < func->nr_params; i++) {
				fprintf(out, "unsigned long long %s", func->params[i].name);
				if (i < func->nr_params - 1) {
					fprintf(out, ", ");
				}
			}
		}
		fprintf(out, ")\n");
	}
	fprintf(out, "{\n");

	struct statement *stmt = func->body;
	while (stmt) {
		emit_statement(stmt, 1, out);
		stmt = stmt->next;
	}

	fprintf(out, "\treturn 0;\n");
	fprintf(out, "}\n\n");
}

void emit_module(struct module *mod, FILE *out)
{
	fprintf(out, "#include <stdio.h>\n");
	fprintf(out, "#include <stdlib.h>\n\n");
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

	for (int i = 0; i < mod->nr_functions; i++) {
		emit_function(mod->functions[i], out);
	}
}

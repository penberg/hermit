#include "hc.h"

#include <stdio.h>
#include <string.h>

static void json_string(FILE *out, const char *s)
{
	fputc('"', out);
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
			case '"': fputs("\\\"", out); break;
			case '\\': fputs("\\\\", out); break;
			case '\b': fputs("\\b", out); break;
			case '\f': fputs("\\f", out); break;
			case '\n': fputs("\\n", out); break;
			case '\r': fputs("\\r", out); break;
			case '\t': fputs("\\t", out); break;
			default:
				if (*p < 0x20) {
					fprintf(out, "\\u%04x", *p);
				} else {
					fputc(*p, out);
				}
				break;
			}
		}
	}
	fputc('"', out);
}

static const char *ir_type_name(const struct type_ref *ty)
{
	if (ty->primitive == TYPE_VOID) {
		return "void";
	}
	return type_ref__name(ty);
}

static const char *ir_universe_name(enum universe u)
{
	switch (u) {
	case UNIV_FREE: return "Free";
	case UNIV_LINEAR: return "Linear";
	}
	return "Free";
}

static void dump_expr(const struct expression *e, FILE *out);
static void dump_stmt_list(const struct statement *stmt, FILE *out);

static void dump_expr_array(struct expression *const *exprs, int n, FILE *out)
{
	fputc('[', out);
	for (int i = 0; i < n; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		dump_expr(exprs[i], out);
	}
	fputc(']', out);
}

static void dump_field_inits(const struct field_init *fields, int n, FILE *out)
{
	fputc('[', out);
	for (int i = 0; i < n; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, fields[i].name);
		fputs(",\"value\":", out);
		dump_expr(fields[i].value, out);
		fputc('}', out);
	}
	fputc(']', out);
}

static void dump_expr(const struct expression *e, FILE *out)
{
	if (!e) {
		fputs("null", out);
		return;
	}
	fprintf(out, "{\"line\":%d,\"column\":%d,", e->line, e->column);
	switch (e->type) {
	case EXPR_IDENT:
		fputs("\"kind\":\"ident\",\"name\":", out);
		json_string(out, e->ident_expression.name);
		break;
	case EXPR_STRING:
		fputs("\"kind\":\"string\",\"value\":", out);
		json_string(out, e->string_expression.value);
		break;
	case EXPR_INTEGER:
		fprintf(out, "\"kind\":\"integer\",\"value\":%llu", e->integer_expression.value);
		break;
	case EXPR_BOOL:
		fprintf(out, "\"kind\":\"bool\",\"value\":%s",
		        e->bool_expression.value ? "true" : "false");
		break;
	case EXPR_UNARY:
		fputs("\"kind\":\"unary\",\"op\":", out);
		json_string(out, e->unary_expression.op);
		if (e->unary_expression.has_op_type) {
			fputs(",\"op_type\":", out);
			json_string(out, ir_type_name(&e->unary_expression.op_type));
		}
		fputs(",\"operand\":", out);
		dump_expr(e->unary_expression.operand, out);
		break;
	case EXPR_CAST:
		fputs("\"kind\":\"cast\",\"type\":", out);
		json_string(out, ir_type_name(&e->cast_expression.type));
		fputs(",\"operand\":", out);
		dump_expr(e->cast_expression.operand, out);
		break;
	case EXPR_BINARY:
		fputs("\"kind\":\"binary\",\"op\":", out);
		json_string(out, e->binary_expression.op);
		if (e->binary_expression.has_op_type) {
			fputs(",\"op_type\":", out);
			json_string(out, ir_type_name(&e->binary_expression.op_type));
		}
		fputs(",\"left\":", out);
		dump_expr(e->binary_expression.left, out);
		fputs(",\"right\":", out);
		dump_expr(e->binary_expression.right, out);
		break;
	case EXPR_CALL:
		fputs("\"kind\":\"call\",\"callee\":", out);
		dump_expr(e->call_expression.callee, out);
		fprintf(out, ",\"is_unsafe\":%s,\"is_bitcast\":%s,\"is_forget\":%s,\"args\":[",
		        e->call_expression.is_unsafe ? "true" : "false",
		        e->call_expression.is_bitcast ? "true" : "false",
		        e->call_expression.is_forget ? "true" : "false");
		for (int i = 0; i < e->call_expression.argc; i++) {
			if (i > 0) {
				fputc(',', out);
			}
			dump_expr(e->call_expression.args[i], out);
		}
		fputc(']', out);
		break;
	case EXPR_STRUCT_LITERAL:
		fputs("\"kind\":\"struct_literal\",\"type\":", out);
		json_string(out, e->struct_literal_expression.type_name);
		fputs(",\"fields\":", out);
		dump_field_inits(e->struct_literal_expression.fields,
		                 e->struct_literal_expression.nr_fields, out);
		break;
	case EXPR_ENUM_CONSTRUCTOR:
		fputs("\"kind\":\"enum_constructor\",\"enum\":", out);
		json_string(out, e->enum_constructor_expression.enum_name);
		fputs(",\"variant\":", out);
		json_string(out, e->enum_constructor_expression.variant_name);
		fputs(",\"fields\":", out);
		dump_field_inits(e->enum_constructor_expression.fields,
		                 e->enum_constructor_expression.nr_fields, out);
		break;
	case EXPR_FIELD_ACCESS:
		fputs("\"kind\":\"field_access\",\"object\":", out);
		dump_expr(e->field_access_expression.object, out);
		fputs(",\"field\":", out);
		json_string(out, e->field_access_expression.field_name);
		break;
	case EXPR_ARRAY_LITERAL:
		fprintf(out, "\"kind\":\"array_literal\",\"is_repeat\":%s,\"array_type\":",
		        e->array_literal_expression.is_repeat ? "true" : "false");
		json_string(out, ir_type_name(&e->array_literal_expression.array_type));
		fputs(",\"elem_type\":", out);
		json_string(out, ir_type_name(&e->array_literal_expression.elem_type));
		fprintf(out, ",\"array_len\":%llu",
		        (unsigned long long)e->array_literal_expression.array_len);
		if (e->array_literal_expression.is_repeat) {
			fputs(",\"repeat_value\":", out);
			dump_expr(e->array_literal_expression.repeat_value, out);
		} else {
			fputs(",\"elements\":", out);
			dump_expr_array(e->array_literal_expression.elements,
			                e->array_literal_expression.nr_elements, out);
		}
		break;
	case EXPR_INDEX:
		fputs("\"kind\":\"index\",\"object\":", out);
		dump_expr(e->index_expression.object, out);
		fputs(",\"index\":", out);
		dump_expr(e->index_expression.index, out);
		fputs(",\"elem_type\":", out);
		json_string(out, ir_type_name(&e->index_expression.elem_type));
		fprintf(out, ",\"array_len\":%llu",
		        (unsigned long long)e->index_expression.array_len);
		break;
	case EXPR_OLD:
		fputs("\"kind\":\"old\",\"operand\":", out);
		dump_expr(e->old_expression.operand, out);
		break;
	}
	fputc('}', out);
}

static void dump_stmt(const struct statement *s, FILE *out)
{
	fprintf(out, "{\"line\":%d,\"column\":%d,", s->line, s->column);
	switch (s->type) {
	case STMT_LET:
	case STMT_VAR:
		fprintf(out, "\"kind\":\"%s\",\"name\":", s->type == STMT_LET ? "let" : "var");
		json_string(out, s->binding_statement.name);
		fputs(",\"type\":", out);
		if (s->binding_statement.has_type) {
			json_string(out, ir_type_name(&s->binding_statement.type));
		} else {
			fputs("null", out);
		}
		fputs(",\"initializer\":", out);
		dump_expr(s->binding_statement.initializer, out);
		break;
	case STMT_ASSIGN:
		fputs("\"kind\":\"assign\",\"lhs\":", out);
		dump_expr(s->assign_statement.lhs, out);
		fputs(",\"rhs\":", out);
		dump_expr(s->assign_statement.rhs, out);
		break;
	case STMT_IF:
		fputs("\"kind\":\"if\",\"condition\":", out);
		dump_expr(s->if_statement.condition, out);
		fputs(",\"then\":", out);
		dump_stmt_list(s->if_statement.then_body, out);
		fputs(",\"else\":", out);
		dump_stmt_list(s->if_statement.else_body, out);
		break;
	case STMT_WHILE:
		fputs("\"kind\":\"while\",\"condition\":", out);
		dump_expr(s->while_statement.condition, out);
		fputs(",\"invariants\":", out);
		dump_expr_array(s->while_statement.invariants,
		                s->while_statement.nr_invariants, out);
		fputs(",\"body\":", out);
		dump_stmt_list(s->while_statement.body, out);
		break;
	case STMT_BREAK:
		fputs("\"kind\":\"break\"", out);
		break;
	case STMT_CONTINUE:
		fputs("\"kind\":\"continue\"", out);
		break;
	case STMT_MATCH:
		fputs("\"kind\":\"match\",\"subject\":", out);
		dump_expr(s->match_statement.subject, out);
		fputs(",\"arms\":[", out);
		for (int i = 0; i < s->match_statement.nr_arms; i++) {
			const struct match_arm *arm = &s->match_statement.arms[i];
			if (i > 0) {
				fputc(',', out);
			}
			fputs("{\"variant\":", out);
			json_string(out, arm->variant_name);
			fprintf(out, ",\"is_array_pattern\":%s,\"has_bindings\":%s,\"has_rest\":%s,\"bindings\":[",
			        arm->is_array_pattern ? "true" : "false",
			        arm->has_bindings ? "true" : "false",
			        arm->has_rest ? "true" : "false");
			for (int j = 0; j < arm->nr_bindings; j++) {
				if (j > 0) {
					fputc(',', out);
				}
				fputs("{\"field\":", out);
				json_string(out, arm->bindings[j].field_name);
				fputs(",\"binding\":", out);
				json_string(out, arm->bindings[j].binding_name);
				fputc('}', out);
			}
			fputs("],\"body\":", out);
			dump_stmt_list(arm->body, out);
			fputc('}', out);
		}
		fputc(']', out);
		break;
	case STMT_WITH:
		fputs("\"kind\":\"with\",\"handlers\":[", out);
		for (int i = 0; i < s->with_statement.nr_handlers; i++) {
			if (i > 0) {
				fputc(',', out);
			}
			fputs("{\"effect\":", out);
			json_string(out, s->with_statement.handlers[i].effect);
			fputs(",\"binding\":", out);
			json_string(out, s->with_statement.handlers[i].binding);
			fputc('}', out);
		}
		fputs("],\"borrows\":[", out);
		for (int i = 0; i < s->with_statement.nr_borrows; i++) {
			const struct borrow_binding *bb = &s->with_statement.borrows[i];
			if (i > 0) {
				fputc(',', out);
			}
			fputs("{\"name\":", out);
			json_string(out, bb->name);
			fprintf(out, ",\"is_mut\":%s,\"type\":", bb->is_mut ? "true" : "false");
			json_string(out, ir_type_name(&bb->type));
			fputs(",\"target\":", out);
			dump_expr(bb->target, out);
			fputc('}', out);
		}
		fputs("],\"body\":", out);
		dump_stmt_list(s->with_statement.body, out);
		break;
	case STMT_RETURN:
		fputs("\"kind\":\"return\",\"expr\":", out);
		dump_expr(s->return_statement.expr, out);
		break;
	case STMT_EXPRESSION:
		fputs("\"kind\":\"expr\",\"expr\":", out);
		dump_expr(s->expression_statement.expr, out);
		break;
	}
	fputc('}', out);
}

static void dump_stmt_list(const struct statement *stmt, FILE *out)
{
	fputc('[', out);
	bool first = true;
	for (; stmt; stmt = stmt->next) {
		if (!first) {
			fputc(',', out);
		}
		first = false;
		dump_stmt(stmt, out);
	}
	fputc(']', out);
}

static void dump_type_params(const struct type_param *params, int n, FILE *out)
{
	fputc('[', out);
	for (int i = 0; i < n; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, params[i].name);
		fprintf(out, ",\"is_region\":%s,\"bound\":", params[i].is_region ? "true" : "false");
		json_string(out, ir_universe_name(params[i].bound));
		fputs(",\"interfaces\":[", out);
		for (int j = 0; j < params[i].nr_interfaces; j++) {
			if (j > 0) {
				fputc(',', out);
			}
			json_string(out, params[i].interfaces[j]);
		}
		fputs("]}", out);
	}
	fputc(']', out);
}

static void dump_function(const struct function_decl *f, FILE *out)
{
	fputs("{\"name\":", out);
	json_string(out, f->name);
	fputs(",\"path\":", out);
	json_string(out, f->path);
	fprintf(out, ",\"line\":%d,\"column\":%d,\"is_unsafe\":%s,\"has_self\":%s,\"self_mut\":%s,\"is_instance\":%s",
	        f->line, f->column,
	        f->is_unsafe ? "true" : "false",
	        f->has_self ? "true" : "false",
	        f->self_mut ? "true" : "false",
	        f->is_instance ? "true" : "false");
	fputs(",\"self_type\":", out);
	json_string(out, f->self_type);
	fputs(",\"self_region\":", out);
	json_string(out, f->self_region);
	fputs(",\"intrinsic\":", out);
	json_string(out, f->intrinsic);
	fputs(",\"type_params\":", out);
	dump_type_params(f->type_params, f->nr_type_params, out);
	fputs(",\"params\":[", out);
	for (int i = 0; i < f->nr_params; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, f->params[i].name);
		fputs(",\"type\":", out);
		json_string(out, ir_type_name(&f->params[i].type));
		fputs(",\"region\":", out);
		json_string(out, f->params[i].region);
		fprintf(out, ",\"is_borrow\":%s,\"is_mut\":%s,\"line\":%d,\"column\":%d}",
		        f->params[i].is_borrow ? "true" : "false",
		        f->params[i].is_mut ? "true" : "false",
		        f->params[i].line, f->params[i].column);
	}
	fputs("],\"return_type\":", out);
	json_string(out, ir_type_name(&f->return_type));
	fputs(",\"return_name\":", out);
	json_string(out, f->return_name);
	fputs(",\"effects\":[", out);
	for (int i = 0; i < f->nr_effects; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		json_string(out, f->effects[i].name);
	}
	fputs("],\"requires\":", out);
	dump_expr_array(f->requires, f->nr_requires, out);
	fputs(",\"ensures\":", out);
	dump_expr_array(f->ensures, f->nr_ensures, out);
	fputs(",\"body\":", out);
	if (f->body) {
		dump_stmt_list(f->body, out);
	} else {
		fputs("null", out);
	}
	fputc('}', out);
}

static void dump_type(const struct type_decl *t, FILE *out)
{
	fputs("{\"name\":", out);
	json_string(out, t->name);
	fputs(",\"path\":", out);
	json_string(out, t->path);
	fprintf(out, ",\"line\":%d,\"column\":%d,\"kind\":\"%s\",\"universe\":",
	        t->line, t->column, t->kind == TYPE_KIND_ENUM ? "enum" : "struct");
	json_string(out, ir_universe_name(t->universe));
	fputs(",\"intrinsic\":", out);
	json_string(out, t->intrinsic);
	fprintf(out, ",\"is_array\":%s", t->is_array ? "true" : "false");
	if (t->is_array) {
		fputs(",\"array_elem\":", out);
		json_string(out, ir_type_name(&t->array_elem));
		fprintf(out, ",\"array_len\":%llu", (unsigned long long)t->array_len);
	}
	fputs(",\"generic\":", out);
	json_string(out, t->generic ? t->generic->name : "");
	fputs(",\"type_params\":", out);
	dump_type_params(t->type_params, t->nr_type_params, out);
	fputs(",\"type_args\":[", out);
	for (int i = 0; i < t->nr_type_args; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		json_string(out, ir_type_name(&t->type_args[i]));
	}
	fputs("],\"variants\":[", out);
	for (int i = 0; i < t->nr_variants; i++) {
		const struct variant_decl *v = &t->variants[i];
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, v->name);
		fprintf(out, ",\"has_payload\":%s,\"fields\":[", v->has_payload ? "true" : "false");
		for (int j = 0; j < v->nr_fields; j++) {
			if (j > 0) {
				fputc(',', out);
			}
			fputs("{\"name\":", out);
			json_string(out, v->fields[j].name);
			fputs(",\"type\":", out);
			json_string(out, ir_type_name(&v->fields[j].type));
			fprintf(out, ",\"line\":%d,\"column\":%d}",
			        v->fields[j].line, v->fields[j].column);
		}
		fputs("]}", out);
	}
	fputs("],\"invariants\":", out);
	dump_expr_array(t->invariants, t->nr_invariants, out);
	fputs(",\"methods\":[", out);
	for (int i = 0; i < t->nr_methods; i++) {
		if (i > 0) {
			fputc(',', out);
		}
		dump_function(t->methods[i], out);
	}
	fputs("]}", out);
}

void dump_ir_module(struct module *mod, FILE *out)
{
	fputs("{\"version\":1,\"entry\":", out);
	json_string(out, mod->path);

	fputs(",\"types\":[", out);
	bool first = true;
	for (int i = 0; i < mod->nr_types; i++) {
		const struct type_decl *t = mod->types[i];
		if (t->scope || t->is_region) {
			continue;
		}
		if (!first) {
			fputc(',', out);
		}
		first = false;
		dump_type(t, out);
	}

	fputs("],\"functions\":[", out);
	first = true;
	for (int i = 0; i < mod->nr_functions; i++) {
		const struct function_decl *f = mod->functions[i];
		if (f->scope) {
			continue;
		}
		if (!first) {
			fputc(',', out);
		}
		first = false;
		dump_function(f, out);
	}

	fputs("],\"effects\":[", out);
	for (int i = 0; i < mod->nr_effects; i++) {
		const struct effect_decl *e = mod->effects[i];
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, e->name);
		fputs(",\"path\":", out);
		json_string(out, e->path);
		fputs(",\"operations\":[", out);
		for (int j = 0; j < e->nr_operations; j++) {
			if (j > 0) {
				fputc(',', out);
			}
			dump_function(e->operations[j], out);
		}
		fputs("]}", out);
	}

	fputs("],\"interfaces\":[", out);
	for (int i = 0; i < mod->nr_interfaces; i++) {
		const struct interface_decl *iface = mod->interfaces[i];
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, iface->name);
		fputs(",\"path\":", out);
		json_string(out, iface->path);
		fputs(",\"methods\":[", out);
		for (int j = 0; j < iface->nr_methods; j++) {
			if (j > 0) {
				fputc(',', out);
			}
			dump_function(iface->methods[j], out);
		}
		fputs("]}", out);
	}

	fputs("],\"consts\":[", out);
	for (int i = 0; i < mod->nr_consts; i++) {
		const struct const_decl *cd = mod->consts[i];
		if (i > 0) {
			fputc(',', out);
		}
		fputs("{\"name\":", out);
		json_string(out, cd->name);
		fputs(",\"path\":", out);
		json_string(out, cd->path);
		fprintf(out, ",\"line\":%d,\"column\":%d,\"type\":", cd->line, cd->column);
		json_string(out, ir_type_name(&cd->type));
		fputs(",\"initializer\":", out);
		dump_expr(cd->initializer, out);
		fputc('}', out);
	}

	fputs("]}\n", out);
}

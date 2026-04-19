#include "ec.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

enum token_type {
	TOKEN_IDENT,
	TOKEN_STRING,
	TOKEN_OP,
	TOKEN_EOF,
};

struct token {
	enum token_type type;
	int line;
	int column;
	char value[MAX_STRING_LEN];
};

struct parser {
	struct stream *stream;
	bool has_lookahead;
	struct token lookahead;
};

static void parse_error(struct parser *parser, struct token *token, const char *msg)
{
	int line = token ? token->line : parser->stream->line;
	int column = token ? token->column : parser->stream->column;
	error("%s:%d:%d: %s", parser->stream->path, line, column, msg);
}

static bool is_space(int ch)
{
	return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r';
}

static bool is_ident_start(int ch)
{
	return ch == '_' || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

static bool is_ident_continue(int ch)
{
	return is_ident_start(ch) || (ch >= '0' && ch <= '9');
}

static bool is_op_char(int ch)
{
	return ch == '(' || ch == ')' || ch == '{' || ch == '}' || ch == ',' || ch == ';';
}

static bool lex_next_token(struct parser *parser, struct token *token)
{
	int ch;

restart:
	ch = stream__getc(parser->stream);
	if (ch == EOF) {
		token->type = TOKEN_EOF;
		token->value[0] = '\0';
		token->line = parser->stream->line;
		token->column = parser->stream->column;
		return true;
	}

	if (is_space(ch)) {
		goto restart;
	}

	if (ch == '/') {
		int next = stream__getc(parser->stream);
		if (next == '/') {
			while ((ch = stream__getc(parser->stream)) != '\n' && ch != EOF) {
				;
			}
			goto restart;
		}
		stream__ungetc(parser->stream, next);
		token->type = TOKEN_OP;
		token->line = parser->stream->line;
		token->column = parser->stream->column - 1;
		token->value[0] = '/';
		token->value[1] = '\0';
		return true;
	}

	token->line = parser->stream->line;
	token->column = parser->stream->column - 1;

	if (ch == '"') {
		int i = 0;
		while ((ch = stream__getc(parser->stream)) != '"' && ch != EOF) {
			if (ch == '\\') {
				int next = stream__getc(parser->stream);
				switch (next) {
				case 'n':
					ch = '\n';
					break;
				case 't':
					ch = '\t';
					break;
				case 'r':
					ch = '\r';
					break;
				case '\\':
					ch = '\\';
					break;
				case '"':
					ch = '"';
					break;
				default:
					ch = next;
					break;
				}
			}
			if (i < MAX_STRING_LEN - 1) {
				token->value[i++] = (char)ch;
			}
		}
		if (ch != '"') {
			parse_error(parser, token, "unterminated string literal");
		}
		token->value[i] = '\0';
		token->type = TOKEN_STRING;
		return true;
	}

	if (is_op_char(ch)) {
		token->type = TOKEN_OP;
		token->value[0] = (char)ch;
		token->value[1] = '\0';
		return true;
	}

	if (is_ident_start(ch)) {
		int i = 0;
		token->value[i++] = (char)ch;
		while ((ch = stream__getc(parser->stream)) != EOF && is_ident_continue(ch)) {
			if (i < MAX_IDENT_LEN - 1) {
				token->value[i++] = (char)ch;
			}
		}
		token->value[i] = '\0';
		if (ch != EOF) {
			stream__ungetc(parser->stream, ch);
		}
		token->type = TOKEN_IDENT;
		return true;
	}

	parse_error(parser, token, "unexpected character");
	return false;
}

static bool token_is_ident(struct token *token, const char *name)
{
	return token->type == TOKEN_IDENT && strcmp(token->value, name) == 0;
}

static bool token_is_op(struct token *token, const char *op)
{
	return token->type == TOKEN_OP && strcmp(token->value, op) == 0;
}

static bool parser_next(struct parser *parser, struct token *out)
{
	if (parser->has_lookahead) {
		*out = parser->lookahead;
		parser->has_lookahead = false;
		return true;
	}
	return lex_next_token(parser, out);
}

static bool parser_peek(struct parser *parser, struct token *out)
{
	if (!parser->has_lookahead) {
		if (!lex_next_token(parser, &parser->lookahead)) {
			return false;
		}
		parser->has_lookahead = true;
	}
	*out = parser->lookahead;
	return true;
}

static void parser_unget(struct parser *parser, struct token *token)
{
	parser->lookahead = *token;
	parser->has_lookahead = true;
}

static struct expression *parse_expression(struct parser *parser);

static struct expression *parse_primary(struct parser *parser)
{
	struct token token;
	if (!parser_next(parser, &token)) {
		return NULL;
	}

	if (token.type == TOKEN_IDENT) {
		struct expression *expr = expression__new();
		expr->type = EXPR_IDENT;
		strncpy(expr->ident_expression.name, token.value, MAX_IDENT_LEN - 1);
		expr->ident_expression.name[MAX_IDENT_LEN - 1] = '\0';
		return expr;
	}

	if (token.type == TOKEN_STRING) {
		struct expression *expr = expression__new();
		expr->type = EXPR_STRING;
		strncpy(expr->string_expression.value, token.value, MAX_STRING_LEN - 1);
		expr->string_expression.value[MAX_STRING_LEN - 1] = '\0';
		return expr;
	}

	if (token_is_op(&token, "(")) {
		struct expression *expr = parse_expression(parser);
		if (!expr) {
			parse_error(parser, &token, "expected expression");
		}

		struct token close;
		if (!parser_next(parser, &close) || !token_is_op(&close, ")")) {
			parse_error(parser, &close, "expected ')'");
		}
		return expr;
	}

	parse_error(parser, &token, "expected expression");
	return NULL;
}

static struct expression *parse_call(struct parser *parser, struct expression *callee)
{
	struct expression *expr = expression__new();
	expr->type = EXPR_CALL;
	expr->call_expression.callee = callee;
	expr->call_expression.argc = 0;

	struct token token;
	if (!parser_peek(parser, &token)) {
		parse_error(parser, NULL, "expected argument or ')'");
	}
	if (token_is_op(&token, ")")) {
		parser_next(parser, &token);
		return expr;
	}

	while (1) {
		struct expression *arg = parse_expression(parser);
		if (!arg) {
			parse_error(parser, NULL, "expected argument");
		}

		if (expr->call_expression.argc >= MAX_ARGS) {
			parse_error(parser, NULL, "too many arguments");
		}
		expr->call_expression.args[expr->call_expression.argc++] = arg;

		if (!parser_next(parser, &token)) {
			parse_error(parser, NULL, "expected ',' or ')'");
		}

		if (token_is_op(&token, ")")) {
			break;
		}
		if (!token_is_op(&token, ",")) {
			parse_error(parser, &token, "expected ',' or ')'");
		}
	}

	return expr;
}

static struct expression *parse_postfix(struct parser *parser)
{
	struct expression *expr = parse_primary(parser);
	if (!expr) {
		return NULL;
	}

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			return NULL;
		}

		if (!token_is_op(&token, "(")) {
			parser_unget(parser, &token);
			break;
		}

		expr = parse_call(parser, expr);
	}

	return expr;
}

static struct expression *parse_expression(struct parser *parser)
{
	return parse_postfix(parser);
}

static struct statement *parse_statement(struct parser *parser)
{
	struct statement *stmt = statement__new();
	stmt->type = STMT_EXPRESSION;
	stmt->next = NULL;
	stmt->expression_statement.expr = parse_expression(parser);
	if (!stmt->expression_statement.expr) {
		parse_error(parser, NULL, "expected statement");
	}

	struct token token;
	if (!parser_peek(parser, &token)) {
		return stmt;
	}
	if (token_is_op(&token, ";")) {
		parser_next(parser, &token);
	}

	return stmt;
}

static struct statement *parse_block(struct parser *parser)
{
	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{'");
	}

	struct statement *first = NULL;
	struct statement *current = NULL;

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			parse_error(parser, NULL, "expected statement or '}'");
		}

		if (token.type == TOKEN_EOF) {
			parse_error(parser, &token, "expected '}'");
		}
		if (token_is_op(&token, "}")) {
			break;
		}

		parser_unget(parser, &token);
		struct statement *stmt = parse_statement(parser);
		if (!first) {
			first = stmt;
		}
		if (current) {
			current->next = stmt;
		}
		current = stmt;
	}

	return first;
}

static struct function_decl *parse_function(struct parser *parser)
{
	struct function_decl *func = function_decl__new();

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
		parse_error(parser, &name, "expected function name");
	}
	strncpy(func->name, name.value, MAX_IDENT_LEN - 1);
	func->name[MAX_IDENT_LEN - 1] = '\0';

	struct token open_paren;
	if (!parser_next(parser, &open_paren) || !token_is_op(&open_paren, "(")) {
		parse_error(parser, &open_paren, "expected '('");
	}

	struct token close_paren;
	if (!parser_next(parser, &close_paren) || !token_is_op(&close_paren, ")")) {
		parse_error(parser, &close_paren, "expected ')'");
	}

	func->body = parse_block(parser);
	return func;
}

struct module *parse(struct stream *stream)
{
	struct parser parser = {
		.stream = stream,
		.has_lookahead = false,
	};

	struct module *mod = module__new();
	struct token token;

	while (parser_next(&parser, &token)) {
		if (token.type == TOKEN_EOF) {
			break;
		}

		if (token_is_ident(&token, "fn")) {
			struct function_decl *func = parse_function(&parser);
			module__add_function(mod, func);
			continue;
		}

		parse_error(&parser, &token, "expected top-level declaration");
	}

	return mod;
}

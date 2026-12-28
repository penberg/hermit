#include "hc.h"

#include <stdbool.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

enum token_type {
	TOKEN_IDENT,
	TOKEN_STRING,
	TOKEN_INTEGER,
	TOKEN_OP,
	TOKEN_EOF,
};

struct token {
	enum token_type type;
	int line;
	int column;
	char value[MAX_STRING_LEN];
};

/*
 * The checker and the backend walk an expression recursively, so a tree
 * deeper than this would overflow the compiler's stack.
 */
#define MAX_EXPR_DEPTH 256
#define MAX_NESTING 128

struct parser {
	struct stream *stream;
	int nr_lookahead;
	struct token lookahead[2];
	/* How many expressions and blocks enclose the one being parsed. */
	/* 1 after the token `C`, 2 after `C` `.`, else 0. */
	int c_member_state;
	int expr_nesting;
	int block_nesting;
	bool import_c;
	bool import_unsafe;
	bool has_c_headers;
	bool is_prelude;
	bool no_struct_literal;
	/* True while parsing any contract (`requires`, `ensures`, `invariant`). */
	bool in_contract;
	/* True while parsing an `ensures` clause, where `old(expr)` is allowed. */
	bool in_ensures;
	/* True while parsing the argument of `old(...)`, forbidding nested `old`. */
	bool in_old;
	/* Number of `while` bodies enclosing the current point in a function. */
	int loop_depth;
	/* Whether the function being parsed declares a return type, which
	 * decides whether its `return` statements take an expression. */
	bool fn_returns_value;
	/* Enclosing struct/enum identity name for `Self`, or NULL outside one. */
	const char *self_type;
	/* True while parsing an `interface` declaration, where `Self` stays symbolic. */
	bool in_interface;
};

static void parse_error(struct parser *parser, struct token *token, const char *msg)
{
	int line = token ? token->line : parser->stream->line;
	int column = token ? token->column : parser->stream->column;
	error("%s:%d:%d: error: %s", parser->stream->path, line, column, msg);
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
	return ch == '(' || ch == ')' || ch == '{' || ch == '}' ||
	       ch == '[' || ch == ']' ||
	       ch == ',' || ch == ';' || ch == '=' || ch == ':' || ch == '>' ||
	       ch == '<' || ch == '.' || ch == '^' || ch == '~';
}

static bool is_digit(int ch)
{
	return ch >= '0' && ch <= '9';
}

static bool is_hex_digit(int ch)
{
	return (ch >= '0' && ch <= '9') ||
	       (ch >= 'a' && ch <= 'f') ||
	       (ch >= 'A' && ch <= 'F');
}

static bool is_octal_digit(int ch)
{
	return ch >= '0' && ch <= '7';
}

static bool is_binary_digit(int ch)
{
	return ch == '0' || ch == '1';
}

static bool lex_integer_token(struct parser *parser, struct token *token, int first_ch)
{
	int i = 0;
	int ch;

	token->value[i++] = (char)first_ch;

	/* Handle 0x / 0o / 0b (lowercase only). */
	if (first_ch == '0') {
		int next = stream__getc(parser->stream);
		if (next == 'x' || next == 'o' || next == 'b') {
			char base_prefix = (char)next;
			token->value[i++] = (char)next;

			bool saw_digit = false;
			while ((ch = stream__getc(parser->stream)) != EOF) {
				bool valid = false;
				if (ch == '_') {
					valid = true;
				} else if (base_prefix == 'x') {
					valid = is_hex_digit(ch);
				} else if (base_prefix == 'o') {
					valid = is_octal_digit(ch);
				} else if (base_prefix == 'b') {
					valid = is_binary_digit(ch);
				}

				if (!valid) {
					stream__ungetc(parser->stream, ch);
					break;
				}

				if (ch != '_') {
					saw_digit = true;
				}
				if (i >= MAX_STRING_LEN - 1) {
					parse_error(parser, token, "integer literal is too long");
				}
				token->value[i++] = (char)ch;
			}

			token->value[i] = '\0';
			if (!saw_digit) {
				parse_error(parser, token, "invalid integer literal");
			}
			token->type = TOKEN_INTEGER;
			return true;
		}

		if (next == 'X' || next == 'O' || next == 'B') {
			parse_error(parser, token, "uppercase base prefixes are not supported");
		}

		if (next != EOF) {
			stream__ungetc(parser->stream, next);
		}
	}

	/* Decimal literal. */
	while ((ch = stream__getc(parser->stream)) != EOF && (is_digit(ch) || ch == '_')) {
		if (i >= MAX_STRING_LEN - 1) {
			parse_error(parser, token, "integer literal is too long");
		}
		token->value[i++] = (char)ch;
	}
	if (ch != EOF) {
		stream__ungetc(parser->stream, ch);
	}

	token->value[i] = '\0';
	token->type = TOKEN_INTEGER;
	return true;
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
					parse_error(parser, token, "unknown escape in string literal");
				}
			}
			if (i >= MAX_STRING_LEN - 1) {
				parse_error(parser, token, "string literal is too long");
			}
			token->value[i++] = (char)ch;
		}
		if (ch != '"') {
			parse_error(parser, token, "unterminated string literal");
		}
		token->value[i] = '\0';
		token->type = TOKEN_STRING;
		return true;
	}

	if (ch == '\'') {
		/* A byte literal is an integer literal with the byte's value. */
		int value = stream__getc(parser->stream);
		if (value == '\\') {
			int next = stream__getc(parser->stream);
			switch (next) {
			case 'n':
				value = '\n';
				break;
			case 't':
				value = '\t';
				break;
			case 'r':
				value = '\r';
				break;
			case '0':
				value = 0;
				break;
			case '\\':
			case '\'':
			case '"':
				value = next;
				break;
			default:
				parse_error(parser, token, "unknown escape in byte literal");
			}
		} else if (value == '\'' || value == '\n' || value == EOF) {
			parse_error(parser, token, "empty byte literal");
		}
		if (stream__getc(parser->stream) != '\'') {
			parse_error(parser, token, "unterminated byte literal");
		}
		snprintf(token->value, sizeof(token->value), "%d", value & 0xff);
		token->type = TOKEN_INTEGER;
		return true;
	}

	if (ch == '!' || ch == '=' || ch == '<' || ch == '>') {
		int next = stream__getc(parser->stream);
		token->type = TOKEN_OP;
		token->value[0] = (char)ch;
		if (next == '=') {
			token->value[1] = '=';
			token->value[2] = '\0';
		} else if (ch == '=' && next == '>') {
			token->value[1] = '>';
			token->value[2] = '\0';
		} else if ((ch == '<' || ch == '>') && next == ch) {
			token->value[1] = (char)next;
			token->value[2] = '\0';
		} else {
			token->value[1] = '\0';
			if (next != EOF) {
				stream__ungetc(parser->stream, next);
			}
		}
		return true;
	}

	if (ch == '+' || ch == '-' || ch == '*' || ch == '%') {
		token->type = TOKEN_OP;
		token->value[0] = (char)ch;
		token->value[1] = '\0';
		return true;
	}

	if (ch == '&' || ch == '|') {
		int next = stream__getc(parser->stream);
		if (next == ch) {
			token->type = TOKEN_OP;
			token->value[0] = (char)ch;
			token->value[1] = (char)next;
			token->value[2] = '\0';
			return true;
		}

		if (next != EOF) {
			stream__ungetc(parser->stream, next);
		}
		token->type = TOKEN_OP;
		token->value[0] = (char)ch;
		token->value[1] = '\0';
		return true;
	}

	if (ch == '.') {
		int next = stream__getc(parser->stream);
		token->type = TOKEN_OP;
		token->value[0] = '.';
		if (next == '.') {
			token->value[1] = '.';
			token->value[2] = '\0';
		} else {
			token->value[1] = '\0';
			if (next != EOF) {
				stream__ungetc(parser->stream, next);
			}
		}
		return true;
	}

	if (is_op_char(ch)) {
		token->type = TOKEN_OP;
		token->value[0] = (char)ch;
		token->value[1] = '\0';
		return true;
	}

	if (is_digit(ch)) {
		return lex_integer_token(parser, token, ch);
	}

	if (is_ident_start(ch)) {
		int i = 0;
		token->value[i++] = (char)ch;
		while ((ch = stream__getc(parser->stream)) != EOF && is_ident_continue(ch)) {
			if (i >= MAX_IDENT_LEN - 1) {
				/* Cutting the name short would make two long names
				 * with a common prefix the same identifier. */
				parse_error(parser, token, "identifier is too long");
			}
			token->value[i++] = (char)ch;
		}
		token->value[i] = '\0';
		if (strstr(token->value, "__") && parser->c_member_state != 2) {
			/* Generated names are built with `__`: `hm__Type__method`,
			 * `name__lN`. A name after `C.` is looked up in the C
			 * headers and may be spelled any way C allows. */
			parse_error(parser, token,
			            "an identifier may not contain '__'; such names are reserved for generated code");
		}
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

static bool parser_next(struct parser *parser, struct token *out);

static bool is_reserved_ident(const char *name)
{
	return strcmp(name, "fn") == 0 ||
	       strcmp(name, "import") == 0 ||
	       strcmp(name, "export") == 0 ||
	       strcmp(name, "unsafe") == 0 ||
	       strcmp(name, "if") == 0 ||
	       strcmp(name, "else") == 0 ||
	       strcmp(name, "while") == 0 ||
	       strcmp(name, "break") == 0 ||
	       strcmp(name, "continue") == 0 ||
	       strcmp(name, "let") == 0 ||
	       strcmp(name, "var") == 0 ||
	       strcmp(name, "const") == 0 ||
	       strcmp(name, "return") == 0 ||
	       strcmp(name, "struct") == 0 ||
	       strcmp(name, "enum") == 0 ||
	       strcmp(name, "match") == 0 ||
	       strcmp(name, "effect") == 0 ||
	       strcmp(name, "interface") == 0 ||
	       strcmp(name, "uses") == 0 ||
	       strcmp(name, "with") == 0 ||
	       strcmp(name, "requires") == 0 ||
	       strcmp(name, "ensures") == 0 ||
	       strcmp(name, "invariant") == 0 ||
	       strcmp(name, "as") == 0 ||
	       strcmp(name, "true") == 0 ||
	       strcmp(name, "false") == 0 ||
	       strcmp(name, "Self") == 0;
}

static bool token_to_primitive_type(struct token *token, enum primitive_type *out_type)
{
	if (token->type != TOKEN_IDENT) {
		return false;
	}

	if (strcmp(token->value, "bool") == 0) {
		*out_type = TYPE_BOOL;
		return true;
	}
	if (strcmp(token->value, "i8") == 0) {
		*out_type = TYPE_I8;
		return true;
	}
	if (strcmp(token->value, "i16") == 0) {
		*out_type = TYPE_I16;
		return true;
	}
	if (strcmp(token->value, "i32") == 0) {
		*out_type = TYPE_I32;
		return true;
	}
	if (strcmp(token->value, "i64") == 0) {
		*out_type = TYPE_I64;
		return true;
	}
	if (strcmp(token->value, "isize") == 0) {
		*out_type = TYPE_ISIZE;
		return true;
	}
	if (strcmp(token->value, "u8") == 0) {
		*out_type = TYPE_U8;
		return true;
	}
	if (strcmp(token->value, "u16") == 0) {
		*out_type = TYPE_U16;
		return true;
	}
	if (strcmp(token->value, "u32") == 0) {
		*out_type = TYPE_U32;
		return true;
	}
	if (strcmp(token->value, "u64") == 0) {
		*out_type = TYPE_U64;
		return true;
	}
	if (strcmp(token->value, "usize") == 0) {
		*out_type = TYPE_USIZE;
		return true;
	}

	return false;
}

static bool token_to_c_abi_type(struct token *token, enum primitive_type *out_type)
{
	if (token->type != TOKEN_IDENT) {
		return false;
	}

	if (strcmp(token->value, "Char") == 0) {
		*out_type = TYPE_C_CHAR;
		return true;
	}
	if (strcmp(token->value, "SChar") == 0) {
		*out_type = TYPE_C_SCHAR;
		return true;
	}
	if (strcmp(token->value, "UChar") == 0) {
		*out_type = TYPE_C_UCHAR;
		return true;
	}
	if (strcmp(token->value, "Short") == 0) {
		*out_type = TYPE_C_SHORT;
		return true;
	}
	if (strcmp(token->value, "UShort") == 0) {
		*out_type = TYPE_C_USHORT;
		return true;
	}
	if (strcmp(token->value, "Int") == 0) {
		*out_type = TYPE_C_INT;
		return true;
	}
	if (strcmp(token->value, "UInt") == 0) {
		*out_type = TYPE_C_UINT;
		return true;
	}
	if (strcmp(token->value, "Long") == 0) {
		*out_type = TYPE_C_LONG;
		return true;
	}
	if (strcmp(token->value, "ULong") == 0) {
		*out_type = TYPE_C_ULONG;
		return true;
	}
	if (strcmp(token->value, "LongLong") == 0) {
		*out_type = TYPE_C_LONGLONG;
		return true;
	}
	if (strcmp(token->value, "ULongLong") == 0) {
		*out_type = TYPE_C_ULONGLONG;
		return true;
	}
	if (strcmp(token->value, "SizeT") == 0) {
		*out_type = TYPE_C_SIZET;
		return true;
	}
	if (strcmp(token->value, "PtrDiffT") == 0) {
		*out_type = TYPE_C_PTRDIFFT;
		return true;
	}
	if (strcmp(token->value, "Float") == 0) {
		*out_type = TYPE_C_FLOAT;
		return true;
	}
	if (strcmp(token->value, "Double") == 0) {
		*out_type = TYPE_C_DOUBLE;
		return true;
	}
	if (strcmp(token->value, "Bool") == 0) {
		*out_type = TYPE_C_BOOL;
		return true;
	}
	if (strcmp(token->value, "Str") == 0) {
		*out_type = TYPE_C_STR;
		return true;
	}

	return false;
}

static bool parser_peek(struct parser *parser, struct token *out);
static void parser_unget(struct parser *parser, struct token *token);
static struct type_ref parse_type_annotation(struct parser *parser);

/*
 * `<A, B<C>>` after the name of a generic type. The name of the
 * instantiation is the base name with the arguments, without spaces.
 */
static void parse_type_args(struct parser *parser, struct token *base, struct type_ref *out)
{
	char name[MAX_TYPE_NAME];
	size_t len = (size_t)snprintf(name, sizeof(name), "%s<", base->value);

	while (1) {
		struct type_ref arg = parse_type_annotation(parser);
		const char *arg_name = type_ref__name(&arg);
		struct token sep;
		if (!parser_next(parser, &sep)) {
			parse_error(parser, NULL, "expected ',' or '>' in type arguments");
		}
		bool more = token_is_op(&sep, ",");
		bool close = token_is_op(&sep, ">") || token_is_op(&sep, ">=") ||
		             token_is_op(&sep, ">>");
		if (!more && !close) {
			parse_error(parser, &sep, "expected ',' or '>' in type arguments");
		}
		if (len + strlen(arg_name) + 2 > sizeof(name)) {
			parse_error(parser, base, "type arguments nest too deeply");
		}
		len += (size_t)snprintf(name + len, sizeof(name) - len, "%s%s", arg_name,
		                        more ? "," : ">");
		if (!close) {
			continue;
		}
		if (token_is_op(&sep, ">=")) {
			/* In `let x: Option<i32>= e` the `>` closes the type
			 * arguments and the `=` belongs to the declaration. */
			struct token eq = sep;
			strcpy(eq.value, "=");
			eq.column++;
			parser_unget(parser, &eq);
		} else if (token_is_op(&sep, ">>")) {
			/* In `Option<Option<i32>>` the first `>` closes the inner
			 * type arguments and the second belongs to the outer ones. */
			struct token gt = sep;
			strcpy(gt.value, ">");
			gt.column++;
			parser_unget(parser, &gt);
		}
		break;
	}
	out->primitive = TYPE_STRUCT;
	snprintf(out->struct_name, sizeof(out->struct_name), "%s", name);
}

static bool is_builtin_region_name(const char *name)
{
	return strcmp(name, "Region") == 0 || strcmp(name, "Static") == 0;
}

/*
 * `<T, U: Free, R: Region>` after the name of a struct, an enum, a function,
 * or a method (region parameters only). A type parameter without a bound
 * accepts a type of any universe.
 */
static int parse_type_params(struct parser *parser, struct type_param *out)
{
	struct token peek;
	int n = 0;
	if (!parser_peek(parser, &peek) || !token_is_op(&peek, "<")) {
		return 0;
	}
	parser_next(parser, &peek);

	while (1) {
		struct token name;
		enum primitive_type prim;
		if (!parser_next(parser, &name)) {
			parse_error(parser, NULL, "expected type parameter name");
		}
		if (n > 0 && token_is_op(&name, ">")) {
			break;
		}
		if (name.type != TOKEN_IDENT || is_reserved_ident(name.value)) {
			parse_error(parser, &name, "expected type parameter name");
		}
		if (token_to_primitive_type(&name, &prim) || strcmp(name.value, "C") == 0 ||
		    is_builtin_region_name(name.value)) {
			parse_error(parser, &name, "a type parameter cannot have the name of a built-in type");
		}
		if (n >= MAX_TYPE_PARAMS) {
			parse_error(parser, &name, "too many type parameters");
		}
		for (int i = 0; i < n; i++) {
			if (strcmp(out[i].name, name.value) == 0) {
				parse_error(parser, &name, "duplicate type parameter name");
			}
		}
		struct type_param *p = &out[n++];
		memset(p, 0, sizeof(*p));
		strcpy(p->name, name.value);
		p->bound = UNIV_LINEAR;
		p->line = name.line;
		p->column = name.column;

		struct token sep;
		if (!parser_next(parser, &sep)) {
			parse_error(parser, NULL, "expected ',' or '>' in type parameters");
		}
		if (token_is_op(&sep, ":")) {
			bool saw_universe = false;
			while (1) {
				struct token bound;
				enum primitive_type bprim;
				if (!parser_next(parser, &bound) || bound.type != TOKEN_IDENT ||
				    is_reserved_ident(bound.value)) {
					parse_error(parser, &bound,
					            "expected 'Free', 'Region', or interface name in bound");
				}
				if (token_to_primitive_type(&bound, &bprim) ||
				    strcmp(bound.value, "C") == 0 ||
				    strcmp(bound.value, "Static") == 0) {
					parse_error(parser, &bound,
					            "a built-in type cannot be used as a bound");
				}
				if (strcmp(bound.value, "Region") == 0) {
					if (p->is_region) {
						parse_error(parser, &bound,
						            "duplicate 'Region' bound on parameter");
					}
					if (saw_universe || p->nr_interfaces > 0) {
						parse_error(parser, &bound,
						            "'Region' cannot be combined with universe or interface bounds");
					}
					p->is_region = true;
					p->bound = UNIV_FREE;
				} else if (p->is_region) {
					parse_error(parser, &bound,
					            "'Region' cannot be combined with universe or interface bounds");
				} else if (strcmp(bound.value, "Free") == 0) {
					if (saw_universe) {
						parse_error(parser, &bound,
						            "duplicate universe bound on type parameter");
					}
					p->bound = UNIV_FREE;
					saw_universe = true;
				} else if (strcmp(bound.value, "Linear") == 0) {
					parse_error(parser, &bound,
					            "a type parameter without a bound already accepts a Linear type; remove ': Linear'");
				} else {
					for (int i = 0; i < p->nr_interfaces; i++) {
						if (strcmp(p->interfaces[i], bound.value) == 0) {
							parse_error(parser, &bound,
							            "duplicate interface bound on type parameter");
						}
					}
					if (p->nr_interfaces >= MAX_INTERFACE_BOUNDS) {
						parse_error(parser, &bound,
						            "too many interface bounds on type parameter");
					}
					strcpy(p->interfaces[p->nr_interfaces], bound.value);
					p->interface_lines[p->nr_interfaces] = bound.line;
					p->interface_columns[p->nr_interfaces] = bound.column;
					p->nr_interfaces++;
				}
				if (!parser_next(parser, &sep)) {
					parse_error(parser, NULL,
					            "expected '+', ',', or '>' in type parameters");
				}
				if (!token_is_op(&sep, "+")) {
					break;
				}
			}
		}
		if (token_is_op(&sep, ">")) {
			break;
		}
		if (!token_is_op(&sep, ",")) {
			parse_error(parser, &sep, "expected ',' or '>' in type parameters");
		}
	}
	return n;
}

/*
 * The name of a generic type applied to its own parameters, `Pair<A,B>`,
 * which is the type of `self` inside it.
 */
static void identity_name(struct parser *parser, struct token *at, char *out, size_t size,
                          const char *base, const struct type_param *params, int n)
{
	if (!type_name__identity(out, size, base, params, n)) {
		char msg[256];
		snprintf(msg, sizeof(msg),
		         "the type parameter names of '%s' are too long: with its name they may take %d characters",
		         base, (int)size - 1);
		parse_error(parser, at, msg);
	}
}

static struct expression *parse_expression(struct parser *parser);

static struct type_ref parse_type(struct parser *parser, bool allow_args)
{
	struct token token;
	struct type_ref out = {0};
	enum primitive_type prim = TYPE_U64;

	if (!parser_next(parser, &token)) {
		parse_error(parser, NULL, "expected type annotation");
	}
	if (token_is_op(&token, "[")) {
		struct type_ref elem = parse_type_annotation(parser);
		struct token semi;
		if (!parser_next(parser, &semi) || !token_is_op(&semi, ";")) {
			parse_error(parser, &semi, "expected ';' after array element type");
		}
		bool saved_no_struct_literal = parser->no_struct_literal;
		parser->no_struct_literal = false;
		struct expression *len_expr = parse_expression(parser);
		parser->no_struct_literal = saved_no_struct_literal;
		if (!len_expr) {
			parse_error(parser, NULL, "expected array length expression");
		}
		struct token close;
		if (!parser_next(parser, &close) || !token_is_op(&close, "]")) {
			parse_error(parser, &close, "expected ']' after array length");
		}
		out.primitive = TYPE_STRUCT;
		const char *elem_name = type_ref__name(&elem);
		int n;
		if (len_expr->type == EXPR_INTEGER) {
			unsigned long long len_val = len_expr->integer_expression.value;
			expression__delete(len_expr);
			n = snprintf(out.struct_name, sizeof(out.struct_name),
			             "[%s;%llu]", elem_name, len_val);
		} else {
			int id = array_len_expr__register(len_expr, parser->stream->path,
			                                  parser->import_c, parser->import_unsafe);
			n = snprintf(out.struct_name, sizeof(out.struct_name),
			             "[%s;#%d]", elem_name, id);
		}
		if (n < 0 || (size_t)n >= sizeof(out.struct_name)) {
			parse_error(parser, &token, "array type name is too long");
		}
		return out;
	}
	if (token_to_primitive_type(&token, &prim)) {
		out.primitive = prim;
		return out;
	}
	if (token.type == TOKEN_IDENT && strcmp(token.value, "C") == 0) {
		struct token dot;
		struct token name;
		if (!parser_next(parser, &dot)) {
			parse_error(parser, NULL, "expected '.' after 'C'");
		}
		if (!token_is_op(&dot, ".")) {
			parse_error(parser, &dot, "expected '.' after 'C'");
		}
		if (!parser->import_c) {
			parse_error(parser, &token, "C ABI types require 'import C'");
		}
		if (!parser_next(parser, &name)) {
			parse_error(parser, NULL, "expected C ABI type name");
		}
		if (token_to_c_abi_type(&name, &prim)) {
			out.primitive = prim;
			return out;
		}
		if (parser->has_c_headers && name.type == TOKEN_IDENT && !is_reserved_ident(name.value)) {
			out.primitive = TYPE_STRUCT;
			snprintf(out.struct_name, sizeof(out.struct_name), "C.%.*s",
			         MAX_IDENT_LEN - 1, name.value);
			return out;
		}
		parse_error(parser, &name, "unknown C ABI type");
	}
	if (token.type == TOKEN_IDENT && strcmp(token.value, "Self") == 0) {
		struct token open;
		if (parser_peek(parser, &open) && token_is_op(&open, "<")) {
			parse_error(parser, &open, "'Self' takes no type arguments");
		}
		if (parser->in_interface) {
			out.primitive = TYPE_STRUCT;
			snprintf(out.struct_name, sizeof(out.struct_name), "Self");
			return out;
		}
		if (parser->self_type && parser->self_type[0]) {
			out.primitive = TYPE_STRUCT;
			snprintf(out.struct_name, sizeof(out.struct_name), "%s", parser->self_type);
			return out;
		}
		parse_error(parser, &token, "'Self' can only be used inside a struct, enum, or interface");
	}
	if (token.type == TOKEN_IDENT && !is_reserved_ident(token.value)) {
		struct token open;
		if (allow_args && parser_peek(parser, &open) && token_is_op(&open, "<")) {
			parser_next(parser, &open);
			parse_type_args(parser, &token, &out);
			return out;
		}
		out.primitive = TYPE_STRUCT;
		strncpy(out.struct_name, token.value, MAX_IDENT_LEN - 1);
		out.struct_name[MAX_IDENT_LEN - 1] = '\0';
		return out;
	}
	parse_error(parser, &token, "expected type annotation");
	return out;
}

static struct type_ref parse_type_annotation(struct parser *parser)
{
	return parse_type(parser, true);
}

/* Lex one token, tracking `C` `.` so the lexer knows when a C name follows. */
static bool lex_token(struct parser *parser, struct token *out)
{
	if (!lex_next_token(parser, out)) {
		return false;
	}
	if (out->type == TOKEN_IDENT && strcmp(out->value, "C") == 0) {
		parser->c_member_state = 1;
	} else if (parser->c_member_state == 1 && token_is_op(out, ".")) {
		parser->c_member_state = 2;
	} else {
		parser->c_member_state = 0;
	}
	return true;
}

static bool parser_next(struct parser *parser, struct token *out)
{
	if (parser->nr_lookahead > 0) {
		*out = parser->lookahead[--parser->nr_lookahead];
		return true;
	}
	return lex_token(parser, out);
}

static bool parser_peek(struct parser *parser, struct token *out)
{
	if (parser->nr_lookahead == 0) {
		if (!lex_token(parser, &parser->lookahead[0])) {
			return false;
		}
		parser->nr_lookahead = 1;
	}
	*out = parser->lookahead[parser->nr_lookahead - 1];
	return true;
}

static void parser_unget(struct parser *parser, struct token *token)
{
	if (parser->nr_lookahead >= 2) {
		error("internal error: parser lookahead overflow");
	}
	parser->lookahead[parser->nr_lookahead++] = *token;
}

static int integer_digit_value(char ch)
{
	if (ch >= '0' && ch <= '9') {
		return ch - '0';
	}
	if (ch >= 'a' && ch <= 'f') {
		return ch - 'a' + 10;
	}
	if (ch >= 'A' && ch <= 'F') {
		return ch - 'A' + 10;
	}
	return -1;
}

static bool parse_integer_literal_value(const char *literal, unsigned long long *out_value)
{
	int base = 10;
	int i = 0;
	unsigned long long value = 0;
	bool saw_digit = false;
	bool prev_was_digit = false;

	if (literal[0] == '0' && literal[1] != '\0') {
		if (literal[1] == 'x') {
			base = 16;
			i = 2;
		} else if (literal[1] == 'o') {
			base = 8;
			i = 2;
		} else if (literal[1] == 'b') {
			base = 2;
			i = 2;
		}
	}

	for (; literal[i] != '\0'; i++) {
		char ch = literal[i];

		if (ch == '_') {
			/* Allow separators only between digits. */
			if (!prev_was_digit) {
				return false;
			}
			prev_was_digit = false;
			continue;
		}

		int digit = integer_digit_value(ch);
		if (digit < 0 || digit >= base) {
			return false;
		}

		if (value > (ULLONG_MAX - (unsigned long long)digit) / (unsigned long long)base) {
			return false;
		}

		value = value * (unsigned long long)base + (unsigned long long)digit;
		saw_digit = true;
		prev_was_digit = true;
	}

	if (!saw_digit || !prev_was_digit) {
		return false;
	}

	*out_value = value;
	return true;
}

static struct expression *parse_expression(struct parser *parser);
static struct statement *parse_block(struct parser *parser);

/*
 * Parses a brace-delimited field initializer list, having already consumed
 * the leading '{'. Stops after consuming the matching '}'. Returns the
 * number of field initializers written into `out`.
 */
static int parse_field_init_list(struct parser *parser, struct field_init *out, int max_fields)
{
	struct token token;
	if (!parser_peek(parser, &token)) {
		parse_error(parser, NULL, "expected field initializer or '}'");
	}
	if (token_is_op(&token, "}")) {
		parser_next(parser, &token);
		return 0;
	}

	int n = 0;
	while (1) {
		struct token name;
		if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
			parse_error(parser, &name, "expected field name");
		}
		if (is_reserved_ident(name.value)) {
			parse_error(parser, &name, "invalid field name");
		}

		struct token colon;
		if (!parser_next(parser, &colon)) {
			parse_error(parser, NULL, "expected ':' after field name");
		}
		if (!token_is_op(&colon, ":")) {
			parse_error(parser, &colon, "expected ':' after field name");
		}

		if (n >= max_fields) {
			parse_error(parser, &name, "too many fields in initializer list");
		}
		for (int i = 0; i < n; i++) {
			if (strcmp(out[i].name, name.value) == 0) {
				parse_error(parser, &name, "duplicate field in initializer list");
			}
		}

		bool saved_no_struct_literal = parser->no_struct_literal;
		parser->no_struct_literal = false;
		struct expression *value = parse_expression(parser);
		parser->no_struct_literal = saved_no_struct_literal;
		if (!value) {
			parse_error(parser, NULL, "expected field initializer expression");
		}

		strncpy(out[n].name, name.value, MAX_IDENT_LEN - 1);
		out[n].name[MAX_IDENT_LEN - 1] = '\0';
		out[n].value = value;
		n++;

		struct token sep;
		if (!parser_next(parser, &sep)) {
			parse_error(parser, NULL, "expected ',' or '}'");
		}
		if (token_is_op(&sep, "}")) {
			return n;
		}
		if (!token_is_op(&sep, ",")) {
			parse_error(parser, &sep, "expected ',' or '}'");
		}

		struct token maybe_close;
		if (!parser_peek(parser, &maybe_close)) {
			parse_error(parser, NULL, "expected field name or '}'");
		}
		if (token_is_op(&maybe_close, "}")) {
			parser_next(parser, &maybe_close);
			return n;
		}
	}
}

static struct expression *parse_struct_literal(struct parser *parser,
                                               const struct token *name_tok)
{
	struct expression *expr = expression__new();
	expr->type = EXPR_STRUCT_LITERAL;
	expr->line = name_tok->line;
	expr->column = name_tok->column;
	strncpy(expr->struct_literal_expression.type_name, name_tok->value, MAX_IDENT_LEN - 1);
	expr->struct_literal_expression.type_name[MAX_IDENT_LEN - 1] = '\0';
	expr->struct_literal_expression.nr_fields = parse_field_init_list(
		parser, expr->struct_literal_expression.fields, MAX_FIELDS);
	return expr;
}

static struct expression *parse_primary(struct parser *parser)
{
	struct token token;
	if (!parser_next(parser, &token)) {
		return NULL;
	}

	if (token.type == TOKEN_IDENT) {
		if (strcmp(token.value, "true") == 0 || strcmp(token.value, "false") == 0) {
			struct expression *expr = expression__new();
			expr->type = EXPR_BOOL;
			expr->line = token.line;
			expr->column = token.column;
			expr->bool_expression.value = strcmp(token.value, "true") == 0;
			return expr;
		}
		if (is_reserved_ident(token.value)) {
			parse_error(parser, &token, "expected expression");
		}

		if (parser->in_contract && strcmp(token.value, "old") == 0) {
			struct token maybe_paren;
			if (parser_peek(parser, &maybe_paren) && token_is_op(&maybe_paren, "(")) {
				if (!parser->in_ensures) {
					parse_error(parser, &token, "'old()' is only allowed inside 'ensures' clauses");
				}
				parser_next(parser, &maybe_paren);
				if (parser->in_old) {
					parse_error(parser, &token, "nested 'old()' is not allowed");
				}
				bool saved_in_old = parser->in_old;
				bool saved_no_struct_literal = parser->no_struct_literal;
				parser->in_old = true;
				parser->no_struct_literal = false;
				struct expression *inner = parse_expression(parser);
				parser->in_old = saved_in_old;
				parser->no_struct_literal = saved_no_struct_literal;
				if (!inner) {
					parse_error(parser, &token, "expected expression inside 'old()'");
				}
				struct token close;
				if (!parser_next(parser, &close) || !token_is_op(&close, ")")) {
					parse_error(parser, &close, "'old()' takes exactly one argument");
				}
				struct expression *expr = expression__new();
				expr->type = EXPR_OLD;
				expr->line = token.line;
				expr->column = token.column;
				expr->old_expression.operand = inner;
				return expr;
			}
		}

		if (!parser->no_struct_literal) {
			struct token maybe_brace;
			if (parser_peek(parser, &maybe_brace) && token_is_op(&maybe_brace, "{")) {
				parser_next(parser, &maybe_brace);
				return parse_struct_literal(parser, &token);
			}
		}

		struct expression *expr = expression__new();
		expr->type = EXPR_IDENT;
		expr->line = token.line;
		expr->column = token.column;
		strncpy(expr->ident_expression.name, token.value, MAX_IDENT_LEN - 1);
		expr->ident_expression.name[MAX_IDENT_LEN - 1] = '\0';
		return expr;
	}

	if (token.type == TOKEN_STRING) {
		struct expression *expr = expression__new();
		expr->type = EXPR_STRING;
		expr->line = token.line;
		expr->column = token.column;
		strncpy(expr->string_expression.value, token.value, MAX_STRING_LEN - 1);
		expr->string_expression.value[MAX_STRING_LEN - 1] = '\0';
		return expr;
	}

	if (token.type == TOKEN_INTEGER) {
		unsigned long long value = 0;
		if (!parse_integer_literal_value(token.value, &value)) {
			parse_error(parser, &token, "invalid integer literal");
		}

		struct expression *expr = expression__new();
		expr->type = EXPR_INTEGER;
		expr->line = token.line;
		expr->column = token.column;
		expr->integer_expression.value = value;
		return expr;
	}

	if (token_is_op(&token, "[")) {
		struct token maybe_close;
		if (!parser_peek(parser, &maybe_close)) {
			parse_error(parser, NULL, "expected array element or ']'");
		}
		if (token_is_op(&maybe_close, "]")) {
			parse_error(parser, &token, "empty array literal; array length must be at least 1");
		}

		bool saved_no_struct_literal = parser->no_struct_literal;
		parser->no_struct_literal = false;
		struct expression *first = parse_expression(parser);
		if (!first) {
			parser->no_struct_literal = saved_no_struct_literal;
			parse_error(parser, NULL, "expected array element expression");
		}

		struct expression *expr = expression__new();
		expr->type = EXPR_ARRAY_LITERAL;
		expr->line = token.line;
		expr->column = token.column;

		struct token sep;
		if (!parser_next(parser, &sep)) {
			parser->no_struct_literal = saved_no_struct_literal;
			parse_error(parser, NULL, "expected ',', ';', or ']' in array literal");
		}
		if (token_is_op(&sep, ";")) {
			struct expression *len_expr = parse_expression(parser);
			parser->no_struct_literal = saved_no_struct_literal;
			if (!len_expr) {
				parse_error(parser, NULL, "expected array length expression after ';'");
			}
			struct token close;
			if (!parser_next(parser, &close) || !token_is_op(&close, "]")) {
				parse_error(parser, &close, "expected ']' after array repeat length");
			}
			expr->array_literal_expression.is_repeat = true;
			expr->array_literal_expression.repeat_value = first;
			expr->array_literal_expression.repeat_len_expr = len_expr;
			return expr;
		}

		int cap = 4;
		struct expression **elems = malloc(sizeof(*elems) * cap);
		if (!elems) {
			error("out of memory");
		}
		int nr = 0;
		elems[nr++] = first;

		if (!token_is_op(&sep, "]")) {
			if (!token_is_op(&sep, ",")) {
				parser->no_struct_literal = saved_no_struct_literal;
				parse_error(parser, &sep, "expected ',', ';', or ']' in array literal");
			}
			while (1) {
				struct token peek;
				if (!parser_peek(parser, &peek)) {
					parser->no_struct_literal = saved_no_struct_literal;
					parse_error(parser, NULL, "expected array element or ']'");
				}
				if (token_is_op(&peek, "]")) {
					parser_next(parser, &peek);
					break;
				}
				struct expression *elem = parse_expression(parser);
				if (!elem) {
					parser->no_struct_literal = saved_no_struct_literal;
					parse_error(parser, NULL, "expected array element expression");
				}
				if (nr >= cap) {
					cap *= 2;
					elems = realloc(elems, sizeof(*elems) * cap);
					if (!elems) {
						error("out of memory");
					}
				}
				elems[nr++] = elem;

				struct token next;
				if (!parser_next(parser, &next)) {
					parser->no_struct_literal = saved_no_struct_literal;
					parse_error(parser, NULL, "expected ',' or ']' in array literal");
				}
				if (token_is_op(&next, "]")) {
					break;
				}
				if (!token_is_op(&next, ",")) {
					parser->no_struct_literal = saved_no_struct_literal;
					parse_error(parser, &next, "expected ',' or ']' in array literal");
				}
			}
		}
		parser->no_struct_literal = saved_no_struct_literal;
		expr->array_literal_expression.is_repeat = false;
		expr->array_literal_expression.elements = elems;
		expr->array_literal_expression.nr_elements = nr;
		return expr;
	}

	if (token_is_op(&token, "(")) {
		bool saved_no_struct_literal = parser->no_struct_literal;
		parser->no_struct_literal = false;
		struct expression *expr = parse_expression(parser);
		parser->no_struct_literal = saved_no_struct_literal;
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
	expr->line = callee->line;
	expr->column = callee->column;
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

		if (token_is_op(&token, "(")) {
			expr = parse_call(parser, expr);
			continue;
		}

		if (token_is_op(&token, "[")) {
			bool saved_no_struct_literal = parser->no_struct_literal;
			parser->no_struct_literal = false;
			struct expression *idx = parse_expression(parser);
			parser->no_struct_literal = saved_no_struct_literal;
			if (!idx) {
				parse_error(parser, NULL, "expected index expression");
			}
			struct token close;
			if (!parser_next(parser, &close) || !token_is_op(&close, "]")) {
				parse_error(parser, &close, "expected ']' after index expression");
			}
			struct expression *index_expr = expression__new();
			index_expr->type = EXPR_INDEX;
			index_expr->line = expr->line;
			index_expr->column = expr->column;
			index_expr->index_expression.object = expr;
			index_expr->index_expression.index = idx;
			expr = index_expr;
			continue;
		}

		if (token_is_op(&token, ".")) {
			struct token name;
			if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
				parse_error(parser, &name, "expected field name after '.'");
			}
			if (is_reserved_ident(name.value)) {
				parse_error(parser, &name, "invalid field name");
			}

			/*
			 * Enum constructor with payload: Ident . Variant { ... }
			 * Disambiguated from field access by the trailing '{'.
			 */
			if (!parser->no_struct_literal && expr->type == EXPR_IDENT) {
				struct token maybe_brace;
				if (parser_peek(parser, &maybe_brace) && token_is_op(&maybe_brace, "{")) {
					parser_next(parser, &maybe_brace);
					struct expression *ctor = expression__new();
					ctor->type = EXPR_ENUM_CONSTRUCTOR;
					ctor->line = expr->line;
					ctor->column = expr->column;
					strncpy(ctor->enum_constructor_expression.enum_name,
					        expr->ident_expression.name, MAX_IDENT_LEN - 1);
					ctor->enum_constructor_expression.enum_name[MAX_IDENT_LEN - 1] = '\0';
					strncpy(ctor->enum_constructor_expression.variant_name,
					        name.value, MAX_IDENT_LEN - 1);
					ctor->enum_constructor_expression.variant_name[MAX_IDENT_LEN - 1] = '\0';
					expression__delete(expr);
					ctor->enum_constructor_expression.nr_fields = parse_field_init_list(
						parser, ctor->enum_constructor_expression.fields, MAX_FIELDS);
					expr = ctor;
					continue;
				}
			}

			struct expression *access = expression__new();
			access->type = EXPR_FIELD_ACCESS;
			access->line = expr->line;
			access->column = expr->column;
			access->field_access_expression.object = expr;
			strncpy(access->field_access_expression.field_name, name.value, MAX_IDENT_LEN - 1);
			access->field_access_expression.field_name[MAX_IDENT_LEN - 1] = '\0';
			expr = access;
			continue;
		}

		parser_unget(parser, &token);
		break;
	}

	return expr;
}

static struct expression *parse_unary(struct parser *parser)
{
	struct token token;
	if (!parser_next(parser, &token)) {
		parse_error(parser, NULL, "expected expression");
	}

	if (token_is_op(&token, "!") || token_is_op(&token, "+") || token_is_op(&token, "-") ||
	    token_is_op(&token, "~")) {
		struct expression *expr = expression__new();
		expr->type = EXPR_UNARY;
		expr->line = token.line;
		expr->column = token.column;
		strncpy(expr->unary_expression.op, token.value, sizeof(expr->unary_expression.op) - 1);
		expr->unary_expression.op[sizeof(expr->unary_expression.op) - 1] = '\0';
		if (parser->expr_nesting >= MAX_NESTING) {
			parse_error(parser, &token, "expression is nested too deeply");
		}
		parser->expr_nesting++;
		expr->unary_expression.operand = parse_unary(parser);
		parser->expr_nesting--;
		return expr;
	}

	if (token_is_ident(&token, "unsafe")) {
		struct expression *sub = parse_postfix(parser);
		if (!sub || sub->type != EXPR_CALL) {
			parse_error(parser, &token, "'unsafe' must precede a function or method call");
		}
		sub->call_expression.is_unsafe = true;
		sub->line = token.line;
		sub->column = token.column;
		return sub;
	}

	parser_unget(parser, &token);
	return parse_postfix(parser);
}

/*
 * cast-expr ::= unary-expr | cast-expr 'as' type-ref
 *
 * A cast binds tighter than the binary operators and looser than the unary
 * ones, so `a * b as u64` casts `b` and `-x as u8` casts `-x`.
 */
static struct expression *parse_cast(struct parser *parser)
{
	struct expression *operand = parse_unary(parser);

	struct token token;
	while (parser_peek(parser, &token) && token_is_ident(&token, "as")) {
		parser_next(parser, &token);
		struct expression *cast = expression__new();
		cast->type = EXPR_CAST;
		cast->line = token.line;
		cast->column = token.column;
		cast->cast_expression.operand = operand;
		/* A cast converts only to integer types, so a `<` after the
		 * type is a comparison and never opens type arguments. */
		cast->cast_expression.type = parse_type(parser, false);
		operand = cast;
	}

	return operand;
}

static struct expression *parse_multiplicative(struct parser *parser)
{
	struct expression *left = parse_cast(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "*") &&
		    !token_is_op(&token, "/") &&
		    !token_is_op(&token, "%")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_cast(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_additive(struct parser *parser)
{
	struct expression *left = parse_multiplicative(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "+") && !token_is_op(&token, "-")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_multiplicative(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_shift(struct parser *parser)
{
	struct expression *left = parse_additive(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "<<") && !token_is_op(&token, ">>")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_additive(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_bitwise_and(struct parser *parser)
{
	struct expression *left = parse_shift(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "&")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_shift(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_bitwise_xor(struct parser *parser)
{
	struct expression *left = parse_bitwise_and(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "^")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_bitwise_and(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_bitwise_or(struct parser *parser)
{
	struct expression *left = parse_bitwise_xor(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "|")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_bitwise_xor(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_comparison(struct parser *parser)
{
	struct expression *left = parse_bitwise_or(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "==") &&
		    !token_is_op(&token, "!=") &&
		    !token_is_op(&token, "<") &&
		    !token_is_op(&token, "<=") &&
		    !token_is_op(&token, ">") &&
		    !token_is_op(&token, ">=")) {
			parser_unget(parser, &token);
			break;
		}

		if (token_is_op(&token, "<") && left->type == EXPR_IDENT) {
			/* A built-in type is never an operand, so `Pair<i32` can
			 * only be an attempt to write type arguments. */
			struct token arg;
			enum primitive_type prim;
			if (parser_peek(parser, &arg) &&
			    (token_to_primitive_type(&arg, &prim) || token_is_ident(&arg, "C"))) {
				parse_error(parser, &token,
				            "type arguments are not written in an expression; they are inferred from the operands and from the type expected of the expression");
			}
		}

		struct expression *right = parse_bitwise_or(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_logical_and(struct parser *parser)
{
	struct expression *left = parse_comparison(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "&&")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_comparison(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

static struct expression *parse_logical_or(struct parser *parser)
{
	struct expression *left = parse_logical_and(parser);

	while (1) {
		struct token token;
		if (!parser_next(parser, &token)) {
			break;
		}

		if (!token_is_op(&token, "||")) {
			parser_unget(parser, &token);
			break;
		}

		struct expression *right = parse_logical_and(parser);
		struct expression *binary = expression__new();
		binary->type = EXPR_BINARY;
		binary->line = left->line;
		binary->column = left->column;
		strncpy(binary->binary_expression.op, token.value, sizeof(binary->binary_expression.op) - 1);
		binary->binary_expression.op[sizeof(binary->binary_expression.op) - 1] = '\0';
		binary->binary_expression.left = left;
		binary->binary_expression.right = right;
		left = binary;
	}

	return left;
}

/*
 * Whether the tree under `root` is deeper than MAX_EXPR_DEPTH. The walk is
 * iterative, since the tree may be too deep to recurse over: a chain such as
 * `a + a + ...` or `x.f().f()...` is built by a loop, not by recursion.
 */
static bool expression_too_deep(struct expression *root)
{
	struct frame {
		struct expression *expr;
		int depth;
	};
	int cap = 64;
	int n = 0;
	struct frame *stack = malloc(sizeof(*stack) * cap);
	bool too_deep = false;
	if (!stack) {
		error("out of memory");
	}
	stack[n++] = (struct frame){ root, 1 };
	while (n > 0 && !too_deep) {
		struct frame f = stack[--n];
		struct expression *kids[MAX_FIELDS + MAX_ARGS + 1];
		int nr_kids = 0;
		if (!f.expr) {
			continue;
		}
		if (f.depth > MAX_EXPR_DEPTH) {
			too_deep = true;
			break;
		}
		switch (f.expr->type) {
		case EXPR_UNARY:
			kids[nr_kids++] = f.expr->unary_expression.operand;
			break;
		case EXPR_CAST:
			kids[nr_kids++] = f.expr->cast_expression.operand;
			break;
		case EXPR_BINARY:
			kids[nr_kids++] = f.expr->binary_expression.left;
			kids[nr_kids++] = f.expr->binary_expression.right;
			break;
		case EXPR_FIELD_ACCESS:
			kids[nr_kids++] = f.expr->field_access_expression.object;
			break;
		case EXPR_CALL:
			kids[nr_kids++] = f.expr->call_expression.callee;
			for (int i = 0; i < f.expr->call_expression.argc; i++) {
				kids[nr_kids++] = f.expr->call_expression.args[i];
			}
			break;
		case EXPR_STRUCT_LITERAL:
			for (int i = 0; i < f.expr->struct_literal_expression.nr_fields; i++) {
				kids[nr_kids++] = f.expr->struct_literal_expression.fields[i].value;
			}
			break;
		case EXPR_ENUM_CONSTRUCTOR:
			for (int i = 0; i < f.expr->enum_constructor_expression.nr_fields; i++) {
				kids[nr_kids++] = f.expr->enum_constructor_expression.fields[i].value;
			}
			break;
		case EXPR_ARRAY_LITERAL:
			if (f.expr->array_literal_expression.is_repeat) {
				kids[nr_kids++] = f.expr->array_literal_expression.repeat_value;
				kids[nr_kids++] = f.expr->array_literal_expression.repeat_len_expr;
			} else {
				int nr_el = f.expr->array_literal_expression.nr_elements;
				if (n + nr_el > cap) {
					cap = (n + nr_el) * 2;
					stack = realloc(stack, sizeof(*stack) * cap);
					if (!stack) {
						error("out of memory");
					}
				}
				for (int i = 0; i < nr_el; i++) {
					stack[n++] = (struct frame){
						f.expr->array_literal_expression.elements[i],
						f.depth + 1
					};
				}
			}
			break;
		case EXPR_INDEX:
			kids[nr_kids++] = f.expr->index_expression.object;
			kids[nr_kids++] = f.expr->index_expression.index;
			break;
		case EXPR_OLD:
			kids[nr_kids++] = f.expr->old_expression.operand;
			break;
		default:
			break;
		}
		if (n + nr_kids > cap) {
			cap = (n + nr_kids) * 2;
			stack = realloc(stack, sizeof(*stack) * cap);
			if (!stack) {
				error("out of memory");
			}
		}
		for (int i = 0; i < nr_kids; i++) {
			stack[n++] = (struct frame){ kids[i], f.depth + 1 };
		}
	}
	free(stack);
	return too_deep;
}

static struct expression *parse_expression(struct parser *parser)
{
	if (parser->expr_nesting >= MAX_NESTING) {
		parse_error(parser, NULL, "expression is nested too deeply");
	}
	parser->expr_nesting++;
	struct expression *expr = parse_logical_or(parser);
	parser->expr_nesting--;
	if (parser->expr_nesting == 0 && expr && expression_too_deep(expr)) {
		parse_error(parser, NULL, "expression is nested too deeply");
	}
	return expr;
}

/*
 * Parses `<keyword> ident (':' type)? '=' expression` for both `let` and `var`. The two
 * forms share the same body shape; their difference is whether the binding
 * is immutable (`let`, STMT_LET) or mutable (`var`, STMT_VAR).
 */
static struct statement *parse_binding(struct parser *parser, int stmt_type, const char *keyword)
{
	struct statement *stmt = statement__new();
	stmt->type = stmt_type;
	stmt->next = NULL;

	char ident_msg[64];
	snprintf(ident_msg, sizeof(ident_msg), "expected identifier after '%s'", keyword);
	char invalid_msg[64];
	snprintf(invalid_msg, sizeof(invalid_msg), "invalid identifier in %s declaration", keyword);
	char equals_msg[64];
	snprintf(equals_msg, sizeof(equals_msg), "expected '=' in %s declaration", keyword);

	struct token name;
	if (!parser_next(parser, &name)) {
		parse_error(parser, NULL, ident_msg);
	}
	if (name.type != TOKEN_IDENT) {
		parse_error(parser, &name, ident_msg);
	}
	if (is_reserved_ident(name.value)) {
		parse_error(parser, &name, invalid_msg);
	}
	strncpy(stmt->binding_statement.name, name.value, MAX_IDENT_LEN - 1);
	stmt->binding_statement.name[MAX_IDENT_LEN - 1] = '\0';

	struct token colon;
	stmt->binding_statement.has_type = false;
	if (parser_peek(parser, &colon) && token_is_op(&colon, ":")) {
		parser_next(parser, &colon);
		stmt->binding_statement.type = parse_type_annotation(parser);
		stmt->binding_statement.has_type = true;
	}

	struct token equals;
	if (!parser_next(parser, &equals)) {
		parse_error(parser, NULL, equals_msg);
	}
	if (!token_is_op(&equals, "=")) {
		parse_error(parser, &equals, equals_msg);
	}

	stmt->binding_statement.initializer = parse_expression(parser);
	if (!stmt->binding_statement.initializer) {
		parse_error(parser, NULL, "expected initializer expression");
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

static struct statement *parse_return_statement(struct parser *parser)
{
	struct statement *stmt = statement__new();
	stmt->type = STMT_RETURN;
	stmt->next = NULL;

	struct token token;

	if (!parser->fn_returns_value) {
		/*
		 * No value to return. Statements have no terminator, so an
		 * expression after `return` would read as its value; requiring
		 * the `return` to end its block rules that out.
		 */
		stmt->return_statement.expr = NULL;
		if (parser_peek(parser, &token) && token_is_op(&token, ";")) {
			parser_next(parser, &token);
		}
		if (!parser_peek(parser, &token) || !token_is_op(&token, "}")) {
			parse_error(parser, &token,
			            "expected '}' after 'return': a function without a return type returns no value, and 'return' must end its block");
		}
		return stmt;
	}

	if (parser_peek(parser, &token) && token_is_op(&token, "}")) {
		parse_error(parser, &token,
		            "'return' needs a value: the function declares a return type");
	}
	stmt->return_statement.expr = parse_expression(parser);
	if (!stmt->return_statement.expr) {
		parse_error(parser, NULL, "expected expression");
	}

	if (!parser_peek(parser, &token)) {
		return stmt;
	}
	if (token_is_op(&token, ";")) {
		parser_next(parser, &token);
	}

	return stmt;
}

static struct statement *parse_if_statement(struct parser *parser)
{
	struct statement *stmt = statement__new();
	stmt->type = STMT_IF;
	stmt->next = NULL;
	stmt->if_statement.else_body = NULL;

	bool saved_no_struct_literal = parser->no_struct_literal;
	parser->no_struct_literal = true;
	stmt->if_statement.condition = parse_expression(parser);
	parser->no_struct_literal = saved_no_struct_literal;
	if (!stmt->if_statement.condition) {
		parse_error(parser, NULL, "expected if condition");
	}

	stmt->if_statement.then_body = parse_block(parser);

	struct token maybe_else;
	if (!parser_peek(parser, &maybe_else)) {
		return stmt;
	}
	if (token_is_ident(&maybe_else, "else")) {
		parser_next(parser, &maybe_else);

		/*
		 * `else if ...` is shorthand for `else { if ... }`: the else body
		 * becomes a block holding just the nested if statement, so the
		 * checker and the emitter need no separate case for a chain.
		 */
		struct token maybe_if;
		if (parser_peek(parser, &maybe_if) && token_is_ident(&maybe_if, "if")) {
			parser_next(parser, &maybe_if);
			/* Each `else if` nests one statement deeper. */
			if (parser->block_nesting >= MAX_NESTING) {
				parse_error(parser, &maybe_if, "blocks are nested too deeply");
			}
			parser->block_nesting++;
			struct statement *nested = parse_if_statement(parser);
			parser->block_nesting--;
			nested->line = maybe_if.line;
			nested->column = maybe_if.column;
			stmt->if_statement.else_body = nested;
		} else {
			stmt->if_statement.else_body = parse_block(parser);
		}
	}

	return stmt;
}

static struct statement *parse_block(struct parser *parser);

/* while-stmt ::= 'while' expression ('invariant' expression)* block */
static struct statement *parse_while_statement(struct parser *parser)
{
	struct statement *stmt = statement__new();
	stmt->type = STMT_WHILE;
	stmt->next = NULL;

	/* As for `if`, a struct literal's `{` would be taken for the block. */
	bool saved_no_struct_literal = parser->no_struct_literal;
	parser->no_struct_literal = true;
	stmt->while_statement.condition = parse_expression(parser);
	if (!stmt->while_statement.condition) {
		parser->no_struct_literal = saved_no_struct_literal;
		parse_error(parser, NULL, "expected while condition");
	}

	struct token peek;
	while (parser_peek(parser, &peek) && token_is_ident(&peek, "invariant")) {
		parser_next(parser, &peek);
		if (stmt->while_statement.nr_invariants >= MAX_CONTRACTS) {
			parse_error(parser, &peek, "too many 'invariant' clauses on while loop");
		}
		bool saved_in_contract = parser->in_contract;
		parser->in_contract = true;
		struct expression *inv = parse_expression(parser);
		parser->in_contract = saved_in_contract;
		if (!inv) {
			parser->no_struct_literal = saved_no_struct_literal;
			parse_error(parser, &peek, "expected expression after 'invariant'");
		}
		stmt->while_statement.invariants[stmt->while_statement.nr_invariants++] = inv;
	}
	parser->no_struct_literal = saved_no_struct_literal;

	parser->loop_depth++;
	stmt->while_statement.body = parse_block(parser);
	parser->loop_depth--;
	return stmt;
}

/* break-stmt ::= 'break' and continue-stmt ::= 'continue' */
static struct statement *parse_loop_exit(struct parser *parser, struct token *keyword, int stmt_type)
{
	if (parser->loop_depth == 0) {
		parse_error(parser, keyword,
		            stmt_type == STMT_BREAK ? "'break' outside of a loop"
		                                    : "'continue' outside of a loop");
	}
	struct statement *stmt = statement__new();
	stmt->type = stmt_type;
	stmt->next = NULL;

	struct token semi;
	if (parser_peek(parser, &semi) && token_is_op(&semi, ";")) {
		parser_next(parser, &semi);
	}
	return stmt;
}

static struct statement *parse_match_statement(struct parser *parser)
{
	struct statement *stmt = statement__new();
	stmt->type = STMT_MATCH;
	stmt->next = NULL;

	bool saved_no_struct_literal = parser->no_struct_literal;
	parser->no_struct_literal = true;
	stmt->match_statement.subject = parse_expression(parser);
	parser->no_struct_literal = saved_no_struct_literal;
	if (!stmt->match_statement.subject) {
		parse_error(parser, NULL, "expected match subject expression");
	}

	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{' after match subject");
	}

	stmt->match_statement.nr_arms = 0;

	while (1) {
		struct token tok;
		if (!parser_next(parser, &tok)) {
			parse_error(parser, NULL, "expected match arm or '}'");
		}
		if (token_is_op(&tok, "}")) {
			break;
		}
		if (stmt->match_statement.nr_arms >= MAX_VARIANTS) {
			parse_error(parser, &tok, "too many match arms");
		}
		struct match_arm *arm = &stmt->match_statement.arms[stmt->match_statement.nr_arms];
		memset(arm, 0, sizeof(*arm));
		if (token_is_op(&tok, "[")) {
			arm->is_array_pattern = true;
			arm->has_bindings = true;
			struct token first;
			if (!parser_peek(parser, &first)) {
				parse_error(parser, NULL, "expected binding or '..' in array pattern");
			}
			if (token_is_op(&first, "]")) {
				parser_next(parser, &first);
				goto arm_done;
			}
			while (1) {
				struct token next;
				if (!parser_peek(parser, &next)) {
					parse_error(parser, NULL, "expected binding or '..' in array pattern");
				}
				if (token_is_op(&next, "..")) {
					parser_next(parser, &next);
					arm->has_rest = true;
					struct token close;
					if (!parser_next(parser, &close) || !token_is_op(&close, "]")) {
						parse_error(parser, &close, "expected ']' after '..' in array pattern");
					}
					break;
				}
				struct token bname;
				if (!parser_next(parser, &bname) || bname.type != TOKEN_IDENT) {
					parse_error(parser, &bname, "expected binding name in array pattern");
				}
				if (is_reserved_ident(bname.value)) {
					parse_error(parser, &bname, "invalid binding name in array pattern");
				}
				if (arm->nr_bindings >= MAX_FIELDS) {
					parse_error(parser, &bname, "too many bindings in array pattern");
				}
				if (strcmp(bname.value, "_") != 0) {
					for (int i = 0; i < arm->nr_bindings; i++) {
						if (strcmp(arm->bindings[i].binding_name, bname.value) == 0) {
							parse_error(parser, &bname, "duplicate binding name in array pattern");
						}
					}
				}
				struct field_binding *b = &arm->bindings[arm->nr_bindings++];
				snprintf(b->field_name, sizeof(b->field_name), "%d", arm->nr_bindings - 1);
				strncpy(b->binding_name, bname.value, MAX_IDENT_LEN - 1);
				b->binding_name[MAX_IDENT_LEN - 1] = '\0';

				struct token sep;
				if (!parser_next(parser, &sep)) {
					parse_error(parser, NULL, "expected ',' or ']' in array pattern");
				}
				if (token_is_op(&sep, "]")) {
					break;
				}
				if (!token_is_op(&sep, ",")) {
					parse_error(parser, &sep, "expected ',' or ']' in array pattern");
				}
				struct token maybe_close;
				if (!parser_peek(parser, &maybe_close)) {
					parse_error(parser, NULL, "expected binding, '..', or ']' in array pattern");
				}
				if (token_is_op(&maybe_close, "]")) {
					parser_next(parser, &maybe_close);
					break;
				}
			}
			goto arm_done;
		}
		if (tok.type != TOKEN_IDENT) {
			parse_error(parser, &tok, "expected variant name");
		}
		if (is_reserved_ident(tok.value)) {
			parse_error(parser, &tok, "invalid variant name");
		}
		strncpy(arm->variant_name, tok.value, MAX_IDENT_LEN - 1);
		arm->variant_name[MAX_IDENT_LEN - 1] = '\0';

		struct token after_name;
		if (!parser_peek(parser, &after_name)) {
			parse_error(parser, NULL, "expected pattern body or '=>'");
		}
		if (token_is_op(&after_name, "{")) {
			parser_next(parser, &after_name);
			arm->has_bindings = true;

			struct token first;
			if (!parser_peek(parser, &first)) {
				parse_error(parser, NULL, "expected field binding or '..'");
			}
			if (token_is_op(&first, "}")) {
				/* Empty braces are diagnosed at codegen, where the
				 * variant kind is known and the message can be specific
				 * (unit variant: drop the braces; record variant: use
				 * '..' or list fields). */
				parser_next(parser, &first);
				goto arm_done;
			}
			while (1) {
				struct token next;
				if (!parser_peek(parser, &next)) {
					parse_error(parser, NULL, "expected field binding or '..'");
				}
				if (token_is_op(&next, "..")) {
					parser_next(parser, &next);
					arm->has_rest = true;
					struct token close;
					if (!parser_next(parser, &close) || !token_is_op(&close, "}")) {
						parse_error(parser, &close, "expected '}' after '..'");
					}
					break;
				}

				struct token fname;
				if (!parser_next(parser, &fname) || fname.type != TOKEN_IDENT) {
					parse_error(parser, &fname, "expected field name");
				}
				if (is_reserved_ident(fname.value)) {
					parse_error(parser, &fname, "invalid field name");
				}
				if (arm->nr_bindings >= MAX_FIELDS) {
					parse_error(parser, &fname, "too many bindings in pattern");
				}
				for (int i = 0; i < arm->nr_bindings; i++) {
					if (strcmp(arm->bindings[i].field_name, fname.value) == 0) {
						parse_error(parser, &fname, "duplicate field in pattern");
					}
				}
				struct field_binding *b = &arm->bindings[arm->nr_bindings];
				strncpy(b->field_name, fname.value, MAX_IDENT_LEN - 1);
				b->field_name[MAX_IDENT_LEN - 1] = '\0';

				struct token maybe_as;
				if (!parser_peek(parser, &maybe_as)) {
					parse_error(parser, NULL, "expected ',' or '}'");
				}
				if (token_is_ident(&maybe_as, "as")) {
					parser_next(parser, &maybe_as);
					struct token alias;
					if (!parser_next(parser, &alias) || alias.type != TOKEN_IDENT) {
						parse_error(parser, &alias, "expected identifier after 'as'");
					}
					if (is_reserved_ident(alias.value)) {
						parse_error(parser, &alias, "invalid identifier after 'as'");
					}
					strncpy(b->binding_name, alias.value, MAX_IDENT_LEN - 1);
					b->binding_name[MAX_IDENT_LEN - 1] = '\0';
				} else {
					strncpy(b->binding_name, fname.value, MAX_IDENT_LEN - 1);
					b->binding_name[MAX_IDENT_LEN - 1] = '\0';
				}
				for (int i = 0; i < arm->nr_bindings; i++) {
					if (strcmp(arm->bindings[i].binding_name, b->binding_name) == 0) {
						parse_error(parser, &fname, "duplicate binding name in pattern");
					}
				}
				arm->nr_bindings++;

				struct token sep;
				if (!parser_next(parser, &sep)) {
					parse_error(parser, NULL, "expected ',' or '}'");
				}
				if (token_is_op(&sep, "}")) {
					break;
				}
				if (!token_is_op(&sep, ",")) {
					parse_error(parser, &sep, "expected ',' or '}'");
				}
				struct token maybe_close;
				if (!parser_peek(parser, &maybe_close)) {
					parse_error(parser, NULL, "expected field name, '..', or '}'");
				}
				if (token_is_op(&maybe_close, "}")) {
					parser_next(parser, &maybe_close);
					break;
				}
			}
		}

	arm_done:;
		struct token arrow;
		if (!parser_next(parser, &arrow) || !token_is_op(&arrow, "=>")) {
			parse_error(parser, &arrow, "expected '=>' in match arm");
		}

		arm->body = parse_block(parser);
		stmt->match_statement.nr_arms++;
	}

	if (stmt->match_statement.nr_arms == 0) {
		parse_error(parser, &open, "match must have at least one arm");
	}

	return stmt;
}

static struct statement *parse_block(struct parser *parser);

/*
 * with-stmt ::= 'with' with-item-list block
 * with-item ::= identifier ':' effect-sum
 *             | identifier '=' '&' '!'? lvalue
 *
 * Each item either supplies a handler binding for one or more `+`-separated
 * effects (`fake: Clock`, `host: Fs + Net`) or introduces a lexical regional
 * borrow (`r = &x`, `m = &!x`).
 */
static struct statement *parse_with_statement(struct parser *parser)
{
	struct statement *stmt = statement__new();
	stmt->type = STMT_WITH;
	stmt->next = NULL;
	struct with_statement *w = &stmt->with_statement;

	while (1) {
		struct token lhs;
		if (!parser_next(parser, &lhs) || lhs.type != TOKEN_IDENT ||
		    is_reserved_ident(lhs.value)) {
			parse_error(parser, &lhs, "expected handler or borrow name after 'with'");
		}

		struct token op;
		if (!parser_next(parser, &op) ||
		    (!token_is_op(&op, ":") && !token_is_op(&op, "="))) {
			parse_error(parser, &op,
			            "expected ':' or '=' after name in 'with' statement");
		}

		if (token_is_op(&op, "=")) {
			struct token amp;
			if (!parser_next(parser, &amp) || !token_is_op(&amp, "&")) {
				parse_error(parser, &amp,
				            "expected '&' after '=' in 'with' statement; for an effect handler write 'with binding: Effect'");
			}
			if (is_builtin_region_name(lhs.value) || strcmp(lhs.value, "self") == 0) {
				parse_error(parser, &lhs, "invalid borrow name in 'with' statement");
			}
			bool is_mut = false;
			struct token maybe_bang;
			if (parser_peek(parser, &maybe_bang) && token_is_op(&maybe_bang, "!")) {
				parser_next(parser, &maybe_bang);
				is_mut = true;
			}
			struct token root;
			if (!parser_next(parser, &root) || root.type != TOKEN_IDENT ||
			    is_reserved_ident(root.value)) {
				parse_error(parser, &root, "expected binding name after '&' in 'with' statement");
			}
			struct expression *target = expression__new();
			target->type = EXPR_IDENT;
			target->line = root.line;
			target->column = root.column;
			strncpy(target->ident_expression.name, root.value,
			        sizeof(target->ident_expression.name) - 1);
			target->ident_expression.name[sizeof(target->ident_expression.name) - 1] = '\0';

			struct token postfix_peek;
			while (parser_peek(parser, &postfix_peek) &&
			       (token_is_op(&postfix_peek, ".") || token_is_op(&postfix_peek, "["))) {
				if (token_is_op(&postfix_peek, ".")) {
					parser_next(parser, &postfix_peek);
					struct token field;
					if (!parser_next(parser, &field) || field.type != TOKEN_IDENT ||
					    is_reserved_ident(field.value)) {
						parse_error(parser, &field, "expected field name after '.'");
					}
					struct expression *fa = expression__new();
					fa->type = EXPR_FIELD_ACCESS;
					fa->line = field.line;
					fa->column = field.column;
					fa->field_access_expression.object = target;
					strncpy(fa->field_access_expression.field_name, field.value,
					        sizeof(fa->field_access_expression.field_name) - 1);
					fa->field_access_expression.field_name[sizeof(fa->field_access_expression.field_name) - 1] = '\0';
					target = fa;
				} else {
					parser_next(parser, &postfix_peek);
					bool saved_no_struct_literal = parser->no_struct_literal;
					parser->no_struct_literal = false;
					struct expression *idx = parse_expression(parser);
					parser->no_struct_literal = saved_no_struct_literal;
					if (!idx) {
						parse_error(parser, NULL, "expected index expression");
					}
					struct token close;
					if (!parser_next(parser, &close) || !token_is_op(&close, "]")) {
						parse_error(parser, &close, "expected ']' after index expression");
					}
					struct expression *ix = expression__new();
					ix->type = EXPR_INDEX;
					ix->line = target->line;
					ix->column = target->column;
					ix->index_expression.object = target;
					ix->index_expression.index = idx;
					target = ix;
				}
			}

			if (w->nr_borrows >= MAX_EFFECTS) {
				parse_error(parser, &lhs, "too many borrows in 'with' statement");
			}
			for (int i = 0; i < w->nr_borrows; i++) {
				if (strcmp(w->borrows[i].name, lhs.value) == 0) {
					parse_error(parser, &lhs,
					            "borrow name is named twice in 'with' statement");
				}
			}
			struct borrow_binding *bb = &w->borrows[w->nr_borrows++];
			strncpy(bb->name, lhs.value, MAX_IDENT_LEN - 1);
			bb->name[MAX_IDENT_LEN - 1] = '\0';
			bb->is_mut = is_mut;
			bb->target = target;
			bb->line = lhs.line;
			bb->column = lhs.column;
		} else {
			char binding_name[MAX_IDENT_LEN] = "";
			strncpy(binding_name, lhs.value, MAX_IDENT_LEN - 1);
			binding_name[MAX_IDENT_LEN - 1] = '\0';

			bool first_effect = true;
			while (1) {
				struct token effect;
				if (!parser_next(parser, &effect) || effect.type != TOKEN_IDENT ||
				    is_reserved_ident(effect.value)) {
					parse_error(parser, &effect,
					            first_effect ? "expected effect name after ':'"
					                         : "expected effect name after '+'");
				}
				first_effect = false;
				if (w->nr_handlers >= MAX_EFFECTS) {
					parse_error(parser, &effect, "too many effects in 'with' statement");
				}
				for (int i = 0; i < w->nr_handlers; i++) {
					if (strcmp(w->handlers[i].effect, effect.value) == 0) {
						parse_error(parser, &effect,
						            "effect is named twice in 'with' statement");
					}
				}
				struct handler_binding *h = &w->handlers[w->nr_handlers++];
				strncpy(h->effect, effect.value, MAX_IDENT_LEN - 1);
				h->effect[MAX_IDENT_LEN - 1] = '\0';
				strncpy(h->binding, binding_name, MAX_IDENT_LEN - 1);
				h->binding[MAX_IDENT_LEN - 1] = '\0';
				h->line = effect.line;
				h->column = effect.column;

				struct token plus;
				if (!parser_peek(parser, &plus) || !token_is_op(&plus, "+")) {
					break;
				}
				parser_next(parser, &plus);
			}
		}

		struct token sep;
		if (!parser_peek(parser, &sep) || !token_is_op(&sep, ",")) {
			break;
		}
		parser_next(parser, &sep);
	}

	w->body = parse_block(parser);
	return stmt;
}

static struct statement *parse_statement(struct parser *parser)
{
	struct token first;
	if (!parser_next(parser, &first)) {
		parse_error(parser, NULL, "expected statement");
	}

	struct statement *stmt = NULL;

	if (token_is_ident(&first, "let")) {
		stmt = parse_binding(parser, STMT_LET, "let");
	} else if (token_is_ident(&first, "var")) {
		stmt = parse_binding(parser, STMT_VAR, "var");
	} else if (token_is_ident(&first, "const")) {
		parse_error(parser, &first, "const declarations are only allowed at module level");
	} else if (token_is_ident(&first, "if")) {
		stmt = parse_if_statement(parser);
	} else if (token_is_ident(&first, "while")) {
		stmt = parse_while_statement(parser);
	} else if (token_is_ident(&first, "break")) {
		stmt = parse_loop_exit(parser, &first, STMT_BREAK);
	} else if (token_is_ident(&first, "continue")) {
		stmt = parse_loop_exit(parser, &first, STMT_CONTINUE);
	} else if (token_is_ident(&first, "match")) {
		stmt = parse_match_statement(parser);
	} else if (token_is_ident(&first, "with")) {
		stmt = parse_with_statement(parser);
	} else if (token_is_ident(&first, "return")) {
		stmt = parse_return_statement(parser);
	}

	if (stmt) {
		stmt->line = first.line;
		stmt->column = first.column;
		return stmt;
	}

	parser_unget(parser, &first);

	struct expression *expr = parse_expression(parser);
	if (!expr) {
		parse_error(parser, NULL, "expected statement");
	}

	struct token maybe_eq;
	if (parser_peek(parser, &maybe_eq) && token_is_op(&maybe_eq, "=")) {
		int eq_line = maybe_eq.line;
		int eq_column = maybe_eq.column;
		parser_next(parser, &maybe_eq);
		struct expression *rhs = parse_expression(parser);
		if (!rhs) {
			parse_error(parser, NULL, "expected expression after '='");
		}
		stmt = statement__new();
		stmt->type = STMT_ASSIGN;
		stmt->next = NULL;
		stmt->line = eq_line;
		stmt->column = eq_column;
		stmt->assign_statement.lhs = expr;
		stmt->assign_statement.rhs = rhs;
		stmt->assign_statement.line = eq_line;

		struct token semi;
		if (parser_peek(parser, &semi) && token_is_op(&semi, ";")) {
			parser_next(parser, &semi);
		}
		return stmt;
	}

	stmt = statement__new();
	stmt->type = STMT_EXPRESSION;
	stmt->next = NULL;
	stmt->line = expr->line;
	stmt->column = expr->column;
	stmt->expression_statement.expr = expr;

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
	if (parser->block_nesting >= MAX_NESTING) {
		parse_error(parser, &open, "blocks are nested too deeply");
	}
	parser->block_nesting++;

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

	parser->block_nesting--;
	return first;
}

/*
 * effect-clause ::= 'uses' effect-list
 *
 * Follows the parameter list and precedes the optional return type.
 */
static void parse_effect_clause(struct parser *parser, struct function_decl *func)
{
	struct token kw;
	if (!parser_peek(parser, &kw) || !token_is_ident(&kw, "uses")) {
		return;
	}
	parser_next(parser, &kw);

	while (1) {
		struct token effect;
		if (!parser_next(parser, &effect) || effect.type != TOKEN_IDENT ||
		    is_reserved_ident(effect.value)) {
			parse_error(parser, &effect, "expected effect name in effect clause");
		}
		if (func->nr_effects >= MAX_EFFECTS) {
			parse_error(parser, &effect, "too many effects in effect clause");
		}
		if (function_decl__has_effect(func, effect.value)) {
			parse_error(parser, &effect, "effect is named twice in effect clause");
		}
		struct effect_ref *ref = &func->effects[func->nr_effects++];
		strncpy(ref->name, effect.value, MAX_IDENT_LEN - 1);
		ref->name[MAX_IDENT_LEN - 1] = '\0';
		ref->line = effect.line;
		ref->column = effect.column;

		struct token sep;
		if (!parser_peek(parser, &sep) || !token_is_op(&sep, ",")) {
			return;
		}
		parser_next(parser, &sep);
	}
}

static bool parse_optional_intrinsic(struct parser *parser, char *out, size_t size)
{
	struct token peek;
	if (!parser_peek(parser, &peek) || !token_is_op(&peek, "=")) {
		return false;
	}
	parser_next(parser, &peek);
	if (!parser->is_prelude) {
		parse_error(parser, &peek, "intrinsic declarations are only allowed in the prelude");
	}
	struct token kw;
	if (!parser_next(parser, &kw) || !token_is_ident(&kw, "intrinsic")) {
		parse_error(parser, &kw, "expected 'intrinsic' after '='");
	}
	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "(")) {
		parse_error(parser, &open, "expected '(' after 'intrinsic'");
	}
	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_STRING || name.value[0] == '\0') {
		parse_error(parser, &name, "expected intrinsic name string");
	}
	struct token close;
	if (!parser_next(parser, &close) || !token_is_op(&close, ")")) {
		parse_error(parser, &close, "expected ')' after intrinsic name");
	}
	snprintf(out, size, "%s", name.value);
	return true;
}

static void parse_param_list(struct parser *parser, struct function_decl *func)
{
	while (1) {
		struct token param;
		if (!parser_next(parser, &param) || param.type != TOKEN_IDENT) {
			parse_error(parser, &param, "expected parameter name");
		}
		if (is_reserved_ident(param.value)) {
			parse_error(parser, &param, "invalid parameter name");
		}
		if (func->nr_params >= MAX_ARGS) {
			parse_error(parser, &param, "too many parameters");
		}
		strncpy(func->params[func->nr_params].name, param.value, MAX_IDENT_LEN - 1);
		func->params[func->nr_params].name[MAX_IDENT_LEN - 1] = '\0';
		func->params[func->nr_params].line = param.line;
		func->params[func->nr_params].column = param.column;

		struct token colon;
		if (!parser_next(parser, &colon)) {
			parse_error(parser, NULL, "expected ':' after parameter name");
		}
		if (!token_is_op(&colon, ":")) {
			parse_error(parser, &colon, "expected ':' after parameter name");
		}
		bool is_borrow = false;
		bool is_mut = false;
		struct token peek;
		if (parser_peek(parser, &peek) && token_is_op(&peek, "&")) {
			parser_next(parser, &peek);
			is_borrow = true;
			struct token maybe_bang;
			if (parser_peek(parser, &maybe_bang) && token_is_op(&maybe_bang, "!")) {
				parser_next(parser, &maybe_bang);
				is_mut = true;
			}
		}
		func->params[func->nr_params].is_borrow = is_borrow;
		func->params[func->nr_params].is_mut = is_mut;
		func->params[func->nr_params].type = parse_type_annotation(parser);
		func->params[func->nr_params].region[0] = '\0';
		if (is_borrow) {
			struct token maybe_in;
			if (parser_peek(parser, &maybe_in) && token_is_ident(&maybe_in, "in")) {
				parser_next(parser, &maybe_in);
				struct token reg;
				if (!parser_next(parser, &reg) || reg.type != TOKEN_IDENT ||
				    is_reserved_ident(reg.value)) {
					parse_error(parser, &reg, "expected region name after 'in'");
				}
				strncpy(func->params[func->nr_params].region, reg.value,
				        sizeof(func->params[func->nr_params].region) - 1);
				func->params[func->nr_params].region[sizeof(func->params[func->nr_params].region) - 1] = '\0';
			}
		}
		func->nr_params++;

		struct token sep;
		if (!parser_next(parser, &sep)) {
			parse_error(parser, NULL, "expected ',' or ')'");
		}
		if (token_is_op(&sep, ")")) {
			return;
		}
		if (!token_is_op(&sep, ",")) {
			parse_error(parser, &sep, "expected ',' or ')'");
		}
	}
}

/*
 * Parses an optional return type: `-> Type` or `-> name: Type`.
 */
static void parse_optional_return_type(struct parser *parser, struct function_decl *func)
{
	struct token maybe_arrow;
	if (!parser_peek(parser, &maybe_arrow) || !token_is_op(&maybe_arrow, "-")) {
		return;
	}
	struct token dash;
	struct token gt;
	parser_next(parser, &dash);
	if (!parser_next(parser, &gt) || !token_is_op(&gt, ">")) {
		parse_error(parser, &gt, "expected '>' after '-' in return type");
	}

	struct token first;
	if (!parser_next(parser, &first)) {
		parse_error(parser, NULL, "expected return type");
	}
	struct token second;
	if (parser_peek(parser, &second) && token_is_op(&second, ":")) {
		enum primitive_type prim;
		if (first.type != TOKEN_IDENT || is_reserved_ident(first.value) ||
		    token_to_primitive_type(&first, &prim) ||
		    strcmp(first.value, "C") == 0 || strcmp(first.value, "self") == 0) {
			parse_error(parser, &first, "invalid return binding name");
		}
		for (int i = 0; i < func->nr_params; i++) {
			if (strcmp(func->params[i].name, first.value) == 0) {
				parse_error(parser, &first,
				            "return binding name collides with parameter name");
			}
		}
		parser_next(parser, &second);
		strncpy(func->return_name, first.value, MAX_IDENT_LEN - 1);
		func->return_name[MAX_IDENT_LEN - 1] = '\0';
		func->return_name_line = first.line;
		func->return_name_column = first.column;
	} else {
		parser_unget(parser, &first);
	}

	func->return_type = parse_type_annotation(parser);
}

/*
 * contract-clause ::= 'requires' expression | 'ensures' expression
 */
static void parse_contract_clauses(struct parser *parser, struct function_decl *func, bool is_main)
{
	struct token peek;
	while (parser_peek(parser, &peek) &&
	       (token_is_ident(&peek, "requires") || token_is_ident(&peek, "ensures"))) {
		bool is_ensures = token_is_ident(&peek, "ensures");
		parser_next(parser, &peek);
		if (!is_ensures && is_main) {
			parse_error(parser, &peek, "main function cannot have a 'requires' clause");
		}
		bool saved_no_struct_literal = parser->no_struct_literal;
		bool saved_in_contract = parser->in_contract;
		bool saved_in_ensures = parser->in_ensures;
		parser->no_struct_literal = true;
		parser->in_contract = true;
		parser->in_ensures = is_ensures;
		struct expression *expr = parse_expression(parser);
		parser->no_struct_literal = saved_no_struct_literal;
		parser->in_contract = saved_in_contract;
		parser->in_ensures = saved_in_ensures;
		if (!expr) {
			parse_error(parser, &peek,
			            is_ensures ? "expected expression after 'ensures'"
			                       : "expected expression after 'requires'");
		}
		if (is_ensures) {
			if (func->nr_ensures >= MAX_CONTRACTS) {
				parse_error(parser, &peek, "too many 'ensures' clauses");
			}
			func->ensures[func->nr_ensures++] = expr;
		} else {
			if (func->nr_requires >= MAX_CONTRACTS) {
				parse_error(parser, &peek, "too many 'requires' clauses");
			}
			func->requires[func->nr_requires++] = expr;
		}
	}
}

static struct function_decl *parse_function(struct parser *parser, bool is_unsafe)
{
	struct function_decl *func = function_decl__new();
	func->return_type.primitive = TYPE_VOID;
	func->import_c = parser->import_c;
	func->is_unsafe = is_unsafe;

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
		parse_error(parser, &name, "expected function name");
	}
	if (is_reserved_ident(name.value)) {
		parse_error(parser, &name, "invalid function name");
	}
	strncpy(func->name, name.value, MAX_IDENT_LEN - 1);
	func->name[MAX_IDENT_LEN - 1] = '\0';
	func->line = name.line;
	func->column = name.column;

	if (is_unsafe && strcmp(func->name, "main") == 0) {
		parse_error(parser, &name, "main function cannot be declared 'unsafe'");
	}

	func->nr_type_params = parse_type_params(parser, func->type_params);
	if (func->nr_type_params > 0 && strcmp(func->name, "main") == 0) {
		parse_error(parser, &name, "main function cannot have type parameters");
	}

	struct token open_paren;
	if (!parser_next(parser, &open_paren) || !token_is_op(&open_paren, "(")) {
		parse_error(parser, &open_paren, "expected '('");
	}

	func->nr_params = 0;
	struct token token;
	if (!parser_peek(parser, &token)) {
		parse_error(parser, NULL, "expected ')' or parameter");
	}
	if (token_is_op(&token, ")")) {
		parser_next(parser, &token);
	} else {
		parse_param_list(parser, func);
	}

	if (strcmp(func->name, "main") == 0 && func->nr_params > 0) {
		parse_error(parser, &name, "main function cannot have parameters");
	}

	parse_effect_clause(parser, func);
	bool is_main = strcmp(func->name, "main") == 0;
	if (is_main && func->nr_effects > 0) {
		parse_error(parser, &name, "main function cannot have an effect clause");
	}

	parse_optional_return_type(parser, func);
	struct token after_ret;
	if (parser_peek(parser, &after_ret) && token_is_ident(&after_ret, "uses")) {
		parse_error(parser, &after_ret,
		            "effect clause must appear before return type ('uses ... -> ...')");
	}
	parse_contract_clauses(parser, func, is_main);
	if (parser_peek(parser, &after_ret) && token_is_ident(&after_ret, "uses")) {
		parse_error(parser, &after_ret,
		            "effect clause must appear before return type and contracts");
	}

	if (parse_optional_intrinsic(parser, func->intrinsic, sizeof(func->intrinsic))) {
		return func;
	}

	parser->fn_returns_value = func->return_type.primitive != TYPE_VOID;
	func->body = parse_block(parser);
	return func;
}

static struct function_decl *parse_method(struct parser *parser, const char *type_name,
                                          bool is_unsafe)
{
	struct function_decl *func = function_decl__new();
	func->return_type.primitive = TYPE_VOID;
	func->has_self = false;
	func->import_c = parser->import_c;
	func->is_unsafe = is_unsafe;
	snprintf(func->self_type, sizeof(func->self_type), "%s", type_name);

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
		parse_error(parser, &name, "expected method name");
	}
	if (is_reserved_ident(name.value)) {
		parse_error(parser, &name, "invalid method name");
	}
	strncpy(func->name, name.value, MAX_IDENT_LEN - 1);
	func->name[MAX_IDENT_LEN - 1] = '\0';
	func->line = name.line;
	func->column = name.column;

	struct token open_paren;
	if (!parser_peek(parser, &open_paren)) {
		parse_error(parser, NULL, "expected '('");
	}
	if (token_is_op(&open_paren, "<")) {
		func->nr_type_params = parse_type_params(parser, func->type_params);
		for (int i = 0; i < func->nr_type_params; i++) {
			if (!func->type_params[i].is_region) {
				parse_error(parser, &open_paren,
				            "a method declares no type parameters; it uses those of its type");
			}
		}
	}
	if (!parser_next(parser, &open_paren) || !token_is_op(&open_paren, "(")) {
		parse_error(parser, &open_paren, "expected '('");
	}

	struct token peek;
	if (!parser_peek(parser, &peek)) {
		parse_error(parser, NULL, "expected ')' or parameter");
	}

	bool params_consumed = false;

	if (token_is_op(&peek, "&")) {
		parser_next(parser, &peek);

		/* `&!self` is a mutable borrow; `&self in R` and `&!self in R`
		 * bind the receiver's lexical region `R`. */
		struct token maybe_bang;
		if (parser_peek(parser, &maybe_bang) && token_is_op(&maybe_bang, "!")) {
			parser_next(parser, &maybe_bang);
			func->self_mut = true;
		}

		const char *expected_after = func->self_mut ? "expected 'self' after '&!'"
		                                            : "expected 'self' after '&'";
		struct token self_tok;
		if (!parser_next(parser, &self_tok) || self_tok.type != TOKEN_IDENT ||
		    strcmp(self_tok.value, "self") != 0) {
			parse_error(parser, &self_tok, expected_after);
		}
		func->has_self = true;

		struct token maybe_in;
		if (parser_peek(parser, &maybe_in) && token_is_ident(&maybe_in, "in")) {
			parser_next(parser, &maybe_in);
			struct token reg;
			if (!parser_next(parser, &reg) || reg.type != TOKEN_IDENT ||
			    is_reserved_ident(reg.value)) {
				parse_error(parser, &reg, "expected region name after 'in'");
			}
			strncpy(func->self_region, reg.value, sizeof(func->self_region) - 1);
			func->self_region[sizeof(func->self_region) - 1] = '\0';
		}

		struct token after;
		if (!parser_next(parser, &after)) {
			parse_error(parser, NULL, "expected ')' or ',' after receiver");
		}
		if (token_is_op(&after, ")")) {
			params_consumed = true;
		} else if (!token_is_op(&after, ",")) {
			parse_error(parser, &after, "expected ',' or ')' after receiver");
		}
	} else if (token_is_op(&peek, ")")) {
		parser_next(parser, &peek);
		params_consumed = true;
	}

	if (!params_consumed) {
		parse_param_list(parser, func);
	}

	parse_effect_clause(parser, func);

	parse_optional_return_type(parser, func);
	struct token after_ret;
	if (parser_peek(parser, &after_ret) && token_is_ident(&after_ret, "uses")) {
		parse_error(parser, &after_ret,
		            "effect clause must appear before return type ('uses ... -> ...')");
	}
	parse_contract_clauses(parser, func, false);
	if (parser_peek(parser, &after_ret) && token_is_ident(&after_ret, "uses")) {
		parse_error(parser, &after_ret,
		            "effect clause must appear before return type and contracts");
	}

	if (parse_optional_intrinsic(parser, func->intrinsic, sizeof(func->intrinsic))) {
		return func;
	}

	parser->fn_returns_value = func->return_type.primitive != TYPE_VOID;
	func->body = parse_block(parser);
	return func;
}

/*
 * effect-decl ::= 'effect' identifier '{' operation-decl+ '}'
 * operation-decl ::= 'fn' identifier '(' parameter-list? ')' return-type
 */
static struct effect_decl *parse_effect_decl(struct parser *parser)
{
	struct effect_decl *e = effect_decl__new();

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT ||
	    is_reserved_ident(name.value) || is_builtin_region_name(name.value)) {
		parse_error(parser, &name, "expected effect name");
	}
	strncpy(e->name, name.value, MAX_IDENT_LEN - 1);
	e->name[MAX_IDENT_LEN - 1] = '\0';
	e->line = name.line;
	e->column = name.column;

	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{' after effect name");
	}

	while (1) {
		struct token tok;
		if (!parser_next(parser, &tok) || tok.type == TOKEN_EOF) {
			parse_error(parser, &tok, "expected operation or '}'");
		}
		if (token_is_op(&tok, "}")) {
			break;
		}
		bool op_unsafe = false;
		if (token_is_ident(&tok, "unsafe")) {
			op_unsafe = true;
			if (!parser_next(parser, &tok) || !token_is_ident(&tok, "fn")) {
				parse_error(parser, &tok, "expected 'fn' after 'unsafe'");
			}
		} else if (!token_is_ident(&tok, "fn")) {
			parse_error(parser, &tok, "expected 'fn' to start an operation");
		}

		struct function_decl *op = function_decl__new();
		op->return_type.primitive = TYPE_VOID;
		op->is_unsafe = op_unsafe;

		struct token op_name;
		if (!parser_next(parser, &op_name) || op_name.type != TOKEN_IDENT ||
		    is_reserved_ident(op_name.value)) {
			parse_error(parser, &op_name, "expected operation name");
		}
		strncpy(op->name, op_name.value, MAX_IDENT_LEN - 1);
		op->name[MAX_IDENT_LEN - 1] = '\0';
		op->line = op_name.line;
		op->column = op_name.column;
		if (effect_decl__lookup_operation(e, op->name)) {
			parse_error(parser, &op_name, "duplicate operation name in effect");
		}

		struct token open_paren;
		if (!parser_peek(parser, &open_paren)) {
			parse_error(parser, NULL, "expected '('");
		}
		if (token_is_op(&open_paren, "<")) {
			op->nr_type_params = parse_type_params(parser, op->type_params);
			for (int i = 0; i < op->nr_type_params; i++) {
				if (!op->type_params[i].is_region) {
					parse_error(parser, &open_paren,
					            "an effect operation may only declare Region parameters");
				}
			}
		}
		if (!parser_next(parser, &open_paren) || !token_is_op(&open_paren, "(")) {
			parse_error(parser, &open_paren, "expected '('");
		}
		struct token peek;
		if (!parser_peek(parser, &peek)) {
			parse_error(parser, NULL, "expected ')' or parameter");
		}
		if (token_is_op(&peek, "&")) {
			parse_error(parser, &peek, "an operation takes no receiver");
		}
		if (token_is_op(&peek, ")")) {
			parser_next(parser, &peek);
		} else {
			parse_param_list(parser, op);
		}

		if (parser_peek(parser, &peek) && token_is_ident(&peek, "uses")) {
			parse_error(parser, &peek, "an operation cannot have an effect clause");
		}
		parse_optional_return_type(parser, op);

		if (parser_peek(parser, &peek) && token_is_ident(&peek, "uses")) {
			parse_error(parser, &peek, "an operation cannot have an effect clause");
		}
		parse_contract_clauses(parser, op, false);
		if (parser_peek(parser, &peek) && token_is_op(&peek, "{")) {
			parse_error(parser, &peek, "an operation has no body");
		}

		if (e->nr_operations >= MAX_OPERATIONS) {
			parse_error(parser, &op_name, "too many operations in effect");
		}
		e->operations[e->nr_operations++] = op;
	}

	if (e->nr_operations == 0) {
		parse_error(parser, &name, "effect must declare at least one operation");
	}
	return e;
}

/*
 * interface-decl ::= 'interface' identifier '{' interface-method-decl+ '}'
 * interface-method-decl ::=
 *   'fn' identifier '(' receiver (',' parameter-list)? ')' effect-clause? return-type?
 *   'fn' identifier '(' parameter-list? ')' effect-clause? return-type?
 */
static struct interface_decl *parse_interface_decl(struct parser *parser)
{
	struct interface_decl *iface = interface_decl__new();

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT ||
	    is_reserved_ident(name.value) || is_builtin_region_name(name.value)) {
		parse_error(parser, &name, "expected interface name");
	}
	strncpy(iface->name, name.value, MAX_IDENT_LEN - 1);
	iface->name[MAX_IDENT_LEN - 1] = '\0';
	iface->line = name.line;
	iface->column = name.column;

	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{' after interface name");
	}

	parser->in_interface = true;

	while (1) {
		struct token tok;
		if (!parser_next(parser, &tok) || tok.type == TOKEN_EOF) {
			parse_error(parser, &tok, "expected method or '}'");
		}
		if (token_is_op(&tok, "}")) {
			break;
		}
		bool m_unsafe = false;
		if (token_is_ident(&tok, "unsafe")) {
			m_unsafe = true;
			if (!parser_next(parser, &tok) || !token_is_ident(&tok, "fn")) {
				parse_error(parser, &tok, "expected 'fn' after 'unsafe'");
			}
		} else if (!token_is_ident(&tok, "fn")) {
			parse_error(parser, &tok, "expected 'fn' to start an interface method");
		}

		struct function_decl *m = function_decl__new();
		m->return_type.primitive = TYPE_VOID;
		m->is_unsafe = m_unsafe;

		struct token m_name;
		if (!parser_next(parser, &m_name) || m_name.type != TOKEN_IDENT ||
		    is_reserved_ident(m_name.value)) {
			parse_error(parser, &m_name, "expected method name");
		}
		strncpy(m->name, m_name.value, MAX_IDENT_LEN - 1);
		m->name[MAX_IDENT_LEN - 1] = '\0';
		m->line = m_name.line;
		m->column = m_name.column;
		if (interface_decl__lookup_method(iface, m->name)) {
			parse_error(parser, &m_name, "duplicate method name in interface");
		}

		struct token open_paren;
		if (!parser_next(parser, &open_paren)) {
			parse_error(parser, NULL, "expected '('");
		}
		if (token_is_op(&open_paren, "<")) {
			parse_error(parser, &open_paren,
			            "an interface method declares no type parameters");
		}
		if (!token_is_op(&open_paren, "(")) {
			parse_error(parser, &open_paren, "expected '('");
		}

		struct token peek;
		if (!parser_peek(parser, &peek)) {
			parse_error(parser, NULL, "expected ')' or parameter");
		}

		bool params_consumed = false;
		if (token_is_op(&peek, "&")) {
			parser_next(parser, &peek);
			struct token maybe_bang;
			if (parser_peek(parser, &maybe_bang) && token_is_op(&maybe_bang, "!")) {
				parser_next(parser, &maybe_bang);
				m->self_mut = true;
			}
			const char *expected_after = m->self_mut ? "expected 'self' after '&!'"
			                                         : "expected 'self' after '&'";
			struct token self_tok;
			if (!parser_next(parser, &self_tok) || self_tok.type != TOKEN_IDENT ||
			    strcmp(self_tok.value, "self") != 0) {
				parse_error(parser, &self_tok, expected_after);
			}
			m->has_self = true;

			struct token after;
			if (!parser_next(parser, &after)) {
				parse_error(parser, NULL, "expected ')' or ',' after receiver");
			}
			if (token_is_op(&after, ")")) {
				params_consumed = true;
			} else if (!token_is_op(&after, ",")) {
				parse_error(parser, &after, "expected ',' or ')' after receiver");
			}
		} else if (token_is_op(&peek, ")")) {
			parser_next(parser, &peek);
			params_consumed = true;
		}

		if (!params_consumed) {
			parse_param_list(parser, m);
		}

		if (parser_peek(parser, &peek) && token_is_ident(&peek, "uses")) {
			parse_effect_clause(parser, m);
		}
		parse_optional_return_type(parser, m);

		if (parser_peek(parser, &peek) && token_is_ident(&peek, "uses")) {
			parse_error(parser, &peek,
			            "an interface method effect clause must appear before the return type");
		}
		parse_contract_clauses(parser, m, false);
		if (parser_peek(parser, &peek) && token_is_op(&peek, "{")) {
			parse_error(parser, &peek, "an interface method has no body");
		}

		if (iface->nr_methods >= MAX_METHODS) {
			parse_error(parser, &m_name, "too many methods in interface");
		}
		iface->methods[iface->nr_methods++] = m;
	}

	parser->in_interface = false;

	if (iface->nr_methods == 0) {
		parse_error(parser, &name, "interface must declare at least one method");
	}
	return iface;
}

static void parse_type_conformance(struct parser *parser, struct type_decl *t)
{
	struct token peek;
	if (!parser_peek(parser, &peek) || !token_is_op(&peek, ":")) {
		return;
	}
	parser_next(parser, &peek);

	while (1) {
		struct token item;
		enum primitive_type prim;
		if (!parser_next(parser, &item) || item.type != TOKEN_IDENT ||
		    is_reserved_ident(item.value)) {
			parse_error(parser, &item,
			            "expected 'Free', 'Linear', interface, or effect name after ':'");
		}
		if (token_to_primitive_type(&item, &prim) || strcmp(item.value, "C") == 0) {
			parse_error(parser, &item, "a built-in type cannot be used in a ':' clause");
		}
		if (strcmp(item.value, "Free") == 0 ||
		    strcmp(item.value, "Linear") == 0) {
			if (t->universe_explicit) {
				parse_error(parser, &item, "duplicate universe annotation on type");
			}
			if (strcmp(item.value, "Free") == 0) {
				t->universe = UNIV_FREE;
			} else {
				t->universe = UNIV_LINEAR;
			}
			t->universe_explicit = true;
		} else {
			for (int i = 0; i < t->nr_interfaces; i++) {
				if (strcmp(t->interfaces[i], item.value) == 0) {
					parse_error(parser, &item, "duplicate interface or effect in ':' clause");
				}
			}
			if (t->nr_interfaces >= MAX_INTERFACE_BOUNDS) {
				parse_error(parser, &item, "too many interfaces or effects in ':' clause");
			}
			strcpy(t->interfaces[t->nr_interfaces], item.value);
			t->interface_lines[t->nr_interfaces] = item.line;
			t->interface_columns[t->nr_interfaces] = item.column;
			t->nr_interfaces++;
		}
		if (!parser_peek(parser, &peek) || !token_is_op(&peek, "+")) {
			break;
		}
		parser_next(parser, &peek);
	}
}

static void attach_synthesized_eq(struct parser *parser, struct token *at,
                                  struct type_decl *t, const char *self_name)
{
	int eq_idx = -1;
	for (int i = 0; i < t->nr_interfaces; i++) {
		if (strcmp(t->interfaces[i], "Eq") == 0) {
			eq_idx = i;
			break;
		}
	}
	if (eq_idx < 0) {
		return;
	}
	/* If the type defines a manual `eq` method, verify it against `Eq`
	 * rather than synthesizing a structural implementation. */
	for (int i = 0; i < t->nr_methods; i++) {
		if (strcmp(t->methods[i]->name, "eq") == 0) {
			return;
		}
	}
	if (t->kind == TYPE_KIND_ENUM) {
		for (int i = 0; i < t->nr_variants; i++) {
			if (strcmp(t->variants[i].name, "eq") == 0) {
				parse_error(parser, at,
				            "synthesized method 'eq' collides with variant name in enum");
			}
		}
	}
	if (t->nr_methods >= MAX_METHODS) {
		parse_error(parser, at, "too many methods in type");
	}
	t->derives_eq = true;
	t->derives_eq_line = t->interface_lines[eq_idx];
	t->derives_eq_column = t->interface_columns[eq_idx];

	struct function_decl *eq = function_decl__new();
	snprintf(eq->name, sizeof(eq->name), "eq");
	snprintf(eq->self_type, sizeof(eq->self_type), "%s", self_name);
	eq->has_self = true;
	eq->self_mut = false;
	eq->nr_params = 1;
	snprintf(eq->params[0].name, sizeof(eq->params[0].name), "other");
	eq->params[0].type.primitive = TYPE_STRUCT;
	snprintf(eq->params[0].type.struct_name, sizeof(eq->params[0].type.struct_name),
	         "%s", self_name);
	eq->params[0].is_borrow = true;
	eq->params[0].is_mut = false;
	eq->params[0].line = t->derives_eq_line;
	eq->params[0].column = t->derives_eq_column;
	eq->return_type.primitive = TYPE_BOOL;
	snprintf(eq->intrinsic, sizeof(eq->intrinsic), "derive_eq");
	eq->line = t->derives_eq_line;
	eq->column = t->derives_eq_column;
	t->methods[t->nr_methods++] = eq;
}

static struct type_decl *parse_struct_decl(struct parser *parser)
{
	struct type_decl *t = type_decl__new();
	t->kind = TYPE_KIND_STRUCT;
	t->nr_variants = 1;
	t->variants[0].has_payload = true;

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
		parse_error(parser, &name, "expected struct name");
	}
	if (is_reserved_ident(name.value) || is_builtin_region_name(name.value)) {
		parse_error(parser, &name, "invalid struct name");
	}
	strncpy(t->name, name.value, MAX_IDENT_LEN - 1);
	t->name[MAX_IDENT_LEN - 1] = '\0';
	t->line = name.line;
	t->column = name.column;

	t->nr_type_params = parse_type_params(parser, t->type_params);
	/* Inside a generic type, `self` has the type applied to its parameters. */
	char self_name[MAX_TYPE_NAME];
	identity_name(parser, &name, self_name, sizeof(self_name), t->name,
	              t->type_params, t->nr_type_params);

	parse_type_conformance(parser, t);
	parse_optional_intrinsic(parser, t->intrinsic, sizeof(t->intrinsic));

	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{' after struct name");
	}

	struct variant_decl *body = &t->variants[0];
	bool fields_done = false;
	bool methods_started = false;
	const char *saved_self = parser->self_type;
	parser->self_type = self_name;

	while (1) {
		struct token tok;
		if (!parser_next(parser, &tok)) {
			parse_error(parser, NULL, "expected field, invariant, method, or '}'");
		}
		if (token_is_op(&tok, "}")) {
			break;
		}

		if (token_is_ident(&tok, "invariant")) {
			if (methods_started) {
				parse_error(parser, &tok, "invariants must precede methods in struct");
			}
			if (t->nr_invariants >= MAX_CONTRACTS) {
				parse_error(parser, &tok, "too many 'invariant' clauses in struct");
			}
			bool saved_no_struct_literal = parser->no_struct_literal;
			bool saved_in_contract = parser->in_contract;
			parser->no_struct_literal = true;
			parser->in_contract = true;
			struct expression *inv = parse_expression(parser);
			parser->no_struct_literal = saved_no_struct_literal;
			parser->in_contract = saved_in_contract;
			if (!inv) {
				parse_error(parser, &tok, "expected expression after 'invariant'");
			}
			t->invariants[t->nr_invariants++] = inv;
			fields_done = true;
			continue;
		}

		if (token_is_ident(&tok, "fn") || token_is_ident(&tok, "unsafe")) {
			bool method_unsafe = false;
			if (token_is_ident(&tok, "unsafe")) {
				method_unsafe = true;
				struct token fn_tok;
				if (!parser_next(parser, &fn_tok) || !token_is_ident(&fn_tok, "fn")) {
					parse_error(parser, &fn_tok, "expected 'fn' after 'unsafe'");
				}
			}
			struct function_decl *method = parse_method(parser, self_name, method_unsafe);
			for (int i = 0; i < t->nr_methods; i++) {
				if (strcmp(t->methods[i]->name, method->name) == 0) {
					parse_error(parser, &tok, "duplicate method name in struct");
				}
			}
			if (t->nr_methods >= MAX_METHODS) {
				parse_error(parser, &tok, "too many methods in struct");
			}
			t->methods[t->nr_methods++] = method;
			fields_done = true;
			methods_started = true;
			continue;
		}

		if (fields_done) {
			parse_error(parser, &tok, "fields must precede invariants and methods in struct");
		}

		if (tok.type != TOKEN_IDENT) {
			parse_error(parser, &tok, "expected field name");
		}
		if (is_reserved_ident(tok.value)) {
			parse_error(parser, &tok, "invalid field name");
		}

		struct token colon;
		if (!parser_next(parser, &colon)) {
			parse_error(parser, NULL, "expected ':' after field name");
		}
		if (!token_is_op(&colon, ":")) {
			parse_error(parser, &colon, "expected ':' after field name");
		}

		if (body->nr_fields >= MAX_FIELDS) {
			parse_error(parser, &tok, "too many fields in struct");
		}

		struct field_decl *field = &body->fields[body->nr_fields];
		strncpy(field->name, tok.value, MAX_IDENT_LEN - 1);
		field->name[MAX_IDENT_LEN - 1] = '\0';
		for (int i = 0; i < body->nr_fields; i++) {
			if (strcmp(body->fields[i].name, field->name) == 0) {
				parse_error(parser, &tok, "duplicate field name in struct");
			}
		}
		field->line = tok.line;
		field->column = tok.column;
		field->type = parse_type_annotation(parser);
		body->nr_fields++;

		struct token sep;
		if (!parser_peek(parser, &sep)) {
			parse_error(parser, NULL, "expected ',' or '}'");
		}
		if (token_is_op(&sep, "}")) {
			parser_next(parser, &sep);
			break;
		}
		if (token_is_op(&sep, ",")) {
			parser_next(parser, &sep);
			continue;
		}
		if (token_is_ident(&sep, "fn") || token_is_ident(&sep, "unsafe") ||
		    token_is_ident(&sep, "invariant")) {
			/* No comma required between last field and first invariant/method. */
			continue;
		}
		parse_error(parser, &sep, "expected ',' or '}'");
	}

	parser->self_type = saved_self;
	attach_synthesized_eq(parser, &name, t, self_name);
	return t;
}

static struct type_decl *parse_enum_decl(struct parser *parser)
{
	struct type_decl *t = type_decl__new();
	t->kind = TYPE_KIND_ENUM;

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT) {
		parse_error(parser, &name, "expected enum name");
	}
	if (is_reserved_ident(name.value) || is_builtin_region_name(name.value)) {
		parse_error(parser, &name, "invalid enum name");
	}
	strncpy(t->name, name.value, MAX_IDENT_LEN - 1);
	t->name[MAX_IDENT_LEN - 1] = '\0';
	t->line = name.line;
	t->column = name.column;

	t->nr_type_params = parse_type_params(parser, t->type_params);
	char self_name[MAX_TYPE_NAME];
	identity_name(parser, &name, self_name, sizeof(self_name), t->name,
	              t->type_params, t->nr_type_params);

	parse_type_conformance(parser, t);
	parse_optional_intrinsic(parser, t->intrinsic, sizeof(t->intrinsic));

	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{' after enum name");
	}

	bool variants_done = false;
	const char *saved_self = parser->self_type;
	parser->self_type = self_name;

	while (1) {
		struct token tok;
		if (!parser_peek(parser, &tok)) {
			parse_error(parser, NULL, "expected variant, method, or '}'");
		}
		if (token_is_op(&tok, "}")) {
			parser_next(parser, &tok);
			break;
		}
		if (token_is_ident(&tok, "fn") || token_is_ident(&tok, "unsafe")) {
			parser_next(parser, &tok);
			bool method_unsafe = false;
			if (token_is_ident(&tok, "unsafe")) {
				method_unsafe = true;
				struct token fn_tok;
				if (!parser_next(parser, &fn_tok) || !token_is_ident(&fn_tok, "fn")) {
					parse_error(parser, &fn_tok, "expected 'fn' after 'unsafe'");
				}
			}
			struct function_decl *method = parse_method(parser, self_name, method_unsafe);
			for (int i = 0; i < t->nr_variants; i++) {
				if (strcmp(t->variants[i].name, method->name) == 0) {
					parse_error(parser, &tok, "method name collides with variant name");
				}
			}
			for (int i = 0; i < t->nr_methods; i++) {
				if (strcmp(t->methods[i]->name, method->name) == 0) {
					parse_error(parser, &tok, "duplicate method name in enum");
				}
			}
			if (t->nr_methods >= MAX_METHODS) {
				parse_error(parser, &tok, "too many methods in enum");
			}
			t->methods[t->nr_methods++] = method;
			variants_done = true;
			continue;
		}
		if (variants_done) {
			parse_error(parser, &tok, "variants must precede methods in enum");
		}
		if (tok.type != TOKEN_IDENT) {
			parse_error(parser, &tok, "expected variant name");
		}
		if (is_reserved_ident(tok.value)) {
			parse_error(parser, &tok, "invalid variant name");
		}
		parser_next(parser, &tok);
		for (int i = 0; i < t->nr_variants; i++) {
			if (strcmp(t->variants[i].name, tok.value) == 0) {
				parse_error(parser, &tok, "duplicate variant name in enum");
			}
		}
		if (t->nr_variants >= MAX_VARIANTS) {
			parse_error(parser, &tok, "too many variants in enum");
		}

		struct variant_decl *v = &t->variants[t->nr_variants];
		memset(v, 0, sizeof(*v));
		strncpy(v->name, tok.value, MAX_IDENT_LEN - 1);
		v->name[MAX_IDENT_LEN - 1] = '\0';

		struct token after_name;
		if (!parser_peek(parser, &after_name)) {
			parse_error(parser, NULL, "expected ',', '{', or '}'");
		}
		if (token_is_op(&after_name, "{")) {
			parser_next(parser, &after_name);
			v->has_payload = true;

			struct token first;
			if (!parser_peek(parser, &first)) {
				parse_error(parser, NULL, "expected field or '}'");
			}
			if (token_is_op(&first, "}")) {
				parser_next(parser, &first);
			} else {
				while (1) {
					struct token fname;
					if (!parser_next(parser, &fname) || fname.type != TOKEN_IDENT) {
						parse_error(parser, &fname, "expected field name");
					}
					if (is_reserved_ident(fname.value)) {
						parse_error(parser, &fname, "invalid field name");
					}
					for (int i = 0; i < v->nr_fields; i++) {
						if (strcmp(v->fields[i].name, fname.value) == 0) {
							parse_error(parser, &fname, "duplicate field name in variant");
						}
					}
					if (v->nr_fields >= MAX_FIELDS) {
						parse_error(parser, &fname, "too many fields in variant");
					}

					struct token colon;
					if (!parser_next(parser, &colon) || !token_is_op(&colon, ":")) {
						parse_error(parser, &colon, "expected ':' after field name");
					}

					struct field_decl *fd = &v->fields[v->nr_fields];
					strncpy(fd->name, fname.value, MAX_IDENT_LEN - 1);
					fd->name[MAX_IDENT_LEN - 1] = '\0';
					fd->line = fname.line;
					fd->column = fname.column;
					fd->type = parse_type_annotation(parser);
					v->nr_fields++;

					struct token sep;
					if (!parser_peek(parser, &sep)) {
						parse_error(parser, NULL, "expected ',' or '}'");
					}
					if (token_is_op(&sep, "}")) {
						parser_next(parser, &sep);
						break;
					}
					if (!token_is_op(&sep, ",")) {
						parse_error(parser, &sep, "expected ',' or '}'");
					}
					parser_next(parser, &sep);
					struct token maybe_close;
					if (!parser_peek(parser, &maybe_close)) {
						parse_error(parser, NULL, "expected field or '}'");
					}
					if (token_is_op(&maybe_close, "}")) {
						parser_next(parser, &maybe_close);
						break;
					}
				}
			}
		}

		t->nr_variants++;

		struct token sep;
		if (!parser_peek(parser, &sep)) {
			parse_error(parser, NULL, "expected ',', '}', or 'fn'");
		}
		if (token_is_op(&sep, "}")) {
			/* Top of loop consumes. */
			continue;
		}
		if (token_is_ident(&sep, "fn") || token_is_ident(&sep, "unsafe")) {
			/* No comma required between last variant and first method. */
			continue;
		}
		if (!token_is_op(&sep, ",")) {
			parse_error(parser, &sep, "expected ',', '}', or 'fn'");
		}
		parser_next(parser, &sep);
	}

	parser->self_type = saved_self;
	if (t->nr_variants == 0) {
		parse_error(parser, &name, "enum must declare at least one variant");
	}
	attach_synthesized_eq(parser, &name, t, self_name);

	return t;
}

static struct const_decl *parse_const_decl(struct parser *parser)
{
	struct const_decl *cd = const_decl__new();

	struct token name;
	if (!parser_next(parser, &name) || name.type != TOKEN_IDENT ||
	    is_reserved_ident(name.value)) {
		parse_error(parser, &name, "expected constant name");
	}
	strncpy(cd->name, name.value, MAX_IDENT_LEN - 1);
	cd->name[MAX_IDENT_LEN - 1] = '\0';
	cd->line = name.line;
	cd->column = name.column;

	struct token colon;
	if (!parser_next(parser, &colon) || !token_is_op(&colon, ":")) {
		parse_error(parser, &colon, "expected ':' and type annotation in const declaration");
	}
	cd->type = parse_type_annotation(parser);

	struct token equals;
	if (!parser_next(parser, &equals) || !token_is_op(&equals, "=")) {
		parse_error(parser, &equals, "expected '=' in const declaration");
	}

	cd->initializer = parse_expression(parser);
	if (!cd->initializer) {
		parse_error(parser, NULL, "expected initializer expression in const declaration");
	}

	struct token maybe_semi;
	if (parser_peek(parser, &maybe_semi) && token_is_op(&maybe_semi, ";")) {
		parser_next(parser, &maybe_semi);
	}

	return cd;
}

static void parse_export_decl(struct parser *parser, struct module *mod, struct token *kw)
{
	if (mod->has_export) {
		parse_error(parser, kw, "duplicate 'export' declaration in module");
	}
	mod->has_export = true;

	struct token open;
	if (!parser_next(parser, &open) || !token_is_op(&open, "{")) {
		parse_error(parser, &open, "expected '{' after 'export'");
	}

	while (1) {
		struct token tok;
		if (!parser_next(parser, &tok)) {
			parse_error(parser, NULL, "expected export item or '}'");
		}
		if (token_is_op(&tok, "}")) {
			break;
		}
		if (tok.type != TOKEN_IDENT || is_reserved_ident(tok.value)) {
			parse_error(parser, &tok, "expected exported declaration name");
		}

		char member[MAX_IDENT_LEN] = "";
		struct token next;
		if (!parser_peek(parser, &next)) {
			parse_error(parser, NULL, "expected ',', '.', or '}'");
		}
		if (token_is_op(&next, ".")) {
			parser_next(parser, &next);
			struct token m;
			if (!parser_next(parser, &m) || m.type != TOKEN_IDENT ||
			    is_reserved_ident(m.value)) {
				parse_error(parser, &m, "expected method name after '.'");
			}
			strncpy(member, m.value, sizeof(member) - 1);
			member[sizeof(member) - 1] = '\0';
		}

		module__add_export(mod, tok.value, member, tok.line, tok.column);

		struct token sep;
		if (!parser_next(parser, &sep)) {
			parse_error(parser, NULL, "expected ',' or '}'");
		}
		if (token_is_op(&sep, "}")) {
			break;
		}
		if (!token_is_op(&sep, ",")) {
			parse_error(parser, &sep, "expected ',' or '}'");
		}
	}
}

static struct module *parse_with_mode(struct stream *stream, bool is_prelude)
{
	struct parser parser = {
		.stream = stream,
		.nr_lookahead = 0,
		.import_c = false,
		.has_c_headers = false,
		.is_prelude = is_prelude,
		.no_struct_literal = false,
		.in_ensures = false,
		.in_old = false,
		.loop_depth = 0,
		.fn_returns_value = false,
	};

	struct module *mod = module__new();
	struct token token;

	while (parser_next(&parser, &token)) {
		if (token.type == TOKEN_EOF) {
			break;
		}

		if (token_is_ident(&token, "fn") || token_is_ident(&token, "unsafe")) {
			bool fn_unsafe = false;
			if (token_is_ident(&token, "unsafe")) {
				fn_unsafe = true;
				struct token fn_tok;
				if (!parser_next(&parser, &fn_tok) || !token_is_ident(&fn_tok, "fn")) {
					parse_error(&parser, &fn_tok, "expected 'fn' after 'unsafe'");
				}
			}
			struct function_decl *func = parse_function(&parser, fn_unsafe);
			module__add_function(mod, func);
			continue;
		}
		if (token_is_ident(&token, "struct")) {
			struct type_decl *t = parse_struct_decl(&parser);
			if (module__has_type(mod, t->name)) {
				error("duplicate type '%s'", t->name);
			}
			module__add_type(mod, t);
			continue;
		}
		if (token_is_ident(&token, "enum")) {
			struct type_decl *t = parse_enum_decl(&parser);
			if (module__has_type(mod, t->name)) {
				error("duplicate type '%s'", t->name);
			}
			module__add_type(mod, t);
			continue;
		}
		if (token_is_ident(&token, "effect")) {
			struct effect_decl *e = parse_effect_decl(&parser);
			if (module__lookup_effect(mod, e->name)) {
				error("%s:%d:%d: error: duplicate effect '%s'",
				      stream->path, e->line, e->column, e->name);
			}
			module__add_effect(mod, e);
			continue;
		}
		if (token_is_ident(&token, "interface")) {
			struct interface_decl *iface = parse_interface_decl(&parser);
			if (module__lookup_interface(mod, iface->name)) {
				error("%s:%d:%d: error: duplicate interface '%s'",
				      stream->path, iface->line, iface->column, iface->name);
			}
			module__add_interface(mod, iface);
			continue;
		}
		if (token_is_ident(&token, "const")) {
			struct const_decl *cd = parse_const_decl(&parser);
			if (module__lookup_const(mod, cd->name)) {
				error("%s:%d:%d: error: duplicate const '%s'",
				      stream->path, cd->line, cd->column, cd->name);
			}
			module__add_const(mod, cd);
			continue;
		}
		if (token_is_ident(&token, "export")) {
			parse_export_decl(&parser, mod, &token);
			continue;
		}
		if (token_is_ident(&token, "import")) {
			struct token import_name;
			struct token maybe_semi;

			if (!parser_next(&parser, &import_name) || import_name.type != TOKEN_IDENT) {
				parse_error(&parser, &import_name, "expected module name after import");
			}
			if (token_is_ident(&import_name, "unsafe")) {
				struct token dot;
				if (parser_peek(&parser, &dot) && token_is_op(&dot, ".")) {
					parse_error(&parser, &import_name,
					            "'unsafe' is a built-in namespace and cannot have submodules");
				}
				parser.import_unsafe = true;
				mod->import_unsafe = true;
				if (parser_peek(&parser, &maybe_semi) && token_is_op(&maybe_semi, ";")) {
					parser_next(&parser, &maybe_semi);
				}
				continue;
			}
			if (is_reserved_ident(import_name.value)) {
				parse_error(&parser, &import_name, "expected module name after import");
			}
			/* `import a.b.c` names the module in a/b/c.hm. */
			char dotted[MAX_IMPORT_LEN];
			if (strlen(import_name.value) >= sizeof(dotted)) {
				parse_error(&parser, &import_name, "module name is too long");
			}
			strcpy(dotted, import_name.value);
			struct token dot;
			while (parser_peek(&parser, &dot) && token_is_op(&dot, ".")) {
				struct token part;
				parser_next(&parser, &dot);
				if (!parser_next(&parser, &part) || part.type != TOKEN_IDENT ||
				    is_reserved_ident(part.value)) {
					parse_error(&parser, &part, "expected module name after '.'");
				}
				if (strlen(dotted) + strlen(part.value) + 2 > sizeof(dotted)) {
					parse_error(&parser, &part, "module name is too long");
				}
				strcat(dotted, ".");
				strcat(dotted, part.value);
			}
			if (strcmp(dotted, "C") == 0) {
				parser.import_c = true;
				mod->import_c = true;
				struct token maybe_hdr;
				if (parser_peek(&parser, &maybe_hdr) && maybe_hdr.type == TOKEN_STRING) {
					parser_next(&parser, &maybe_hdr);
					if (!maybe_hdr.value[0]) {
						parse_error(&parser, &maybe_hdr,
						            "empty C header name in 'import C'");
					}
					parser.has_c_headers = true;
					module__add_c_header(mod, maybe_hdr.value, "");
				}
			} else if (strncmp(dotted, "C.", 2) == 0) {
				parse_error(&parser, &import_name,
				            "'C' is a built-in namespace and cannot have submodules");
			} else {
				module__add_import(mod, dotted);
			}

			if (!parser_peek(&parser, &maybe_semi)) {
				continue;
			}
			if (token_is_op(&maybe_semi, ";")) {
				parser_next(&parser, &maybe_semi);
			}
			continue;
		}

		parse_error(&parser, &token, "expected top-level declaration");
	}

	return mod;
}

struct module *parse(struct stream *stream)
{
	return parse_with_mode(stream, false);
}

struct module *parse_prelude(struct stream *stream)
{
	return parse_with_mode(stream, true);
}

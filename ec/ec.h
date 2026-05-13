#ifndef EC_H
#define EC_H

#include <stdbool.h>
#include <stdio.h>

#define MAX_IDENT_LEN 64
#define MAX_STRING_LEN 1024
#define MAX_ARGS 16
#define MAX_FIELDS 64
#define MAX_METHODS 32
#define MAX_LOCALS 64

_Noreturn void error(const char *fmt, ...);

enum primitive_type {
	TYPE_BOOL,
	TYPE_I8,
	TYPE_I16,
	TYPE_I32,
	TYPE_I64,
	TYPE_ISIZE,
	TYPE_U8,
	TYPE_U16,
	TYPE_U32,
	TYPE_U64,
	TYPE_USIZE,
	TYPE_C_CHAR,
	TYPE_C_SCHAR,
	TYPE_C_UCHAR,
	TYPE_C_SHORT,
	TYPE_C_USHORT,
	TYPE_C_INT,
	TYPE_C_UINT,
	TYPE_C_LONG,
	TYPE_C_ULONG,
	TYPE_C_LONGLONG,
	TYPE_C_ULONGLONG,
	TYPE_C_SIZET,
	TYPE_C_PTRDIFFT,
	TYPE_C_FLOAT,
	TYPE_C_DOUBLE,
	TYPE_STRUCT,
};

struct type_ref {
	enum primitive_type primitive;
	char struct_name[MAX_IDENT_LEN];
};

/* ======================================================================== */
/* Token stream                                                             */
/* ======================================================================== */

struct stream {
	FILE *input;
	char *path;
	int line;
	int column;
};

struct stream *stream__open(const char *path);
int stream__getc(struct stream *stream);
void stream__ungetc(struct stream *stream, int ch);
void stream__close(struct stream *stream);

/* ======================================================================== */
/* AST                                                                      */
/* ======================================================================== */

enum expression_type {
	EXPR_IDENT,
	EXPR_STRING,
	EXPR_INTEGER,
	EXPR_BOOL,
	EXPR_UNARY,
	EXPR_BINARY,
	EXPR_CALL,
	EXPR_STRUCT_LITERAL,
	EXPR_FIELD_ACCESS,
};

struct ident_expression {
	char name[MAX_IDENT_LEN];
};

struct string_expression {
	char value[MAX_STRING_LEN];
};

struct integer_expression {
	unsigned long long value;
};

struct bool_expression {
	bool value;
};

struct unary_expression {
	char op[3];
	struct expression *operand;
};

struct binary_expression {
	char op[3];
	struct expression *left;
	struct expression *right;
};

struct call_expression {
	struct expression *callee;
	int argc;
	struct expression *args[MAX_ARGS];
};

struct field_init {
	char name[MAX_IDENT_LEN];
	struct expression *value;
};

struct struct_literal_expression {
	char type_name[MAX_IDENT_LEN];
	int nr_fields;
	struct field_init fields[MAX_FIELDS];
};

struct field_access_expression {
	struct expression *object;
	char field_name[MAX_IDENT_LEN];
};

struct expression {
	int type;
	union {
		struct ident_expression ident_expression;
		struct string_expression string_expression;
		struct integer_expression integer_expression;
		struct bool_expression bool_expression;
		struct unary_expression unary_expression;
		struct binary_expression binary_expression;
		struct call_expression call_expression;
		struct struct_literal_expression struct_literal_expression;
		struct field_access_expression field_access_expression;
	};
};

struct expression *expression__new(void);
void expression__delete(struct expression *expr);

enum statement_type {
	STMT_LET,
	STMT_IF,
	STMT_RETURN,
	STMT_EXPRESSION,
};

struct let_statement {
	char name[MAX_IDENT_LEN];
	struct expression *initializer;
};

struct expression_statement {
	struct expression *expr;
};

struct return_statement {
	struct expression *expr;
};

struct if_statement {
	struct expression *condition;
	struct statement *then_body;
	struct statement *else_body;
};

struct function_param {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
};

struct statement {
	int type;
	struct statement *next;
	union {
		struct let_statement let_statement;
		struct if_statement if_statement;
		struct return_statement return_statement;
		struct expression_statement expression_statement;
	};
};

struct statement *statement__new(void);
void statement__delete(struct statement *stmt);

struct function_decl {
	char name[MAX_IDENT_LEN];
	int nr_params;
	struct function_param params[MAX_ARGS];
	struct type_ref return_type;
	struct statement *body;
	bool has_self;
	char self_type[MAX_IDENT_LEN];
};

struct function_decl *function_decl__new(void);
void function_decl__delete(struct function_decl *f);

struct field_decl {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
};

struct struct_decl {
	char name[MAX_IDENT_LEN];
	int nr_fields;
	struct field_decl fields[MAX_FIELDS];
	int nr_methods;
	struct function_decl *methods[MAX_METHODS];
};

struct struct_decl *struct_decl__new(void);
void struct_decl__delete(struct struct_decl *s);

struct import_decl {
	char name[MAX_IDENT_LEN];
};

struct module {
	char path[256];
	bool import_c;
	struct import_decl *imports;
	int nr_imports;
	struct function_decl **functions;
	int nr_functions;
	struct struct_decl **structs;
	int nr_structs;
};

struct module *module__new(void);
void module__delete(struct module *mod);
void module__add_function(struct module *mod, struct function_decl *func);
void module__add_import(struct module *mod, const char *name);
void module__add_struct(struct module *mod, struct struct_decl *s);

/* ======================================================================== */
/* Parser                                                                   */
/* ======================================================================== */

struct module *parse(struct stream *stream);

/* ======================================================================== */
/* Emitter                                                                  */
/* ======================================================================== */

void emit_module(struct module *mod, FILE *out);

#endif

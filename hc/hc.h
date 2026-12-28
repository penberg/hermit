#ifndef HC_H
#define HC_H

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#define MAX_IDENT_LEN 64
/*
 * A type or function name. An instantiation of a generic declaration is
 * named by its declaration and its type arguments, as in `Pair<u8,Option<bool>>`,
 * so these names are longer than an identifier.
 */
#define MAX_TYPE_NAME 256
#define MAX_TYPE_PARAMS 8
#define MAX_IMPORT_LEN 256
/*
 * Headroom for mangled local names ("<ident>__l<id>") so two shadowed
 * bindings with long source names don't collide after snprintf truncation.
 */
#define MAX_C_NAME_LEN (MAX_IDENT_LEN + 32)
#define MAX_STRING_LEN 1024
#define MAX_ARGS 16
#define MAX_FIELDS 64
#define MAX_METHODS 32
#define MAX_LOCALS 64
#define MAX_VARIANTS 32
#define MAX_EFFECTS 16
#define MAX_OPERATIONS 32
#define MAX_INTERFACE_BOUNDS 8
#define MAX_CONTRACTS 16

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
	TYPE_C_BOOL,
	TYPE_C_STR,
	TYPE_STRUCT,
	/* The return type of a function that declares none. Not nameable in source. */
	TYPE_VOID,
	/* Checker only: an expression whose type the checker does not determine. */
	TYPE_UNKNOWN,
	/* Checker only: an integer literal, which takes its type from context. */
	TYPE_INT_LITERAL,
	/* Checker only: a string literal, which unifies with C.Str or print(). */
	TYPE_STRING_LITERAL,
};

struct type_ref {
	enum primitive_type primitive;
	char struct_name[MAX_TYPE_NAME];
};

/* Ordered by strictness: a type takes the strictest universe among its fields. */
enum universe {
	UNIV_FREE,
	UNIV_LINEAR,
};

/*
 * A type parameter of a generic declaration. The bound is the strictest
 * universe a type argument may have; an unbounded parameter is Linear.
 */
struct type_param {
	char name[MAX_IDENT_LEN];
	bool is_region;
	enum universe bound;
	int nr_interfaces;
	char interfaces[MAX_INTERFACE_BOUNDS][MAX_IDENT_LEN];
	int interface_lines[MAX_INTERFACE_BOUNDS];
	int interface_columns[MAX_INTERFACE_BOUNDS];
	int line;
	int column;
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
	EXPR_CAST,
	EXPR_BINARY,
	EXPR_CALL,
	EXPR_STRUCT_LITERAL,
	EXPR_ENUM_CONSTRUCTOR,
	EXPR_FIELD_ACCESS,
	EXPR_ARRAY_LITERAL,
	EXPR_INDEX,
	EXPR_OLD,
};

struct old_expression {
	struct expression *operand;
};

struct ident_expression {
	char name[MAX_TYPE_NAME];
};

struct string_expression {
	char value[MAX_STRING_LEN];
	/* Set by the checker when this literal unifies with `C.Str`. */
	bool is_c_str;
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
	/* Set by the checker for `~`: the integer type the complement operates at. */
	bool has_op_type;
	struct type_ref op_type;
};

/* `operand as type` */
struct cast_expression {
	struct expression *operand;
	struct type_ref type;
};

struct binary_expression {
	char op[3];
	struct expression *left;
	struct expression *right;
	/* Set by the checker for bitwise and shift ops: the integer type they operate at. */
	bool has_op_type;
	struct type_ref op_type;
};

struct call_expression {
	struct expression *callee;
	int argc;
	struct expression *args[MAX_ARGS];
	/* Set by the parser on `unsafe <call>` expressions. */
	bool is_unsafe;
	/* Set by the checker on `bitcast(x)` and `forget(x)` calls. */
	bool is_bitcast;
	bool is_forget;
	struct type_ref bitcast_from;
	struct type_ref bitcast_to;
	/* Set by the checker on imported C function/zeroed calls. */
	bool is_c_call;
	bool is_c_zeroed;
	struct type_ref c_ret_type;
};

struct field_init {
	char name[MAX_IDENT_LEN];
	struct expression *value;
};

struct struct_literal_expression {
	char type_name[MAX_TYPE_NAME];
	int nr_fields;
	struct field_init fields[MAX_FIELDS];
};

struct enum_constructor_expression {
	char enum_name[MAX_TYPE_NAME];
	char variant_name[MAX_IDENT_LEN];
	int nr_fields;
	struct field_init fields[MAX_FIELDS];
};

struct field_access_expression {
	struct expression *object;
	char field_name[MAX_IDENT_LEN];
	/* Set by the checker on C header constants and global variables (`C.NAME`). */
	bool is_c_value;
	struct type_ref c_value_type;
	/* Set by the checker when the object is a C struct or union, whose
	 * fields keep their C names in the generated code. */
	bool is_c_field;
};

struct array_literal_expression {
	bool is_repeat;
	struct expression **elements;
	int nr_elements;
	struct expression *repeat_value;
	struct expression *repeat_len_expr;
	/* Set by the checker: resolved array type `[T;N]`, element type `T`, and length `N`. */
	struct type_ref array_type;
	struct type_ref elem_type;
	uint64_t array_len;
};

struct index_expression {
	struct expression *object;
	struct expression *index;
	/* Set by the checker: element type and array length. */
	struct type_ref elem_type;
	uint64_t array_len;
	/* Set by the checker when `object` is a raw C array (C struct field or C global). */
	bool is_c_array;
};

struct expression {
	int type;
	int line;
	int column;
	union {
		struct ident_expression ident_expression;
		struct string_expression string_expression;
		struct integer_expression integer_expression;
		struct bool_expression bool_expression;
		struct unary_expression unary_expression;
		struct cast_expression cast_expression;
		struct binary_expression binary_expression;
		struct call_expression call_expression;
		struct struct_literal_expression struct_literal_expression;
		struct enum_constructor_expression enum_constructor_expression;
		struct field_access_expression field_access_expression;
		struct array_literal_expression array_literal_expression;
		struct index_expression index_expression;
		struct old_expression old_expression;
	};
};

struct expression *expression__new(void);
void expression__delete(struct expression *expr);

enum statement_type {
	STMT_LET,
	STMT_VAR,
	STMT_ASSIGN,
	STMT_IF,
	STMT_WHILE,
	STMT_BREAK,
	STMT_CONTINUE,
	STMT_MATCH,
	STMT_WITH,
	STMT_RETURN,
	STMT_EXPRESSION,
};

/*
 * Shared body for let and var declarations — they differ only in mutability,
 * which is encoded by the enclosing statement's `type` (STMT_LET vs STMT_VAR).
 */
struct binding_statement {
	char name[MAX_IDENT_LEN];
	/* The `: type` annotation, if the declaration has one. */
	bool has_type;
	struct type_ref type;
	struct expression *initializer;
};

struct assign_statement {
	struct expression *lhs;
	struct expression *rhs;
	int line;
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

struct while_statement {
	struct expression *condition;
	int nr_invariants;
	struct expression *invariants[MAX_CONTRACTS];
	struct statement *body;
};

struct field_binding {
	char field_name[MAX_IDENT_LEN];
	char binding_name[MAX_IDENT_LEN];
};

struct match_arm {
	char variant_name[MAX_TYPE_NAME];
	bool is_array_pattern;
	bool has_bindings;
	bool has_rest;
	int nr_bindings;
	struct field_binding bindings[MAX_FIELDS];
	struct statement *body;
};

struct match_statement {
	struct expression *subject;
	int nr_arms;
	struct match_arm arms[MAX_VARIANTS];
};

/* One `binding: Effect` pair of a `with` statement. */
struct handler_binding {
	char effect[MAX_IDENT_LEN];
	char binding[MAX_IDENT_LEN];
	int line;
	int column;
};

/* One `name = &target` or `name = &!target` borrow of a `with` statement. */
struct borrow_binding {
	char name[MAX_IDENT_LEN];
	bool is_mut;
	struct expression *target;
	/* Set by the checker to the resolved type of `target`. */
	struct type_ref type;
	int line;
	int column;
};

struct with_statement {
	int nr_handlers;
	struct handler_binding handlers[MAX_EFFECTS];
	int nr_borrows;
	struct borrow_binding borrows[MAX_EFFECTS];
	struct statement *body;
};

struct function_param {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
	bool is_borrow;
	bool is_mut;
	/* Non-empty for `&T in R` / `&!T in R`. */
	char region[MAX_IDENT_LEN];
	int line;
	int column;
};

struct statement {
	int type;
	int line;
	int column;
	struct statement *next;
	union {
		struct binding_statement binding_statement;
		struct assign_statement assign_statement;
		struct if_statement if_statement;
		struct while_statement while_statement;
		struct match_statement match_statement;
		struct with_statement with_statement;
		struct return_statement return_statement;
		struct expression_statement expression_statement;
	};
};

struct statement *statement__new(void);
void statement__delete(struct statement *stmt);

/* One effect named in a function's effect clause. */
struct effect_ref {
	char name[MAX_IDENT_LEN];
	int line;
	int column;
};

/* ======================================================================== */
/* C header imports (`import C "<header.h>"`)                               */
/* ======================================================================== */

struct c_header_import {
	char header[MAX_IMPORT_LEN];
	char dir[PATH_MAX];
	char resolved[PATH_MAX];
};

enum c_const_kind {
	C_CONST_INT,
	C_CONST_FLOAT,
	C_CONST_STR,
};

struct c_const_decl {
	char name[MAX_IDENT_LEN];
	enum c_const_kind kind;
	struct type_ref type;
};

struct c_var_decl {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
};

struct c_type_alias {
	char name[MAX_IDENT_LEN];
	struct type_ref target;
};

struct c_func_decl {
	char name[MAX_IDENT_LEN];
	int nr_params;
	struct type_ref params[MAX_ARGS];
	struct type_ref return_type;
	bool is_variadic;
	bool unsupported;
};

struct c_field_decl {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
};

struct c_record_decl {
	char name[MAX_IDENT_LEN];
	char c_spelling[MAX_TYPE_NAME];
	bool is_union;
	bool is_opaque;
	int nr_fields;
	struct c_field_decl *fields;
};

struct c_env {
	struct c_header_import *headers;
	int nr_headers;
	struct c_func_decl *funcs;
	int nr_funcs;
	struct c_record_decl *records;
	int nr_records;
	struct c_type_alias *aliases;
	int nr_aliases;
	struct c_const_decl *consts;
	int nr_consts;
	struct c_var_decl *vars;
	int nr_vars;
};

struct c_env *c_env__load(const struct c_header_import *headers, int nr_headers,
                          char *const *cflags, int nr_cflags);
void c_env__delete(struct c_env *env);
const struct c_func_decl *c_env__lookup_func(const struct c_env *env, const char *name);
const struct c_record_decl *c_env__lookup_record(const struct c_env *env, const char *name);
const struct c_type_alias *c_env__lookup_alias(const struct c_env *env, const char *name);
const struct c_const_decl *c_env__lookup_const(const struct c_env *env, const char *name);
const struct c_var_decl *c_env__lookup_var(const struct c_env *env, const char *name);
void c_env__inspect(const struct c_env *env, const char *filter, FILE *out);

struct function_decl {
	char name[MAX_TYPE_NAME];
	char path[256];
	int line;
	int column;
	int nr_params;
	struct function_param params[MAX_ARGS];
	struct type_ref return_type;
	char return_name[MAX_IDENT_LEN];
	int return_name_line;
	int return_name_column;
	int nr_effects;
	struct effect_ref effects[MAX_EFFECTS];
	int nr_requires;
	struct expression *requires[MAX_CONTRACTS];
	int nr_ensures;
	struct expression *ensures[MAX_CONTRACTS];
	struct statement *body;
	bool has_self;
	bool self_mut;
	char self_region[MAX_IDENT_LEN];
	char self_type[MAX_TYPE_NAME];
	/* Whether the module declaring this function imported `C`. */
	bool import_c;
	/* Imported C header declarations visible in this function's module, if any. */
	struct c_env *c_env;
	/* Whether the module declaring this function imported `unsafe`. */
	bool import_unsafe;
	/* Whether calling this function requires `unsafe` (and `import unsafe`). */
	bool is_unsafe;
	/* Whether referencing this function requires `import unsafe` (prelude/unsafe.hm). */
	bool requires_import_unsafe;
	/* Whether this function or method is exported by its defining module. */
	bool exported;
	/* Non-empty for compiler-intrinsic functions/methods declared in prelude/. */
	char intrinsic[MAX_IDENT_LEN];
	/* Set on compiler-synthesized array methods that are only lowered if used. */
	bool is_synthesized;
	bool used;
	/* A generic function has type parameters and is never emitted itself. */
	int nr_type_params;
	struct type_param type_params[MAX_TYPE_PARAMS];
	/* Set on an instantiation of a generic function. */
	bool is_instance;
	/*
	 * Set on an instantiation whose type arguments mention the type
	 * parameters of the generic declaration `scope`. It exists only while
	 * that declaration is checked, and has no body.
	 */
	const void *scope;
	bool checked;
};

struct function_decl *function_decl__new(void);
void function_decl__delete(struct function_decl *f);

struct field_decl {
	char name[MAX_IDENT_LEN];
	struct type_ref type;
	int line;
	int column;
};

/*
 * A variant_decl carries one shape of a type: for an enum, each variant is a
 * named alternative (unit or record); for a struct, variants[0] is the single
 * unnamed shape that holds the struct's fields.
 */
struct variant_decl {
	char name[MAX_IDENT_LEN];
	bool has_payload;
	int nr_fields;
	struct field_decl fields[MAX_FIELDS];
};

enum type_kind {
	TYPE_KIND_STRUCT,
	TYPE_KIND_ENUM,
};

struct type_decl {
	char name[MAX_TYPE_NAME];
	char path[256];
	int line;
	int column;
	enum type_kind kind;
	enum universe universe;
	bool universe_explicit;
	/* Whether the module declaring this type imported `unsafe`. */
	bool import_unsafe;
	/* Imported C header declarations visible in this type's module, if any. */
	struct c_env *c_env;
	/* Set on types imported from a C header via `import C "<header>"`. */
	bool is_c_type;
	bool is_c_union;
	bool is_c_opaque;
	char c_spelling[MAX_TYPE_NAME];
	/* Whether referencing this type requires `import unsafe` (prelude/unsafe.hm). */
	bool requires_import_unsafe;
	/* Whether this type is exported by its defining module. */
	bool exported;
	bool derives_eq;
	int derives_eq_line;
	int derives_eq_column;
	/* Non-empty for opaque compiler-backed types declared in prelude/. */
	char intrinsic[MAX_IDENT_LEN];
	/* Set on fixed-size array types `[T; N]`. */
	bool is_array;
	struct type_ref array_elem;
	uint64_t array_len;
	/* A generic type has type parameters and is never emitted itself. */
	int nr_type_params;
	struct type_param type_params[MAX_TYPE_PARAMS];
	/* The concrete type arguments of an instantiation, in declaration order. */
	int nr_type_args;
	struct type_ref type_args[MAX_TYPE_PARAMS];
	/* The generic declaration this type instantiates, if it is an instantiation. */
	struct type_decl *generic;
	/* Stands for a type or region parameter while its generic declaration is checked. */
	bool is_param;
	bool is_region;
	/* Interface bounds of a type parameter, or interfaces/effects declared on a struct/enum. */
	int nr_interfaces;
	char interfaces[MAX_INTERFACE_BOUNDS][MAX_IDENT_LEN];
	int interface_lines[MAX_INTERFACE_BOUNDS];
	int interface_columns[MAX_INTERFACE_BOUNDS];
	/*
	 * Set on a type parameter, and on an instantiation whose type arguments
	 * mention one: the generic declaration it belongs to. Such a type exists
	 * only while that declaration is checked.
	 */
	const void *scope;
	bool checked;
	int nr_variants;
	struct variant_decl variants[MAX_VARIANTS];
	int nr_invariants;
	struct expression *invariants[MAX_CONTRACTS];
	int nr_methods;
	struct function_decl *methods[MAX_METHODS];
};

struct type_decl *type_decl__new(void);
void type_decl__delete(struct type_decl *t);

/*
 * An effect is a named set of operations. Each operation is a function
 * signature without a body, so it reuses function_decl with a NULL body.
 */
struct effect_decl {
	char name[MAX_IDENT_LEN];
	char path[256];
	int line;
	int column;
	/* Whether the module declaring this effect imported `unsafe`. */
	bool import_unsafe;
	struct c_env *c_env;
	/* Whether this effect is exported by its defining module. */
	bool exported;
	int nr_operations;
	struct function_decl *operations[MAX_OPERATIONS];
};

struct effect_decl *effect_decl__new(void);
void effect_decl__delete(struct effect_decl *e);
struct function_decl *effect_decl__lookup_operation(struct effect_decl *e, const char *name);

/*
 * An interface is a named set of method signatures. Each method is a
 * function signature without a body, so it reuses function_decl with a NULL body.
 */
struct interface_decl {
	char name[MAX_IDENT_LEN];
	char path[256];
	int line;
	int column;
	/* Whether the module declaring this interface imported `unsafe`. */
	bool import_unsafe;
	struct c_env *c_env;
	/* Whether this interface is exported by its defining module. */
	bool exported;
	int nr_methods;
	struct function_decl *methods[MAX_METHODS];
};

struct interface_decl *interface_decl__new(void);
void interface_decl__delete(struct interface_decl *iface);
struct function_decl *interface_decl__lookup_method(struct interface_decl *iface, const char *name);

enum const_val_kind {
	CONST_VAL_NONE,
	CONST_VAL_BOOL,
	CONST_VAL_INT,
	CONST_VAL_FLOAT,
	CONST_VAL_STRUCT,
	CONST_VAL_ENUM,
	CONST_VAL_ARRAY,
};

struct const_val {
	enum const_val_kind kind;
	bool bool_val;
	enum primitive_type int_type;
	uint64_t u64;
	int64_t i64;
	bool is_signed;
	int bits;
	double float_val;
	struct type_decl *type_decl;
	int variant_idx;
	bool is_repeat;
	uint64_t array_len;
	int nr_fields;
	struct const_val *fields;
};

struct const_decl {
	char name[MAX_IDENT_LEN];
	char path[256];
	int line;
	int column;
	struct type_ref type;
	struct expression *initializer;
	bool import_c;
	bool import_unsafe;
	bool exported;
	/* 0 = unchecked, 1 = checking (cycle detection), 2 = checked. */
	int check_state;
	struct const_val val;
};

struct const_decl *const_decl__new(void);
void const_decl__delete(struct const_decl *cd);
void const_val__free(struct const_val *val);
struct const_val const_val__clone(const struct const_val *val);

/* `name` is the dotted module name as written, such as `compiler.parse`. */
struct import_decl {
	char name[MAX_IMPORT_LEN];
};

/* One entry in a module's `export { ... }` declaration (`Name` or `Type.method`). */
struct export_item {
	char name[MAX_IDENT_LEN];
	char member[MAX_IDENT_LEN];
	int line;
	int column;
};

struct module {
	char path[256];
	bool import_c;
	bool import_unsafe;
	struct c_header_import *c_headers;
	int nr_c_headers;
	struct c_env *c_env;
	struct c_env **c_envs;
	int nr_c_envs;
	bool has_export;
	struct export_item *exports;
	int nr_exports;
	struct import_decl *imports;
	int nr_imports;
	struct function_decl **functions;
	int nr_functions;
	struct type_decl **types;
	int nr_types;
	struct effect_decl **effects;
	int nr_effects;
	struct interface_decl **interfaces;
	int nr_interfaces;
	struct const_decl **consts;
	int nr_consts;
	/* Lowered C struct name for `Slice<u8, ...>`, if instantiated. */
	char slice_u8_type[MAX_TYPE_NAME];
};

struct module *module__new(void);
void module__delete(struct module *mod);
void module__add_function(struct module *mod, struct function_decl *func);
void module__add_import(struct module *mod, const char *name);
void module__add_c_header(struct module *mod, const char *header, const char *dir);
void module__add_c_env(struct module *mod, struct c_env *env);
void module__add_export(struct module *mod, const char *name, const char *member,
                        int line, int column);
void module__add_type(struct module *mod, struct type_decl *t);
bool module__has_type(struct module *mod, const char *name);
void module__add_effect(struct module *mod, struct effect_decl *e);
struct effect_decl *module__lookup_effect(struct module *mod, const char *name);
void module__add_interface(struct module *mod, struct interface_decl *iface);
struct interface_decl *module__lookup_interface(struct module *mod, const char *name);
void module__add_const(struct module *mod, struct const_decl *cd);
struct const_decl *module__lookup_const(struct module *mod, const char *name);

/* Pool of unevaluated array length expressions from `[T; expr]` types. */
struct array_len_entry {
	struct expression *expr;
	char path[256];
	bool import_c;
	bool import_unsafe;
};

int array_len_expr__register(struct expression *expr, const char *path,
                             bool import_c, bool import_unsafe);
const struct array_len_entry *array_len_expr__get(int id);

bool type_ref__equal(const struct type_ref *a, const struct type_ref *b);
/* Whether a primitive or C ABI type conforms to the prelude `Eq` interface. */
bool type_ref__is_primitive_eq(const struct type_ref *ty);
/* The name of a type as written in source, without spaces. */
const char *type_ref__name(const struct type_ref *ty);
/* The inverse of type_ref__name. */
struct type_ref type_ref__from_name(const char *name);

/* ======================================================================== */
/* Generics                                                                 */
/* ======================================================================== */

/*
 * Splits `[T;N]` into its element type name `T` and length token `N` (which
 * may be `#<id>` before constant evaluation). Returns false if `name` is not
 * an array type name.
 */
bool array_type__split(const char *name, char *elem, size_t elem_size,
                       char *len_str, size_t len_size);

/*
 * Splits `Base<A,B<C>>` into `Base` and its top-level type arguments.
 * Returns false if `name` has no type arguments.
 */
bool type_name__split(const char *name, char *base,
                      char args[MAX_TYPE_PARAMS][MAX_TYPE_NAME], int *nr_args);
/* How deeply type arguments nest in `name`: 0 for `Point`, 2 for `A<B<C>>`. */
int type_name__depth(const char *name);
/* Whether the identifier `ident` occurs in the type name `name`. */
bool type_name__mentions(const char *name, const char *ident);
/*
 * Writes `Base<P1,P2>`, a generic declaration applied to its own type
 * parameters, or `Base` alone if it has none. Returns false if the name
 * does not fit.
 */
bool type_name__identity(char *out, size_t size, const char *base,
                         const struct type_param *params, int n);
/*
 * Replaces each type parameter in `src` with the name of its type argument.
 * Returns false if the result does not fit.
 */
bool type_name__subst(char *dst, size_t size, const char *src,
                      const struct type_param *params, const struct type_ref *args, int n);
struct type_ref type_ref__subst(const struct type_ref *ty, const struct type_param *params,
                                const struct type_ref *args, int n);
/*
 * A copy of `f` with its type parameters replaced by `args`, in its
 * signature and, if `with_body`, in a copy of its body.
 */
struct function_decl *function_decl__instantiate(const struct function_decl *f,
                                                 const struct type_param *params,
                                                 const struct type_ref *args, int n,
                                                 bool with_body);
struct expression *expression__clone_subst(const struct expression *expr,
                                           const struct type_param *params,
                                           const struct type_ref *args, int n);
/*
 * Run after checking. Removes the generic declarations, leaving their
 * instantiations under names that are C identifiers, and orders the types
 * so that each is defined before a type that holds it.
 */
void lower_generics(struct module *mod);
bool function_decl__has_effect(const struct function_decl *f, const char *name);

/*
 * Returns the instance method of `t` that implements `op`: same name,
 * identical parameter and return types, and no effect clause. NULL if
 * there is none.
 */
struct function_decl *type_decl__handler_method(struct type_decl *t, struct function_decl *op);
/* Whether a value of type `t` is a handler for `e`: every operation has a handler method. */
bool type_decl__handles(struct type_decl *t, struct effect_decl *e);
/*
 * Returns the method of `t` that satisfies interface method `im`: same
 * name, compatible receiver (`&self` satisfies both `&self` and `&!self`),
 * identical parameter and return types, and effects a subset of `im`'s.
 * NULL if there is none.
 */
struct function_decl *type_decl__interface_method(struct type_decl *t, struct function_decl *im);
/* Whether `t` satisfies every method of `iface` (or names it as a bound if a type parameter). */
bool type_decl__implements(struct type_decl *t, struct interface_decl *iface);

/* ======================================================================== */
/* Parser                                                                   */
/* ======================================================================== */

struct module *parse(struct stream *stream);
struct module *parse_prelude(struct stream *stream);

/* ======================================================================== */
/* Checker                                                                  */
/* ======================================================================== */

void check_module(struct module *mod);
void check_module_no_lower(struct module *mod);

/* ======================================================================== */
/* Emitter                                                                  */
/* ======================================================================== */

void emit_module(struct module *mod, FILE *out);
void dump_ir_module(struct module *mod, FILE *out);

#endif

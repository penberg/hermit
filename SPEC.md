# The Emerald Programming Language Specification

This document specifies only the Emerald language features currently exercised by the conformance suite.

## Modules

- An Emerald source module is a single file with the extension `.💎` or the ASCII alternative `.em`.
- A module contains top-level function declarations and struct declarations.
- A module may contain top-level import declarations: `import name`.
- Imports are resolved as sibling module files (`name.em` first, then `name.💎`).
- Compilation uses an amalgamation strategy: imported modules are merged into one generated C translation unit.
- Function declarations support zero or more parameters.
- Every parameter must include a type annotation (`name: type`).
- Every function except `main` must include a return type annotation (`-> type`).
- `main` is the conformance entry point and may omit an explicit return type.
- The conformance entry point is a function named `main` with no parameters:

```emerald
fn main() {
  ...
}
```

- The language subset specified here has no explicit `module`, `import`, or `export` syntax.
- The language subset specified here has no explicit `module` or `export` syntax.

## Prelude

- Every module is compiled with an implicit prelude in scope.
- In the currently specified subset, the prelude provides `print` and `assert`.
- `print` is a normal function provided by the prelude, not a language keyword.
- `assert(cond)` aborts execution if `cond` is zero.
- The conformance hello-world program relies on this implicit prelude binding.

## Types

- Type annotations appear in parameter declarations, return types, and struct field declarations.
- The currently specified kinds of types are primitive types, C ABI types, and user-defined struct types.
- The compiler does not yet perform full static type checking; the C backend's diagnostics remain the final line of defense.

### Primitive types

- Primitive types currently supported in type annotations:
  - `bool`
  - signed integers: `i8`, `i16`, `i32`, `i64`, `isize`
  - unsigned integers: `u8`, `u16`, `u32`, `u64`, `usize`
- Function signatures may use these types in parameter and return annotations.

### Structs

- User-defined aggregate types are declared at module scope:

```emerald
struct Point {
  x: i32,
  y: i32,
}
```

- A struct declaration introduces a new type name usable in subsequent type annotations (parameters, return types, and other struct fields).
- Field names must be unique within a struct.
- Field types may be primitive types, C ABI types, or previously declared struct types.
- A struct must declare at least one field in the currently specified subset.
- Trailing commas are permitted in struct declarations.
- Struct literal expression:

```emerald
let p = Point { x: 1, y: 2 }
```

- Struct literal fields may appear in any order.
- Trailing commas are permitted in struct literals.
- Struct literals are not permitted as the condition expression of an `if`; parenthesize the expression when one is required there.
- Field access expression: `receiver.field_name`, where `receiver` has struct type.
- Struct values are passed to functions, returned from functions, and assigned through `let` by value.
- Every field declared on a struct should be initialized exactly once in a struct literal; partial initialization and duplicate field names are not currently checked by the compiler and are left to the C backend's diagnostics.

### C ABI types

- C ABI compatibility types are exposed under the `C` namespace and require:

```emerald
import C
```

- C ABI types currently supported in type annotations:
  - `C.Char`, `C.SChar`, `C.UChar`
  - `C.Short`, `C.UShort`
  - `C.Int`, `C.UInt`
  - `C.Long`, `C.ULong`
  - `C.LongLong`, `C.ULongLong`
  - `C.SizeT`, `C.PtrDiffT`
  - `C.Float`, `C.Double`

- C ABI types are intended for interoperability boundaries.
- Regular Emerald code should prefer primitive types (`i*`, `u*`, `bool`).

## Statements

- A function body is a block statement: `{ ... }`.
- A block contains zero or more statements.
- The currently specified statement forms are:
  - let declaration statement: `let name = expression`
  - if statement: `if condition { ... } else { ... }` (with optional `else`)
  - return statement: `return expression`
  - expression statement:

```emerald
let message = "hello, world!\n"
print("hello, world!\n")
```

- Semicolons are not required.

## Expressions

- Identifier expression: names such as `print`.
- String literal expression: double-quoted text, with `\n` supported.
- Boolean literal expression: `true` or `false`.
- Integer literal expression: non-negative integers in decimal or with lowercase base prefixes `0x`, `0o`, or `0b`.
- Integer literals allow `_` as a digit separator between digits.
- Uppercase base prefixes (`0X`, `0O`, `0B`) are not supported.
- Unary numeric expressions: `+expr` and `-expr`.
- Binary arithmetic expressions: `lhs * rhs`, `lhs / rhs`, `lhs % rhs`, `lhs + rhs`, `lhs - rhs`.
- Unary logical not expression: `!expr`.
- Comparison expressions: `lhs == rhs`, `lhs != rhs`, `lhs < rhs`, `lhs <= rhs`, `lhs > rhs`, `lhs >= rhs`.
- Binary logical and expression: `lhs && rhs`.
- Binary logical or expression: `lhs || rhs`.
- Precedence (tightest to loosest): unary (`!`, `+`, `-`), multiplicative (`*`, `/`, `%`), additive (`+`, `-`), comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`), logical-and (`&&`), logical-or (`||`).
- Call expression: an expression followed by `(` argument-list? `)`.
- Struct literal expression: a type name followed by `{` field-init-list? `}`.
- Field access expression: an expression followed by `.` and a field name.
- The conformance example uses a call to the prelude function `print` with one string argument.

## Appendix: Grammar

The grammar below is intentionally minimal and covers only the currently used subset.
Prelude behavior is semantic in this version and introduces no additional syntax.

```ebnf
module            ::= { import_decl | function_decl | struct_decl } ;
import_decl       ::= "import" identifier ;

struct_decl       ::= "struct" identifier "{" field_list [ "," ] "}" ;
field_list        ::= field_decl { "," field_decl } ;
field_decl        ::= identifier ":" type_ref ;

function_decl     ::= "fn" identifier "(" [ parameter_list ] ")" [ return_type ] block ;
parameter_list    ::= parameter { "," parameter } ;
parameter         ::= identifier ":" type_ref ;
return_type       ::= "->" type_ref ;

block             ::= "{" { statement } "}" ;

statement         ::= let_statement
                    | if_statement
                    | return_statement
                    | expression_statement ;
let_statement     ::= "let" identifier "=" expression ;
if_statement      ::= "if" expression block [ "else" block ] ;
return_statement  ::= "return" expression ;
expression_statement ::= expression ;

expression        ::= logical_or_expression ;
logical_or_expression ::= logical_and_expression { "||" logical_and_expression } ;
logical_and_expression ::= comparison_expression { "&&" comparison_expression } ;
comparison_expression ::= additive_expression { ("==" | "!=" | "<" | "<=" | ">" | ">=") additive_expression } ;
additive_expression ::= multiplicative_expression { ("+" | "-") multiplicative_expression } ;
multiplicative_expression ::= unary_expression { ("*" | "/" | "%") unary_expression } ;
unary_expression  ::= ("!" | "+" | "-") unary_expression
                    | postfix_expression ;
postfix_expression ::= primary_expression { postfix_suffix } ;
postfix_suffix     ::= "(" [ argument_list ] ")"
                     | "." identifier ;
argument_list     ::= expression { "," expression } ;

primary_expression ::= identifier
                     | struct_literal
                     | string_literal
                     | bool_literal
                     | integer_literal
                     | "(" expression ")" ;

struct_literal    ::= identifier "{" [ field_init_list [ "," ] ] "}" ;
field_init_list   ::= field_init { "," field_init } ;
field_init        ::= identifier ":" expression ;

bool_literal      ::= "true" | "false" ;
integer_literal   ::= decimal_integer
                    | hex_integer
                    | octal_integer
                    | binary_integer ;
decimal_integer   ::= digit { [ "_" ] digit } ;
hex_integer       ::= "0x" hex_digit { [ "_" ] hex_digit } ;
octal_integer     ::= "0o" oct_digit { [ "_" ] oct_digit } ;
binary_integer    ::= "0b" bin_digit { [ "_" ] bin_digit } ;
primitive_type    ::= "bool"
                    | "i8" | "i16" | "i32" | "i64" | "isize"
                    | "u8" | "u16" | "u32" | "u64" | "usize" ;
type_ref          ::= primitive_type
                    | c_abi_type
                    | identifier ;
c_abi_type        ::= "C" "." c_abi_name ;
c_abi_name        ::= "Char" | "SChar" | "UChar"
                    | "Short" | "UShort"
                    | "Int" | "UInt"
                    | "Long" | "ULong"
                    | "LongLong" | "ULongLong"
                    | "SizeT" | "PtrDiffT"
                    | "Float" | "Double" ;

identifier        ::= ident_start { ident_continue } ;
ident_start       ::= "_" | letter ;
ident_continue    ::= "_" | letter | digit ;

string_literal    ::= "\"" { string_char | escape } "\"" ;
escape            ::= "\\" "n" ;
hex_digit         ::= digit | "a" | "b" | "c" | "d" | "e" | "f"
                    | "A" | "B" | "C" | "D" | "E" | "F" ;
oct_digit         ::= "0" | "1" | "2" | "3" | "4" | "5" | "6" | "7" ;
bin_digit         ::= "0" | "1" ;
```

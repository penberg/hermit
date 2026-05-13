# The Emerald Programming Language Specification

This document specifies the Emerald programming language.

## Types

A type annotation appears in a parameter declaration, a return type, or a struct field declaration. A type reference denotes a primitive type, a C ABI type, or a user-defined struct type:

```
type-ref ::=
  primitive-type
  c-abi-type
  identifier
```

The third alternative, an identifier, names a struct previously declared in the module. The compiler does not yet perform full static type checking; the C backend's diagnostics remain the final line of defense.

### Primitive types

Emerald provides a fixed set of primitive types: the boolean type `bool`, the signed integers, and the unsigned integers.

```
primitive-type ::= (one of)
  bool
  i8 i16 i32 i64 isize
  u8 u16 u32 u64 usize
```

These are the recommended types for regular Emerald code.

### C ABI types

C ABI compatibility types are exposed under the `C` namespace, which becomes available after `import C`. A C ABI type has the form `C.Name`:

```
c-abi-type ::=
  'C' '.' c-abi-name

c-abi-name ::= (one of)
  Char SChar UChar
  Short UShort
  Int UInt
  Long ULong
  LongLong ULongLong
  SizeT PtrDiffT
  Float Double
```

C ABI types are intended for interoperability boundaries. Regular Emerald code should prefer the primitive types (`i*`, `u*`, `bool`).

## Modules

An Emerald program organizes code into _modules_. A module is a collection of declarations defined in a single source file. A source file has the form:

```
module ::=
  module-decl*

module-decl ::=
  import-decl
  function-decl
  struct-decl
```

A source file uses the extension `.💎`, with `.em` accepted as an ASCII alternative.

A module is called an _entry module_ if it defines a public function named `main` that takes no parameters. The `main` function is the process entry point and may omit its return type annotation. Its signature has the form:

```emerald
fn main() {
}
```

## Import declarations

An import declaration brings another module into the current module's scope. It has the form:

```
import-decl ::=
  'import' identifier
```

The imported name is resolved to a sibling source file: `name.em` is tried first, then `name.💎`. Compilation uses an amalgamation strategy: all imported modules are merged into a single generated C translation unit.

The identifier `C` names the built-in C ABI namespace rather than a source file; `import C` brings the C ABI types listed under [C ABI types](#c-abi-types) into scope.

## Function declarations

A function declaration introduces a named function at module scope. It has the form:

```
function-decl ::=
  'fn' identifier '(' parameter-list? ')' return-type? block

parameter-list ::=
  parameter
  parameter-list ',' parameter

parameter ::=
  identifier ':' type-ref

return-type ::=
  '->' type-ref
```

A function takes zero or more parameters. Each parameter must carry a type annotation of the form `name: type`. Every function except `main` must also declare an explicit return type using `-> type`. The function body is a block statement.

## Struct declarations

A struct declaration introduces a user-defined aggregate type at module scope. It has the form:

```
struct-decl ::=
  'struct' identifier '{' field-list? method-decl* '}'

field-list ::=
  field-decl
  field-list ',' field-decl
  field-list ','

field-decl ::=
  identifier ':' type-ref
```

A struct body contains zero or more field declarations followed by zero or more method declarations; methods are described under [Methods](#methods). Field names must be unique within a struct. Field types may be primitive types, C ABI types, or previously declared struct types. The declared name is usable as a type in subsequent type annotations, including parameter types, return types, and other struct fields. A trailing comma is permitted after the last field.

A struct value is constructed with a struct literal of the form `T { f: e, ... }`, where the fields may appear in any order and a trailing comma is permitted. Every field should be initialized exactly once; partial initialization and duplicate field names are not currently checked by the compiler and are left to the C backend's diagnostics. Struct literals are not permitted as the condition expression of an `if`; parenthesize the expression when one is required there.

Fields are accessed with `receiver.field-name`, where `receiver` has struct type. Struct values are passed to functions, returned from functions, and assigned through `let` by value.

## Methods

A method is a function declared inside a struct body. Methods come in two kinds:

- A _type method_ takes no implicit receiver and is called on the struct type itself.
- An _instance method_ takes `&self` as its first parameter and is called on a struct value.

```
method-decl ::=
  type-method-decl
  instance-method-decl

type-method-decl ::=
  'fn' identifier '(' parameter-list? ')' return-type? block

instance-method-decl ::=
  'fn' identifier '(' '&self' (',' parameter-list)? ')' return-type? block
```

For example:

```emerald
struct Point {
  x: i32,
  y: i32,

  fn origin() -> Point {
    return Point { x: 0, y: 0 }
  }

  fn squared_length(&self) -> i32 {
    return self.x * self.x + self.y * self.y
  }
}
```

A type method is called by qualifying the struct name with `.` and the method name: `Point.origin()`. An instance method is called the same way on a struct value: `p.squared_length()`. Inside an instance method, `self` refers to the receiver and has the enclosing struct type.

## Statements

A function body is a block. A block is delimited by `{` and `}` and contains zero or more statements; semicolons are not required between them.

```
block ::=
  '{' statement* '}'

statement ::=
  let-stmt
  if-stmt
  return-stmt
  expression-stmt
```

For example:

```emerald
let message = "hello, world!\n"
print(message)
```

### Let statement

A let statement binds a name to the value of an expression in the enclosing block:

```
let-stmt ::=
  'let' identifier '=' expression
```

### If statement

An `if` statement evaluates a condition and executes the first block when the condition is non-zero. An optional `else` clause provides the alternative block:

```
if-stmt ::=
  'if' expression block
  'if' expression block 'else' block
```

### Return statement

A return statement yields a value from the enclosing function:

```
return-stmt ::=
  'return' expression
```

### Expression statement

An expression statement evaluates an expression and discards its value:

```
expression-stmt ::=
  expression
```

## Expressions

The expression grammar encodes operator precedence by layering nonterminals from lowest precedence (loosest binding) at the top to highest at the bottom:

```
expression ::=
  logical-or-expr

logical-or-expr ::=
  logical-and-expr
  logical-or-expr '||' logical-and-expr

logical-and-expr ::=
  comparison-expr
  logical-and-expr '&&' comparison-expr

comparison-expr ::=
  additive-expr
  comparison-expr comparison-op additive-expr

additive-expr ::=
  multiplicative-expr
  additive-expr additive-op multiplicative-expr

multiplicative-expr ::=
  unary-expr
  multiplicative-expr multiplicative-op unary-expr

unary-expr ::=
  unary-op unary-expr
  postfix-expr

postfix-expr ::=
  primary-expr
  postfix-expr '(' argument-list? ')'
  postfix-expr '.' identifier

primary-expr ::=
  identifier
  struct-literal
  string-literal
  bool-literal
  integer-literal
  '(' expression ')'
```

All binary operators are left-associative.

### Literals

An integer literal is a non-negative integer, written in decimal or with a lowercase base prefix `0x` (hexadecimal), `0o` (octal), or `0b` (binary). Uppercase prefixes are not supported. An underscore `_` may appear between digits as a visual separator.

A boolean literal is `true` or `false`.

A string literal is double-quoted text. The escape sequence `\n` denotes a newline.

### Operators

The unary operators are `!` (logical not), `+`, and `-`:

```
unary-op ::= (one of)
  ! + -
```

The binary operators are grouped by precedence, from tightest to loosest:

```
multiplicative-op ::= (one of)
  * / %

additive-op ::= (one of)
  + -

comparison-op ::= (one of)
  == != < <= > >=
```

Below comparison sit `&&` (logical and) and `||` (logical or), which appear directly in the expression grammar.

### Call expression

A call expression invokes a function with zero or more arguments:

```
argument-list ::=
  expression
  argument-list ',' expression
```

### Field access expression

A field access expression `e.f` yields the value of the field named `f` on its receiver `e`, which must have struct type.

### Struct literal expression

A struct literal constructs a struct value of a named type:

```
struct-literal ::=
  identifier '{' field-init-list ','? '}'

field-init-list ::=
  field-init
  field-init-list ',' field-init

field-init ::=
  identifier ':' expression
```

The rules for field initialization order, completeness, and trailing commas are given under [Struct declarations](#struct-declarations).

## Standard Library

Every module is compiled with an implicit prelude in scope. The prelude provides the following functions:

- `print(s)`: writes the string `s` to standard output.
- `assert(cond)`: aborts execution if `cond` evaluates to zero.

`print` and `assert` are ordinary functions, not language keywords.

## Appendix: Grammar

The full grammar of Emerald, consolidated from the preceding sections.

```
module ::=
  module-decl*

module-decl ::=
  import-decl
  function-decl
  struct-decl

import-decl ::=
  'import' identifier

function-decl ::=
  'fn' identifier '(' parameter-list? ')' return-type? block

parameter-list ::=
  parameter
  parameter-list ',' parameter

parameter ::=
  identifier ':' type-ref

return-type ::=
  '->' type-ref

struct-decl ::=
  'struct' identifier '{' field-list? method-decl* '}'

field-list ::=
  field-decl
  field-list ',' field-decl
  field-list ','

field-decl ::=
  identifier ':' type-ref

method-decl ::=
  type-method-decl
  instance-method-decl

type-method-decl ::=
  'fn' identifier '(' parameter-list? ')' return-type? block

instance-method-decl ::=
  'fn' identifier '(' '&self' (',' parameter-list)? ')' return-type? block

type-ref ::=
  primitive-type
  c-abi-type
  identifier

primitive-type ::= (one of)
  bool
  i8 i16 i32 i64 isize
  u8 u16 u32 u64 usize

c-abi-type ::=
  'C' '.' c-abi-name

c-abi-name ::= (one of)
  Char SChar UChar
  Short UShort
  Int UInt
  Long ULong
  LongLong ULongLong
  SizeT PtrDiffT
  Float Double

block ::=
  '{' statement* '}'

statement ::=
  let-stmt
  if-stmt
  return-stmt
  expression-stmt

let-stmt ::=
  'let' identifier '=' expression

if-stmt ::=
  'if' expression block
  'if' expression block 'else' block

return-stmt ::=
  'return' expression

expression-stmt ::=
  expression

expression ::=
  logical-or-expr

logical-or-expr ::=
  logical-and-expr
  logical-or-expr '||' logical-and-expr

logical-and-expr ::=
  comparison-expr
  logical-and-expr '&&' comparison-expr

comparison-expr ::=
  additive-expr
  comparison-expr comparison-op additive-expr

comparison-op ::= (one of)
  == != < <= > >=

additive-expr ::=
  multiplicative-expr
  additive-expr additive-op multiplicative-expr

additive-op ::= (one of)
  + -

multiplicative-expr ::=
  unary-expr
  multiplicative-expr multiplicative-op unary-expr

multiplicative-op ::= (one of)
  * / %

unary-expr ::=
  unary-op unary-expr
  postfix-expr

unary-op ::= (one of)
  ! + -

postfix-expr ::=
  primary-expr
  postfix-expr '(' argument-list? ')'
  postfix-expr '.' identifier

argument-list ::=
  expression
  argument-list ',' expression

primary-expr ::=
  identifier
  struct-literal
  string-literal
  bool-literal
  integer-literal
  '(' expression ')'

struct-literal ::=
  identifier '{' field-init-list ','? '}'

field-init-list ::=
  field-init
  field-init-list ',' field-init

field-init ::=
  identifier ':' expression

bool-literal ::= (one of)
  true false

integer-literal ::=
  decimal-literal
  hex-literal
  octal-literal
  binary-literal

decimal-literal ::=
  digit ('_'? digit)*

hex-literal ::=
  '0x' hex-digit ('_'? hex-digit)*

octal-literal ::=
  '0o' octal-digit ('_'? octal-digit)*

binary-literal ::=
  '0b' binary-digit ('_'? binary-digit)*

string-literal ::=
  '"' (string-char | escape)* '"'

escape ::=
  '\n'

identifier ::=
  ident-start ident-continue*

ident-start ::=
  '_'
  letter

ident-continue ::=
  '_'
  letter
  digit

digit ::= (one of)
  0 1 2 3 4 5 6 7 8 9

hex-digit ::= (one of)
  0 1 2 3 4 5 6 7 8 9
  a b c d e f
  A B C D E F

octal-digit ::= (one of)
  0 1 2 3 4 5 6 7

binary-digit ::= (one of)
  0 1
```

The nonterminals `letter` and `string-char` are not expanded above: `letter` denotes an ASCII letter, and `string-char` denotes any character other than `"` or `\`.

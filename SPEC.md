# The Hermit Programming Language Specification

This document specifies the Hermit programming language.

## Types

Every Hermit type belongs to exactly one of three _universes_: `Free`, `Affine`, or `Linear`. The universe is a property of the type, not of individual values.

- A `Free` value is copied freely and discarded silently.
- An `Affine` value is _moved_ rather than copied, and is dropped implicitly if nothing consumes it.
- A `Linear` value is moved rather than copied, and must be consumed explicitly; it has no implicit drop.

The universes are ordered by strictness: `Free`, then `Affine`, then `Linear`.

The primitive types and the C ABI types are `Free`. A user-defined struct or enum takes the strictest universe among its fields: it is `Free` if every field has a `Free` type, `Linear` if any field has a `Linear` type, and `Affine` otherwise. This rule is _viral_: a type that contains a `Linear` field is itself `Linear`, and a type that contains an `Affine` field is at least `Affine`.

A struct or enum may carry an explicit _universe annotation_; see [Struct declarations](#struct-declarations) and [Enum declarations](#enum-declarations) for the grammar. An annotation may strengthen the universe inferred from the fields but never weaken it:

- `: Linear` forces the type to be `Linear` regardless of its field contents.
- `: Affine` forces the type to be `Affine` if no field is `Linear`; if any field is `Linear`, `: Affine` is a compile error.
- `: Free` is a no-op if every field is `Free`; if any field is `Affine` or `Linear`, `: Free` is a compile error.

No built-in type is `Affine` or `Linear`. Such types arise only through an explicit annotation on a user-defined type, or virally from a user-defined type that contains such a type. The rules that govern moves, consumption, and drop are given under [Move semantics](#move-semantics).

### Move semantics

A _moving_ type is an `Affine` or `Linear` type. A value of moving type has one owner at a time and may be _consumed_ at most once on every execution path. A `Linear` value must in addition be consumed exactly once on every terminating execution path. A `Free` value is exempt from every rule in this section: it is copied freely and discarded silently.

**Consuming operations.** A value of moving type is consumed by exactly these operations:

- `let x = e` — moves the value of `e` into `x`.
- `var x = e` — moves the value of `e` into `x`.
- `return e` — moves the value of `e` out of the function.
- A function call `f(e₁, ..., eₙ)` — for each parameter slot of moving type, moves the corresponding argument into the slot.
- A struct literal or enum constructor — moves each field initializer of moving type into the new value.
- `match e { ... }` — destructures `e`; each payload binding owns its field, and `e` itself is no longer accessible after the statement.
- `drop(v)` — explicitly releases the `Affine` value `v` by running its synthesized destructor at this point.
- The synthesized `drop`, invoked implicitly on any `Affine` binding still live at the end of its enclosing block.

**Source-name invalidation.** When a consuming operation reads a value of moving type through a name, that name becomes inaccessible for the rest of its scope. Any subsequent reference to the name is a compile error.

**Silent duplication is forbidden.** Any reference to a name after the value behind it has been consumed is a compile error.

**Implicit drop of `Affine` values.** An `Affine` value that nothing consumes is released by its synthesized `drop`:

- An `Affine` binding still live at the end of its enclosing block is dropped there. Drops run in reverse declaration order, including shadowed bindings.
- An `Affine` binding live at the point of a `return` is dropped before the return takes effect.
- An expression statement whose result has `Affine` type drops the result.

The synthesized `drop` for an `Affine` struct walks each field in declaration order, recursively dropping `Affine` fields and discarding `Free` fields. The synthesized `drop` for an `Affine` enum matches on the variant and drops each payload field of that variant. Because no built-in type is `Affine` and a user-declared `Affine` type whose fields are all `Free` has nothing to release, the synthesized `drop` is currently a no-op for every well-typed program — but the discipline is enforced.

**Explicit consumption of `Linear` values.** A `Linear` value has no synthesized `drop`, and nothing releases it implicitly. Each of the following is a compile error:

- A `Linear` binding still live at the end of its enclosing block.
- A `Linear` binding live at the point of a `return`, after the returned expression has been evaluated.
- An expression statement whose result has `Linear` type.
- `drop(v)` where `v` has `Linear` type.
- A `match` pattern that leaves a `Linear` field unbound, whether through `..` or otherwise.
- A field access or method call whose receiver is a `Linear` value that no name holds, such as `make().fd`. The value must be bound first.

These rules apply to every binding: `let` and `var` bindings, function parameters, and `match` payload bindings. The borrowed `self` of a method is exempt, since the caller still owns the value.

The obligation to consume a `Linear` value is passed on by moving the value: into another binding, into a function, out through `return`, or into a struct literal or enum constructor, whose type is then itself `Linear`. The obligation is discharged only by destructuring the value with `match`, which consumes it and hands each field to a binding. A `Linear` value whose fields are all `Free` is thereby released; any `Linear` field becomes a binding with the same obligation.

For example:

```hermit
struct Handle : Linear {
  fd: i32,
}

fn close(h: Handle) -> i32 {
  match h {
    Handle { fd } => { return fd }
  }
}
```

**Branch consistency.** A binding of moving type that is live at the head of a control-flow construct must be consumed consistently:

- `if c { A } else { B }` — every such binding must be consumed in both `A` and `B`, or in neither.
- `if c { A }` (no else) — `A` may not consume any such binding from the outer scope.
- `match e { arm₁ ... armₙ }` — every such binding must be consumed in every arm, or in none.

A branch whose every execution path ends in `return` does not participate in the consistency check on subsequent code. This includes a branch whose last statement is itself an `if` with an `else` whose then-arm and else-arm both terminate, or a `match` whose every arm terminates.

**Field access on values of moving type.** Given a value `e` and a field `f`:

- If `f` has `Free` type, `e.f` yields a copy of the field and `e` remains live.
- If `f` has `Affine` or `Linear` type, `e.f` is a compile error. The field can only be obtained by destructuring `e` with `match`.

**Method calls on values of moving type.** The currently available receivers (`&self`, `&!self`) borrow rather than consume; calling such a method on a value of moving type does not consume it. A consuming receiver is not yet specified.

**Borrowed `self` may not be moved.** Inside the body of a `&self` or `&!self` method, the name `self` denotes a borrow. Any consuming operation on `self` — `let x = self`, `var x = self`, `return self`, passing `self` to a function whose parameter takes the value by move, embedding `self` in a struct literal or enum constructor, or using `self` as the subject of `match` — is a compile error when the type of `self` is a moving type. Bindings introduced inside the method body follow the normal rules and may be moved.

**Assignment to a binding of moving type.** Assigning to a `var` whose type is `Affine` or `Linear` is a compile error. A correct assignment would have to release the old value before moving in the new one, and the language does not yet specify how. Such a `var` may be initialized but not reassigned.

**Not yet specified.** Releasing a value without cleanup via `forget(v)`, overriding the synthesized `drop` on an `Affine` type, and restricting which code may destructure a `Linear` type are not yet specified.

### Type references

A type annotation appears in a parameter declaration, a return type, or a struct field declaration. A type reference denotes a primitive type, a C ABI type, or a user-defined struct type:

```
type-ref ::=
  primitive-type
  c-abi-type
  identifier
```

The third alternative, an identifier, names a struct or enum previously declared in the module. The compiler does not yet perform full static type checking; the C backend's diagnostics remain the final line of defense.

### Primitive types

Hermit provides a fixed set of primitive types: the boolean type `bool`, the signed integers, and the unsigned integers.

```
primitive-type ::= (one of)
  bool
  i8 i16 i32 i64 isize
  u8 u16 u32 u64 usize
```

These are the recommended types for regular Hermit code.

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

C ABI types are intended for interoperability boundaries. Regular Hermit code should prefer the primitive types (`i*`, `u*`, `bool`).

## Modules

An Hermit program organizes code into _modules_. A module is a collection of declarations defined in a single source file. A source file has the form:

```
module ::=
  module-decl*

module-decl ::=
  import-decl
  function-decl
  struct-decl
  enum-decl
```

A source file uses the extension `.hm`.

A module is called an _entry module_ if it defines a public function named `main` that takes no parameters. The `main` function is the process entry point and may omit its return type annotation. Its signature has the form:

```hermit
fn main() {
}
```

## Import declarations

An import declaration brings another module into the current module's scope. It has the form:

```
import-decl ::=
  'import' identifier
```

The imported name is resolved to a sibling source file `name.hm`. Compilation uses an amalgamation strategy: all imported modules are merged into a single generated C translation unit.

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

A function takes zero or more parameters. Each parameter must carry a type annotation of the form `name: type`. Every function except `main` must also declare an explicit return type using `-> type`. The function body is a block.

## Struct declarations

A struct declaration introduces a user-defined aggregate type at module scope. It has the form:

```
struct-decl ::=
  'struct' identifier universe-annotation? '{' field-list? method-decl* '}'

universe-annotation ::=
  ':' kind

kind ::= (one of)
  Free Affine Linear

field-list ::=
  field-decl
  field-list ',' field-decl
  field-list ','

field-decl ::=
  identifier ':' type-ref
```

A struct body contains zero or more field declarations followed by zero or more method declarations; methods are described under [Methods](#methods). Field names must be unique within a struct. Field types may be primitive types, C ABI types, or previously declared struct or enum types. The declared name is usable as a type in subsequent type annotations, including parameter types, return types, and other struct fields. A trailing comma is permitted after the last field.

The optional `universe-annotation` declares the struct's universe (see [Types](#types)): `: Linear` forces the struct to be `Linear`; `: Affine` forces it to be `Affine` and is rejected if any field is `Linear`; `: Free` is rejected if any field is `Affine` or `Linear`. Without an annotation the universe is inferred from the fields.

A struct value is constructed with a struct literal of the form `T { f: e, ... }`, where the fields may appear in any order and a trailing comma is permitted. Every field should be initialized exactly once; partial initialization and duplicate field names are not currently checked by the compiler and are left to the C backend's diagnostics. Struct literals are not permitted as the condition expression of an `if`; parenthesize the expression when one is required there.

Fields are accessed with `receiver.field-name`, where `receiver` has struct type. Struct values are passed to functions, returned from functions, and assigned through `let` by value. A struct value is destructured into its fields by a [`match` statement](#match-statement).

## Enum declarations

An enum declaration introduces a tagged union type at module scope. It has the form:

```
enum-decl ::=
  'enum' identifier universe-annotation? '{' variant-decl-list? method-decl* '}'

variant-decl-list ::=
  variant-decl
  variant-decl-list ',' variant-decl
  variant-decl-list ','

variant-decl ::=
  identifier
  identifier '{' field-list? '}'
```

An enum is a disjoint union of named _variants_. A variant is either a _unit variant_ (no payload) or a _record variant_ (a named payload field list with the same grammar as a struct's field list). Variant names must be unique within an enum. A trailing comma is permitted after the last variant.

The optional `universe-annotation` declares the enum's universe under the same rules as for structs: `: Linear` forces the enum to be `Linear`; `: Affine` forces it to be `Affine` and is rejected if any variant payload field has a `Linear` type; `: Free` is rejected if any variant payload field has an `Affine` or `Linear` type. Without an annotation the universe is inferred from the variant payload fields.

An enum body may include zero or more method declarations after its variants; methods are described under [Methods](#methods).

For example:

```hermit
enum Direction {
  North,
  South,
  East,
  West,
}

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },
}
```

An enum value is constructed by qualifying the variant with the enum name; see [Enum constructor](#enum-constructor). An enum value is destructured by a [`match` statement](#match-statement).

## Methods

A method is a function declared inside a struct or enum body. Methods come in two kinds:

- A _type method_ takes no implicit receiver and is called on the type itself.
- An _instance method_ takes a _receiver_ — `&self` (immutable borrow) or `&!self` (mutable borrow) — as its first parameter and is called on a value of that type.

```
method-decl ::=
  type-method-decl
  instance-method-decl

type-method-decl ::=
  'fn' identifier '(' parameter-list? ')' return-type? block

instance-method-decl ::=
  'fn' identifier '(' receiver (',' parameter-list)? ')' return-type? block

receiver ::= (one of)
  '&self'  '&!self'
```

The receiver form determines what the method may do with `self`. A `&self` receiver is an _immutable borrow_: the method may read `self` and its fields but may not assign to them. A `&!self` receiver is a _mutable borrow_: the method may also assign to fields reachable from `self`. See [Assignment statement](#assignment-statement).

Method names must be unique within their enclosing type. Inside an enum, a method name must also not collide with any variant name, because both share the `EnumName.identifier` form at the call site.

For example:

```hermit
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

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },

  fn unit_circle() -> Shape {
    return Shape.Circle { radius: 1 }
  }

  fn area(&self) -> i32 {
    match self {
      Circle    { radius }        => { return 3 * radius * radius }
      Rectangle { width, height } => { return width * height }
    }
  }
}
```

A type method is called by qualifying the enclosing type's name with `.` and the method name: `Point.origin()`, `Shape.unit_circle()`. An instance method is called the same way on a value of that type: `p.squared_length()`, `s.area()`. Inside an instance method, `self` refers to the receiver and has the enclosing type. An instance method on an enum may use `match self { ... }` to dispatch on the receiver's variant.

## Block items

A function body is a block. A block is delimited by `{` and `}` and contains zero or more _block items_; semicolons are not required between them. Each block item is either a local declaration or a statement:

```
block ::=
  '{' block-item* '}'

block-item ::=
  local-decl
  statement

local-decl ::=
  let-decl
  var-decl

statement ::=
  assign-stmt
  if-stmt
  match-stmt
  return-stmt
  expression-stmt
```

For example:

```hermit
let message = "hello, world!\n"
print(message)
```

## Local declarations

### Let and var declarations

A `let` or `var` declaration binds a name to the value of an expression in the enclosing block:

```
let-decl ::= 'let' identifier '=' expression
var-decl ::= 'var' identifier '=' expression
```

A `let` binding is _immutable_: its value never changes after introduction. The name cannot appear on the left-hand side of an [assignment](#assignment-statement), and no field reachable from a let-bound value may be assigned.

A `var` binding is _mutable_: the name and the fields reachable from it may be reassigned.

If the right-hand expression has `Affine` or `Linear` type, the value is moved into the new binding; if it was held by a name, that name becomes inaccessible. A `var` of such a type may be initialized but not reassigned. See [Move semantics](#move-semantics).

A `let` or `var` may reuse a name already in scope; the new declaration _shadows_ the previous one for the rest of the enclosing block. A `let` may shadow a `var` and a `var` may shadow a `let`. The shadowed value remains alive — it simply becomes inaccessible by name. All bindings declared in a block are released at the block's exit in reverse declaration order, regardless of shadowing. Shadowing does not consume: a `Linear` binding that is shadowed while still live can no longer be consumed, which is a compile error.

## Statements

### Assignment statement

An assignment statement updates the storage named by its left-hand side:

```
assign-stmt ::= lvalue '=' expression

lvalue ::=
  identifier
  lvalue '.' identifier
```

The left-hand side is an _lvalue_: an identifier, or a chain of field accesses rooted at an identifier. The assignment is permitted only when the root identifier names a _mutable_ binding. The mutable bindings are:

- a `var` binding,
- the `&!self` receiver of an instance method.

`let` bindings, value parameters, and the `&self` receiver of an instance method are _not_ mutable. Assigning to them, or to any field chain rooted at them, is a compile error. To mutate a value passed as a parameter, introduce a `var` binding by hand: `var p = p`.

The bare receiver name `self` is not itself assignable, even with a `&!self` receiver; only fields reachable from it.

Assigning to an lvalue whose type is `Affine` or `Linear` is a compile error; see [Move semantics](#move-semantics).

Calling an instance method declared with a `&!self` receiver follows the same rule: the receiver expression of the call must have a mutable root. Calling a `&!self` method on a `let` binding, a value parameter, a `&self` receiver, or any other non-lvalue (a struct literal, a call result) is a compile error.

### If statement

An `if` statement evaluates a condition and executes the first block when the condition is non-zero. An optional `else` clause provides the alternative block:

```
if-stmt ::=
  'if' expression block
  'if' expression block 'else' block
```

### Match statement

A `match` statement destructures a value of enum or struct type:

```
match-stmt ::=
  'match' expression '{' match-arm+ '}'

match-arm ::=
  match-pattern '=>' block

match-pattern ::=
  identifier
  identifier '{' pattern-body '}'

pattern-body ::=
  '..'
  field-binding-list ','? 
  field-binding-list ',' '..'

field-binding-list ::=
  field-binding
  field-binding-list ',' field-binding

field-binding ::=
  identifier
  identifier 'as' identifier
```

The subject expression must have enum or struct type. For an enum subject, each arm matches one variant of the enum and binds the named payload fields as local variables in the arm body. The pattern `C { f1, f2 }` binds the variant's fields under their declared names; the pattern `C { f1 as x }` binds `f1` under the new name `x`.

A pattern for a _unit_ variant is the bare variant name, written without braces. A pattern for a _record_ variant must use braces. To bind a strict subset of a record variant's fields, the pattern must end with `..`; the pattern `C { .. }` matches the variant while ignoring all fields. Omitting `..` when fields are unbound is an error.

A `match` statement on an enum is _exhaustive_: every variant of the subject's enum type must appear in exactly one arm.

For a struct subject, the `match` has exactly one arm, whose pattern is the struct's name followed by braces. The pattern binds the struct's fields under the same rules as a record variant pattern, including `as` and `..`:

```hermit
fn sum(p: Point) -> i32 {
  match p {
    Point { x, y } => { return x + y }
  }
}
```

If the subject has `Affine` or `Linear` type, the `match` consumes it: each payload binding owns its field, and the subject is no longer accessible after the statement. A field left unbound is dropped if its type is `Affine`; leaving a `Linear` field unbound is a compile error. See [Move semantics](#move-semantics).

For example:

```hermit
fn area(s: Shape) -> i32 {
  match s {
    Circle    { radius }        => { return 3 * radius * radius }
    Rectangle { width, height } => { return width * height }
  }
}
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

A result of `Affine` type is dropped. A result of `Linear` type is a compile error: it must be bound or otherwise consumed. See [Move semantics](#move-semantics).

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
  enum-constructor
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

A field access expression `e.f` yields the value of the field named `f` on its receiver `e`, which must have struct type. If `f` has `Affine` or `Linear` type, `e.f` is a compile error; the field can only be obtained by destructuring `e` with `match`. See [Move semantics](#move-semantics).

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

### Enum constructor

An enum value is constructed by qualifying the variant with the enum name and supplying any payload fields:

```
enum-constructor ::=
  identifier '.' identifier
  identifier '.' identifier '{' field-init-list ','? '}'
```

For a unit variant, no field initializer list is given (`Direction.North`). For a record variant, the field initializer list has the same form as a struct literal (`Shape.Circle { radius: 5 }`).

## Standard Library

Every module is compiled with an implicit prelude in scope. The prelude provides the following functions:

- `print(s)`: writes the string `s` to standard output.
- `assert(cond)`: aborts execution if `cond` evaluates to zero.

`print` and `assert` are ordinary functions, not language keywords.

## Appendix: Grammar

The full grammar of Hermit, consolidated from the preceding sections.

```
module ::=
  module-decl*

module-decl ::=
  import-decl
  function-decl
  struct-decl
  enum-decl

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
  'struct' identifier universe-annotation? '{' field-list? method-decl* '}'

universe-annotation ::=
  ':' kind

kind ::= (one of)
  Free Affine Linear

field-list ::=
  field-decl
  field-list ',' field-decl
  field-list ','

field-decl ::=
  identifier ':' type-ref

enum-decl ::=
  'enum' identifier universe-annotation? '{' variant-decl-list? method-decl* '}'

variant-decl-list ::=
  variant-decl
  variant-decl-list ',' variant-decl
  variant-decl-list ','

variant-decl ::=
  identifier
  identifier '{' field-list? '}'

method-decl ::=
  type-method-decl
  instance-method-decl

type-method-decl ::=
  'fn' identifier '(' parameter-list? ')' return-type? block

instance-method-decl ::=
  'fn' identifier '(' receiver (',' parameter-list)? ')' return-type? block

receiver ::= (one of)
  '&self'  '&!self'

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
  '{' block-item* '}'

block-item ::=
  local-decl
  statement

local-decl ::=
  let-decl
  var-decl

let-decl ::=
  'let' identifier '=' expression

var-decl ::=
  'var' identifier '=' expression

statement ::=
  assign-stmt
  if-stmt
  match-stmt
  return-stmt
  expression-stmt

assign-stmt ::=
  lvalue '=' expression

lvalue ::=
  identifier
  lvalue '.' identifier

if-stmt ::=
  'if' expression block
  'if' expression block 'else' block

match-stmt ::=
  'match' expression '{' match-arm+ '}'

match-arm ::=
  match-pattern '=>' block

match-pattern ::=
  identifier
  identifier '{' pattern-body '}'

pattern-body ::=
  '..'
  field-binding-list ','?
  field-binding-list ',' '..'

field-binding-list ::=
  field-binding
  field-binding-list ',' field-binding

field-binding ::=
  identifier
  identifier 'as' identifier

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
  enum-constructor
  struct-literal
  string-literal
  bool-literal
  integer-literal
  '(' expression ')'

enum-constructor ::=
  identifier '.' identifier
  identifier '.' identifier '{' field-init-list ','? '}'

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

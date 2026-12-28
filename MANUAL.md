# The Hermit Manual

A manual for the Hermit programming language. It is tutorial-first and then
reference-style: one program that walks through the language, then one
chapter per dimension of it. This document guides a reader through the
language as a manual — it is not the specification. The normative reference
is [LANGUAGE.md](LANGUAGE.md); the quick tour is [README.md](README.md).

## Contents

1. [The First Program](#the-first-program)
2. [Types and Values](#types-and-values)
3. [Expressions and Statements](#expressions-and-statements)
4. [Functions and Modules](#functions-and-modules)
5. [Structs and Enums](#structs-and-enums)
6. [Generics and Interfaces](#generics-and-interfaces)
7. [Effects](#effects)
8. [The Standard Library](#the-standard-library)

---

## The First Program

One program, growing to use the whole language — the shortest path from
"hello, world" to a real Hermit program. The running example is deliberately
not self-contained; it is a skeleton of what the chapters beneath it cover.

- Start with the entry point: `fn main()`, in a module `.hm` file, with no
  effect clause on `main`.
- Bindings: `let` for immutable, `var` for mutable. A binding may state its
  type; an integer literal takes whatever type it is given.
- Types: primitive types (`bool`, `i8`…`i64`, `isize`, `u8`…`u64`, `usize`);
  `as` for casts, which never convert silently and wrap when the value does
  not fit.
- Control flow: `if` / `else if` / `else`, `while`, `break`, `continue`.
- A struct with methods, `&self` to read and `&!self` to write; `match` to
  destructure.
- An enum, destructured with `match`, covering every variant; the `_`
  wildcard arm for `Free` subjects.
- Move semantics: an `Affine` or `Linear` value moves once; using a name
  after a move is a compile error.
- A generic function, then a handler supplied with `with`.
- The stdlib: `print`, `assert`, and `Vec<T, A>` from `std.vec`.

Read the chapters in order after this; each one is a reference for a single
dimension and gives the details the example skips.

## Types and Values

- Three universes, a property of the *type*, ordered `Free`, `Affine`,
  `Linear`, not of individual values.
- `Free` values copy and discard silently; `Affine` values move and drop
  implicitly; `Linear` values move and must be consumed explicitly.
- A user-defined struct or enum takes the strictest universe among its
  fields, virally. A `Linear` field makes the type `Linear`; an `Affine`
  field makes it at least `Affine`. No built-in type is `Affine` or
  `Linear`.
- An explicit `: Linear` annotation forces `Linear`; `: Affine` forces
  `Affine` and is rejected if any field is `Linear`; `: Free` is a no-op on
  `Free` fields and a compile error otherwise.
- Universes are enforced by move semantics: a moving value is consumed by
  `let`/`var`, `return`, a function call, a struct literal or enum
  constructor, a `match`, or `drop(v)`. Source names are invalidated by
  consuming operations; using one afterward is a compile error.
- `Affine` bindings live at end of block drop themselves in reverse
  declaration order; a `Linear` binding live at end of block, or live at
  `return`, or left unbound in a `match` arm, is a compile error.
- Field access with `Free` type yields a copy; field access with moving
  type is a compile error — fields of moving type are only obtained by
  destructuring with `match`.
- Branch consistency: moving bindings live at the head of `if`/`while`/
  `match` must be consumed in every branch, or in none; terminating branches
  are exempt. Assigning to a `var` of moving type is a compile error.
- Primitive types: `bool`, `i8 i16 i32 i64 isize`, `u8 u16 u32 u64 usize`.
  C ABI types (`C.Name`) are exposed under the `C` namespace after
  `import C`, for interoperability boundaries only.
- Literals: integer (decimal, `0x`/`0o`/`0b`, `_` separators), `true`/`false`,
  string, byte literals such as `'a'` (the byte's value as an integer).

## Expressions and Statements

- Operator precedence, loosest to tightest: logical `||`, `&&`, comparison,
  additive, multiplicative, `as` cast, unary, postfix. Binary operators
  left-associate.
- `if c { A } else if d { B } { else }` chains; a chain without `else`
  treats the last `if` as an `if` without else for branch-consistency.
- `while c { ... }` runs `A` zero or more times; `break` and `continue`
  leave scopes like `return`.
- `match e { ... }` destructures an enum or a struct. Every variant must be
  matched: an enum subject requires every variant named, or one `_` wildcard
  arm (last, no braces, binds nothing, `Free` subjects only). A struct
  subject has exactly one arm, the struct's name with braces.
- Match patterns: bare name for a unit variant, `C { f, g }` for a record
  variant, `C { f as x }` to bind `f` under a new name, `..` for a strict
  subset of fields (required when fields are unbound), and field binding in
  struct patterns the same way. A moving subject is consumed; payload
  bindings own their fields.
- `with Clock = fake { ... }` supplies handlers for effects in a block; it is
  covered with effects in chapter 7.
- `return e` moves the value of `e` out of the function. A function with no
  return type returns no value: a call to it may appear only as an
  expression statement.
- Assignment is `lvalue = expression`; an lvalue is an identifier or a
  chain of field accesses rooted at a mutable binding (`var` or `&!self`
  receiver). `let` bindings, value parameters, and `&self` receivers are not
  mutable.

## Functions and Modules

- `fn name(param: Type, ...) uses Effects? -> ReturnType? { body }`: typed
  parameters, an optional effect clause, an optional return type, a block.
- `main` is the process entry point. It is a module-level function with no
  parameters, in an entry module, and it may not carry an effect clause.
- A function without a return type returns no value; such a call is only
  legal as an expression statement, never as an initializer, operand,
  argument, condition, or `return` expression.
- `import path` resolves against the root directory of the program (the
  directory that holds the entry module): `import geometry` →
  `geometry.hm`, `import compiler.parser` → `compiler/parser.hm`. Every
  module resolves its imports against the same root.
- `std.` paths resolve against the bundled standard library. The identifier
  `C` is the built-in C ABI namespace, not a file.
- Compilation is amalgamation: all imported modules merge into one C
  translation unit, under one shared namespace. Name collisions across
  modules are a compile error; import cycles are a compile error.
- `import C` brings in the C ABI types (`C.Int`, `C.SizeT`, …) and the C17
  `<stdlib.h>` memory functions; calling any C function requires the
  `Unsafe` effect.

## Structs and Enums

- Struct: `struct Name : Universe? { field: Type, ... ; methods }` — zero or
  more fields, then zero or more methods; field names unique; optional
  `: Linear`/`: Affine`/`: Free` annotation with the universe rules above.
- Enum: `enum Name : Universe? { Variant, Variant { field: Type, ... }, ... ;
  methods }` — unit variants and record variants, names unique, optional
  annotation; a variant that holds no payload is a unit variant.
- Methods hang off a struct or an enum. `&self` reads, `&!self` writes; a
  method is a function declared inside the type body. The receiver
  borrows rather than consumes, and a field chain rooted at a live
  binding may be borrowed in place as the receiver of a `&self` or `&!self`
  call. Calling a `&!self` method on a `let` binding, a value parameter,
  a `&self` receiver, or any other non-lvalue is a compile error. Inside a
  method, `self` is a borrow and may not be moved; `self` itself is never
  assignable — only fields reachable from it.
- A struct value is constructed with a struct literal `T { f: e, ... }` —
  order-independent, trailing comma permitted, every field initialized
  exactly once. (Partial initialization and duplicate field names are
  not currently checked by the compiler; the C backend's diagnostics are
  the final line of defense.) A field access is `receiver.field`; with a
  `Free` field type it yields a copy, with a moving field type it is a
  compile error.
- A struct is destructured only with `match`. A struct literal with a moving
  field type moves the field; the source name is invalidated.
- An enum value is constructed by qualifying the variant with the enum name
  (`Shape.Circle { radius: 1 }`). It is destructured only with `match`.
- The universe of a struct, enum, or instantiation is the strictest among
  its fields, inferred or declared; generics apply the rule per
  instantiation.

## Generics and Interfaces

- A struct, enum, or function may take one or more type parameters:
  `struct Pair<A, B> { first: A, second: B }`. The scope of a type parameter
  is the declaration that introduces it.
- A bound clause `: Bound+` lists at most one universe bound (`Free` or
  `Affine` — never `Linear`) and any number of interface names. The default
  bound is nothing beyond moving. `Free` means copy, `Affine` means drop.
- A type parameter of a struct or enum need not appear in any field. A
  type parameter of a function must appear in a parameter type or the
  return type.
- Type arguments are written in types and inferred in expressions; every
  generic declaration is checked once, against its bounds, not per
  instantiation.
- Interfaces are named sets of method signatures used to bound a type
  parameter. Conformance is structural — the method signatures must match,
  named after the interface, not by an explicit `implements` clause.
  `&self` satisfies `&!self` in conformance.

## Effects

- An effect is a named set of operations; an operation is a function
  signature with no body, no receiver, no effect clause. An effect is not a
  type — no values of an effect, and an effect name may not appear as a type
  reference.
- A function that uses an effect declares it with `uses` — the order of the
  list is not significant; the same effect twice is a compile error.
- Calling an effect operation goes through the effect name
  (`Clock.now()`), and the call site — not the function's body — chooses
  how the operation is implemented.
- A `with` statement supplies a handler — a struct or enum with a method
  matching each operation signature — for the duration of a block. Effect
  operations may declare `uses Unsafe`; handlers may implement them with
  `uses Unsafe` or omit it.
- The `Unsafe` capability effect is intrinsic. A function that propagates
  unsafe preconditions declares `uses Unsafe`; a function that upholds
  those invariants internally discharges `Unsafe` with `with Unsafe { ... }`.
- `main` is special: it may not carry an effect clause.

## The Standard Library

- Implicit prelude: `print(s)` and `assert(cond)`, ordinary functions using
  no effects.
- `prelude/unsafe.hm`: the intrinsic `Unsafe` effect plus opaque `RawPtr`
  (an untyped `Free` memory address, no literal construction) and `Ptr<T>`
  (a typed `Free` pointer). Safe inspection needs no effects;
  `from_addr`, `copy`, `add`, `read_u8`/`write_u8`, indexed `read`/`write`
  require `Unsafe`. `Ptr.write` moves `T` into raw memory; `Ptr.read`
  produces an owned value. `Unsafe.forget` consumes an `Affine` or `Linear`
  value without cleanup; `Unsafe.bitcast` reinterprets bytes of equal size.
- `prelude/allocator.hm`: the `Allocator` interface (`alloc`, `realloc`,
  `free`) and `AllocResult` (`Ok { ptr: RawPtr }` or `OutOfMemory`).
  `Allocator` is a structural interface, not an effect, so data structures
  can own the allocator that created their buffers.
- `std.alloc`: `SystemAllocator`, a stateless implementation backed by the
  host C allocator (`SystemAllocator.new()`).
- `std.vec`: `struct Vec<T: Free, A: Allocator> : Linear` — a growable
  contiguous array owning its `A` allocator instance. Operations:
  `new`, `len`, `capacity`, `is_empty`, `reserve`, `push`, `pop`, `get`,
  `set`, `clear`, and `Vec.free(v) -> A` which consumes the `Linear` vec and
  returns the allocator. `push` and `reserve` return `bool` on allocation
  failure without modifying the vec; `pop` and `get`/`set` abort on
  out-of-range access. Forgetting `Vec.free(v)` is a compile error.

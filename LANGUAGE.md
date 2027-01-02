# The Hermit Programming Language Specification

## Scope

This document specifies the Hermit programming language. It defines the
language's [types and values](#types-and-values), [modules](#modules) and
[declarations](#declarations), [generics](#generics),
[interfaces](#interfaces), and [effects](#effects),
[statements](#statements) and [expressions](#expressions), and the
[standard library](#standard-library). It is independent of any
implementation: it defines what a Hermit program is and how a conforming
program behaves, and says nothing about how a program is compiled, run, or
delivered.

A program that is accepted by a conforming implementation conforms. A program
that is rejected does not. A conforming implementation accepts every program
that conforms to this document and rejects every program that does not. No
compiler or toolchain is required to exist or to be named by this document.

The contents of this document are normative everywhere except for
informative examples.

## Conventions

- Grammar blocks follow an EBNF-like convention. Alternatives are written
  with `|`; `*` means zero or more occurrences, `+` means one or more, and
  `?` means an optional occurrence; a quoted literal (`'import'`, `'}'`)
  denotes the literal syntax; a bare lower-case hyphenated name
  (`integer-literal`) denotes a nonterminal defined by another rule in this
  document; `(one of)` lists a finite set of alternatives, of which exactly
  one may appear.
- `shall` and `must` state a requirement; `may` grants latitude;
  `should` recommends; `compile error` means the program is rejected by
  an implementation, with no diagnostic message required.
- Examples in `hermit` code blocks are illustrative, not normative. They
  are not required to be self-contained, and any rule they happen to obey
  is incidental.
- A construct marked `Not yet specified` is deliberately unconstrained by
  this document. An implementation may define it in any way whatsoever
  without violating this document. See the inline occurrences of the
  marker for the list of such constructs.

## Terms

The following terms are used throughout this document and are defined here
without re-definition, except where a section extends or specializes one
for a particular construct.

| Term | Definition |
|---|---|
| **Binding** | A name introduced in a scope: by a `let` or `var` declaration, as a function parameter, or by a `match` pattern. |
| **Effect** | A named set of operations. An effect is not a type; there are no values of an effect. |
| **Entry module** | A module that defines a function named `main` that takes no parameters. The `main` function is the process entry point. |
| **Entry point** | The `main` function of an entry module. |
| **Enum** | A user-defined aggregate type introduced by an enum declaration. An enum is a disjoint union of tagged variants. |
| **Function** | A named module-scope declaration with a parameter list, an optional effect clause, an optional return type, and a block. |
| **Handler** | A value of a struct or enum type that has, for each operation of an effect, an instance method named for that operation. A handler is supplied for a duration by a `with` statement. |
| **Interface** | A named set of method signatures used to bound the type parameter of a generic declaration. An interface is neither a type nor an effect. |
| **Lvalue** | An assignable storage location: a name bound to a mutable binding or a chain of field accesses rooted at one. |
| **Module** | A collection of declarations in a single source file. |
| **Region** | A compile-time lexical lifetime tag tied to a `with` borrow block, or the built-in `Static` region that lasts for the entire program. A region is not a type; there are no values of a region. |
| **Struct** | A user-defined aggregate type introduced by a struct declaration. A struct is a named set of fields. |
| **Universe** | Either `Free` or `Linear`. The universe is a property of a type, not of individual values, and it governs how values of that type may be moved, consumed, and copied. A `Free` value is copied freely and discarded silently. A `Linear` value is moved rather than copied and must be consumed explicitly; it has no implicit drop. |
| **Value** | The datum bound to a name or produced by an expression. |

## Types and values

Every Hermit type belongs to one of two _universes_: `Free` or `Linear`. The universe is a property of the type, not of individual values.

- A `Free` value is copied freely and discarded silently.
- A `Linear` value is _moved_ rather than copied, and must be consumed explicitly; it has no implicit drop.

`Linear` is stricter than `Free`.

The primitive types and the C ABI types are `Free`. A user-defined struct or enum takes the strictest universe among its fields: it is `Free` if every field has a `Free` type, and `Linear` if any field has a `Linear` type. This rule is _viral_: a type that contains a `Linear` field is itself `Linear`. For a generic struct or enum the rule applies to each instantiation separately; see [Generics](#generics).

A struct or enum may carry an explicit _universe annotation_; see [Struct declarations](#struct-declarations) and [Enum declarations](#enum-declarations) for the grammar. An annotation may strengthen the universe inferred from the fields but never weaken it:

- `: Linear` forces the type to be `Linear` regardless of its field contents.
- `: Free` is a no-op if every field is `Free`; if any field is `Linear`, `: Free` is a compile error.

No built-in type is `Linear`. `Linear` types arise only through an explicit `: Linear` annotation on a user-defined type, or virally from a user-defined type that contains a `Linear` field. The rules that govern moves and consumption are given under [Move semantics](#move-semantics).

### Move semantics

A value of `Linear` type has one owner at a time and must be _consumed_ exactly once on every terminating execution path. A `Free` value is exempt from every rule in this section: it is copied freely and discarded silently.

**Consuming operations.** A value of `Linear` type is consumed by exactly these operations:

- `let x = e` — moves the value of `e` into `x`.
- `var x = e` — moves the value of `e` into `x`.
- `return e` — moves the value of `e` out of the function.
- A function call `f(e₁, ..., eₙ)` — for each by-value parameter slot of `Linear` type, moves the corresponding argument into the slot. A borrowed parameter (`Ref<T>` or `Mut<T>`) borrows its argument without consuming it.
- A struct literal or enum constructor — moves each field initializer of `Linear` type into the new value.
- `match e { ... }` — destructures `e`; each payload binding owns its field, and `e` itself is no longer accessible after the `match`. In a `match` expression, yielding a `Linear` value from an arm moves it out as the result of the `match`.

**Source-name invalidation.** When a consuming operation reads a value of `Linear` type through a name, that name becomes inaccessible for the rest of its scope. Any subsequent reference to the name is a compile error.

**Silent duplication is forbidden.** Any reference to a name after the value behind it has been consumed is a compile error.

**Explicit consumption of `Linear` values.** A `Linear` value has no implicit drop, and nothing releases it automatically. Each of the following is a compile error:

- A `Linear` binding still live at the end of its enclosing block.
- A `Linear` binding live at the point of a `return`, after the returned expression has been evaluated.
- An expression statement whose result has `Linear` type.
- A `match` pattern that leaves a `Linear` field unbound, whether through `..` or otherwise.
- A field access or method call whose receiver is a `Linear` value that no name holds, such as `make().fd`. The value must be bound first.

These rules apply to every binding: `let` and `var` bindings, value parameters, and `match` payload bindings. Borrowed bindings (`self: Ref<Self>`, `self: Mut<Self>`, and `Ref<T>` / `Mut<T>` parameters) are exempt, since the caller still owns the value.

The obligation to consume a `Linear` value is passed on by moving the value: into another binding, into a function, out through `return`, or into a struct literal or enum constructor, whose type is then itself `Linear`. The obligation is discharged only by destructuring the value with `match`, which consumes it and hands each field to a binding. A `Linear` value whose fields are all `Free` is thereby released; any `Linear` field becomes a binding with the same obligation.

For example:

```hermit
struct Handle : Linear {
  fd: i32,
}

fn close(h: Handle) -> i32 {
  match h {
    Handle { fd } => { return fd; }
  }
}
```

**Branch consistency.** A `Linear` binding that is live at the head of a control-flow construct must be consumed consistently:

- `if c { A } else { B }` — every such binding must be consumed in both `A` and `B`, or in neither.
- `if c { A }` (no else) — `A` may not consume any such binding from the outer scope.
- `while c { A }` — neither `c` nor `A` may consume any such binding, because `A` runs zero or more times. More precisely, at every point where control leaves `A` other than by `return` — the end of `A`, a `break`, or a `continue` — every such binding must be in the state it was in when the loop was entered.
- `match e { arm₁ ... armₙ }` — every such binding must be consumed in every arm, or in none.
- `a && b` and `a || b` — `b` may not consume any such binding, because `b` is evaluated only if `a` does not decide the result.

A branch _terminates_ if its every execution path ends in `return`, `break`, or `continue`. A terminating branch does not participate in the consistency check on subsequent code. This includes a branch whose last statement is itself an `if` with an `else` whose then-arm and else-arm both terminate, or a `match` whose every arm terminates. A `while` statement never terminates in this sense, since its body may not run.

**Leaving a loop body.** A `break` or `continue` leaves every scope between it and the body of its loop, in the same way that `return` leaves every scope of the function. A `Linear` binding declared in those scopes and still live at a `break` or `continue` is a compile error.

**Field access on values of `Linear` type.** Given a value `e` and a field `f`:

- If `f` has `Free` type, `e.f` yields a copy of the field and `e` remains live.
- If `f` has `Linear` type, `e.f` is a compile error. The field can only be obtained by destructuring `e` with `match`.

**Borrowed parameters and receivers.** Receivers (`self: Ref<Self>`, `self: Mut<Self>`) and borrowed parameters (`x: Ref<T>`, `x: Mut<T>`) borrow rather than consume; passing a value of `Linear` type to a borrowed parameter or receiver does not consume it. At a call site, borrowing a non-borrow expression uses the unary borrow operator `&e` (for `Ref<T>`) or `&!e` (for `Mut<T>`); a binding that is already a matching `Ref<T>` or `Mut<T>` borrow (including `self` and `with` borrows) may be passed directly, while downgrading a `Mut<T>` binding to `Ref<T>` uses `&b`. Method receivers (`x.method(...)`) and `==`/`!=` operands borrow implicitly. A field chain rooted at a live binding (such as `self.alloc` in `self.alloc.alloc(...)` or `&w.h` in `inspect(&w.h)`) may likewise be borrowed in place even when a field along the chain has `Linear` type. Passing an unbound `Linear` temporary to a borrowed receiver or parameter is a compile error; bind it to a name first. A consuming receiver is not yet specified.

Within a single call, if any borrowed receiver or argument is mutable (`self: Mut<Self>` or `Mut<T>`), no other borrowed receiver or argument in that call may overlap the same place (the same root binding with one field chain a prefix of the other). Multiple immutable borrows of the same place (such as `a == a` or `a.eq(&a)`) and mutable borrows of disjoint struct fields (such as `swap(&!p.x, &!p.y)`) are permitted.

**Borrowed bindings may not be moved.** Inside the body of a function or method, a `self: Ref<Self>`, `self: Mut<Self>`, `Ref<T>`, or `Mut<T>` binding denotes a borrow. Any consuming operation on it — `let x = b`, `var x = b`, `return b`, passing `b` to a by-value parameter of `Linear` type, embedding `b` in a struct literal or enum constructor, or using `b` as the subject of `match` — is a compile error when its type is `Linear`. Bindings introduced inside the body follow the normal rules and may be moved.

**Assignment to a binding of `Linear` type.** Assigning to a `var` whose type is `Linear` is a compile error, because the old value would be overwritten without being consumed. Such a `var` may be initialized but not reassigned.

Restricting which code may destructure a `Linear` struct is governed by [Export declarations](#export-declarations) (structs with methods have private fields outside their defining module).

### Type references

A type annotation appears in a constant declaration, a parameter declaration, a return type, a struct field declaration, or a `let` or `var` declaration. A type reference denotes a primitive type, a C ABI type, a user-defined struct or enum type, or a type parameter:

```
type-ref ::=
  primitive-type
  c-abi-type
  'Self'
  identifier
  identifier type-args
```

The third alternative, `Self`, is permitted only inside a struct, enum, or interface declaration: inside a struct or enum it denotes the enclosing type (applied to its own type parameters if generic), and inside an interface it stands for the implementing type. `Self` is reserved and takes no type arguments. The fourth alternative, an identifier, names a struct or enum previously declared in the module that is not generic, or a [type parameter](#type-parameters) in scope. The fifth alternative names a generic struct or enum together with its [type arguments](#type-arguments).

### Primitive types

Hermit provides a fixed set of primitive types: the boolean type `bool`, the signed integers, and the unsigned integers.

```
primitive-type ::= (one of)
  bool
  i8 i16 i32 i64 isize
  u8 u16 u32 u64 usize
```

These are the recommended types for regular Hermit code.

Every primitive integer type `T` (`i8`, `i16`, `i32`, `i64`, `isize`, `u8`, `u16`, `u32`, `u64`, `usize`) provides two built-in associated constants:

- `T.MIN` — the smallest value representable by `T` (`0` for unsigned types, `-2^(N-1)` for an `N`-bit signed type).
- `T.MAX` — the largest value representable by `T` (`2^N - 1` for an `N`-bit unsigned type, `2^(N-1) - 1` for an `N`-bit signed type).

`T.MIN` and `T.MAX` have strictly type `T` (they do not implicitly convert to other integer types), are immutable compile-time constant expressions, and may be used in runtime expressions, module-level `const` initializers, contracts, and freestanding code. For `isize` and `usize`, their values match the target pointer width. Accessing any other member on a primitive integer type, assigning to `T.MIN` or `T.MAX`, mutably borrowing them, or calling them as methods is a compile error.

### C ABI types and C header imports

C ABI compatibility types are exposed under the `C` namespace, which becomes available after `import C` (or `import C "<header>"`). A built-in C ABI type has the form `C.Name`:

```
c-abi-type ::=
  'C' '.' c-abi-name
  'C' '.' identifier

c-abi-name ::= (one of)
  Char SChar UChar
  Short UShort
  Int UInt
  Long ULong
  LongLong ULongLong
  SizeT PtrDiffT
  Float Double
  Bool Str
```

C ABI types are intended for interoperability boundaries. Regular Hermit code should prefer the primitive types (`i*`, `u*`, `bool`).

- `C.Bool` is the C17 `_Bool` type; boolean literals `true` and `false` unify with `C.Bool` when `C.Bool` is expected. `C.Bool` implements `Eq`.
- `C.Str` is an immutable NUL-terminated C string pointer (`const char *`); string literals unify with `C.Str` when `C.Str` is expected. `C.Str` implements `Eq` by pointer address and provides type methods `C.Str.null() -> C.Str` and `C.Str.from_ptr(p: ConstPtr<C.Char>) -> C.Str`, and instance methods `is_null(self: Ref<Self>) -> bool`, `as_ptr(self: Ref<Self>) -> ConstPtr<C.Char>`, and `to_raw(self: Ref<Self>) -> ConstRawPtr`.

A module may import declarations from C headers with `import C "<header.h>"` (angle brackets for system/include-path headers) or `import C "header.h"` (relative to the importing module's directory or `-I` paths). Multiple `import C "..."` declarations may appear in one module. Imported C declarations are scoped strictly to the importing module's `C` namespace:

- **Functions:** every imported C function is an `unsafe fn` called as `unsafe C.name(...)` (requiring `import unsafe`). Variadic C functions are rejected at compile time.
- **Opaque C types:** incomplete C structs and unions (such as `typedef struct SDL_Window SDL_Window;`) are exposed as opaque `C.Name` types. They may appear only as the element type of `Ptr<C.Name>` or `ConstPtr<C.Name>`; using an opaque C type by value or calling `read`, `write`, `elem_size`, or `elem_align` on a pointer to one is a compile error.
- **C structs and unions:** complete C structs and unions are `Free` types exposed as `C.Name`. Both support `C.Name.zeroed()` to produce a zero-initialized value. Complete C structs also support struct literals `C.Name { field: expr, ... }` (unlisted fields are zero-initialized). Constructing a C union with a struct literal or matching on a C union or opaque C type is a compile error, and accessing a field of a C union requires `import unsafe`.
- **C constants and globals:** C `enum` enumerators and object-like `#define` integer, floating-point, and string constant macros are exposed as `C.NAME` (integer constants take their type from integer context). External C variables (such as `C.stderr`) are exposed as `C.name`.
- **C typedef aliases:** non-record typedefs (such as `C.Uint32` or `C.SDL_Keycode`) resolve to their underlying Hermit or C ABI types (`uint32_t` -> `u32`, `size_t` -> `C.SizeT`, `const char *` -> `C.Str`, `void *` -> `RawPtr`, `const void *` -> `ConstRawPtr`, `T *` -> `Ptr<T>`, `const T *` -> `ConstPtr<T>`).

Pass `-I`, `-D`, `-L`, `-l`, `--pkg-config <pkg>`, and companion `.c`/`.o`/`.a` files to `hc` when compiling and linking against external C libraries. Use `hc --inspect-c "<header>"` (with optional `--filter <substr>`) to inspect the Hermit signatures extracted from a C header.

Pass `-fsanitize=<kind>` to forward a sanitizer flag through to the system compiler — `-fsanitize=address`, `-fsanitize=undefined`, `-fsanitize=thread`, or a comma list such as `-fsanitize=undefined,address`. `hc` forwards the flag verbatim and adds `-g` automatically, so optimized stack traces carry line information. Extra `.c`/`.o`/`.a` inputs are not recompiled, so they are not instrumented; build them with their own sanitizer-enabled `$CC` wrapper if they need coverage.

## Modules

An Hermit program organizes code into _modules_. A module is a collection of declarations defined in a single source file. A source file has the form:

```
module ::=
  module-decl*

module-decl ::=
  import-decl
  export-decl
  const-decl
  function-decl
  struct-decl
  enum-decl
  effect-decl
  interface-decl
  spec-decl
  prop-decl
```

A source file uses the extension `.hm`.

A module is called an _entry module_ if it defines a function named `main` that takes no parameters. The `main` function is the process entry point and does not need to be listed in an `export` declaration. Like any function, it may omit its return type. Its signature has the form:

```hermit
fn main() {
}
```

The `main` function is special: it may not be declared `unsafe` and may not carry an effect clause; see [Effects](#effects).

## Declarations

### Import declarations

An import declaration brings another module into the current module's scope. It has the form:

```
import-decl ::=
  'import' 'unsafe' ';'
  'import' 'C' string-literal? ';'
  'import' module-path ';'

module-path ::=
  identifier
  module-path '.' identifier

export-decl ::=
  'export' '{' export-list? '}'

export-list ::=
  export-item
  export-list ',' export-item
  export-list ','

export-item ::=
  identifier
  identifier '.' identifier
```

A module path names a source file relative to the _root directory_ of the program, which is the directory that holds the entry module. Each identifier but the last names a directory, and the last names the file: `import geometry` resolves to `geometry.hm` in the root directory, and `import compiler.parser` resolves to `compiler/parser.hm`. Every module of a program resolves its imports against the same root directory, whatever directory the importing module is in.

Compilation uses an amalgamation strategy: all imported modules are merged into a single generated C translation unit. The declarations of all modules share one namespace, so two modules of a program may not declare a constant, a function, a type, an effect, or an interface with the same name. A module is merged after the modules it imports, and a module that is imported more than once is merged once. A cycle of imports is a compile error.

**Not yet specified.** Namespaces and importing from outside the root directory are not yet specified.

The identifier `C` names the built-in C ABI namespace rather than a source file; `import C` brings the C ABI types listed under [C ABI types and C header imports](#c-abi-types-and-c-header-imports) into scope, and `import C "<header>"` or `import C "header.h"` additionally imports declarations from that C header into the module's `C` namespace.

The keyword `unsafe` names the built-in unsafe namespace rather than a source file and has no submodules (`import unsafe.foo` is a compile error). `import unsafe` brings the unsafe prelude declarations (`bitcast`, `forget`, `RawPtr`, `ConstRawPtr`, `Ptr<T>`, and `ConstPtr<T>`) into scope and permits `unsafe` call expressions in the importing module. A module without `import unsafe` may not reference those declarations or write `unsafe` calls.

Imports whose path begins with `std.` resolve against the bundled standard library (`HERMIT_STD` if set, otherwise `std/` relative to the compiler).

### Export declarations

An export declaration specifies which declarations of the current module are visible to other modules that import it. It has the form:

```
export-decl ::=
  'export' '{' export-list? '}'

export-list ::=
  export-item
  export-list ',' export-item
  export-list ','

export-item ::=
  identifier
  identifier '.' identifier
```

Everything declared in a module is always accessible within that same module. Across module boundaries, declarations are private by default: a module with no `export` declaration (or an empty `export {}`) exports nothing. A module may contain at most one `export` declaration; a second `export` declaration is a compile error.

Each `export-item` must name a declaration defined in the current module (re-exporting an imported declaration is a compile error), and each item may appear at most once in the `export` block:

- A bare `identifier` exports a constant, function, struct, enum, effect, or interface declared in the current module. Exporting an `enum` exports all of its variants; exporting an `effect` exports all of its operations; exporting an `interface` exports all of its methods.
- A dotted `Type.method` exports a type method or instance method declared on the struct or enum `Type` in the current module. `Type` must also be exported in the same `export` block, and `Type` must declare a method named `method`; otherwise it is a compile error. Using `Name.member` for a constant, effect, or interface is a compile error.

**Struct field privacy.** Whether a struct's fields are accessible outside its defining module is determined by whether the struct declares any methods:

- A struct with **no methods** has _public fields_: when the struct is exported, other modules may read and assign its fields, construct values with a struct literal `T { ... }`, and destructure values with `match`.
- A struct with **one or more methods** has _private fields_: its fields are accessible only inside its defining module. Outside its defining module, reading or assigning its fields, borrowing a field as a method receiver, constructing it with a struct literal, or destructuring it with `match` are all compile errors.
- An exported struct with no methods may not carry an explicit `: Linear` universe annotation, because external code could destructure it with `match` and bypass cleanup. Add methods so its fields are private, or leave its universe inferred from its fields.

**Interface conformance and effect handlers.** When checking whether a type `T` implements an interface `I` or handles an effect `E` from another module, only methods of `T` that are exported are considered.

**Generics.** An instantiation of a generic type or function keeps the defining module and export status of its generic declaration; the visibility of type arguments is checked at the instantiation site.

For example:

```hermit
export {
  Point,
  Handle,
  Handle.open,
  Handle.close,
}

// No methods: fields `x` and `y` are public to importing modules.
struct Point {
  x: i32,
  y: i32,
}

// Has methods: field `fd` is private to this module; only `open` and `close` are exported.
struct Handle : Linear {
  fd: i32,

  fn open(fd: i32) -> Handle { return Handle { fd: fd }; }
  fn close(h: Handle) -> i32 {
    match h {
      Handle { fd } => { return fd; }
    }
  }
}
```

### Constant declarations

A constant declaration introduces a named, immutable compile-time constant at module scope. It has the form:

```
const-decl ::=
  'const' identifier ':' type-ref '=' expression ';'
```

Constant declarations are permitted only at module scope; writing `const` inside a block is a compile error. The type annotation is required, and the declared type must belong to the `Free` universe (a primitive type, a C ABI type, or a `Free` struct or enum, including concrete generic instantiations). Declaring a constant of a `Linear` type is a compile error.

Constants share the module-level namespace with functions, types, effects, and interfaces: a constant may not have the same name as another module-level declaration, a built-in function, `C`, or a primitive type. Across module boundaries, a constant is private by default and is exported by naming it in the module's [`export` declaration](#export-declarations). Inside a function or method body, a local binding (`let`, `var`, parameter, or `match` binding) may shadow a constant.

The initializer must be a compile-time constant expression whose type matches the declared type. A constant expression may consist of:

- integer, byte, and boolean literals;
- primitive integer limit constants (`T.MIN` and `T.MAX` for any primitive integer type `T`);
- references to other visible module-level constants (in any declaration order, provided there is no cycle of references);
- unary operators (`!`, `+`, `-`, `~`) and binary operators (`+`, `-`, `*`, `/`, `%`, `&`, `|`, `^`, `<<`, `>>`, `==`, `!=`, `<`, `<=`, `>`, `>=`, `&&`, `||`) on primitive and C ABI values, evaluated under the same width, shift, and short-circuit rules as runtime expressions;
- integer casts (`e as T`), with the same wrapping semantics as runtime casts;
- struct literals, enum constructors (unit and record variants), and field access on constant structs.

Function calls, method calls (including `==` and `!=` on struct or enum types, which invoke `eq`), string literals, local bindings, and non-constant identifiers are not allowed in constant initializers. Division or modulo by zero, signed division or modulo overflow (`MIN / -1`), out-of-range untyped integer values, missing or duplicate struct/enum fields, and cyclic constant definitions are compile errors.

A constant is immutable: assigning to a constant or any field reachable from it, calling a `self: Mut<Self>` method on it, or passing it to a `Mut<T>` parameter is a compile error. A constant may be read, copied, borrowed immutably (`Ref<T>` and `self: Ref<Self>`), compared with `==`/`!=`, or destructured with `match`. A constant cannot be named directly as a `with` handler; bind it to a local variable first.

For example:

```hermit
export {
  FRACUNIT,
  MF_SOLID,
  MF_SHOOTABLE,
  ORIGIN,
}

const FRACBITS: u32 = 16;
const FRACUNIT: i32 = 1 << FRACBITS;
const MF_SOLID: u32 = 1 << 1;
const MF_SHOOTABLE: u32 = 1 << 2;
const MF_DEFAULT: u32 = MF_SOLID | MF_SHOOTABLE;

struct Point : Eq {
  x: i32,
  y: i32,
}

const ORIGIN: Point = Point { x: 0, y: 0 };
```

### Function declarations

A function declaration introduces a named function at module scope. It has the form:

```
function-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' parameter-list? ')' effect-clause? return-type? block

parameter-list ::=
  parameter
  parameter-list ',' parameter

parameter ::=
  identifier ':' param-type

param-type ::=
  'Ref' '<' type-ref (',' identifier)? '>'
  'Mut' '<' type-ref (',' identifier)? '>'
  type-ref

return-type ::=
  '->' type-ref
```

A function takes zero or more parameters. Each parameter carries a parameter type: `name: T` takes a value by move (or copy for `Free` types), `name: Ref<T>` borrows a value immutably, and `name: Mut<T>` borrows a value mutably. A borrowed parameter may also name a lexical [region](#regions) (`name: Ref<T, R>` or `name: Mut<T, R>`), requiring the caller to pass a regional borrow from a `with` block or enclosing regional parameter. Borrowed parameters are non-escaping parameter modes rather than first-class value types: `Ref<T>` and `Mut<T>` (with or without a region argument `R`) may appear only in parameter lists (functions, methods, effects, and interfaces), not in fields, local annotations, return types, or type arguments. Passing an argument to a `Mut<T>` parameter requires a mutable lvalue root (`var`, `self: Mut<Self>`, or `Mut<T>`), under the same rules as [Assignment statement](#assignment-statement). The optional `return-type` declares the type of the value the function returns, using `-> type`. The optional `effect-clause` lists the effects the function uses; see [Effect clauses](#effect-clauses). The optional `type-params` makes the function generic; see [Generics](#generics). The function body is a block.

Prefixing a function with `unsafe` marks it as having unchecked preconditions that callers must uphold. Calling an `unsafe` function requires `import unsafe` and an `unsafe` call expression (see [Call expression](#call-expression)), even inside the body of another `unsafe` function. The `main` function may not be declared `unsafe`.

A function without a return type returns no value. A call to such a function has no value: it may appear only as an [expression statement](#expression-statement), and using it anywhere a value is required — as an initializer, an operand, an argument, a condition, or the expression of a `return` — is a compile error.

```hermit
fn log(code: i32) {
  if code == 0 {
    return;
  }
  print("failed\n");
}
```

The same holds for methods and for the operations of an effect.

### Struct declarations

A struct declaration introduces a user-defined aggregate type at module scope. It has the form:

```
struct-decl ::=
  'struct' identifier type-params? conformance-clause? '{' field-list? method-decl* '}'

conformance-clause ::=
  ':' conformance-list

conformance-list ::=
  conformance-item
  conformance-list '+' conformance-item

conformance-item ::=
  'Free'
  'Linear'
  identifier

field-list ::=
  field-decl
  field-list ',' field-decl
  field-list ','

field-decl ::=
  identifier ':' type-ref
```

A struct body contains zero or more field declarations followed by zero or more method declarations; methods are described under [Methods](#methods). Field names must be unique within a struct. Field types may be primitive types, C ABI types, or previously declared struct or enum types. The declared name is usable as a type in subsequent type annotations, including parameter types, return types, and other struct fields. A trailing comma is permitted after the last field.

The optional `conformance-clause` lists at most one universe (`Free` or `Linear`) and any number of distinct [interface](#interfaces) or [effect](#effects) names, separated by `+`, in any order (for example, `struct SystemAllocator : Allocator`, `struct FakeClock : Clock`, `struct Point : Eq`, or `struct Handle : Linear + Eq`):

- A universe item declares the struct's universe (see [Types and values](#types-and-values)): `: Linear` forces the struct to be `Linear`; `: Free` is rejected if any field is `Linear`. Without a universe item, the universe is inferred from the fields.
- Each interface or effect name is checked at the declaration site to ensure the struct satisfies that interface or is a [handler](#handlers) for that effect (for a generic struct, checked once against its type parameter bounds).
- If `Eq` is listed and the struct does not define a manual `eq` method, the compiler synthesizes structural `fn eq(self: Ref<Self>, other: Ref<Self>) -> bool`, comparing every field in declaration order by borrowing each field without moving or copying it; every field's type must implement `Eq`. If the struct defines a manual `eq` method, that method is verified against `Eq` instead.

The optional `type-params` makes the struct generic; see [Generics](#generics).

A struct value is constructed with a struct literal of the form `T { f: e, ... }`, where the fields may appear in any order and a trailing comma is permitted. Every field must be initialized exactly once: a literal that leaves a field out, names a field twice, or names a field the struct does not declare is a compile error. The same holds for the payload fields of an [enum constructor](#enum-constructor). Struct literals are not permitted as the condition expression of an `if` or a `while`; parenthesize the expression when one is required there.

Fields are accessed with `receiver.field-name`, where `receiver` has struct type. Struct values are passed to functions, returned from functions, and assigned through `let` by value. A struct value is destructured into its fields by a [`match` statement](#match-statement). Outside the struct's defining module, field access, struct literal construction, and `match` destructuring are permitted only when the struct is exported and declares no methods; see [Export declarations](#export-declarations).

### Enum declarations

An enum declaration introduces a tagged union type at module scope. It has the form:

```
enum-decl ::=
  'enum' identifier type-params? conformance-clause? '{' variant-decl-list? method-decl* '}'

variant-decl-list ::=
  variant-decl
  variant-decl-list ',' variant-decl
  variant-decl-list ','

variant-decl ::=
  identifier
  identifier '{' field-list? '}'
```

An enum is a disjoint union of named _variants_. A variant is either a _unit variant_ (no payload) or a _record variant_ (a named payload field list with the same grammar as a struct's field list). Variant names must be unique within an enum. A trailing comma is permitted after the last variant.

The optional `conformance-clause` follows the same rules as for structs: at most one universe (`Free` or `Linear`) and any number of distinct interface or effect names separated by `+`. `: Linear` forces the enum to be `Linear`; `: Free` is rejected if any variant payload field has a `Linear` type. Without a universe item, the universe is inferred from the variant payload fields. Every named interface or effect is verified at the declaration site; if `Eq` is listed and the enum does not define a manual `eq` method, the compiler synthesizes `fn eq(self: Ref<Self>, other: Ref<Self>) -> bool` comparing the variant tag and matching payload fields by borrowing without moving or copying (every payload field across all variants must implement `Eq`, and no variant may be named `eq`).

The optional `type-params` makes the enum generic; see [Generics](#generics).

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

### Methods

A method is a function declared inside a struct or enum body. Methods come in two kinds:

- A _type method_ takes no implicit receiver and is called on the type itself.
- An _instance method_ takes a _receiver_ — `self: Ref<Self>` (immutable borrow) or `self: Mut<Self>` (mutable borrow) — as its first parameter and is called on a value of that type.

```
method-decl ::=
  type-method-decl
  instance-method-decl

type-method-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' parameter-list? ')' effect-clause? return-type? contract-clause* block

instance-method-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' receiver (',' parameter-list)? ')' effect-clause? return-type? contract-clause* block

receiver ::=
  'self' ':' 'Ref' '<' 'Self' (',' identifier)? '>'
  'self' ':' 'Mut' '<' 'Self' (',' identifier)? '>'
```

The receiver form determines what the method may do with `self`. A `self: Ref<Self>` receiver is an _immutable borrow_: the method may read `self` and its fields but may not assign to them. A `self: Mut<Self>` receiver is a _mutable borrow_: the method may also assign to fields reachable from `self`. See [Assignment statement](#assignment-statement).

A method may declare region parameters (`<R: Region>`) of its own — but not type parameters — and an instance method may bind its receiver's lexical region with `self: Ref<Self, R>` or `self: Mut<Self, R>` so it can return a region-tagged view (such as `Vec.as_slice<R: Region>(self: Ref<Self, R>) -> Slice<T, R>`). Calling such a method requires a regional borrow receiver introduced by a [`with` statement](#with-statement) or enclosing regional borrow parameter.

A method may be declared `unsafe` and may carry an effect clause under the same rules as a function; see [Function declarations](#function-declarations) and [Effect clauses](#effect-clauses).

Method names must be unique within their enclosing type. Inside an enum, a method name must also not collide with any variant name, because both share the `EnumName.identifier` form at the call site.

For example:

```hermit
struct Point {
  x: i32,
  y: i32,

  fn origin() -> Point {
    return Point { x: 0, y: 0 };
  }

  fn squared_length(self: Ref<Self>) -> i32 {
    return self.x * self.x + self.y * self.y;
  }
}

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },

  fn unit_circle() -> Shape {
    return Shape.Circle { radius: 1 };
  }

  fn area(self: Ref<Self>) -> i32 {
    match self {
      Circle    { radius }        => { return 3 * radius * radius; }
      Rectangle { width, height } => { return width * height; }
    }
  }
}
```

A type method is called by qualifying the enclosing type's name with `.` and the method name: `Point.origin()`, `Shape.unit_circle()`. An instance method is called the same way on a value of that type: `p.squared_length()`, `s.area()`. Inside an instance method, `self` refers to the receiver and has the enclosing type. An instance method on an enum may use `match self { ... }` to dispatch on the receiver's variant.

## Generics

A struct, an enum, or a function may be _generic_. A generic declaration has one or more _type parameters_ and stands for a family of types or functions: one for each choice of _type arguments_.

```hermit
enum Option<T> {
  None,
  Some { value: T },
}

struct Pair<A, B> {
  first: A,
  second: B,
}

fn swap<A, B>(p: Pair<A, B>) -> Pair<B, A> {
  match p {
    Pair { first, second } => { return Pair { first: second, second: first }; }
  }
}

fn main() {
  let p: Pair<i32, bool> = Pair { first: 1, second: true };
  let q = swap(p);                        // Pair<bool, i32>
  let none: Option<u8> = Option.None;
}
```

### Type parameters

A type parameter list follows the name of a struct, an enum, or a function:

```
type-params ::=
  '<' type-param-list ','? '>'

type-param-list ::=
  type-param
  type-param-list ',' type-param

type-param ::=
  identifier bound-clause?

bound-clause ::=
  ':' bound-list

bound-list ::=
  bound
  bound-list '+' bound

bound ::=
  'Free'
  'Region'
  identifier
```

A type parameter is a type name unless bounded by `Region`, in which case it is a _region parameter_; see [Regions](#regions). Its scope is the declaration that introduces it: for a struct or an enum, the field types and the signatures and bodies of the methods; for a function, the parameter types, the return type, and the body. Within its scope a type parameter is used wherever a [type reference](#type-references) may appear, and a region parameter is used wherever a region argument is expected.

A `bound-clause` is either `: Region` alone or one or more bounds separated by `+`: at most one universe bound (`Free`) and any number of distinct [interface](#interfaces) names, in any order. Combining `Region` with any other bound, naming two universe bounds, naming `Linear`, naming the same interface twice, or naming something that is not an interface is a compile error.

The following are compile errors:

- two type or region parameters of one declaration with the same name;
- a parameter with the name of a primitive type, `Region`, `Static`, `Ref`, `Mut`, or of a constant, a struct, an enum, an effect, or an interface declared in the program;
- type arguments applied to a type parameter, as in `T<i32>`;
- a type or region parameter of a function that appears neither in a parameter type, a parameter's region, nor the return type, since no call could determine it.

A type parameter of a struct or an enum need not appear in any field. Such a parameter distinguishes instantiations without changing what they hold:

```hermit
struct Id<T> {
  index: u32,
}
```

A method uses the type parameters of its enclosing type and declares no type parameters of its own, though it may declare region parameters (`<R: Region>`). The `main` function and the operations of an effect have no type or region parameters.

### Regions

A _region_ is a compile-time lifetime tag. A region is not a value type: `Region`, `Static`, and active region names may not appear as standalone value types or in non-region type argument slots, and conversely a value type may not appear in a `Region` argument slot.

There are three kinds of regions:

- **`Static`** — the built-in region that lasts for the entire program (for example, string literals have type `Slice<u8, Static>`). Values parameterized by `Static` may be returned freely and stored in any struct.
- **Lexical `with` regions** — introduced by `with r = &target { ... }` or `with m = &!target { ... }`; see [With statement](#with-statement). Each `with` borrow creates a distinct region valid only inside its block.
- **Region parameters (`<R: Region>`)** — generic parameters on structs, enums, functions, and methods that range over any region.

Two instantiations with different regions (such as `Slice<u8, Static>` and `Slice<u8, r>`) are distinct types at compile time. Because a `with` region `r` is not in scope outside its block, no value whose type mentions `r` (directly or inside a struct, enum, or `Vec`) can escape the block via `return` or assignment to an outer `var`. All region arguments are erased after checking, so distinct regions share one C representation and one C function with zero runtime overhead.

**Region elision in function signatures.** In a top-level function signature, if a parameter type omits trailing `Region` arguments of a generic type (for example `Slice<u8>` for `Slice<T: Free, R: Region>`), the compiler synthesizes a fresh region parameter for each omitted region. If the return type omits trailing `Region` arguments and the function has exactly one input region parameter, that region is reused; otherwise omitting a region in the return type is a compile error.

```hermit
fn trim(s: Slice<u8>) -> Slice<u8> { ... }          // elides <R: Region>
fn same(a: Slice<u8>, b: Slice<u8>) -> bool { ... } // elides <R1: Region, R2: Region>
```

### Type arguments

A generic struct or enum is used as a type by giving it type arguments:

```
type-args ::=
  '<' type-arg-list '>'

type-arg-list ::=
  type-ref
  type-arg-list ',' type-ref
```

The result, such as `Option<i32>` or `Pair<u8, Option<bool>>`, is an _instantiation_ of the generic type. An instantiation is an ordinary type: it has the fields, variants, and methods of its declaration, with every type parameter replaced by the corresponding type argument.

- The number of type arguments must equal the number of type parameters.
- A type argument is any type: a primitive type, a C ABI type, a struct or enum, another instantiation, or a type parameter in scope. The name of an effect or an interface is not a type.
- Each type argument must satisfy every bound of its type parameter; see [Universes of type parameters](#universes-of-type-parameters) and [Interfaces](#interfaces).
- In a type reference, a generic struct or enum is always written with its type arguments, also inside its own declaration: a method of `Pair<A, B>` that returns its own type declares the return type `Pair<A, B>`. The bare name `Pair` is not a type.
- Giving type arguments to a struct or enum that is not generic is a compile error.

Two instantiations are the same type if they instantiate the same declaration with the same type arguments. `Option<i32>` and `Option<u32>` are different types, and nothing converts between them.

Inside a type argument list, the characters `>=` are read as `>` followed by `=`, so `let x: Option<i32>= e` needs no space. A [cast](#cast-expression) converts only to integer types, so the type after `as` never takes type arguments, and `n as u64 < limit` is a comparison.

### Universes of type parameters

The bound of a type parameter says which types may be its argument, and how the declaration may treat a value of that type:

| Parameter | Accepted type arguments | Inside the declaration, the parameter is |
|---|---|---|
| `T` | a type of any universe | `Linear` |
| `T: Free` | a `Free` type | `Free` |

A bound is an upper limit on strictness. Passing a type argument whose universe is stricter than the bound is a compile error. When the type argument is itself a type parameter, its universe is the one in the third column for its own bound.

**A generic declaration is checked once.** Its fields, signatures, and bodies are checked with each type parameter standing for an unknown type of the universe in the third column, under the rules of [Move semantics](#move-semantics). The check does not depend on how the declaration is used, and a declaration that passes it is correct for every type argument that satisfies the bounds. A program that passes a `Free` type for an unbounded parameter is accepted, because every rule for a `Linear` value is also met by a `Free` one.

So the body of a function with an unbounded parameter must move each value of that type exactly once, and may neither copy it nor let it go out of scope. A `: Free` bound relaxes this:

```hermit
fn unwrap_or<T: Free>(o: Option<T>, fallback: T) -> T {
  match o {
    None           => { return fallback; }
    Some { value } => { return value; }      // 'fallback' is discarded here
  }
}

fn both<T: Free>(x: T) -> Pair<T, T> {
  return Pair { first: x, second: x };       // 'x' is copied
}
```

Without `: Free`, `unwrap_or` is a compile error because `fallback` is still live at the second `return`, and `both` is a compile error because `x` is used after it has been moved.

**The universe of an instantiation** is found by the rule under [Types and values](#types-and-values), applied to the fields after the type arguments have been substituted: `Option<i32>` is `Free`, and `Option<Handle>` is `Linear` when `Handle` is. Inside a generic declaration, the same rule is applied with each type parameter at the universe of its bound, so `Option<T>` is `Linear` in the body of a function whose `T` is unbounded.

**A universe annotation on a generic struct or enum** applies to every instantiation, and is checked once against the bounds:

- `: Linear` makes every instantiation `Linear`.
- `: Free` is a compile error unless every field has `Free` type, which requires every type parameter that appears in a field to be bounded by `Free`.

**Methods that read `self`.** A borrowed `self` of `Linear` type may not be matched, and a field of `Linear` type may not be read through it; see [Move semantics](#move-semantics). These rules apply to a generic type as written, so a method of `Option<T>` may match on `self` only if `T` is bounded by `Free`:

```hermit
enum Maybe<T: Free> {
  Nothing,
  Just { value: T },

  fn get_or(self: Ref<Self>, fallback: T) -> T {
    match self {
      Nothing        => { return fallback; }
      Just { value } => { return value; }
    }
  }
}
```

A generic type whose parameter is not `Free` is taken apart by a function that receives it by move, as `unwrap_or` does.

### Values of parameter type

Inside a generic declaration, nothing is known about a type parameter except its universe and its [interface](#interfaces) bounds. A value whose type is a type parameter may be:

- bound by `let` or `var`, passed as an argument, returned, and stored in a struct literal or an enum constructor;
- copied or discarded by going out of scope, if the parameter is bounded by `Free`;
- the receiver of an instance method declared by an interface in the parameter's bounds (and a type method declared by such an interface may be called on the parameter name itself);
- an operand of `==` or `!=`, if the parameter is bounded by the prelude [`Eq`](#equality-interface-preludeeqhm) interface.

Every other use is a compile error: any other operator (including `<`, `+`, and `==`/`!=` without an `Eq` bound); a [cast](#cast-expression) to or from the parameter type; a field access; a method call not in the parameter's interface bounds; a `match` on the value; and a struct literal or enum constructor of the parameter type. An integer, boolean, or string literal does not have a parameter type.

### Inference of type arguments

Type arguments are written only in type references. An expression never contains them: a struct literal, an enum constructor, a type method call, and a call to a generic function name the generic declaration alone, and the type arguments are _inferred_. Writing `Pair<i32, bool> { ... }`, `Option<u8>.None`, or `swap<i32, bool>(p)` is a compile error.

Each type parameter is determined from two sources.

**The operands.** The type of each field initializer or argument is matched against the declared type of its field or parameter. In `Pair { first: 1, second: true }`, `B` is `bool`. In `swap(p)` with `p` a `Pair<i32, bool>`, the parameter type `Pair<A, B>` gives `A` as `i32` and `B` as `bool`.

**The expected type.** An expression has an _expected type_ when it is:

- the initializer of a `let` or `var` that has a type annotation;
- the right-hand side of an assignment;
- the expression of a `return`, in a function that declares a return type;
- an argument, where the parameter type is known;
- a field initializer in a struct literal or an enum constructor.

The expected type is matched against the type the expression would have: the instantiation, for a struct literal or an enum constructor, and the declared return type, for a call. In `let none: Option<u8> = Option.None`, the annotation gives `T` as `u8`.

The following rules complete the inference:

- Every type parameter must be determined. Otherwise the expression is a compile error, and the remedy is a type annotation on the binding that receives it.
- If both sources determine a parameter, or two operands do, they must agree; otherwise the expression is a compile error. Nothing is converted to make them agree.
- An integer literal has no type of its own and determines nothing. If its field or parameter type is a type parameter that something else determines, the literal takes that type, which must be an integer type or a C ABI numeric type, and must fit. If nothing else determines that parameter, it is `i32`, as for a `let` without an annotation.
- An expected type that still contains an undetermined type parameter determines nothing. In `swap(Pair { first: 1, second: Option.None })`, the inner `Option.None` has nothing to determine its `T`, which is a compile error.

```hermit
let a = Option.Some { value: 3 };                // Option<i32>
let b: Option<u8> = Option.Some { value: 3 };    // Option<u8>
let c = Option.None;                             // ERROR: cannot infer 'T'; annotate 'c'
let d: Option<u8> = Option.Some { value: a };    // ERROR: 'value' has type 'Option<i32>', expected 'u8'
```

An instance method call infers nothing: the type of the receiver is an instantiation, and it fixes the type arguments. A `match` pattern names a struct or a variant without type arguments, as for a type that is not generic.

### Instantiation

A program uses a generic declaration at finitely many instantiations. A program in which a generic function would call itself with ever larger type arguments, as in a function `grow<T>` whose body calls `grow` with an argument of type `Option<T>`, is rejected.

An instantiation of a generic struct or enum may be a [handler](#handlers) for an effect. Whether it is one is decided for the instantiation, with the type arguments substituted into the signatures of its methods.

A generic function and a method of a generic type may carry an [effect clause](#effect-clauses), under the same rules as any other function.

This specification does not say how generic code is compiled. An implementation may compile each instantiation separately or share code between them; the two are not distinguishable by a program.

**Not yet specified.** Type arguments written in expressions, type parameters on methods, generic effects, default type arguments, and ordering or arithmetic operator bounds on type parameters are not yet specified.

## Interfaces

An _interface_ is a named set of method signatures used to bound [type parameters](#type-parameters) of generic structs, enums, and functions. Interfaces provide static dispatch via monomorphization with zero runtime overhead and integrate directly with Hermit's ownership universes.

For example:

```hermit
interface Counter {
  fn get(self: Ref<Self>) -> i32;
  fn bump(self: Mut<Self>, delta: i32) -> i32;
}

struct Simple {
  n: i32,

  fn get(self: Ref<Self>) -> i32 {
    return self.n;
  }

  fn bump(self: Mut<Self>, delta: i32) -> i32 {
    self.n = self.n + delta;
    return self.n;
  }
}

fn step_twice<T: Free + Counter>(c: T, step: i32) -> i32 {
  var m = c;
  let a = m.bump(step);
  let b = m.bump(step);
  return a + b + m.get();
}
```

### Interface declarations

An interface declaration introduces a named interface at module scope:

```
interface-decl ::=
  'interface' identifier '{' interface-method-decl+ '}'

interface-method-decl ::=
  'unsafe'? 'fn' identifier '(' receiver (',' parameter-list)? ')' effect-clause? return-type? contract-clause* ';'
  'unsafe'? 'fn' identifier '(' parameter-list? ')' effect-clause? return-type? contract-clause* ';'
```

An interface declares one or more method signatures without bodies. Each method may be an instance method (`self: Ref<Self>` or `self: Mut<Self>`) or a type method (no receiver), may be declared `unsafe`, may take value or borrowed (`Ref<T>`, `Mut<T>`) parameters, may refer to `Self` in parameter and return types (including nested inside generic type arguments), may carry a `uses` effect clause before the optional return type, and declares no type parameters of its own. Method names must be unique within an interface.

An interface shares a namespace with structs, enums, and effects: a program may not declare an interface with the same name as a type or an effect. An interface is neither a type nor an effect: naming an interface as a type reference, in a struct literal, in `uses`, in `with`, or as the direct receiver of a call is a compile error.

### Conformance

Interface conformance is _structural_. A struct or enum type `T` (including an instantiation of a generic struct or enum, with its type arguments substituted into its method signatures) satisfies an interface `I` if, for every method `im` declared in `I` (with `Self` substituted by `T`), `T` has a method `m` with the same name such that:

- `m` is an instance method if `im` is an instance method, and a type method if `im` is a type method;
- if `im` takes `self: Ref<Self>`, `m` takes `self: Ref<Self>` (a `self: Mut<Self>` method cannot satisfy `self: Ref<Self>`); if `im` takes `self: Mut<Self>`, `m` may take either `self: Ref<Self>` or `self: Mut<Self>`;
- `m`'s parameter types, in order, are identical to `im`'s parameter types, with matching borrow modes (for a borrowed parameter, `Ref<U>` satisfies both `Ref<U>` and `Mut<U>`, while `Mut<U>` cannot satisfy `Ref<U>`);
- `m`'s return type is identical to `im`'s return type, or neither has one;
- if `im` is safe, `m` must be safe (an `unsafe fn` cannot satisfy a safe interface method); if `im` is `unsafe`, `m` may be either safe or `unsafe`;
- every effect in `m`'s effect clause is also in `im`'s effect clause (`m` may use fewer effects, including none).

A struct or enum may also list interfaces explicitly in its `:` conformance clause (such as `struct SystemAllocator : Allocator` or `enum Mode : Linear + Eq`) to verify conformance at the declaration site — and for `Eq`, to synthesize structural equality when no manual `eq` method is defined. A type may have additional methods and may satisfy multiple interfaces. Primitive `bool`, primitive integer types, and C ABI integer types conform built-in to the prelude [`Eq`](#equality-interface-preludeeqhm) interface; primitive and C ABI types satisfy no other interface, and IEEE floating-point types (`C.Float`, `C.Double`) do not satisfy `Eq`. A type parameter `U` satisfies `I` if and only if `I` appears in `U`'s own bounds.

### Calling interface methods

Inside a generic declaration whose type parameter `T` is bounded by an interface `I`:

- An instance method `im` of `I` is called on a value of type `T` (`x.im(...)`). If `im` declares `self: Mut<Self>`, the receiver must have a mutable root (`var` or `self: Mut<Self>`), just as for any `self: Mut<Self>` method call, even if a particular instantiation uses a `self: Ref<Self>` implementation.
- A type method `im` of `I` is called on `T` itself (`T.im(...)`), unless a local binding named `T` shadows it.
- Any effects declared in `im`'s `uses` clause must be available at the call site.
- If `im` is declared `unsafe`, calling it requires `import unsafe` and an `unsafe` call expression.

If two interface bounds on the same type parameter declare a method with the same name, their parameter types, return type, receiver kind, and effect clauses must agree (otherwise calling the method is a compile error); if one bound guarantees `self: Ref<Self>` and another `self: Mut<Self>`, `self: Ref<Self>` applies; if one bound declares a safe method and another declares it `unsafe`, the safe signature applies.

**Not yet specified.** Generic interfaces, default method implementations, superinterfaces, and dynamic dispatch via interface values are not yet specified.

## Effects

An _effect_ is a named set of _operations_. A function that uses an effect does not choose how its operations are implemented; its caller does. Three constructs work together:

- An [effect declaration](#effect-declarations) names an effect and gives the signatures of its operations.
- An [effect clause](#effect-clauses) on a function lists the effects the function uses.
- A [`with` statement](#with-statement) supplies an implementation of an effect, called a _handler_, for the duration of a block.

For example:

```hermit
effect Clock {
  fn now() -> u64;
}

fn elapsed(since: u64) uses Clock -> u64 {
  return Clock.now() - since;
}

struct FakeClock : Clock {
  t: u64,
  calls: u32,

  fn now(self: Mut<Self>) -> u64 {
    self.calls = self.calls + 1;
    return self.t;
  }
}

fn test_elapsed() -> bool {
  var fake = FakeClock { t: 100, calls: 0 };
  with fake {
    assert(elapsed(40) == 60);
  }
  return fake.calls == 1;
}
```

The function `elapsed` uses `Clock` and says so in its signature. The function `test_elapsed` handles `Clock` itself, so its own signature has no effect clause.

### Effect declarations

An effect declaration introduces a named effect at module scope. It has the form:

```
effect-decl ::=
  'effect' identifier '{' operation-decl+ '}'

operation-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' parameter-list? ')' return-type? contract-clause* ';'
```

An effect declares one or more operations. An operation is a function signature without a body: it has a name, optional `Region` parameters (non-region type parameters are a compile error), zero or more parameters, an optional `unsafe` modifier, and an optional return type. Operation signatures participate in region elision in the same way as function signatures. An operation without a return type returns no value. An operation has no receiver and no effect clause. Operation names must be unique within an effect.

An effect name shares a namespace with struct and enum names: a module may not declare an effect and a type with the same name. An effect is not a type. An effect name may not appear as a type reference, and there are no values of an effect: an effect cannot be stored in a binding or a field, passed as an argument, or returned.

### Effect clauses

An _effect clause_ lists the effects a function or method uses. It follows the parameter list, before the optional return type, and is introduced by `uses`:

```
effect-clause ::=
  'uses' effect-list

effect-list ::=
  identifier
  effect-list ',' identifier
```

Each identifier must name a declared effect. The order of the list is not significant. Naming the same effect twice is a compile error.

For example:

```hermit
fn elapsed(since: u64) uses Clock -> u64 {
  return Clock.now() - since;
}

fn sync(dir: Path) uses Fs, Net -> i32 {
  return Net.send(Fs.read(dir));
}
```

The effect clause is read together with the signature: `elapsed` takes a `u64`, uses `Clock`, and returns a `u64`.

A call _requires_ an effect `E` if either of the following holds:

- The call is an [operation call](#operation-calls) `E.op(...)`.
- The call invokes a function or method whose effect clause names `E`.

An effect `E` is _available_ at a point in a function body if either of the following holds:

- The effect clause of the enclosing function names `E`.
- The point is inside the block of a [`with` statement](#with-statement) for `E`.

The effect clause of a function is exact:

- Every effect that a call requires must be available at that call. Otherwise the call is a compile error.
- Every effect named in an effect clause must be required by at least one call in the function body that is not inside the block of a `with` statement for that effect. Otherwise the clause is a compile error.

The compiler does not infer effect clauses. A function without an effect clause uses no effects.

### Operation calls

An operation of an effect `E` is called by qualifying the operation name with the effect name: `E.op(e₁, ..., eₙ)`. This is the same form as a call to a type method. Arguments are passed as in any function call; an argument of `Linear` type is moved into the operation.

An operation call invokes the method named `op` on the handler that is in effect for `E`, passes it the arguments, and yields the method's result. An operation always returns to its caller exactly once: a handler cannot abandon the computation that called it, and cannot resume it more than once.

The handler in effect for `E` at a call is determined as follows:

- Inside the block of a `with` statement for `E`, it is the handler named by the innermost such statement.
- Otherwise, it is the handler that the enclosing function received from its own caller.

A function whose effect clause names `E` receives, at each call, the handler in effect for `E` at that call.

### Handlers

A _handler_ for an effect `E` is a value of a struct or enum type `T` that has, for each operation `op` of `E`, an instance method named `op` such that:

- the method declares the same number of `Region` parameters as `op` (and no non-region type parameters),
- up to renaming of those region parameters, the method's parameter types and borrow modes, in order, match the operation's parameter types (for a borrowed parameter, `Ref<U>` satisfies both `Ref<U>` and `Mut<U>`),
- up to renaming of those region parameters, the method's return type is identical to the operation's return type, or neither has one,
- if the operation is safe, the method must be safe (an `unsafe fn` cannot implement a safe operation); if the operation is `unsafe`, the method may be either safe or `unsafe`, and
- the method has no effect clause.

The method's receiver may be `self: Ref<Self>` or `self: Mut<Self>`. The type `T` may have other methods, and may be a handler for more than one effect. Handler conformance is _structural_: whether a value is a handler for `E` is checked at each `with` statement that uses it. A struct or enum may also list effects explicitly in its `:` conformance clause (such as `struct FakeClock : Clock` or `struct Host : Fs + Net`) to verify conformance at the declaration site (for a generic type, checked once against its type parameter bounds).

**Not yet specified.** A handler method that itself uses effects and operations that do not return to their caller are not yet specified.

## Contracts

Hermit supports design-by-contract specifications via three clauses:

- **`requires`** — preconditions on functions, methods, interface methods, and effect operations.
- **`ensures`** — postconditions on functions, methods, interface methods, and effect operations, with optional named return bindings (`-> name: Type`) and `old(expr)` pre-state expressions.
- **`invariant`** — data invariants on `struct` declarations (placed after fields and before methods) and loop invariants on `while` statements.

```hermit
struct Counter {
  value: i32,
  max: i32,

  invariant self.value >= 0;
  invariant self.value <= self.max;

  fn new(max: i32) -> c: Counter
    requires max >= 0
    ensures c.value == 0
    ensures c.max == max
  {
    return Counter { value: 0, max: max };
  }

  fn inc(self: Mut<Self>)
    requires self.value < self.max
    ensures self.value == old(self.value) + 1
  {
    self.value = self.value + 1;
  }
}
```

### Contract expressions

Every `requires`, `ensures`, and `invariant` clause takes a boolean expression resolved in the scope of the declaration it belongs to:

- **Boolean type:** the expression must have type `bool`.
- **Pure and safe:** the expression may not require any effect (even if the enclosing function declares `uses` or sits inside `with`), may not contain `unsafe` calls, and may not call `print`, `assert`, or `drop`.
- **Read-only:** all bindings in scope (including `self`, parameters, return bindings, and enclosing locals) are treated as immutable borrows. Moving a value or calling a `self: Mut<Self>` method or `Mut<T>` function inside a contract is a compile error.
- **No bare struct literals:** as in `if` and `while` conditions, struct literals in contract expressions must be parenthesized.

### Preconditions and postconditions

`requires` and `ensures` clauses appear after the optional return type and before the function body (or at the end of an interface method or effect operation signature). The `main` function may not declare `requires`.

```
return-type ::=
  '->' (identifier ':')? type-ref

contract-clause ::=
  'requires' expression
  'ensures' expression
```

When a return type names its result (`-> r: T`), `r` is in scope as an immutable borrow inside `ensures` clauses (and may not collide with parameter names or `self`). Inside `ensures` clauses only, `old(expr)` evaluates `expr` in the state at function entry; `old(...)` may not be nested and may not reference the return binding.

### Struct and loop invariants

A `struct` declaration may include one or more `invariant` declarations (`invariant expr;`) after its fields and before its methods. Inside a struct invariant, `self` is in scope as an immutable borrow of the enclosing struct (including its type parameters if generic).

A `while` statement may include one or more `invariant` clauses between its condition and its body block:

```hermit
while i < n
  invariant i >= 0
  invariant i <= n
{
  i = i + 1;
}
```

Whether contracts are verified statically (for example via `hermit verify` using Z3) or checked at run time is determined by the toolchain; `hc` validates contract syntax, typing, purity, and read-only rules and exports them via `--dump-ir`.

### Properties and specification files

Higher-level behavioral properties that span multiple calls or state transitions can be declared with `prop`, either at module top level or grouped inside a `spec Type { ... }` block mirroring a `struct` or `enum`:

```
spec-decl ::=
  'spec' identifier '{' prop-decl* '}'

prop-decl ::=
  'prop' identifier type-params? '(' receiver? parameter-list? ')' requires-clause* block

requires-clause ::=
  'requires' expression
```

`prop` is a reserved keyword; `spec` is contextual at top-level declaration position so identifiers named `spec` remain valid in expressions and bindings. Inside a `spec Type` block, a `prop` may take an immutable receiver (`self: Ref<Self>`) or omit it for type-level properties that construct and exercise values of `Type` directly.

By convention, properties live in a companion `<module>_spec.hm` file alongside `<module>.hm` (for example `span_spec.hm` next to `span.hm`). A companion `_spec.hm` file shares the module's visibility (so properties can inspect private helpers such as `Interner.rehash`) and is completely absent from normal builds (`hermit build` and `hc` never load `*_spec.hm` files, and any inline `spec` or `prop` declarations are erased from generated code).

```hermit
/// # Span
///
/// Half-open byte range `[start, end)` with `start <= end`.
spec Span {
  /// Merging `a` with `b` yields the exact same span as merging `b` with `a`.
  prop merge_commutative(self: Ref<Self>, other: Span) {
    assert(self.merge(other) == other.merge(self));
  }
}

prop source_location_one_based(src: Slice<u8>, offset: u32) {
  let loc = source_location(src, offset);
  assert(loc.line >= 1 && loc.column >= 1);
}
```

Running `hermit verify <path>` (where `<path>` is a `.hm` module, a `_spec.hm` file, or a directory) checks module contracts and companion `_spec.hm` properties together. By default it prints a concise `ok`/`FAIL` row per module (omitted for a passing single-file check) and a compact 1- or 2-line `OK`/`FAIL` summary with a single run-wide seed; passing `-v` (`--verbose`) lists per-function counts and every property with its verification status:

- `proved`: statically proved for all inputs by Z3 (never reported if Z3 timed out or relied on unmodeled constructs).
- `tested (xN)`: exercised by choice-tape property-based testing over `N` valid inputs satisfying `requires` and struct invariants, reproducible via `--seed`.
- `FAIL` / `prop <name>`: refuted by Z3 or by PBT with a shrunk counterexample and a copy-pasteable `replay:` command.
- `unchecked`: neither proved nor tested (for example when `--no-pbt` is passed, no generator exists for a parameter type, or generated inputs could not satisfy `requires`); always exits non-zero.

## Block items

A function body is a block. A block is delimited by `{` and `}` and contains zero or more _block items_. Across Hermit, every declaration or statement that does not end with a `{ ... }` block must be terminated with a semicolon `;` (this covers `import`, `const`, bodyless `fn` declarations in `effect`/`interface`/prelude intrinsics, `struct` `invariant` declarations, `let`, `var`, assignments, `break`, `continue`, `return`, and expression statements). Block-delimited constructs (`export`, `struct`, `enum`, `effect`, `interface`, `fn` with a body, `if`, `while`, `match`, and `with`) are not followed by a semicolon. Each block item is either a local declaration or a statement:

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
  while-stmt
  break-stmt
  continue-stmt
  match-stmt
  with-stmt
  return-stmt
  expression-stmt
```

For example:

```hermit
let message = "hello, world!\n";
print(message);
```

## Local declarations

### Let and var declarations

A `let` or `var` declaration binds a name to the value of an expression in the enclosing block:

```
let-decl ::= 'let' identifier type-annotation? '=' expression ';'
var-decl ::= 'var' identifier type-annotation? '=' expression ';'

type-annotation ::= ':' type-ref
```

The optional type annotation gives the type of the binding:

```hermit
let limit: u64 = 5000000000;
var count: u8 = 0;
let origin: Point = Point { x: 0, y: 0 };
```

With an annotation, the binding has the annotated type, and the initializer must have that type; there is no implicit conversion, only an explicit [cast](#cast-expression). The annotated type must be a primitive type, a C ABI type, a declared struct or enum, or a type parameter in scope; a generic struct or enum is written with its type arguments. An initializer whose type differs is a compile error:

```hermit
fn widen(n: i32) -> u64 {
  let wide: u64 = n;   // ERROR: the initializer has type 'i32'; write 'n as u64'
  return wide;
}
```

An integer literal has no type of its own and takes the annotated type, which must be an integer type or a C ABI numeric type. A literal whose value does not fit the annotated primitive type is a compile error, as is a negated literal when the annotated type is unsigned:

```hermit
let a: u8 = 255;     // ok
let b: u8 = 256;     // ERROR: 256 does not fit 'u8'
let c: u8 = -1;      // ERROR: 'u8' is unsigned
```

An arithmetic expression has the type of its operands, where an integer literal operand takes the type of the other operand. Comparisons and the logical operators have type `bool`. So `let next: u8 = count + 1` is accepted when `count` is a `u8`. Arithmetic or an ordering comparison on operands of two different types is a compile error; convert one operand with a [cast](#cast-expression).

Without an annotation, the binding takes the type of its initializer. An integer literal initializer gives the binding type `i32`, so a binding that must hold another integer type needs an annotation:

```hermit
var total = 0;         // i32
var total: u64 = 0;    // u64
```

A `let` binding is _immutable_: its value never changes after introduction. The name cannot appear on the left-hand side of an [assignment](#assignment-statement), and no field reachable from a let-bound value may be assigned.

A `var` binding is _mutable_: the name and the fields reachable from it may be reassigned.

If the right-hand expression has `Linear` type, the value is moved into the new binding; if it was held by a name, that name becomes inaccessible. A `var` of `Linear` type may be initialized but not reassigned. See [Move semantics](#move-semantics).

A `let` or `var` may reuse a name already in scope; the new declaration _shadows_ the previous one for the rest of the enclosing block. A `let` may shadow a `var` and a `var` may shadow a `let`. The shadowed value remains alive — it simply becomes inaccessible by name. All bindings declared in a block are released at the block's exit in reverse declaration order, regardless of shadowing. Shadowing does not consume: a `Linear` binding that is shadowed while still live can no longer be consumed, which is a compile error.

## Statements

### Assignment statement

An assignment statement updates the storage named by its left-hand side:

```
assign-stmt ::= lvalue '=' expression ';'

lvalue ::=
  identifier
  lvalue '.' identifier
```

The left-hand side is an _lvalue_: an identifier, or a chain of field accesses rooted at an identifier. The assignment is permitted only when the root identifier names a _mutable_ binding. The mutable bindings are:

- a `var` binding,
- the `self: Mut<Self>` receiver of an instance method,
- a mutable borrow parameter (`Mut<T>`).

`let` bindings, module-level constants, value parameters, `self: Ref<Self>` receivers, and immutable borrow parameters (`Ref<T>`) are _not_ mutable. Assigning to them, or to any field chain rooted at them, is a compile error. To mutate a value passed as a parameter, introduce a `var` binding by hand: `var p = p`.

The bare receiver name `self` is not itself assignable, even with a `self: Mut<Self>` receiver; only fields reachable from it.

Assigning to an lvalue whose type is `Linear` is a compile error; see [Move semantics](#move-semantics).

Calling an instance method declared with a `self: Mut<Self>` receiver follows the same rule: the receiver expression of the call must have a mutable root. Calling a `self: Mut<Self>` method on a `let` binding, a value parameter, a `self: Ref<Self>` receiver, or any other non-lvalue (a struct literal, a call result) is a compile error.

### If statement

An `if` statement evaluates a condition and executes the first block when the condition is non-zero. An optional `else` clause provides the alternative, which is either a block or another `if` statement:

```
if-stmt ::=
  'if' expression block
  'if' expression block 'else' block
  'if' expression block 'else' if-stmt
```

The form `if c { A } else if d { B } ...` chains conditions without nesting a block for each one. It means exactly `if c { A } else { if d { B } ... }`: the conditions are evaluated in order, the block of the first non-zero one is executed, and the rest are skipped. A final `else` block, if present, runs when every condition is zero.

For example:

```hermit
fn sign(n: i32) -> i32 {
  if n < 0 {
    return 0 - 1;
  } else if n == 0 {
    return 0;
  } else {
    return 1;
  }
}
```

Because a chain is shorthand for nested `if` statements, every other rule applies to it through that nesting. In particular, the [branch consistency](#move-semantics) rules treat a chain that lacks a final `else` as ending in an `if` without an `else`, whose block may not consume a `Linear` binding from the outer scope.

### While statement

A `while` statement executes a block repeatedly for as long as a condition holds:

```
while-stmt ::=
  'while' expression invariant-clause* block
```

The condition is evaluated before each execution of the block. If it is non-zero, the block is executed and the statement starts over; otherwise the statement ends. The block may therefore run zero times.

The block is an ordinary block. It introduces a scope that is entered anew for each iteration: bindings declared in the block are released at the end of every iteration, and do not carry a value from one iteration to the next. State that must survive an iteration lives in a `var` binding declared outside the loop.

For example:

```hermit
fn sum_to(n: u64) -> u64 {
  var total: u64 = 0;
  var i: u64 = 1;
  while i <= n {
    total = total + i;
    i = i + 1;
  }
  return total;
}
```

Because the block may run zero times or many times, neither the condition nor the block may consume a `Linear` binding declared outside the loop, except on a path that ends in `return`. See [Move semantics](#move-semantics).

### Break and continue statements

A `break` statement ends the innermost enclosing `while` statement. A `continue` statement ends the current iteration of the innermost enclosing `while` statement and starts the next one by evaluating the condition again:

```
break-stmt ::=
  'break' ';'

continue-stmt ::=
  'continue' ';'
```

A `break` or `continue` that is not inside the block of a `while` statement is a compile error. Both apply to the innermost enclosing loop only; there is no way to name an outer loop.

A `break` or `continue` may appear inside an `if`, `match`, or `with` statement that is itself inside the loop, and leaves it:

```hermit
fn first_multiple(of: u64, above: u64) -> u64 {
  var n = above;
  while true {
    n = n + 1;
    if n % of != 0 {
      continue;
    }
    break;
  }
  return n;
}
```

A `Linear` binding declared inside the loop and still live at a `break` or `continue` is a compile error; see [Move semantics](#move-semantics).

### Match statement

A `match` statement destructures a value of enum or struct type:

```
match-stmt ::=
  'match' expression '{' match-arms '}'

match-arms ::=
  match-arm
  match-arm-item match-arms

match-arm-item ::=
  match-pattern '=>' block ','?
  match-pattern '=>' expression ','

match-arm ::=
  match-pattern '=>' block ','?
  match-pattern '=>' expression ','?

match-pattern ::=
  identifier
  identifier '{' pattern-body '}'
  '_'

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

An arm body is either a block (`pattern => { ... }`) or an expression (`pattern => expression`). After an expression arm, a `,` is required if another arm follows and optional before the closing `}`. After a block arm, `,` is optional.

The subject expression must have enum or struct type. For an enum subject, each arm matches one variant of the enum and binds the named payload fields as local variables in the arm body. The pattern `C { f1, f2 }` binds the variant's fields under their declared names; the pattern `C { f1 as x }` binds `f1` under the new name `x`.

A pattern for a _unit_ variant is the bare variant name, written without braces. A pattern for a _record_ variant must use braces. To bind a strict subset of a record variant's fields, the pattern must end with `..`; the pattern `C { .. }` matches the variant while ignoring all fields. Omitting `..` when fields are unbound is an error.

A `match` on an enum is _exhaustive_: every variant of the subject's enum type must be matched by exactly one arm. An arm either names a variant or is the _wildcard arm_, whose pattern is `_`. The wildcard arm matches every variant that no other arm names. It must be the last arm, it takes no braces, and it binds nothing:

```hermit
fn is_weekend(d: Day) -> bool {
  match d {
    Saturday => { return true; }
    Sunday   => { return true; }
    _        => { return false; }
  }
}
```

A wildcard arm is permitted only when the subject's type is `Free`. On a `Linear` subject it would discard whatever it matched, so it is a compile error; every variant must be named. A `match` on a struct has no wildcard arm.

For a struct subject, the `match` has exactly one arm, whose pattern is the struct's name followed by braces. The pattern binds the struct's fields under the same rules as a record variant pattern, including `as` and `..`:

```hermit
fn sum(p: Point) -> i32 {
  match p {
    Point { x, y } => { return x + y; }
  }
}
```

In statement position, an expression arm evaluates its expression and discards the value, just like an [expression statement](#expression-statement); discarding a `Linear` value is a compile error. A `match` may also appear in expression position to yield a value; see [Match expression](#match-expression).

If the subject has `Linear` type, the `match` consumes it: each payload binding owns its field, and the subject is no longer accessible after the `match`. Leaving a `Linear` field unbound is a compile error. See [Move semantics](#move-semantics).

For example:

```hermit
fn area(s: Shape) -> i32 {
  match s {
    Circle    { radius }        => { return 3 * radius * radius; }
    Rectangle { width, height } => { return width * height; }
  }
}
```

### With statement

A `with` statement supplies effect handlers, introduces lexical regional borrows, or both, for the duration of a block:

```
with-stmt ::=
  'with' with-item-list block

with-item-list ::=
  with-item
  with-item-list ',' with-item

with-item ::=
  handler-item
  borrow-binding

handler-item ::=
  unary-expr ('as' effect-sum)?

effect-sum ::=
  identifier
  effect-sum '+' identifier

borrow-binding ::=
  identifier '=' '&' '!'? lvalue
```

In each `handler-item` of the form `expr` or `expr as E₁ + ... + Eₖ`, `expr` is a unary expression (with bare struct literals disallowed, as in `if`/`while`/`match` headers — parenthesize a struct literal such as `(FakeClock { t: 100 })`):

- When `expr` is a bare identifier, it borrows an existing _handler binding_ — a `let` or `var` binding, a value parameter, or a `match` payload binding in scope. Borrowed bindings (`self`, `Ref<T>`, `Mut<T>`, and `with` borrows) are not permitted as handlers. If any method implementing a handled effect operation has a `self: Mut<Self>` receiver, the binding must be a `var` binding, as for any call to a `self: Mut<Self>` method; see [Assignment statement](#assignment-statement).
- Otherwise, `expr` is evaluated once before the block (in the enclosing effect scope) into a fresh temporary owned by the `with` statement for the duration of the block. A temporary handler expression may not have `Linear` type (bind a `Linear` handler to a local variable so it can be consumed after the block), and borrow expressions (`&e`, `&!e`) are not permitted as handlers. Because the temporary is owned exclusively by the `with` block, `self: Mut<Self>` operations are permitted on it.

When `as E₁ + ... + Eₖ` is present, each `Eᵢ` names a declared effect and the type of `expr` must be a [handler](#handlers) for every `Eᵢ` listed; otherwise the statement is a compile error, and the diagnostic names each operation that has no matching method. When `as ...` is omitted, the handled effects are inferred from the effects declared in the handler type's `:` conformance clause (such as `struct SystemFs : Fs` or `struct Host : Fs + Net`); if the type declares no effects, the statement is a compile error.

Naming or inferring the same effect twice in one `with` statement (within one `effect-sum` or across items of the `with-item-list`) is a compile error. One handler may handle several effects via its declared conformances or explicitly with `as` and `+`:

```hermit
with SystemFs.new(), SystemProcess.new() {
  run();
}

with host as Fs + Net {
  sync();
}
```

In each `borrow-binding` of the form `r = &target` (shared borrow) or `m = &!target` (mutable borrow), `target` is an lvalue rooted at a live binding in scope. A mutable borrow `&!target` requires a mutable root (`var`, `self: Mut<Self>`, or `Mut<T>`), and no two borrows in the same `with` statement may overlap if either is mutable. Within the block:

- A fresh lexical [region](#regions) named `r` (or `m`) is in scope and ceases to exist when the block exits. Nested `with` blocks that reuse a name introduce distinct regions.
- A borrow binding `r` (or `m`) is in scope with `target`'s type and region `r` (or `m`).
- For a shared borrow `r = &target`, the root binding may not be moved, mutated, or mutably borrowed inside the block.
- For a mutable borrow `m = &!target`, the root binding is completely inaccessible inside the block.
- Passing a mutable regional borrow `m` to a regional receiver (`self: Mut<Self, R>` / `self: Ref<Self, R>`) or regional parameter (`Mut<T, R>` / `Ref<T, R>`) consumes `m` so that aliasing mutable slices or post-slice mutations cannot be created from `m`. Ordinary non-regional `self: Ref<Self>` and `self: Mut<Self>` methods on `m` do not consume it.

```hermit
with m = &!buf {
  var s = m.as_mut_slice();    // MutSlice<u8, m>; consumes `m`
  s.set(0, 'H');
  MutSlice.release(s);
}
with r = &buf {
  let s = r.as_slice();        // Slice<u8, r>; `buf` is locked until `}`
  print(s);
}
```

The order of items in a `with-item-list` is not significant. Within the block:

- Each named effect `E` is available, so calls that require `E` are permitted regardless of the effect clause of the enclosing function.
- Each handler binding is inaccessible by name. Any reference to it is a compile error. This includes naming it in a nested `with` statement.
- A nested `with` statement for the same effect `E` replaces the handler for the duration of the nested block.

After the block, each handler and borrowed binding is accessible again, and observes every change made to it.

A `with` statement borrows its handler and target bindings; it does not consume them. A `Linear` binding remains live throughout the block and after it, and the rules of [Move semantics](#move-semantics) apply to it unchanged. In particular, a `return` inside the block is a compile error if a handler or borrowed root binding has `Linear` type, and so is a `break` or `continue` that leaves the block if that binding was declared inside the loop.

The block is an ordinary block: it introduces a scope, it is executed exactly once, and a `return` inside it returns from the enclosing function. A `with` statement whose block terminates is itself terminating for the purposes of [branch consistency](#move-semantics).

### Return statement

A return statement ends the enclosing function, yielding a value if the function returns one:

```
return-stmt ::=
  'return' expression? ';'
```

Whether the expression is present is determined by the enclosing function:

- In a function with a return type, the expression is required, and its value is the function's result.
- In a function without a return type, the expression is not permitted; the statement is written `return;`.

A function without a return type also returns when control reaches the end of its body. In a function with a return type, control must not be able to reach the end of the body; otherwise the function is a compile error. Control cannot reach the end of a body whose last statement is a `return`; an `if` with an `else` whose blocks both end this way; a `match` whose every arm does; a `with` statement whose block does; or a `while true` loop that contains no `break` of its own.

### Expression statement

An expression statement evaluates an expression and discards its value:

```
expression-stmt ::=
  expression ';'
```

A result of `Linear` type is a compile error: it must be bound or otherwise consumed. See [Move semantics](#move-semantics).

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
  bitwise-or-expr
  comparison-expr comparison-op bitwise-or-expr

bitwise-or-expr ::=
  bitwise-xor-expr
  bitwise-or-expr '|' bitwise-xor-expr

bitwise-xor-expr ::=
  bitwise-and-expr
  bitwise-xor-expr '^' bitwise-and-expr

bitwise-and-expr ::=
  shift-expr
  bitwise-and-expr '&' shift-expr

shift-expr ::=
  additive-expr
  shift-expr shift-op additive-expr

additive-expr ::=
  multiplicative-expr
  additive-expr additive-op multiplicative-expr

multiplicative-expr ::=
  cast-expr
  multiplicative-expr multiplicative-op cast-expr

cast-expr ::=
  unary-expr
  cast-expr 'as' type-ref

unary-expr ::=
  unary-op unary-expr
  '&' '!'? unary-expr
  'unsafe' postfix-expr
  postfix-expr

postfix-expr ::=
  primary-expr
  postfix-expr '(' argument-list? ')'
  postfix-expr '.' identifier

primary-expr ::=
  identifier
  enum-constructor
  struct-literal
  match-expr
  string-literal
  bool-literal
  integer-literal
  byte-literal
  '(' expression ')'
```

All binary operators are left-associative.

**Evaluation order.** The operands of an expression are evaluated in the order they are written: the receiver of a method call and then its arguments from left to right, the left operand of a binary operator before the right, and the field initializers of a struct literal or an enum constructor in source order, whatever order the fields are declared in. The right operand of `&&` or `||` is evaluated only if the left operand does not decide the result. The [move rules](#move-semantics) are applied in the same order.

### Literals

An integer literal is a non-negative integer, written in decimal or with a lowercase base prefix `0x` (hexadecimal), `0o` (octal), or `0b` (binary). Uppercase prefixes are not supported. An underscore `_` may appear between digits as a visual separator.

An integer literal is scanned as a maximal contiguous sequence of digits, ASCII letters, and underscores (`ident-continue`). It is never split into two tokens at an out-of-base digit or a letter: forms such as `0b12`, `0o18`, `0x1g`, `0a`, and `123abc`, as well as misplaced underscores (`0x_1`, `1__2`, `1_`), are compile errors.

A boolean literal is `true` or `false`.

A byte literal is a single character between single quotes, such as `'a'`. It is an integer literal whose value is the byte that encodes the character: `'a'` is the same as `97`. Like any integer literal, it takes its type from its context. The character may be written as one of the escape sequences `\n` (newline), `\t` (tab), `\r` (carriage return), `\0` (the zero byte), `\\` (backslash), `\'` (single quote), and `\"` (double quote); any other escape sequence is a compile error. A character that takes more than one byte to encode is a compile error.

```hermit
fn is_digit(b: u8) -> bool {
  return b >= '0' && b <= '9';
}
```

A string literal is double-quoted text and has type `Slice<u8, Static>`. The escape sequences `\n`, `\t`, `\r`, `\\`, and `\"` are supported. Any other escape sequence is a compile error.

An implementation may limit the length of an identifier or a literal and the depth to which expressions and blocks nest. A program that exceeds such a limit is rejected; it is never accepted with a name or a literal cut short.

An identifier may not contain two consecutive underscores (`__`); such names are reserved for the implementation. The exception is a name written after `C.`, which is looked up in the imported C headers. Apart from that, the meaning of a name is given by this document alone: a type, function, parameter, field, variant, or operation may have any name, whatever that name means to the tools an implementation is built on.

### Operators

The unary operators are `!` (logical not), `+`, `-`, and `~` (bitwise complement):

```
unary-op ::= (one of)
  ! + - ~
```

The binary operators are grouped by precedence, from tightest to loosest:

```
multiplicative-op ::= (one of)
  * / %

additive-op ::= (one of)
  + -

shift-op ::= (one of)
  << >>

bitwise-and-op ::= &

bitwise-xor-op ::= ^

bitwise-or-op ::= |

comparison-op ::= (one of)
  == != < <= > >=
```

Below comparison sit `&&` (logical and) and `||` (logical or), which appear directly in the expression grammar.

The arithmetic operators on integer types are defined for every operand value:

- `+`, `-`, `*`, and unary `-` _wrap_: the result is the mathematical result modulo 2ᴺ, where N is the width of the operand type in bits, read as a two's-complement number when the type is signed. This holds for every integer type, including those narrower than 32 bits: the sum of two `u8` values is a `u8`.
- `/` truncates toward zero, and `%` yields the remainder with the sign of the left operand. A zero right operand ends the program with a diagnostic, as a failed `assert` does. Dividing the least value of a signed type by `-1` wraps to that least value, and the corresponding remainder is `0`.

No arithmetic operation has undefined behavior.

The bitwise operators (`&`, `^`, `|`, `~`) and shift operators (`<<`, `>>`) apply only to integer types (primitive integer types, C ABI integer types, and integer literals). Applying them to `bool`, `C.Float`, `C.Double`, structs, enums, or type parameters is a compile error:

- For `&`, `^`, and `|`, both operands must have the same integer type `T`, and the result has type `T`. Applying `&`, `^`, or `|` to values of different integer types is a compile error. An integer literal takes the type of the other operand, or the expected integer type from context (defaulting to `i32`).
- For `<<` and `>>`, both operands must be integers and need not have the same type. The result has the type of the left operand; if the left operand is an integer literal, it takes the expected integer type from context (defaulting to `i32`).
- `~` complements every bit of its operand at the operand's width: in two's complement, `~x` equals `-x - 1` for signed types and `(2ᴺ - 1) - x` for `N`-bit unsigned types. An integer literal operand takes the expected integer type from context (defaulting to `i32`).
- `<<` shifts in zero bits from the right and discards shifted-out high bits. `>>` is arithmetic (sign-extending) on signed types, so `-8 >> 1` is `-4`, and logical (zero-filling) on unsigned types.
- Shifting an `N`-bit value by a negative amount or by `N` or more never fails at run time: `<<` yields `0`, and `>>` yields `0` for unsigned or non-negative signed values and `-1` for negative signed values.

The equality operators `==` and `!=` desugar through the prelude [`Eq`](#equality-interface-preludeeqhm) interface (`a.eq(b)` and `!a.eq(b)` respectively) and yield `bool`:

- Both operands must have the same type `T`, and `T` must implement `Eq`. Comparing values of different types, comparing a non-integer type with an integer literal, or comparing a type that does not implement `Eq` (including `C.Float`, `C.Double`, and an unbounded type parameter) is a compile error.
- Both operands are borrowed without consuming them, so `==` and `!=` work on `Free` and `Linear` values. As with any borrow, an unbound `Linear` temporary is a compile error and must be bound first.
- `a != b` is always the exact negation `!(a == b)` and cannot be overridden independently.
- If one operand is a generic constructor or call needing an expected type and the other has a known type, that known type serves as the expected type for inference (for example, `o == Option.None` and `Option.None == o`).

The ordering operators (`<`, `<=`, `>`, `>=`) and arithmetic operators apply to numeric types and are compile errors on `bool`, structs, and enums. Both operands must have the same numeric type, where an integer literal takes the type of the other operand; operands of two different types are a compile error, and nothing converts implicitly.

```hermit
enum Color : Eq { Red, Green, Blue }

fn is_red(c: Color) -> bool {
  return c == Color.Red;
}
```

### Cast expression

A cast expression `e as T` converts the integer value of `e` to the integer type `T`:

```
cast-expr ::=
  unary-expr
  cast-expr 'as' type-ref
```

A cast is the only way to convert between integer types; nothing converts implicitly. For example:

```hermit
fn widen(n: i32) -> u64 {
  let wide: u64 = n as u64;
  return wide;
}
```

The target type `T` must be an integer type: one of the primitive integer types, or one of the C ABI integer types. The operand must have an integer type or be an integer literal. Casting to or from `bool`, a struct, an enum, `C.Float`, or `C.Double` is a compile error.

The result has type `T`. Its value is the operand's value if `T` can represent it. Otherwise the value _wraps_: the result is the operand's value modulo 2ᴺ, where N is the width of `T` in bits, read as a two's-complement number when `T` is signed. A cast never fails at run time.

```hermit
let a: u8 = 300 as u8;          // 44: 300 modulo 256
let b: u8 = -1 as u8;           // 255
let c: i8 = 200 as i8;          // -56
let d: i64 = (0 - 5) as i64;    // -5: widening keeps the value
```

A cast binds tighter than the binary operators and looser than the unary operators, and casts chain from left to right. So `a * b as u64` means `a * (b as u64)`, `-x as u8` means `(-x) as u8`, and `x as u8 as u64` means `(x as u8) as u64`. An integer literal operand is not checked against the range of `T`: the cast states that wrapping is intended.

### Call expression

A call expression invokes a function, method, effect operation, or C function with zero or more arguments:

```
argument-list ::=
  expression
  argument-list ',' expression
```

The callee must name a declared function, a method of the receiver's type, an operation of a declared effect, one of the C functions listed under [C ABI types](#c-abi-types), or a prelude function. A call to any other name is a compile error, and so is an identifier in an expression that names neither a binding nor a constant. No name is resolved outside the program.

A call to an `unsafe` function, method, effect operation, or C function is written by prefixing the call with `unsafe`:

```hermit
let bits: u32 = unsafe bitcast(x);
unsafe ptr.write(i, value);
```

The `unsafe` prefix obeys these rules:

- `unsafe` must precede a call expression; applying `unsafe` to any non-call expression is a compile error.
- An `unsafe` call expression requires `import unsafe` in the enclosing module.
- `unsafe` is exact at every call site: calling an `unsafe` callee without `unsafe` is a compile error (even inside the body of an `unsafe fn`), and writing `unsafe` on a call to a safe callee or built-in is a compile error.

### Field access expression

A field access expression `e.f` yields the value of the field named `f` on its receiver `e`, which must have struct type and declare a field named `f`; otherwise the expression is a compile error (except for type-qualified forms such as `Enum.Variant`, `C.NAME`, and primitive integer limits `T.MIN` / `T.MAX`). An enum has no fields: its payload is read only by `match`. If `f` has `Linear` type, `e.f` is a compile error; the field can only be obtained by destructuring `e` with `match`. See [Move semantics](#move-semantics).

### Struct literal expression

A struct literal constructs a struct value of a named type:

```
struct-literal ::=
  identifier '{' field-init-list? ','? '}'

field-init-list ::=
  field-init
  field-init-list ',' field-init

field-init ::=
  identifier ':' expression
```

The rules for field initialization order, completeness, and trailing commas are given under [Struct declarations](#struct-declarations). A literal of a generic struct names the struct without type arguments; they are inferred, as described under [Inference of type arguments](#inference-of-type-arguments).

### Enum constructor

An enum value is constructed by qualifying the variant with the enum name and supplying any payload fields:

```
enum-constructor ::=
  identifier '.' identifier
  identifier '.' identifier '{' field-init-list ','? '}'
```

For a unit variant, no field initializer list is given (`Direction.North`). For a record variant, the field initializer list has the same form as a struct literal (`Shape.Circle { radius: 5 }`). A constructor of a generic enum names the enum without type arguments; they are inferred, as described under [Inference of type arguments](#inference-of-type-arguments).

### Match expression

A `match` expression destructures an enum or struct value and yields the value of the matched arm:

```
match-expr ::=
  'match' expression '{' match-arms '}'
```

It follows the same pattern, exhaustiveness, wildcard, and destructuring rules as a [match statement](#match-statement). Each arm has either an expression body (`pattern => expression`) or a block body (`pattern => { ... }`). After an expression arm, `,` is required if another arm follows and optional before `}`; after a block arm, `,` is optional.

```hermit
let darwin = match target_os() { Darwin => true, _ => false };
```

In a `match` expression, every arm either _yields a value_ or _diverges_:

- An expression arm yields the value of its expression (unless that expression is itself a `match` whose every arm diverges).
- A block arm whose body terminates (ends in `return`, `break`, `continue`, or a terminating `if`/`match`/`with`) diverges and does not constrain the result type of the `match`.
- A non-terminating block arm yields the value of its final statement, which must be an expression statement or a value-yielding `match`. An empty block or a block ending in another kind of statement is a compile error.

All non-diverging arms must yield compatible types:

- When the surrounding context supplies an expected type (for example, an annotated `let`/`var`, a `return`, an assignment, or a function argument), every non-diverging arm is checked against that type, and the `match` expression has that type.
- Otherwise, the type is inferred from the non-diverging arms. Integer literal arms unify with a concrete integer type from another arm (checking that every literal fits), or default to `i32` when every non-diverging arm is an integer literal. Generic constructors and calls that require an expected type infer it from the other arms. Arms of different types are a compile error; convert explicitly with `as`.
- A call to a function without a return type (`void`) is not a valid arm value.
- If every arm diverges, the `match` expression takes the expected type from context; without an expected type it is a compile error.

```hermit
fn area(s: Shape) -> i32 {
  return match s {
    Circle { radius } => {
      let r2 = radius * radius;
      3 * r2;
    }
    Rectangle { width, height } => width * height,
  };
}

fn unwrap_or_return(o: Option<i32>) -> i32 {
  let v = match o {
    Some { value } => value,
    None => { return -1; }
  };
  return v + 1;
}
```

The [move semantics](#move-semantics) rules for subject consumption, payload bindings, and branch consistency apply unchanged. When a `match` expression yields a `Linear` value, each non-diverging arm moves its yielded value out as the result of the `match`, consuming any `Linear` binding yielded by the arm. A `match` expression is not permitted in a `const` initializer, and block arms are not permitted inside a contract expression.

## Standard Library

Every module is compiled with an implicit prelude in scope. The prelude provides the following functions:

- `print(s)`: writes a byte slice `Slice<u8, R>` (for any region `R`, including string literals of type `Slice<u8, Static>`) to standard output.
- `assert(cond)`: aborts execution if `cond` evaluates to zero.

`print` and `assert` are ordinary functions, not language keywords, and use no effects.

### Unsafe primitives (`prelude/unsafe.hm`)

The prelude loads `prelude/unsafe.hm`, which declares the intrinsic functions `bitcast` and `forget` and the opaque `RawPtr`, `ConstRawPtr`, `Ptr<T>`, and `ConstPtr<T>` types using compiler-private `= intrinsic("...")` declarations (forbidden in user code). These declarations are visible only in modules that include `import unsafe`:

```hermit
unsafe fn bitcast<A, B>(value: A) -> B = intrinsic("unsafe_bitcast");
unsafe fn forget<T>(value: T) = intrinsic("unsafe_forget");

struct RawPtr = intrinsic("rawptr") {
  fn null() -> RawPtr = intrinsic("rawptr_null");
  unsafe fn from_addr(addr: usize) -> RawPtr = intrinsic("rawptr_from_addr");
  unsafe fn copy(dst: RawPtr, src: RawPtr, len: usize) = intrinsic("rawptr_copy");

  fn as_const(self: Ref<Self>) -> ConstRawPtr = intrinsic("rawptr_as_const");
  fn is_null(self: Ref<Self>) -> bool = intrinsic("rawptr_is_null");
  fn eq(self: Ref<Self>, other: Ref<Self>) -> bool = intrinsic("rawptr_eq");
  fn addr(self: Ref<Self>) -> usize = intrinsic("rawptr_addr");
  unsafe fn add(self: Ref<Self>, offset: usize) -> RawPtr = intrinsic("rawptr_add");
  unsafe fn read_u8(self: Ref<Self>, offset: usize) -> u8 = intrinsic("rawptr_read_u8");
  unsafe fn write_u8(self: Ref<Self>, offset: usize, value: u8) = intrinsic("rawptr_write_u8");
}

struct ConstRawPtr = intrinsic("constrawptr") {
  fn null() -> ConstRawPtr = intrinsic("constrawptr_null");
  fn from_raw(raw: RawPtr) -> ConstRawPtr = intrinsic("constrawptr_from_raw");

  fn is_null(self: Ref<Self>) -> bool = intrinsic("constrawptr_is_null");
  fn eq(self: Ref<Self>, other: Ref<Self>) -> bool = intrinsic("constrawptr_eq");
  fn addr(self: Ref<Self>) -> usize = intrinsic("constrawptr_addr");
  unsafe fn add(self: Ref<Self>, offset: usize) -> ConstRawPtr = intrinsic("constrawptr_add");
  unsafe fn read_u8(self: Ref<Self>, offset: usize) -> u8 = intrinsic("constrawptr_read_u8");
  unsafe fn cast_mut(self: Ref<Self>) -> RawPtr = intrinsic("constrawptr_cast_mut");
}

struct Ptr<T> = intrinsic("ptr") {
  fn null() -> Ptr<T> = intrinsic("ptr_null");
  fn from_raw(raw: RawPtr) -> Ptr<T> = intrinsic("ptr_from_raw");
  fn of(value: Mut<T>) -> Ptr<T> = intrinsic("ptr_of");

  fn to_raw(self: Ref<Self>) -> RawPtr = intrinsic("ptr_to_raw");
  fn as_const(self: Ref<Self>) -> ConstPtr<T> = intrinsic("ptr_as_const");
  fn is_null(self: Ref<Self>) -> bool = intrinsic("ptr_is_null");
  fn eq(self: Ref<Self>, other: Ref<Self>) -> bool = intrinsic("ptr_eq");
  fn elem_size(self: Ref<Self>) -> usize = intrinsic("ptr_elem_size");
  fn elem_align(self: Ref<Self>) -> usize = intrinsic("ptr_elem_align");
  unsafe fn read(self: Ref<Self>, index: usize) -> T = intrinsic("ptr_read");
  unsafe fn write(self: Ref<Self>, index: usize, value: T) = intrinsic("ptr_write");
}

struct ConstPtr<T> = intrinsic("constptr") {
  fn null() -> ConstPtr<T> = intrinsic("constptr_null");
  fn from_raw(raw: ConstRawPtr) -> ConstPtr<T> = intrinsic("constptr_from_raw");
  fn from_ptr(ptr: Ptr<T>) -> ConstPtr<T> = intrinsic("constptr_from_ptr");
  fn of(value: Ref<T>) -> ConstPtr<T> = intrinsic("constptr_of");

  fn to_raw(self: Ref<Self>) -> ConstRawPtr = intrinsic("constptr_to_raw");
  fn is_null(self: Ref<Self>) -> bool = intrinsic("constptr_is_null");
  fn eq(self: Ref<Self>, other: Ref<Self>) -> bool = intrinsic("constptr_eq");
  fn elem_size(self: Ref<Self>) -> usize = intrinsic("constptr_elem_size");
  fn elem_align(self: Ref<Self>) -> usize = intrinsic("constptr_elem_align");
  unsafe fn read(self: Ref<Self>, index: usize) -> T = intrinsic("constptr_read");
  unsafe fn cast_mut(self: Ref<Self>) -> Ptr<T> = intrinsic("constptr_cast_mut");
}
```

A function that propagates unchecked preconditions to its callers is declared `unsafe fn`; a safe function that upholds those invariants internally marks each unchecked call with `unsafe` inside a module that has `import unsafe`.

- `unsafe bitcast(v)` reinterprets the bytes of `v` as the expected target type; both types must have the same size (verified at compile time).
- `unsafe forget(v)` consumes a `Linear` value without running cleanup.
- `RawPtr` (`void *` in C) and `ConstRawPtr` (`const void *` in C) are opaque `Free` untyped memory addresses: they cannot be constructed with a struct literal, destructured with `match`, cast with `as`, or initialized from an integer literal. Safe inspection (`null`, `from_raw`, `as_const`, `is_null`, `eq`, `addr`) requires no `unsafe` at the call site; `from_addr`, `copy`, `add`, `read_u8`, `write_u8`, and `cast_mut` are `unsafe fn`s.
- `Ptr<T>` (`T *` in C) and `ConstPtr<T>` (`const T *` in C) are opaque `Free` typed pointers for any element type `T` (`Free`, `Linear`, or an opaque C type). `Ptr.of(&!x)` takes a mutable borrow `Mut<T>` and `ConstPtr.of(&x)` takes an immutable borrow `Ref<T>` to obtain a typed pointer to a local or field. Indexed `read`, `write`, and `cast_mut` are `unsafe fn`s. `write` moves a value of `Linear` type `T` into raw memory, and `read` produces an owned value of type `T`. Calling `read`, `write`, `elem_size`, or `elem_align` on a pointer to an opaque C type is a compile error.

### Equality interface (`prelude/eq.hm`)

The prelude brings the `Eq` interface into scope from `prelude/eq.hm`:

```hermit
interface Eq {
  fn eq(self: Ref<Self>, other: Ref<Self>) -> bool;
}
```

Any struct or enum that defines `fn eq(self: Ref<Self>, other: Ref<Self>) -> bool` — either manually (for semantic equality such as normalized fractions or container elements) or structurally by declaring `: Eq` without a manual `eq` method — satisfies `Eq` and supports `==` and `!=`. Because `eq` has no `uses` clause, equality is pure.

Primitive `bool`, primitive integer types (`i8`..`isize`, `u8`..`usize`), C ABI integer types, `C.Bool`, and `C.Str` conform to `Eq` automatically, and support both `==`/`!=` and `.eq(...)` (including through a `T: Eq` generic bound). `RawPtr`, `ConstRawPtr`, `Ptr<T>`, and `ConstPtr<T>` implement `Eq` by pointer address. IEEE floating-point types (`C.Float`, `C.Double`) do not implement `Eq` so that `Eq` remains a true equivalence relation.

### Allocator interface (`prelude/allocator.hm`)

The prelude also brings the safe fallible memory allocation interface and its linear allocation handle `Memory` into scope from `prelude/allocator.hm`:

```hermit
struct Memory : Linear {
  fn nil() -> Memory;
  fn size(self: Ref<Self>) -> usize;
  fn swap(self: Mut<Self>, other: Mut<Memory>);

  unsafe fn as_raw(self: Ref<Self>) -> RawPtr;
  unsafe fn into_raw(m: Memory) -> RawPtr;
  unsafe fn replace_raw(self: Mut<Self>, ptr: RawPtr, size: usize);
}

interface Allocator {
  fn resize(self: Mut<Self>, mem: Mut<Memory>, new_size: usize, align: usize) -> bool;
  fn free(self: Mut<Self>, mem: Memory);
}
```

`Memory` is an opaque `Linear` struct whose private fields hold `(ptr, size)`. Because `Memory` is `Linear` and cannot be constructed or destructured outside `prelude/allocator.hm`, safe code cannot leak, double-free, use after free, or forge the size of an allocation. Only raw allocator and container implementations with `import unsafe` cross between `Memory` and `RawPtr` using `as_raw`, `into_raw`, and `replace_raw`. `a.swap(&!b)` exchanges the allocations of two handles in safe code; each handle still owns exactly one allocation of the size it reports.

An allocator may be written entirely in safe code. `Memory` guarantees that a handle owns a live allocation of `size()` bytes, and a container checks the size and alignment it gets back from `resize` itself. What nothing checks is that `resize` preserved the old contents: the `ensures` clauses of `Allocator.resize` cover size and alignment only. Preserving the first `min(old_size, new_size)` bytes is an obligation on every implementation, and containers rely on it: `Vec` grows by resizing its own handle in place, so that the only copy is the one the underlying allocator makes when it has to move the block. An implementation that loses the contents (for example by resizing to zero first) makes such a container read uninitialized memory, even when the implementation contains no `unsafe`. This is the one documented exception to the rule that safe code cannot violate memory safety.

`Allocator` is a safe structural [interface](#interfaces) rather than an effect so that heap-owning data structures can parameterize over `A: Allocator` and own the exact allocator that created their allocations. Because `self: Ref<Self>` satisfies `self: Mut<Self>` in interface conformance, both stateless allocators (`SystemAllocator` with `self: Ref<Self>` methods) and stateful allocators (with `self: Mut<Self>` methods) implement `Allocator`, and composable wrapper allocators (such as counting or quota allocators) require no `unsafe`.

- `resize(self: Mut<Self>, mem, new_size, align)` allocates (from `Memory.nil()`), grows, or shrinks `mem` in place to `new_size` bytes with `align`-byte alignment, preserving `min(old_size, new_size)` bytes. Returns `true` on success; on `false` (OOM or invalid alignment), `mem` remains valid and untouched.
- `free(self: Mut<Self>, mem)` consumes and releases `mem` (no-op when `mem.size() == 0`) and is infallible.

### Slices (`prelude/slice.hm`)

The prelude brings region-scoped slice views into scope from `prelude/slice.hm`:

- `struct Slice<T: Free, R: Region> : Free` — an immutable contiguous view (`ptr`, `len`) valid for region `R`. Its fields are private; constructing one from raw pointers requires `unsafe Slice.from_raw_parts(ptr, len)`, and obtaining its backing pointer requires `unsafe s.as_ptr() -> Ptr<T>`. Operations: `s.len()`, `s.is_empty()`, `s.get(index)` (aborts if out of bounds), and `s.slice(start, end) -> Slice<T, R>` (aborts if `start > end` or `end > s.len()`).
- `struct MutSlice<T: Free, R: Region> : Linear` — an exclusive mutable contiguous view valid for region `R`. Being `Linear`, it cannot be copied and must be consumed explicitly. Operations: `unsafe MutSlice.from_raw_parts(ptr, len)`, `unsafe s.as_ptr() -> Ptr<T>`, `s.len()`, `s.is_empty()`, `s.get(index)`, `s.set(index, value)`, `MutSlice.slice(s, start, end) -> MutSlice<T, R>`, `MutSlice.into_slice(s) -> Slice<T, R>`, `MutSlice.split_at(s, mid) -> SplitMut<T, R>` (consuming `s` and returning two disjoint halves `{ left, right }`), and `MutSlice.release(s)` (explicitly releasing the mutable view).
- `struct SplitMut<T: Free, R: Region>` — virally `Linear` pair of disjoint `MutSlice<T, R>` halves (`left`, `right`) returned by `MutSlice.split_at`.
- `fn slice_eq<T: Free + Eq, R1: Region, R2: Region>(a: Slice<T, R1>, b: Slice<T, R2>) -> bool` — compares two slices element-wise across any two regions.
- `fn slice_starts_with<T: Free + Eq, R1: Region, R2: Region>(s: Slice<T, R1>, prefix: Slice<T, R2>) -> bool` and `fn slice_ends_with<T: Free + Eq, R1: Region, R2: Region>(s: Slice<T, R1>, suffix: Slice<T, R2>) -> bool` — check element-wise prefix and suffix matching across any two regions.

### Standard library modules

- `std.alloc` — provides `SystemAllocator`, a stateless implementation of `Allocator` backed by the host C allocator (`SystemAllocator.new()`).
- `std.vec` — provides `struct Vec<T: Free, A: Allocator> : Linear`, a growable contiguous array owning its `A` allocator and `Memory` handle so every growth and free goes through `Allocator` and `Memory` (with `unsafe` confined to typed element reads and writes). Growth resizes the backing block in place and relies on the allocator preserving the contents. Operations:
  - `Vec.new(alloc: A) -> Vec<T, A>` — creates an empty vector owning `alloc` without allocating.
  - `v.len(self: Ref<Self>) -> usize`, `v.capacity(self: Ref<Self>) -> usize`, `v.is_empty(self: Ref<Self>) -> bool` — inspect length and capacity.
  - `v.reserve(self: Mut<Self>, additional: usize) -> bool` — ensures space for at least `additional` more elements; returns `false` on allocation failure or capacity overflow without modifying `v`.
  - `v.push(self: Mut<Self>, value: T) -> bool` — appends `value`, growing through the owned allocator if needed; returns `false` on allocation failure without modifying `v`.
  - `v.pop(self: Mut<Self>) -> T` — removes and returns the last element; aborts if empty.
  - `v.get(self: Ref<Self>, index: usize) -> T` — returns a copy of the element at `index`; aborts if `index >= v.len()`.
  - `v.set(self: Mut<Self>, index: usize, value: T)` — overwrites the element at `index`; aborts if `index >= v.len()`.
  - `v.resize(self: Mut<Self>, new_len: usize, value: T) -> bool` — resizes the vector to `new_len`, filling newly appended slots with `value`; returns `false` on allocation failure without modifying `v`.
  - `v.truncate(self: Mut<Self>, new_len: usize)` — shortens the vector to `new_len` if `new_len < v.len()`, keeping its allocated capacity.
  - `v.clear(self: Mut<Self>)` — resets the length to zero while keeping the allocated buffer.
  - `v.as_slice<R: Region>(self: Ref<Self, R>) -> Slice<T, R>` — returns an immutable view over `v`'s elements in region `R`.
  - `v.as_mut_slice<R: Region>(self: Mut<Self, R>) -> MutSlice<T, R>` — returns an exclusive mutable view over `v`'s elements in region `R`.
  - `v.as_ptr(self: Mut<Self>) -> Ptr<T>` and `v.as_const_ptr(self: Ref<Self>) -> ConstPtr<T>` — return raw typed pointers to the backing buffer (requiring `import unsafe` to use).
  - `Vec.free(v: Vec<T, A>) -> A` — consumes the `Linear` vector, releases its backing buffer through the owned allocator if allocated, and returns `A` to the caller.
- `std.fs` — provides the handleable `Fs` effect, the opaque `Linear` file handle `File`, and the POSIX-backed handler `SystemFs`:
  - `enum OpenMode : Free + Eq` (`Read`, `Write`, `ReadWrite`, `CreateNew`), `enum SeekFrom : Free + Eq` (`Start`, `Current`, `End`), and `enum IoError : Free + Eq` (`NotFound`, `PermissionDenied`, `InvalidInput`, `AlreadyExists`, `Other`).
  - `struct File : Linear` — opaque handle whose private `fd` field ensures every opened file is explicitly closed on every execution path. Raw descriptor conversion (`unsafe File.from_raw_fd(fd)`, `unsafe f.as_raw_fd()`, `unsafe File.into_raw_fd(f)`) requires `import unsafe`; convenience methods `f.read(buf)`, `f.write(data)`, `f.seek(offset, from)`, and `File.close(f)` delegate to `Fs`.
  - Result enums: `enum OpenResult` (`Ok { file: File }`, `Err { err: IoError }`, virally `Linear`), `enum IoResult : Free + Eq` (`Ok { count: usize }`, `Err { err: IoError }`), and `enum SeekResult : Free + Eq` (`Ok { pos: u64 }`, `Err { err: IoError }`).
  - `effect Fs` — operations `open<R: Region>(path: Slice<u8, R>, mode: OpenMode) -> OpenResult`, `read<R: Region>(file: Mut<File>, buf: Mut<MutSlice<u8, R>>) -> IoResult`, `write<R: Region>(file: Mut<File>, data: Slice<u8, R>) -> IoResult`, `seek(file: Mut<File>, offset: i64, from: SeekFrom) -> SeekResult`, `close(file: File) -> bool`, `exists<R: Region>(path: Slice<u8, R>) -> bool`, and `remove<R: Region>(path: Slice<u8, R>) -> bool`.
  - `struct SystemFs : Fs` (`SystemFs.new()`) — stateless host handler for `Fs` backed by POSIX file descriptors (`open`, `read`, `write`, `lseek`, `close`, `access`, `unlink`).
  - Convenience helpers built on `Fs` and `Vec<u8, A>`: `read_all`, `write_all`, `read_file`, and `write_file`.
- `std.process` — provides the handleable `Process` effect, `enum EnvResult : Free` (`Found { value: Slice<u8, Static> }`, `NotSet`), the POSIX-backed handler `SystemProcess : Process` (`SystemProcess.new()`), and `enum Os : Free` (`Linux`, `Darwin`, `Other`):
  - `Process.arg_count() -> usize` — number of command-line arguments.
  - `Process.arg(index: usize) -> Slice<u8, Static>` — returns the `index`-th command-line argument without allocating; aborts if out of bounds.
  - `Process.env<R: Region>(name: Slice<u8, R>) -> EnvResult` — looks up environment variable `name`, distinguishing unset variables from empty values.
  - `Process.run<R1: Region, R2: Region, R3: Region>(argv: Slice<Slice<u8, R1>, R2>, input: Slice<u8, R3>) -> i32` — spawns `argv[0]` via `PATH`, writes `input` to its standard input, waits for completion, and returns its exit status (`127` if it could not be started, `-1` if terminated by a signal; aborts on empty `argv`).
  - `Process.exit(code: i32)` — flushes standard streams and exits with status `code`.
  - `target_os() -> Os` — the operating system the program is compiled for. It is fixed when the program is built, so it is a plain function that needs no `Process` handler.
- `std.strconv` — freestanding-safe decimal integer parsing and formatting on byte slices:
  - `enum ParseIntError : Free + Eq` (`Empty`, `InvalidDigit`, `Overflow`) and `enum ParseIntResult<T: Free + Eq> : Free + Eq` (`Ok { value: T }`, `Err { err: ParseIntError }`).
  - `parse_u64`, `parse_u32`, `parse_usize`, `parse_i64`, `parse_i32`, and `parse_isize` — parse ASCII decimal strings (`Slice<u8, R>`) with exact overflow checking; signed parsers accept an optional leading `'-'` or `'+'`.
  - `format_u64<A: Allocator>(value: u64, out: Mut<Vec<u8, A>>) -> bool` and `format_i64<A: Allocator>(value: i64, out: Mut<Vec<u8, A>>) -> bool` — append canonical base-10 digits in place without auxiliary allocation, restoring `out` on allocation failure.
- `std.tempfile` — provides `temp_dir`, `trim_temp_dir`, and the `Linear` `TempFile` handle built on `std.fs` and `std.process`:
  - `temp_dir<A: Allocator>(out: Mut<Vec<u8, A>>) uses Process -> bool` — appends `TMPDIR` (with redundant trailing slashes stripped) or `"/tmp"` when unset or empty.
  - `struct TempFile : Linear` — created atomically via `TempFile.create(prefix: Slice<u8, Static>) uses Fs, Process -> TempFileResult` or `create_temp_file<R: Region>(prefix: Slice<u8, R>) uses Fs, Process -> TempFileResult` (`OpenMode.CreateNew`, mode `0600`, descriptor closed before returning). Borrow the path via `f.path<R: Region>(self: Ref<Self, R>) -> Slice<u8, R>` and consume the handle via `TempFile.remove(f) uses Fs -> bool` or `TempFile.persist(f) -> Vec<u8, SystemAllocator>`.
  - `enum TempFileResult` (`Ok { file: TempFile }`, `Err { err: IoError }`, virally `Linear`).

### Freestanding mode

When compiled with `--freestanding`, a program targets an environment without a hosted operating system or C standard library:

- All prelude modules (`unsafe`, `allocator`, `eq`, `slice`), `std.vec`, and `std.strconv` are available.
- The built-in `print` function is unavailable (a module may define its own `fn print`), and importing the hosted standard library modules `std.alloc`, `std.fs`, `std.process`, or `std.tempfile` is a compile-time error.
- An entry `main` function is optional; top-level Hermit functions may be called directly from boot or runtime code.
- Generated C depends only on C17 freestanding headers (`<stdbool.h>`, `<stdint.h>`, `<stddef.h>`) plus any explicitly imported C headers (parsed with `-ffreestanding`).
- Runtime failures (`assert`, division or remainder by zero, and unreachable enum tags) call `_Noreturn void hermit_panic(const char *msg)`. The compiler emits a weak default implementation that traps (`__builtin_trap()`); kernel or runtime code may define a strong `hermit_panic` symbol to override it.

## Appendix: Grammar

The full grammar of Hermit, consolidated from the preceding sections.

```
module ::=
  module-decl*

module-decl ::=
  import-decl
  export-decl
  const-decl
  function-decl
  struct-decl
  enum-decl
  effect-decl
  interface-decl
  spec-decl
  prop-decl

import-decl ::=
  'import' 'unsafe' ';'
  'import' 'C' string-literal? ';'
  'import' module-path ';'

module-path ::=
  identifier
  module-path '.' identifier

export-decl ::=
  'export' '{' export-list? '}'

export-list ::=
  export-item
  export-list ',' export-item
  export-list ','

export-item ::=
  identifier
  identifier '.' identifier

const-decl ::=
  'const' identifier ':' type-ref '=' expression ';'

function-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' parameter-list? ')' effect-clause? return-type? contract-clause* block

parameter-list ::=
  parameter
  parameter-list ',' parameter

parameter ::=
  identifier ':' param-type

param-type ::=
  'Ref' '<' type-ref (',' identifier)? '>'
  'Mut' '<' type-ref (',' identifier)? '>'
  type-ref

return-type ::=
  '->' (identifier ':')? type-ref

contract-clause ::=
  'requires' expression
  'ensures' expression

requires-clause ::=
  'requires' expression

spec-decl ::=
  'spec' identifier '{' prop-decl* '}'

prop-decl ::=
  'prop' identifier type-params? '(' receiver? parameter-list? ')' requires-clause* block

effect-clause ::=
  'uses' effect-list

effect-list ::=
  identifier
  effect-list ',' identifier

effect-decl ::=
  'effect' identifier '{' operation-decl+ '}'

operation-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' parameter-list? ')' return-type? contract-clause* ';'

interface-decl ::=
  'interface' identifier '{' interface-method-decl+ '}'

interface-method-decl ::=
  'unsafe'? 'fn' identifier '(' receiver (',' parameter-list)? ')' effect-clause? return-type? contract-clause* ';'
  'unsafe'? 'fn' identifier '(' parameter-list? ')' effect-clause? return-type? contract-clause* ';'

struct-decl ::=
  'struct' identifier type-params? conformance-clause? '{' field-list? struct-invariant-decl* method-decl* '}'

struct-invariant-decl ::=
  'invariant' expression ';'

invariant-clause ::=
  'invariant' expression

conformance-clause ::=
  ':' conformance-list

conformance-list ::=
  conformance-item
  conformance-list '+' conformance-item

conformance-item ::=
  'Free'
  'Linear'
  identifier

field-list ::=
  field-decl
  field-list ',' field-decl
  field-list ','

field-decl ::=
  identifier ':' type-ref

enum-decl ::=
  'enum' identifier type-params? conformance-clause? '{' variant-decl-list? method-decl* '}'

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
  'unsafe'? 'fn' identifier type-params? '(' parameter-list? ')' effect-clause? return-type? contract-clause* block

instance-method-decl ::=
  'unsafe'? 'fn' identifier type-params? '(' receiver (',' parameter-list)? ')' effect-clause? return-type? contract-clause* block

receiver ::=
  'self' ':' 'Ref' '<' 'Self' (',' identifier)? '>'
  'self' ':' 'Mut' '<' 'Self' (',' identifier)? '>'

type-params ::=
  '<' type-param-list ','? '>'

type-param-list ::=
  type-param
  type-param-list ',' type-param

type-param ::=
  identifier bound-clause?

bound-clause ::=
  ':' bound-list

bound-list ::=
  bound
  bound-list '+' bound

bound ::=
  'Free'
  'Region'
  identifier

type-ref ::=
  primitive-type
  c-abi-type
  'Self'
  identifier
  identifier type-args

type-args ::=
  '<' type-arg-list '>'

type-arg-list ::=
  type-ref
  type-arg-list ',' type-ref

primitive-type ::= (one of)
  bool
  i8 i16 i32 i64 isize
  u8 u16 u32 u64 usize

c-abi-type ::=
  'C' '.' c-abi-name
  'C' '.' identifier

c-abi-name ::= (one of)
  Char SChar UChar
  Short UShort
  Int UInt
  Long ULong
  LongLong ULongLong
  SizeT PtrDiffT
  Float Double
  Bool Str

block ::=
  '{' block-item* '}'

block-item ::=
  local-decl
  statement

local-decl ::=
  let-decl
  var-decl

let-decl ::=
  'let' identifier type-annotation? '=' expression ';'

var-decl ::=
  'var' identifier type-annotation? '=' expression ';'

type-annotation ::=
  ':' type-ref

statement ::=
  assign-stmt
  if-stmt
  while-stmt
  break-stmt
  continue-stmt
  match-stmt
  with-stmt
  return-stmt
  expression-stmt

assign-stmt ::=
  lvalue '=' expression ';'

lvalue ::=
  identifier
  lvalue '.' identifier

if-stmt ::=
  'if' expression block
  'if' expression block 'else' block
  'if' expression block 'else' if-stmt

while-stmt ::=
  'while' expression invariant-clause* block

break-stmt ::=
  'break' ';'

continue-stmt ::=
  'continue' ';'

match-stmt ::=
  'match' expression '{' match-arms '}'

match-expr ::=
  'match' expression '{' match-arms '}'

match-arms ::=
  match-arm
  match-arm-item match-arms

match-arm-item ::=
  match-pattern '=>' block ','?
  match-pattern '=>' expression ','

match-arm ::=
  match-pattern '=>' block ','?
  match-pattern '=>' expression ','?

match-pattern ::=
  identifier
  identifier '{' pattern-body '}'
  '_'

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

with-stmt ::=
  'with' with-item-list block

with-item-list ::=
  with-item
  with-item-list ',' with-item

with-item ::=
  handler-binding
  borrow-binding

handler-binding ::=
  identifier ':' effect-sum

effect-sum ::=
  identifier
  effect-sum '+' identifier

borrow-binding ::=
  identifier '=' '&' '!'? lvalue

return-stmt ::=
  'return' expression? ';'

expression-stmt ::=
  expression ';'

expression ::=
  logical-or-expr

logical-or-expr ::=
  logical-and-expr
  logical-or-expr '||' logical-and-expr

logical-and-expr ::=
  comparison-expr
  logical-and-expr '&&' comparison-expr

comparison-expr ::=
  bitwise-or-expr
  comparison-expr comparison-op bitwise-or-expr

comparison-op ::= (one of)
  == != < <= > >=

bitwise-or-expr ::=
  bitwise-xor-expr
  bitwise-or-expr '|' bitwise-xor-expr

bitwise-xor-expr ::=
  bitwise-and-expr
  bitwise-xor-expr '^' bitwise-and-expr

bitwise-and-expr ::=
  shift-expr
  bitwise-and-expr '&' shift-expr

shift-expr ::=
  additive-expr
  shift-expr shift-op additive-expr

shift-op ::= (one of)
  << >>

additive-expr ::=
  multiplicative-expr
  additive-expr additive-op multiplicative-expr

additive-op ::= (one of)
  + -

multiplicative-expr ::=
  cast-expr
  multiplicative-expr multiplicative-op cast-expr

multiplicative-op ::= (one of)
  * / %

cast-expr ::=
  unary-expr
  cast-expr 'as' type-ref

unary-expr ::=
  unary-op unary-expr
  '&' '!'? unary-expr
  'unsafe' postfix-expr
  postfix-expr

unary-op ::= (one of)
  ! + - ~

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
  match-expr
  string-literal
  bool-literal
  integer-literal
  byte-literal
  '(' expression ')'

enum-constructor ::=
  identifier '.' identifier
  identifier '.' identifier '{' field-init-list ','? '}'

struct-literal ::=
  identifier '{' field-init-list? ','? '}'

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

byte-literal ::=
  "'" (byte-char | byte-escape) "'"

byte-escape ::= (one of)
  \n \t \r \0 \\ \' \"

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

The nonterminals `letter`, `string-char`, and `byte-char` are not expanded above: `letter` denotes an ASCII letter, `string-char` denotes any character other than `"` or `\`, and `byte-char` denotes any single-byte character other than `'`, `\`, or a newline.

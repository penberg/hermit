<div align="center">
  <img src=".github/assets/hero.png" width="600" />
  <h1>Hermit</h1>
  <p>A fast and safe programming language that enables correct and verifiable code.</p>
</div>

> [!NOTE]
> Hermit is experimental. Syntax, semantics, and the compiler are subject to
> change without notice.

## Why Hermit?

Most code today is written by coding agents, yet many existing programming
languages remain relaxed by design: they prioritize human ergonomics, implicit
behavior, and typing shortcuts. That makes it hard to produce correct,
verifiable code.

## Features

- **Linear types.** Ownership and resource safety without GC or lifetimes.
  Every type belongs to one of two universes: `Free` (copyable and
  discardable) or `Linear` (moved instead of copied, and must be explicitly
  consumed on every execution path). `Linear` resources such as heap `Memory`,
  `Vec<T, A>`, and `MutSlice<T, R>` cannot leak, double-free, or be used after
  move.
- **Lexical regions and zero-cost slices.** Scoped borrows (`with r = &xs`
  for shared access, `with m = &!xs` for exclusive mutable access) introduce
  compile-time region tags (`R: Region`, plus `Static` for program-long data
  like string literals). Views such as `Slice<T, R>` (`Free`) and
  `MutSlice<T, R>` (`Linear`) cannot outlive their `with` block or alias
  mutably, giving memory-safe slices without a garbage collector or
  lifetime-inference borrow checker. Regions are completely erased before
  code generation.
- **Typed effects.** Functions are pure by default and declare every effect
  they use with `uses`. Callers supply handlers lexically with
  `with Effect = handler { ... }` — unifying scoped effects and scoped
  borrows around `with` — so side effects stay visible in signatures and are
  easy to test deterministically.
- **Generics with universe and interface bounds.** Structs, enums, and
  functions can be generic over types and regions, with arguments inferred at
  call sites. Type parameters accept any universe by default (or `: Free` to
  copy and discard), compose with structural `interface` bounds (such as `Eq`
  and `Allocator`), and are checked once against their bounds.
- **Explicit `unsafe` boundary and safe allocators.** Raw pointer arithmetic
  and low-level intrinsics (`RawPtr`, `Ptr<T>`, `bitcast`) require
  `import unsafe` and explicit `unsafe` call expressions. Memory allocation
  goes through the safe `Allocator` interface and opaque `Linear` `Memory`
  handle, so containers like `Vec<T, A>` own their allocator explicitly.
- **Contracts and SMT verification.** Functions, methods, interfaces, and
  effects can specify pure `requires` preconditions and `ensures`
  postconditions (with named return bindings and `old(...)`), and structs and
  `while` loops can declare `invariant`s. `hc` validates contract purity and
  read-only rules and exports IR via `--dump-ir`, and `tools/hermit-verify`
  verifies each function modularly with Z3, producing concrete counterexamples
  when a proof fails.

## Getting Started

Build and install `hermit` (and the `hc` bootstrap compiler) in `$HOME/bin`:

```console
make install
```

Compile a Hermit program into an executable and run it:

```console
hermit build hello.hm -o hello
./hello
```

Without `-o`, the executable is written to `a.out`. The compiler currently
compiles via C using the system C compiler (`cc`, or `$CC` if set); pass `-E`
to inspect the generated C:

```console
hermit build -E hello.hm
```

`hc` (in `hc/`) is the bootstrap compiler written in C; `hermit` (in
`hermit/`) is the self-hosted compiler written in Hermit. `make bootstrap`
verifies that `hermit` compiles itself to a fixed point and generates the same
C as `hc`.

Verify contracts (`invariant`, `requires`, `ensures`) statically with Z3:

```console
make verify
```

## A Quick Tour

> [!NOTE]
> This tour is an overview, not the whole language. For the normative,
> complete reference — universes, regions, effects, generics, interfaces,
> and every rule — see the [language specification](LANGUAGE.md).

Hello, world (a source file is `name.hm`; a function that returns nothing declares no return type):

```
fn main() {
    print("Hello, world!\n")
}
```

Bindings — `let` is immutable, `var` is mutable:

```
let x = 1
var y = 2
y = y + x
```

A binding can state its type; an integer literal takes it:

```
let limit: u64 = 5000000000
var count: u8 = 0
```

Integer types never convert on their own; `as` casts, and wraps when the value doesn't fit:

```
let wide: u64 = count as u64
let low: u8 = limit as u8
```

A byte literal such as `'a'` is an integer literal with the byte's value, so
`'a' == 97` and `let b: u8 = '\n'` both work.

Control flow:

```
if y > 5 {
    print("big\n")
} else if y > 2 {
    print("medium\n")
} else {
    print("small\n")
}
```

`while` loops, with `break` and `continue`:

```
var i = 0
while i < 10 {
    i = i + 1
    if i % 2 == 0 {
        continue
    }
    if i > 7 {
        break
    }
}
```

Structs hold data, methods hang off them. `&self` reads, `&!self` writes:

```
struct Point {
    x: i32,
    y: i32,

    fn origin() -> Point {
        return Point { x: 0, y: 0 }
    }

    fn shift(&!self, dx: i32) {
        self.x = self.x + dx
    }
}
```

Enums are tagged unions — unit variants or record variants:

```
enum Shape {
    Circle    { radius: i32 },
    Rectangle { width: i32, height: i32 },
}
```

`match` destructures them and must cover every variant:

```
fn area(s: Shape) -> i32 {
    match s {
        Circle    { radius }        => { return 3 * radius * radius }
        Rectangle { width, height } => { return width * height }
    }
}
```

A last arm `_ => { ... }` covers every variant not named above it, for an
enum that is `Free`.

Equality (`==` and `!=`) goes through the prelude `Eq` interface
(`fn eq(&self, other: &Self) -> bool`). Structs and enums declare `: Eq` to
synthesize structural equality (or write a manual `fn eq` and verify it with
`: Eq`), combining freely with universe annotations like `: Linear + Eq`:

```
enum Color : Eq {
    Red,
    Green,
    Blue,
}

fn is_red(c: Color) -> bool {
    return c == Color.Red
}
```

Every type belongs to one of two universes — `Free` or `Linear`. `Free`
values are copied and discarded silently. A `Linear` value is moved instead
of copied, is never dropped implicitly, and must be consumed exactly once on
every path; the only way to finally release one is to destructure it with
`match`:

```
struct Handle : Linear {
    fd: i32,
}

fn close(h: Handle) -> i32 {
    match h {
        Handle { fd } => { return fd }
    }
}

fn main() {
    let h = Handle { fd: 3 }
    let g = h     // h moves into g; the name h is now dead
    close(g)      // g moves into close, which destructures it
}
```

Using a moved name, consuming a value in only one arm of an `if`/`match`,
or leaving a `Linear` value unconsumed at the end of its scope is a compile
error.

An effect is a set of operations whose implementation the caller chooses.
A function lists the effects it uses with `uses`, and `with` supplies a
handler — any struct or enum with matching methods — for a block:

```
effect Clock {
    fn now() -> u64
}

fn elapsed(since: u64) uses Clock -> u64 {
    return Clock.now() - since
}

struct FakeClock {
    t: u64,

    fn now(&self) -> u64 {
        return self.t
    }
}

fn main() {
    let fake = FakeClock { t: 100 }
    with Clock = fake {
        assert(elapsed(40) == 60)
    }
}
```

Two built-in host effects — `Fs` (`read`, `write`, `exists`) and `Process`
(`argc`, `arg`, `exe_path`, `env`, `run`, `exit`) — are available in `main`
and propagated via `uses Fs, Process` by other functions; `eprint` writes to
standard error.

A struct, an enum, or a function can be generic. Type arguments are written
in types and inferred in expressions. A bound says what the code may do with
a value of the parameter's type: nothing but move it by default, or copy and
discard it with `: Free`:

```
enum Option<T> {
    None,
    Some { value: T },
}

fn unwrap_or<T: Free>(o: Option<T>, fallback: T) -> T {
    match o {
        None           => { return fallback }
        Some { value } => { return value }
    }
}

fn main() {
    let none: Option<u8> = Option.None
    assert(unwrap_or(none, 7) == 7)
    assert(unwrap_or(Option.Some { value: 3 }, 0) == 3)
}
```

A program can span files: `import geometry` brings in `geometry.hm`, and
`import compiler.parser` brings in `compiler/parser.hm`, both found from the
directory of the file being compiled. Standard library modules live under
`std.*`, such as `std.alloc` and `std.vec`:

```
import std.alloc
import std.vec

fn main() {
    var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new())
    assert(xs.push(1))
    assert(xs.push(2))
    xs.set(0, 40)
    assert(xs.get(0) + xs.get(1) == 42)
    Vec.free(xs)
}
```

`Vec<T, A>` is `Linear` and owns its `Allocator` instance, so forgetting
`Vec.free(xs)` is a compile error, `push` returns `bool` on allocation
failure, and `Vec.free(xs)` releases the buffer through the owned allocator
and returns it.

A `with` statement also introduces _lexical regions_ for borrowed views —
`with r = &target` for a shared borrow and `with m = &!target` for an
exclusive mutable borrow. Views such as `Slice<T, R>` (`Free`) and
`MutSlice<T, R>` (`Linear`) carry the region `R: Region` in their type, so
the compiler rejects any view that tries to escape its `with` block or alias
mutably while the owner is locked. String literals have type
`Slice<u8, Static>`, and top-level function signatures can elide regions:

```
import std.alloc
import std.vec

fn sum(s: Slice<i32>) -> i32 {
    var total = 0
    var i: usize = 0
    while i < s.len() {
        total = total + s.get(i)
        i = i + 1
    }
    return total
}

fn main() {
    var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new())
    assert(xs.push(10))
    assert(xs.push(20))

    with m = &!xs {
        var view = m.as_mut_slice()   // MutSlice<i32, m>; xs is locked until `}`
        view.set(1, 32)
        MutSlice.release(view)
    }

    with r = &xs {
        let view = r.as_slice()       // Slice<i32, r>; cannot escape this block
        assert(sum(view) == 42)
    }

    Vec.free(xs)
}
```

Methods that return views into `self` bind the receiver to a region parameter
with `&self in R` or `&!self in R` (for example,
`fn as_slice<R: Region>(&self in R) -> Slice<T, R>`). Regions exist only at
compile time and are erased completely before C code generation.

Functions, methods, structs, and `while` loops can carry contracts —
`requires`, `ensures` (with named return bindings and `old(...)`), and
`invariant` — verified modularly by `tools/hermit-verify` using Z3:

```
struct Counter {
    value: i32,
    max: i32,

    invariant self.value >= 0
    invariant self.value <= self.max

    fn inc(&!self)
        requires self.value < self.max
        ensures self.value == old(self.value) + 1
    {
        self.value = self.value + 1
    }
}
```
That's the whole language.

## Documentation

- [The Language Specification](LANGUAGE.md) — the normative reference for
  the language: types and values, move semantics, lexical regions, modules,
  declarations, generics, interfaces, effects, contracts, and the standard
  library.

## License

This project is licensed under the [MIT license].

### Contribution

Unless you explicitly state otherwise, any contribution intentionally submitted
for inclusion in Hermit by you, shall be licensed as MIT, without any additional
terms or conditions.

[MIT license]: https://github.com/penberg/hermit/blob/main/LICENSE.md

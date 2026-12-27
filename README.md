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

- **Ownership and resource safety without GC or lifetimes.** Every type belongs
  to one of three universes: `Free`, `Affine`, or `Linear`. Values move instead
  of copying silently, and `Linear` resources must be explicitly consumed on
  every execution path.
- **Typed effects.** Functions are pure by default and declare every effect
  they use with `uses`. Callers supply handlers lexically with `with`, making
  side effects visible in signatures and easy to test deterministically.
- **Generics with universe and interface bounds.** Structs, enums, and
  functions can be generic, with type arguments inferred in expressions. Type
  parameters accept any universe by default (or `: Affine` to drop and `: Free`
  to copy), can be bounded by structural `interface` declarations, and every
  generic declaration is checked once against its bounds.

## Getting Started

Install the `hc` compiler in `$HOME/bin`:

```console
make install
```

Compile a Hermit program into an executable and run it:

```console
hc hello.hm -o hello
./hello
```

Without `-o`, the executable is written to `a.out`. `hc` currently compiles via
C using the system C compiler (`cc`, or `$CC` if set); pass `-E` to inspect the
generated C:

```console
hc -E hello.hm
```

## A Quick Tour

> [!NOTE]
> This tour is an overview, not the whole language. For the normative,
> complete reference — universes, effects, generics, interfaces, and every
> rule — see the [language specification](LANGUAGE.md).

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
`: Eq`), combining freely with universe annotations like `: Affine + Eq`:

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

Every type belongs to one of three universes — `Free`, `Affine`, or
`Linear`. `Free` values are copied and discarded silently. `Affine` and
`Linear` values are moved instead of copied:

```
struct Buffer : Affine {
    len: i32,
}

fn main() {
    let b = Buffer { len: 3 }
    let c = b     // b moves into c; the name b is now dead
}                 // c is dropped implicitly here
```

A `Linear` value is never dropped implicitly. It must be consumed exactly
once on every path, and the only way to finally release one is to
destructure it with `match`:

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
    close(h)      // h moves into close, which destructures it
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

A struct, an enum, or a function can be generic. Type arguments are written
in types and inferred in expressions. A bound says what the code may do with
a value of the parameter's type: nothing but move it by default, drop it
with `: Affine`, copy it with `: Free`:

```
enum Option<T> {
    None,
    Some { value: T },
}

fn unwrap_or<T: Affine>(o: Option<T>, fallback: T) -> T {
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

That's the whole language.

## Documentation

- [The Language Specification](LANGUAGE.md) — the normative reference for
  the language: types and values, move semantics, modules, declarations,
  generics, interfaces, effects, and the standard library.

## License

This project is licensed under the [MIT license].

### Contribution

Unless you explicitly state otherwise, any contribution intentionally submitted
for inclusion in Hermit by you, shall be licensed as MIT, without any additional
terms or conditions.

[MIT license]: https://github.com/penberg/hermit/blob/main/LICENSE.md

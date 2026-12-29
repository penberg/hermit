<div align="center">
  <img src=".github/assets/hero.png" width="600" />
  <h1>Hermit</h1>
  <p>A fast and safe programming language that enables correct and verifiable code.</p>
</div>

> [!NOTE]
> Hermit is experimental. Syntax, semantics, and the compiler are subject to
> change without notice. See [hermit-doom](https://github.com/penberg/hermit-doom)
> for a Doom port written in Hermit.

## Why Hermit?

Most code today is written by coding agents, yet many existing programming
languages remain relaxed by design: they prioritize human ergonomics, implicit
behavior, and typing shortcuts. That makes it hard to produce correct,
verifiable code. Implicit behavior hides what the code actually does when you
review it, relaxed boundaries let agents couple modules together, and
invariants are left to tests instead of being proven by the compiler.

Hermit takes a different approach. It trades off human typing ergonomics for
strict, compiler-enforced modularity and verification built into the language:

- **Correctness and verifiability** are built into the language, not bolted on.
- **Modularity** is a hard compiler rule, preventing agents from coupling code
  across boundaries.
- **Auditability** stays local: explicit ownership, effects, and module
  boundaries keep the code understandable as it scales.
- **Human typing ergonomics** is explicitly not a goal.

## Features

The Hermit compiler enforces the goals with:

- **Ownership.** Linear types (no GC, no implicit drop, no hidden copies),
  explicit zero-cost lexical regions (no lifetime inference), and safe
  allocators.
- **Effects.** Pure by default; side effects and host I/O are declared with
  `uses` and supplied with `with` handlers.
- **Modules.** Private-by-default `export` lists, acyclic imports, private
  fields on structs with methods, and per-module `import unsafe`.
- **Contracts.** `requires`, `ensures`, and `invariant` verified modularly
  with Z3.

The Hermit compiler also supports:

- C FFI with the `import C` statement
- Freestanding builds for bare metal use cases such as operating systems.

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
generated C, or `-c` to compile to an object file (`.o`) without linking:

```console
hc -E hello.hm
hc -c lib.hm -o lib.o
```

For operating systems and bare-metal targets without a C library, pass
`--freestanding`:

```console
hc --freestanding -c kernel.hm -o kernel.o
hc --freestanding kernel.hm boot.S -T linker.ld -o kernel.elf
```

In `--freestanding` mode, `hc` emits C that includes only C17 freestanding
headers (`<stdbool.h>`, `<stdint.h>`, `<stddef.h>`), passes `-ffreestanding`
(and `-fno-stack-protector` when compiling, `-nostdlib` when linking) to `$CC`,
rejects the hosted `print()` built-in and hosted standard library modules
(`std.alloc`, `std.fs`, `std.process`), and routes `assert` failures, division
by zero, and unreachable enum tags to a weak `_Noreturn void hermit_panic(const
char *msg)` hook that defaults to `__builtin_trap()`. All prelude primitives
(`unsafe`, `Allocator`, `Memory`, `Eq`, `Slice`, `MutSlice`) and `std.vec`
remain available with user-defined allocators.

Sanitizer runs pass straight through to the system compiler. `-fsanitize=<kind>`
is forwarded to `cc` (e.g. `-fsanitize=address`, `-fsanitize=undefined,address`,
`-fsanitize=thread`) and `-g` is added automatically so stack traces carry line
information:

```console
hc hello.hm -fsanitize=address -o hello
```

Note that sanitizers instrument the generated C and Hermit-managed code; extra
`.c`/`.o`/`.a` inputs passed as compile-time arguments are not recompiled by
`hc`, so they need their own sanitizer-enabled `$CC` wrapper.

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

Structs hold data, methods hang off them. `self: Ref<Self>` reads, `self: Mut<Self>` writes:

```
struct Point {
    x: i32,
    y: i32,

    fn origin() -> Point {
        return Point { x: 0, y: 0 }
    }

    fn shift(self: Mut<Self>, dx: i32) {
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
(`fn eq(self: Ref<Self>, other: Ref<Self>) -> bool`). Structs and enums declare `: Eq` to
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

struct FakeClock : Clock {
    t: u64,

    fn now(self: Ref<Self>) -> u64 {
        return self.t
    }
}

fn main() {
    let fake = FakeClock { t: 100 }
    with fake: Clock {
        assert(elapsed(40) == 60)
    }
}
```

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
`std.*`, including `std.alloc`, `std.vec`, `std.fs`, and `std.process`:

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
with `self: Ref<Self, R>` or `self: Mut<Self, R>` (for example,
`fn as_slice<R: Region>(self: Ref<Self, R>) -> Slice<T, R>`). Regions exist only at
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

    fn inc(self: Mut<Self>)
        requires self.value < self.max
        ensures self.value == old(self.value) + 1
    {
        self.value = self.value + 1
    }
}
```

Host I/O uses handleable effects in `std.fs` and `std.process`, with an opaque
`Linear` `File` handle that must be closed on every path:

```
import std.alloc
import std.vec
import std.fs
import std.process

fn copy<R1: Region, R2: Region>(from: Slice<u8, R1>, to: Slice<u8, R2>) uses Fs -> bool {
    var buf: Vec<u8, SystemAllocator> = Vec.new(SystemAllocator.new())
    var ok = read_file(from, &!buf)
    if ok {
        with v = &buf {
            ok = write_file(to, v.as_slice())
        }
    }
    Vec.free(buf)
    return ok
}

fn main() {
    let fs = SystemFs.new()
    let proc = SystemProcess.new()
    with fs: Fs, proc: Process {
        if Process.arg_count() != 3 {
            print("usage: copy <from> <to>\n")
            Process.exit(2)
        }
        if !copy(Process.arg(1), Process.arg(2)) {
            Process.exit(1)
        }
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

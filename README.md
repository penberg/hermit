<div align="center">
  <img src=".github/assets/hero.png" width="600" />
  <h1>Hermit</h1>
</div>

## 🎯 Mission

> "C is quirky, flawed, and an enormous success." — Dennis Ritchie

Hermit is a systems programming language for people who love C, but want a
modern type system without sacrificing simplicity or performance.

## 🚧 Status

Experimental. The language is not in final shape — syntax, semantics, and the
compiler itself are all subject to change without notice.

## 💻 Getting Started

You can install the `hc` transpiler in `$HOME/bin`:

```console
make install
```

Then run the `hc` program to transpile a Hermit program into C.

## 📝 A Quick Tour

Hello, world (a source file is `name.hm`, `main` needs no return type):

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

Control flow:

```
if y > 5 {
    print("big\n")
} else {
    print("small\n")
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

Every type belongs to one of two universes — `Free` or `Linear`. `Free`
values are copied and discarded silently; a `Linear` value must be
consumed exactly once on every path:

```
struct Handle : Linear {
    fd: i32,
}

fn take(h: Handle) -> i32 {
    return h.fd
}

fn main() {
    let h = Handle { fd: 3 }
    let g = h     // h moves into g; the name h is now dead
    take(g)       // g moves into take's parameter
}
```

A `Linear` value still live at the end of its scope is dropped implicitly.
Using a moved name, silently discarding a `Linear` result, or consuming a
value in only one arm of an `if`/`match` is a compile error.

That's the whole language. See [the language specification](SPEC.md) for the details.

## 📄 License

This project is licensed under the [MIT license].

### Contribution

Unless you explicitly state otherwise, any contribution intentionally submitted
for inclusion in Hermit by you, shall be licensed as MIT, without any additional
terms or conditions.

[MIT license]: https://github.com/penberg/hermit/blob/main/LICENSE.md

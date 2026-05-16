// RUN: %ec --build %s -o %t && %t
// CHECK: struct payload pass

// Regression: enum variant payload fields may reference previously
// declared struct types. Codegen must emit decls in an order that
// makes the struct complete before the variant payload embeds it.

struct Inner {
  x: i32,
}

enum Container {
  Has { value: Inner },
  Empty,
}

fn extract(c: Container) -> i32 {
  match c {
    Has   { value } => { return value.x }
    Empty           => { return 0 }
  }
}

fn main() {
  let c = Container.Has { value: Inner { x: 42 } }
  let e = Container.Empty
  assert(extract(c) == 42)
  assert(extract(e) == 0)
  print("struct payload pass\n")
}

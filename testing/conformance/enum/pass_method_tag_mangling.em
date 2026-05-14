// RUN: %ec --build %s -o %t && %t
// CHECK: mangling pass

// Variant tag macros use `Enum__Variant`, the same shape struct methods
// use (`Type__method`). This test pins the only path that could collide:
// a struct's static method whose name matches another enum's variant.
// Today they live in different mangled namespaces (different prefix), so
// no collision. If the mangling scheme changes, this test must continue
// to work or a new diagnostic must be added.

enum Color {
  Red,
  Green,
}

struct Palette {
  fn Red() -> i32 {
    return 7
  }
}

fn main() {
  let c = Color.Red
  let n = Palette.Red()
  assert(n == 7)
  match c {
    Red   => { assert(n == 7) }
    Green => { print("never reached\n") }
  }
  print("mangling pass\n")
}

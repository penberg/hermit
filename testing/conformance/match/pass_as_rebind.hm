// RUN: %ec --build %s -o %t && %t
// CHECK: as rebind pass

enum Pair {
  Same { x: i32, y: i32 },
}

// Rebind both fields, then deliberately swap them in the body so the
// test fails if `as` does not actually rename the binding.
fn swap_sum(p: Pair) -> i32 {
  match p {
    Same { x as a, y as b } => { return b - a }
  }
}

fn main() {
  assert(swap_sum(Pair.Same { x: 3, y: 10 }) == 7)
  print("as rebind pass\n")
}

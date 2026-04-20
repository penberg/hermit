// RUN: %ec --build %s -o %t && %t
// CHECK: c pass

import C

fn add_c(a: C.Int, b: C.Int) -> C.Int {
  return a + b
}

fn widen(v: u64) -> C.ULongLong {
  return v
}

fn main() {
  let x = add_c(20, 22)
  assert(!(x - 42))

  let y = widen(7)
  assert(!(y - 7))

  print("c pass\n")
}


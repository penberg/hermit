// RUN: %ec --build %s -o %t && %t
// CHECK: shadow scope pass

fn main() {
  let x = 1
  if true {
    let x = 99
    assert(x == 99)
  }
  // After the inner block ends, the outer binding is visible again.
  assert(x == 1)
  print("shadow scope pass\n")
}

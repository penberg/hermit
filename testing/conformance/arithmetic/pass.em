// RUN: %ec --build %s -o %t && %t
// CHECK: arithmetic pass

fn main() {
  assert(!(1 + 2 - 3))
  assert(!(1 + 2 * 3 - 7))
  assert(!((1 + 2) * 3 - 9))
  assert(!(8 / 2 - 4))
  assert(!(8 % 3 - 2))
  assert(!(-5 + 5))
  assert(!(+5 - 5))
  assert((1 + 2 * 3) && true)
  assert(!(10 % 4 - 2) && !(9 / 3 - 3))
  print("arithmetic pass\n")
}

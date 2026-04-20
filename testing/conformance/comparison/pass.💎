// RUN: %ec --build %s -o %t && %t
// CHECK: comparison pass

fn main() {
  assert(1 == 1)
  assert(!(1 != 1))
  assert(1 < 2)
  assert(!(2 < 1))
  assert(2 <= 2)
  assert(!(3 <= 2))
  assert(3 > 2)
  assert(!(2 > 3))
  assert(3 >= 3)
  assert(!(2 >= 3))
  assert(1 + 2 > 2 && 3 * 2 == 6)
  print("comparison pass\n")
}


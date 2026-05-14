// RUN: %ec --build %s -o %t && %t
// CHECK: logical pass

fn main() {
  assert(!false)
  assert(true && true)
  assert(!(true && false))
  assert(true || false)
  assert(!(false || false))
  assert(!false && false || true)
  assert(!(false || true && false))
  print("logical pass\n")
}

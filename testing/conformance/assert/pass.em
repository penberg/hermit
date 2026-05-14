// RUN: %ec --build %s -o %t && %t
// CHECK: assert pass

fn main() {
  assert(true)
  assert(1)
  print("assert pass\n")
}

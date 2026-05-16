// RUN: %ec --build %s -o %t && %t
// CHECK: var pass

fn main() {
  var x = 1
  x = x + 1
  x = x * 10
  assert(x == 20)
  print("var pass\n")
}

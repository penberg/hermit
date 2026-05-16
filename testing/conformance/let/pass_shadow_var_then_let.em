// RUN: %ec --build %s -o %t && %t
// CHECK: shadow var then let pass

fn main() {
  var x = 1
  x = x + 4         // mutate while x is a var
  assert(x == 5)
  let x = x * 10    // let shadows the var; new binding is immutable
  assert(x == 50)
  print("shadow var then let pass\n")
}

// RUN: %ec --build %s -o %t && %t
// CHECK: shadow let then var pass

fn main() {
  let x = 5
  var x = x        // var shadows the let; the new binding is mutable
  x = x + 1
  x = x * 10
  assert(x == 60)
  print("shadow let then var pass\n")
}

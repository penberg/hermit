// RUN: %ec --build %s -o %t && %t
// CHECK: shadow pass

fn main() {
  let x = 1
  let x = x + 1
  let x = x * 3
  assert(x == 6)

  // Shadowing also permits a type change.
  let y = 1
  let y = true
  assert(y)

  print("shadow pass\n")
}

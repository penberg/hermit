// RUN: %ec --build %s -o %t && %t
// CHECK: param as var pass

struct Point {
  x: i32,
  y: i32,
}

// Idiomatic mutable parameter: rebind the value-parameter as a `var`,
// then mutate the copy. The caller's value is unaffected.
fn shifted(p: Point, dx: i32) -> Point {
  var p = p
  p.x = p.x + dx
  return p
}

fn main() {
  let original = Point { x: 10, y: 20 }
  let moved = shifted(original, 5)
  assert(moved.x == 15)
  assert(moved.y == 20)
  // Original is unchanged.
  assert(original.x == 10)
  print("param as var pass\n")
}

// RUN: %ec --build %s -o %t && %t
// CHECK: assign field pass

struct Point {
  x: i32,
  y: i32,
}

fn main() {
  var p = Point { x: 1, y: 2 }
  p.x = 99
  p.y = p.y + 100
  assert(p.x == 99)
  assert(p.y == 102)
  print("assign field pass\n")
}

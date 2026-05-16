// RUN: %ec --build %s -o %t && %t
// CHECK: ignore payload pass

// A record variant in a match pattern requires braces. To match without
// binding any of its fields, use the `..` rest token.

enum Shape {
  Circle    { radius: i32 },
  Square    { side: i32 },
  Rectangle { width: i32, height: i32 },
}

fn is_circle(s: Shape) -> bool {
  match s {
    Circle    { .. } => { return true }
    Square    { .. } => { return false }
    Rectangle { .. } => { return false }
  }
}

fn main() {
  assert(is_circle(Shape.Circle { radius: 1 }))
  assert(!is_circle(Shape.Square { side: 2 }))
  assert(!is_circle(Shape.Rectangle { width: 3, height: 4 }))
  print("ignore payload pass\n")
}

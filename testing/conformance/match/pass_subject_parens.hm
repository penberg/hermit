// RUN: %ec --build %s -o %t && %t
// CHECK: subject parens pass

// The match subject is parsed with no_struct_literal=true, so an enum
// constructor with a payload must be parenthesized to appear there
// directly. This documents the requirement and proves both forms work:
// a bare identifier subject, and a parenthesized constructor.

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },
}

fn area_x3(s: Shape) -> i32 {
  match s {
    Circle    { radius }        => { return 3 * radius * radius }
    Rectangle { width, height } => { return width * height }
  }
}

fn direct() -> i32 {
  match (Shape.Circle { radius: 4 }) {
    Circle    { radius }        => { return 3 * radius * radius }
    Rectangle { width, height } => { return width * height }
  }
}

fn main() {
  let s = Shape.Rectangle { width: 5, height: 6 }
  assert(area_x3(s) == 30)
  assert(direct() == 48)
  print("subject parens pass\n")
}

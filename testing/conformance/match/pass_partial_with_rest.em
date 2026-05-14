// RUN: %ec --build %s -o %t && %t
// CHECK: partial with rest pass

// Bind a subset of fields, ignore the rest with `..`.

enum Shape {
  Rectangle { width: i32, height: i32, color: i32 },
}

fn width_of(s: Shape) -> i32 {
  match s {
    Rectangle { width, .. } => { return width }
  }
}

fn main() {
  let r = Shape.Rectangle { width: 5, height: 10, color: 7 }
  assert(width_of(r) == 5)
  print("partial with rest pass\n")
}

// RUN: %ec --build %s -o %t && %t
// CHECK: enum instance method pass

// An instance method on an enum: dispatch on self via match.

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },

  fn area_x3(&self) -> i32 {
    match self {
      Circle    { radius }        => { return 3 * radius * radius }
      Rectangle { width, height } => { return 3 * width * height }
    }
  }
}

fn main() {
  let c = Shape.Circle { radius: 5 }
  let r = Shape.Rectangle { width: 3, height: 4 }
  assert(c.area_x3() == 75)
  assert(r.area_x3() == 36)
  print("enum instance method pass\n")
}

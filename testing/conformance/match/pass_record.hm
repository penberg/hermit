// RUN: %ec --build %s -o %t && %t
// CHECK: match record pass

enum Shape {
  Circle    { radius: i32 },
  Square    { side: i32 },
  Rectangle { width: i32, height: i32 },
}

fn perimeter(s: Shape) -> i32 {
  match s {
    Circle    { radius }        => { return 6 * radius }
    Square    { side }          => { return 4 * side }
    Rectangle { width, height } => { return 2 * (width + height) }
  }
}

fn main() {
  assert(perimeter(Shape.Circle { radius: 7 }) == 42)
  assert(perimeter(Shape.Square { side: 3 }) == 12)
  assert(perimeter(Shape.Rectangle { width: 5, height: 10 }) == 30)
  print("match record pass\n")
}

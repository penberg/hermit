// RUN: %ec --build %s -o %t && %t
// CHECK: enum pass

enum Direction {
  North,
  South,
  East,
  West,
}

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },
}

fn step_x(d: Direction) -> i32 {
  match d {
    North => { return 0 }
    South => { return 0 }
    East  => { return 1 }
    West  => { return -1 }
  }
}

fn area_x3(s: Shape) -> i32 {
  match s {
    Circle    { radius }        => { return 3 * radius * radius }
    Rectangle { width, height } => { return width * height }
  }
}

fn main() {
  assert(step_x(Direction.North) == 0)
  assert(step_x(Direction.East) == 1)
  assert(step_x(Direction.West) == -1)

  let c = Shape.Circle { radius: 5 }
  let r = Shape.Rectangle { width: 3, height: 4 }
  assert(area_x3(c) == 75)
  assert(area_x3(r) == 12)

  print("enum pass\n")
}

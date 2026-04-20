// RUN: %ec --build %s -o %t && %t
// CHECK: struct pass

struct Point {
  x: i32,
  y: i32,
}

struct Line {
  from: Point,
  to: Point,
}

fn translate(p: Point, dx: i32, dy: i32) -> Point {
  return Point { x: p.x + dx, y: p.y + dy }
}

fn line_dx(l: Line) -> i32 {
  return l.to.x - l.from.x
}

fn main() {
  let a = Point { x: 1, y: 2 }
  let b = translate(a, 10, 20)
  assert(b.x == 11)
  assert(b.y == 22)

  let l = Line {
    from: Point { x: 0, y: 0 },
    to: Point { x: 5, y: 9 },
  }
  assert(line_dx(l) == 5)

  let reordered = Point { y: 7, x: 3 }
  assert(reordered.x == 3)
  assert(reordered.y == 7)

  print("struct pass\n")
}

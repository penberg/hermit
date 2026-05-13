// RUN: %ec --build %s -o %t && %t
// CHECK: method pass

struct Point {
  x: i32,
  y: i32,

  fn origin() -> Point {
    return Point { x: 0, y: 0 }
  }

  fn squared_length(&self) -> i32 {
    return self.x * self.x + self.y * self.y
  }

  fn translated(&self, dx: i32, dy: i32) -> Point {
    return Point { x: self.x + dx, y: self.y + dy }
  }
}

fn main() {
  let o = Point.origin()
  assert(o.x == 0)
  assert(o.y == 0)
  assert(o.squared_length() == 0)

  let p = Point { x: 3, y: 4 }
  assert(p.squared_length() == 25)

  let q = p.translated(7, 8)
  assert(q.x == 10)
  assert(q.y == 12)

  print("method pass\n")
}

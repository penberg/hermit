// RUN: %ec --build %s -o %t && %t
// CHECK: mut self chain pass

struct Point {
  x: i32,
  y: i32,
}

struct Sprite {
  pos: Point,
  hp: i32,

  fn translate(&!self, dx: i32, dy: i32) -> i32 {
    self.pos.x = self.pos.x + dx
    self.pos.y = self.pos.y + dy
    return self.pos.x + self.pos.y
  }
}

fn main() {
  var s = Sprite {
    pos: Point { x: 10, y: 20 },
    hp: 100,
  }
  assert(s.translate(3, 4) == 37)
  assert(s.pos.x == 13)
  assert(s.pos.y == 24)
  assert(s.hp == 100)
  print("mut self chain pass\n")
}

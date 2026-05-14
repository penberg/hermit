// RUN: %ec --build %s -o %t && %t
// CHECK: enum unit predicate pass

// A predicate method over unit variants. The receiver is matched but no
// payload fields are bound.

enum Light {
  Red,
  Yellow,
  Green,

  fn is_go(&self) -> bool {
    match self {
      Red    => { return false }
      Yellow => { return false }
      Green  => { return true }
    }
  }
}

fn main() {
  assert(!Light.Red.is_go())
  assert(!Light.Yellow.is_go())
  assert(Light.Green.is_go())
  print("enum unit predicate pass\n")
}

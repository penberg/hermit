// RUN: %ec --build %s -o %t && %t
// CHECK: match unit pass

enum Light {
  Red,
  Yellow,
  Green,
}

fn go(l: Light) -> bool {
  match l {
    Red    => { return false }
    Yellow => { return false }
    Green  => { return true }
  }
}

fn main() {
  assert(!go(Light.Red))
  assert(!go(Light.Yellow))
  assert(go(Light.Green))
  print("match unit pass\n")
}

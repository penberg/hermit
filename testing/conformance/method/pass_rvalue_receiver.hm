// RUN: %ec --build %s -o %t && %t
// CHECK: rvalue receiver method pass

struct Number {
  value: i32,

  fn get(&self) -> i32 {
    return self.value
  }
}

fn make(v: i32) -> Number {
  return Number { value: v }
}

fn main() {
  assert(make(9).get() == 9)
  print("rvalue receiver method pass\n")
}

// RUN: %ec --build %s -o %t && %t
// CHECK: mut self pass

struct Counter {
  count: i32,

  fn zero() -> Counter {
    return Counter { count: 0 }
  }

  fn increment(&!self) -> i32 {
    self.count = self.count + 1
    return self.count
  }
}

fn main() {
  var c = Counter.zero()
  assert(c.increment() == 1)
  assert(c.increment() == 2)
  assert(c.increment() == 3)
  assert(c.count == 3)
  print("mut self pass\n")
}

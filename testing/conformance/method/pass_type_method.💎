// RUN: %ec --build %s -o %t && %t
// CHECK: type method pass

struct Counter {
  value: i32,

  fn zero() -> Counter {
    return Counter { value: 0 }
  }

  fn from(start: i32) -> Counter {
    return Counter { value: start }
  }
}

fn main() {
  let a = Counter.zero()
  assert(a.value == 0)

  let b = Counter.from(42)
  assert(b.value == 42)

  print("type method pass\n")
}

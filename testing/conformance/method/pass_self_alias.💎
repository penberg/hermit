// RUN: %ec --build %s -o %t && %t
// CHECK: self alias method pass

struct Item {
  value: i32,

  fn read(&self) -> i32 {
    let alias = self
    return alias.value
  }
}

fn main() {
  let item = Item { value: 7 }
  assert(item.read() == 7)
  print("self alias method pass\n")
}

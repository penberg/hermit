// RUN: %ec --build %s -o %t && %t
// CHECK: function pass

fn add(a: u64, b: u64) -> u64 {
  return a + b
}

fn mul_add(x: u64, y: u64, z: u64) -> u64 {
  let product = x * y
  return product + z
}

fn main() {
  let x = add(20, 22)
  assert(!(x - 42))

  let y = mul_add(6, 7, 1)
  assert(!(y - 43))

  print("function pass\n")
}

// RUN: %ec --build %s -o %t && %t
// CHECK: types pass

fn i8_id(x: i8) -> i8 {
  return x
}

fn i16_id(x: i16) -> i16 {
  return x
}

fn i32_id(x: i32) -> i32 {
  return x
}

fn i64_id(x: i64) -> i64 {
  return x
}

fn isize_id(x: isize) -> isize {
  return x
}

fn u8_id(x: u8) -> u8 {
  return x
}

fn u16_id(x: u16) -> u16 {
  return x
}

fn u32_id(x: u32) -> u32 {
  return x
}

fn u64_id(x: u64) -> u64 {
  return x
}

fn usize_id(x: usize) -> usize {
  return x
}

fn bool_not(x: bool) -> bool {
  return !x
}

fn main() {
  assert(!(i8_id(42) - 42))
  assert(!(i16_id(42) - 42))
  assert(!(i32_id(42) - 42))
  assert(!(i64_id(42) - 42))
  assert(!(isize_id(42) - 42))
  assert(!(u8_id(42) - 42))
  assert(!(u16_id(42) - 42))
  assert(!(u32_id(42) - 42))
  assert(!(u64_id(42) - 42))
  assert(!(usize_id(42) - 42))
  assert(bool_not(false))
  print("types pass\n")
}


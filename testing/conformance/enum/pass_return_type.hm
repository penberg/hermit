// RUN: %ec --build %s -o %t && %t
// CHECK: enum return pass

// An enum is usable as a function return type, not just a parameter
// type. The caller can pass the returned value straight into a match.

enum Sign {
  Neg,
  Zero,
  Pos,
}

fn sign_of(n: i32) -> Sign {
  if n < 0 {
    return Sign.Neg
  }
  if n == 0 {
    return Sign.Zero
  }
  return Sign.Pos
}

fn label(n: i32) -> i32 {
  match sign_of(n) {
    Neg  => { return -1 }
    Zero => { return 0 }
    Pos  => { return 1 }
  }
}

fn main() {
  assert(label(-7) == -1)
  assert(label(0) == 0)
  assert(label(42) == 1)
  print("enum return pass\n")
}

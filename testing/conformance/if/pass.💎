// RUN: %ec --build %s -o %t && %t
// CHECK: if pass

fn choose(flag: bool) -> u64 {
  if flag {
    return 1
  } else {
    return 2
  }
}

fn main() {
  let a = choose(true)
  let b = choose(false)
  assert(!(a - 1))
  assert(!(b - 2))

  if a == 1 {
    print("if pass\n")
  } else {
    assert(false)
  }
}


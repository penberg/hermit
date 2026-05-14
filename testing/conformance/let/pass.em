// RUN: %ec --build %s -o %t && %t
// CHECK: let pass

fn main() {
  let x = 40 + 2
  let ok = !(x - 42)
  assert(ok)

  let msg = "let pass\n"
  print(msg)
}


// RUN: %ec --build %s -o %t && %t
// CHECK: assign chain pass

struct Inner {
  v: i32,
}

struct Outer {
  inner: Inner,
  tag: i32,
}

fn main() {
  var o = Outer {
    inner: Inner { v: 1 },
    tag: 0,
  }
  o.inner.v = 42
  o.tag = 7
  assert(o.inner.v == 42)
  assert(o.tag == 7)
  print("assign chain pass\n")
}

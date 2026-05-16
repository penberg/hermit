// RUN: %ec --build %s -o %t && %t
// CHECK: nested match pass

// A match arm body may contain another match. The inner match's
// subject temporary must shadow the outer cleanly without corrupting
// bindings, and bindings from both arms must remain in scope inside the
// inner body.

enum Outer {
  A { x: i32 },
  B { y: i32 },
}

enum Inner {
  L,
  R,
}

fn pick(o: Outer, i: Inner) -> i32 {
  match o {
    A { x } => {
      match i {
        L => { return x }
        R => { return x + 1 }
      }
    }
    B { y } => {
      match i {
        L => { return y * 10 }
        R => { return y * 10 + 1 }
      }
    }
  }
}

fn main() {
  assert(pick(Outer.A { x: 5 }, Inner.L) == 5)
  assert(pick(Outer.A { x: 5 }, Inner.R) == 6)
  assert(pick(Outer.B { y: 7 }, Inner.L) == 70)
  assert(pick(Outer.B { y: 7 }, Inner.R) == 71)
  print("nested match pass\n")
}

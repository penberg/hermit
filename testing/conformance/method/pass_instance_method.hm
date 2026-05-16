// RUN: %ec --build %s -o %t && %t
// CHECK: instance method pass

struct Statement {
  kind: i32,

  fn is_return(&self) -> bool {
    return self.kind == 3
  }

  fn tag(&self) -> i32 {
    return self.kind
  }
}

fn main() {
  let ret = Statement { kind: 3 }
  let let_stmt = Statement { kind: 1 }

  assert(ret.is_return())
  assert(!let_stmt.is_return())

  assert(ret.tag() == 3)
  assert(let_stmt.tag() == 1)

  print("instance method pass\n")
}

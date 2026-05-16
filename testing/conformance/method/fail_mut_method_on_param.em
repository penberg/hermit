// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot call mutating method 'Counter.bump' on value parameter
// CHECK: exit=1

struct Counter {
  count: i32,

  fn bump(&!self) -> i32 {
    self.count = self.count + 1
    return self.count
  }
}

fn use(c: Counter) -> i32 {
  return c.bump()
}

fn main() {
  let c = Counter { count: 0 }
  use(c)
  print("never reached\n")
}

// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot call mutating method 'Counter.bump' through immutable '&self' receiver
// CHECK: exit=1

struct Counter {
  count: i32,

  fn bump(&!self) -> i32 {
    self.count = self.count + 1
    return self.count
  }

  fn bad(&self) -> i32 {
    // Calling a &!self method through an immutable &self chain.
    return self.bump()
  }
}

fn main() {
  var c = Counter { count: 0 }
  c.bad()
  print("never reached\n")
}

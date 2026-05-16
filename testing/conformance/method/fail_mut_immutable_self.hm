// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot assign through immutable '&self' receiver
// CHECK: exit=1

struct Counter {
  count: i32,

  fn bad(&self) -> i32 {
    self.count = self.count + 1
    return self.count
  }
}

fn main() {
  var c = Counter { count: 0 }
  c.bad()
  print("never reached\n")
}

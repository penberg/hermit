// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot assign to receiver 'self'
// CHECK: exit=1

struct Counter {
  count: i32,

  fn replace(&!self, other: Counter) -> i32 {
    // Reassigning the receiver name itself is rejected even with &!self.
    self = other
    return self.count
  }
}

fn main() {
  var c = Counter { count: 0 }
  c.replace(Counter { count: 42 })
  print("never reached\n")
}

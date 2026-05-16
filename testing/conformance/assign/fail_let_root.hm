// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot assign to let binding
// CHECK: exit=1

struct Point {
  x: i32,
  y: i32,
}

fn main() {
  let p = Point { x: 1, y: 2 }
  p.x = 99
  print("never reached\n")
}

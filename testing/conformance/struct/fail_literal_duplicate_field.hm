// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: duplicate field in initializer list
// CHECK: exit=1

struct Point {
  x: i32,
  y: i32,
}

fn main() {
  let p = Point { x: 1, x: 2, y: 3 }
  print("never reached\n")
}

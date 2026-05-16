// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: left-hand side is not an lvalue
// CHECK: exit=1

struct Point {
  x: i32,
  y: i32,
}

fn make() -> Point {
  return Point { x: 1, y: 2 }
}

fn main() {
  make().x = 99
  print("never reached\n")
}

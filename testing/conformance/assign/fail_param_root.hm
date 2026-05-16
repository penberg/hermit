// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot assign to value parameter
// CHECK: exit=1

struct Point {
  x: i32,
  y: i32,
}

fn modify(p: Point) -> i32 {
  p.x = 99
  return p.x
}

fn main() {
  let q = Point { x: 1, y: 2 }
  modify(q)
  print("never reached\n")
}

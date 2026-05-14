// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: duplicate field in initializer list
// CHECK: exit=1

enum Shape {
  Rectangle { width: i32, height: i32 },
}

fn main() {
  let r = Shape.Rectangle { width: 1, width: 2, height: 3 }
  print("never reached\n")
}

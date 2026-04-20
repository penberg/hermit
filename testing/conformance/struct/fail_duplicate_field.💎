// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: duplicate field name in struct
// CHECK: exit=1

struct Bad {
  x: i32,
  x: i32,
}

fn main() {
  print("never reached\n")
}

// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: expected ':' after field name
// CHECK: exit=1

struct Bad {
  x i32,
  y: i32,
}

fn main() {
  print("never reached\n")
}

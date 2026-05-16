// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: left-hand side is not an lvalue
// CHECK: exit=1

fn main() {
  // The LHS is an integer literal — not an lvalue.
  42 = 99
  print("never reached\n")
}

// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot assign to let binding
// CHECK: exit=1

fn main() {
  let x = 1
  x = 2
  print("never reached\n")
}

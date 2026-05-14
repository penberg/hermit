// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: C ABI types require 'import C'
// CHECK: exit=1

fn id(x: C.Int) -> C.Int {
  return x
}

fn main() {
  print("never reached\n")
}


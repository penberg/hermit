// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: unknown C ABI type
// CHECK: exit=1

import C

fn bad(x: C.NotAType) -> u64 {
  return x
}

fn main() {
  print("never reached\n")
}


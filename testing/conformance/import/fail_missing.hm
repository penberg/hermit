// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: failed to resolve import 'missing_module'
// CHECK: exit=1

import missing_module

fn main() {
  print("never reached\n")
}


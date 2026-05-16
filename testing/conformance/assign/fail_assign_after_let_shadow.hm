// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: cannot assign to let binding
// CHECK: exit=1

fn main() {
  var x = 1
  let x = 100    // let shadows the var
  x = 200        // the current binding is the let — assignment is rejected
  print("never reached\n")
}

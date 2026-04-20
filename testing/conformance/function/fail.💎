// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: expected ':' after parameter name
// CHECK: exit=1

fn add(a b) {
  return a + b
}

fn main() {
  print("never reached\n")
}

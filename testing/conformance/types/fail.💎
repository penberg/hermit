// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: expected type annotation
// CHECK: exit=1

fn bad(x: fn) -> u64 {
  return x
}

fn main() {
  print("never reached\n")
}

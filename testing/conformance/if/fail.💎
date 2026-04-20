// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: expected '{'
// CHECK: exit=1

fn main() {
  if true
    print("never reached\n")
}


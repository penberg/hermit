// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: struct must declare at least one field
// CHECK: exit=1

struct Empty {
}

fn main() {
  print("never reached\n")
}

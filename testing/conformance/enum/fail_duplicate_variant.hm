// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: duplicate variant
// CHECK: exit=1

enum Bad {
  North,
  North,
}

fn main() {
  print("never reached\n")
}

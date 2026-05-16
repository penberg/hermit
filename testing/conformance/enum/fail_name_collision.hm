// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: duplicate
// CHECK: exit=1

// A struct and an enum cannot share a name in the same module.
// The frontend must reject this before the C compiler does.

struct Foo {
  x: i32,
}

enum Foo {
  A,
  B,
}

fn main() {
  print("never reached\n")
}

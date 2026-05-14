// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: method name collides with variant name
// CHECK: exit=1

// A method named the same as a variant of its own enum cannot work:
// both share the `EnumName.identifier` form at the call site. Reject
// it at parse time rather than emit a colliding C symbol.

enum Color {
  Red,
  Green,

  fn Red() -> i32 {
    return 0
  }
}

fn main() {
  print("never reached\n")
}

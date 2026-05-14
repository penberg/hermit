// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: unit variant
// CHECK: exit=1

// A unit variant has no payload fields. A match pattern that tries to
// bind fields of a unit variant must be rejected by the frontend, not
// silently emitted as code that fails to C-compile.

enum Light {
  Red,
  Yellow,
  Green,
}

fn go(l: Light) -> bool {
  match l {
    Red    { x as a } => { return false }
    Yellow            => { return false }
    Green             => { return true }
  }
}

fn main() {
  assert(go(Light.Green))
  print("never reached\n")
}

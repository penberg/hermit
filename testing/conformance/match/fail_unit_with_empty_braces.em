// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: unit variant 'Red' of enum 'Light' takes no pattern braces
// CHECK: exit=1

// An empty brace pair `Variant {}` on a unit variant is rejected with a
// variant-aware diagnostic that names the variant and says what to write
// instead.

enum Light {
  Red,
  Yellow,
  Green,
}

fn go(l: Light) -> bool {
  match l {
    Red    {} => { return false }
    Yellow    => { return false }
    Green     => { return true }
  }
}

fn main() {
  assert(go(Light.Green))
  print("never reached\n")
}

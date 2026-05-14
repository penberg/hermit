// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: non-exhaustive match
// CHECK: exit=1

enum Light {
  Red,
  Yellow,
  Green,
}

fn go(l: Light) -> bool {
  match l {
    Red   => { return false }
    Green => { return true }
  }
}

fn main() {
  assert(go(Light.Green))
  print("never reached\n")
}

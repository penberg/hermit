// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: unknown variant
// CHECK: exit=1

enum Light {
  Red,
  Yellow,
  Green,
}

fn go(l: Light) -> bool {
  match l {
    Red    => { return false }
    Yellow => { return false }
    Green  => { return true }
    Blue   => { return false }
  }
}

fn main() {
  assert(go(Light.Green))
  print("never reached\n")
}

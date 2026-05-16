// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: duplicate binding name in pattern
// CHECK: exit=1

enum Pair {
  Both { a: i32, b: i32 },
}

fn pick(p: Pair) -> i32 {
  match p {
    Both { a, b as a } => { return a }
  }
}

fn main() {
  assert(pick(Pair.Both { a: 1, b: 2 }) == 1)
  print("never reached\n")
}

// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: missing field
// CHECK: exit=1

// Binding a subset of a record variant's fields requires '..' to
// explicitly opt out of the rest. Without '..' the pattern is rejected.

enum Shape {
  Rectangle { width: i32, height: i32 },
}

fn w(s: Shape) -> i32 {
  match s {
    Rectangle { width } => { return width }
  }
}

fn main() {
  assert(w(Shape.Rectangle { width: 5, height: 10 }) == 5)
  print("never reached\n")
}

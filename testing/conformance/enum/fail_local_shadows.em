// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: shadow
// CHECK: exit=1

// A local binding that shadows an enum type name must be rejected.
// Otherwise `Shape.Circle` (unit) and `Shape.Circle { ... }` (record)
// resolve inconsistently: the unit form defers to the local, while
// the record form silently treats `Shape` as the enum type.

enum Shape {
  Circle { radius: i32 },
}

fn main() {
  let Shape = 5
  let s = Shape.Circle { radius: 5 }
  print("never reached\n")
}

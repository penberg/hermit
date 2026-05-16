// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: empty pattern braces for record variant 'Circle'
// CHECK: exit=1

// `Circle {}` on a record variant must be diagnosed with a record-specific
// message that points at '..' or listing fields.

enum Shape {
  Circle { radius: i32 },
}

fn area(s: Shape) -> i32 {
  match s {
    Circle {} => { return 0 }
  }
}

fn main() {
  assert(area(Shape.Circle { radius: 5 }) == 0)
  print("never reached\n")
}

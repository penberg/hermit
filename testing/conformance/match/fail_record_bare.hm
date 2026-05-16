// RUN: ( %ec --build %s -o %t >%T/stdout 2>%T/stderr; code=$?; cat %T/stderr; echo "exit=$code"; test $code -eq 1 )
// CHECK: has a payload
// CHECK: exit=1

// A record variant cannot be matched by bare name. The reader of a
// pattern shouldn't have to scroll up to the enum to know whether
// fields exist - require '{ .. }' (or a binding list) to make that
// explicit at the use site.

enum Shape {
  Circle    { radius: i32 },
  Rectangle { width: i32, height: i32 },
}

fn area_x3(s: Shape) -> i32 {
  match s {
    Circle    => { return 0 }
    Rectangle => { return 0 }
  }
}

fn main() {
  assert(area_x3(Shape.Circle { radius: 1 }) == 0)
  print("never reached\n")
}

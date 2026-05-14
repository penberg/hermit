// RUN: %ec --build %s -o %t && %t
// CHECK: enum struct field pass

// A struct may have a field of enum type. The spec says enum names are
// valid type-refs anywhere a struct name is; this exercises the field
// position specifically, plus a match on the field.

enum Color {
  Red,
  Green,
  Blue,
}

struct Pixel {
  c: Color,
  brightness: i32,
}

fn channel(p: Pixel) -> i32 {
  match p.c {
    Red   => { return p.brightness }
    Green => { return p.brightness * 2 }
    Blue  => { return p.brightness * 3 }
  }
}

fn main() {
  let r = Pixel { c: Color.Red,   brightness: 10 }
  let g = Pixel { c: Color.Green, brightness: 10 }
  let b = Pixel { c: Color.Blue,  brightness: 10 }
  assert(channel(r) == 10)
  assert(channel(g) == 20)
  assert(channel(b) == 30)
  print("enum struct field pass\n")
}

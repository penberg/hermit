// RUN: %ec --build %s -o %t && %t
// CHECK: integer literals ok

fn main() {
  0
  1
  42
  1_000
  123456789
  123_456_789
  0x2a
  0xff
  0xff_ff
  0o52
  0o77
  0o7_7
  0b101010
  0b11110000
  0b1111_0000
  print("integer literals ok\n")
}

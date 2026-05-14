// RUN: %ec --build %s -o %t && %t
// CHECK: hello, world!

fn main() {
  print("hello, world!\n") 
}

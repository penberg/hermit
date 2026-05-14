// RUN: %ec --build %s -o %t && %t
// CHECK: enum type method pass

// A type method on an enum acts as a smart constructor: no implicit
// receiver, called as Enum.method(args).

enum Result {
  Ok  { value: i32 },
  Err { code: i32 },

  fn from_status(n: i32) -> Result {
    if n < 0 {
      return Result.Err { code: n }
    }
    return Result.Ok { value: n }
  }
}

fn payload(r: Result) -> i32 {
  match r {
    Ok  { value } => { return value }
    Err { code }  => { return code }
  }
}

fn main() {
  let ok = Result.from_status(42)
  let err = Result.from_status(-7)
  assert(payload(ok) == 42)
  assert(payload(err) == -7)
  print("enum type method pass\n")
}

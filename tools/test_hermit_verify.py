import dataclasses
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERMIT_PATH = ROOT / "hermit" / "hermit"


@dataclasses.dataclass
class ObligationResult:
    status: str
    message: str
    path: str
    line: int
    column: int
    counterexample: dict


@dataclasses.dataclass
class FunctionResult:
    name: str
    path: str
    line: int
    status: str
    obligations: list


def verify_file(
    input_file: str,
    check_overflow: bool = False,
    fn_filter: str | None = None,
    verify_all: bool = False,
    timeout_ms: int | None = None,
    dump_smt_dir: str | None = None,
) -> list[FunctionResult]:
    cmd = [str(HERMIT_PATH), "verify", "--json"]
    if check_overflow:
        cmd.append("--check-overflow")
    if fn_filter:
        cmd.extend(["--fn", fn_filter])
    if verify_all:
        cmd.append("--all")
    if timeout_ms is not None:
        cmd.extend(["--timeout", str(timeout_ms)])
    if dump_smt_dir:
        cmd.extend(["--dump-smt", dump_smt_dir])
    cmd.append(input_file)
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode not in (0, 1):
        raise RuntimeError(proc.stdout + proc.stderr)
    payload = json.loads(proc.stdout)
    out = []
    for item in payload:
        obs = [
            ObligationResult(
                status=o["status"],
                message=o["message"],
                path=o["path"],
                line=o["line"],
                column=o["column"],
                counterexample=o["counterexample"],
            )
            for o in item["obligations"]
        ]
        out.append(
            FunctionResult(
                name=item["name"],
                path=item["path"],
                line=item["line"],
                status=item["status"],
                obligations=obs,
            )
        )
    return out


class TestHermitVerify(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def _verify_source(self, src: str, **kwargs):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "test.hm"
            path.write_text(src, encoding="utf-8")
            return verify_file(str(path), **kwargs)

    def test_clamp_proved(self):
        results = self._verify_source("""
fn clamp(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo <= hi
  ensures r >= lo && r <= hi
{
  if x < lo {
    return lo;
  }
  if x > hi {
    return hi;
  }
  return x;
}
""")
        self.assertEqual(len(results), 1)
        self.assertEqual(results[0].status, "proved")
        self.assertEqual(len(results[0].obligations), 3)

    def test_clamp_buggy_counterexample(self):
        results = self._verify_source("""
fn clamp_bug(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo <= hi
  ensures r >= lo && r <= hi
{
  if x < lo {
    return lo;
  }
  return x;
}
""")
        self.assertEqual(results[0].status, "failed")
        failed = [o for o in results[0].obligations if o.status == "failed"]
        self.assertEqual(len(failed), 1)
        self.assertIn("postcondition", failed[0].message)
        ce = failed[0].counterexample
        self.assertIn("x", ce)
        self.assertIn("hi", ce)
        self.assertGreater(int(ce["x"]), int(ce["hi"]))

    def test_division_by_zero_and_precondition(self):
        ok = self._verify_source("""
fn safe_div(a: i32, b: i32) -> i32
  requires b != 0
{
  return a / b;
}

fn caller(x: i32) -> i32 {
  if x != 0 {
    return safe_div(100, x);
  }
  return 0;
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok))

        bad = self._verify_source("""
fn unsafe_div(a: i32, b: i32) -> i32 {
  return a / b;
}
""")
        self.assertEqual(bad[0].status, "failed")
        self.assertIn("division by zero", bad[0].obligations[0].message)
        self.assertEqual(bad[0].obligations[0].counterexample.get("b"), "0")

    def test_struct_invariant_and_old(self):
        ok = self._verify_source("""
struct Counter {
  value: i32,
  max: i32,

  invariant self.value >= 0;
  invariant self.value <= self.max;

  fn new(max: i32) -> c: Counter
    requires max >= 0
    ensures c.value == 0
    ensures c.max == max
  {
    return Counter { value: 0, max: max };
  }

  fn inc(self: Mut<Self>)
    requires self.value < self.max
    ensures self.value == old(self.value) + 1
    ensures self.max == old(self.max)
  {
    self.value = self.value + 1;
  }
}

fn use_counter() {
  var c = Counter.new(3);
  c.inc();
  c.inc();
  assert(c.value == 2);
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok))

        bad = self._verify_source("""
struct Counter {
  value: i32,
  max: i32,

  invariant self.value >= 0;
  invariant self.value <= self.max;

  fn inc_unchecked(self: Mut<Self>) {
    self.value = self.value + 1;
  }
}
""")
        self.assertEqual(bad[0].status, "failed")
        failed = [o for o in bad[0].obligations if o.status == "failed"]
        self.assertTrue(any("struct invariant" in o.message for o in failed))
        self.assertIn("self.value", failed[0].counterexample)
        self.assertIn("self.max", failed[0].counterexample)

    def test_while_loop_invariant_and_break_continue(self):
        ok = self._verify_source("""
fn count_up(n: i32) -> r: i32
  requires n >= 0
  ensures r == n
{
  var i: i32 = 0;
  while i < n
    invariant i >= 0
    invariant i <= n
  {
    i = i + 1;
    if i == n {
      break;
    }
    continue;
  }
  return i;
}
""")
        self.assertEqual(ok[0].status, "proved")

        bad = self._verify_source("""
fn bad_loop(n: i32) -> r: i32
  requires n >= 0
  ensures r == n
{
  var i: i32 = 0;
  while i < n {
    i = i + 1;
  }
  return i;
}
""")
        self.assertEqual(bad[0].status, "failed")

    def test_enum_match_verification(self):
        ok = self._verify_source("""
enum MaybePos {
  None,
  Pos { value: i32 },
}

fn unwrap_nonneg(m: MaybePos) -> r: i32
  ensures r >= 0
{
  match m {
    None => { return 0; }
    Pos { value } => {
      if value >= 0 {
        return value;
      }
      return 0;
    }
  }
}
""")
        self.assertEqual(ok[0].status, "proved")

    def test_prelude_and_std_all_proved(self):
        for rel in (
            "prelude/allocator.hm",
            "prelude/slice.hm",
            "std/alloc.hm",
            "std/vec.hm",
            "std/strconv.hm",
        ):
            res = verify_file(str(ROOT / rel))
            self.assertTrue(all(r.status == "proved" for r in res), (rel, res))

    def test_const_bitwise_and_with_borrow(self):
        ok = self._verify_source("""
import std.alloc;
import std.vec;

const LIMIT: i32 = 16;

fn mask_low(x: u32) -> r: u32
  ensures r <= 15
{
  return x & 15;
}

fn bounded(x: i32) -> r: i32
  requires x >= 0
  ensures r <= LIMIT
{
  if x > LIMIT {
    return LIMIT;
  }
  return x;
}

fn slice_from_vec(xs: Vec<i32, SystemAllocator>) -> n: usize
  ensures n == xs.len()
{
  var res: usize = 0;
  with r = &xs {
    let s = r.as_slice();
    if !s.is_empty() {
      let _ = s.get(0);
    }
    res = s.len();
  }
  let _ = Vec.free(xs);
  return res;
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok), ok)

    def test_vec_caller_proved_and_oob_rejected(self):
        ok = self._verify_source("""
import std.alloc;
import std.vec;

fn safe_sum(xs: Ref<Vec<i32, SystemAllocator>>) -> i32 {
  var total: i32 = 0;
  var i: usize = 0;
  while i < xs.len()
    invariant i <= xs.len()
  {
    total = total + xs.get(i);
    i = i + 1;
  }
  return total;
}

fn push_and_read() {
  var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new());
  if xs.push(42) {
    let v = xs.get(0);
    let _ = v;
    let popped = xs.pop();
    let _ = popped;
    assert(xs.is_empty());
  }
  Vec.free(xs);
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok), ok)

        bad = self._verify_source("""
import std.alloc;
import std.vec;

fn oob_read() {
  var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new());
  if xs.push(42) {
    let _ = xs.get(1);
  }
  Vec.free(xs);
}
""")
        self.assertEqual(bad[0].status, "failed")
        failed = [o for o in bad[0].obligations if o.status == "failed"]
        self.assertEqual(len(failed), 1)
        self.assertIn("precondition", failed[0].message)
        self.assertEqual(failed[0].counterexample.get("xs.len"), "1")

    def _statuses(self, src: str, **kwargs):
        return {r.name: r.status for r in self._verify_source(src, **kwargs)}

    def test_with_mut_borrow_writes_back(self):
        src = """
struct B { v: i32 }

fn f() -> r: i32
  ensures r == %d
{
  var b = B { v: 0 };
  with m = &!b {
    m.v = 5;
  }
  return b.v;
}
"""
        self.assertEqual(self._statuses(src % 0)["f"], "failed")
        self.assertEqual(self._statuses(src % 5)["f"], "proved")

    def test_with_mut_borrow_written_back_on_return_break_continue(self):
        prelude = """
struct B { v: i32 }

fn set(b: Mut<B>)
  ensures b.v == 5
{
  b.v = 5;
}
"""
        ret = prelude + """
fn g(b: Mut<B>)
  ensures b.v == %s
{
  with m = &!b {
    set(m);
    return;
  }
}
"""
        self.assertEqual(self._statuses(ret % "old(b.v)")["g"], "failed")
        self.assertEqual(self._statuses(ret % "5")["g"], "proved")

        brk = prelude + """
fn f() -> r: i32
  ensures r == %d
{
  var b = B { v: 0 };
  while true {
    with m = &!b {
      set(m);
      break;
    }
  }
  return b.v;
}
"""
        self.assertEqual(self._statuses(brk % 0)["f"], "failed")
        self.assertEqual(self._statuses(brk % 5)["f"], "proved")

        cont = self._verify_source("""
struct B { v: i32 }

fn f() {
  var b = B { v: 0 };
  var i = 0;
  while i < 1
    invariant b.v == 0
  {
    i = i + 1;
    with m = &!b {
      m.v = 5;
      continue;
    }
  }
}
""")
        failed = [o.message for o in cont[0].obligations if o.status == "failed"]
        self.assertEqual(len(failed), 1, cont)
        self.assertIn("preserved at continue", failed[0])

    def test_handler_havoced_when_break_leaves_with(self):
        res = self._statuses("""
effect Log {
  fn put(x: i32);
}

struct H {
  n: i32,

  fn put(self: Mut<Self>, x: i32)
    ensures self.n == x
  {
    self.n = x;
  }
}

fn f() -> r: i32
  ensures r == 0
{
  var h = H { n: 0 };
  while true
    invariant h.n == 0
  {
    with h as Log {
      Log.put(5);
      break;
    }
  }
  return h.n;
}
""")
        self.assertEqual(res["f"], "failed")

    def test_shadowed_binding_restored_on_exit(self):
        # The postcondition names the parameter, not the local that shadows it.
        res = self._statuses("""
struct P { x: i32 }

fn same(x: i32) -> r: i32
  ensures r == x
{
  let x = 5;
  return 5;
}

fn bump(p: P) -> r: i32
  ensures r == p.x
{
  var p = p;
  p.x = 7;
  return p.x;
}

fn bump_ok(p: P) -> r: i32
  ensures r == 7
{
  var p = p;
  p.x = 7;
  return p.x;
}

fn brk() -> r: i32
  ensures r == 5
{
  var x = 0;
  while true {
    let x = 5;
    break;
  }
  return x;
}

fn brk_ok() -> r: i32
  ensures r == 0
{
  var x = 0;
  while true {
    let x = 5;
    break;
  }
  return x;
}

fn cont(n: i32) {
  var x = 0;
  var i = 0;
  while i < n
    invariant x == 5
  {
    i = i + 1;
    let x = 5;
    continue;
  }
}
""")
        self.assertEqual(res["same"], "failed")
        self.assertEqual(res["bump"], "failed")
        self.assertEqual(res["bump_ok"], "proved")
        self.assertEqual(res["brk"], "failed")
        self.assertEqual(res["brk_ok"], "proved")
        self.assertEqual(res["cont"], "failed")

    def test_match_binding_does_not_leak(self):
        res = self._statuses("""
struct P { x: i32, y: i32 }
enum E { A { x: i32 }, B }

fn f(p: P) -> r: i32
  requires p.x == 7
  ensures r == 7
{
  let x = 1;
  match p {
    P { x, y } => { }
  }
  return x;
}

fn f_ok(p: P) -> r: i32
  requires p.x == 7
  ensures r == 1
{
  let x = 1;
  match p {
    P { x, y } => { }
  }
  return x;
}

fn g(e: E) -> r: i32
  ensures r == 1
{
  let x = 1;
  match e {
    A { x } => { }
    B => { }
  }
  return x;
}

fn h(e: E, x: i32) -> r: i32
  ensures r == x
{
  match e {
    A { x } => { return x; }
    B => { return x; }
  }
}
""")
        self.assertEqual(res["f"], "failed")
        self.assertEqual(res["f_ok"], "proved")
        self.assertEqual(res["g"], "proved")
        self.assertEqual(res["h"], "failed")

    def test_loop_condition_side_effects(self):
        src = """
struct Cnt { n: i32 }

fn bump(c: Mut<Cnt>) -> r: i32
  requires c.n < 100
  ensures c.n == old(c.n) + 1
  ensures r == c.n
{
  c.n = c.n + 1;
  return c.n;
}

fn f() -> r: i32
  ensures r == %d
{
  var c = Cnt { n: 0 };
  while bump(&!c) < 3
    invariant c.n >= 0 && c.n < 3
  {
  }
  return c.n;
}
"""
        self.assertEqual(self._statuses(src % 12345)["f"], "failed")
        self.assertEqual(self._statuses(src % 0)["f"], "failed")
        self.assertEqual(self._statuses(src % 3)["f"], "proved")

    def test_mut_call_in_pointer_method_argument(self):
        src = """
import unsafe;

struct Cnt { n: i32 }

fn bump(c: Mut<Cnt>) -> r: i32
  ensures c.n == 7
  ensures r == 1
{
  c.n = 7;
  return 1;
}

fn f(p: Ptr<i32>) -> r: i32
  ensures r == %d
{
  var c = Cnt { n: 0 };
  unsafe p.write(0, bump(&!c));
  return c.n;
}
"""
        self.assertEqual(self._statuses(src % 0)["f"], "failed")
        self.assertEqual(self._statuses(src % 7)["f"], "proved")

    def test_arithmetic_wraps(self):
        res = self._statuses("""
fn inc(x: i32) -> r: i32
  ensures r > x
{
  return x + 1;
}

fn inc_ok(x: i32) -> r: i32
  requires x < 2147483647
  ensures r > x
{
  return x + 1;
}

fn inc_max() -> r: i32
  ensures r == -2147483647 - 1
{
  let x: i32 = 2147483647;
  return x + 1;
}

fn add_u8(x: u8, y: u8) -> r: u8
  ensures r >= x
{
  return x + y;
}

fn add_u8_wrapped() -> r: u8
  ensures r == 44
{
  let x: u8 = 200;
  let y: u8 = 100;
  return x + y;
}

fn mul(x: u32) -> r: u32
  ensures r >= x
{
  return x * 3;
}

fn mul_wrapped() -> r: u32
  ensures r == 1410065408
{
  let x: u32 = 100000;
  return x * x;
}

fn sub_min(x: i32) -> r: i32
  ensures r < x
{
  return x - 1;
}

fn neg_unsigned(x: u32) -> r: bool
  ensures r == false
{
  return -x > 0;
}

fn neg_min() -> r: i32
  ensures r == -2147483647 - 1
{
  let x: i32 = -2147483647 - 1;
  return -x;
}

fn div_min() -> r: i32
  ensures r == -2147483647 - 1
{
  let x: i32 = -2147483647 - 1;
  let y: i32 = -1;
  return x / y;
}

fn div_pos(x: i32, y: i32) -> r: i32
  requires y == -1
  requires x < -10
  ensures r > 10
{
  return x / y;
}

fn mod_min() -> r: i32
  ensures r == 0
{
  let x: i32 = -2147483647 - 1;
  let y: i32 = -1;
  return x % y;
}
""")
        self.assertEqual(res, {
            "inc": "failed",
            "inc_ok": "proved",
            "inc_max": "proved",
            "add_u8": "failed",
            "add_u8_wrapped": "proved",
            "mul": "failed",
            "mul_wrapped": "proved",
            "sub_min": "failed",
            "neg_unsigned": "failed",
            "neg_min": "proved",
            "div_min": "proved",
            "div_pos": "failed",
            "mod_min": "proved",
        })

    def test_check_overflow_still_rejects_wrapping(self):
        src = """
fn inc(x: i32) -> r: i32 {
  return x + 1;
}

fn div(x: i32, y: i32) -> r: i32
  requires y != 0
{
  return x / y;
}
"""
        self.assertEqual(self._statuses(src), {"inc": "proved", "div": "proved"})
        self.assertEqual(
            self._statuses(src, check_overflow=True), {"inc": "failed", "div": "failed"}
        )

    def test_shift_count_not_truncated_to_operand_width(self):
        res = self._statuses("""
fn shl_wide(x: u8, n: u64) -> r: u8
  requires n == 256
  ensures r == x
{
  return x << n;
}

fn shl_wide_ok(x: u8, n: u64) -> r: u8
  requires n >= 8
  ensures r == 0
{
  return x << n;
}

fn shr_neg_count(x: i32, n: i64) -> r: i32
  requires n < 0 || n >= 32
  ensures (x < 0 && r == -1) || (x >= 0 && r == 0)
{
  return x >> n;
}

fn shr_unsigned(x: u16, n: i8) -> r: u16
  requires n < 0
  ensures r == 0
{
  return x >> n;
}

fn shl_in_range(x: u8) -> r: u8
  requires x < 64
  ensures r == x * 4
{
  return x << 2;
}
""")
        self.assertEqual(res, {
            "shl_wide": "failed",
            "shl_wide_ok": "proved",
            "shr_neg_count": "proved",
            "shr_unsigned": "proved",
            "shl_in_range": "proved",
        })

    def test_equality_calls_user_defined_eq(self):
        res = self._statuses("""
struct Never : Eq {
  x: i32,

  fn eq(self: Ref<Self>, other: Ref<Never>) -> bool {
    return false;
  }
}

struct Wrap : Eq { n: Never }

struct Plain : Eq { x: i32, b: bool }

enum Color : Eq { Red, Green }

fn user_eq(a: Never) -> r: bool
  ensures r == true
{
  return a == a;
}

fn user_eq_ok(a: Never) -> r: bool
  ensures r == true
{
  return a != a;
}

fn derived_over_user_eq(a: Wrap) -> r: bool
  ensures r == true
{
  return a == a;
}

fn derived(a: Plain, c: Color) -> r: bool
  ensures r == true
{
  return a == a && c == c && a.eq(&a);
}

fn generic<T: Eq>(a: Ref<T>) -> r: bool
  ensures r == true
{
  return a == a;
}
""")
        self.assertEqual(res, {
            "Never.eq": "proved",
            "user_eq": "failed",
            "user_eq_ok": "proved",
            "derived_over_user_eq": "failed",
            "derived": "proved",
            "generic": "failed",
        })

    def test_call_in_contract_does_not_assume_unchecked_postcondition(self):
        res = self._statuses("""
fn pos(x: i32) -> r: i32
  requires x > 0
  ensures r > 0
{
  return x;
}

fn half(x: i32) -> r: i32
  requires x >= 0
  ensures r >= 0
  ensures r <= x
{
  var y = x;
  y = y / 2;
  return y;
}

fn in_ensures() -> r: i32
  ensures pos(r) > 0
  ensures r == 1000
{
  return -5;
}

fn in_loop_invariant() -> r: i32
  ensures r == 7
{
  var i = -5;
  while i < 0
    invariant pos(i) > 0
  {
    i = i + 1;
  }
  return i;
}

fn precondition_holds(x: i32) -> r: i32
  requires x >= 0
  ensures half(x) >= 0
  ensures r <= x
{
  return half(x);
}

fn precondition_unknown(x: i32) -> r: i32
  ensures half(x) >= 0
{
  return 0;
}
""")
        self.assertEqual(res, {
            "pos": "proved",
            "half": "proved",
            "in_ensures": "failed",
            "in_loop_invariant": "failed",
            "precondition_holds": "proved",
            "precondition_unknown": "failed",
        })

    def test_struct_invariant_checked_on_field_write(self):
        res = self._verify_source("""
struct Counter {
  value: i32,
  other: i32,
  invariant self.value >= 0;

  fn get(self: Ref<Self>) -> r: i32
    ensures r >= 0
  {
    return self.value;
  }

  fn broken_during_call(self: Mut<Self>) -> r: i32
    ensures r >= 0
  {
    self.value = -1;
    let g = self.get();
    self.value = 0;
    return g;
  }

  fn set_other(self: Mut<Self>, x: i32)
    ensures self.value == old(self.value)
  {
    self.other = x;
  }

  fn set_value(self: Mut<Self>, x: i32)
    requires x >= 0
  {
    self.value = x;
  }
}

struct Outer {
  c: Counter,
  limit: i32,
  invariant self.c.value <= self.limit;
}

fn from_outside() -> r: i32
  ensures r >= 0
{
  var c = Counter { value: 0, other: 0 };
  c.value = -1;
  return c.get();
}

fn returned_broken() -> Counter {
  var c = Counter { value: 0, other: 0 };
  c.value = -1;
  return c;
}

fn through_param(c: Mut<Counter>) {
  c.value = -5;
}

fn through_borrow(c: Mut<Counter>) {
  with m = &!c.value {
    m = -5;
  }
}

fn nested_ok(o: Mut<Outer>)
  requires o.limit >= 3
{
  o.c.value = 3;
}

fn nested_inner(o: Mut<Outer>) {
  o.c.value = -1;
}

fn nested_outer(o: Mut<Outer>)
  requires o.limit == 3
{
  o.c.value = 4;
}

fn nested_call(o: Mut<Outer>) {
  o.c.set_value(1000);
}

fn nested_call_ok(o: Mut<Outer>) {
  o.c.set_other(1000);
}
""")
        statuses = {r.name: r.status for r in res}
        self.assertEqual(statuses, {
            "Counter.get": "proved",
            "Counter.broken_during_call": "failed",
            "Counter.set_other": "proved",
            "Counter.set_value": "proved",
            "from_outside": "failed",
            "returned_broken": "failed",
            "through_param": "failed",
            "through_borrow": "failed",
            "nested_ok": "proved",
            "nested_inner": "failed",
            "nested_outer": "failed",
            "nested_call": "failed",
            "nested_call_ok": "proved",
        })
        by_name = {r.name: r for r in res}
        failed = [o.message for o in by_name["from_outside"].obligations if o.status == "failed"]
        self.assertEqual(len(failed), 1)
        self.assertIn("after writing to `c`", failed[0])

    def test_interface_implementation_checked_against_interface_contract(self):
        res = self._statuses("""
interface Bounded {
  fn limit(self: Ref<Self>, floor: i32) -> n: i32
    requires floor >= 0
    ensures n >= floor;
}

struct Good {
  n: i32,

  fn limit(self: Ref<Self>, lo: i32) -> r: i32
    ensures r >= lo
  {
    if self.n < lo {
      return lo;
    }
    return self.n;
  }
}

struct WeakEnsures {
  fn limit(self: Ref<Self>, lo: i32) -> r: i32 {
    return -1;
  }
}

struct StrongRequires {
  fn limit(self: Ref<Self>, lo: i32) -> r: i32
    requires lo > 0
    ensures r >= lo
  {
    assert(lo > 0);
    return lo;
  }
}

struct Unrelated {
  fn limit(self: Ref<Self>) -> r: i32 {
    return -1;
  }
}

fn read_bound<T: Bounded>(b: Ref<T>) -> r: i32
  ensures r >= 0
{
  return b.limit(0);
}
""")
        self.assertEqual(res, {
            "read_bound": "proved",
            "Good.limit": "proved",
            "Good.limit as Bounded.limit": "proved",
            "WeakEnsures.limit": "proved",
            "WeakEnsures.limit as Bounded.limit": "failed",
            "StrongRequires.limit": "proved",
            "StrongRequires.limit as Bounded.limit": "failed",
            "Unrelated.limit": "proved",
        })

    def test_effect_handler_checked_against_operation_contract(self):
        res = self._statuses("""
effect Store {
  fn get(idx: i32) -> v: i32
    requires idx >= 0
    ensures v >= 0;
}

struct Good {
  n: i32,
  invariant self.n >= 0;

  fn get(self: Ref<Self>, i: i32) -> r: i32 {
    return self.n;
  }
}

struct Bad {
  fn get(self: Ref<Self>, idx: i32) -> v: i32 {
    return -1;
  }
}

fn query() uses Store -> r: i32
  ensures r >= 0
{
  return Store.get(0);
}
""")
        self.assertEqual(res, {
            "query": "proved",
            "Good.get": "proved",
            "Good.get as Store.get": "proved",
            "Bad.get": "proved",
            "Bad.get as Store.get": "failed",
        })

    def test_allocator_implementations_checked_against_interface(self):
        res = self._statuses("""
import std.alloc;

struct BadAlloc {
  inner: SystemAllocator,

  fn resize(self: Mut<Self>, mem: Mut<Memory>, new_size: usize, align: usize) -> bool {
    return true;
  }

  fn free(self: Mut<Self>, mem: Memory) {
    self.inner.free(mem);
  }
}
""")
        self.assertEqual(res["BadAlloc.resize as Allocator.resize"], "failed")
        self.assertEqual(res["SystemAllocator.resize as Allocator.resize"], "proved")

    def test_function_reading_through_pointer_is_not_pure(self):
        res = self._statuses("""
import unsafe;

interface Reader {
  fn read(self: Ref<Self>) -> i32;
}

fn get(p: Ptr<i32>) -> i32 {
  let v = unsafe p.read(0);
  return v;
}

fn twice(x: i32) -> i32 {
  let y = x;
  return y;
}

fn reread(p: Ptr<i32>) -> r: bool
  ensures r == true
{
  let a = get(p);
  unsafe p.write(0, a + 1);
  let b = get(p);
  return a == b;
}

fn reread_generic<T: Reader>(x: Ref<T>) -> r: bool
  ensures r == true
{
  return x.read() == x.read();
}

fn pure_call(x: i32) -> r: bool
  ensures r == true
{
  return twice(x) == twice(x);
}
""")
        self.assertEqual(res["reread"], "failed")
        self.assertEqual(res["reread_generic"], "failed")
        self.assertEqual(res["pure_call"], "proved")

    def test_cli_json_and_dump_smt(self):
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "prog.hm"
            smt_dir = Path(td) / "smt"
            src.write_text("""
fn abs_val(x: i32) -> r: i32
  requires x > -2147483647
  ensures r >= 0
{
  if x < 0 {
    return -x;
  }
  return x;
}
""", encoding="utf-8")
            proc = subprocess.run(
                [str(HERMIT_PATH), "verify", "--json", "--dump-smt", str(smt_dir), str(src)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            data = json.loads(proc.stdout)
            self.assertEqual(len(data), 1)
            self.assertEqual(data[0]["status"], "proved")
            self.assertTrue((smt_dir / "abs_val.smt2").is_file())

    def test_repeated_field_method_mutations_stay_compact(self):
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "prog.hm"
            smt_dir = Path(td) / "smt"
            src.write_text("""
struct Acc {
  n: i32,

  fn bump(self: Mut<Self>)
    ensures self.n == old(self.n) + 1
  {
    self.n = self.n + 1;
  }
}

struct Wide {
  a: Acc,
  f1: i32,
  f2: i32,
  f3: i32,
  f4: i32,
  f5: i32,
  f6: i32,
  f7: i32,
  f8: i32,
  f9: i32,
}

fn bump_ten(w: Mut<Wide>, c: bool)
  requires w.a.n >= 0 && w.a.n < 100
  ensures w.a.n == old(w.a.n) + 10
{
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  w.a.bump();
  if c { w.f1 = 1; }
  if c { w.f2 = 2; }
  if c { w.f3 = 3; }
  if c { w.f4 = 4; }
  if c { w.f5 = 5; }
}
""", encoding="utf-8")
            proc = subprocess.run(
                [str(HERMIT_PATH), "verify", "--json", "--dump-smt", str(smt_dir), str(src)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            data = {item["name"]: item["status"] for item in json.loads(proc.stdout)}
            self.assertEqual(data["bump_ten"], "proved")
            smt_size = (smt_dir / "bump_ten.smt2").stat().st_size
            self.assertLess(smt_size, 65536)

    def test_string_literal_typed_as_slice(self):
        res = self._statuses("""
fn check_str(arg: Slice<u8, Static>) -> r: bool
  ensures r == true
{
  let empty: Slice<u8, Static> = "";
  let hi: Slice<u8, Static> = "hello";
  if slice_eq(arg, "-o") {
    return hi.len() == 5 && empty.len() == 0;
  }
  if arg.len() > 0 && arg.get(0) == '-' {
    return hi.len() == 5;
  }
  return hi.len() == 5;
}
""")
        self.assertEqual(res["check_str"], "proved")

    def test_cli_text_output_and_errors(self):
        with tempfile.TemporaryDirectory() as td:
            ok_file = Path(td) / "ok.hm"
            bad_file = Path(td) / "bad.hm"
            ok_file.write_text("fn id(x: i32) -> r: i32 ensures r == x { return x; }\n", encoding="utf-8")
            bad_file.write_text("fn bad(a: i32, b: i32) -> i32 { return a / b; }\n", encoding="utf-8")

            p_ok = subprocess.run(
                [str(HERMIT_PATH), "verify", str(ok_file)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(p_ok.returncode, 0, p_ok.stdout + p_ok.stderr)
            self.assertIn("OK   ", p_ok.stdout)
            self.assertIn("1 contract proved", p_ok.stdout)

            p_bad = subprocess.run(
                [str(HERMIT_PATH), "verify", str(ok_file), str(bad_file)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(p_bad.returncode, 1, p_bad.stdout + p_bad.stderr)
            self.assertIn(f"ok   {ok_file}", p_bad.stdout)
            self.assertIn(f"FAIL {bad_file}", p_bad.stdout)
            self.assertIn("cannot prove possible division by zero", p_bad.stdout)
            self.assertIn("b = 0", p_bad.stdout)
            self.assertIn("FAIL 1 contract failed, 1 contract proved", p_bad.stdout)

            p_noz3 = subprocess.run(
                [str(HERMIT_PATH), "verify", "--z3", "hermit_nonexistent_z3_xyz", str(ok_file)],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(p_noz3.returncode, 2, p_noz3.stdout + p_noz3.stderr)

    def test_match_expression_verification(self):
        res = self._statuses("""
enum Os : Free + Eq {
  Darwin,
  Linux,
  Other,
}

enum Maybe {
  Some { v: i32 },
  None,
}

struct Pair {
  a: i32,
  b: i32,
}

fn is_darwin(os: Os) -> r: bool
  ensures r == (os == Os.Darwin)
{
  let darwin = match os { Darwin => true, _ => false };
  return darwin;
}

fn unwrap_nonneg(m: Maybe) -> r: i32
  ensures r >= 0
{
  return match m {
    Some { v } => {
      if v < 0 {
        return 0;
      }
      v;
    }
    None => 0,
  };
}

fn pair_sum(p: Pair) -> r: i32
  requires p.a >= 0 && p.b >= 0 && p.a <= 100 && p.b <= 100
  ensures r == p.a + p.b
{
  return match p { Pair { a, b } => a + b };
}

fn wrong_darwin(os: Os) -> r: bool
  ensures r == true
{
  return match os { Darwin => true, _ => false };
}
""")
        self.assertEqual(res["is_darwin"], "proved")
        self.assertEqual(res["unwrap_nonneg"], "proved")
        self.assertEqual(res["pair_sum"], "proved")
        self.assertEqual(res["wrong_darwin"], "failed")


class TestHermitCliVerifyPbt(unittest.TestCase):
    HC_PATH = ROOT / "hc" / "hc"

    @classmethod
    def setUpClass(cls):
        if not cls.HC_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def test_span_spec_proved_and_tested(self):
        span_path = str(ROOT / "hermit" / "compiler" / "span.hm")
        proc = subprocess.run(
            [str(HERMIT_PATH), "verify", "--seed", "42", span_path],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("OK   ", proc.stdout)
        self.assertIn("contracts proved", proc.stdout)
        self.assertIn("3 props proved, 3 props tested (x200, seed 42)", proc.stdout)
        # Default output stays quiet on individual passing properties.
        self.assertNotIn("Span.merge_contains_both", proc.stdout)
        self.assertNotIn("source_location_one_based", proc.stdout)

        # Verbose mode prints every property with its explicit status.
        proc_v = subprocess.run(
            [str(HERMIT_PATH), "verify", "-v", "--seed", "42", span_path],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc_v.returncode, 0, proc_v.stdout + proc_v.stderr)
        self.assertIn("proved     Span.merge_contains_both", proc_v.stdout)
        self.assertIn("proved     Span.merge_commutative", proc_v.stdout)
        self.assertIn("proved     Span.merge_idempotent", proc_v.stdout)
        self.assertIn("tested     source_location_one_based (x200)", proc_v.stdout)
        self.assertIn("tested     source_location_monotonic (x200)", proc_v.stdout)
        self.assertIn("tested     source_location_counts_newlines (x200)", proc_v.stdout)
        self.assertNotIn("proved     source_location_one_based", proc_v.stdout)

    def test_interner_spec_pbt(self):
        interner_path = str(ROOT / "hermit" / "compiler" / "interner.hm")
        proc = subprocess.run(
            [str(HERMIT_PATH), "verify", "-v", "--seed", "42", interner_path],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("tested     Interner.intern_idempotent (x200)", proc.stdout)
        self.assertIn("tested     Interner.distinct_strings_distinct_ids (x200)", proc.stdout)
        self.assertIn("tested     Interner.intern_get_roundtrip (x200)", proc.stdout)
        self.assertIn("tested     Interner.rehash_preserves_lookup (x200)", proc.stdout)
        self.assertIn("4 props tested (x200, seed 42)", proc.stdout)

    def test_shrink_seed_replay_and_unchecked(self):
        with tempfile.TemporaryDirectory() as td:
            impl = Path(td) / "demo.hm"
            spec = Path(td) / "demo_spec.hm"
            impl.write_text("""
fn buggy_add(a: i32, b: i32) -> i32 {
  if a > 5 && b > 5 {
    return a + b + 1;
  }
  return a + b;
}
""", encoding="utf-8")
            spec.write_text("""
prop buggy_add_matches_plus(a: i32, b: i32)
  requires a >= 0 && a <= 100 && b >= 0 && b <= 100
{
  assert(buggy_add(a, b) == a + b);
}
""", encoding="utf-8")

            proc1 = subprocess.run(
                [str(HERMIT_PATH), "verify", "--no-z3", "--seed", "12345", str(impl)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc1.returncode, 1, proc1.stdout + proc1.stderr)
            self.assertIn(f"FAIL {impl}", proc1.stdout)
            self.assertIn("prop buggy_add_matches_plus (run ", proc1.stdout)
            self.assertIn("a = 6", proc1.stdout)
            self.assertIn("b = 6", proc1.stdout)
            self.assertIn(
                f"replay: hermit verify --prop buggy_add_matches_plus --seed 12345 {impl}",
                proc1.stdout,
            )
            self.assertIn("FAIL 1 prop failed", proc1.stdout)

            # Replaying the exact same seed produces identical output.
            proc2 = subprocess.run(
                [str(HERMIT_PATH), "verify", "--no-z3", "--seed", "12345", str(impl)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc1.stdout, proc2.stdout)

            # Impossible precondition -> unchecked (never proved or tested).
            spec.write_text("""
prop impossible_precond(x: i32)
  requires x > 10 && x < 5
{
  assert(x == x);
}
""", encoding="utf-8")
            proc3 = subprocess.run(
                [str(HERMIT_PATH), "verify", "--no-z3", "--seed", "7", str(impl)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc3.returncode, 1, proc3.stdout + proc3.stderr)
            self.assertIn("unchecked  impossible_precond", proc3.stdout)
            self.assertIn("FAIL 1 prop unchecked", proc3.stdout)
            self.assertNotIn("proved", proc3.stdout)
            self.assertNotIn("tested", proc3.stdout)

    def test_normal_build_erases_specs(self):
        # 1. Building `hermit` itself never includes any `*_spec.hm` props or PBT runtime decls.
        proc = subprocess.run(
            [str(HERMIT_PATH), "build", "--emit-llvm", str(ROOT / "hermit" / "main.hm")],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn("rehash_preserves_lookup", proc.stdout)
        self.assertNotIn("merge_contains_both", proc.stdout)
        self.assertFalse(
            any(line.startswith("declare ") and "hermit_pbt_" in line for line in proc.stdout.splitlines())
        )

        # 2. Building a user module with a sibling `_spec.hm` emits zero spec/prop/PBT code in
        #    both `hermit build --emit-llvm` and `hc -E`.
        with tempfile.TemporaryDirectory() as td:
            impl = Path(td) / "app.hm"
            spec = Path(td) / "app_spec.hm"
            impl.write_text("""
fn double(x: i32) -> i32 {
  return x + x;
}
fn main() {
  assert(double(21) == 42);
}
""", encoding="utf-8")
            spec.write_text("""
prop double_even(x: i32) {
  assert(double(x) % 2 == 0);
}
""", encoding="utf-8")
            ll = subprocess.run(
                [str(HERMIT_PATH), "build", "--emit-llvm", str(impl)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(ll.returncode, 0, ll.stderr)
            self.assertNotIn("double_even", ll.stdout)
            self.assertNotIn("hermit_pbt_", ll.stdout)

            c_out = subprocess.run(
                [str(self.HC_PATH), "-E", str(impl)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(c_out.returncode, 0, c_out.stderr)
            self.assertNotIn("double_even", c_out.stdout)
            self.assertNotIn("hermit_pbt_", c_out.stdout)

    def test_verify_compiler_submodules(self):
        # Verify submodules that use root-relative imports (`import compiler.*;`)
        # and imported struct invariants (e.g. `Span` in `diag_spec.hm`, `ast_spec.hm`).
        for rel, expected in [
            ("hermit/compiler/buffer.hm", "tested     ByteBuffer.push_decimal_roundtrip"),
            ("hermit/compiler/diag.hm", "tested     DiagBag.format_all_preserves_path_severity_and_msg"),
            ("hermit/compiler/ast.hm", "proved     ExprId.valid_iff_not_invalid"),
            ("hermit/compiler/lexer.hm", "tested     lex_and_decode_string_roundtrip"),
            ("hermit/compiler/parser.hm", "tested     parse_token_soup_never_crashes"),
            ("hermit/compiler/llvm.hm", "tested     fold_signed_div_identity"),
        ]:
            proc = subprocess.run(
                [str(HERMIT_PATH), "verify", "-v", "--seed", "42", "--runs", "50", str(ROOT / rel)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, f"{rel}:\n{proc.stdout}\n{proc.stderr}")
            self.assertIn(expected, proc.stdout, f"{rel}:\n{proc.stdout}")

    def test_verify_directory_and_all(self):
        # 1. Passing a directory recursively discovers modules and checks both
        #    contracts and companion `*_spec.hm` files.
        with tempfile.TemporaryDirectory() as td:
            sub = Path(td) / "sub"
            sub.mkdir()
            (Path(td) / "math.hm").write_text(
                "fn inc(x: i32) -> r: i32 requires x < 100 ensures r == x + 1 { return x + 1; }\n",
                encoding="utf-8",
            )
            (Path(td) / "math_spec.hm").write_text(
                "prop inc_gt(x: i32) requires x < 100 { assert(inc(x) > x); }\n",
                encoding="utf-8",
            )
            (sub / "util.hm").write_text(
                "fn count_a<R: Region>(s: Slice<u8, R>) -> usize {\n"
                "  var n: usize = 0;\n"
                "  var i: usize = 0;\n"
                "  while i < s.len() invariant i <= s.len() {\n"
                "    if s.get(i) == 'a' { n = n + 1; }\n"
                "    i = i + 1;\n"
                "  }\n"
                "  return n;\n"
                "}\n",
                encoding="utf-8",
            )
            (sub / "util_spec.hm").write_text(
                "prop count_a_bounded(s: Slice<u8>) { assert(count_a(s) <= s.len()); }\n",
                encoding="utf-8",
            )
            p_dir = subprocess.run(
                [str(HERMIT_PATH), "verify", "--seed", "42", "--runs", "50", td],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(p_dir.returncode, 0, p_dir.stdout + p_dir.stderr)
            self.assertIn(f"ok   {Path(td) / 'math.hm'}", p_dir.stdout)
            self.assertIn(f"ok   {sub / 'util.hm'}", p_dir.stdout)
            self.assertIn("OK   2 modules,", p_dir.stdout)
            self.assertIn("1 prop proved, 1 prop tested (x50, seed 42)", p_dir.stdout)
            for line in p_dir.stdout.splitlines()[-2:]:
                self.assertLessEqual(len(line), 80, line)

        # 2. `hermit verify --all hermit/main.hm` checks both contracts and all
        #    imported modules' companion specs in one pass.
        p_all = subprocess.run(
            [str(HERMIT_PATH), "verify", "-v", "--all", "--seed", "42", "--runs", "20", str(ROOT / "hermit" / "main.hm")],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(p_all.returncode, 0, p_all.stdout + p_all.stderr)
        self.assertIn("proved     Span.merge_commutative", p_all.stdout)
        self.assertIn("proved     ExprId.valid_iff_not_invalid", p_all.stdout)
        self.assertIn("tested     Interner.rehash_preserves_lookup (x20)", p_all.stdout)
        self.assertIn("contracts proved", p_all.stdout)

    def test_pbt_runner_respects_tmpdir_and_concurrency(self):
        with tempfile.TemporaryDirectory() as td:
            src_dir = Path(td) / "src"
            tmp_dir = Path(td) / "tmp"
            src_dir.mkdir()
            tmp_dir.mkdir()
            impl = src_dir / "mod.hm"
            spec = src_dir / "mod_spec.hm"
            impl.write_text(
                "fn add_one(x: i32) -> i32 { return x + 1; }\n",
                encoding="utf-8",
            )
            spec.write_text(
                "prop add_one_gt(x: i32) requires x < 1000000 { assert(add_one(x) > x); }\n",
                encoding="utf-8",
            )

            env = dict(os.environ)
            env["TMPDIR"] = str(tmp_dir)
            cmd = [str(HERMIT_PATH), "verify", "--no-z3", "--seed", "42", "--runs", "50", str(impl)]

            procs = [
                subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
                for _ in range(4)
            ]
            for idx, proc in enumerate(procs):
                stdout, stderr = proc.communicate(timeout=60)
                self.assertEqual(proc.returncode, 0, f"worker {idx} failed:\n{stdout}\n{stderr}")
                self.assertIn("1 prop tested (x50, seed 42)", stdout)

            leftovers = list(tmp_dir.iterdir())
            self.assertEqual(leftovers, [], f"leftover temp files in TMPDIR: {leftovers}")

            # Verify TMPDIR is actually used by pointing it to a nonexistent directory.
            bad_env = dict(os.environ)
            bad_env["TMPDIR"] = str(Path(td) / "does_not_exist")
            bad = subprocess.run(cmd, capture_output=True, text=True, env=bad_env, check=False)
            self.assertEqual(bad.returncode, 1, bad.stdout + bad.stderr)
            self.assertIn("failed to create temporary PBT runner file", bad.stdout)


if __name__ == "__main__":
    unittest.main()

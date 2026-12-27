import importlib.machinery
import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFY_PATH = ROOT / "tools" / "hermit-verify"
HC_PATH = ROOT / "hc" / "hc"


def load_verify_module():
    loader = importlib.machinery.SourceFileLoader("hermit_verify", str(VERIFY_PATH))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    assert spec is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    loader.exec_module(mod)
    return mod


hv = load_verify_module()


class TestHermitVerify(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HC_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)

    def _verify_source(self, src: str, **kwargs):
        with tempfile.TemporaryDirectory() as td:
            path = Path(td) / "test.hm"
            path.write_text(src, encoding="utf-8")
            return hv.verify_file(str(path), hc_path=str(HC_PATH), **kwargs)

    def test_clamp_proved(self):
        results = self._verify_source("""
fn clamp(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo <= hi
  ensures r >= lo && r <= hi
{
  if x < lo {
    return lo
  }
  if x > hi {
    return hi
  }
  return x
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
    return lo
  }
  return x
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
  return a / b
}

fn caller(x: i32) -> i32 {
  if x != 0 {
    return safe_div(100, x)
  }
  return 0
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok))

        bad = self._verify_source("""
fn unsafe_div(a: i32, b: i32) -> i32 {
  return a / b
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

  invariant self.value >= 0
  invariant self.value <= self.max

  fn new(max: i32) -> c: Counter
    requires max >= 0
    ensures c.value == 0
    ensures c.max == max
  {
    return Counter { value: 0, max: max }
  }

  fn inc(&!self)
    requires self.value < self.max
    ensures self.value == old(self.value) + 1
    ensures self.max == old(self.max)
  {
    self.value = self.value + 1
  }
}

fn use_counter() {
  var c = Counter.new(3)
  c.inc()
  c.inc()
  assert(c.value == 2)
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok))

        bad = self._verify_source("""
struct Counter {
  value: i32,
  max: i32,

  invariant self.value >= 0
  invariant self.value <= self.max

  fn inc_unchecked(&!self) {
    self.value = self.value + 1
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
  var i: i32 = 0
  while i < n
    invariant i >= 0
    invariant i <= n
  {
    i = i + 1
    if i == n {
      break
    }
    continue
  }
  return i
}
""")
        self.assertEqual(ok[0].status, "proved")

        bad = self._verify_source("""
fn bad_loop(n: i32) -> r: i32
  requires n >= 0
  ensures r == n
{
  var i: i32 = 0
  while i < n {
    i = i + 1
  }
  return i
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
    None => { return 0 }
    Pos { value } => {
      if value >= 0 {
        return value
      }
      return 0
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
        ):
            res = hv.verify_file(str(ROOT / rel), hc_path=str(HC_PATH))
            self.assertTrue(all(r.status == "proved" for r in res), (rel, res))

    def test_const_bitwise_and_with_borrow(self):
        ok = self._verify_source("""
import std.alloc
import std.vec

const LIMIT: i32 = 16

fn mask_low(x: u32) -> r: u32
  ensures r <= 15
{
  return x & 15
}

fn bounded(x: i32) -> r: i32
  requires x >= 0
  ensures r <= LIMIT
{
  if x > LIMIT {
    return LIMIT
  }
  return x
}

fn slice_from_vec(xs: Vec<i32, SystemAllocator>) -> n: usize
  ensures n == xs.len()
{
  var res: usize = 0
  with r = &xs {
    let s = r.as_slice()
    if !s.is_empty() {
      let _ = s.get(0)
    }
    res = s.len()
  }
  let _ = Vec.free(xs)
  return res
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok), ok)

    def test_vec_caller_proved_and_oob_rejected(self):
        ok = self._verify_source("""
import std.alloc
import std.vec

fn safe_sum(xs: &Vec<i32, SystemAllocator>) -> i32 {
  var total: i32 = 0
  var i: usize = 0
  while i < xs.len()
    invariant i <= xs.len()
  {
    total = total + xs.get(i)
    i = i + 1
  }
  return total
}

fn push_and_read() {
  var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new())
  if xs.push(42) {
    let v = xs.get(0)
    let _ = v
    let popped = xs.pop()
    let _ = popped
    assert(xs.is_empty())
  }
  Vec.free(xs)
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok), ok)

    def test_string_literal_slice(self):
        ok = self._verify_source("""
struct Named {
  tag: i32,
  label: Slice<u8, Static>,
}

fn make_named(t: i32) -> n: Named
  ensures n.tag == t
  ensures n.label.len() == 5
{
  return Named { tag: t, label: "hello" }
}

fn non_empty_fallback(s: Slice<u8, Static>) -> out: Slice<u8, Static>
  ensures out.len() >= 1
{
  if s.len() > 0 {
    return s
  }
  return "."
}
""")
        self.assertTrue(all(r.status == "proved" for r in ok), ok)

    def test_process_exit_diverges_and_contracted_filter(self):
        ok = self._verify_source("""
fn require_ok(ok: bool) uses Process
  ensures ok
{
  if !ok {
    Process.exit(1)
  }
}

fn uncontracted_skip(x: i32) -> i32 {
  assert(x > 0)
  return x
}
""", contracted_only=True)
        self.assertEqual([r.name for r in ok], ["require_ok"])
        self.assertEqual(ok[0].status, "proved")

    def test_many_sequential_branches_stay_fast(self):
        branches = "\n".join(
            f"  if x == {i} {{ acc = acc + 1 }}" for i in range(25)
        )
        ok = self._verify_source(f"""
fn count_matches(x: i32) -> r: i32
  ensures r >= 0
{{
  var acc: i32 = 0
{branches}
  return acc
}}
""")
        self.assertEqual(ok[0].status, "proved")

        bad = self._verify_source("""
import std.alloc
import std.vec

fn oob_read() {
  var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new())
  if xs.push(42) {
    let _ = xs.get(1)
  }
  Vec.free(xs)
}
""")
        self.assertEqual(bad[0].status, "failed")
        failed = [o for o in bad[0].obligations if o.status == "failed"]
        self.assertEqual(len(failed), 1)
        self.assertIn("precondition", failed[0].message)
        self.assertEqual(failed[0].counterexample.get("xs.len"), "1")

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
    return -x
  }
  return x
}
""", encoding="utf-8")
            proc = subprocess.run(
                [str(VERIFY_PATH), "--hc", str(HC_PATH), "--json", "--dump-smt", str(smt_dir), str(src)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, proc.stderr)
            data = json.loads(proc.stdout)
            self.assertEqual(len(data), 1)
            self.assertEqual(data[0]["status"], "proved")
            self.assertTrue((smt_dir / "abs_val.smt2").is_file())


if __name__ == "__main__":
    unittest.main()

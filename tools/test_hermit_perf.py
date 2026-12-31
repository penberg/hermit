import json
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERMIT_PATH = ROOT / "hermit" / "hermit"


def run_perf(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(HERMIT_PATH), "perf", *args],
        capture_output=True,
        text=True,
        check=False,
    )


def run_perf_json(*args: str) -> dict:
    proc = run_perf("--quick", "--json", *args)
    if proc.returncode != 0:
        raise RuntimeError(f"hermit perf failed ({proc.returncode}):\n{proc.stdout}\n{proc.stderr}")
    return json.loads(proc.stdout)


class TestHermitPerf(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def test_help_and_usage(self):
        proc = run_perf("--help")
        self.assertEqual(proc.returncode, 0)
        self.assertIn("usage: hermit perf", proc.stdout)
        self.assertIn("--compare", proc.stdout)

        proc_no_args = run_perf()
        self.assertEqual(proc_no_args.returncode, 2)
        self.assertIn("usage: hermit perf", proc_no_args.stdout)

    def test_companion_file_private_access_and_cases(self):
        with tempfile.TemporaryDirectory() as td:
            mod_path = Path(td) / "arith.hm"
            perf_path = Path(td) / "arith_perf.hm"
            mod_path.write_text(
                """export { add_one }

fn private_mix(x: u64, rounds: usize) -> u64 {
  var v = x;
  var i: usize = 0;
  while i < rounds {
    v = (v * 6364136223846793005) + 1442695040888963407;
    i = i + 1;
  }
  return v;
}

fn add_one(x: u64) -> u64 {
  return x + 1;
}
"""
            )
            perf_path.write_text(
                """perf private_mix(b: Mut<Bench>, rounds: usize)
  cases (8, 32)
{
  let seed = black_box(42 as u64);
  b.items(rounds as u64);
  while b.step() {
    black_box(private_mix(seed, rounds));
  }
}

perf multi_param(b: Mut<Bench>, a: usize, c: usize)
  cases (4, 2), (16, 3)
{
  while b.step() {
    black_box(private_mix(c as u64, a));
  }
}
"""
            )
            # Passing either the module `.hm` or `_perf.hm` should run all cases.
            data = run_perf_json(str(mod_path))
            names = [r["name"] for r in data["results"]]
            self.assertEqual(
                names,
                ["private_mix/8", "private_mix/32", "multi_param/4/2", "multi_param/16/3"],
            )
            for r in data["results"]:
                self.assertGreater(r["iters"], 0)
                self.assertGreater(r["sample_count"], 0)
                self.assertEqual(r["allocs"], 0)

            # Filter matches a single case.
            filtered = run_perf_json("--filter", "private_mix/32", str(perf_path))
            self.assertEqual([r["name"] for r in filtered["results"]], ["private_mix/32"])
            self.assertEqual(filtered["results"][0]["items"], 32)

    def test_suite_ratios_allocs_and_pause(self):
        with tempfile.TemporaryDirectory() as td:
            perf_path = Path(td) / "alloc_perf.hm"
            perf_path.write_text(
                """import std.alloc;
import std.vec;

fn build_vec(n: usize) -> Vec<u64, SystemAllocator> {
  var v: Vec<u64, SystemAllocator> = Vec.new(SystemAllocator.new());
  var i: usize = 0;
  while i < n {
    let _ = v.push(i as u64);
    i = i + 1;
  }
  return v;
}

perf alloc_push(b: Mut<Bench>) {
  while b.step() {
    var v = build_vec(128);
    black_box(v.len());
    Vec.free(v);
  }
}

perf pause_excludes_setup_allocs(b: Mut<Bench>) {
  while b.step() {
    let p = b.pause();
    var v = build_vec(64);
    b.resume(p);

    var acc: u64 = 0;
    var i: usize = 0;
    while i < v.len() {
      acc = acc + v.get(i);
      i = i + 1;
    }
    black_box(acc);

    let p2 = b.pause();
    Vec.free(v);
    b.resume(p2);
  }
}

suite work_cmp {
  perf slow(b: Mut<Bench>) {
    let n = black_box(200 as u64);
    while b.step() {
      var x: u64 = 1;
      var i: u64 = 0;
      while i < n {
        x = (x * 33) ^ i;
        i = i + 1;
      }
      black_box(x);
    }
  }

  perf fast(b: Mut<Bench>) {
    let n = black_box(10 as u64);
    while b.step() {
      var x: u64 = 1;
      var i: u64 = 0;
      while i < n {
        x = (x * 33) ^ i;
        i = i + 1;
      }
      black_box(x);
    }
  }
}
"""
            )
            data = run_perf_json(str(perf_path))
            by_name = {r["name"]: r for r in data["results"]}

            self.assertGreater(by_name["alloc_push"]["allocs"], 0)
            self.assertGreater(by_name["alloc_push"]["alloc_bytes"], 0)
            # Setup inside b.pause()..b.resume() must NOT count toward allocs/op.
            self.assertEqual(by_name["pause_excludes_setup_allocs"]["allocs"], 0)
            self.assertEqual(by_name["pause_excludes_setup_allocs"]["alloc_bytes"], 0)
            self.assertEqual(by_name["slow"]["suite"], "work_cmp")
            self.assertEqual(by_name["fast"]["suite"], "work_cmp")
            self.assertLess(by_name["fast"]["p50_ps"], by_name["slow"]["p50_ps"])

            # Table rendering includes suite header and speedup ratio.
            table = run_perf("--quick", str(perf_path))
            self.assertEqual(table.returncode, 0, table.stdout + table.stderr)
            self.assertIn("suite: work_cmp", table.stdout)
            self.assertIn("(baseline)", table.stdout)
            self.assertIn("faster", table.stdout)

    def test_dce_warning_on_empty_loop(self):
        with tempfile.TemporaryDirectory() as td:
            perf_path = Path(td) / "dce_perf.hm"
            perf_path.write_text(
                """perf empty_loop(b: Mut<Bench>) {
  while b.step() {
  }
}
"""
            )
            proc = run_perf("--quick", str(perf_path))
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn("possible DCE", proc.stdout)

    def test_save_compare_and_regression_gate(self):
        with tempfile.TemporaryDirectory() as td:
            perf_path = Path(td) / "gate_perf.hm"
            base_json = Path(td) / "base.json"

            # Fast baseline version.
            perf_path.write_text(
                """perf kernel(b: Mut<Bench>) {
  let n = black_box(20 as u64);
  while b.step() {
    var x: u64 = 1;
    var i: u64 = 0;
    while i < n {
      x = (x * 131) ^ i;
      i = i + 1;
    }
    black_box(x);
  }
}
"""
            )
            save_proc = run_perf("--quick", "--save", str(base_json), str(perf_path))
            self.assertEqual(save_proc.returncode, 0, save_proc.stdout + save_proc.stderr)
            self.assertTrue(base_json.exists())

            # Comparing unchanged code passes a generous regression gate.
            ok_cmp = run_perf(
                "--quick", "--compare", str(base_json), "--fail-on-regression", "50%", str(perf_path)
            )
            self.assertEqual(ok_cmp.returncode, 0, ok_cmp.stdout + ok_cmp.stderr)
            self.assertIn("compare:", ok_cmp.stdout)

            # Introduce an obvious 10x slowdown -> regression gate MUST fail with exit 1.
            perf_path.write_text(
                """perf kernel(b: Mut<Bench>) {
  let n = black_box(200 as u64);
  while b.step() {
    var x: u64 = 1;
    var i: u64 = 0;
    while i < n {
      x = (x * 131) ^ i;
      i = i + 1;
    }
    black_box(x);
  }
}
"""
            )
            fail_cmp = run_perf(
                "--quick", "--compare", str(base_json), "--fail-on-regression", "20%", str(perf_path)
            )
            self.assertEqual(fail_cmp.returncode, 1, fail_cmp.stdout + fail_cmp.stderr)
            self.assertIn("SLOWER", fail_cmp.stdout)
            self.assertIn("FAIL", fail_cmp.stdout)

    def test_inline_perf_erased_in_hermit_build_and_ignored_by_verify(self):
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "app.hm"
            perf_path = Path(td) / "app_perf.hm"
            bin_path = Path(td) / "app"
            src_path.write_text(
                """fn double(x: i32) -> r: i32
  requires x >= 0 && x <= 1000
  ensures r == x + x
{
  return x + x;
}

perf inline_double(b: Mut<Bench>) {
  let v = black_box(21 as i32);
  while b.step() {
    black_box(double(v));
  }
}

fn main() {
  assert(double(21) == 42);
}
"""
            )
            perf_path.write_text(
                """perf companion_double(b: Mut<Bench>) {
  let v = black_box(21 as i32);
  while b.step() {
    black_box(double(v));
  }
}
"""
            )
            build_proc = subprocess.run(
                [str(HERMIT_PATH), "build", str(src_path), "-o", str(bin_path)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(build_proc.returncode, 0, build_proc.stdout + build_proc.stderr)
            run_bin = subprocess.run([str(bin_path)], capture_output=True, text=True, check=False)
            self.assertEqual(run_bin.returncode, 0)

            verify_proc = subprocess.run(
                [str(HERMIT_PATH), "verify", td],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(verify_proc.returncode, 0, verify_proc.stdout + verify_proc.stderr)

    def test_compiler_benchmarks_directory(self):
        data = run_perf_json(str(ROOT / "hermit" / "compiler"))
        names = [r["name"] for r in data["results"]]
        self.assertIn("lex_source/1", names)
        self.assertIn("fnv1a_hash/16", names)
        self.assertIn("intern_unique/64", names)
        self.assertIn("hash_lookup", names)


if __name__ == "__main__":
    unittest.main()

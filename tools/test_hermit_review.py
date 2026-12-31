import json
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERMIT_PATH = ROOT / "hermit" / "hermit"


def run_hermit_review(cwd: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(HERMIT_PATH), "review", *args],
        cwd=str(cwd),
        capture_output=True,
        text=True,
        check=False,
    )


class TestHermitReview(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def test_generates_self_contained_html_with_z3_proofs(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            src = d / "counter.hm"
            src.write_text(
                """//! Bounded counter demo.

export {
  Counter,
  Counter.new,
  Counter.inc,
}

/// A bounded monotonic counter.
struct Counter : Free {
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
  {
    self.value = self.value + 1;
  }
}
""",
                encoding="utf-8",
            )
            out_html = d / "out.html"
            res = run_hermit_review(ROOT, str(src), "-o", str(out_html))
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            html = out_html.read_text(encoding="utf-8")
            self.assertNotIn("__HERMIT_REVIEW_DATA__", html)
            m = re.search(
                r'<script id="hermit-review-data" type="application/json">(.*?)</script>',
                html,
                re.S,
            )
            self.assertIsNotNone(m)
            data = json.loads(m.group(1))
            self.assertTrue(data["verified"])
            types = {t["name"]: t for t in data["types"]}
            self.assertIn("Counter", types)
            self.assertEqual(len(types["Counter"]["invariants"]), 2)
            self.assertIn("bounded monotonic counter", types["Counter"]["doc"])

            vmap = {v["name"]: v for v in data["verification"]}
            self.assertIn("Counter.inc", vmap)
            self.assertEqual(vmap["Counter.inc"]["status"], "proved")
            self.assertGreater(len(vmap["Counter.inc"]["obligations"]), 0)
            ob0 = vmap["Counter.inc"]["obligations"][0]
            self.assertTrue(ob0["pc"])
            self.assertTrue(ob0["goal"])
            self.assertIn("declare-datatype", vmap["Counter.inc"]["smt_log"])

    def test_captures_counterexample_and_escapes_script_tag(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            src = d / "bad.hm"
            src.write_text(
                """//! Contains </script> marker in doc comment.

fn broken(x: i32) -> r: i32
  ensures r > 10
{
  return x;
}
""",
                encoding="utf-8",
            )
            out_html = d / "bad.html"
            res = run_hermit_review(ROOT, str(src), "-o", str(out_html))
            self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
            html = out_html.read_text(encoding="utf-8")
            # Embedded JSON must escape </script> so it does not break the HTML script tag.
            m = re.search(
                r'<script id="hermit-review-data" type="application/json">(.*?)</script>',
                html,
                re.S,
            )
            self.assertIsNotNone(m)
            data = json.loads(m.group(1))
            vmap = {v["name"]: v for v in data["verification"]}
            self.assertIn("broken", vmap)
            self.assertEqual(vmap["broken"]["status"], "failed")
            self.assertGreater(len(vmap["broken"]["obligations"][0]["counterexample"]), 0)

    def test_json_and_no_verify_modes(self):
        res = run_hermit_review(ROOT, "--no-verify", "--json", "hermit/compiler/span.hm")
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        data = json.loads(res.stdout)
        self.assertFalse(data["verified"])
        self.assertEqual(data["verification"], [])
        self.assertTrue(any(t["name"] == "Span" for t in data["types"]))
        self.assertTrue(any(f["qname"] == "Span.merge" and len(f["cfg"]) > 0 for f in data["functions"]))


if __name__ == "__main__":
    unittest.main()

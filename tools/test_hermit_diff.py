import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERMIT_PATH = ROOT / "hermit" / "hermit"


def run_git(cwd: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        capture_output=True,
        text=True,
        check=True,
    )


def run_hermit_diff(cwd: Path, *args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(HERMIT_PATH), "diff", *args],
        cwd=str(cwd),
        capture_output=True,
        text=True,
        check=False,
    )


def init_git_repo(repo: Path) -> None:
    run_git(repo, "init", "-q")
    run_git(repo, "config", "user.email", "test@example.com")
    run_git(repo, "config", "user.name", "Hermit Test")


def commit_all(repo: Path, msg: str) -> None:
    run_git(repo, "add", "-A")
    run_git(repo, "commit", "-q", "-m", msg)


class TestHermitDiff(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def test_impl_only_change_ignored(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            f = repo / "math.hm"
            f.write_text(
                """
fn clamp(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo <= hi
  ensures r >= lo && r <= hi
{
  if x < lo { return lo; }
  if x > hi { return hi; }
  return x;
}

fn helper(a: i32) -> i32 {
  return a + 1;
}
""",
                encoding="utf-8",
            )
            commit_all(repo, "initial")

            # Change body of clamp, body of helper, add a new uncontracted helper and const.
            f.write_text(
                """
const OFFSET: i32 = 2;

fn clamp(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo <= hi
  ensures r >= lo && r <= hi
{
  var res = x;
  if res < lo { res = lo; }
  if res > hi { res = hi; }
  return res;
}

fn helper(a: i32) -> i32 {
  return a + OFFSET;
}

fn brand_new_helper(a: i32, b: i32) -> i32 {
  return a * b;
}
""",
                encoding="utf-8",
            )

            res = run_hermit_diff(repo)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(res.stdout, "")

            ec = run_hermit_diff(repo, "--exit-code")
            self.assertEqual(ec.returncode, 0)
            self.assertEqual(ec.stdout, "")

            q = run_hermit_diff(repo, "--quiet")
            self.assertEqual(q.returncode, 0)
            self.assertEqual(q.stdout, "")

    def test_contract_change_requires_and_ensures(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            f = repo / "math.hm"
            f.write_text(
                """
fn clamp(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo <= hi
  ensures r >= lo
  ensures r <= hi
{
  if x < lo { return lo; }
  if x > hi { return hi; }
  return x;
}
""",
                encoding="utf-8",
            )
            commit_all(repo, "initial")

            f.write_text(
                """
fn clamp(x: i32, lo: i32, hi: i32) -> r: i32
  requires lo < hi
  ensures r >= lo
  ensures r <= hi
  ensures r == x || r == lo || r == hi
{
  // completely rewritten body
  var out = x;
  if out < lo { out = lo; }
  if out > hi { out = hi; }
  return out;
}
""",
                encoding="utf-8",
            )

            res = run_hermit_diff(repo)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("diff --git a/math.hm b/math.hm\n", res.stdout)
            self.assertIn("-  requires lo <= hi\n", res.stdout)
            self.assertIn("+  requires lo < hi\n", res.stdout)
            self.assertIn("+  ensures r == x || r == lo || r == hi\n", res.stdout)
            self.assertNotIn("completely rewritten", res.stdout)
            self.assertNotIn("var out", res.stdout)

    def test_struct_invariant_and_methods(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            f = repo / "counter.hm"
            f.write_text(
                """
struct Counter : Free {
  value: i32,
  max: i32,

  invariant self.value >= 0;
  invariant self.value <= self.max;

  fn inc(self: Mut<Self>)
    requires self.value < self.max
    ensures self.value == old(self.value) + 1
  {
    self.value = self.value + 1;
  }

  fn reset(self: Mut<Self>) {
    self.value = 0;
  }
}
""",
                encoding="utf-8",
            )
            commit_all(repo, "initial")

            f.write_text(
                """
struct Counter : Free {
  value: i32,
  max: i32,
  step: i32,

  invariant self.value >= 0;
  invariant self.value <= self.max;
  invariant self.max >= 0;

  fn inc(self: Mut<Self>)
    requires self.value < self.max
    ensures self.value == old(self.value) + 1
  {
    self.value = self.value + 1;
  }

  fn reset(self: Mut<Self>)
    ensures self.value == 0
  {
    self.value = 0;
  }
}
""",
                encoding="utf-8",
            )

            res = run_hermit_diff(repo)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("+  invariant self.max >= 0;\n", res.stdout)
            self.assertIn("+  fn reset(self: Mut<Self>)\n", res.stdout)
            self.assertIn("+    ensures self.value == 0\n", res.stdout)
            self.assertNotIn("step: i32", res.stdout)

    def test_enum_effect_interface_contracts(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            f = repo / "api.hm"
            f.write_text(
                """
enum Mode : Free {
  A,
  B,

  fn code(self: Ref<Self>) -> c: i32
    ensures c >= 0
  {
    match self {
      A => { return 0; }
      B => { return 1; }
    }
  }
}

effect Store {
  fn put(key: u32, val: u32) -> ok: bool
    requires key > 0;
}

interface Buf {
  fn len(self: Ref<Self>) -> n: usize
    ensures n <= 1024;
}
""",
                encoding="utf-8",
            )
            commit_all(repo, "initial")

            f.write_text(
                """
enum Mode : Free {
  A,
  B,

  fn code(self: Ref<Self>) -> c: i32
    ensures c >= 0 && c <= 1
  {
    match self {
      A => { return 0; }
      B => { return 1; }
    }
  }
}

effect Store {
  fn put(key: u32, val: u32) -> ok: bool
    requires key > 0
    requires val > 0;
}

interface Buf {
  fn len(self: Ref<Self>) -> n: usize
    ensures n <= 4096;
}
""",
                encoding="utf-8",
            )

            res = run_hermit_diff(repo)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("enum Mode : Free", res.stdout)
            self.assertIn("-    ensures c >= 0\n", res.stdout)
            self.assertIn("+    ensures c >= 0 && c <= 1\n", res.stdout)
            self.assertIn("+    requires val > 0\n", res.stdout)
            self.assertIn("-    ensures n <= 1024\n", res.stdout)
            self.assertIn("+    ensures n <= 4096\n", res.stdout)

    def test_whitespace_reformat_ignored(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            f = repo / "fmt.hm"
            f.write_text(
                """
fn foo(a: i32, b: i32) -> r: i32
  requires a >= 0 && b >= 0
  ensures r == a + b
{
  return a + b;
}
""",
                encoding="utf-8",
            )
            commit_all(repo, "initial")

            # Reformat signature across lines and change spacing around operators.
            f.write_text(
                """
fn foo(
  a: i32,
  b: i32
) -> r: i32
  requires a>=0 &&
           b>=0
  ensures r==a+b
{
  return a + b;
}
""",
                encoding="utf-8",
            )

            res = run_hermit_diff(repo)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(res.stdout, "")

    def test_spec_and_prop_changes(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            spec = repo / "span_spec.hm"
            spec.write_text(
                """
spec Span {
  prop merge_idempotent(self: Ref<Self>) {
    assert(self.merge(self) == self);
  }
}

prop always_pos(x: u32)
  requires x > 0
{
  assert(x >= 1);
}
""",
                encoding="utf-8",
            )
            commit_all(repo, "initial")

            spec.write_text(
                """
spec Span {
  prop merge_idempotent(self: Ref<Self>) {
    assert(self.merge(self) == self);
  }

  prop merge_commutative(self: Ref<Self>, other: Span) {
    assert(self.merge(other) == other.merge(self));
  }
}

prop always_pos(x: u32)
  requires x > 1
{
  assert(x >= 2);
}
""",
                encoding="utf-8",
            )

            res = run_hermit_diff(repo)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("+  prop merge_commutative(self: Ref<Self>, other: Span) {\n", res.stdout)
            self.assertIn("+    assert(self.merge(other) == other.merge(self));\n", res.stdout)
            self.assertIn("-  requires x > 0\n", res.stdout)
            self.assertIn("+  requires x > 1\n", res.stdout)
            self.assertIn("-  assert(x >= 1);\n", res.stdout)
            self.assertIn("+  assert(x >= 2);\n", res.stdout)

    def test_staged_commit_ranges_and_reverse(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            f = repo / "a.hm"
            f.write_text(
                "fn f(x: i32) -> r: i32\n  requires x >= 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            commit_all(repo, "c1")

            f.write_text(
                "fn f(x: i32) -> r: i32\n  requires x >= 1\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            commit_all(repo, "c2")

            # Stage a change and leave a different unstaged change in worktree.
            f.write_text(
                "fn f(x: i32) -> r: i32\n  requires x >= 2\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            run_git(repo, "add", "a.hm")
            f.write_text(
                "fn f(x: i32) -> r: i32\n  requires x >= 3\n{\n  return x;\n}\n",
                encoding="utf-8",
            )

            # Default: worktree (3) vs index (2)
            r_wt = run_hermit_diff(repo)
            self.assertEqual(r_wt.returncode, 0)
            self.assertIn("-  requires x >= 2\n", r_wt.stdout)
            self.assertIn("+  requires x >= 3\n", r_wt.stdout)

            # --staged: index (2) vs HEAD (1)
            r_st = run_hermit_diff(repo, "--staged")
            self.assertEqual(r_st.returncode, 0)
            self.assertIn("-  requires x >= 1\n", r_st.stdout)
            self.assertIn("+  requires x >= 2\n", r_st.stdout)

            # --cached alias
            r_ca = run_hermit_diff(repo, "--cached")
            self.assertEqual(r_ca.stdout, r_st.stdout)

            # HEAD: worktree (3) vs HEAD (1)
            r_hd = run_hermit_diff(repo, "HEAD")
            self.assertEqual(r_hd.returncode, 0)
            self.assertIn("-  requires x >= 1\n", r_hd.stdout)
            self.assertIn("+  requires x >= 3\n", r_hd.stdout)

            # HEAD~1..HEAD: c1 (0) vs c2 (1)
            r_rng = run_hermit_diff(repo, "HEAD~1..HEAD")
            self.assertEqual(r_rng.returncode, 0)
            self.assertIn("-  requires x >= 0\n", r_rng.stdout)
            self.assertIn("+  requires x >= 1\n", r_rng.stdout)

            # -R HEAD: reverse diff HEAD (1) vs worktree (3)
            r_rev = run_hermit_diff(repo, "-R", "HEAD")
            self.assertEqual(r_rev.returncode, 0)
            self.assertIn("-  requires x >= 3\n", r_rev.stdout)
            self.assertIn("+  requires x >= 1\n", r_rev.stdout)

    def test_added_deleted_renamed_and_non_hm(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            (repo / "old.hm").write_text(
                "fn gone(x: i32) -> i32\n  requires x > 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            (repo / "mv_old.hm").write_text(
                "fn moved(x: i32) -> i32\n  requires x > 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            (repo / "README.md").write_text("hello\n", encoding="utf-8")
            commit_all(repo, "c1")

            # Delete old.hm, add new_with_contract.hm, add new_no_contract.hm,
            # rename mv_old.hm -> mv_new.hm with a contract tweak, edit README.md,
            # and add a syntax-broken conformance test file.
            (repo / "old.hm").unlink()
            (repo / "new_with_contract.hm").write_text(
                "fn fresh(x: i32) -> i32\n  ensures x == x\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            (repo / "new_no_contract.hm").write_text(
                "fn plain(x: i32) -> i32 {\n  return x;\n}\n",
                encoding="utf-8",
            )
            (repo / "mv_old.hm").unlink()
            (repo / "mv_new.hm").write_text(
                "fn moved(x: i32) -> i32\n  requires x >= 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            (repo / "README.md").write_text("changed\n", encoding="utf-8")
            (repo / "broken.hm").write_text("import foo.bar\n", encoding="utf-8")
            commit_all(repo, "c2")

            res = run_hermit_diff(repo, "-M", "HEAD~1..HEAD")
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("deleted file\n--- a/old.hm\n+++ /dev/null\n", res.stdout)
            self.assertIn("new file\n--- /dev/null\n+++ b/new_with_contract.hm\n", res.stdout)
            self.assertIn("rename from mv_old.hm\nrename to mv_new.hm\n", res.stdout)
            self.assertNotIn("new_no_contract.hm", res.stdout)
            self.assertNotIn("README.md", res.stdout)
            self.assertNotIn("broken.hm", res.stdout)

    def test_output_modes_and_subdir_pathspec(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            init_git_repo(repo)
            sub = repo / "pkg"
            sub.mkdir()
            (sub / "a.hm").write_text(
                "fn f(x: i32) -> i32\n  requires x > 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            (sub / "b.hm").write_text(
                "fn g(x: i32) -> i32\n  requires x > 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            commit_all(repo, "c1")

            (sub / "a.hm").write_text(
                "fn f(x: i32) -> i32\n  requires x > 1\n  ensures x > 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )
            # Only change implementation in b.hm
            (sub / "b.hm").write_text(
                "fn g(x: i32) -> i32\n  requires x > 0\n{\n  return x + 0;\n}\n",
                encoding="utf-8",
            )

            # Run from subdirectory pkg/
            r_no = run_hermit_diff(sub, "--name-only")
            self.assertEqual(r_no.returncode, 0)
            self.assertEqual(r_no.stdout, "pkg/a.hm\n")

            r_ns = run_hermit_diff(sub, "--name-status")
            self.assertEqual(r_ns.returncode, 0)
            self.assertEqual(r_ns.stdout, "M\tpkg/a.hm\n")

            r_st = run_hermit_diff(sub, "--stat")
            self.assertEqual(r_st.returncode, 0)
            self.assertIn("pkg/a.hm | 3 ++-", r_st.stdout)
            self.assertIn("1 file changed, 2 insertions(+), 1 deletion(-)", r_st.stdout)

            r_ec = run_hermit_diff(sub, "--exit-code", "--", "b.hm")
            self.assertEqual(r_ec.returncode, 0)
            self.assertEqual(r_ec.stdout, "")

            r_ec2 = run_hermit_diff(sub, "--exit-code", "--", "a.hm")
            self.assertEqual(r_ec2.returncode, 1)
            self.assertIn("diff --git a/pkg/a.hm b/pkg/a.hm", r_ec2.stdout)

            r_q = run_hermit_diff(sub, "-q", "--", "a.hm")
            self.assertEqual(r_q.returncode, 1)
            self.assertEqual(r_q.stdout, "")

            r_u0 = run_hermit_diff(sub, "-U0", "--", "a.hm")
            self.assertEqual(r_u0.returncode, 0)
            self.assertIn("@@ -2 +2,2 @@\n", r_u0.stdout)
            self.assertNotIn(" fn f(x: i32)", r_u0.stdout)

            r_col = run_hermit_diff(sub, "--color=always", "--", "a.hm")
            self.assertEqual(r_col.returncode, 0)
            self.assertIn("\x1b[31m-", r_col.stdout)
            self.assertIn("\x1b[32m+", r_col.stdout)

    def test_no_index_mode(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            f1 = d / "v1.hm"
            f2 = d / "v2.hm"
            f1.write_text(
                "fn abs(x: i32) -> r: i32\n  ensures r >= 0\n{\n  if x < 0 { return -x; }\n  return x;\n}\n",
                encoding="utf-8",
            )
            f2.write_text(
                "fn abs(x: i32) -> r: i32\n  requires x > -2147483647\n  ensures r >= 0\n{\n  return x;\n}\n",
                encoding="utf-8",
            )

            res = run_hermit_diff(d, "--no-index", str(f1), str(f2))
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("+  requires x > -2147483647\n", res.stdout)
            self.assertNotIn("return -x", res.stdout)

            ec = run_hermit_diff(d, "--no-index", "--exit-code", str(f1), str(f1))
            self.assertEqual(ec.returncode, 0)
            self.assertEqual(ec.stdout, "")

            add = run_hermit_diff(d, "--no-index", "/dev/null", str(f1))
            self.assertEqual(add.returncode, 0)
            self.assertIn("new file\n--- /dev/null\n", add.stdout)

    def test_help_and_errors(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            h = run_hermit_diff(d, "--help")
            self.assertEqual(h.returncode, 0)
            self.assertIn("usage: hermit diff", h.stdout)

            bad_u = run_hermit_diff(d, "-Uabc")
            self.assertEqual(bad_u.returncode, 2)

            not_git = run_hermit_diff(d)
            self.assertNotEqual(not_git.returncode, 0)


if __name__ == "__main__":
    unittest.main()

import os
import platform
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HERMIT_PATH = ROOT / "hermit" / "hermit"


class TestHermitBuild(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def _run(self, args, cwd=None, env=None):
        return subprocess.run(
            args,
            cwd=cwd or str(ROOT),
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )

    def test_version_commands(self):
        for flag in ("version", "--version", "-V"):
            proc = self._run([str(HERMIT_PATH), flag])
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertRegex(proc.stdout.strip(), r"^hermit \d+\.\d+\.\d+$")

    def test_list_targets(self):
        proc = self._run([str(HERMIT_PATH), "build", "--list-targets"])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for target in (
            "x86_64-linux",
            "aarch64-linux",
            "x86_64-macos",
            "aarch64-macos",
            "x86_64-linux-gnu",
            "aarch64-linux-gnu",
            "x86_64-linux-musl",
            "aarch64-linux-musl",
        ):
            self.assertIn(target, proc.stdout)

    def test_standalone_native_runtime(self):
        src = """
import std.alloc;
import std.vec;
import std.fs;
import std.process;

fn main() {
  let fs = SystemFs.new();
  let proc = SystemProcess.new();
  with fs: Fs, proc: Process {
    // Exercise allocator growth, shrinking, and over-alignment.
    var xs: Vec<i32, SystemAllocator> = Vec.new(SystemAllocator.new());
    var i: i32 = 0;
    while i < 300 {
      assert(xs.push(i * 3));
      i = i + 1;
    }
    assert(xs.len() == 300);
    assert(xs.get(299) == 897);
    Vec.free(xs);

    // Exercise env and args.
    assert(Process.arg_count() == 2);
    assert(slice_eq(Process.arg(1), "ping"));
    match Process.env("HERMIT_TEST_VAR") {
      Found { value } => { assert(slice_eq(value, "ok42")); }
      NotSet => { assert(false); }
    }

    // Exercise executable_path, target_os, target_arch.
    assert(!executable_path().is_empty());
    match target_os() {
      Linux => { print("linux "); }
      Darwin => { print("darwin "); }
      Other => { print("other "); }
    }
    match target_arch() {
      X86_64 => { print("x86_64\\n"); }
      AArch64 => { print("aarch64\\n"); }
      Other => { print("other\\n"); }
    }
  }
}
"""
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "standalone.hm"
            out_path = Path(td) / "standalone"
            src_path.write_text(src, encoding="utf-8")

            build = self._run([str(HERMIT_PATH), "build", str(src_path), "-o", str(out_path)])
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)

            if platform.system() == "Linux":
                ldd = self._run(["ldd", str(out_path)])
                self.assertNotEqual(ldd.returncode, 0, f"expected static binary, got:\n{ldd.stdout}")
                self.assertIn("not a dynamic executable", ldd.stdout + ldd.stderr)

            env = dict(os.environ)
            env["HERMIT_TEST_VAR"] = "ok42"
            run = self._run([str(out_path), "ping"], env=env)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            expected_os = platform.system().lower()
            expected_arch = "x86_64" if platform.machine() in ("x86_64", "amd64") else "aarch64"
            self.assertEqual(run.stdout.strip(), f"{expected_os} {expected_arch}")

    def test_libc_mode_flag(self):
        src = 'fn main() { print("libc ok\\n"); }\n'
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "hello.hm"
            out_path = Path(td) / "hello"
            src_path.write_text(src, encoding="utf-8")

            build = self._run([str(HERMIT_PATH), "build", "--libc", str(src_path), "-o", str(out_path)])
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)

            if platform.system() == "Linux":
                ldd = self._run(["ldd", str(out_path)])
                self.assertEqual(ldd.returncode, 0, ldd.stdout + ldd.stderr)
                self.assertIn("libc", ldd.stdout)

            run = self._run([str(out_path)])
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertEqual(run.stdout, "libc ok\n")

    def test_import_c_automatically_uses_libc(self):
        src = """
import C "<stdlib.h>";
import unsafe;

fn main() {
  let v = unsafe C.abs(-42);
  assert(v == 42);
  print("c ok\\n");
}
"""
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "c_auto.hm"
            out_path = Path(td) / "c_auto"
            src_path.write_text(src, encoding="utf-8")

            build = self._run([str(HERMIT_PATH), "build", str(src_path), "-o", str(out_path)])
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)

            run = self._run([str(out_path)])
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertEqual(run.stdout, "c ok\n")

    def test_cross_compile_aarch64_linux(self):
        has_cross_ld = any(
            shutil.which(name) is not None
            for name in ("ld.lld", "ld.mold", "aarch64-linux-gnu-ld")
        )
        if not has_cross_ld and platform.machine() != "aarch64":
            self.skipTest("no ELF cross-linker installed")

        src = """
import std.alloc;
import std.vec;
import std.process;

fn main() {
  var xs: Vec<u64, SystemAllocator> = Vec.new(SystemAllocator.new());
  assert(xs.push(10));
  assert(xs.push(32));
  assert(xs.get(0) + xs.get(1) == 42);
  Vec.free(xs);
  match target_arch() {
    AArch64 => { print("aarch64 ok\\n"); }
    X86_64  => { print("x86_64\\n"); }
    Other   => { print("other\\n"); }
  }
}
"""
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "arm64.hm"
            out_path = Path(td) / "arm64"
            src_path.write_text(src, encoding="utf-8")

            build = self._run([
                str(HERMIT_PATH),
                "build",
                "--target",
                "aarch64-linux",
                str(src_path),
                "-o",
                str(out_path),
            ])
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)

            file_out = self._run(["file", str(out_path)])
            self.assertEqual(file_out.returncode, 0)
            self.assertIn("ARM aarch64", file_out.stdout)
            self.assertIn("statically linked", file_out.stdout)

            qemu = shutil.which("qemu-aarch64") or shutil.which("qemu-aarch64-static")
            if qemu:
                run = self._run([qemu, str(out_path)])
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                self.assertEqual(run.stdout, "aarch64 ok\n")

    def test_cross_compile_macos_targets(self):
        if platform.system() != "Darwin" and shutil.which("ld64.lld") is None:
            self.skipTest("ld64.lld not installed")

        src = 'fn main() { print("macos ok\\n"); }\n'
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "hi.hm"
            src_path.write_text(src, encoding="utf-8")

            for target, expect_arch in (("aarch64-macos", "arm64"), ("x86_64-macos", "x86_64")):
                out_path = Path(td) / f"hi-{target}"
                build = self._run([
                    str(HERMIT_PATH),
                    "build",
                    "--target",
                    target,
                    str(src_path),
                    "-o",
                    str(out_path),
                ])
                self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
                file_out = self._run(["file", str(out_path)])
                self.assertEqual(file_out.returncode, 0)
                self.assertIn("Mach-O 64-bit", file_out.stdout)
                self.assertIn(expect_arch, file_out.stdout)

    def test_emit_llvm_with_target_triple(self):
        src = 'fn main() { print("hi\\n"); }\n'
        with tempfile.TemporaryDirectory() as td:
            src_path = Path(td) / "hi.hm"
            src_path.write_text(src, encoding="utf-8")
            proc = self._run([
                str(HERMIT_PATH),
                "build",
                "--emit-llvm",
                "--target",
                "aarch64-macos",
                str(src_path),
            ])
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn('target triple = "arm64-apple-macos14"', proc.stdout)

    def test_diagnostics_for_invalid_combinations(self):
        src_pure = 'fn main() { print("hi\\n"); }\n'
        src_c = 'import C "<stdlib.h>";\nfn main() {}\n'
        with tempfile.TemporaryDirectory() as td:
            pure_path = Path(td) / "pure.hm"
            c_path = Path(td) / "c.hm"
            pure_path.write_text(src_pure, encoding="utf-8")
            c_path.write_text(src_c, encoding="utf-8")

            bad_target = self._run([str(HERMIT_PATH), "build", "--target", "bogus", str(pure_path)])
            self.assertEqual(bad_target.returncode, 2)
            self.assertIn("unsupported target 'bogus'", bad_target.stdout)

            static_macos = self._run([
                str(HERMIT_PATH),
                "build",
                "--target",
                "aarch64-macos",
                "--static",
                str(pure_path),
            ])
            self.assertEqual(static_macos.returncode, 2)
            self.assertIn("--static is not supported on macOS", static_macos.stdout)

            standalone_c = self._run([
                str(HERMIT_PATH),
                "build",
                "--target",
                "x86_64-linux",
                str(c_path),
            ])
            self.assertEqual(standalone_c.returncode, 2)
            self.assertIn("standalone (no-libc)", standalone_c.stdout)

    def test_symlinked_install_resolves_share_dir(self):
        with tempfile.TemporaryDirectory() as td:
            prefix = Path(td) / "toolchains" / "v0.1.0"
            install = self._run(["make", "-s", "install", f"BINDIR={prefix / 'bin'}"])
            self.assertEqual(install.returncode, 0, install.stdout + install.stderr)

            shim_dir = Path(td) / "bin"
            shim_dir.mkdir()
            shim = shim_dir / "hermit"
            shim.symlink_to(prefix / "bin" / "hermit")

            work = Path(td) / "work"
            work.mkdir()
            src_path = work / "hi.hm"
            out_path = work / "hi"
            src_path.write_text(
                'import std.vec;\nimport std.alloc;\nfn main() { print("symlink ok\\n"); }\n',
                encoding="utf-8",
            )

            build = self._run([str(shim), "build", str(src_path), "-o", str(out_path)], cwd=str(work))
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run = self._run([str(out_path)], cwd=str(work))
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertEqual(run.stdout, "symlink ok\n")


if __name__ == "__main__":
    unittest.main()

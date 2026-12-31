import hashlib
import json
import os
import platform
import shutil
import subprocess
import tarfile
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RELEASE_TOOL = ROOT / "tools" / "release"
INSTALL_SH = ROOT / "tools" / "install.sh"
HERMIT_PATH = ROOT / "hermit" / "hermit"


def sha256_file(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class TestReleaseTooling(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not HERMIT_PATH.is_file():
            subprocess.run(["make", "-s", "-C", str(ROOT / "hc")], check=True)
            subprocess.run(["make", "-s", "-C", str(ROOT / "hermit")], check=True)

    def _run(self, cmd, cwd=None, env=None):
        return subprocess.run(
            cmd,
            cwd=str(cwd or ROOT),
            env=env,
            capture_output=True,
            text=True,
            check=False,
        )

    def test_package_reproducible_and_install_sh(self):
        env = dict(os.environ)
        env["SOURCE_DATE_EPOCH"] = "0"

        with tempfile.TemporaryDirectory() as td:
            out1 = Path(td) / "out1"
            out2 = Path(td) / "out2"

            p1 = self._run(
                [str(RELEASE_TOOL), "package", "--skip-bootstrap", "--out", str(out1)],
                env=env,
            )
            self.assertEqual(p1.returncode, 0, p1.stdout + p1.stderr)

            p2 = self._run(
                [str(RELEASE_TOOL), "package", "--skip-bootstrap", "--out", str(out2)],
                env=env,
            )
            self.assertEqual(p2.returncode, 0, p2.stdout + p2.stderr)

            archives1 = list(out1.glob("hermit-*.tar.gz"))
            archives2 = list(out2.glob("hermit-*.tar.gz"))
            self.assertEqual(len(archives1), 1)
            self.assertEqual(len(archives2), 1)
            self.assertEqual(archives1[0].name, archives2[0].name)

            # Bit-for-bit reproducible tarball bytes.
            self.assertEqual(sha256_file(archives1[0]), sha256_file(archives2[0]))

            # Verify archive structure and normalized ownership.
            with tarfile.open(archives1[0], "r:gz") as tf:
                names = tf.getnames()
                for info in tf.getmembers():
                    self.assertEqual(info.uid, 0)
                    self.assertEqual(info.gid, 0)
                    self.assertEqual(info.mtime, 0)
            self.assertTrue(any(n.endswith("/bin/hermit") for n in names))
            self.assertTrue(any(n.endswith("/share/hermit/runtime/hermit_rt_linux.c") for n in names))
            self.assertTrue(any(n.endswith("/share/hermit/runtime/hermit_rt_darwin.c") for n in names))
            self.assertTrue(any(n.endswith("/share/hermit/runtime/libSystem.B.tbd") for n in names))
            self.assertFalse(any(n.endswith("_spec.hm") for n in names))

            # Generate index.json.
            idx = self._run([
                str(RELEASE_TOOL),
                "index",
                str(out1),
                "--date",
                "2026-12-31",
            ])
            self.assertEqual(idx.returncode, 0, idx.stdout + idx.stderr)
            index_data = json.loads((out1 / "index.json").read_text(encoding="utf-8"))
            self.assertEqual(len(index_data), 1)
            ver, ver_entry = next(iter(index_data.items()))
            self.assertEqual(ver_entry["date"], "2026-12-31")
            target_keys = [k for k in ver_entry if k != "date"]
            self.assertEqual(len(target_keys), 1)
            t_info = ver_entry[target_keys[0]]
            self.assertEqual(t_info["shasum"], sha256_file(archives1[0]))
            self.assertEqual(t_info["size"], archives1[0].stat().st_size)

            # Test offline install.sh end-to-end.
            install_root = Path(td) / "hermit-home"
            inst = self._run([
                "sh",
                str(INSTALL_SH),
                "--archive",
                str(archives1[0]),
                "--checksums",
                str(out1 / "SHA256SUMS.txt"),
                "--root",
                str(install_root),
            ])
            self.assertEqual(inst.returncode, 0, inst.stdout + inst.stderr)
            installed_bin = install_root / "bin" / "hermit"
            self.assertTrue(installed_bin.is_symlink())

            # Smoke compile from a clean directory using the symlinked installed binary.
            work = Path(td) / "work"
            work.mkdir()
            src = work / "hi.hm"
            exe = work / "hi"
            src.write_text('fn main() { print("installed ok\\n"); }\n', encoding="utf-8")
            build = self._run([str(installed_bin), "build", str(src), "-o", str(exe)], cwd=work)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            run_out = self._run([str(exe)], cwd=work)
            self.assertEqual(run_out.returncode, 0, run_out.stdout + run_out.stderr)
            self.assertEqual(run_out.stdout, "installed ok\n")

            # Checksum mismatch must fail closed without installing.
            bad_sums = Path(td) / "BAD_SUMS.txt"
            bad_sums.write_text(f"{'0' * 64}  {archives1[0].name}\n", encoding="utf-8")
            bad_root = Path(td) / "bad-home"
            bad_inst = self._run([
                "sh",
                str(INSTALL_SH),
                "--archive",
                str(archives1[0]),
                "--checksums",
                str(bad_sums),
                "--root",
                str(bad_root),
            ])
            self.assertNotEqual(bad_inst.returncode, 0)
            self.assertIn("SHA-256 mismatch", bad_inst.stderr)
            self.assertFalse((bad_root / "bin" / "hermit").exists())

    def test_cross_package_aarch64_linux(self):
        has_cross_ld = any(
            shutil.which(name) is not None
            for name in ("ld.lld", "ld.mold", "aarch64-linux-gnu-ld")
        )
        if not has_cross_ld and platform.machine() != "aarch64":
            self.skipTest("no ELF cross-linker installed")

        with tempfile.TemporaryDirectory() as td:
            out = Path(td) / "dist"
            proc = self._run([
                str(RELEASE_TOOL),
                "package",
                "--skip-bootstrap",
                "--target",
                "aarch64-linux",
                "--out",
                str(out),
            ])
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            archives = list(out.glob("hermit-*-aarch64-linux.tar.gz"))
            self.assertEqual(len(archives), 1)

    def test_cut_dry_run(self):
        proc = self._run([str(RELEASE_TOOL), "cut", "9.9.9", "--dry-run"])
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("[dry-run] Would bump hermit/compiler/version.hm to 9.9.9", proc.stdout)
        self.assertIn("gh workflow run release.yml", proc.stdout)


if __name__ == "__main__":
    unittest.main()

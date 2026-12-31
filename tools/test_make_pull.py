#!/usr/bin/env python3
"""Unit and integration tests for tools/make-pull."""

from __future__ import annotations

import importlib.machinery
import importlib.util
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

TOOL_PATH = Path(__file__).resolve().parent / "make-pull"

loader = importlib.machinery.SourceFileLoader("make_pull", str(TOOL_PATH))
spec = importlib.util.spec_from_loader(loader.name, loader)
assert spec is not None
make_pull = importlib.util.module_from_spec(spec)
loader.exec_module(make_pull)


def git(cwd: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args],
        cwd=str(cwd),
        text=True,
        capture_output=True,
        check=True,
    )


class TestCommitMessageValidation(unittest.TestCase):
    def test_valid_message(self) -> None:
        msg = (
            "hc: Remove built-in Stdio effect\n"
            "\n"
            "Remove the built-in Stdio effect and treat print() as a plain\n"
            "function until std.stdio lands on main.\n"
            "\n"
            "Verified:\n"
            "- make check passes.\n"
        )
        self.assertEqual(make_pull.validate_commit_message(msg), [])

    def test_subject_too_long(self) -> None:
        msg = (
            "hc: " + "A" * 69 + "\n"
            "\n"
            "Short body.\n"
            "\n"
            "Verified: unit test.\n"
        )
        errs = make_pull.validate_commit_message(msg)
        self.assertTrue(any("max 72" in e for e in errs), errs)

    def test_subject_bad_area_and_trailing_period(self) -> None:
        msg = (
            "Remove built-in Stdio effect.\n"
            "\n"
            "Short body.\n"
            "\n"
            "Verified: unit test.\n"
        )
        errs = make_pull.validate_commit_message(msg)
        self.assertTrue(any("area: Imperative summary" in e for e in errs), errs)
        self.assertTrue(any("period" in e for e in errs), errs)

    def test_subject_wip_and_fixup_rejected(self) -> None:
        for bad in ("WIP: something", "fixup! hc: Foo", "squash! hc: Bar"):
            errs = make_pull.validate_subject(bad)
            self.assertTrue(any("forbidden prefix" in e for e in errs), errs)

    def test_missing_blank_line_after_subject(self) -> None:
        msg = "hc: Simplify parser\nBody starts on line 2.\nVerified: test.\n"
        errs = make_pull.validate_commit_message(msg)
        self.assertTrue(any("Line 2 must be blank" in e for e in errs), errs)

    def test_body_line_too_long(self) -> None:
        long_line = "This prose line is deliberately written to exceed seventy-two columns in total."
        self.assertGreater(len(long_line), 72)
        msg = f"hc: Simplify parser\n\n{long_line}\n\nVerified: make test.\n"
        errs = make_pull.validate_commit_message(msg)
        self.assertTrue(any("Line 3 is" in e and "max 72" in e for e in errs), errs)

    def test_verified_line_also_checked_for_wrapping(self) -> None:
        long_verified = (
            "Verified: make -C hc clean && make -C hc && make check passed with zero warnings across all tests."
        )
        msg = f"hc: Simplify parser\n\nWhy this changed.\n\n{long_verified}\n"
        errs = make_pull.validate_commit_message(msg)
        self.assertTrue(any("max 72" in e for e in errs), errs)

    def test_body_exemptions_url_code_table_trailer(self) -> None:
        msg = (
            "hc: Add conformance check\n"
            "\n"
            "See https://example.com/very/long/url/that/definitely/exceeds/seventy/two/characters/easily\n"
            "\n"
            "```\n"
            "very long fenced code block line that exceeds seventy-two characters without issue\n"
            "```\n"
            "\n"
            "    very long indented command line that exceeds seventy-two characters without issue\n"
            "\n"
            "| column one | column two | column three | column four | column five | extra |\n"
            "\n"
            "- testing/conformance/generic/fail_very_long_single_token_filename_over_seventy_two_chars.hm\n"
            "\n"
            "Verified: make test.\n"
            "\n"
            "Co-authored-by: Very Long Contributor Name <very.long.email.address@example.com>\n"
        )
        self.assertEqual(make_pull.validate_commit_message(msg), [])

    def test_missing_verification_rejected(self) -> None:
        msg = "hc: Simplify parser\n\nExplain why without verification.\n"
        errs = make_pull.validate_commit_message(msg)
        self.assertTrue(any("verified" in e.lower() for e in errs), errs)


class TestPRTitleValidation(unittest.TestCase):
    def test_plain_title_passes_without_area_prefix(self) -> None:
        self.assertEqual(
            make_pull.validate_pr_title("Add support for interfaces and interface bounds"),
            [],
        )

    def test_area_prefixed_title_is_allowed_but_not_required(self) -> None:
        self.assertEqual(make_pull.validate_pr_title("Docs: Add notes"), [])

    def test_lowercase_title_rejected(self) -> None:
        errs = make_pull.validate_pr_title("add support for interfaces")
        self.assertTrue(any("capitalized" in e for e in errs), errs)

    def test_trailing_period_rejected(self) -> None:
        errs = make_pull.validate_pr_title("Add support for interfaces.")
        self.assertTrue(any("period" in e for e in errs), errs)

    def test_too_long_title_rejected(self) -> None:
        errs = make_pull.validate_pr_title("A" * 73)
        self.assertTrue(any("max 72" in e for e in errs), errs)

    def test_wip_title_rejected(self) -> None:
        errs = make_pull.validate_pr_title("WIP: Add support")
        self.assertTrue(any("forbidden prefix" in e for e in errs), errs)

    def test_empty_title_rejected(self) -> None:
        errs = make_pull.validate_pr_title("")
        self.assertTrue(any("empty" in e for e in errs), errs)


class TestCommitDiffValidation(unittest.TestCase):
    def test_nfc_mixing_hc_and_conformance_fails(self) -> None:
        errs = make_pull.validate_commit_diff(
            "hc: Extract helper for type checking",
            "Extract helper to simplify check_expr.\n\nNo functional change.\n\nVerified: make test.",
            ["hc/check.c", "testing/conformance/types/pass.hm"],
        )
        self.assertEqual(len(errs), 1)
        self.assertIn("no functional change", errs[0].lower())

    def test_nfc_refactor_subject_mixing_language_fails(self) -> None:
        errs = make_pull.validate_commit_diff(
            "hc: Refactor effect lowering",
            "Split lowering into two functions.\n\nVerified: make test.",
            ["hc/target-c.c", "LANGUAGE.md"],
        )
        self.assertEqual(len(errs), 1)

    def test_nfc_hc_only_passes(self) -> None:
        errs = make_pull.validate_commit_diff(
            "hc: Refactor effect lowering",
            "Split lowering into two functions.\n\nNo functional change.\n\nVerified: make test.",
            ["hc/target-c.c", "hc/hc.h"],
        )
        self.assertEqual(errs, [])

    def test_behavioral_commit_touching_hc_and_tests_passes(self) -> None:
        errs = make_pull.validate_commit_diff(
            "hc: Remove built-in Stdio effect",
            "Remove Stdio effect.\n\nVerified: make check.",
            ["hc/check.c", "LANGUAGE.md", "testing/conformance/effect/pass.hm"],
        )
        self.assertEqual(errs, [])


class TestPRBodyValidation(unittest.TestCase):
    def test_valid_markdown_headings(self) -> None:
        body = (
            "## Background\n\n"
            "PRs are currently created with ad-hoc git and gh commands.\n\n"
            "## Problem\n\n"
            "Commits are unsplit and messages exceed 72 columns.\n\n"
            "## Solution\n\n"
            "Add tools/make-pull to validate commits, builds, and PR text.\n\n"
            "## Results\n\n"
            "All 14 unit tests in tools/test_make_pull.py pass.\n"
        )
        self.assertEqual(make_pull.validate_pr_body(body), [])

    def test_valid_numbered_bold_sections(self) -> None:
        body = (
            "1. **Background**: How it works today.\n"
            "2. **Problem**: What is broken.\n"
            "3. **Solution**: What we changed.\n"
            "4. **Results**: Verified with unit tests.\n"
        )
        self.assertEqual(make_pull.validate_pr_body(body), [])

    def test_missing_section_fails(self) -> None:
        body = (
            "## Background\nSome text.\n\n"
            "## Problem\nSome text.\n\n"
            "## Solution\nSome text.\n"
        )
        errs = make_pull.validate_pr_body(body)
        self.assertTrue(any("Results" in e for e in errs), errs)

    def test_wrong_section_order_fails(self) -> None:
        body = (
            "## Problem\nSome text.\n\n"
            "## Background\nSome text.\n\n"
            "## Solution\nSome text.\n\n"
            "## Results\nSome text.\n"
        )
        errs = make_pull.validate_pr_body(body)
        self.assertTrue(any("order" in e for e in errs), errs)

    def test_placeholder_section_fails(self) -> None:
        body = (
            "## Background\nSome text.\n\n"
            "## Problem\nSome text.\n\n"
            "## Solution\nSome text.\n\n"
            "## Results\nTODO\n"
        )
        errs = make_pull.validate_pr_body(body)
        self.assertTrue(any("Results" in e and "empty" in e for e in errs), errs)

    def test_commit_dump_rejected(self) -> None:
        body = (
            "## Background\nSome text.\n\n"
            "## Problem\nSome text.\n\n"
            "## Solution\nSome text.\n\n"
            "## Commits\n"
            "- abc1234 hc: First\n"
            "- def5678 hc: Second\n\n"
            "## Results\nVerified.\n"
        )
        errs = make_pull.validate_pr_body(body)
        self.assertTrue(any("Commits section" in e for e in errs), errs)
        self.assertTrue(any("commit SHAs" in e for e in errs), errs)


class TestCLIEndToEnd(unittest.TestCase):
    def setUp(self) -> None:
        self.tmpdir = Path(tempfile.mkdtemp(prefix="test-make-pull-"))
        git(self.tmpdir, "init", "-b", "main")
        git(self.tmpdir, "config", "user.name", "Test User")
        git(self.tmpdir, "config", "user.email", "test@example.com")
        (self.tmpdir / "README.md").write_text("hello\n", encoding="utf-8")
        git(self.tmpdir, "add", "README.md")
        git(self.tmpdir, "commit", "-m", "docs: Initial commit\n\nInit.\n\nVerified: n/a.")

    def tearDown(self) -> None:
        shutil.rmtree(self.tmpdir, ignore_errors=True)

    def test_check_good_and_bad_branch(self) -> None:
        git(self.tmpdir, "checkout", "-b", "feat/good")
        (self.tmpdir / "notes.md").write_text("hi\n", encoding="utf-8")
        git(self.tmpdir, "add", "notes.md")
        git(
            self.tmpdir,
            "commit",
            "-m",
            "docs: Add notes\n\nExplain why notes exist.\n\nVerified: checked file.",
        )

        body_file = self.tmpdir / ".pr-body.md"
        # Put body file outside git repo so working tree stays clean.
        with tempfile.NamedTemporaryFile("w", suffix=".md", delete=False) as tf:
            tf.write(
                "## Background\nDocs exist.\n\n"
                "## Problem\nNotes were missing.\n\n"
                "## Solution\nAdd notes.md.\n\n"
                "## Results\nVerified file exists.\n"
            )
            body_path = Path(tf.name)

        try:
            ok = subprocess.run(
                [
                    str(TOOL_PATH),
                    "--check",
                    "--base",
                    "main",
                    "--title",
                    "Add notes",
                    "--body-file",
                    str(body_path),
                ],
                cwd=str(self.tmpdir),
                text=True,
                capture_output=True,
            )
            self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)

            # Now add a bad commit with an unwrapped line > 72 chars.
            (self.tmpdir / "notes.md").write_text("hi2\n", encoding="utf-8")
            git(self.tmpdir, "add", "notes.md")
            git(
                self.tmpdir,
                "commit",
                "-m",
                "docs: Update notes\n\n"
                "This line is way too long and definitely exceeds the seventy-two character git body wrapping limit.\n\n"
                "Verified: checked file.",
            )

            bad = subprocess.run(
                [str(TOOL_PATH), "--check", "--base", "main"],
                cwd=str(self.tmpdir),
                text=True,
                capture_output=True,
            )
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("max 72", bad.stderr)
        finally:
            body_path.unlink(missing_ok=True)
            body_file.unlink(missing_ok=True)

    def test_no_build_rejected_without_check(self) -> None:
        proc = subprocess.run(
            [
                str(TOOL_PATH),
                "--no-build",
                "--title",
                "docs: X",
                "--body-file",
                str(self.tmpdir / "none"),
            ],
            cwd=str(self.tmpdir),
            text=True,
            capture_output=True,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("--no-build is only allowed with --check", proc.stderr)

    def _add_feature_branch_commit(self) -> None:
        git(self.tmpdir, "checkout", "-b", "feat/notes")
        (self.tmpdir / "notes.md").write_text("hi\n", encoding="utf-8")
        git(self.tmpdir, "add", "notes.md")
        git(
            self.tmpdir,
            "commit",
            "-m",
            "docs: Add notes\n\nExplain why notes exist.\n\nVerified: checked file.",
        )

    def test_stdin_body_passes_check(self) -> None:
        self._add_feature_branch_commit()
        body = (
            "## Background\nDocs exist.\n\n"
            "## Problem\nNotes were missing.\n\n"
            "## Solution\nAdd notes.md.\n\n"
            "## Results\nVerified file exists.\n"
        )
        proc = subprocess.run(
            [
                str(TOOL_PATH),
                "--check",
                "--base",
                "main",
                "--title",
                "Add notes",
                "--body-file",
                "-",
            ],
            cwd=str(self.tmpdir),
            input=body,
            text=True,
            capture_output=True,
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("[OK]   PR description", proc.stdout)

    def test_stdin_body_empty_fails_validation(self) -> None:
        self._add_feature_branch_commit()
        proc = subprocess.run(
            [
                str(TOOL_PATH),
                "--check",
                "--base",
                "main",
                "--title",
                "Add notes",
                "--body-file",
                "-",
            ],
            cwd=str(self.tmpdir),
            input="",
            text=True,
            capture_output=True,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("PR description is empty", proc.stderr)


class TestPrivateBodyFile(unittest.TestCase):
    def test_materialize_body_file_is_private_unique_and_0600(self) -> None:
        body = "## Background\nA\n\n## Problem\nB\n\n## Solution\nC\n\n## Results\nD\n"
        first = make_pull.materialize_body_file(body)
        second = make_pull.materialize_body_file(body)
        try:
            self.assertNotEqual(first, second)
            self.assertEqual(first.read_text(encoding="utf-8"), body)
            self.assertEqual(second.read_text(encoding="utf-8"), body)
            for path in (first, second):
                self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        finally:
            first.unlink(missing_ok=True)
            second.unlink(missing_ok=True)


if __name__ == "__main__":
    unittest.main()

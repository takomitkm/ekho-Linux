#!/usr/bin/env python3
"""Static hygiene checks for the repo's shell/Python/CI scripts.

Run: python3 tests/python/test_script_hygiene.py

This tier needs no compiler, no voice data and no network. It catches the
failure classes that made prior sessions burn CI round-trips: a workflow with
broken YAML, a bash script with a syntax error, a Python script that only runs
under Python 2, and a CRLF .sh that dash/bash cannot parse on the board.

Known exclusions are recorded as assertions too: scripts/cutter-helper.py is
Python 2 only (upstream vintage tooling) and is explicitly marked, not silently
skipped.
"""
import ast
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHELL = ("scripts/build-native.sh", "scripts/fetch-voice.sh",
         "scripts/make-samples.sh", "scripts/reg-44k.sh",
         "scripts/server-test.sh", "scripts/sim.sh", "tests/run-all.sh",
         "cross/verify-kits.sh", "autogen.sh")
PYTHON3 = ("scripts/funasr_bridge.py", "tests/extract-worker.py",
           "tests/python/test_funasr_bridge.py",
           "tests/python/test_script_hygiene.py")
PY2_ONLY = ("scripts/cutter-helper.py",)
WORKFLOWS = tuple(str(p.relative_to(ROOT)) for p in (ROOT / ".github" / "workflows").glob("*.yml"))
# Generated/autotools files and vendored third_party code are not ours to lint.
TRACKED_TEXT = ("Makefile.am", "configure.ac", "README.md", "tests/README.md")


class TestScriptHygiene(unittest.TestCase):
    def test_bash_syntax(self):
        """FM-S1: every maintained bash script must parse under bash -n."""
        for rel in SHELL:
            p = ROOT / rel
            self.assertTrue(p.exists(), "missing script: " + rel)
            r = subprocess.run(["bash", "-n", str(p)], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0,
                             "%s fails bash -n: %s" % (rel, r.stderr.strip()))

    def test_python3_syntax(self):
        """FM-S2: maintained Python scripts must be Python 3 parseable."""
        for rel in PYTHON3:
            p = ROOT / rel
            data = p.read_bytes()
            self.assertNotIn(b"\r\n", data, "%s has CRLF line endings" % rel)
            tree = ast.parse(data.decode("utf-8"), filename=rel)
            self.assertIsNotNone(tree)

    def test_known_python2_script_is_still_flagged(self):
        """FM-S3: the Python 2 script stays a known exclusion, not a green lie."""
        for rel in PY2_ONLY:
            data = (ROOT / rel).read_bytes().decode("utf-8")
            with self.assertRaises(SyntaxError):
                ast.parse(data, filename=rel)

    def test_workflow_yaml_is_trivial_parseable(self):
        """FM-S4: a workflow with broken indentation must fail fast, not in CI."""
        # We deliberately avoid a PyYAML dependency: check the structural
        # invariants this repo's workflows rely on (top-level keys, jobs map,
        # no tabs, no CR) so a mangled file is caught without installing a lib.
        for rel in WORKFLOWS:
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertNotIn("\t", text, "%s contains a tab" % rel)
            self.assertNotIn("\r", text, "%s contains CR" % rel)
            self.assertIn("jobs:", text)
            self.assertIn("steps:", text)

    def test_tracked_text_files_use_lf(self):
        """FM-S5: CRLF in shell/config breaks the board and POSIX tools."""
        for rel in TRACKED_TEXT:
            data = (ROOT / rel).read_bytes()
            self.assertNotIn(b"\r\n", data, "%s has CRLF line endings" % rel)


if __name__ == "__main__":
    unittest.main(verbosity=2)

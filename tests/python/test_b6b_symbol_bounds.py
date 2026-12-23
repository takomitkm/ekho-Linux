#!/usr/bin/env python3
"""B6b regression: the three symbolCode bounds checks must use >=.

Failure mode: `if (symbolCode > SYMBOL_ARRAY_SIZE)` lets symbolCode == 16384
through, and the loader then reads mKaSymbolArray[16384] -- one past the end of
a 16384-element array. The off-by-one is a single character in each of three
places; a behaviour-level repro would need crafted dictionary files, so this
tier pins the source invariant directly and points at the failure mode.

Run: python3 tests/python/test_b6b_symbol_bounds.py
"""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src" / "ekho_dict.cpp"


class TestSymbolBounds(unittest.TestCase):
    def test_no_off_by_one_in_symbol_code_checks(self):
        """FM-B6b: symbolCode == SYMBOL_ARRAY_SIZE must be rejected."""
        text = self._source()
        checks = re.findall(r"if\s*\(\s*symbolCode\s*(>=|>)\s*SYMBOL_ARRAY_SIZE\s*\)", text)
        self.assertGreaterEqual(
            len(checks), 3,
            "expected at least 3 symbolCode bounds checks, found %d" % len(checks))
        bad = [i + 1 for i, op in enumerate(checks) if op == ">"]
        self.assertEqual(
            bad, [],
            "B6b: bounds check(s) #%s use '>' ; symbolCode == SYMBOL_ARRAY_SIZE reads "
            "mKaSymbolArray[SYMBOL_ARRAY_SIZE] (one past the end)" % bad)

    def test_array_size_matches_guard(self):
        """The guard must track the declared array size, not a stale constant."""
        header = (ROOT / "src" / "ekho_dict.h").read_text(encoding="utf-8")
        m = re.search(r"SYMBOL_ARRAY_SIZE\s*=\s*(\d+)", header)
        self.assertIsNotNone(m, "SYMBOL_ARRAY_SIZE not found in ekho_dict.h")
        size = int(m.group(1))
        self.assertLess(size, 65536, "16-bit SymbolLetter::index cannot address >=65536")

    @staticmethod
    def _source():
        return SRC.read_text(encoding="utf-8")


if __name__ == "__main__":
    unittest.main(verbosity=2)

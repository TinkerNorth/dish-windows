#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unit tests for scripts/generate_test_map.py."""
from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("generate_test_map", SCRIPT_DIR / "generate_test_map.py")
assert SPEC is not None and SPEC.loader is not None
gtm = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = gtm
SPEC.loader.exec_module(gtm)


class GenerateTestMapTests(unittest.TestCase):
    def _make_repo(self) -> Path:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        (root / "src" / "core").mkdir(parents=True)
        (root / "src" / "source" / "system").mkdir(parents=True)
        (root / "tests").mkdir(parents=True)
        (root / "scripts").mkdir(parents=True)

        (root / "src" / "core" / "Alpha.h").write_text("struct Alpha {};\n", encoding="utf-8")
        (root / "src" / "source" / "system" / "OsGlue.cpp").write_text("int f() { return 1; }\n", encoding="utf-8")
        (root / "tests" / "test_alpha.cpp").write_text(
            '#include "core/Alpha.h"\nTEST_CASE("a", "[a]") {}\nTEST_CASE("b", "[a]") {}\n',
            encoding="utf-8",
        )
        (root / "scripts" / "test-enumeration.json").write_text(
            json.dumps(
                {
                    "schema_version": 1,
                    "max_exemptions": 1,
                    "suite_overrides": {},
                    "exemptions": {"source/system/OsGlue": "Thin Win32 syscall wrapper."},
                }
            ),
            encoding="utf-8",
        )
        (root / "scripts" / "coverage-ratchet.json").write_text(
            json.dumps(
                {
                    "schema_version": 1,
                    "tiers": {
                        "tier0_pure_core": {
                            "include": ["^src/core/"],
                            "exclude": [],
                            "floors": {"line": 95.0, "branch": 90.0, "mcdc": 80.0},
                        },
                        "tier3_platform_glue": {
                            "include": ["^src/source/system/"],
                            "exclude": [],
                            "floors": {"line": 50.0},
                        },
                    },
                }
            ),
            encoding="utf-8",
        )
        return root

    def test_deterministic_generation_and_check_mode(self) -> None:
        root = self._make_repo()
        out = root / "docs" / "TEST_MAP.md"

        # --check fails when missing
        self.assertEqual(gtm.main(["--root", str(root), "--check"]), 1)

        # Generate twice -> byte-for-byte identical
        self.assertEqual(gtm.main(["--root", str(root)]), 0)
        first = out.read_text("utf-8")
        self.assertEqual(gtm.main(["--root", str(root)]), 0)
        second = out.read_text("utf-8")
        self.assertEqual(first, second)

        # Contains layer summary, hot-path matrix, and enumerated units with test count
        self.assertIn("Satellite `X-12` Input Send", first)
        self.assertIn("Moonlight `X-19` ENet Input Send", first)
        self.assertIn("`src/core/Alpha`", first)
        self.assertIn("`tests/test_alpha.cpp`", first)
        self.assertIn("| 2 |", first)
        self.assertIn("Thin Win32 syscall wrapper.", first)

        # --check passes when up to date
        self.assertEqual(gtm.main(["--root", str(root), "--check"]), 0)

        # --check fails when drifted
        out.write_text(first + "\nmanual drift\n", encoding="utf-8")
        self.assertEqual(gtm.main(["--root", str(root), "--check"]), 1)


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unit tests for scripts/check_coverage.py (fail-closed, anti-gaming, hysteresis, FileID filter)."""

from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any

SCRIPT_DIR = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("check_coverage", SCRIPT_DIR / "check_coverage.py")
assert SPEC is not None and SPEC.loader is not None
cov = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = cov
SPEC.loader.exec_module(cov)


def make_file(
    path: str,
    line_cov: int = 95,
    line_tot: int = 100,
    br_cov: int = 90,
    br_tot: int = 100,
    reg_cov: int = 92,
    reg_tot: int = 100,
    fn_cov: int = 10,
    fn_tot: int = 10,
    mcdc_cov: int = 16,
    mcdc_tot: int = 20,
    segments: list[list[Any]] | None = None,
    branches: list[list[Any]] | None = None,
) -> Any:
    return cov.FileCoverage(
        path=path,
        metrics={
            "line": cov.Counts(line_cov, line_tot),
            "branch": cov.Counts(br_cov, br_tot),
            "region": cov.Counts(reg_cov, reg_tot),
            "function": cov.Counts(fn_cov, fn_tot),
            "mcdc": cov.Counts(mcdc_cov, mcdc_tot),
        },
        segments=segments or [],
        branches=branches or [],
    )


def base_ratchet() -> dict[str, Any]:
    return {
        "schema_version": 1,
        "hysteresis_pct": 0.25,
        "min_diff_lines_for_gate": 4,
        "min_diff_branches_for_gate": 4,
        "auto_ratchet_nudge_delta_pct": 1.0,
        "max_coverage_exclusions": 0,
        "source_prefixes": ["src/"],
        "scan_roots": ["src"],
        "exclude_patterns": [],
        "path_guards": {
            "src/core/": ["line", "branch", "mcdc"],
        },
        "tiers": {
            "tier0_pure_core": {
                "include": ["^src/core/", "^src/architecture/"],
                "exclude": [],
                "floors": {"line": 90.0, "branch": 85.0, "region": 85.0, "function": 90.0, "mcdc": 70.0},
                "north_star": {"line": 95.0, "branch": 90.0, "region": 90.0, "function": 95.0, "mcdc": 80.0},
                "diff_floors": {"line": 90.0, "branch": 85.0},
            },
            "tier3_platform_glue": {
                "include": ["^src/source/usb/"],
                "exclude": [],
                "floors": {"line": 40.0},
                "north_star": {"line": 45.0},
                "diff_floors": {},
            },
        },
    }


class CheckCoverageTests(unittest.TestCase):
    def _tmp_repo(self, files: dict[str, str] | None = None, *, seed_clean_src: bool = True) -> Path:
        td = tempfile.TemporaryDirectory()
        self.addCleanup(td.cleanup)
        root = Path(td.name)
        entries = dict(files or {})
        if seed_clean_src and not any(k.startswith("src/") for k in entries):
            entries["src/core/CleanStub.cpp"] = "int cleanStub() { return 0; }\n"
        for rel, body in entries.items():
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(body, encoding="utf-8")
        return root

    def test_cli_fails_closed_on_missing_or_empty_ratchet_and_export(self) -> None:
        root = self._tmp_repo()
        empty_json = root / "empty.json"
        empty_json.write_text("", encoding="utf-8")
        valid_ratchet = root / "ratchet.json"
        valid_ratchet.write_text(json.dumps(base_ratchet()), encoding="utf-8")
        valid_export = root / "cov.json"
        valid_export.write_text(json.dumps({"data": []}), encoding="utf-8")

        self.assertEqual(
            cov.main(["--llvm-cov", str(root / "missing.json"), "--ratchet", str(valid_ratchet), "--repo-root", str(root)]),
            1,
        )
        self.assertEqual(
            cov.main(["--llvm-cov", str(valid_export), "--ratchet", str(root / "missing.json"), "--repo-root", str(root)]),
            1,
        )
        self.assertEqual(
            cov.main(["--llvm-cov", str(empty_json), "--ratchet", str(valid_ratchet), "--repo-root", str(root)]),
            1,
        )
        self.assertEqual(
            cov.main(["--llvm-cov", str(valid_export), "--ratchet", str(empty_json), "--repo-root", str(root)]),
            1,
        )
        self.assertEqual(
            cov.main(["--llvm-cov", str(valid_export), "--ratchet", str(valid_ratchet), "--repo-root", str(root)]),
            1,
        )

    def test_hysteresis_never_unlocks_on_net_addition_pr_with_shrinking_hunk(self) -> None:
        root = self._tmp_repo()
        ratchet = base_ratchet()
        # 89.80% is within 0.25% of 90.0% floor, so hysteresis would allow it ONLY on net deletion.
        files = [
            make_file("src/core/Foo.cpp", line_cov=898, line_tot=1000),
            make_file("src/source/usb/Glue.cpp", line_cov=50, line_tot=100, mcdc_cov=0, mcdc_tot=0),
        ]
        # Hunk 1 shrinks 2->1 (-1), hunk 2 adds 50 lines (+50): net delta is +49!
        diff = (
            "diff --git a/src/core/Foo.cpp b/src/core/Foo.cpp\n"
            "--- a/src/core/Foo.cpp\n"
            "+++ b/src/core/Foo.cpp\n"
            "@@ -1,2 +1,1 @@\n"
            "-a\n-b\n+a\n"
            "@@ -10,0 +10,50 @@\n"
        )
        changed, delta = cov.parse_unified_diff(diff)
        self.assertEqual(delta["src/core/Foo.cpp"], 49)
        rep = cov.evaluate(files, ratchet, root, changed_lines=changed, net_delta=delta)
        self.assertFalse(rep["ok"])
        self.assertTrue(any("tier0_pure_core" in e and "89.80%" in e for e in rep["errors"]))

    def test_hysteresis_unlocks_on_whole_file_deletion_in_tier(self) -> None:
        root = self._tmp_repo()
        ratchet = base_ratchet()
        files = [
            make_file("src/core/Foo.cpp", line_cov=898, line_tot=1000),
            make_file("src/source/usb/Glue.cpp", line_cov=50, line_tot=100, mcdc_cov=0, mcdc_tot=0),
        ]
        diff = (
            "diff --git a/src/core/Deleted.cpp b/src/core/Deleted.cpp\n"
            "--- a/src/core/Deleted.cpp\n"
            "+++ /dev/null\n"
            "@@ -1,50 +0,0 @@\n"
        )
        changed, delta = cov.parse_unified_diff(diff)
        self.assertEqual(delta["src/core/Deleted.cpp"], -50)
        rep = cov.evaluate(files, ratchet, root, changed_lines=changed, net_delta=delta)
        self.assertTrue(rep["ok"], msg=rep["errors"])
        self.assertTrue(any("hysteresis" in n for n in rep["notices"]))

    def test_llvm_branch_records_filter_non_zero_file_id_macro_expansions(self) -> None:
        # Line 10 has one real branch (file_id=0: both taken) and one macro expansion (file_id=2: untaken).
        segments = [[10, 1, 5, True, True, False], [11, 1, 0, False, False, False]]
        branches = [
            [10, 5, 10, 20, 3, 2, 0, 0, 0],  # FileID 0 -> 2/2 covered
            [10, 1, 10, 8, 0, 0, 2, 1, 0],   # FileID 2 -> must be ignored!
        ]
        _lc, _rh, bh = cov.extract_llvm_line_and_branch_hits(segments, branches)
        self.assertEqual(bh[10], (2, 2))

    def test_unclassified_file_and_zero_mcdc_and_exclusions_all_fail(self) -> None:
        root = self._tmp_repo(
            {
                "src/core/Clean.cpp": "// LCOV_EXCL_LINE\nint x = 1;\n",
            }
        )
        ratchet = base_ratchet()
        files = [
            make_file("src/core/Clean.cpp", mcdc_cov=0, mcdc_tot=0),
            make_file("src/unmapped/Mystery.cpp"),
            make_file("src/source/usb/Glue.cpp", line_cov=50, line_tot=100, mcdc_cov=0, mcdc_tot=0),
        ]
        rep = cov.evaluate(files, ratchet, root)
        self.assertFalse(rep["ok"])
        self.assertTrue(any("Unclassified first-party files" in e for e in rep["errors"]))
        self.assertTrue(any("mcdc.count == 0" in e for e in rep["errors"]))
        self.assertTrue(any("Coverage exclusion markers" in e for e in rep["errors"]))

    def test_diff_coverage_gates_tier0_and_skips_tier3(self) -> None:
        root = self._tmp_repo()
        ratchet = base_ratchet()
        # 4 changed lines in tier0, only 2 hit (50% < 90%); 4 changed lines in tier3, 0 hit (exempt!).
        t0_segs = [
            [1, 1, 1, True, True, False],
            [2, 1, 1, True, False, False],
            [3, 1, 0, True, False, False],
            [4, 1, 0, True, False, False],
            [5, 1, 0, False, False, False],
        ]
        t0_brs = [
            [1, 1, 1, 5, 1, 0, 0, 0, 0],
            [2, 1, 2, 5, 0, 0, 0, 0, 0],
        ]
        t3_segs = [
            [1, 1, 0, True, True, False],
            [5, 1, 0, False, False, False],
        ]
        files = [
            make_file("src/core/Foo.cpp", segments=t0_segs, branches=t0_brs),
            make_file("src/source/usb/Glue.cpp", line_cov=50, line_tot=100, mcdc_cov=0, mcdc_tot=0, segments=t3_segs),
        ]
        changed = {
            "src/core/Foo.cpp": {1, 2, 3, 4},
            "src/source/usb/Glue.cpp": {1, 2, 3, 4},
        }
        rep = cov.evaluate(files, ratchet, root, changed_lines=changed, net_delta={})
        self.assertFalse(rep["ok"])
        self.assertTrue(any("PR diff coverage for 'tier0_pure_core' line" in e for e in rep["errors"]))
        self.assertTrue(any("PR diff coverage for 'tier0_pure_core' branch" in e for e in rep["errors"]))
        self.assertFalse(any("tier3_platform_glue" in e for e in rep["errors"]))
        md = cov.render_markdown(rep)
        self.assertIn("### PR Diff Coverage", md)
        self.assertIn("### Gate Failures", md)

    def test_duplicate_header_branch_spans_merge_across_instantiations(self) -> None:
        # Multi-TU / template header instantiations emit identical (l1,c1,l2,c2)
        # branch records where one TU takes True and another takes False (or 0/0).
        branches = [
            [10, 5, 10, 20, 3, 0, 0, 0, 4],
            [10, 5, 10, 20, 0, 2, 0, 0, 4],
            [10, 5, 10, 20, 0, 0, 0, 0, 4],
            # Macro expansion from another FileID must still be excluded.
            [10, 5, 10, 20, 0, 0, 1, 2, 4],
        ]
        _, _, bhits = cov.extract_llvm_line_and_branch_hits([], branches)
        self.assertEqual(bhits[10], (2, 2))

    def test_q_object_zero_width_region_does_not_poison_declarations(self) -> None:
        # Qt's Q_OBJECT emits a zero-width region [25,5,25,5,0] whose segment never
        # closes before the next inline method at line 56. Non-executable declarations
        # on lines 26..55 must NOT be miscounted as uncovered diff lines.
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            cov_path = root / "cov.json"
            cov_path.write_text(
                json.dumps(
                    {
                        "data": [
                            {
                                "files": [
                                    {
                                        "filename": (root / "src/Network/Hub.h").as_posix(),
                                        "summary": {
                                            "lines": {"covered": 2, "count": 2},
                                            "branches": {"covered": 0, "count": 0},
                                            "regions": {"covered": 1, "count": 1},
                                            "functions": {"covered": 1, "count": 1},
                                            "mcdc": {"covered": 0, "count": 0},
                                        },
                                        "segments": [
                                            [25, 5, 0, True, True, False],
                                            [56, 5, 7, True, True, False],
                                            [57, 5, 7, True, False, False],
                                            [58, 1, 0, False, False, False],
                                        ],
                                        "branches": [],
                                    }
                                ],
                                "functions": [
                                    {
                                        "name": "Hub::tr",
                                        "filenames": [(root / "src/Network/Hub.h").as_posix()],
                                        "regions": [[25, 5, 25, 5, 0, 0, 0, 0]],
                                    },
                                    {
                                        "name": "Hub::allSet",
                                        "filenames": [(root / "src/Network/Hub.h").as_posix()],
                                        "regions": [[56, 5, 57, 20, 7, 0, 0, 0]],
                                    },
                                ],
                            }
                        ]
                    }
                ),
                encoding="utf-8",
            )
            files = cov.load_llvm_cov(cov_path, root)
            self.assertEqual(len(files), 1)
            lcounts, _, _ = cov.extract_llvm_line_and_branch_hits(
                files[0].segments, files[0].branches, files[0].code_lines
            )
            self.assertNotIn(25, lcounts)
            self.assertNotIn(30, lcounts)
            self.assertEqual(lcounts[56], 7)
            self.assertEqual(lcounts[57], 7)

    def test_missing_or_empty_scan_root_and_nonzero_exclusion_cap_fail_closed(self) -> None:
        files = [
            make_file("src/core/Foo.cpp"),
            make_file("src/source/usb/Glue.cpp", line_cov=50, line_tot=100, mcdc_cov=0, mcdc_tot=0),
        ]

        # 1. Missing scan_root fails closed.
        missing_root = self._tmp_repo(seed_clean_src=False)
        ratchet_missing = base_ratchet()
        ratchet_missing["scan_roots"] = ["nonexistent_src"]
        rep_missing = cov.evaluate(files, ratchet_missing, missing_root)
        self.assertFalse(rep_missing["ok"])
        self.assertTrue(any("does not exist" in e for e in rep_missing["errors"]))

        # 2. Existing scan_root with 0 matching C/C++ files fails closed.
        empty_src_root = self._tmp_repo({"src/README.txt": "not c++\n"}, seed_clean_src=False)
        rep_empty = cov.evaluate(files, base_ratchet(), empty_src_root)
        self.assertFalse(rep_empty["ok"])
        self.assertTrue(any("matched 0 source files" in e for e in rep_empty["errors"]))

        # 3. Empty scan_roots list fails closed.
        clean_root = self._tmp_repo()
        ratchet_empty_list = base_ratchet()
        ratchet_empty_list["scan_roots"] = []
        rep_empty_list = cov.evaluate(files, ratchet_empty_list, clean_root)
        self.assertFalse(rep_empty_list["ok"])
        self.assertTrue(any("scan_roots is empty" in e for e in rep_empty_list["errors"]))

        # 4. Raising max_coverage_exclusions in JSON above pinned 0 fails closed.
        ratchet_lax = base_ratchet()
        ratchet_lax["max_coverage_exclusions"] = 1
        rep_lax = cov.evaluate(files, ratchet_lax, clean_root)
        self.assertFalse(rep_lax["ok"])
        self.assertTrue(any("pinned ceiling 0" in e for e in rep_lax["errors"]))


if __name__ == "__main__":
    unittest.main()

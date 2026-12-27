#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
"""Code scanning holds the app's own code: build outputs and exact rule-id exclusions are pinned.

    python3 -m unittest discover -s scripts -p 'codeql_config_test.py' -t scripts
"""
import importlib.util
import json
import re
import subprocess
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FILTER_SPEC = importlib.util.spec_from_file_location("filter_sarif", ROOT / "scripts/filter-sarif.py")
filter_sarif = importlib.util.module_from_spec(FILTER_SPEC)
FILTER_SPEC.loader.exec_module(filter_sarif)

CONFIG_PATH = ROOT / ".github/codeql/codeql-config.yml"
CONFIG = CONFIG_PATH.read_text(encoding="utf-8")
WORKFLOW = (ROOT / ".github/workflows/codeql.yml").read_text(encoding="utf-8")
PRESETS = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
RELEASE_BUILD_DIR = next(
    p["binaryDir"].removeprefix("${sourceDir}/")
    for p in PRESETS["configurePresets"]
    if p["name"] == "release"
)
EXCLUDED_RULES = ("cpp/poorly-documented-function",)


def step(workflow, name):
    """The text of one step of the workflow, from its name to the next step's."""
    match = re.search(
        rf"^      - name: {re.escape(name)}\n(.*?)(?=^      - name: |\Z)",
        workflow,
        re.MULTILINE | re.DOTALL,
    )
    return match.group(1) if match else ""


def action_pin(step_text):
    match = re.search(r"uses: github/codeql-action/[a-z-]+@([0-9a-f]{40}) # (v[0-9.]+)", step_text)
    return match.groups() if match else None


def query_filters():
    """The text of the config's top-level `query-filters:` block, without its comments."""
    block = re.search(r"^query-filters:\n((?:[ \t].*\n|\n)*)", CONFIG + "\n", re.MULTILINE)
    lines = block.group(1).splitlines() if block else []
    return "\n".join(line for line in lines if line.strip() and not line.lstrip().startswith("#"))


def excluded_rule_ids():
    return re.findall(r"^\s+-\s+([a-z]+/[\w/-]+)\s*$", query_filters(), re.MULTILINE)


class CodeqlConfigTest(unittest.TestCase):
    def test_paths_ignore_names_release_build_dir_only(self):
        self.assertEqual([f"{RELEASE_BUILD_DIR}/**"], filter_sarif.ignored_paths(CONFIG))

    def test_release_build_dir_tracks_no_files(self):
        tracked = subprocess.run(
            ["git", "-C", str(ROOT), "ls-files", "--", RELEASE_BUILD_DIR],
            capture_output=True,
            text=True,
            check=True,
        ).stdout.split()
        self.assertEqual([], tracked)

    def test_exactly_expected_rules_are_excluded_by_id_only(self):
        keys = set(re.findall(r"^\s*(?:-\s+)?([A-Za-z.\-]+):", query_filters(), re.MULTILINE))
        self.assertEqual({"exclude", "id"}, keys)
        self.assertEqual(sorted(EXCLUDED_RULES), sorted(excluded_rule_ids()))


class FirstPartyUploadTest(unittest.TestCase):
    """paths-ignore does not filter a compiled language's results, so the workflow does."""

    INIT = "Initialize CodeQL"
    ANALYZE = "Perform CodeQL analysis"
    FILTER = "Keep first-party results only"
    UPLOAD = "Upload the first-party results"

    def test_init_uses_security_extended_and_quality_with_config(self):
        init = step(WORKFLOW, self.INIT)
        self.assertIn("queries: security-extended,security-and-quality", init)
        self.assertIn("config-file: ./.github/codeql/codeql-config.yml", init)

    def test_analyze_writes_sarif_without_uploading(self):
        analyze = step(WORKFLOW, self.ANALYZE)
        self.assertIn("uses: github/codeql-action/analyze@", analyze)
        self.assertRegex(analyze, r"(?m)^          upload: never$")
        self.assertRegex(analyze, r"(?m)^          output: sarif-results$")
        self.assertEqual(1, WORKFLOW.count("github/codeql-action/analyze@"))

    def test_results_pass_through_filter_sarif(self):
        filtered = step(WORKFLOW, self.FILTER)
        self.assertIn("scripts/filter-sarif.py", filtered)
        self.assertIn(".github/codeql/codeql-config.yml", filtered)
        self.assertIn("first-party.sarif", filtered)

    def test_only_filtered_results_are_uploaded(self):
        upload = step(WORKFLOW, self.UPLOAD)
        self.assertIn("uses: github/codeql-action/upload-sarif@", upload)
        self.assertRegex(upload, r"(?m)^          sarif_file: first-party\.sarif$")
        self.assertIn('category: "/language:${{ matrix.language }}"', upload)
        self.assertEqual(1, WORKFLOW.count("github/codeql-action/upload-sarif@"))

    def test_steps_run_in_order_with_single_action_pin(self):
        positions = [
            WORKFLOW.find(f"- name: {name}\n")
            for name in (self.INIT, self.ANALYZE, self.FILTER, self.UPLOAD)
        ]
        self.assertNotIn(-1, positions)
        self.assertEqual(sorted(positions), positions)
        pins = {action_pin(step(WORKFLOW, name)) for name in (self.INIT, self.ANALYZE, self.UPLOAD)}
        self.assertEqual(1, len(pins))
        self.assertNotIn(None, pins)


if __name__ == "__main__":
    unittest.main()

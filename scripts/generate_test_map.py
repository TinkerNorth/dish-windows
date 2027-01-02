#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Generate or verify deterministic docs/TEST_MAP.md from src/, tests/,
scripts/test-enumeration.json, and scripts/coverage-ratchet.json."""
from __future__ import annotations

import argparse
import importlib.util
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_ROOT = SCRIPT_DIR.parent

TEST_CASE_RE = re.compile(
    r"^\s*(?:TEST_CASE|SCENARIO|TEMPLATE_TEST_CASE|TEST_CASE_METHOD)\s*\("
    r"|^\s*function\s+test_\w+\s*\(",
    re.MULTILINE,
)

# Canonical Hot-Path Verification Matrix (Round 4 Wave C / STRUCTURE-AND-COVERAGE.md).
# Lock Law numbers match `tests/test_lock_laws.cpp` (Laws 1-14, 15 test cases) verbatim.
HOT_PATHS: list[tuple[str, str, str, str, str, str, str]] = [
    (
        "Satellite `X-12` Input Send",
        "`SDLGamepadBridge` / `GamepadInputProcessor` / `SlotRouter` -> `TurnQueue` -> `SatelliteClient` (UDP 9876)",
        "`DishLockLawTests` (`tests/test_lock_laws.cpp`: Laws 1, 3, 4, 5, 6, 9, 10, 14)",
        "`DishAllocLawTests` (`tests/test_allocation_laws.cpp`: Laws 7, 7b, 8, 8b, 10)",
        "`input_path_bench` `S1`-`S8` (`tools/bench/input_path_bench.cpp`)",
        "`DishFuzzCorpusTests` (`session_crypto`, `deep_link_codec` / `proto7`)",
        "MSVC ASan (`windows-ci.yml:asan`)",
    ),
    (
        "Moonlight `X-19` ENet Input Send",
        "`GamepadInputProcessor` / `SlotRouter` -> `TurnQueue` -> `MoonlightControlChannel` -> `FixedSlabPool` -> ENet",
        "`DishLockLawTests` (`tests/test_lock_laws.cpp`: Laws 7, 7b)",
        "`DishAllocLawTests` (`tests/test_allocation_laws.cpp`: Laws 4, 11)",
        "`input_path_bench` `S9`-`S10` (`tools/bench/input_path_bench.cpp`)",
        "`test_pure_core_properties.cpp` (`MoonlightSessionMachine`), `DishFuzzCorpusTests` (`moonlight_rtsp`)",
        "MSVC ASan (`windows-ci.yml:asan`)",
    ),
    (
        "USB Direct Raw-HID Input & Output",
        "`WinHidGateway` read loop / `WinHidCollection` / `UsbReportParsers` / `UsbHidLayout` / `OutputWorker` / `UsbOutputReports`",
        "`DishLockLawTests` (`tests/test_lock_laws.cpp`: Laws 1, 2, 13)",
        "`DishAllocLawTests` (`tests/test_allocation_laws.cpp`: Laws 6, 7)",
        "`input_path_bench` `S1`-`S8` (`tools/bench/input_path_bench.cpp`)",
        "`test_pure_core_properties.cpp` (`UsbPathMachine`), `DishFuzzCorpusTests` (`usb_hid_layout`)",
        "MSVC ASan (`windows-ci.yml:asan`)",
    ),
    (
        "Satellite Screen Video & Audio",
        "`ScreenViewer` / `LaneReceiver` / `FrameStore` / `ShardRebuild` / `Gf256` / `ScreenVideoSink` / `SoundDecoder` / `PlaybackBuffer` / `AudioRenderFeeder` / `SpeakerPlayoutEngine`",
        "`DishLockLawTests` (`tests/test_lock_laws.cpp`: Laws 3, 4, 5, 8, 11, 12)",
        "`DishAllocLawTests` (`tests/test_allocation_laws.cpp`: Laws 1, 2, 2b, 3, 5, 9)",
        "Zero-alloc + lock-free render-feeder & sink invariants (`test_screen_thread_a.cpp`)",
        "`test_pure_core_properties.cpp` (`ReplayWindow`, `Gf256`, `ShardRebuild`, `FrameStore`), `DishFuzzCorpusTests` (`screen_wire`)",
        "MSVC ASan (`windows-ci.yml:asan`)",
    ),
    (
        "Moonlight Video & Audio",
        "`MoonlightMediaReceiver` / `MoonlightVideoStream` / `MoonlightAudioStream` / `Gf256` SIMD / `MoonlightCrypto`",
        "`DishLockLawTests` (`tests/test_lock_laws.cpp`: Laws 7, 7b, 11, 12)",
        "`DishAllocLawTests` (`tests/test_allocation_laws.cpp`: Laws 2, 2b, 3, 4)",
        "Zero-alloc Vandermonde RS + AES-GCM/CBC decode invariants (`test_moonlight_video_stream.cpp`)",
        "`test_pure_core_properties.cpp` (`Gf256`), `DishFuzzCorpusTests` (`moonlight_rtp`)",
        "MSVC ASan (`windows-ci.yml:asan`)",
    ),
]


def _load_arch_module():
    spec = importlib.util.spec_from_file_location(
        "check_architecture", SCRIPT_DIR / "check-architecture.py"
    )
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def count_tests_in_file(path: Path) -> int:
    arch = _load_arch_module()
    return int(arch.count_test_cases_in_suite(path))


def _load_required_json(path: Path, label: str) -> dict:
    if not path.is_file():
        raise FileNotFoundError(f"Missing required {label}: {path}")
    raw = path.read_text("utf-8-sig").strip()
    if not raw:
        raise ValueError(f"Empty required {label}: {path}")
    data = json.loads(raw)
    if not isinstance(data, dict) or not data:
        raise ValueError(f"Required {label} must be a non-empty JSON object: {path}")
    return data


def tier_for_unit(rel_src_file: str, ratchet: dict) -> str:
    tiers = ratchet.get("tiers", {})
    for tier_name, spec in tiers.items():
        inc = spec.get("include", [])
        exc = spec.get("exclude", [])
        if any(re.search(p, rel_src_file) for p in inc) and not any(
            re.search(p, rel_src_file) for p in exc
        ):
            return tier_name
    return "unclassified"


def format_tier_floor(tier_name: str, ratchet: dict) -> str:
    spec = ratchet.get("tiers", {}).get(tier_name, {})
    floors = spec.get("floors", {})
    if not floors:
        return "-"
    parts: list[str] = []
    for key, label in (
        ("line", "L"),
        ("branch", "B"),
        ("region", "R"),
        ("function", "F"),
        ("mcdc", "MC/DC"),
    ):
        if key in floors:
            parts.append(f"{label}>={floors[key]:.1f}%")
    return ", ".join(parts) if parts else "-"


def render_test_map(root: Path) -> str:
    arch = _load_arch_module()
    units, auto_suites = arch.collect_unit_enumeration(root)

    enum_path = root / "scripts" / "test-enumeration.json"
    ratchet_path = root / "scripts" / "coverage-ratchet.json"
    manifest = _load_required_json(enum_path, "enumeration manifest")
    ratchet = _load_required_json(ratchet_path, "coverage ratchet")
    if not ratchet.get("tiers"):
        raise ValueError(f"Coverage ratchet must define non-empty 'tiers': {ratchet_path}")

    overrides: dict[str, list[str]] = manifest.get("suite_overrides", {})
    exemptions: dict[str, str] = manifest.get("exemptions", {})
    max_exemptions: int = int(manifest.get("max_exemptions", 0))
    if max_exemptions > arch.MAX_ENUMERATION_EXEMPTIONS:
        raise ValueError(
            f"test-enumeration.json max_exemptions ({max_exemptions}) exceeds pinned ceiling "
            f"{arch.MAX_ENUMERATION_EXEMPTIONS}"
        )
    if root.resolve() == DEFAULT_ROOT.resolve():
        present_layers = {arch.layer_of("src/" + files[0]) for files in units.values()}
        missing_layers = sorted(arch.REQUIRED_ENUMERATION_LAYERS - present_layers)
        if missing_layers:
            raise ValueError(
                f"Missing required src/ layer(s) while generating TEST_MAP.md: {', '.join(missing_layers)}"
            )

    test_count_cache: dict[str, int] = {}

    def suite_count(rel_test: str) -> int:
        if rel_test not in test_count_cache:
            test_count_cache[rel_test] = count_tests_in_file(root / rel_test)
        return test_count_cache[rel_test]

    rows: list[dict] = []
    layer_stats: dict[str, dict[str, object]] = defaultdict(
        lambda: {"total": 0, "mapped": 0, "exempt": 0, "tiers": set()}
    )

    for unit in sorted(units):
        rel_primary = "src/" + units[unit][0]
        layer = arch.layer_of(rel_primary)
        tier = tier_for_unit(rel_primary, ratchet)
        suites = sorted(set(auto_suites.get(unit, [])) | set(overrides.get(unit, [])))
        exemption = exemptions.get(unit, "")
        total_cases = sum(suite_count(s) for s in suites)

        st = layer_stats[layer]
        st["total"] = int(st["total"]) + 1
        if suites:
            st["mapped"] = int(st["mapped"]) + 1
        if exemption:
            st["exempt"] = int(st["exempt"]) + 1
        cast_tiers = st["tiers"]
        assert isinstance(cast_tiers, set)
        cast_tiers.add(tier)

        rows.append(
            {
                "unit": f"src/{unit}",
                "layer": layer,
                "tier": tier,
                "suites": suites,
                "test_count": total_cases,
                "floor": format_tier_floor(tier, ratchet),
                "exemption": exemption,
            }
        )

    total_units = len(rows)
    mapped_units = sum(1 for r in rows if r["suites"])
    exempt_units = sum(1 for r in rows if r["exemption"])

    lines: list[str] = [
        "# Dish Windows Test & Hot-Path Verification Map",
        "",
        "<!-- Generated by scripts/generate_test_map.py -- DO NOT EDIT BY HAND. -->",
        "<!-- Regenerate with: python -I scripts/generate_test_map.py -->",
        "<!-- Verified in CI via: python -I scripts/generate_test_map.py --check -->",
        "",
        f"- **Logical C/C++ units in `src/`:** {total_units}",
        f"- **Units mapped to test suites:** {mapped_units}",
        f"- **Reasoned exemptions:** {exempt_units} / {max_exemptions} (shrink-only budget)",
        "",
        "## 1. Architectural Layer Summary",
        "",
        "| Layer | Units | Mapped | Exempt | Coverage Tier(s) | Locked Floor(s) |",
        "| :--- | ---: | ---: | ---: | :--- | :--- |",
    ]

    for layer in sorted(layer_stats, key=lambda k: (arch.LAYER_RANK.get(k, 99), k)):
        st = layer_stats[layer]
        tiers = sorted(st["tiers"])  # type: ignore[arg-type]
        tier_str = ", ".join(f"`{t}`" for t in tiers)
        floor_str = "; ".join(f"`{t}`: {format_tier_floor(t, ratchet)}" for t in tiers)
        lines.append(
            f"| `{layer}` | {st['total']} | {st['mapped']} | {st['exempt']} | {tier_str} | {floor_str} |"
        )

    lines.extend(
        [
            "",
            "## 2. Hot-Path Verification Table",
            "",
            "| Hot Path | Critical Units | Lock Laws | Alloc Laws | Bench (`S1`-`S10`) | Property & Fuzz | Sanitizers |",
            "| :--- | :--- | :--- | :--- | :--- | :--- | :--- |",
        ]
    )
    for hp in HOT_PATHS:
        lines.append(f"| {hp[0]} | {hp[1]} | {hp[2]} | {hp[3]} | {hp[4]} | {hp[5]} | {hp[6]} |")

    lines.extend(
        [
            "",
            "## 3. Per-Layer Unit Enumeration",
            "",
            "| Unit | Layer | Tier | Suite(s) | Test Count | Tier Floor | Exemption |",
            "| :--- | :--- | :--- | :--- | ---: | :--- | :--- |",
        ]
    )
    for r in sorted(rows, key=lambda x: (arch.LAYER_RANK.get(x["layer"], 99), x["layer"], x["unit"])):
        if r["suites"]:
            if len(r["suites"]) <= 3:
                suite_str = ", ".join(f"`{s}`" for s in r["suites"])
            else:
                head = ", ".join(f"`{s}`" for s in r["suites"][:3])
                suite_str = f"{head} (+{len(r['suites']) - 3} more)"
        else:
            suite_str = "-"
        exempt_str = r["exemption"].replace("|", "\\|") if r["exemption"] else "-"
        lines.append(
            f"| `{r['unit']}` | `{r['layer']}` | `{r['tier']}` | {suite_str} | {r['test_count']} | {r['floor']} | {exempt_str} |"
        )

    lines.append("")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=DEFAULT_ROOT, help="Repository root")
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help="Output Markdown path (defaults to <root>/docs/TEST_MAP.md)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Exit non-zero if docs/TEST_MAP.md is missing or out of date",
    )
    args = parser.parse_args(argv)

    out_path = args.out if args.out is not None else (args.root / "docs" / "TEST_MAP.md")
    try:
        rendered = render_test_map(args.root)
    except (FileNotFoundError, ValueError, json.JSONDecodeError) as exc:
        print(f"generate_test_map: FAILED ({exc})", file=sys.stderr)
        return 1

    if args.check:
        if not out_path.is_file():
            print(f"generate_test_map: FAILED ({out_path} does not exist)", file=sys.stderr)
            return 1
        existing = out_path.read_text("utf-8")
        if existing != rendered:
            print(
                f"generate_test_map: FAILED ({out_path} is out of date; "
                "run `python -I scripts/generate_test_map.py`)",
                file=sys.stderr,
            )
            return 1
        print("generate_test_map: OK (docs/TEST_MAP.md is up to date).")
        return 0

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(rendered, encoding="utf-8", newline="\n")
    print(f"generate_test_map: wrote {out_path} ({len(rendered.splitlines())} lines).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

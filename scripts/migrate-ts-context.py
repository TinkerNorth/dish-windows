#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Deterministic XML context migration & 6-locale conservation gate for Qt .ts files (ERR-R4-W06).

Moves complete <message> XML subtrees (preserving <source>, <comment>, numerus="yes",
and all <numerusform> plural forms across ALL 6 catalogues including dish_en.ts 2-form
plurals and dish_bs.ts 3-form plurals) BEFORE invoking lupdate (>= 6.9) + seed-source-language.py,
then verifies 0 unfinished messages, 0 blank numerusforms, and 100% conservation of
pre-migration translations (minus explicitly declared deletions).
"""
from __future__ import annotations

import argparse
import copy
import json
import subprocess
import sys
import xml.etree.ElementTree as ET
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_CATALOGUES = [
    "translations/dish_en.ts",
    "translations/dish_bs.ts",
    "translations/dish_de.ts",
    "translations/dish_es.ts",
    "translations/dish_fr.ts",
    "translations/dish_pt_BR.ts",
]


def _message_translation_tuple(msg: ET.Element) -> tuple[str, ...]:
    tr = msg.find("translation")
    if tr is None:
        return ()
    forms = tr.findall("numerusform")
    if forms:
        return tuple((f.text or "") for f in forms)
    return (tr.text or "",)


def _snapshot_catalogue(ts_path: Path) -> Counter[tuple[str, str, tuple[str, ...]]]:
    tree = ET.parse(ts_path)
    root = tree.getroot()
    snap: Counter[tuple[str, str, tuple[str, ...]]] = Counter()
    for ctx in root.findall("context"):
        for msg in ctx.findall("message"):
            src_el = msg.find("source")
            cmt_el = msg.find("comment")
            source = (src_el.text or "") if src_el is not None else ""
            comment = (cmt_el.text or "") if cmt_el is not None else ""
            tr_tuple = _message_translation_tuple(msg)
            if any(part.strip() for part in tr_tuple):
                snap[(source, comment, tr_tuple)] += 1
    return snap


def _validate_catalogue_completeness(ts_path: Path) -> list[str]:
    tree = ET.parse(ts_path)
    root = tree.getroot()
    issues: list[str] = []
    for ctx in root.findall("context"):
        name_el = ctx.find("name")
        ctx_name = (name_el.text or "") if name_el is not None else "<unnamed>"
        for msg in ctx.findall("message"):
            src_el = msg.find("source")
            source = (src_el.text or "") if src_el is not None else ""
            tr = msg.find("translation")
            if tr is None:
                issues.append(f"{ts_path.name}: [{ctx_name}] missing <translation> for {source!r}")
                continue
            if tr.attrib.get("type") == "unfinished":
                issues.append(f"{ts_path.name}: [{ctx_name}] unfinished translation for {source!r}")
            forms = tr.findall("numerusform")
            if msg.attrib.get("numerus") == "yes" or forms:
                if not forms:
                    issues.append(f"{ts_path.name}: [{ctx_name}] empty numerusforms for {source!r}")
                for idx, form in enumerate(forms):
                    if not (form.text or "").strip():
                        issues.append(
                            f"{ts_path.name}: [{ctx_name}] blank numerusform[{idx}] for {source!r}"
                        )
            elif not (tr.text or "").strip():
                issues.append(f"{ts_path.name}: [{ctx_name}] blank translation for {source!r}")
    return issues


def _find_or_create_context(root: ET.Element, name: str) -> ET.Element:
    for ctx in root.findall("context"):
        name_el = ctx.find("name")
        if name_el is not None and name_el.text == name:
            return ctx
    ctx = ET.SubElement(root, "context")
    name_el = ET.SubElement(ctx, "name")
    name_el.text = name
    return ctx


def _message_key(msg: ET.Element) -> tuple[str, str]:
    src_el = msg.find("source")
    cmt_el = msg.find("comment")
    return ((src_el.text or "") if src_el is not None else "", (cmt_el.text or "") if cmt_el is not None else "")


def apply_moves_to_ts(ts_path: Path, moves: list[dict]) -> int:
    tree = ET.parse(ts_path)
    root = tree.getroot()
    copied = 0

    for rule in moves:
        from_ctx_name = rule["from_context"]
        to_ctx_name = rule["to_context"]
        move_all = bool(rule.get("all", False))
        wanted_sources = set(rule.get("sources", []))

        from_ctx = None
        for ctx in root.findall("context"):
            name_el = ctx.find("name")
            if name_el is not None and name_el.text == from_ctx_name:
                from_ctx = ctx
                break
        if from_ctx is None:
            continue

        to_ctx = _find_or_create_context(root, to_ctx_name)
        existing_keys = {_message_key(m) for m in to_ctx.findall("message")}

        for msg in from_ctx.findall("message"):
            src, _ = _message_key(msg)
            if not move_all and src not in wanted_sources:
                continue
            key = _message_key(msg)
            if key in existing_keys:
                continue
            to_ctx.append(copy.deepcopy(msg))
            existing_keys.add(key)
            copied += 1

    if copied > 0:
        ET.indent(tree, space="    ")
        xml_bytes = ET.tostring(root, encoding="utf-8", xml_declaration=False)
        header = b'<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n'
        ts_path.write_bytes(header + xml_bytes + b"\n")
    return copied


def run_lupdate_and_seed(root: Path, lupdate_exe: str, catalogues: list[Path]) -> None:
    ver = subprocess.run([lupdate_exe, "-version"], capture_output=True, text=True, check=True)
    ver_out = (ver.stdout + ver.stderr).strip()
    parts = [int(x) for x in ver_out.split()[-1].split(".")[:2]]
    if tuple(parts) < (6, 9):
        raise RuntimeError(f"lupdate >= 6.9 required, found {ver_out}")

    for ts in catalogues:
        subprocess.run(
            [lupdate_exe, "-locations", "none", "-no-obsolete", "src", "-ts", str(ts)],
            cwd=root,
            check=True,
        )

    en_ts = root / "translations" / "dish_en.ts"
    if en_ts.exists():
        subprocess.run(
            [sys.executable, str(root / "scripts" / "seed-source-language.py"), str(en_ts)],
            cwd=root,
            check=True,
        )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path, help="JSON migration manifest")
    parser.add_argument("--lupdate", required=True, help="Path to lupdate (>= 6.9)")
    parser.add_argument("--root", type=Path, default=ROOT, help="Repository root")
    args = parser.parse_args(argv)

    data = json.loads(args.manifest.read_text("utf-8"))
    moves: list[dict] = data.get("moves", [])
    expected_deletions: list[dict] = data.get("expected_deletions", [])
    deleted_sources = {(d["source"], d.get("comment", "")) for d in expected_deletions}

    catalogues = [args.root / rel for rel in DEFAULT_CATALOGUES]
    before_snaps = {ts: _snapshot_catalogue(ts) for ts in catalogues}

    for ts in catalogues:
        copied = apply_moves_to_ts(ts, moves)
        print(f"{ts.name}: copied {copied} message(s) to target context(s)")

    run_lupdate_and_seed(args.root, args.lupdate, catalogues)

    errors: list[str] = []
    for ts in catalogues:
        errors.extend(_validate_catalogue_completeness(ts))
        after = _snapshot_catalogue(ts)
        for key, before_count in before_snaps[ts].items():
            src, cmt, _ = key
            if (src, cmt) in deleted_sources:
                continue
            after_count = after.get(key, 0)
            if after_count < before_count:
                errors.append(
                    f"{ts.name}: LOST translation for source={src!r} comment={cmt!r} "
                    f"(before={before_count}, after={after_count})"
                )

    if errors:
        for e in errors:
            print(f"[MIGRATE-TS] {e}", file=sys.stderr)
        return 1

    print(f"migrate-ts-context: OK (all {len(catalogues)} catalogues complete and conserved).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

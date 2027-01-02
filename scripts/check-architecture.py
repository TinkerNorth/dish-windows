#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unified Round-4 fail-fast architectural, layering & lifetime guard for dish-windows and dish-linux."""
from __future__ import annotations

import argparse
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

DEFAULT_ROOT = Path(__file__).resolve().parent.parent

LAYER_RANK: dict[str, int] = {
    "architecture": 0,
    "core": 1,
    "Models": 2,
    "Util": 2,
    "repository": 3,
    "source": 4,
    "Network": 4,
    "Input": 4,
    "update": 4,
    "composer": 5,
    "app": 6,
    "src_root": 6,
    "UI": 7,
    "qml": 7,
    "main": 8,
}

CAPS: dict[str, int] = {
    "composer_cpp": 600,
    "composer_h": 300,
    "qml_cpp": 600,
    "qml_h": 300,
    "qml_page": 550,
}
FACADE_PROP_CAP = 25
FACADE_INVOKABLE_CAP = 40

INC_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')
QT_HDR_RE = re.compile(r"^(?:Q[A-Z]|Qt[A-Z]|q[a-z]+(?:global|qml|object|string|variant)\.h)")
CORE_QT_TOKEN_RE = re.compile(
    r"\b(?:QString|QStringList|QLatin1StringView|QLatin1String|QLatin1Char|QChar"
    r"|QList|QHash|QSet|QMap|QByteArray|QVariant|QVariantMap|QVariantList"
    r"|QObject|QPointer|QTimer|QJsonDocument|QJsonObject|QJsonArray|QJsonValue"
    r"|QUrl|QColor|QImage|QWindow|QScreen|QSettings|QFile|QDir"
    r"|qint8|qint16|qint32|qint64|quint8|quint16|quint32|quint64|qsizetype)\b"
)
COMPOSER_BAN_RE = re.compile(
    r"\b(QVariantMap|QVariantList|QVariant|QQml\w*|QQuick\w*|QSG\w*"
    r"|QGuiApplication|QScreen|QWindow|QColor|QImage|QNetworkAccessManager"
    r"|QSettings|QProcess|QDBusConnection|Q_PROPERTY|Q_INVOKABLE"
    r"|QT_TR(?:_NOOP|ANSLATE_NOOP))\b"
    r"|\b(?:QObject::)?tr\s*\(|QCoreApplication::translate\s*\(|::socket\s*\("
)
QML_IO_BAN_RE = re.compile(
    r"\b(QSettings|QProcess|QDBusConnection|QNetworkAccessManager"
    r"|QTcpSocket|QUdpSocket|QFutureWatcher)\b|::socket\s*\("
)
TR_RE = re.compile(
    r"\b(?:QObject::)?tr\s*\(|QCoreApplication::translate\s*\(|\bQT_TR(?:_NOOP|ANSLATE_NOOP)\b"
)
ASYNC_CALL_RE = re.compile(
    r"(?:(?:wifi_|moonlight_|http_|parallelProbe_|transport_)\s*->\s*\w+"
    r"|(?:wifi|moonlight|http|transport)\(\)\s*->\s*\w+"
    r"|QTimer::singleShot)\s*\("
)

# ARCH-9: where a class declares or defines what hands out the real PC. Any other mention takes it.
REAL_PC = "ofThisPc"
REAL_PC_OFFER_RE = re.compile(
    rf"static\s+[\w:<>]+\s+{REAL_PC}\(\);|^[\w:<>]+\s+[\w:]+::{REAL_PC}\(\)\s*\{{"
)

# ARCH-9b (WIN-23): Real Windows OS/hardware adapters may only be instantiated
# in tests/ inside their dedicated contract test file — never assembled by hand
# in generic test harnesses or unit tests.
REAL_OS_ADAPTER_CONTRACT_TESTS: dict[str, set[str]] = {
    "WinHidGateway": {"tests/test_win_hid_gateway.cpp"},
    "ScreenMediaViewerAdapter": {
        "tests/test_screen_media_viewer_adapter.cpp",
        "tests/test_screen_windows_media.cpp",
    },
    "WinSystemMediaControlsAdapter": {"tests/test_screen_media_viewer_adapter.cpp"},
    "WindowsMachineAnchor": {"tests/test_install_identity.cpp"},
    "WindowsRunKeyStartupGateway": {"tests/test_startup_registration.cpp"},
    "Win32TaskbarGateway": {"tests/test_taskbar_presentation.cpp"},
    "WindowsPowerSleepMonitor": {"tests/test_windows_power_sleep_monitor.cpp"},
    "SetThreadExecutionStateInhibitor": {"tests/test_set_thread_execution_state_inhibitor.cpp"},
    "SdlAudioGateway": set(),
    "HttpControllerDbGateway": {"tests/test_controller_db_gateway.cpp"},
    "SentryCrashReportingBackend": {"tests/test_crash_reporting.cpp"},
    "WindowsSchedulerGateway": {"tests/test_thread_priority.cpp"},
}
_REAL_OS_ADAPTER_RE = re.compile(
    r"\b(" + "|".join(sorted(REAL_OS_ADAPTER_CONTRACT_TESTS)) + r")\b"
)
_CPP_FWD_DECL_RE = re.compile(r"^\s*(?:class|struct)\s+\w+\s*;\s*$")

# ARCH-10: what asks Windows for a proxy, made in src/. A socket to a host in the house has one
# maker, which keeps it off the proxy; these make requests to the internet, which go through one.
LAN_SOCKET = "src/source/net/LanSocket.h"
INTERNET_GATEWAYS = {"src/source/controllerdb/ControllerDbGateway.cpp", "src/update/HttpGateways.cpp"}
PROXIED_SOCKET_RE = re.compile(
    r"\b(?:QTcpSocket|QSslSocket|QUdpSocket|QNetworkAccessManager"
    r"|QAbstractSocket|QTcpServer|QSslServer|QWebSocket)\b"
)
_SOCKET_INCLUDE_RE = re.compile(r"^\s*#\s*include\b")
_SOCKET_FWD_DECL_RE = re.compile(r"^\s*class\s+" + PROXIED_SOCKET_RE.pattern + r"\s*;\s*$")
_SOCKET_PTR_REF_SCOPE_RE = re.compile(r"^\s*(?:(?:const\s+)?(?:\*|&)|::)")
_SOCKET_WRAPPER_BEFORE_RE = re.compile(
    r"\b(?:unique_ptr|shared_ptr|QPointer|lanSocket)\s*<\s*(?:const\s+)?$"
)
_SOCKET_WRAPPER_AFTER_RE = re.compile(r"^\s*(?:const\s*)?>")
PROXY_POLICY_RE = re.compile(r"\bQNetworkProxy(?:Factory)?\s*::|\bsetProxy(?:Factory)?\s*\(")

# ARCH-12: One owner of this install's identity (X-1 / WIN-10).
# Install-identity keys may only be referenced by repository/InstallIdentity (and declared in
# repository/SettingsKeys.h); the Windows machine anchor primitives belong to WindowsMachineAnchor.
INSTALL_IDENTITY_OWNERS = {
    "src/repository/InstallIdentity.h",
    "src/repository/InstallIdentity.cpp",
    "src/repository/SettingsKeys.h",
}
MACHINE_ANCHOR_OWNERS = {
    "src/source/system/WindowsMachineAnchor.h",
    "src/source/system/WindowsMachineAnchor.cpp",
}
INSTALL_IDENTITY_CONST_RE = re.compile(
    r"\b(?:kDeviceIdKey|kInstallMachineKey|kMoonlightUniqueIdKey"
    r"|kMoonlightCertKey|kMoonlightKeyKey)\b"
)
INSTALL_IDENTITY_EXACT_KEYS = frozenset(
    {
        "install_machine",
        "moonlight_uniqueid",
        "moonlight_cert_pem",
        "moonlight_key_pem",
    }
)
MACHINE_ANCHOR_EXACT_KEYS = frozenset(
    {
        "MachineGuid",
        "install-anchor",
        r"SOFTWARE\Microsoft\Cryptography",
    }
)
QSETTINGS_TOKEN_RE = re.compile(r"\bQSettings\b")
_QT_STR_WRAPPER_PREFIX = (
    r"(?:(?:QStringLiteral|QLatin1StringView|QLatin1String|"
    r"QString::fromLatin1|QString::fromUtf8|QString|QAnyStringView)\s*\(\s*)?"
)
DEVICE_ID_QSETTINGS_CALL_PREFIX_RE = re.compile(
    r"(?:\.|->)\s*(?:value|setValue|remove|contains)\s*\(\s*" + _QT_STR_WRAPPER_PREFIX + r"$",
    re.DOTALL,
)
DEVICE_ID_CONST_DECL_PREFIX_RE = re.compile(
    r"(?:constexpr|const|static)\b[^;{}]*\b[A-Za-z_]\w*\s*(?:=|\{)\s*"
    + _QT_STR_WRAPPER_PREFIX
    + r"$",
    re.DOTALL,
)
_HEX_DIGIT_CHARS = frozenset("0123456789abcdefABCDEF")
_RAW_DELIM_INVALID = frozenset("()\\ \t\r\n\v\f")


def _match_raw_string_prefix(text: str, pos: int) -> tuple[int, str] | None:
    """If `text[pos:]` begins a C++11 raw string literal, return `(content_start, delimiter)`."""
    n = len(text)
    r_pos = pos
    if text[pos] == "R":
        if pos > 0 and (text[pos - 1].isalnum() or text[pos - 1] == "_"):
            return None
    elif text[pos] in ("u", "U", "L"):
        if pos > 0 and (text[pos - 1].isalnum() or text[pos - 1] == "_"):
            return None
        if text[pos] == "u" and pos + 2 < n and text[pos + 1] == "8" and text[pos + 2] == "R":
            r_pos = pos + 2
        elif pos + 1 < n and text[pos + 1] == "R":
            r_pos = pos + 1
        else:
            return None
    else:
        return None

    if r_pos + 1 >= n or text[r_pos + 1] != '"':
        return None
    j = r_pos + 2
    delim_chars: list[str] = []
    while j < n and text[j] != "(":
        if text[j] in _RAW_DELIM_INVALID or len(delim_chars) > 16:
            return None
        delim_chars.append(text[j])
        j += 1
    if j >= n or text[j] != "(":
        return None
    return (j + 1, "".join(delim_chars))


def strip_comments_and_strings(text: str) -> list[str]:
    """Replace comments & string contents with spaces while preserving exact line count.

    Handles C++14 digit separators (e.g. `15'000`, `0xFF'FF`) and C++11 raw string literals
    (e.g. `R"(...)"`, `R"delim(...)delim"`).
    """
    out: list[str] = []
    i, n = 0, len(text)
    in_block = False
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_block:
            if ch == "*" and nxt == "/":
                out.extend([" ", " "])
                in_block = False
                i += 2
            else:
                out.append("\n" if ch == "\n" else " ")
                i += 1
            continue

        if ch == "/" and nxt == "*":
            out.extend([" ", " "])
            in_block = True
            i += 2
            continue

        if ch == "/" and nxt == "/":
            while i < n and text[i] != "\n":
                out.append(" ")
                i += 1
            continue

        if ch in ("R", "u", "U", "L"):
            raw_match = _match_raw_string_prefix(text, i)
            if raw_match is not None:
                content_start, delim = raw_match
                closing = f"){delim}\""
                end_idx = text.find(closing, content_start)
                stop = n if end_idx == -1 else end_idx + len(closing)
                out.append('"')
                for k in range(i + 1, stop - 1 if end_idx != -1 else stop):
                    out.append("\n" if text[k] == "\n" else " ")
                if end_idx != -1:
                    out.append('"')
                i = stop
                continue

        if ch == "'" and i > 0 and i + 1 < n:
            if text[i - 1] in _HEX_DIGIT_CHARS and text[i + 1] in _HEX_DIGIT_CHARS:
                out.append(ch)
                i += 1
                continue

        if ch in ('"', "'"):
            quote = ch
            out.append(quote)
            i += 1
            while i < n and text[i] != quote:
                if text[i] == "\\" and i + 1 < n:
                    out.append("\n" if text[i + 1] == "\n" else " ")
                    out.append(" ")
                    i += 2
                elif text[i] == "\n":
                    out.append("\n")
                    i += 1
                else:
                    out.append(" ")
                    i += 1
            if i < n:
                out.append(quote)
                i += 1
            continue

        out.append(ch)
        i += 1
    return "".join(out).splitlines()


def extract_balanced_parens(code: str, open_paren_idx: int) -> str:
    """Return text inside balanced `(...)` starting at `open_paren_idx`."""
    n = len(code)
    if open_paren_idx >= n or code[open_paren_idx] != "(":
        return ""
    depth = 0
    i = open_paren_idx
    while i < n:
        ch = code[i]
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return code[open_paren_idx + 1 : i]
        i += 1
    return code[open_paren_idx + 1 :]


def _split_top_level_commas(text: str) -> list[str]:
    parts: list[str] = []
    cur: list[str] = []
    paren = brace = bracket = angle = 0
    for ch in text:
        if ch == "(":
            paren += 1
        elif ch == ")" and paren > 0:
            paren -= 1
        elif ch == "{":
            brace += 1
        elif ch == "}" and brace > 0:
            brace -= 1
        elif ch == "[":
            bracket += 1
        elif ch == "]" and bracket > 0:
            bracket -= 1
        elif ch == "<":
            angle += 1
        elif ch == ">" and angle > 0:
            angle -= 1
        elif ch == "," and paren == 0 and brace == 0 and bracket == 0 and angle == 0:
            parts.append("".join(cur))
            cur = []
            continue
        cur.append(ch)
    parts.append("".join(cur))
    return parts


def _capture_list_is_unsafe(capture_body: str) -> bool:
    for clause in _split_top_level_commas(capture_body):
        c = clause.strip()
        if not c:
            continue
        if c == "=" or c == "&" or c == "this" or c == "*this":
            return True
        if c.startswith("&"):
            return True
    return False


def has_unsafe_async_capture(arg_text: str) -> bool:
    """Detect raw `[this]`, `[=]`, `[&]`, or `[&var]` lambda captures inside an async call."""
    n = len(arg_text)
    i = 0
    while i < n:
        if arg_text[i] != "[":
            i += 1
            continue
        # Skip subscripting like `arr[i]` (preceded by identifier, `)`, `]`, or literal).
        prev_idx = i - 1
        while prev_idx >= 0 and arg_text[prev_idx].isspace():
            prev_idx -= 1
        if prev_idx >= 0 and (arg_text[prev_idx].isalnum() or arg_text[prev_idx] in "_)]"):
            i += 1
            continue
        # Skip C++ attributes `[[...]]`.
        if i + 1 < n and arg_text[i + 1] == "[":
            end_attr = arg_text.find("]]", i + 2)
            i = n if end_attr == -1 else end_attr + 2
            continue
        # Parse matching `]`.
        depth = 0
        j = i
        while j < n:
            if arg_text[j] == "[":
                depth += 1
            elif arg_text[j] == "]":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        if j >= n:
            break
        # Verify this `[...]` is a lambda introducer (followed by `(`, `{`, `<`, `mutable`, `constexpr`, `noexcept`, `->`, `static`).
        after = arg_text[j + 1 :].lstrip()
        is_lambda = bool(
            after.startswith(("(", "{", "<", "->"))
            or re.match(r"^(?:mutable|constexpr|consteval|noexcept|static)\b", after)
        )
        if is_lambda and _capture_list_is_unsafe(arg_text[i + 1 : j]):
            return True
        i = j + 1
    return False


def find_unsafe_async_lines(code_lines: list[str]) -> list[int]:
    """Return 1-based line numbers of async calls containing unsafe lambda captures."""
    joined = "\n".join(code_lines)
    bad_lines: list[int] = []
    for m in ASYNC_CALL_RE.finditer(joined):
        open_paren = m.end() - 1
        args_text = extract_balanced_parens(joined, open_paren)
        if has_unsafe_async_capture(args_text):
            lineno = joined.count("\n", 0, m.start()) + 1
            bad_lines.append(lineno)
    return bad_lines


def layer_of(rel: str) -> str:
    if rel == "src/main.cpp":
        return "main"
    parts = rel.split("/")
    return "src_root" if len(parts) == 2 else parts[1]


def natural_loc_cap(rel: str, lay: str, p: Path) -> int | None:
    if lay == "composer" and p.suffix == ".cpp":
        return CAPS["composer_cpp"]
    if lay == "composer" and p.suffix == ".h":
        return CAPS["composer_h"]
    if lay == "qml" and p.suffix == ".cpp" and (
        p.stem.endswith("ViewModel") or p.stem.endswith("Controller")
    ):
        return CAPS["qml_cpp"]
    if lay == "qml" and p.suffix == ".h" and (
        p.stem.endswith("ViewModel") or p.stem.endswith("Controller")
    ):
        return CAPS["qml_h"]
    if lay == "qml" and p.suffix == ".qml" and "/kit/" not in rel:
        return CAPS["qml_page"]
    return None


def tarjan_sccs(graph: dict[str, set[str]]) -> list[list[str]]:
    index, stack, on_stack = 0, [], set()
    indices: dict[str, int] = {}
    lowlink: dict[str, int] = {}
    sccs: list[list[str]] = []

    def strongconnect(v: str) -> None:
        nonlocal index
        indices[v] = lowlink[v] = index
        index += 1
        stack.append(v)
        on_stack.add(v)
        for w in sorted(graph.get(v, ())):
            if w not in indices:
                strongconnect(w)
                lowlink[v] = min(lowlink[v], lowlink[w])
            elif w in on_stack:
                lowlink[v] = min(lowlink[v], indices[w])
        if lowlink[v] == indices[v]:
            comp: list[str] = []
            while True:
                w = stack.pop()
                on_stack.remove(w)
                comp.append(w)
                if w == v:
                    break
            if len(comp) > 1:
                sccs.append(sorted(comp))

    for node in sorted(graph):
        if node not in indices:
            strongconnect(node)
    return sccs


def takers_of_the_real_pc(root: Path) -> list[str]:
    """ARCH-9: only main() takes the PC it runs on; a test or a tool brings stand-ins."""
    errors: list[str] = []
    for p in sorted(q for folder in ("src", "tests", "tools") if (root / folder).exists() for q in (root / folder).rglob("*")):
        rel = str(p.relative_to(root)).replace("\\", "/")
        if p.suffix not in {".h", ".hpp", ".cpp", ".c"} or rel == "src/main.cpp":
            continue
        text = p.read_text("utf-8", errors="replace")
        if REAL_PC not in text:
            continue
        for lineno, code in enumerate(strip_comments_and_strings(text), 1):
            if REAL_PC in code and not REAL_PC_OFFER_RE.search(code):
                errors.append(f"[ARCH-9] {rel}:{lineno}: {REAL_PC}() is for src/main.cpp alone")
    return errors


def real_os_adapters_in_tests(root: Path) -> list[str]:
    """ARCH-9b (WIN-23): forbid direct use of concrete Windows OS adapters in tests/
    outside each adapter's dedicated contract test file."""
    tests_dir = root / "tests"
    if not tests_dir.exists():
        return []
    errors: list[str] = []
    for p in sorted(tests_dir.rglob("*")):
        if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c"}:
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        raw = p.read_text("utf-8", errors="replace")
        if not _REAL_OS_ADAPTER_RE.search(raw):
            continue
        for lineno, code in enumerate(strip_comments_and_strings(raw), 1):
            if _SOCKET_INCLUDE_RE.match(code) or _CPP_FWD_DECL_RE.match(code):
                continue
            for m in _REAL_OS_ADAPTER_RE.finditer(code):
                adapter = m.group(1)
                allowed = REAL_OS_ADAPTER_CONTRACT_TESTS[adapter]
                if rel not in allowed:
                    allowed_str = ", ".join(sorted(allowed))
                    errors.append(
                        f"[ARCH-9b] {rel}:{lineno}: real OS adapter '{adapter}' may only be used "
                        f"in its dedicated contract test ({allowed_str}); inject a fake instead"
                    )
    return errors


def _camel_to_snake(name: str) -> str:
    s1 = re.sub(r"(.)([A-Z][a-z]+)", r"\1_\2", name)
    return re.sub(r"([a-z0-9])([A-Z])", r"\1_\2", s1).lower()


def collect_unit_enumeration(
    root: Path,
) -> tuple[dict[str, list[str]], dict[str, list[str]]]:
    """Return `(units_to_src_files, auto_matched_unit_to_test_files)` under `root`."""
    src = root / "src"
    tests_dir = root / "tests"
    units: dict[str, list[str]] = defaultdict(list)
    if src.exists():
        for p in sorted(src.rglob("*")):
            if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c"}:
                continue
            rel = str(p.relative_to(src)).replace("\\", "/")
            stem = str(Path(rel).with_suffix("")).replace("\\", "/")
            units[stem].append(rel)

    auto_suites: dict[str, set[str]] = defaultdict(set)
    if tests_dir.exists():
        test_files = sorted(
            p
            for p in tests_dir.rglob("*")
            if p.is_file()
            and p.suffix in {".cpp", ".h"}
            and (p.name.startswith("test_") or p.name.startswith("tst_"))
        )
        test_by_stem = {
            tf.stem: str(tf.relative_to(root)).replace("\\", "/") for tf in test_files
        }
        inc_local_re = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)
        for tf in test_files:
            rel_tf = str(tf.relative_to(root)).replace("\\", "/")
            txt = tf.read_text("utf-8", errors="replace")
            for m in inc_local_re.finditer(txt):
                hdr_stem = str(Path(m.group(1)).with_suffix("")).replace("\\", "/")
                if hdr_stem in units:
                    auto_suites[hdr_stem].add(rel_tf)
                else:
                    suffix = "/" + hdr_stem
                    for u in units:
                        if u.endswith(suffix):
                            auto_suites[u].add(rel_tf)

        for u in units:
            cand = "test_" + _camel_to_snake(Path(u).name)
            if cand in test_by_stem:
                auto_suites[u].add(test_by_stem[cand])

    return (
        {k: sorted(v) for k, v in sorted(units.items())},
        {k: sorted(v) for k, v in sorted(auto_suites.items())},
    )


# ARCH-13 pinned ceilings & canonical required layers in Python code so JSON-only
# edits cannot weaken the exemption budget or drop an entire architectural layer.
MAX_ENUMERATION_EXEMPTIONS = 25
REQUIRED_ENUMERATION_LAYERS: frozenset[str] = frozenset(
    {
        "architecture",
        "core",
        "Models",
        "Util",
        "repository",
        "Input",
        "Network",
        "source",
        "update",
        "composer",
        "app",
        "UI",
        "qml",
        "main",
    }
)
_SUITE_ALLOWED_SUFFIXES = {".cpp", ".cc", ".cxx", ".qml", ".py"}
_TEST_CASE_RE = re.compile(
    r"^\s*(?:TEST_CASE|SCENARIO|TEMPLATE_TEST_CASE|TEST_CASE_METHOD)\s*\("
    r"|^\s*function\s+test_\w+\s*\("
    r"|^\s*def\s+test_\w+\s*\(",
    re.MULTILINE,
)
_QUICK_TEST_MAIN_RE = re.compile(r"\bQUICK_TEST_MAIN(?:_WITH_SETUP)?\s*\(")


def count_test_cases_in_suite(path: Path) -> int:
    """Count recognized test cases in a suite file.

    For Qt Quick Test C++ runner files (`QUICK_TEST_MAIN` / `QUICK_TEST_MAIN_WITH_SETUP`),
    also counts `function test_*()` cases across sibling `tst_*.qml` files.
    """
    if not path.is_file():
        return 0
    txt = path.read_text("utf-8", errors="replace")
    count = len(_TEST_CASE_RE.findall(txt))
    if path.suffix in {".cpp", ".cc", ".cxx"} and _QUICK_TEST_MAIN_RE.search(txt):
        for qml in sorted(path.parent.glob("tst_*.qml")):
            if qml.is_file():
                count += len(_TEST_CASE_RE.findall(qml.read_text("utf-8", errors="replace")))
    return count


def unit_test_enumeration(
    root: Path,
    enum_path: Path | None = None,
    *,
    require_all_layers: bool | None = None,
) -> list[str]:
    """ARCH-13: every logical C/C++ unit in src/ must map to a concrete test suite
    or carry a reasoned, shrink-only exemption in scripts/test-enumeration.json."""
    tests_dir = root / "tests"
    if enum_path is None:
        enum_path = root / "scripts" / "test-enumeration.json"
    if require_all_layers is None:
        require_all_layers = root.resolve() == DEFAULT_ROOT.resolve()
    if not enum_path.exists():
        # Small synthetic repos in architecture guard unit tests omit tests/ and
        # test-enumeration.json; fail closed on the real repo or whenever tests/ has files.
        if require_all_layers or (tests_dir.exists() and any(tests_dir.rglob("*"))):
            return [
                f"[ARCH-13] missing unit-test enumeration manifest: "
                f"{str(enum_path.relative_to(root)).replace(chr(92), '/')}"
            ]
        return []

    try:
        manifest = json.loads(enum_path.read_text("utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        return [f"[ARCH-13] unreadable scripts/test-enumeration.json: {exc}"]

    if not isinstance(manifest, dict):
        return ["[ARCH-13] scripts/test-enumeration.json root must be a JSON object"]

    raw_overrides = manifest.get("suite_overrides", {})
    raw_exemptions = manifest.get("exemptions", {})
    max_exemptions = manifest.get("max_exemptions")

    errors: list[str] = []
    if not isinstance(raw_overrides, dict) or not isinstance(raw_exemptions, dict):
        return ["[ARCH-13] suite_overrides and exemptions must be JSON objects"]
    if not isinstance(max_exemptions, int) or isinstance(max_exemptions, bool) or max_exemptions < 0:
        return ["[ARCH-13] max_exemptions must be a non-negative integer"]
    if max_exemptions > MAX_ENUMERATION_EXEMPTIONS:
        errors.append(
            f"[ARCH-13] max_exemptions ({max_exemptions}) exceeds pinned ceiling "
            f"{MAX_ENUMERATION_EXEMPTIONS} in check-architecture.py"
        )

    units, auto_suites = collect_unit_enumeration(root)

    # Verify all canonical architectural layers are present on the real repository.
    if require_all_layers:
        present_layers = {layer_of("src/" + files[0]) for files in units.values()}
        for req_layer in sorted(REQUIRED_ENUMERATION_LAYERS - present_layers):
            errors.append(
                f"[ARCH-13] required src/ layer '{req_layer}' has 0 discovered units"
            )

    # Check duplicate / dual-listed units (in both suite_overrides and exemptions).
    for dup in sorted(set(raw_overrides) & set(raw_exemptions)):
        errors.append(
            f"[ARCH-13] duplicate enumeration entry '{dup}': listed in both suite_overrides and exemptions"
        )

    tests_root_resolved = tests_dir.resolve()

    # Validate suite_overrides entries (stale unit, empty list, canonical tests/ containment, >=1 test case).
    for unit, suites in sorted(raw_overrides.items()):
        if unit not in units:
            errors.append(
                f"[ARCH-13] stale suite_overrides entry '{unit}': no matching unit under src/"
            )
            continue
        if not isinstance(suites, list) or not suites:
            errors.append(f"[ARCH-13] suite_overrides entry '{unit}' must list at least one test file")
            continue
        if len(suites) != len(set(suites)):
            errors.append(f"[ARCH-13] duplicate suite path listed under suite_overrides['{unit}']")
        for s in suites:
            if not isinstance(s, str) or not s.strip():
                errors.append(
                    f"[ARCH-13] invalid suite path '{s}' in suite_overrides['{unit}']: path is blank"
                )
                continue
            cand = Path(s)
            if cand.is_absolute() or ".." in cand.parts:
                errors.append(
                    f"[ARCH-13] invalid suite path '{s}' in suite_overrides['{unit}']: "
                    "must be a relative path inside tests/ without '..'"
                )
                continue
            resolved = (root / cand).resolve()
            if not resolved.is_file():
                errors.append(
                    f"[ARCH-13] stale suite path '{s}' in suite_overrides['{unit}']: file does not exist"
                )
                continue
            try:
                resolved.relative_to(tests_root_resolved)
            except ValueError:
                errors.append(
                    f"[ARCH-13] invalid suite path '{s}' in suite_overrides['{unit}']: "
                    "must resolve strictly inside tests/"
                )
                continue
            if resolved.suffix not in _SUITE_ALLOWED_SUFFIXES:
                errors.append(
                    f"[ARCH-13] invalid suite path '{s}' in suite_overrides['{unit}']: "
                    f"unsupported test file suffix '{resolved.suffix}'"
                )
                continue
            if count_test_cases_in_suite(resolved) < 1:
                errors.append(
                    f"[ARCH-13] empty suite path '{s}' in suite_overrides['{unit}']: "
                    "contains 0 recognized test cases"
                )

    # Validate exemptions entries (stale unit, blank reason, redundant exemption).
    for unit, reason in sorted(raw_exemptions.items()):
        if unit not in units:
            errors.append(
                f"[ARCH-13] stale exemption entry '{unit}': no matching unit under src/"
            )
            continue
        if not isinstance(reason, str) or not reason.strip():
            errors.append(
                f"[ARCH-13] blank exemption reason for '{unit}': every exemption requires a non-empty reason"
            )
        if unit in auto_suites:
            errors.append(
                f"[ARCH-13] redundant exemption '{unit}': already covered by {', '.join(auto_suites[unit])}"
            )

    # Shrink-only exemption budget guard (enforced against both JSON budget and pinned ceiling).
    if len(raw_exemptions) > MAX_ENUMERATION_EXEMPTIONS:
        errors.append(
            f"[ARCH-13] exemption count ({len(raw_exemptions)}) exceeds pinned ceiling "
            f"{MAX_ENUMERATION_EXEMPTIONS}"
        )
    if len(raw_exemptions) > max_exemptions:
        errors.append(
            f"[ARCH-13] exemption budget exceeded: {len(raw_exemptions)} exemptions > max_exemptions {max_exemptions}"
        )
    elif len(raw_exemptions) < max_exemptions:
        errors.append(
            f"[RATCHET] Tighten scripts/test-enumeration.json max_exemptions: "
            f"{max_exemptions} -> {len(raw_exemptions)}"
        )

    # Every logical unit in src/ must be accounted for.
    for unit in sorted(units):
        if unit not in auto_suites and unit not in raw_overrides and unit not in raw_exemptions:
            errors.append(
                f"[ARCH-13] unmapped unit 'src/{unit}': add a matching test suite, "
                "suite_overrides entry, or reasoned exemption in scripts/test-enumeration.json"
            )

    return errors


def _disallowed_socket_mentions(code: str) -> list[str]:
    """Return every Qt socket/network type on `code` not in a non-constructing allowlisted position."""
    if _SOCKET_INCLUDE_RE.match(code) or _SOCKET_FWD_DECL_RE.match(code):
        return []
    disallowed: list[str] = []
    for match in PROXIED_SOCKET_RE.finditer(code):
        before = code[: match.start()]
        after = code[match.end() :]
        if _SOCKET_PTR_REF_SCOPE_RE.match(after):
            continue
        if _SOCKET_WRAPPER_BEFORE_RE.search(before) and _SOCKET_WRAPPER_AFTER_RE.match(after):
            continue
        disallowed.append(match.group(0))
    return disallowed


def makers_of_proxied_sockets(root: Path) -> list[str]:
    """ARCH-10: a socket to a host in the house comes from lanSocket(), a request to the internet
    from a named gateway, and nobody else says a word about proxies."""
    errors: list[str] = []
    unused = {g for g in INTERNET_GATEWAYS if (root / g).exists()}
    for p in sorted((root / "src").rglob("*")):
        rel = str(p.relative_to(root)).replace("\\", "/")
        if p.suffix not in {".h", ".hpp", ".cpp", ".c"} or rel == LAN_SOCKET:
            continue
        for lineno, code in enumerate(strip_comments_and_strings(p.read_text("utf-8")), 1):
            disallowed = _disallowed_socket_mentions(code)
            if disallowed:
                if rel in INTERNET_GATEWAYS and all(t == "QNetworkAccessManager" for t in disallowed):
                    unused.discard(rel)
                else:
                    errors.append(
                        f"[ARCH-10] {rel}:{lineno}: a socket Qt would look for a proxy for; "
                        f"make it with lanSocket<...>() ({LAN_SOCKET})"
                    )
            if PROXY_POLICY_RE.search(code):
                errors.append(f"[ARCH-10] {rel}:{lineno}: the proxy policy is {LAN_SOCKET}'s alone")
    for gateway in sorted(unused):
        errors.append(f"[RATCHET] Remove gateway that makes no request from INTERNET_GATEWAYS: {gateway}")
    return errors


def _strip_cpp_comments_keep_strings(text: str) -> str:
    """Remove C++ // and /* */ comments while preserving string literals verbatim."""
    out: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if ch == "/" and nxt == "/":
            i += 2
            while i < n and text[i] != "\n":
                i += 1
        elif ch == "/" and nxt == "*":
            i += 2
            while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                if text[i] == "\n":
                    out.append("\n")
                i += 1
            i += 2
        elif ch == '"':
            out.append(ch)
            i += 1
            while i < n:
                c = text[i]
                out.append(c)
                i += 1
                if c == "\\" and i < n:
                    out.append(text[i])
                    i += 1
                elif c == '"':
                    break
        else:
            out.append(ch)
            i += 1
    return "".join(out)


def _key_documented_in_privacy(val: str, privacy_text: str) -> bool:
    """Require backtick-quoted token in PRIVACY.md (exact `key` or prefix `key:` / `key/` / `key<`)."""
    if val.endswith((":", "/")):
        return re.search(r"`" + re.escape(val), privacy_text) is not None
    return re.search(r"`" + re.escape(val) + r"(?:`|[:/<])", privacy_text) is not None


def persisted_keys_documented_in_privacy(root: Path) -> list[str]:
    """ARCH-11: every persisted QSettings key constant or direct QSettings string literal in src/
    must be documented in PRIVACY.md inside backticks; missing PRIVACY.md fails closed."""
    const_re = re.compile(
        r"(?:inline\s+|static\s+)?constexpr\s+"
        r"(?:(?:const\s+)?char\s*\*\s*(?:const\s+)?|(?:const\s+)?char\s+|"
        r"std::string_view\s+|QStringView\s+|QLatin1StringView\s+|QLatin1String\s+)"
        r"(k\w+)(?:\s*\[\s*\])?\s*=\s*"
        r'(?:u?"([^"]+)"|(?:QLatin1StringView|QLatin1String)\s*\(\s*"([^"]+)"\s*\))'
    )
    qs_var_re = re.compile(
        r"(?:std::(?:shared|unique)_ptr\s*<\s*QSettings\s*>|QSettings\s*[*&]?)\s+([A-Za-z_]\w*)"
    )
    os_reg_var_re = re.compile(
        r"QSettings\s+([A-Za-z_]\w*)\s*\(\s*(?:QStringLiteral|QLatin1String)?\s*\(?\s*"
        r'"HKEY_(?:LOCAL_MACHINE|CURRENT_USER\\\\Software\\\\Microsoft\\\\Windows)'
    )
    call_lit_re = re.compile(
        r"(\b[A-Za-z_]\w*)\s*(?:\.|->)\s*(setValue|value|remove|contains)\s*\(\s*"
        r'(?:(?:QStringLiteral|QLatin1StringView|QLatin1String)\s*\(\s*u?"([^"]+)"\s*\)|u?"([^"]+)")'
    )
    call_expr_re = re.compile(
        r"(\b[A-Za-z_]\w*)\s*(?:\.|->)\s*(setValue|value|remove|contains)\s*\(([^;]{0,160})"
    )
    helper_expr_re = re.compile(
        r"\b(?:loadJsonArray|loadJsonObject)\s*\(([^;]{0,160})"
    )
    temp_lit_re = re.compile(
        r"QSettings\s*\([^)]*\)\s*(?:\.|->)\s*(setValue|value|remove|contains)\s*\(\s*"
        r'(?:(?:QStringLiteral|QLatin1StringView|QLatin1String)\s*\(\s*u?"([^"]+)"\s*\)|u?"([^"]+)")'
    )

    persisted: list[tuple[str, str, str]] = []
    for p in sorted((root / "src").rglob("*")):
        if p.suffix not in {".h", ".hpp", ".cpp"}:
            continue
        raw = p.read_text("utf-8", errors="replace")
        if "QSettings" not in raw and p.name != "SettingsKeys.h":
            continue
        cleaned = _strip_cpp_comments_keep_strings(raw)
        rel = str(p.relative_to(root)).replace("\\", "/")

        os_vars = set(os_reg_var_re.findall(cleaned))
        qs_vars = set(qs_var_re.findall(cleaned)) - os_vars
        if p.suffix == ".cpp":
            hdr = p.with_suffix(".h")
            if hdr.exists():
                hclean = _strip_cpp_comments_keep_strings(hdr.read_text("utf-8", errors="replace"))
                qs_vars |= set(qs_var_re.findall(hclean)) - set(os_reg_var_re.findall(hclean))

        used_in_qs: set[str] = set()
        for m in call_expr_re.finditer(cleaned):
            var, meth, args = m.groups()
            if var in os_vars and meth in {"value", "contains"}:
                continue
            if var in qs_vars or (var not in os_vars and "setting" in var.lower()):
                used_in_qs.update(re.findall(r"\bk\w+\b", args))
        for m in helper_expr_re.finditer(cleaned):
            used_in_qs.update(re.findall(r"\bk\w+\b", m.group(1)))

        for m in const_re.finditer(cleaned):
            name = m.group(1)
            val = m.group(2) or m.group(3)
            if p.name != "SettingsKeys.h":
                if name.startswith(("kField", "kSchema")):
                    continue
                if not (
                    any(tok in name for tok in ("Key", "Prefix", "Choices", "Remaps", "List"))
                    or name in used_in_qs
                ):
                    continue
            persisted.append((rel, name, val))

        for m in call_lit_re.finditer(cleaned):
            var, meth, g1, g2 = m.groups()
            val = g1 or g2
            if var in os_vars and meth in {"value", "contains"}:
                continue
            if var in qs_vars or var in os_vars or "setting" in var.lower():
                persisted.append((rel, f"{var}.{meth}", val))

        for m in temp_lit_re.finditer(cleaned):
            meth, g1, g2 = m.groups()
            val = g1 or g2
            persisted.append((rel, f"QSettings().{meth}", val))

    if not persisted:
        return []

    privacy_path = root / "PRIVACY.md"
    if not privacy_path.exists():
        return [
            f"[ARCH-11] PRIVACY.md is missing while src/ persists {len(persisted)} QSettings key(s)"
        ]

    privacy_text = privacy_path.read_text("utf-8", errors="replace")
    errors: list[str] = []
    for rel, name, val in persisted:
        if not _key_documented_in_privacy(val, privacy_text):
            errors.append(
                f"[ARCH-11] {rel}: persisted QSettings key '{val}' ({name}) is missing from PRIVACY.md"
            )
    return errors


def _iter_cpp_string_literals(cleaned: str):
    """Yield `(start, end, raw_token, decoded_value)` for every C++ string literal in
    comment-stripped source text, covering normal (`"..."`, `L"..."`, `u"..."`, `U"..."`,
    `u8"..."`) and C++11 raw (`R"d(...)d"`, `LR"d(...)d"`, `u8R"d(...)d"`, etc.) literals."""
    i, n = 0, len(cleaned)
    while i < n:
        ch = cleaned[i]
        # Skip char literals (while preserving C++14 digit separators like 15'000).
        if ch == "'":
            if i > 0 and i + 1 < n and cleaned[i - 1] in _HEX_DIGIT_CHARS and cleaned[i + 1] in _HEX_DIGIT_CHARS:
                i += 1
                continue
            i += 1
            while i < n and cleaned[i] != "'":
                if cleaned[i] == "\\" and i + 1 < n:
                    i += 2
                else:
                    i += 1
            if i < n:
                i += 1
            continue

        # Check C++11 raw string literals first (R, LR, uR, UR, u8R).
        if ch in ("R", "u", "U", "L"):
            raw_match = _match_raw_string_prefix(cleaned, i)
            if raw_match is not None:
                content_start, delim = raw_match
                closing = f"){delim}\""
                end_idx = cleaned.find(closing, content_start)
                if end_idx == -1:
                    yield (i, n, cleaned[i:n], cleaned[content_start:n])
                    return
                stop = end_idx + len(closing)
                yield (i, stop, cleaned[i:stop], cleaned[content_start:end_idx])
                i = stop
                continue

        # Check prefixed normal string literals (L"...", u"...", U"...", u8"...").
        start = i
        quote_pos = -1
        if ch == '"':
            quote_pos = i
        elif ch in ("L", "u", "U") and (i == 0 or not (cleaned[i - 1].isalnum() or cleaned[i - 1] == "_")):
            if ch == "u" and i + 2 < n and cleaned[i + 1] == "8" and cleaned[i + 2] == '"':
                quote_pos = i + 2
            elif i + 1 < n and cleaned[i + 1] == '"':
                quote_pos = i + 1

        if quote_pos != -1:
            j = quote_pos + 1
            decoded_chars: list[str] = []
            while j < n and cleaned[j] != '"':
                if cleaned[j] == "\\" and j + 1 < n:
                    nxt = cleaned[j + 1]
                    if nxt in ("\\", '"', "'"):
                        decoded_chars.append(nxt)
                    else:
                        decoded_chars.append("\\")
                        decoded_chars.append(nxt)
                    j += 2
                else:
                    decoded_chars.append(cleaned[j])
                    j += 1
            stop = j + 1 if j < n else n
            yield (start, stop, cleaned[start:stop], "".join(decoded_chars))
            i = stop
            continue

        i += 1


def single_owner_of_install_identity(root: Path) -> list[str]:
    """ARCH-12: only InstallIdentity reads/writes install identity & anchor keys, and only
    WindowsMachineAnchor reads Windows MachineGuid / install-anchor."""
    errors: list[str] = []
    for p in sorted((root / "src").rglob("*")):
        if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c"}:
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        raw = p.read_text("utf-8", errors="replace")
        cleaned = _strip_cpp_comments_keep_strings(raw)
        code_only = "\n".join(strip_comments_and_strings(raw))

        uses_qsettings = bool(QSETTINGS_TOKEN_RE.search(code_only))
        if not uses_qsettings and p.suffix == ".cpp":
            for hdr_ext in (".h", ".hpp"):
                hdr = p.with_suffix(hdr_ext)
                if hdr.exists():
                    hdr_code = "\n".join(
                        strip_comments_and_strings(hdr.read_text("utf-8", errors="replace"))
                    )
                    if QSETTINGS_TOKEN_RE.search(hdr_code):
                        uses_qsettings = True
                        break

        if rel not in INSTALL_IDENTITY_OWNERS:
            for m in INSTALL_IDENTITY_CONST_RE.finditer(code_only):
                lineno = code_only.count("\n", 0, m.start()) + 1
                errors.append(
                    f"[ARCH-12] {rel}:{lineno}: install-identity key '{m.group(0)}' "
                    "may only be accessed by src/repository/InstallIdentity.{h,cpp}"
                )

        for start, _end, raw_tok, decoded in _iter_cpp_string_literals(cleaned):
            lineno = cleaned.count("\n", 0, start) + 1
            if rel not in INSTALL_IDENTITY_OWNERS:
                if decoded in INSTALL_IDENTITY_EXACT_KEYS:
                    errors.append(
                        f"[ARCH-12] {rel}:{lineno}: install-identity literal {raw_tok} "
                        "may only be accessed by src/repository/InstallIdentity.{h,cpp}"
                    )
                elif decoded == "deviceId":
                    prefix = cleaned[max(0, start - 256) : start]
                    if (
                        uses_qsettings
                        or DEVICE_ID_QSETTINGS_CALL_PREFIX_RE.search(prefix)
                        or DEVICE_ID_CONST_DECL_PREFIX_RE.search(prefix)
                    ):
                        errors.append(
                            f"[ARCH-12] {rel}:{lineno}: persisted 'deviceId' key literal "
                            f"{raw_tok} may only live in src/repository/InstallIdentity.{{h,cpp}}"
                        )

            if rel not in MACHINE_ANCHOR_OWNERS and decoded in MACHINE_ANCHOR_EXACT_KEYS:
                errors.append(
                    f"[ARCH-12] {rel}:{lineno}: machine-anchor primitive {raw_tok} "
                    "may only live in src/source/system/WindowsMachineAnchor.{h,cpp}"
                )
    return errors


def check_repo(root: Path, ratchet_path: Path | None = None) -> list[str]:
    src = root / "src"
    if ratchet_path is None:
        ratchet_path = root / "scripts" / "architecture-ratchet.json"
    ratchet = json.loads(ratchet_path.read_text("utf-8")) if ratchet_path.exists() else {}

    allow_edges: set[str] = set(ratchet.get("allowed_upward_includes", []))
    allow_core_qt: set[str] = set(ratchet.get("allowed_core_qt_files", []))
    allow_non_ui_tr: dict[str, int] = dict(ratchet.get("allowed_non_ui_tr_counts", {}))
    allow_raw_this: set[str] = set(ratchet.get("allowed_async_raw_this_files", []))
    allow_sccs: set[str] = set(ratchet.get("allowed_module_sccs", []))
    loc_caps: dict[str, int] = dict(ratchet.get("file_loc_ratchet", {}))
    facade_caps: dict[str, dict[str, int]] = dict(ratchet.get("facade_surface_ratchet", {}))
    exempt_loc: set[str] = set(
        ratchet.get(
            "exempt_loc_files",
            [
                "src/UI/DishTokens.h",
                "src/qml/kit/KitGallery.qml",
            ],
        )
    )

    errors: list[str] = []
    seen_edges: set[str] = set()
    seen_core_qt: set[str] = set()
    seen_raw_this: set[str] = set()
    seen_files: set[str] = set()
    observed_tr_counts: dict[str, int] = {}
    observed_locs: dict[str, tuple[int, int | None]] = {}
    observed_facades: dict[str, tuple[int, int]] = {}
    module_graph: dict[str, set[str]] = defaultdict(set)

    if not src.exists():
        return [f"[ARCH-4] source directory not found: {src}"]

    src_index = {
        str(p.relative_to(src)).replace("\\", "/"): p
        for p in src.rglob("*")
        if p.is_file() and p.suffix in {".h", ".hpp", ".cpp", ".c"}
    }

    for p in sorted(src.rglob("*")):
        if not p.is_file() or p.suffix not in {".h", ".hpp", ".cpp", ".c", ".qml"}:
            continue
        rel = str(p.relative_to(root)).replace("\\", "/")
        seen_files.add(rel)
        lay = layer_of(rel)
        if lay not in LAYER_RANK:
            errors.append(
                f"[ARCH-4] {rel}: unknown src/ layer '{lay}' (add to LAYER_RANK or move to a known layer)"
            )
        raw_text = p.read_text("utf-8", errors="replace")
        raw_lines = raw_text.splitlines()
        code_lines = strip_comments_and_strings(raw_text)
        loc = len(raw_lines)

        # ARCH-8: File LOC ceilings & shrink-only ratchet
        nat_cap = natural_loc_cap(rel, lay, p)
        observed_locs[rel] = (loc, nat_cap)
        if rel not in exempt_loc:
            if rel in loc_caps:
                if loc > loc_caps[rel]:
                    errors.append(
                        f"[ARCH-8] {rel} grew to {loc} LOC (ratchet cap {loc_caps[rel]})"
                    )
            elif nat_cap is not None and loc > nat_cap:
                errors.append(f"[ARCH-8] {rel} is {loc} LOC (max {nat_cap})")

        if p.suffix == ".qml":
            continue

        joined_code = "\n".join(code_lines)

        # ARCH-8b: QML facade Q_PROPERTY / Q_INVOKABLE ceilings
        if lay == "qml" and p.suffix == ".h" and (
            p.stem.endswith("ViewModel") or p.stem.endswith("Controller")
        ):
            n_props = len(re.findall(r"\bQ_PROPERTY\s*\(", joined_code))
            n_invs = len(re.findall(r"\bQ_INVOKABLE\b", joined_code))
            observed_facades[rel] = (n_props, n_invs)
            pcap = facade_caps.get(rel, {}).get("props", FACADE_PROP_CAP)
            icap = facade_caps.get(rel, {}).get("invokables", FACADE_INVOKABLE_CAP)
            if n_props > pcap or n_invs > icap:
                errors.append(
                    f"[ARCH-8] {rel}: {n_props} Q_PROPERTY (cap {pcap}), "
                    f"{n_invs} Q_INVOKABLE (cap {icap})"
                )

        # ARCH-7: Non-UI tr() / translate() count ratchet
        is_ui_l10n_edge = (lay == "qml") or rel.startswith("src/UI/DesktopShellCopy.")
        if not is_ui_l10n_edge:
            tr_count = len(TR_RE.findall(joined_code))
            observed_tr_counts[rel] = tr_count
            tr_cap = allow_non_ui_tr.get(rel, 0)
            if tr_count > tr_cap:
                errors.append(
                    f"[ARCH-7] {rel}: {tr_count} tr()/translate() calls outside UI edge (cap {tr_cap})"
                )

        # ARCH-5: Raw [this] / [=] / [&] capture in async calls inside composer/ & qml/
        if lay in ("composer", "qml"):
            bad_lines = find_unsafe_async_lines(code_lines)
            if bad_lines:
                seen_raw_this.add(rel)
                if rel not in allow_raw_this:
                    for lineno in bad_lines:
                        errors.append(
                            f"[ARCH-5] {rel}:{lineno}: unsafe raw [this]/[=]/[&] capture in async "
                            "callback (use QPointer or value capture)"
                        )

        src_stem = str(p.relative_to(src).with_suffix("")).replace("\\", "/")

        for lineno, (raw, code) in enumerate(zip(raw_lines, code_lines), 1):
            if lay == "composer":
                m = COMPOSER_BAN_RE.search(code)
                if m:
                    errors.append(
                        f"[ARCH-1] {rel}:{lineno}: forbidden symbol '{m.group(0)}' in composer/"
                    )
            if lay == "qml":
                m = QML_IO_BAN_RE.search(code)
                if m:
                    errors.append(
                        f"[ARCH-6] {rel}:{lineno}: forbidden OS/persistence API '{m.group(0)}' in src/qml/"
                    )
            if lay in ("core", "architecture"):
                qm = CORE_QT_TOKEN_RE.search(code)
                if qm:
                    seen_core_qt.add(rel)
                    if rel not in allow_core_qt:
                        errors.append(
                            f"[ARCH-2] {rel}:{lineno}: Qt symbol '{qm.group(0)}' forbidden in {lay}/"
                        )

            im = INC_RE.match(raw)
            if not im:
                continue
            delim, tgt = im.group(1), im.group(2)

            if lay in ("core", "architecture") and QT_HDR_RE.match(tgt):
                seen_core_qt.add(rel)
                if rel not in allow_core_qt:
                    errors.append(
                        f"[ARCH-2] {rel}:{lineno}: Qt header <{tgt}> forbidden in {lay}/"
                    )

            if lay not in ("qml", "main") and (
                tgt.startswith("qml/") or tgt.startswith(("QtQuick", "QtQml"))
            ):
                errors.append(
                    f"[ARCH-3] {rel}:{lineno}: forbidden QML include '{tgt}' outside src/qml/"
                )

            if delim == '"':
                resolved = tgt if tgt in src_index else None
                if resolved is None:
                    cand = (p.parent / tgt).resolve()
                    try:
                        r = str(cand.relative_to(src.resolve())).replace("\\", "/")
                        if r in src_index:
                            resolved = r
                    except ValueError:
                        pass
                if resolved:
                    tgt_stem = str(Path(resolved).with_suffix("")).replace("\\", "/")
                    if tgt_stem != src_stem:
                        module_graph[src_stem].add(tgt_stem)
                    tlay = layer_of("src/" + resolved)
                    if tlay not in LAYER_RANK:
                        errors.append(
                            f"[ARCH-4] {rel}:{lineno}: include target src/{resolved} has unknown layer '{tlay}'"
                        )
                        continue
                    if lay in ("core", "architecture") and tlay not in ("core", "architecture"):
                        edge = f"{rel} -> src/{resolved}"
                        seen_edges.add(edge)
                        if edge not in allow_edges:
                            errors.append(
                                f"[ARCH-2] {rel}:{lineno}: non-core include '{tgt}' ({edge}) forbidden in {lay}/"
                            )
                    elif lay in LAYER_RANK and LAYER_RANK[lay] < LAYER_RANK[tlay]:
                        edge = f"{rel} -> src/{resolved}"
                        seen_edges.add(edge)
                        if edge not in allow_edges:
                            errors.append(
                                f"[ARCH-4] {rel}:{lineno}: upward include [{lay} -> {tlay}] ({edge})"
                            )

    errors.extend(takers_of_the_real_pc(root))
    errors.extend(real_os_adapters_in_tests(root))
    errors.extend(makers_of_proxied_sockets(root))
    errors.extend(persisted_keys_documented_in_privacy(root))
    errors.extend(single_owner_of_install_identity(root))
    errors.extend(unit_test_enumeration(root))

    # ARCH-4b: Module-level SCC cycle check
    seen_sccs: set[str] = set()
    for comp in tarjan_sccs(module_graph):
        key = " <-> ".join(comp)
        seen_sccs.add(key)
        if key not in allow_sccs:
            errors.append(f"[ARCH-4] module include cycle detected: {key}")

    # Monotonic stale-ratchet checks across ALL 7 ratchet maps!
    for stale in sorted(allow_edges - seen_edges):
        errors.append(
            f"[RATCHET] Remove resolved upward include from architecture-ratchet.json: {stale}"
        )
    for stale in sorted(allow_core_qt - seen_core_qt):
        errors.append(
            f"[RATCHET] Remove Qt-free core file from architecture-ratchet.json: {stale}"
        )
    for stale in sorted(allow_raw_this - seen_raw_this):
        errors.append(
            f"[RATCHET] Remove fixed async callback file from architecture-ratchet.json: {stale}"
        )
    for stale in sorted(allow_sccs - seen_sccs):
        errors.append(
            f"[RATCHET] Remove broken cycle from architecture-ratchet.json: {stale}"
        )
    for rel, cap in sorted(allow_non_ui_tr.items()):
        if rel not in observed_tr_counts:
            errors.append(
                f"[RATCHET] Remove missing/UI file from allowed_non_ui_tr_counts: {rel}"
            )
        elif observed_tr_counts[rel] == 0:
            errors.append(
                f"[RATCHET] Remove tr()-free file from allowed_non_ui_tr_counts: {rel}"
            )
        elif observed_tr_counts[rel] < cap:
            errors.append(
                f"[RATCHET] Tighten allowed_non_ui_tr_counts for {rel}: {cap} -> {observed_tr_counts[rel]}"
            )
    for rel, cap in sorted(loc_caps.items()):
        if rel not in observed_locs:
            errors.append(f"[RATCHET] Remove missing file from file_loc_ratchet: {rel}")
        else:
            loc, nat_cap = observed_locs[rel]
            if nat_cap is not None and loc <= nat_cap:
                errors.append(
                    f"[RATCHET] Remove file now within natural LOC cap ({loc} <= {nat_cap}) "
                    f"from file_loc_ratchet: {rel}"
                )
    for rel, caps_dict in sorted(facade_caps.items()):
        if rel not in observed_facades:
            errors.append(f"[RATCHET] Remove missing file from facade_surface_ratchet: {rel}")
        else:
            n_props, n_invs = observed_facades[rel]
            if n_props <= FACADE_PROP_CAP and n_invs <= FACADE_INVOKABLE_CAP:
                errors.append(
                    f"[RATCHET] Remove facade now within caps ({n_props} props, {n_invs} inv) "
                    f"from facade_surface_ratchet: {rel}"
                )

    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=DEFAULT_ROOT, help="Repository root")
    parser.add_argument("--ratchet", type=Path, default=None, help="Path to ratchet JSON")
    args = parser.parse_args(argv)

    errors = check_repo(args.root, args.ratchet)
    if errors:
        for err in errors:
            print(err, file=sys.stderr)
        print(f"\ncheck-architecture: FAILED ({len(errors)} violation(s)).", file=sys.stderr)
        return 1
    print("check-architecture: OK (0 architectural violations).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

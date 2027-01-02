#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Dish contributors.
"""Unit tests for scripts/check-architecture.py (ERR-R4-W01 & ERR-R4-W10)."""
from __future__ import annotations

import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("check_architecture", SCRIPT_DIR / "check-architecture.py")
assert SPEC is not None and SPEC.loader is not None
arch = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(arch)


class StripCommentsAndStringsTests(unittest.TestCase):
    def test_cpp14_digit_separators_do_not_start_char_literals(self) -> None:
        src = (
            "constexpr int a = 15'000;\n"
            "constexpr int b = 0xFF'FF;\n"
            "QVariantMap leaked;\n"
        )
        lines = arch.strip_comments_and_strings(src)
        self.assertEqual(len(lines), 3)
        self.assertIn("15'000", lines[0])
        self.assertIn("0xFF'FF", lines[1])
        self.assertIn("QVariantMap", lines[2])

    def test_cpp11_raw_string_literals_stripped_preserving_lines(self) -> None:
        src = (
            'const char* a = R"(QVariantMap\n'
            'tr("fake")\n'
            ')";\n'
            'const char* b = u8R"dish(QVariantList "inner" )dish";\n'
            "QVariant realLeak;\n"
        )
        lines = arch.strip_comments_and_strings(src)
        self.assertEqual(len(lines), 5)
        self.assertNotIn("QVariantMap", lines[0])
        self.assertNotIn("tr", lines[1])
        self.assertNotIn("QVariantList", lines[3])
        self.assertIn("QVariant realLeak", lines[4])

    def test_comments_and_escaped_quotes_preserve_line_count(self) -> None:
        src = (
            'const char* s = "hello \\"QVariantMap\\"";\n'
            "/* block\n"
            "   QVariantList */\n"
            "// QVariant\n"
            "int ok = 1;\n"
        )
        lines = arch.strip_comments_and_strings(src)
        self.assertEqual(len(lines), 5)
        for idx in range(4):
            self.assertNotIn("QVariant", lines[idx])
        self.assertIn("int ok = 1;", lines[4])


class AsyncCaptureParserTests(unittest.TestCase):
    def test_multiline_balanced_parens_catches_raw_this_eq_and_ref(self) -> None:
        cases = [
            ("wifi_->getScreen(\n  pcId,\n  [this](int x) { return x; }\n);", [1]),
            ("transport_->post(\n  pcId,\n  foo(1, 2),\n  [=](auto r) { use(r); }\n);", [1]),
            ("QTimer::singleShot(\n  100,\n  [&]() { tick(); }\n);", [1]),
            ("http_->send(pcId, [self = QPointer(this), &local](int) {});", [1]),
            ("wifi_->getScreen(\n  pcId,\n  this,\n  [self = QPointer<MyClass>(this), pcId](int r) { (void)self; }\n);", []),
            ("QTimer::singleShot(0, this, &MyClass::onTick);", []),
            ("wifi_->getScreen(pcId, arr[0]);", []),
        ]
        for snippet, expected in cases:
            with self.subTest(snippet=snippet):
                lines = arch.strip_comments_and_strings(snippet)
                self.assertEqual(arch.find_unsafe_async_lines(lines), expected)


class CheckRepoRulesTests(unittest.TestCase):
    def _make_repo(self, files: dict[str, str], ratchet: dict | None = None) -> tuple[Path, list[str]]:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        for rel, content in files.items():
            p = root / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(content, encoding="utf-8")
        if ratchet is not None:
            rp = root / "scripts" / "architecture-ratchet.json"
            rp.parent.mkdir(parents=True, exist_ok=True)
            rp.write_text(json.dumps(ratchet), encoding="utf-8")
        return root, arch.check_repo(root)

    def test_arch1_composer_bans_qvariant_and_tr(self) -> None:
        _, errs = self._make_repo({
            "src/composer/Bad.cpp": "QVariantMap m;\nauto x = tr(\"hi\");\n",
        })
        self.assertTrue(any("[ARCH-1]" in e and "QVariantMap" in e for e in errs))
        self.assertTrue(any("[ARCH-1]" in e and "tr(" in e for e in errs))

    def test_arch2_core_bans_qt_tokens_and_external_includes(self) -> None:
        _, errs = self._make_repo({
            "src/Models/Models.h": "struct Foo {};\n",
            "src/core/Bad.h": '#include "Models/Models.h"\nQString s;\n',
        })
        self.assertTrue(any("[ARCH-2]" in e and "QString" in e for e in errs))
        self.assertTrue(any("[ARCH-2]" in e and "Models/Models.h" in e for e in errs))

    def test_arch4_unknown_subdir_emits_clean_error_not_keyerror(self) -> None:
        _, errs = self._make_repo({
            "src/mystery/Foo.h": "struct Foo {};\n",
        })
        self.assertTrue(any("[ARCH-4]" in e and "unknown src/ layer 'mystery'" in e for e in errs))

    def test_arch4_detects_module_scc_cycle(self) -> None:
        _, errs = self._make_repo({
            "src/source/A.h": '#include "source/B.h"\n',
            "src/source/B.h": '#include "source/A.h"\n',
        })
        self.assertTrue(any("[ARCH-4] module include cycle" in e for e in errs))

    def test_arch8_scopes_qml_cpp_cap_to_viewmodels_and_controllers(self) -> None:
        big_presenter = "\n".join(f"// line {i}" for i in range(700)) + "\n"
        big_vm = "\n".join(f"// line {i}" for i in range(700)) + "\n"
        _, errs = self._make_repo({
            "src/qml/ScreenVideoItem.cpp": big_presenter,
            "src/qml/FooViewModel.cpp": big_vm,
        })
        self.assertFalse(any("ScreenVideoItem.cpp" in e for e in errs))
        self.assertTrue(any("[ARCH-8]" in e and "FooViewModel.cpp" in e for e in errs))

    def test_arch9_only_main_takes_the_real_pc(self) -> None:
        _, errs = self._make_repo({
            "src/app/Model.h": "struct Parts {\n    static Parts ofThisPc();\n};\n",
            "src/app/Model.cpp": "Model::Parts Model::Parts::ofThisPc() {\n    return {};\n}\n",
            "src/main.cpp": "Model model(Parts::ofThisPc());\n",
            "src/app/Other.cpp": "Model model(Parts::ofThisPc());\n",
            "tests/test_model.cpp": "// never ofThisPc()\nauto real = &Parts::ofThisPc;\n",
            "tools/bench/bench.cpp": "Model model(Parts::ofThisPc());\n",
        })
        taken = [e.split(": ")[0] for e in errs if "[ARCH-9]" in e]
        self.assertEqual(taken, ["[ARCH-9] src/app/Other.cpp:1", "[ARCH-9] tests/test_model.cpp:2",
                                 "[ARCH-9] tools/bench/bench.cpp:1"])

    def test_arch10_a_socket_to_a_host_in_the_house_has_one_maker(self) -> None:
        made = [
            "auto* s = new QSslSocket(this);",
            "QTcpSocket socket;",
            "QUdpSocket sock{};",
            "auto s = std::make_unique<QTcpSocket>();",
            "QUdpSocket().writeDatagram(data, host, port);",
            "auto* nam = new QNetworkAccessManager(parent);",
            "std::optional<QTcpSocket> maybe;",
            "using S = QTcpSocket;",
            "auto* a = new QAbstractSocket(QAbstractSocket::TcpSocket, this);",
            "QTcpServer server;",
            "QSslServer tlsServer;",
            "std::array<QUdpSocket, 2> socks;",
            "QUdpSocket pair[2];",
            "auto* s2 = new (std::nothrow) QTcpSocket(this);",
            "QWebSocket ws;",
            "socket->setProxy(proxy);",
            "QNetworkProxyFactory::setUseSystemConfiguration(false);",
        ]
        named = [
            "#include <QTcpSocket>",
            "#include <QAbstractSocket>",
            "class QUdpSocket;",
            "QSslSocket* socket_ = nullptr;",
            "const QTcpSocket& ref = *s;",
            "std::unique_ptr<QTcpSocket> socket(lanSocket<QTcpSocket>());",
            "std::shared_ptr<QTcpSocket> shared;",
            "QPointer<QSslSocket> weak;",
            "QObject::connect(socket_, &QSslSocket::connected, this, &Exchange::send);",
            "tls.setPeerVerifyMode(QSslSocket::VerifyNone);",
            "// QTcpSocket socket;",
        ]
        _, errs = self._make_repo({
            "src/Network/Client.cpp": "\n".join(made + named) + "\n",
            arch.LAN_SOCKET: "socket->setProxy(QNetworkProxy::NoProxy);\n",
            "src/update/HttpGateways.cpp": "auto* nam = new QNetworkAccessManager(parent);\n",
        })
        found = [e.split(": ")[0] for e in errs if "[ARCH-10]" in e]
        self.assertEqual(found, [f"[ARCH-10] src/Network/Client.cpp:{n}" for n in range(1, len(made) + 1)])

    def test_arch10_a_gateway_that_makes_no_request_leaves_the_list(self) -> None:
        _, errs = self._make_repo({"src/update/HttpGateways.cpp": "int nothing = 0;\n"})
        self.assertEqual([e for e in errs if "INTERNET_GATEWAYS" in e],
                         ["[RATCHET] Remove gateway that makes no request from INTERNET_GATEWAYS: "
                          "src/update/HttpGateways.cpp"])

    def test_arch11_persisted_keys_documented_in_privacy(self) -> None:
        _, errs = self._make_repo({
            "PRIVACY.md": "Documented keys: `known_key` and prose mention of bare_prose_key.\n",
            "src/source/store/DemoStore.h": (
                "#include <QSettings>\n"
                'inline constexpr const char* kKnownKey = "known_key";\n'
                'inline constexpr const char* kSecretNewKey = "undocumented_key";\n'
                'inline constexpr std::string_view kBareProseKey = "bare_prose_key";\n'
                'inline constexpr char kArrayKey[] = "array_key";\n'
                'constexpr const char* kFieldKey = "vk";\n'
                "void write(QSettings& settings) {\n"
                '    constexpr std::string_view kLastHost = "last_host";\n'
                "    settings.setValue(kLastHost, 1);\n"
                '    settings.setValue(QStringLiteral("direct_literal_key"), 1);\n'
                '    QSettings().contains("temp_literal_key");\n'
                "}\n"
            ),
            "src/source/system/OsReader.cpp": (
                "#include <QSettings>\n"
                "void readOs() {\n"
                '    QSettings reg("HKEY_LOCAL_MACHINE\\\\HARDWARE\\\\BIOS", QSettings::NativeFormat);\n'
                '    reg.value("SystemProductName");\n'
                "}\n"
            ),
        })
        arch11 = [e for e in errs if "[ARCH-11]" in e]
        self.assertEqual(
            arch11,
            [
                "[ARCH-11] src/source/store/DemoStore.h: persisted QSettings key 'undocumented_key' "
                "(kSecretNewKey) is missing from PRIVACY.md",
                "[ARCH-11] src/source/store/DemoStore.h: persisted QSettings key 'bare_prose_key' "
                "(kBareProseKey) is missing from PRIVACY.md",
                "[ARCH-11] src/source/store/DemoStore.h: persisted QSettings key 'array_key' "
                "(kArrayKey) is missing from PRIVACY.md",
                "[ARCH-11] src/source/store/DemoStore.h: persisted QSettings key 'last_host' "
                "(kLastHost) is missing from PRIVACY.md",
                "[ARCH-11] src/source/store/DemoStore.h: persisted QSettings key 'direct_literal_key' "
                "(settings.setValue) is missing from PRIVACY.md",
                "[ARCH-11] src/source/store/DemoStore.h: persisted QSettings key 'temp_literal_key' "
                "(QSettings().contains) is missing from PRIVACY.md",
            ],
        )

    def test_arch11_missing_privacy_doc_fails_closed(self) -> None:
        _, errs = self._make_repo({
            "src/source/store/DemoStore.h": (
                "#include <QSettings>\n"
                'inline constexpr const char* kKnownKey = "known_key";\n'
            ),
        })
        arch11 = [e for e in errs if "[ARCH-11]" in e]
        self.assertEqual(
            arch11,
            ["[ARCH-11] PRIVACY.md is missing while src/ persists 1 QSettings key(s)"],
        )

    def test_arch12_install_identity_keys_have_one_owner(self) -> None:
        _, errs = self._make_repo({
            "PRIVACY.md": (
                "`deviceId` `install_machine` `moonlight_uniqueid` "
                "`moonlight_cert_pem` `moonlight_key_pem`\n"
            ),
            "src/repository/SettingsKeys.h": (
                'inline constexpr const char* kDeviceIdKey = "deviceId";\n'
                'inline constexpr const char* kInstallMachineKey = "install_machine";\n'
                'inline constexpr const char* kMoonlightUniqueIdKey = "moonlight_uniqueid";\n'
                'inline constexpr const char* kMoonlightCertKey = "moonlight_cert_pem";\n'
                'inline constexpr const char* kMoonlightKeyKey = "moonlight_key_pem";\n'
            ),
            "src/repository/InstallIdentity.cpp": (
                "#include <QSettings>\n"
                "void ok(QSettings& s) {\n"
                '    s.value(kDeviceIdKey);\n'
                '    s.value(kInstallMachineKey);\n'
                '    s.value("moonlight_uniqueid");\n'
                "}\n"
            ),
            "src/source/system/WindowsMachineAnchor.cpp": (
                'const wchar_t* v = L"MachineGuid";\n'
                'const wchar_t* f = L"install-anchor";\n'
            ),
            "src/Network/HTTPClient.cpp": (
                '// Wire JSON key "deviceId" is NOT a QSettings access and must stay allowed.\n'
                'QJsonObject body{{"deviceId", id}};\n'
            ),
            "src/repository/Leak.cpp": (
                "#include <QSettings>\n"
                "void bad(QSettings& s) {\n"
                "    s.value(kDeviceIdKey);\n"
                "    s.value(kInstallMachineKey);\n"
                "    s.value(kMoonlightUniqueIdKey);\n"
                '    s.value("install_machine");\n'
                '    s.setValue("deviceId", 1);\n'
                '    const wchar_t* g = L"MachineGuid";\n'
                '    const wchar_t* a = L"install-anchor";\n'
                "}\n"
            ),
        })
        arch12 = [e for e in errs if "[ARCH-12]" in e]
        self.assertEqual(len(arch12), 7, msg=f"Unexpected ARCH-12 errors: {arch12}")
        self.assertTrue(all("src/repository/Leak.cpp" in e for e in arch12))

    def test_arch12_catches_multiline_wrappers_alt_constants_and_raw_literals(self) -> None:
        _, errs = self._make_repo({
            "src/Network/HTTPClient.cpp": (
                "void wire(const QString& deviceId) {\n"
                '    const QJsonObject body{{"deviceId", deviceId}};\n'
                "}\n"
            ),
            "src/repository/Bypass1_Multiline.cpp": (
                "#include <QSettings>\n"
                "void f(QSettings* settings_) {\n"
                "    settings_->setValue(\n"
                '        QStringLiteral("deviceId"), QStringLiteral("abc"));\n'
                "}\n"
            ),
            "src/repository/Bypass2_AltConst.h": (
                'constexpr const char* kAltDevKey = "deviceId";\n'
            ),
            "src/repository/Bypass3_Wrappers.cpp": (
                "template <typename S>\n"
                "void f(S* settings_) {\n"
                '    settings_->value(QString::fromLatin1("deviceId"));\n'
                '    settings_->value(QString::fromUtf8("deviceId"));\n'
                '    settings_->value(QString("deviceId"));\n'
                '    settings_->value(QAnyStringView("deviceId"));\n'
                '    (*settings_).value("deviceId");\n'
                "}\n"
            ),
            "src/repository/Bypass4_RawIdentity.cpp": (
                'const char* a = R"(moonlight_key_pem)";\n'
                'const char* b = R"delim(install_machine)delim";\n'
                'const char* c = u8R"(moonlight_uniqueid)";\n'
                'const char* d = LR"(moonlight_cert_pem)";\n'
            ),
            "src/repository/Bypass5_RawMachineGuid.cpp": (
                'const wchar_t* g1 = LR"(MachineGuid)";\n'
                'const char* g2 = R"(MachineGuid)";\n'
                'const wchar_t* sub = LR"(SOFTWARE\\Microsoft\\Cryptography)";\n'
            ),
            "src/repository/Bypass6_RawAnchor.cpp": (
                'const wchar_t* a1 = LR"(install-anchor)";\n'
                'const char* a2 = u8R"(install-anchor)";\n'
            ),
        })
        arch12 = [e for e in errs if "[ARCH-12]" in e]
        # Zero false positives on HTTPClient.cpp wire JSON.
        self.assertFalse(any("HTTPClient.cpp" in e for e in arch12), msg=f"False positive: {arch12}")
        # Every single bypass (1 + 1 + 5 + 4 + 3 + 2 = 16) must trigger [ARCH-12].
        for name, expected in [
            ("Bypass1_Multiline.cpp", 1),
            ("Bypass2_AltConst.h", 1),
            ("Bypass3_Wrappers.cpp", 5),
            ("Bypass4_RawIdentity.cpp", 4),
            ("Bypass5_RawMachineGuid.cpp", 3),
            ("Bypass6_RawAnchor.cpp", 2),
        ]:
            hits = [e for e in arch12 if name in e]
            self.assertEqual(len(hits), expected, msg=f"Expected {expected} hit(s) in {name}, got: {hits}")

    def test_stale_ratchet_checked_on_all_seven_maps(self) -> None:
        _, errs = self._make_repo(
            {
                "src/core/Clean.h": "struct Clean {};\n",
                "src/Network/FewTr.cpp": 'auto a = tr("only one");\n',
                "src/composer/Small.cpp": "int ok = 1;\n",
                "src/qml/SmallViewModel.h": "Q_PROPERTY(int a READ a CONSTANT)\n",
            },
            ratchet={
                "allowed_upward_includes": ["src/core/A.h -> src/Models/B.h"],
                "allowed_core_qt_files": ["src/core/Clean.h"],
                "allowed_non_ui_tr_counts": {"src/Network/FewTr.cpp": 3},
                "allowed_async_raw_this_files": ["src/composer/Small.cpp"],
                "allowed_module_sccs": ["source/A <-> source/B"],
                "file_loc_ratchet": {"src/composer/Small.cpp": 650},
                "facade_surface_ratchet": {"src/qml/SmallViewModel.h": {"props": 40, "invokables": 50}},
            },
        )
        ratchet_errs = [e for e in errs if e.startswith("[RATCHET]")]
        self.assertEqual(len(ratchet_errs), 7, msg=f"Expected 7 stale ratchet errors, got: {ratchet_errs}")

    def test_arch9b_forbids_real_os_adapters_outside_contract_tests(self) -> None:
        _, errs = self._make_repo(
            {
                "src/core/Foo.h": "struct Foo {};\n",
                "tests/test_foo.cpp": (
                    '#include "core/Foo.h"\n'
                    '#include "source/usb/WinHidGateway.h"\n'
                    "void bad() {\n"
                    "    WinHidGateway gw;\n"
                    "    ScreenMediaViewerAdapter adapter;\n"
                    "}\n"
                ),
                "tests/test_win_hid_gateway.cpp": (
                    '#include "source/usb/WinHidGateway.h"\n'
                    "void ok() { WinHidGateway gw; }\n"
                ),
                "scripts/test-enumeration.json": json.dumps(
                    {"schema_version": 1, "max_exemptions": 0, "suite_overrides": {}, "exemptions": {}}
                ),
            }
        )
        arch9b = [e for e in errs if "[ARCH-9b]" in e]
        self.assertEqual(len(arch9b), 2, msg=f"Expected 2 ARCH-9b hits, got: {arch9b}")
        self.assertTrue(all("tests/test_foo.cpp" in e for e in arch9b))

    def test_arch13_catches_unmapped_stale_duplicate_blank_reason_and_over_budget(self) -> None:
        _, errs = self._make_repo(
            {
                "src/core/Covered.h": "struct Covered {};\n",
                "src/core/Unmapped.h": "struct Unmapped {};\n",
                "src/core/DualListed.h": "struct DualListed {};\n",
                "src/core/BlankReason.h": "struct BlankReason {};\n",
                "src/core/ValidExempt.h": "struct ValidExempt {};\n",
                "tests/test_covered.cpp": '#include "core/Covered.h"\nTEST_CASE("c", "[c]") {}\n',
                "scripts/test-enumeration.json": json.dumps(
                    {
                        "schema_version": 1,
                        "max_exemptions": 2,
                        "suite_overrides": {
                            "core/DualListed": ["tests/test_covered.cpp"],
                            "core/StaleOverride": ["tests/test_covered.cpp"],
                        },
                        "exemptions": {
                            "core/DualListed": "also in overrides",
                            "core/BlankReason": "   ",
                            "core/ValidExempt": "pure OS shim",
                            "core/StaleExempt": "deleted unit",
                            "core/Covered": "redundant exemption",
                        },
                    }
                ),
            }
        )
        arch13 = [e for e in errs if "[ARCH-13]" in e]
        joined = "\n".join(arch13)
        self.assertIn("unmapped unit 'src/core/Unmapped'", joined)
        self.assertIn("stale suite_overrides entry 'core/StaleOverride'", joined)
        self.assertIn("stale exemption entry 'core/StaleExempt'", joined)
        self.assertIn("duplicate enumeration entry 'core/DualListed'", joined)
        self.assertIn("blank exemption reason for 'core/BlankReason'", joined)
        self.assertIn("redundant exemption 'core/Covered'", joined)
        self.assertIn("exemption budget exceeded: 5 exemptions > max_exemptions 2", joined)

    def test_arch13_rejects_ceiling_bump_outside_tests_traversal_empty_suite_and_missing_layers(self) -> None:
        root, errs = self._make_repo(
            {
                "README.md": "# Not a test\n",
                "src/core/A.h": "struct A {};\n",
                "src/core/B.h": "struct B {};\n",
                "src/core/C.h": "struct C {};\n",
                "src/core/D.h": "struct D {};\n",
                "src/core/E.h": "struct E {};\n",
                "tests/Helper.h": "// helper header with zero tests\n",
                "tests/test_empty.cpp": "// no TEST_CASE macros here\n",
                "scripts/test-enumeration.json": json.dumps(
                    {
                        "schema_version": 1,
                        "max_exemptions": arch.MAX_ENUMERATION_EXEMPTIONS + 1,
                        "suite_overrides": {
                            "core/A": ["README.md"],
                            "core/B": ["src/core/B.h"],
                            "core/C": ["tests/../README.md"],
                            "core/D": ["tests/Helper.h"],
                            "core/E": ["tests/test_empty.cpp"],
                        },
                        "exemptions": {},
                    }
                ),
            }
        )
        arch13 = [e for e in errs if "[ARCH-13]" in e]
        joined = "\n".join(arch13)
        self.assertIn("exceeds pinned ceiling", joined)
        self.assertIn("must resolve strictly inside tests/", joined)
        self.assertIn("without '..'", joined)
        self.assertIn("unsupported test file suffix '.h'", joined)
        self.assertIn("contains 0 recognized test cases", joined)

        # Explicitly checking required layers fails closed when layers are missing.
        layer_errs = arch.unit_test_enumeration(root, require_all_layers=True)
        self.assertTrue(any("required src/ layer 'composer'" in e for e in layer_errs))

    def test_arch13_missing_manifest_fails_closed_when_tests_exist(self) -> None:
        _, errs = self._make_repo(
            {
                "src/core/Foo.h": "struct Foo {};\n",
                "tests/test_foo.cpp": '#include "core/Foo.h"\n',
            }
        )
        self.assertTrue(any("[ARCH-13] missing unit-test enumeration manifest" in e for e in errs))


if __name__ == "__main__":
    unittest.main()

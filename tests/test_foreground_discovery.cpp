// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Decision D-83 continuous foreground discovery policy, host-diff zero-churn
// invariants, host[:port] custom-connection parsing, loader state predicates,
// and QML CTA / routing surface contracts.

#include "source/net/HostAddressParser.h"
#include "core/reducer/ForegroundDiscovery.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

using dish::net::ParsedHostPort;
using dish::net::parseHostPort;
using dish::reducer::DiscoveredHostKey;
using dish::reducer::ForegroundDiscoveryAction;
using dish::reducer::ForegroundDiscoveryInputs;
using dish::reducer::ForegroundDiscoveryTransition;
using dish::reducer::hostSnapshotsEqual;
using dish::reducer::kDiscoveryMissGraceLimit;
using dish::reducer::kForegroundDiscoveryIntervalMs;
using dish::reducer::reduceForegroundDiscovery;
using dish::reducer::retainedIdsAfterMissGrace;
using dish::reducer::shouldDiscoverInForeground;
using dish::reducer::showConnectionsDiscoveryLoader;
using dish::reducer::showHomeDiscoveryLoader;
using dish::reducer::showSetupDestinationLoader;

namespace {

fs::path repoRoot() { return fs::path(DISH_REPO_ROOT); }

std::string readText(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

TEST_CASE("Foreground discovery cadence is 12 seconds", "[discovery][d83]") {
    REQUIRE(kForegroundDiscoveryIntervalMs == 12'000);
}

TEST_CASE("Foreground discovery starts on cold launch and pauses on background or sleep",
          "[discovery][d83]") {
    ForegroundDiscoveryInputs in{};
    CHECK_FALSE(shouldDiscoverInForeground(in));

    // Before start(), even a visible window stays quiet.
    in.windowVisible = true;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{false, ForegroundDiscoveryAction::None}));

    // Cold start with visible window activates continuous foreground sweeps immediately.
    in.started = true;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{true, ForegroundDiscoveryAction::StartOrResume}));

    // Steady foreground visible cycle emits no extra transition action.
    CHECK((reduceForegroundDiscovery(true, in) ==
           ForegroundDiscoveryTransition{true, ForegroundDiscoveryAction::None}));

    // Hiding to tray or minimizing pauses and cancels immediately.
    in.windowVisible = false;
    CHECK((reduceForegroundDiscovery(true, in) ==
           ForegroundDiscoveryTransition{false, ForegroundDiscoveryAction::PauseAndCancel}));

    // Returning to foreground resumes immediately.
    in.windowVisible = true;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{true, ForegroundDiscoveryAction::StartOrResume}));

    // OS sleep pauses immediately; OS wake resumes immediately.
    in.sleeping = true;
    CHECK((reduceForegroundDiscovery(true, in) ==
           ForegroundDiscoveryTransition{false, ForegroundDiscoveryAction::PauseAndCancel}));
    in.sleeping = false;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{true, ForegroundDiscoveryAction::StartOrResume}));

    // Staying hidden in tray across wake keeps discovery paused.
    in.windowVisible = false;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{false, ForegroundDiscoveryAction::None}));
}

TEST_CASE("Foreground discovery pauses during active streaming outside priority surfaces",
          "[discovery][d83][hotpath]") {
    ForegroundDiscoveryInputs in{};
    in.started = true;
    in.windowVisible = true;
    in.activeStreaming = true;
    in.onPrioritySurface = false;

    // Entering active stream pauses discovery automatically to protect controller hot path.
    CHECK((reduceForegroundDiscovery(true, in) ==
           ForegroundDiscoveryTransition{false, ForegroundDiscoveryAction::PauseAndCancel}));

    // Visiting Connections or Setup Stage 2 resumes discovery even while streaming.
    in.onPrioritySurface = true;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{true, ForegroundDiscoveryAction::StartOrResume}));

    // Leaving priority surface while still streaming pauses again immediately.
    in.onPrioritySurface = false;
    CHECK((reduceForegroundDiscovery(true, in) ==
           ForegroundDiscoveryTransition{false, ForegroundDiscoveryAction::PauseAndCancel}));

    // Ending the stream on Home resumes foreground discovery cleanly.
    in.activeStreaming = false;
    CHECK((reduceForegroundDiscovery(false, in) ==
           ForegroundDiscoveryTransition{true, ForegroundDiscoveryAction::StartOrResume}));
}

TEST_CASE("Host diff snapshot prevents idle cycle UI churn", "[discovery][d82][d83]") {
    const DiscoveredHostKey satA{"mid-1", "Living Room", "192.168.1.50", 9876,
                                 true,    false,         9443,           2};
    const DiscoveredHostKey moonA{
        "ml:ip:192.168.1.20", "Desk PC", "192.168.1.20", 47989, true, true, 47984, 0};

    const std::vector<DiscoveredHostKey> cycle1{satA, moonA};
    const std::vector<DiscoveredHostKey> cycle2{satA, moonA};
    CHECK(hostSnapshotsEqual(cycle1, cycle2));

    // Changing any tracked tuple field invalidates equality cleanly.
    auto movedName = cycle2;
    movedName[0].name = "Study PC";
    CHECK_FALSE(hostSnapshotsEqual(cycle1, movedName));

    auto movedIp = cycle2;
    movedIp[0].address = "192.168.1.55";
    CHECK_FALSE(hostSnapshotsEqual(cycle1, movedIp));

    auto movedPort = cycle2;
    movedPort[1].port = 47999;
    CHECK_FALSE(hostSnapshotsEqual(cycle1, movedPort));

    auto movedReachable = cycle2;
    movedReachable[1].reachable = false;
    CHECK_FALSE(hostSnapshotsEqual(cycle1, movedReachable));

    auto movedPaired = cycle2;
    movedPaired[1].paired = false;
    CHECK_FALSE(hostSnapshotsEqual(cycle1, movedPaired));
}

TEST_CASE("parseHostPort handles bare hosts, custom ports, IPv6, and rejects malformed inputs",
          "[net][custom_connection]") {
    CHECK((parseHostPort("192.168.1.50", 9443) == ParsedHostPort{"192.168.1.50", 9443, false}));
    CHECK((parseHostPort("  192.168.1.50:9451  ", 9443) ==
           ParsedHostPort{"192.168.1.50", 9451, true}));
    CHECK((parseHostPort("desk-pc.local:48089", 47989) ==
           ParsedHostPort{"desk-pc.local", 48089, true}));
    CHECK((parseHostPort("[fe80::1]:9443", 9443) == ParsedHostPort{"fe80::1", 9443, true}));
    CHECK((parseHostPort("[::1]", 47989) == ParsedHostPort{"::1", 47989, false}));
    CHECK((parseHostPort("fd00::5", 9443) == ParsedHostPort{"fd00::5", 9443, false}));

    CHECK_FALSE(parseHostPort("", 9443).has_value());
    CHECK_FALSE(parseHostPort("   ", 9443).has_value());
    CHECK_FALSE(parseHostPort("192.168.1.50 foo", 9443).has_value());
    CHECK_FALSE(parseHostPort(":9443", 9443).has_value());
    CHECK_FALSE(parseHostPort("192.168.1.50:", 9443).has_value());
    CHECK_FALSE(parseHostPort("192.168.1.50:0", 9443).has_value());
    CHECK_FALSE(parseHostPort("192.168.1.50:65536", 9443).has_value());
    CHECK_FALSE(parseHostPort("192.168.1.50:abc", 9443).has_value());
    CHECK_FALSE(parseHostPort("[::1", 9443).has_value());
    CHECK_FALSE(parseHostPort("[]", 9443).has_value());
    CHECK_FALSE(parseHostPort("[::1]extra", 9443).has_value());
    CHECK_FALSE(parseHostPort("::1]", 9443).has_value());
    // URI schemes and path suffixes must fail immediately rather than being misclassified as IPv6.
    CHECK_FALSE(parseHostPort("https://192.168.1.50:9443", 9443).has_value());
    CHECK_FALSE(parseHostPort("http://192.168.1.50:9443", 9443).has_value());
    CHECK_FALSE(parseHostPort("http://desk-pc.local", 9443).has_value());
    CHECK_FALSE(parseHostPort("https://[::1]:9443", 9443).has_value());
    CHECK_FALSE(parseHostPort("dish://192.168.1.50:9443", 9443).has_value());
    CHECK_FALSE(parseHostPort("192.168.1.50/api", 9443).has_value());
}

TEST_CASE("Home and Connections loader predicates follow D-83.3 rules", "[discovery][loader]") {
    // Home: indeterminate loader shows ONLY when 0 PCs exist AND discovery is active.
    CHECK(showHomeDiscoveryLoader(0, true));
    CHECK_FALSE(showHomeDiscoveryLoader(0, false));
    CHECK_FALSE(showHomeDiscoveryLoader(1, true));
    CHECK_FALSE(showHomeDiscoveryLoader(3, true));

    // Connections: indeterminate loader shows for both 0 PCs and 1+ PCs while scanning.
    CHECK(showConnectionsDiscoveryLoader(true, false, false));
    CHECK(showConnectionsDiscoveryLoader(false, true, false));
    CHECK(showConnectionsDiscoveryLoader(false, false, true));
    CHECK_FALSE(showConnectionsDiscoveryLoader(false, false, false));

    // Setup Wizard Stage 2 keeps loader steady across 12s foreground sweeps without 4s/8s flicker.
    CHECK(showSetupDestinationLoader(true, false, false));
    CHECK(showSetupDestinationLoader(false, true, false));
    CHECK(showSetupDestinationLoader(false, false, true));
    CHECK_FALSE(showSetupDestinationLoader(false, false, false));
}

TEST_CASE("Discovery miss grace retains hosts across one transient miss and prunes after two",
          "[discovery][grace][d83]") {
    REQUIRE(kDiscoveryMissGraceLimit == 2);
    std::unordered_map<std::string, int> misses;

    // Sweep 1 found [A, B].
    CHECK(retainedIdsAfterMissGrace({}, {"a", "b"}, misses).empty());

    // Sweep 2 missed B once -> retain B cleanly with miss count 1.
    const auto retained1 = retainedIdsAfterMissGrace({"a", "b"}, {"a"}, misses);
    REQUIRE(retained1 == std::vector<std::string>{"b"});
    CHECK(misses["a"] == 0);
    CHECK(misses["b"] == 1);

    // Sweep 3 missed B a second consecutive time -> B is pruned and miss entry erased.
    const auto retained2 = retainedIdsAfterMissGrace({"a", "b"}, {"a"}, misses);
    CHECK(retained2.empty());
    CHECK(misses.find("b") == misses.end());

    // Sweep 4 misses A once -> retained; Sweep 5 sees A back -> resets miss count to 0.
    REQUIRE(retainedIdsAfterMissGrace({"a"}, {}, misses) == std::vector<std::string>{"a"});
    CHECK(misses["a"] == 1);
    CHECK(retainedIdsAfterMissGrace({"a"}, {"a"}, misses).empty());
    CHECK(misses["a"] == 0);
}

TEST_CASE(
    "Discovery sockets use <= 100 ms receive timeout and MoonlightManager avoids std::thread::join",
    "[discovery][hotpath][d83]") {
    const fs::path root = repoRoot();
    const std::string mdnsScan = readText(root / "src/source/connection/MdnsScan.cpp");
    CHECK(mdnsScan.find("rcvTimeout = 100;") != std::string::npos);

    const std::string lanDisc = readText(root / "src/source/connection/LANDiscovery.cpp");
    CHECK(lanDisc.find("rtv = 100;") != std::string::npos);

    const std::string moonHdr = readText(root / "src/Network/MoonlightManager.h");
    const std::string moonCpp = readText(root / "src/Network/MoonlightManager.cpp");
    CHECK(moonHdr.find("discoveryThread_") == std::string::npos);
    CHECK(moonCpp.find("discoveryThread_.join") == std::string::npos);
    CHECK(moonCpp.find("QFutureWatcher") != std::string::npos);
    CHECK(moonCpp.find("QtConcurrent::run") != std::string::npos);
}

TEST_CASE("D-83/D-88 QML pages enforce 4-object IA, CTA grammar, loaders, and bug fixes",
          "[qml][d83][d88][cta]") {
    const fs::path root = repoRoot();

    // D-89 keeps setup outside the inventory sections.
    const std::string home = readText(root / "src/qml/pages/HomePage.qml");
    CHECK(home.find("qsTr(\"Active bindings\")") != std::string::npos);
    CHECK(home.find("qsTr(\"No active bindings\")") != std::string::npos);
    CHECK(home.find("qsTr(\"Connect a controller to a PC to start playing.\")") !=
          std::string::npos);
    CHECK(home.find("qsTr(\"Add a binding\")") != std::string::npos);
    CHECK(home.find("qsTr(\"+ Add a binding\")") != std::string::npos);
    CHECK(home.find("Kit.BindingCard") != std::string::npos);
    CHECK(home.find("cardHeight: Tokens.bindingCardHeight") != std::string::npos);
    CHECK(home.find("App.controllers.unboundControllerCount") != std::string::npos);
    CHECK(home.find("qsTr(\"%n controller ready to bind\"") == std::string::npos);
    CHECK(home.find("ControllerGrid {") != std::string::npos);
    CHECK(home.find("SavedConnectionGrid {") != std::string::npos);
    CHECK(home.find("discoveredSatelliteModel") == std::string::npos);
    CHECK(home.find("discoveredMoonlightModel") == std::string::npos);
    CHECK(home.find("Manage PCs") == std::string::npos);
    CHECK(home.find("Add a PC") == std::string::npos);

    // Dedicated EditBindingPage owns Draft + Apply + N-14 leave guard (D-88).
    const std::string editBinding = readText(root / "src/qml/pages/EditBindingPage.qml");
    CHECK(editBinding.find("qsTr(\"Edit binding\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"New binding\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"Destination\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"Emulate as\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"What reaches your game\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"Manage connections\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"Custom connection\")") != std::string::npos);
    CHECK(editBinding.find("qsTr(\"Controller settings ›\")") != std::string::npos);
    CHECK(editBinding.find("shellApi.selectDestination(2)") != std::string::npos);
    CHECK(editBinding.find("readonly property bool blocksLeave:") != std::string::npos);
    CHECK(editBinding.find("function requestLeave(") != std::string::npos);
    CHECK(editBinding.find("if (reasonToken === \"cancelled\")") != std::string::npos);
    CHECK(editBinding.find("import \"../shared\"") == std::string::npos);
    CHECK(editBinding.find("import \"../wizard\"") == std::string::npos);

    // Place 2: Controllers + ControllerPage are 100% hardware & immediate-apply (D-88).
    const std::string ctrls = readText(root / "src/qml/pages/ControllersPage.qml");
    CHECK(ctrls.find("qsTr(\"Add a controller\")") != std::string::npos);
    CHECK(ctrls.find("qsTr(\"No controllers yet\")") != std::string::npos);
    CHECK(ctrls.find("qsTr(\"Wired or Bluetooth.\")") != std::string::npos);
    const auto hardware = readText(root / "src/qml/pages/ControllerGrid.qml");
    CHECK(hardware.find("Kit.ControllerCard") != std::string::npos);
    CHECK(ctrls.find("cardHeight: Tokens.controllerCardHeight") != std::string::npos);
    CHECK(ctrls.find("openSetupWizard") != std::string::npos);
    CHECK(ctrls.find("Open Connections") == std::string::npos);

    const std::string ctrl = readText(root / "src/qml/pages/ControllerPage.qml");
    CHECK(ctrl.find("qsTr(\"Open binding ›\")") != std::string::npos);
    CHECK(ctrl.find("qsTr(\"Input path\")") != std::string::npos);
    CHECK(ctrl.find("qsTr(\"Light bar\")") != std::string::npos);
    CHECK(ctrl.find("App.controllers.setLightbarEnabled(") != std::string::npos);
    CHECK(ctrl.find("qsTr(\"Dead zones\")") != std::string::npos);
    CHECK(ctrl.find("qsTr(\"Check buttons\")") != std::string::npos);
    CHECK(ctrl.find("qsTr(\"Input inspector & hardware bench\")") != std::string::npos);
    CHECK(ctrl.find("blocksLeave") == std::string::npos);
    CHECK(ctrl.find("requestLeave") == std::string::npos);
    CHECK(ctrl.find("ApplyOverlay") == std::string::npos);
    CHECK(ctrl.find("import \"../shared\"") == std::string::npos);
    CHECK(ctrl.find("import \"../wizard\"") == std::string::npos);
    CHECK(ctrl.find("+ Add a PC") == std::string::npos);
    CHECK(ctrl.find("pushSubpage(\"pages/ConnectionsPage.qml\"") == std::string::npos);

    // Place 3: PcDetailPage delegates pairing to AppShell's single dialog and supports
    // + Bind a controller, Edit/Copy address, and live telemetry.
    const std::string pcDetail = readText(root / "src/qml/pages/PcDetailPage.qml");
    CHECK(pcDetail.find("openMoonlightPairing") != std::string::npos);
    CHECK(pcDetail.find("MoonlightPairDialog {") == std::string::npos);
    CHECK(pcDetail.find("PairingDialog {") == std::string::npos);
    const std::string appShell = readText(root / "src/qml/AppShell.qml");
    CHECK(appShell.find("MoonlightPairDialog {") != std::string::npos);
    CHECK(appShell.find("PairingDialog {") != std::string::npos);
    CHECK(pcDetail.find("page.moonlightNeedsPairing") != std::string::npos);
    CHECK(pcDetail.find("qsTr(\"Pair\")") != std::string::npos);
    CHECK(pcDetail.find("qsTr(\"+ Bind a controller\")") != std::string::npos);
    CHECK(pcDetail.find("qsTr(\"Edit address\")") != std::string::npos);
    CHECK(pcDetail.find("qsTr(\"Copy address\")") != std::string::npos);
    CHECK(pcDetail.find("App.diagnostics.copyToClipboard(") != std::string::npos);
    CHECK(pcDetail.find("App.connections.editConnectionAddress(") != std::string::npos);
    CHECK(pcDetail.find("qsTr(\"Live telemetry\")") != std::string::npos);
    CHECK(pcDetail.find("App.connections.pcTelemetry(") != std::string::npos);

    const std::string bindingStrip = readText(root / "src/qml/kit/BindingStrip.qml");
    CHECK(bindingStrip.find("qsTr(\"Edit binding\")") != std::string::npos);
    CHECK(bindingStrip.find("qsTr(\"Configure binding\")") == std::string::npos);

    // Place 4: Settings removes misplaced per-controller Dead zones shortcut (D-88).
    const std::string settings = readText(root / "src/qml/pages/SettingsPage.qml");
    CHECK(settings.find("Dead zones & motion") == std::string::npos);
    CHECK(settings.find("DeadzoneSettingsPage.qml") == std::string::npos);

    const std::string conns = readText(root / "src/qml/pages/ConnectionsPage.qml");
    CHECK(conns.find("qsTr(\"Found on network\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Custom connection\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Scan again\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Get Satellite\")") != std::string::npos);
    CHECK(conns.find("Get Satellite ↗") == std::string::npos);
    CHECK(conns.find("qsTr(\"Pair\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Pair…\")") == std::string::npos);
    CHECK(conns.find("qsTr(\"Looking for PCs on your network…\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Searching…\")") != std::string::npos);
    CHECK(conns.find("App.connections.rescanAll()") != std::string::npos);
    CHECK(conns.find("needsPriorityDiscovery: true") != std::string::npos);
    CHECK(conns.find("Add by IP…") == std::string::npos);
    CHECK_FALSE(fs::exists(root / "src/qml/pages/MoonlightHostsPage.qml"));
    const std::string cmakeLists = readText(root / "CMakeLists.txt");
    CHECK(cmakeLists.find("MoonlightHostsPage.qml") == std::string::npos);
    CHECK(cmakeLists.find("src/qml/pages/EditBindingPage.qml") != std::string::npos);

    const std::string wiz = readText(root / "src/qml/wizard/WizardDestinationPage.qml");
    CHECK(wiz.find("qsTr(\"Custom connection\")") != std::string::npos);
    CHECK(wiz.find("App.connections.discoveryActive || App.connections.scanning || "
                   "App.connections.moonlightScanActive") != std::string::npos);
    CHECK(wiz.find("qsTr(\"Pair\")") != std::string::npos);
    CHECK(wiz.find("qsTr(\"Pair…\")") == std::string::npos);
    CHECK(wiz.find("qsTr(\"Get Satellite\")") != std::string::npos);
    CHECK(wiz.find("qsTr(\"Get Sunshine\")") != std::string::npos);
    CHECK(wiz.find("↗") == std::string::npos);
    CHECK(wiz.find("Scanning your Wi-Fi") == std::string::npos);
    CHECK(wiz.find("App.connections.rescanAll()") != std::string::npos);
    CHECK(wiz.find("clearSelectionIfMissing") != std::string::npos);

    const std::string customDlg = readText(root / "src/qml/pages/CustomConnectionDialog.qml");
    CHECK(customDlg.find("qsTr(\"Custom connection\")") != std::string::npos);
    CHECK(customDlg.find("property string transport: \"auto\"") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Auto\")") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Satellite\")") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Sunshine / Apollo\")") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Punktfunk\")") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Moonlight host\")") == std::string::npos);
    CHECK(customDlg.find("qsTr(\"Connect\")") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Connecting…\")") != std::string::npos);
    CHECK(customDlg.find("onCustomConnectionFinished") != std::string::npos);
    CHECK(customDlg.find("App.connections.cancelCustomConnection()") != std::string::npos);
    CHECK(customDlg.find("App.connections.addCustomConnectionAuto") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Advanced\")") != std::string::npos);
    CHECK(customDlg.find("qsTr(\"Protocol\")") != std::string::npos);
    CHECK(customDlg.find("placeholderText: \"9876\"") != std::string::npos);
    CHECK(customDlg.find("if (!dialog.advancedOpen)") != std::string::npos);
    CHECK(customDlg.find("udpPortField.clear()") != std::string::npos);

    const std::string pairDlg = readText(root / "src/qml/pages/PairingDialog.qml");
    CHECK(pairDlg.find("App.connections.abandonPairing(pairDialog.serverId)") != std::string::npos);

    const std::string appVmCpp = readText(root / "src/qml/AppViewModel.cpp");
    CHECK(appVmCpp.find("Open Connections to add one") == std::string::npos);
}

TEST_CASE("D-84/D-88 flows, Fluent buttons, session controls, and Connections IA",
          "[qml][cpp][d84][d88]") {
    const fs::path root = repoRoot();

    const std::string mainQml = readText(root / "src/qml/Main.qml");
    CHECK(mainQml.find("App.setup.refreshBluetoothState()") != std::string::npos);

    const std::string contentDialog = readText(root / "src/qml/kit/ContentDialog.qml");
    CHECK(contentDialog.find("Flow {") != std::string::npos);
    CHECK(contentDialog.find("RowLayout {") == std::string::npos);

    const std::string buttonFace = readText(root / "src/qml/kit/face/ButtonFace.qml");
    CHECK(buttonFace.find("bottomEdgeColor") != std::string::npos);
    const std::string dishButton = readText(root / "src/qml/kit/DishButton.qml");
    CHECK(dishButton.find("outlineColor: Theme.outline") != std::string::npos);
    CHECK(dishButton.find("bottomEdgeColor: Theme.outlineStrong") != std::string::npos);
    CHECK(dishButton.find("surfaceColor: Theme.surfaceDim") != std::string::npos);
    CHECK(dishButton.find("foregroundColor: Theme.onSurface") != std::string::npos);

    const std::string appVmCpp = readText(root / "src/qml/AppViewModel.cpp");
    const std::string applyCpp = readText(root / "src/composer/ApplyBindingCoordinator.cpp");
    CHECK(applyCpp.find("shouldRevertDirectOnCancel") != std::string::npos);
    CHECK(applyCpp.find("port_.setSlotPath(slotToRevert, QStringLiteral(\"standard\"))") !=
          std::string::npos);
    CHECK(applyCpp.find("rollbackHalfApplied") != std::string::npos);
    const std::string connMapsCpp = readText(root / "src/qml/ConnectionMaps.cpp");
    CHECK(connMapsCpp.find("row.phaseToken == QLatin1String(\"launching\")") != std::string::npos);
    CHECK(connMapsCpp.find("normalizedMoonlightLinkState(isLive,") != std::string::npos);
    const std::string ctrlVmCpp = readText(root / "src/qml/ControllersViewModel.cpp");
    CHECK(ctrlVmCpp.find("ControllersViewModel::slotPathPhase") != std::string::npos);
    CHECK(ctrlVmCpp.find("boundSlotFor(") == std::string::npos);
    CHECK(applyCpp.find("priorBindings") != std::string::npos);

    const std::string ctrlVmH = readText(root / "src/qml/ControllersViewModel.h");
    CHECK(ctrlVmH.find("Q_INVOKABLE QString slotPathPhase(const QString& slotId) const;") !=
          std::string::npos);

    const std::string appShell = readText(root / "src/qml/AppShell.qml");
    CHECK(appShell.find("onOnlineCountChanged") == std::string::npos);
    CHECK(appShell.find("onStreamingSlotCountChanged") == std::string::npos);
    CHECK(appShell.find("qsTr(\"Add a controller\")") != std::string::npos);
    CHECK(appShell.find("pages/EditBindingPage.qml") != std::string::npos);
    CHECK(appShell.find("target === \"binding\"") != std::string::npos);
    CHECK(appShell.find("idlePcReadyPill") == std::string::npos);

    const std::string wifiMgrCpp = readText(root / "src/Network/WifiConnectionManager.cpp");
    CHECK(wifiMgrCpp.find("hasKey(") == std::string::npos);

    const std::string moonlightMgr = readText(root / "src/Network/MoonlightManager.cpp");
    CHECK(moonlightMgr.find("cancelPairing(id)") != std::string::npos);

    const std::string pcDetail = readText(root / "src/qml/pages/PcDetailPage.qml");
    CHECK(pcDetail.find("page.isConnecting ? qsTr(\"Cancel\")") != std::string::npos);
    CHECK(pcDetail.find("page.moonlightSessionState === \"appsLoading\"") != std::string::npos);
    CHECK(pcDetail.find("App.connections.cancelMoonlightPairing(page.pcId)") != std::string::npos);
    CHECK(pcDetail.find("App.connections.disconnectMoonlightHost(page.pcId)") != std::string::npos);
    CHECK(pcDetail.find("App.connections.disconnectConnection(page.pcId)") != std::string::npos);

    const std::string sessionPopover = readText(root / "src/qml/kit/SessionPopover.qml");
    CHECK(sessionPopover.find("rowItem.isConnecting ? qsTr(\"Cancel\")") != std::string::npos);

    const std::string conns = readText(root / "src/qml/pages/ConnectionsPage.qml");
    CHECK(conns.find("qsTr(\"Paired\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Found on network\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"No new PCs found\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"No PCs found yet\")") != std::string::npos);
    CHECK(conns.find("qsTr(\"Looking for PCs on your network…\")") != std::string::npos);
    const auto saved = readText(root / "src/qml/pages/SavedConnectionGrid.qml");
    CHECK(saved.find("qsTranslate(\"ConnectionsPage\", \"Cancel\")") != std::string::npos);
    CHECK(saved.find("mSt === \"joining\" || mSt === \"appsLoading\" || mSt === \"pairingPin\"") !=
          std::string::npos);
    CHECK(appShell.find("Layout.maximumWidth: Tokens.cardWidth") != std::string::npos);
    CHECK(conns.find("// Connections —") == std::string::npos);
    CHECK(conns.find("SavedConnectionGrid") != std::string::npos);
    CHECK(conns.find("discoveredSatelliteModel") != std::string::npos);
    CHECK(conns.find("discoveredMoonlightModel") != std::string::npos);
    CHECK(conns.find("CapabilityChip") == std::string::npos);
    CHECK(conns.find("MoonlightHostsPage.qml") == std::string::npos);
    CHECK(conns.find("Nothing paired yet") == std::string::npos);
    CHECK(conns.find("Carrying") == std::string::npos);
    CHECK(conns.find("Kit.EmptyState") == std::string::npos);
    // Offline/saved PC cards must never flip to warning on backendAvailable === false.
    CHECK(saved.find("st === \"unstable\" || pc.backendAvailable === false") == std::string::npos);
    CHECK(saved.find("pc.liveLink === true && pc.backendAvailable === false") != std::string::npos);

    const auto countOccurrences = [&](const std::string& needle) {
        std::size_t count = 0;
        std::size_t pos = 0;
        while ((pos = conns.find(needle, pos)) != std::string::npos) {
            ++count;
            pos += needle.size();
        }
        return count;
    };
    CHECK(countOccurrences("qsTr(\"Custom connection\")") == 1);
    CHECK(countOccurrences("qsTr(\"Scan again\")") == 1);

    // Regression pins for qmlcachegen / qmllint / clang-tidy CI gates.
    CHECK(mainQml.find("Component.onCompleted: App.setWindowVisible") == std::string::npos);
    CHECK(mainQml.find("App.setWindowVisible(root.foregroundVisible);") != std::string::npos);
    const std::string kitPage = readText(root / "src/qml/kit/Page.qml");
    CHECK(kitPage.find("next.wrapMode") == std::string::npos);
    CHECK(kitPage.find("const wm = \"wrapMode\";") != std::string::npos);
}

TEST_CASE("binding editor retries refused controllers and keeps Xbox type zero",
          "[qml][binding][d88]") {
    const fs::path root = repoRoot();
    const auto editor = readText(root / "src/qml/pages/EditBindingPage.qml");
    CHECK(editor.find("page.detail.canRetryBinding") != std::string::npos);
    const auto applyCpp = readText(root / "src/composer/ApplyBindingCoordinator.cpp");
    const auto begin = applyCpp.find("void ApplyBindingCoordinator::beginBind()");
    const auto end = applyCpp.find("void ApplyBindingCoordinator::rollbackHalfApplied", begin);
    REQUIRE(begin < end);
    const auto bind = applyCpp.substr(begin, end - begin);
    CHECK(bind.find("activeReq_.type > 0") == std::string::npos);
    CHECK(bind.find("forgetAndUnbindMoonlight(activeReq_.slotId)") <
          bind.find("bindSatellite(activeReq_.slotId,"));
}

TEST_CASE("PC details, session popover and binding pickers count registered satellite slots",
          "[qml][binding][d88]") {
    const auto setupCpp = readText(repoRoot() / "src/qml/BindingSetupViewModel.cpp");
    const auto wiringCpp = readText(repoRoot() / "src/qml/AppViewModelPortFactories.cpp");
    const auto connMapsCpp = readText(repoRoot() / "src/qml/ConnectionCardAssembly.cpp");
    const auto begin = setupCpp.find("int BindingSetupViewModel::hostBoundSlotCount(");
    const auto end = setupCpp.find("int BindingSetupViewModel::hostSlotCapacityFor(", begin);
    REQUIRE(begin < end);
    const auto count = setupCpp.substr(begin, end - begin);
    CHECK(count.find("satelliteOwnSlots") != std::string::npos);
    CHECK(count.find("moonlightBoundSlotCount") != std::string::npos);
    CHECK(wiringCpp.find("->ownSlots()") != std::string::npos);
    CHECK(wiringCpp.find("->boundSlotCount(id)") != std::string::npos);
    CHECK(connMapsCpp.find("in.ownSlots = ctx.hostBoundSlotCount") != std::string::npos);
    CHECK(setupCpp.find("in.ownSlots = hostBoundSlotCount(id);") != std::string::npos);
}

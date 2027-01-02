// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The laws count TrackedMutex only. The producers' turn flags in OutputMailbox and SurfaceLedger
// are not one and are not counted: CONTRIBUTING.md ("Touching the hot path") allows them and says
// what bounds them, and test_bench_surfaces pins that the ledger's readers take no turn.

#include "FakeAudioGateway.h"
#include "HotPathRig.h"
#include "InstalledCatalog.h"
#include "MoonlightFakeControlHost.h"
#include "MoonlightSessionTestAccess.h"

#include "Network/ClientReaper.h"
#include "Network/MoonlightSession.h"
#include "Network/SatelliteClient.h"
#include "Network/WinsockInit.h"
#include "core/model/Protocol.h"
#include "core/moonlight/MoonlightControl.h"
#include "core/screen/AudioRenderFeeder.h"
#include "core/screen/LaneReceiver.h"
#include "core/screen/MediaCrypto.h"
#include "core/screen/PlaybackBuffer.h"
#include "core/screen/ScreenTelemetry.h"
#include "core/screen/ScreenWire.h"
#include "core/screen/SoundDecoder.h"
#include "core/screen/StreamClock.h"
#include "core/screen/ViewerIdentity.h"
#include "core/screen/ViewerLink.h"
#include "core/thread/TrackedMutex.h"
#include "source/audio/MicCaptureEngine.h"
#include "source/audio/OpusAudioCodec.h"
#include "source/audio/SpeakerPlayoutEngine.h"
#include "source/screen/ScreenMediaSocket.h"
#include "source/screen/ScreenVideoFrame.h"
#include "source/usb/HidReportWriter.h"

#include <catch2/catch_test_macros.hpp>
#include <opus.h>

#include <QString>
#include <QStringList>

#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace dt = dish::thread;
namespace hp = dish::test::hotpath;
namespace lockstats = dish::thread::lockstats;

using namespace std::chrono_literals;

enum class Allowance : std::uint8_t { ByDesign, Debt };

constexpr const char* allowanceName(Allowance why) {
    return why == Allowance::ByDesign ? "by design" : "debt";
}

struct LockName {
    const char* lock;
    Allowance why;
};

struct LockPair {
    const char* first;
    const char* second;
    Allowance why;
};

// The ratchet. Each list is exactly what today's code does: a lock that appears and is not listed
// fails, and so does a listed lock that no longer appears. The hot-path work deletes entries.

constexpr std::array<LockName, 0> kSdlInputMayAcquire{};

constexpr std::array<LockName, 0> kUsbReaderMayAcquire{};

constexpr std::array<LockName, 0> kReceiveMayAcquire{};

constexpr std::array<LockName, 0> kAudioCaptureMayAcquire{};

constexpr std::array<LockName, 0> kMoonlightRxMayAcquire{};

constexpr std::array<LockName, 0> kMediaReceiveMayAcquire{};

constexpr std::array<LockName, 0> kPlayoutMayAcquire{};

constexpr std::array<LockName, 0> kMediaDecodeMayAcquire{};

constexpr std::array<LockName, 0> kMediaAudioMayAcquire{};

constexpr std::array<LockPair, 0> kBlockingMayHold{};

constexpr std::array<LockPair, 0> kOrderMayNest{};

constexpr auto kTick = 1ms;
constexpr auto kMicPeriod = 20ms;
constexpr auto kFeedbackPeriod = 10ms;
constexpr auto kGuiPeriod = 100ms;
constexpr auto kMinRun = 1s;
constexpr int kRunLimitMs = 30'000;
constexpr std::uint32_t kLightbarEvery = 10;
constexpr std::uint32_t kSpeakerEvery = 2;
constexpr std::uint64_t kEnoughInput = 300;
constexpr std::uint64_t kEnoughMotion = 30;
constexpr std::uint64_t kEnoughFeedback = 50;
constexpr std::uint64_t kEnoughLightbars = 5;
constexpr std::uint64_t kEnoughMic = 10;
constexpr std::uint64_t kEnoughPadRumbles = 5;
constexpr std::uint64_t kEnoughWrites = 20;
constexpr int kStickBase = 4096;
constexpr std::uint32_t kStickSteps = 1000;
constexpr int kStickStride = 16;
constexpr std::uint32_t kRumbleBase = 0x4000;
constexpr std::uint32_t kRumbleSteps = 64;
constexpr std::size_t kMicBytes = 60;
constexpr std::uint8_t kOpusFill = 0xF8;

using NameSet = std::set<std::string>;
using PairSet = std::set<std::pair<std::string, std::string>>;

// What the loopback satellite of one session saw, counted on its receive thread.
struct Tally {
    std::atomic<std::uint64_t> input{0};
    std::atomic<std::uint64_t> motion{0};
    std::atomic<std::uint64_t> touchpad{0};
    std::atomic<std::uint64_t> battery{0};
    std::atomic<std::uint64_t> mic{0};
    std::atomic<std::uint64_t> pings{0};
};

hp::LoopbackSatellite::Handler countInto(Tally& tally) {
    return [&tally](std::uint16_t msgType, const std::uint8_t* /*body*/, std::size_t /*len*/,
                    hp::Clock::time_point /*arrived*/) {
        switch (msgType) {
        case dish::proto::kMsgInput:
            tally.input.fetch_add(1);
            break;
        case dish::proto::kMsgMotion:
            tally.motion.fetch_add(1);
            break;
        case dish::proto::kMsgTouchpad:
            tally.touchpad.fetch_add(1);
            break;
        case dish::proto::kMsgBattery:
            tally.battery.fetch_add(1);
            break;
        case dish::proto::kMsgMicAudio:
            tally.mic.fetch_add(1);
            break;
        case dish::proto::kMsgHeartbeat:
            tally.pings.fetch_add(1);
            break;
        default:
            break;
        }
    };
}

// One thread, named for the role it plays, running `step` once per period until destroyed.
class Worker {
  public:
    Worker(dt::ThreadRole role, std::chrono::milliseconds period,
           std::function<void(std::uint32_t)> step)
        : thread_([this, role, period, work = std::move(step)] {
              const dt::ScopedThreadRole named(role);
              for (std::uint32_t tick = 0; !stop_.load(); ++tick) {
                  work(tick);
                  std::this_thread::sleep_for(period);
              }
          }) {}

    ~Worker() {
        stop_.store(true);
        if (thread_.joinable()) { thread_.join(); }
    }

    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;
    Worker(Worker&&) = delete;
    Worker& operator=(Worker&&) = delete;

  private:
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

std::int16_t stickValue(std::uint32_t tick) {
    return static_cast<std::int16_t>(kStickBase +
                                     static_cast<int>(tick % kStickSteps) * kStickStride);
}

dish::source::usb::UsbReport movingFingerReport(std::uint32_t tick) {
    auto report = hp::dualSenseReport(stickValue(tick));
    report.finger0X = stickValue(tick);
    return report;
}

bool padPresent(const dish::input::SDLGamepadBridge& bridge, const QString& id) {
    const auto devices = bridge.devices();
    return std::any_of(
        devices.begin(), devices.end(),
        [&id](const dish::input::SDLGamepadBridge::Device& d) { return d.id == id; });
}

// The satellite's side of every session at once: rumble each tick, a light-bar colour and a
// speaker frame every few, all addressed to the session's one controller. The strength moves each
// tick because SDL drops a rumble equal to the one in force and only resends it every 2 s.
void sendFeedback(hp::HotPathRig& rig, std::uint32_t tick) {
    std::array<std::uint8_t, 7> rumble{0, 0, 0, 0x20, 0x00, 0x00, 0x64};
    hp::writeBe16(rumble.data() + 1,
                  static_cast<std::uint16_t>(kRumbleBase + (tick % kRumbleSteps)));
    const std::array<std::uint8_t, 4> lightbar{0, static_cast<std::uint8_t>(tick), 0x10, 0x80};
    std::array<std::uint8_t, 4> speaker{0, 0, 0, kOpusFill};
    hp::writeBe16(speaker.data() + 1, static_cast<std::uint16_t>(tick));
    for (int s = 0; s < rig.sessionCount(); ++s) {
        hp::LoopbackSatellite& satellite = rig.satellite(s);
        satellite.sendToDish(dish::proto::kMsgRumble, rumble.data(), rumble.size());
        if (tick % kLightbarEvery == 0) {
            satellite.sendToDish(dish::proto::kMsgLightbar, lightbar.data(), lightbar.size());
        }
        if (tick % kSpeakerEvery == 0) {
            satellite.sendToDish(dish::proto::kMsgSpeakerAudio, speaker.data(), speaker.size());
        }
    }
}

// The GUI thread's share while a pad plays: the rebuild's routing republish and twin set, the
// device list, and the inspector's and the rate sampler's reads. Answers how much it read.
std::size_t guiTick(hp::HotPathRig& rig, const QStringList& slotIds) {
    rig.router().republish(slotIds);
    rig.bridge().setSuppressedDeviceIds({});
    auto read = static_cast<std::size_t>(rig.bridge().devices().size());
    for (const QString& slot : slotIds) {
        const std::string id = slot.toStdString();
        if (rig.processor().inspect(id).wire.has_value()) { ++read; }
        if (rig.processor().inputCounters(id).gamepadEvents > 0) { ++read; }
    }
    return read;
}

struct LawRun {
    lockstats::Snapshot snap;
    std::string failed;
};

struct Progress {
    const std::array<Tally, 2>& tallies;
    const hp::HotPathRig& rig;
    const hp::VirtualPad& pad;

    bool enough() const {
        return tallies[0].input.load() >= kEnoughInput && tallies[1].input.load() >= kEnoughInput &&
               tallies[1].motion.load() >= kEnoughMotion &&
               tallies[1].touchpad.load() >= kEnoughInput && tallies[0].mic.load() >= kEnoughMic &&
               tallies[0].pings.load() > 0 && tallies[1].pings.load() > 0 &&
               rig.satellite(0).acksSent() > 0 && rig.satellite(1).acksSent() > 0 &&
               pad.rumbles() >= kEnoughPadRumbles && rig.usbGateway().writes() >= kEnoughWrites &&
               rig.router().rumblesRouted() >= kEnoughFeedback &&
               rig.router().lightbarsRouted() >= kEnoughLightbars;
    }
};

// Every role at once over the real objects: the SDL thread on a virtual pad, a raw-HID read
// thread, two sessions' receive and heartbeat threads fed by loopback satellites, the mic, and the
// GUI's periodic reads. The snapshot covers the whole life: attach, steady state and teardown.
LawRun runTheHotPathsTogether() {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    lockstats::reset();
    LawRun run;
    std::array<Tally, 2> tallies;
    {
        hp::HotPathRig rig(2, [&tallies](int session) {
            return countInto(tallies[static_cast<std::size_t>(session)]);
        });
        if (!rig.startBridge()) {
            run.failed = "the SDL thread never initialised SDL";
            return run;
        }
        QString padId;
        {
            const hp::VirtualPad pad("Lock law pad");
            padId = pad.deviceId();
            if (!pad.ok() || !hp::pumpUntil([&] { return padPresent(rig.bridge(), padId); })) {
                run.failed = "the bridge never opened the virtual pad";
                return run;
            }
            if (!rig.claimDualSense()) {
                run.failed = "the USB manager never claimed the DualSense";
                return run;
            }
            if (!rig.connectAll()) {
                run.failed = "a session never went live";
                return run;
            }
            const QString usbSlot = hp::FakeDualSenseGateway::slotId();
            if (!rig.bind(padId, 0) || !rig.bind(usbSlot, 1)) {
                run.failed = "a slot was never applied";
                return run;
            }
            const QStringList slotIds{padId, usbSlot};
            rig.router().republish(slotIds);
            const auto mic = rig.router().micSenderForSlot(padId);
            if (!mic) {
                run.failed = "the bound pad has no mic sender";
                return run;
            }
            const Progress progress{tallies, rig, pad};
            std::size_t guiReads = 0;
            {
                const Worker stimulus(dt::ThreadRole::Other, kTick, [&pad](std::uint32_t tick) {
                    pad.setRightX(stickValue(tick));
                });
                const Worker reader(dt::ThreadRole::UsbReader, kTick, [&rig](std::uint32_t tick) {
                    rig.usbGateway().deliver(movingFingerReport(tick));
                });
                const Worker capture(
                    dt::ThreadRole::AudioCapture, kMicPeriod, [&mic](std::uint32_t tick) {
                        const std::array<std::uint8_t, kMicBytes> opus{kOpusFill};
                        mic(static_cast<std::uint16_t>(tick), opus.data(), opus.size());
                    });
                const Worker satellites(dt::ThreadRole::Other, kFeedbackPeriod,
                                        [&rig](std::uint32_t tick) { sendFeedback(rig, tick); });
                const auto started = hp::Clock::now();
                const bool done = hp::pumpUntil(
                    [&] {
                        guiReads += guiTick(rig, slotIds);
                        std::this_thread::sleep_for(kGuiPeriod);
                        return hp::Clock::now() - started >= kMinRun && guiReads > 0 &&
                               progress.enough();
                    },
                    kRunLimitMs);
                if (!done) { run.failed = "the run never reached every path"; }
            }
        }
        if (!hp::pumpUntil([&] { return !padPresent(rig.bridge(), padId); })) {
            run.failed = "the bridge never closed the detached pad";
        }
    }
    run.snap = lockstats::snapshot();
    return run;
}

NameSet acquiredBy(const lockstats::Snapshot& snap, dt::ThreadRole role) {
    NameSet names;
    for (const lockstats::LockStats& lock : snap.locks) {
        if (lock.role(role).touched()) { names.insert(lock.name); }
    }
    return names;
}

PairSet pairsOf(const std::vector<lockstats::NamePair>& pairs) {
    PairSet out;
    for (const lockstats::NamePair& pair : pairs) { out.insert({pair.first, pair.second}); }
    return out;
}

std::string joined(const NameSet& names) {
    std::ostringstream out;
    for (const std::string& name : names) { out << name << ' '; }
    return out.str();
}

std::string joined(const std::vector<std::string>& names) {
    std::ostringstream out;
    for (const std::string& name : names) { out << name << ' '; }
    return out.str();
}

std::string joined(const PairSet& pairs) {
    std::ostringstream out;
    for (const auto& [first, second] : pairs) { out << '(' << first << ", " << second << ") "; }
    return out.str();
}

void expectExactly(const std::string& law, const NameSet& observed,
                   std::span<const LockName> listed) {
    INFO(law << " observed: " << joined(observed));
    NameSet names;
    for (const LockName& entry : listed) { names.insert(entry.lock); }
    for (const std::string& lock : observed) {
        if (names.count(lock) == 0) { FAIL_CHECK(law << ": " << lock << " is not on the list"); }
    }
    for (const LockName& entry : listed) {
        if (observed.count(entry.lock) == 0) {
            FAIL_CHECK(law << ": " << entry.lock << " (" << allowanceName(entry.why)
                           << ") is listed but no longer observed; delete it");
        }
    }
    CHECK(observed.size() == listed.size());
}

void expectExactly(const std::string& law, const PairSet& observed,
                   std::span<const LockPair> listed) {
    INFO(law << " observed: " << joined(observed));
    PairSet pairs;
    for (const LockPair& entry : listed) { pairs.insert({entry.first, entry.second}); }
    for (const auto& [first, second] : observed) {
        if (pairs.count({first, second}) == 0) {
            FAIL_CHECK(law << ": (" << first << ", " << second << ") is not on the list");
        }
    }
    for (const LockPair& entry : listed) {
        if (observed.count({entry.first, entry.second}) == 0) {
            FAIL_CHECK(law << ": (" << entry.first << ", " << entry.second << ") ("
                           << allowanceName(entry.why)
                           << ") is listed but no longer observed; delete it");
        }
    }
    CHECK(observed.size() == listed.size());
}

bool findCycle(const PairSet& edges, std::vector<std::string>& cycle) {
    std::map<std::string, std::vector<std::string>> next;
    for (const auto& [from, to] : edges) { next[from].push_back(to); }
    std::map<std::string, int> state;
    std::vector<std::string> path;
    std::function<bool(const std::string&)> visit = [&](const std::string& node) {
        state[node] = 1;
        path.push_back(node);
        for (const std::string& to : next[node]) {
            if (state[to] == 1) {
                cycle.assign(std::find(path.begin(), path.end(), to), path.end());
                cycle.push_back(to);
                return true;
            }
            if (state[to] == 0 && visit(to)) { return true; }
        }
        path.pop_back();
        state[node] = 2;
        return false;
    };
    for (const auto& [from, to] : edges) {
        if (state[from] == 0 && visit(from)) { return true; }
    }
    return false;
}

LawRun wiredRun() {
    LawRun run = runTheHotPathsTogether();
    INFO(run.failed);
    REQUIRE(run.failed.empty());
    REQUIRE(run.snap.overflows == 0U);
    return run;
}

} // namespace

TEST_CASE("lock law 1: the SDL input thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("SdlInput law", acquiredBy(run.snap, dt::ThreadRole::SdlInput),
                  kSdlInputMayAcquire);
}

TEST_CASE("lock law 2: the raw-HID read thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("UsbReader law", acquiredBy(run.snap, dt::ThreadRole::UsbReader),
                  kUsbReaderMayAcquire);
}

TEST_CASE("lock law 3: the receive thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("Receive law", acquiredBy(run.snap, dt::ThreadRole::Receive), kReceiveMayAcquire);
}

TEST_CASE("lock law 4: the locks held across a blocking call are exactly today's",
          "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("blocking law", pairsOf(run.snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 5: every nesting edge is today's, and the order has no cycle",
          "[lockstats][laws]") {
    const LawRun run = wiredRun();
    const PairSet edges = pairsOf(run.snap.edges);
    std::vector<std::string> cycle;
    const bool cyclic = findCycle(edges, cycle);
    INFO("cycle: " << joined(cycle));
    CHECK_FALSE(cyclic);
    expectExactly("order law", edges, kOrderMayNest);
}

TEST_CASE("lock law 6: the mic capture thread takes exactly today's locks", "[lockstats][laws]") {
    const LawRun run = wiredRun();
    expectExactly("AudioCapture law", acquiredBy(run.snap, dt::ThreadRole::AudioCapture),
                  kAudioCaptureMayAcquire);
}

TEST_CASE("lock law 7: Moonlight hot path takes zero TrackedMutexes on SdlInput, UsbReader, and "
          "MoonlightRx and routes feedback directly without GUI bounce",
          "[lockstats][laws][moonlight]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);

    const std::array<std::uint8_t, 16> key = {0x3C, 0x1F, 0x8A, 0x52, 0x07, 0xE4, 0x96, 0x2B,
                                              0xD1, 0x68, 0x4E, 0xA5, 0x13, 0xF0, 0x7D, 0xC9};
    dish::test::MoonlightFakeControlHost mlHost(key);
    REQUIRE(mlHost.listening());

    lockstats::reset();
    {
        hp::HotPathRig rig(0, [](int) { return hp::LoopbackSatellite::Handler{}; });
        REQUIRE(rig.startBridge());
        const hp::VirtualPad pad("Moonlight lock law pad");
        const QString padId = pad.deviceId();
        REQUIRE(pad.ok());
        REQUIRE(hp::pumpUntil([&] { return padPresent(rig.bridge(), padId); }));
        REQUIRE(rig.claimDualSense());
        const QString usbSlot = hp::FakeDualSenseGateway::slotId();

        const QString hostIp = QStringLiteral("192.0.2.44");
        const QString hostId = QStringLiteral("ml:ip:192.0.2.44");
        REQUIRE(rig.moonlight().addManualHost(hostIp, QStringLiteral("Moonlight Lock Host")));
        REQUIRE(rig.moonlight().bindSlot(padId, hostId, dish::models::kMoonlightDevicePlayStation,
                                         true, true, true, true,
                                         true) == dish::moonlight::BindOutcome::Bound);
        REQUIRE(rig.moonlight().bindSlot(usbSlot, hostId, dish::models::kMoonlightDevicePlayStation,
                                         true, true, true, true,
                                         true) == dish::moonlight::BindOutcome::Bound);

        dish::net::MoonlightSession* session = nullptr;
        for (auto* candidate : rig.moonlight().findChildren<dish::net::MoonlightSession*>()) {
            if (candidate->host().ip == hostIp) {
                session = candidate;
                break;
            }
        }
        REQUIRE(session != nullptr);
        REQUIRE(dish::net::MoonlightSessionTestAccess::connectControl(*session, "127.0.0.1",
                                                                      mlHost.port(), key));

        const QStringList slotIds{padId, usbSlot};
        rig.router().republish(slotIds);

        // Subscribe pad 1 (Direct DualSense) to gyro and accel motion at 100 Hz.
        mlHost.send({0x01, 0x55, 0x05, 0x00, 0x01, 0x00, 100, 0x00, dish::moonlight::kMotionGyro});
        mlHost.send({0x01, 0x55, 0x05, 0x00, 0x01, 0x00, 100, 0x00, dish::moonlight::kMotionAccel});
        REQUIRE(hp::pumpUntil([session] {
            return session->motionWanted(1, dish::moonlight::kMotionGyro) &&
                   session->motionWanted(1, dish::moonlight::kMotionAccel);
        }));

        // Reset lockstats AFTER setup so we strictly assert steady-state hot-path execution.
        lockstats::reset();
        const std::uint64_t rumblesBefore = rig.router().rumblesRouted();
        const std::uint64_t lightbarsBefore = rig.router().lightbarsRouted();

        {
            const Worker stimulus(dt::ThreadRole::Other, kTick,
                                  [&pad](std::uint32_t tick) { pad.setRightX(stickValue(tick)); });
            const Worker reader(dt::ThreadRole::UsbReader, kTick, [&rig](std::uint32_t tick) {
                rig.usbGateway().deliver(movingFingerReport(tick));
            });
            const Worker hostFeedback(
                dt::ThreadRole::Other, kFeedbackPeriod, [&mlHost](std::uint32_t tick) {
                    const auto lo = static_cast<std::uint16_t>(kRumbleBase + (tick % kRumbleSteps));
                    // RUMBLE_DATA for pad 0 (SDL) and pad 1 (Direct USB).
                    for (std::uint16_t ctrl : {std::uint16_t{0}, std::uint16_t{1}}) {
                        mlHost.send({0x0B, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00,
                                     static_cast<std::uint8_t>(ctrl & 0xFFU),
                                     static_cast<std::uint8_t>(ctrl >> 8U),
                                     static_cast<std::uint8_t>(lo & 0xFFU),
                                     static_cast<std::uint8_t>(lo >> 8U), 0x00, 0x20});
                    }
                    if (tick % kLightbarEvery == 0) {
                        // RGB_LED for pad 0 (SDL) and pad 1 (Direct USB).
                        for (std::uint16_t ctrl : {std::uint16_t{0}, std::uint16_t{1}}) {
                            mlHost.send({0x02, 0x55, 0x05, 0x00,
                                         static_cast<std::uint8_t>(ctrl & 0xFFU),
                                         static_cast<std::uint8_t>(ctrl >> 8U),
                                         static_cast<std::uint8_t>(tick), 0x40, 0x80});
                        }
                    }
                });

            // Deliberately do NOT pump Qt GUI events here: Moonlight rumble and RGB LED must
            // reach the pads directly on MoonlightRx -> SlotRouter without a GUI-thread bounce.
            const auto deadline = hp::Clock::now() + 10s;
            while (hp::Clock::now() < deadline) {
                const bool enoughTraffic = mlHost.inputs() >= 200 &&
                                           rig.router().rumblesRouted() >= rumblesBefore + 20 &&
                                           rig.router().lightbarsRouted() >= lightbarsBefore + 4 &&
                                           pad.rumbles() >= kEnoughPadRumbles &&
                                           rig.usbGateway().writes() >= kEnoughWrites;
                if (enoughTraffic) { break; }
                std::this_thread::sleep_for(5ms);
            }
            CHECK(mlHost.inputs() >= 200);
            CHECK(rig.router().rumblesRouted() >= rumblesBefore + 20);
            CHECK(rig.router().lightbarsRouted() >= lightbarsBefore + 4);
            CHECK(pad.rumbles() >= kEnoughPadRumbles);
            CHECK(rig.usbGateway().writes() >= kEnoughWrites);
        }

        const lockstats::Snapshot snap = lockstats::snapshot();
        REQUIRE(snap.overflows == 0U);
        expectExactly("Moonlight SdlInput law", acquiredBy(snap, dt::ThreadRole::SdlInput),
                      kSdlInputMayAcquire);
        expectExactly("Moonlight UsbReader law", acquiredBy(snap, dt::ThreadRole::UsbReader),
                      kUsbReaderMayAcquire);
        expectExactly("Moonlight MoonlightRx law", acquiredBy(snap, dt::ThreadRole::MoonlightRx),
                      kMoonlightRxMayAcquire);
        expectExactly("Moonlight nesting law", pairsOf(snap.edges), kOrderMayNest);
        expectExactly("Moonlight blocking law", pairsOf(snap.blocking), kBlockingMayHold);
    }
}

TEST_CASE("lock law 7b: Moonlight async start(), HDR_MODE, MOTION_EVENT, fallback feedback, and "
          "disconnect() take zero TrackedMutexes on MoonlightRx, zero nesting, and zero blocking "
          "under lock (WIN-26)",
          "[lockstats][laws][moonlight][win26]") {
    dish::test::ensureApp();
    const dish::net::WinsockInit winsock;
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);

    const std::array<std::uint8_t, 16> key = {0x4A, 0x2B, 0x9C, 0x1D, 0x8E, 0x3F, 0x70, 0x61,
                                              0x52, 0x43, 0x34, 0x25, 0x16, 0x07, 0xF8, 0xE9};
    dish::test::MoonlightFakeControlHost mlHost(key);
    REQUIRE(mlHost.listening());

    dish::models::MoonlightHost host;
    host.ip = QStringLiteral("127.0.0.1");
    host.paired = true;

    lockstats::reset();
    {
        dish::net::MoonlightSession session(host, dish::moonlight::Identity{}, nullptr);
        int hdrSignals = 0;
        int rumbleSignals = 0;
        int motionSignals = 0;
        QObject::connect(&session, &dish::net::MoonlightSession::hdrModeChanged, &session,
                         [&hdrSignals](bool) { ++hdrSignals; });
        QObject::connect(&session, &dish::net::MoonlightSession::rumbleReceived, &session,
                         [&rumbleSignals](int, std::uint16_t, std::uint16_t) { ++rumbleSignals; });
        QObject::connect(
            &session, &dish::net::MoonlightSession::motionRequested, &session,
            [&motionSignals](std::uint16_t, std::uint16_t, std::uint8_t) { ++motionSignals; });

        dish::net::RtspHandshakeResult named{};
        named.controlPort = mlHost.port();
        dish::net::MoonlightSessionTestAccess::startControlAsync(session, key, named);
        REQUIRE(hp::pumpUntil(
            [&] { return session.phase() == dish::moonlight::SessionPhase::Streaming; }));

        // Exercise HDR_MODE, MOTION_EVENT, and fallback RUMBLE_DATA (no direct handlers installed)
        // on MoonlightRx, followed by clean local Teardown (control_->disconnect()).
        mlHost.send({0x0E, 0x01, 0x01, 0x00, 0x01});
        mlHost.send({0x01, 0x55, 0x05, 0x00, 0x00, 0x00, 100, 0x00, dish::moonlight::kMotionGyro});
        mlHost.send(
            {0x0B, 0x01, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x20});
        REQUIRE(hp::pumpUntil(
            [&] { return hdrSignals >= 1 && motionSignals >= 1 && rumbleSignals >= 1; }));

        session.prepareForSleep();
        REQUIRE(hp::pumpUntil(
            [&] { return session.phase() == dish::moonlight::SessionPhase::Closed; }));
    }

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Moonlight async MoonlightRx law", acquiredBy(snap, dt::ThreadRole::MoonlightRx),
                  kMoonlightRxMayAcquire);
    expectExactly("Moonlight async nesting law", pairsOf(snap.edges), kOrderMayNest);
    expectExactly("Moonlight async blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 8: ScreenMediaSocket and LaneReceiver take zero TrackedMutexes on MediaReceive",
          "[lockstats][laws][screen]") {
    const dish::net::WinsockInit winsock;
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);

    dish::source::screen::ScreenMediaSocket receiverSock;
    dish::source::screen::ScreenMediaSocket senderSock;
    REQUIRE(receiverSock.open());
    REQUIRE(senderSock.open());

    const auto receiverAddr =
        dish::source::screen::ScreenMediaSocket::parseIpv4("127.0.0.1", receiverSock.localPort());
    const auto senderAddr =
        dish::source::screen::ScreenMediaSocket::parseIpv4("127.0.0.1", senderSock.localPort());
    REQUIRE(receiverAddr.valid());
    REQUIRE(senderAddr.valid());

    dish::screen::ViewerIdentity identity;
    dish::screen::StreamOffer offer{};
    offer.streamId = 0x51525354U;
    offer.cipher = dish::screen::MediaCipher::ChaCha20Poly1305;
    offer.maxFrameBytes = 128U * 1024U;
    offer.reportEveryFrames = 1U;
    offer.fps = 60U;
    std::array<std::uint8_t, dish::screen::kMediaKeyBytes> pairingKey{};
    pairingKey.fill(0x2AU);
    dish::screen::StreamSalt streamSalt{};
    streamSalt.fill(0x7CU);

    dish::screen::StreamKeys keys;
    REQUIRE(identity.deriveOnce(offer.streamId, pairingKey, streamSalt, identity.tag(), keys));

    dish::screen::MediaSeal hostDownSeal;
    REQUIRE(hostDownSeal.arm(offer.cipher, keys.down, offer.streamId));

    dish::screen::DecoderLink decoderLink;
    dish::screen::SoundLink soundLink;
    dish::screen::ViewerCounters counters;
    dish::screen::StreamClock clock;

    struct Sink {
        dish::source::screen::ScreenMediaSocket* sock = nullptr;
        dish::source::screen::MediaEndpoint host{};
        std::atomic<std::uint64_t> sentUp{0U};
        std::atomic<std::uint64_t> frameWakes{0U};
    } sink{&receiverSock, senderAddr};

    dish::screen::LanePort port{};
    port.context = &sink;
    port.send = [](void* ctx, const std::uint8_t* datagram, std::size_t len) noexcept {
        auto* s = static_cast<Sink*>(ctx);
        if (s->sock->sendTo(s->host, datagram, len)) {
            s->sentUp.fetch_add(1U, std::memory_order_relaxed);
        }
    };
    port.frameReady = [](void* ctx) noexcept {
        static_cast<Sink*>(ctx)->frameWakes.fetch_add(1U, std::memory_order_relaxed);
    };
    port.soundReady = [](void*) noexcept {};

    dish::screen::LaneReceiver lane(offer, keys, decoderLink, soundLink, counters, port);
    REQUIRE(lane.isArmed());

    dish::screen::ScreenTelemetryMailbox telemetryMailbox;
    dish::source::screen::ScreenVideoSink videoSink;
    std::atomic<std::uint64_t> sinkNotifies{0U};
    videoSink.setFrameReadyCallback([&] { sinkNotifies.fetch_add(1U, std::memory_order_relaxed); });

    lockstats::reset();
    std::atomic<bool> stopRx{false};
    std::thread rxThread([&] {
        const dt::ScopedThreadRole role(dt::ThreadRole::MediaReceive);
        dish::source::screen::DatagramBatch batch;
        while (!stopRx.load(std::memory_order_acquire)) {
            const std::size_t n = receiverSock.receiveBatch(batch);
            const std::uint64_t nowUs = clock.nowUs();
            for (std::size_t i = 0U; i < n; ++i) {
                if (batch.sender(i) != senderAddr) { continue; }
                lane.onDatagram(batch.bytes(i), batch.length(i), nowUs);
            }
            lane.settle(clock.nowUs());
            // Return any completed slots immediately so the store never stalls,
            // exercising lock-free telemetry mailbox and video sink on the hot path.
            dish::screen::ReadyFrame ready;
            while (decoderLink.ready.tryPop(ready)) {
                decoderLink.givenBack.tryPush(ready.slot);
                decoderLink.decoded.tryPush(
                    dish::screen::DecodedFrame{ready.frame, clock.nowUs(), true});
                dish::screen::ScreenTelemetryPod pod{};
                pod.captureUs = counters.captureUs.load(std::memory_order_relaxed);
                pod.encodeUs = counters.encodeUs.load(std::memory_order_relaxed);
                pod.hostQueueUs = counters.hostQueueUs.load(std::memory_order_relaxed);
                pod.hdrActive = ready.hdr10 ? 1U : 0U;
                telemetryMailbox.publish(pod);
                static_cast<void>(telemetryMailbox.readPod());

                dish::source::screen::PresentedVideoFrame vf{};
                vf.kind = dish::source::screen::PresentedVideoFrame::Kind::Empty;
                vf.frameNumber = ready.frame;
                vf.presentedUs = clock.nowUs();
                static_cast<void>(videoSink.publish(vf));
                dish::source::screen::PresentedVideoFrame outVf{};
                std::uint64_t serial = 0U;
                static_cast<void>(videoSink.takePending(outVf, serial));
            }
            receiverSock.wait(2'000ULL);
        }
    });

    // Send a PROBE, a D-95 0x07 CURSOR packet, and 30 single-shard HDR10 video
    // frames with capture10us/encode10us over real loopback UDP.
    std::array<std::uint8_t, dish::screen::kMediaDatagramMaxBytes> wire{};
    std::array<std::uint8_t, dish::screen::kProbeMinBytes> probe{};
    probe[0] = dish::screen::kKindProbe;
    dish::bits::storeBe16(probe.data() + 2, 1U);
    std::fill(probe.begin() + 4, probe.end(), static_cast<std::uint8_t>(0xA5U));
    std::uint64_t hostPktNum = 1U;
    std::size_t wireLen = hostDownSeal.seal(hostPktNum++, probe.data(), probe.size(), wire.data());
    REQUIRE(wireLen > 0U);
    REQUIRE(senderSock.sendTo(receiverAddr, wire.data(), wireLen));

    std::array<std::uint8_t, dish::screen::kCursorHeaderBytes> cursorPlain{};
    dish::screen::CursorHeader curHdr{};
    curHdr.visible = true;
    curHdr.x = 640;
    curHdr.y = 360;
    const std::size_t curPlainLen = dish::screen::encodeCursor(cursorPlain.data(), curHdr);
    REQUIRE(curPlainLen == dish::screen::kCursorHeaderBytes);
    wireLen = hostDownSeal.seal(hostPktNum++, cursorPlain.data(), curPlainLen, wire.data());
    REQUIRE(wireLen > 0U);
    REQUIRE(senderSock.sendTo(receiverAddr, wire.data(), wireLen));

    std::array<std::uint8_t, 128> inner{};
    for (std::uint32_t frame = 1U; frame <= 30U; ++frame) {
        dish::screen::VideoHeader hdr{};
        hdr.keyframe = (frame == 1U);
        hdr.hdr10 = true;
        hdr.capture10us = 180U;
        hdr.encode10us = 340U;
        hdr.captureAgeUs = 7'000U;
        hdr.frame = frame;
        hdr.refFrame = frame == 1U ? 0U : (frame - 1U);
        hdr.frameBytes = 32U;
        hdr.dataShards = 1U;
        hdr.parityShards = 0U;
        hdr.shard = 0U;
        hdr.sendTimeUs = frame * 16'666U;
        dish::screen::encodeVideoHeader(inner.data(), hdr);
        std::fill_n(inner.data() + dish::screen::kVideoHeaderBytes, 32U,
                    static_cast<std::uint8_t>(frame));
        wireLen = hostDownSeal.seal(hostPktNum++, inner.data(),
                                    dish::screen::kVideoHeaderBytes + 32U, wire.data());
        REQUIRE(wireLen > 0U);
        REQUIRE(senderSock.sendTo(receiverAddr, wire.data(), wireLen));
        std::this_thread::sleep_for(1ms);
    }

    const auto deadline = hp::Clock::now() + 3s;
    while (hp::Clock::now() < deadline && (sink.frameWakes.load(std::memory_order_relaxed) < 10U ||
                                           sink.sentUp.load(std::memory_order_relaxed) == 0U)) {
        std::this_thread::sleep_for(5ms);
    }
    stopRx.store(true, std::memory_order_release);
    receiverSock.wake();
    rxThread.join();

    CHECK(sink.frameWakes.load(std::memory_order_relaxed) >= 10U);
    CHECK(sink.sentUp.load(std::memory_order_relaxed) >= 1U);
    CHECK(counters.captureUs.load(std::memory_order_relaxed) == 1'800U);
    CHECK(counters.encodeUs.load(std::memory_order_relaxed) == 3'400U);
    CHECK(counters.hostQueueUs.load(std::memory_order_relaxed) == 1'800U);
    CHECK(counters.hdr10Active.load(std::memory_order_relaxed));
    CHECK(counters.cursorVisible.load(std::memory_order_relaxed));
    CHECK(counters.cursorX.load(std::memory_order_relaxed) == 640);
    CHECK(counters.cursorY.load(std::memory_order_relaxed) == 360);
    CHECK(sinkNotifies.load(std::memory_order_relaxed) >= 10U);

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Screen MediaReceive law", acquiredBy(snap, dt::ThreadRole::MediaReceive),
                  kMediaReceiveMayAcquire);
    expectExactly("Screen blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 9: SpeakerPlayoutEngine takes zero TrackedMutexes on Playout with a real open "
          "voice",
          "[lockstats][laws][audio]") {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    class CountingAudioGateway final : public dish::source::audio::AudioDeviceGateway {
      public:
        std::atomic<std::uint64_t> queuedCalls{0U};
        std::vector<std::string> captureDeviceNames() override { return {}; }
        std::vector<std::string> playbackDeviceNames() override { return {"Controller Speaker"}; }
        int playbackDeviceChannels(const std::string&) override { return 2; }
        int openCapture(const std::string&,
                        std::function<void(const std::int16_t*, std::size_t)>) override {
            return dish::source::audio::kNoAudioDevice;
        }
        void closeCapture(int) override {}
        int openPlayback(const std::string&, int) override { return 1; }
        bool queuePlayback(int, const std::int16_t*, std::size_t) override {
            queuedCalls.fetch_add(1U, std::memory_order_relaxed);
            return true;
        }
        std::size_t queuedPlaybackBytes(int) override { return 0U; }
        void resumePlayback(int) override {}
        void closePlayback(int) override {}
    };

    CountingAudioGateway gateway;
    dish::source::audio::SpeakerPlayoutEngine engine(
        &gateway,
        [] { return dish::audio::OpusStreamDecoder::create(dish::audio::Stream::Speaker); },
        dish::source::audio::PlayoutDispatch::Worker);

    dish::source::audio::SpeakerVoiceTarget target;
    target.connectionId = "conn-1";
    target.controllerIndex = 0;
    target.slotId = "slot-1";
    target.playbackDeviceName = "Controller Speaker";
    target.lane = dish::source::audio::PlayoutLane::Speaker;
    target.deviceChannels = 2;
    engine.reconcile({target});

    auto opusEnc = dish::audio::OpusStreamEncoder::create(dish::audio::Stream::Speaker);
    REQUIRE(opusEnc != nullptr);
    const std::array<std::int16_t, dish::proto::kAudioFrameSamples * 2> pcm{};
    std::array<std::uint8_t, 128> encoded{};
    const std::size_t encLen = opusEnc->encode(pcm.data(), dish::proto::kAudioFrameSamples,
                                               encoded.data(), encoded.size());
    REQUIRE(encLen > 0U);

    lockstats::reset();
    // kPlayoutPendingFrames is 8, so pace in 4-frame bursts and wait for the
    // playout worker to drain each burst before pushing the next.
    for (std::uint16_t burst = 0; burst < 6; ++burst) {
        const std::uint64_t before = gateway.queuedCalls.load(std::memory_order_relaxed);
        for (std::uint16_t i = 0; i < 4; ++i) {
            const auto seq = static_cast<std::uint16_t>(burst * 4 + i + 1);
            engine.deliver("conn-1", 0, dish::source::audio::PlayoutLane::Speaker, seq,
                           encoded.data(), encLen);
        }
        const auto burstDeadline = hp::Clock::now() + 1s;
        while (hp::Clock::now() < burstDeadline &&
               gateway.queuedCalls.load(std::memory_order_relaxed) < before + 4U) {
            std::this_thread::sleep_for(2ms);
        }
    }
    CHECK(gateway.queuedCalls.load(std::memory_order_relaxed) >= 20U);

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Playout law", acquiredBy(snap, dt::ThreadRole::Playout), kPlayoutMayAcquire);
    expectExactly("Playout Receive law", acquiredBy(snap, dt::ThreadRole::Receive),
                  kReceiveMayAcquire);
    expectExactly("Playout blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 10: MicCaptureEngine and OpusStreamEncoder take zero TrackedMutexes on "
          "AudioCapture",
          "[lockstats][laws][audio]") {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    dish::test::FakeAudioGateway gateway;
    dish::source::audio::MicCaptureEngine engine(
        &gateway, [] { return dish::audio::OpusStreamEncoder::create(dish::audio::Stream::Mic); });

    std::atomic<std::uint64_t> sentCount{0U};
    dish::source::audio::MicCaptureTarget target;
    target.slotId = "slot-mic";
    target.captureDeviceName = "Controller Mic";
    target.send = [&sentCount](std::uint16_t, const std::uint8_t*, std::size_t) {
        sentCount.fetch_add(1U, std::memory_order_relaxed);
        return true;
    };
    engine.reconcile({target});

    auto* cap = gateway.captureFor("Controller Mic");
    REQUIRE(cap != nullptr);

    lockstats::reset();
    std::thread captureThread([cap] {
        const dt::ScopedThreadRole role(dt::ThreadRole::AudioCapture);
        std::array<std::int16_t, dish::proto::kAudioFrameSamples> pcm{};
        pcm.fill(1024);
        for (int i = 0; i < 30; ++i) { cap->onSamples(pcm.data(), pcm.size()); }
    });
    captureThread.join();

    CHECK(sentCount.load(std::memory_order_relaxed) == 30U);
    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Real AudioCapture law", acquiredBy(snap, dt::ThreadRole::AudioCapture),
                  kAudioCaptureMayAcquire);
    expectExactly("Real AudioCapture blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 11: ScreenVideoSink publishes and takes frames with zero TrackedMutexes on "
          "MediaDecode",
          "[lockstats][laws][screen]") {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    dish::source::screen::ScreenVideoSink sink;
    std::atomic<std::uint64_t> callbacks{0U};
    sink.setFrameReadyCallback(
        [&callbacks] { callbacks.fetch_add(1U, std::memory_order_relaxed); });

    std::array<std::shared_ptr<dish::source::screen::CpuVideoFrame>, 3> pool;
    for (auto& slot : pool) {
        slot = std::make_shared<dish::source::screen::CpuVideoFrame>();
        slot->width = 64U;
        slot->height = 36U;
        slot->yStride = 64U;
        slot->uvStride = 64U;
        slot->yPlane.assign(64U * 36U, 0x80U);
        slot->uvPlane.assign(64U * 18U, 0x80U);
    }

    lockstats::reset();
    std::thread decodeThread([&sink, &pool] {
        const dt::ScopedThreadRole role(dt::ThreadRole::MediaDecode);
        for (std::uint32_t i = 0U; i < 120U; ++i) {
            dish::source::screen::PresentedVideoFrame frame;
            frame.kind = dish::source::screen::PresentedVideoFrame::Kind::CpuNv12;
            frame.frameNumber = i + 1U;
            frame.presentedUs = static_cast<std::uint64_t>(i + 1U) * 16'666ULL;
            frame.cpu = pool[i % pool.size()];
            sink.publish(std::move(frame));
        }
    });

    std::uint64_t taken = 0U;
    std::uint64_t serial = 0U;
    dish::source::screen::PresentedVideoFrame out;
    while (decodeThread.joinable()) {
        if (sink.takePending(out, serial)) { ++taken; }
        if (callbacks.load(std::memory_order_relaxed) >= 120U) { break; }
        std::this_thread::yield();
    }
    decodeThread.join();
    if (sink.takePending(out, serial)) { ++taken; }

    CHECK(callbacks.load(std::memory_order_relaxed) == 120U);
    CHECK(taken >= 1U);
    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Screen MediaDecode law", acquiredBy(snap, dt::ThreadRole::MediaDecode),
                  kMediaDecodeMayAcquire);
    expectExactly("Screen MediaDecode blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 12: SoundDecoder, PlaybackBuffer, and AudioRenderFeeder take zero "
          "TrackedMutexes on MediaAudio",
          "[lockstats][laws][screen]") {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    dish::screen::PlaybackBuffer buffer;
    dish::screen::SoundDecoder decoder(buffer);
    REQUIRE(decoder.isReady());

    // Pre-encode real 5 ms 48 kHz stereo Opus tone packets BEFORE the lock
    // measurement window so SoundDecoder::take() executes full opus_decode,
    // RED recovery, PLC concealment, PlaybackBuffer::add, and AudioRenderFeeder::fill.
    int opusErr = OPUS_OK;
    OpusEncoder* enc = opus_encoder_create(static_cast<opus_int32>(dish::screen::kSoundRateHz),
                                           static_cast<int>(dish::screen::kSoundChannels),
                                           OPUS_APPLICATION_RESTRICTED_LOWDELAY, &opusErr);
    REQUIRE(opusErr == OPUS_OK);
    REQUIRE(enc != nullptr);

    constexpr std::size_t kTotalEncoded = 48U;
    std::vector<std::vector<std::uint8_t>> encoded;
    encoded.reserve(kTotalEncoded);
    constexpr std::size_t kPacketSamples =
        static_cast<std::size_t>(dish::screen::kSoundPacketFrames) * dish::screen::kSoundChannels;
    constexpr double kTwoPi = 6.283185307179586;
    for (std::size_t step = 0U; step < kTotalEncoded; ++step) {
        std::array<std::int16_t, kPacketSamples> pcm{};
        for (std::size_t i = 0U; i < dish::screen::kSoundPacketFrames; ++i) {
            const double t = static_cast<double>((step * dish::screen::kSoundPacketFrames) + i) /
                             static_cast<double>(dish::screen::kSoundRateHz);
            const auto sample = static_cast<std::int16_t>(12000.0 * std::sin(kTwoPi * 440.0 * t));
            pcm[i * 2U] = sample;
            pcm[(i * 2U) + 1U] = sample;
        }
        std::vector<std::uint8_t> pktBytes(256U, 0U);
        const int n =
            opus_encode(enc, pcm.data(), static_cast<int>(dish::screen::kSoundPacketFrames),
                        pktBytes.data(), static_cast<opus_int32>(pktBytes.size()));
        REQUIRE(n > 0);
        pktBytes.resize(static_cast<std::size_t>(n));
        encoded.push_back(std::move(pktBytes));
    }
    opus_encoder_destroy(enc);

    std::vector<dish::screen::SoundPacket> stream;
    stream.reserve(kTotalEncoded);
    auto appendPacket = [&](std::uint32_t seq, std::size_t idx,
                            const std::vector<std::uint8_t>* red) {
        dish::screen::SoundPacket pkt{};
        pkt.seq = seq;
        pkt.sendTimeUs = seq * dish::screen::kSoundPacketUs;
        const auto& pri = encoded[idx];
        pkt.primaryBytes = static_cast<std::uint16_t>(pri.size());
        std::memcpy(pkt.bytes.data(), pri.data(), pri.size());
        if (red != nullptr) {
            pkt.previousBytes = static_cast<std::uint16_t>(red->size());
            std::memcpy(pkt.bytes.data() + pri.size(), red->data(), red->size());
        }
        stream.push_back(pkt);
    };
    // Build realistic sequence: normal frames 1..10, drop 11 (recovered via RED on 12),
    // normal 13..20, drop 21..22 without RED (triggers PLC on 23), normal 24..44.
    for (std::uint32_t seq = 1U; seq <= 44U; ++seq) {
        if (seq == 11U || seq == 21U || seq == 22U) { continue; }
        const std::vector<std::uint8_t>* red = (seq == 12U) ? &encoded[10U] : nullptr;
        appendPacket(seq, static_cast<std::size_t>(seq - 1U), red);
    }

    dish::screen::AudioRenderFeeder feeder;
    feeder.configure(
        dish::screen::MixFormatInfo{dish::screen::MixSampleFormat::Float32, 48000U, 2U});

    bool producedNonZeroAudio = false;
    lockstats::reset();
    std::thread audioThread([&decoder, &buffer, &feeder, &stream, &producedNonZeroAudio] {
        const dt::ScopedThreadRole role(dt::ThreadRole::MediaAudio);
        std::array<std::uint8_t, 480U * 2U * sizeof(float)> renderOut{};
        for (const auto& pkt : stream) {
            decoder.take(pkt);
            feeder.fill(buffer, renderOut.data(), dish::screen::kSoundPacketFrames);
            if (!producedNonZeroAudio) {
                for (std::size_t off = 0U; off + sizeof(float) <= renderOut.size();
                     off += sizeof(float)) {
                    float v = 0.0F;
                    std::memcpy(&v, renderOut.data() + off, sizeof(float));
                    if (std::fabs(v) > 0.001F) {
                        producedNonZeroAudio = true;
                        break;
                    }
                }
            }
        }
    });
    audioThread.join();

    CHECK(producedNonZeroAudio);
    CHECK(decoder.redundantRecovered() == 1ULL);
    CHECK(decoder.concealedPackets() == 2ULL);

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("Screen MediaAudio law", acquiredBy(snap, dt::ThreadRole::MediaAudio),
                  kMediaAudioMayAcquire);
    expectExactly("Screen MediaAudio blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 13: HandleReportWriter holds zero TrackedMutexes across blocking HID writes",
          "[lockstats][laws][usb]") {
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);
    const std::array<std::uint8_t, 64> report{0x02U};

    lockstats::reset();
#ifdef _WIN32
    HANDLE nul = ::CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    REQUIRE(nul != INVALID_HANDLE_VALUE);
    {
        dish::source::usb::HandleReportWriter writer(nul, 64U, 64U);
        CHECK(writer.write(report.data(), report.size()));
        CHECK(writer.writeFeature(report.data(), report.size()) ==
              dish::source::usb::FeatureWrite::Refused);
    }
    ::CloseHandle(nul);
#else
    dish::source::usb::HandleReportWriter writer(nullptr, 64U, 64U);
    CHECK_FALSE(writer.write(report.data(), report.size()));
    CHECK(writer.writeFeature(report.data(), report.size()) ==
          dish::source::usb::FeatureWrite::Refused);
#endif

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("HID blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

TEST_CASE("lock law 14: ClientReaper holds zero TrackedMutexes across blocking client teardown",
          "[lockstats][laws][reaper]") {
    const dish::net::WinsockInit winsock;
    const dt::ScopedThreadRole gui(dt::ThreadRole::Gui);

    lockstats::reset();
    {
        dish::net::ClientReaper reaper;
        auto client = std::make_shared<dish::net::SatelliteClient>();
        REQUIRE(client->openSocket("127.0.0.1", 59877));
        reaper.retire(std::move(client));
        reaper.drain();
    }

    const lockstats::Snapshot snap = lockstats::snapshot();
    REQUIRE(snap.overflows == 0U);
    expectExactly("ClientReaper blocking law", pairsOf(snap.blocking), kBlockingMayHold);
}

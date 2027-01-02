// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "SDLGamepadBridge.h"

#include "core/input/HidTransport.h"
#include "core/input/PadIdentity.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/input/VirtualPadFilter.h"
#include "core/reducer/BatteryRouting.h"
#include "JoystickMapping.h"
#include "PumpWaiter.h"
#include "core/input/SdlMotionConvert.h"
#include "source/system/ThreadPriority.h"
#include "Util/HostBattery.h"

#include <SDL2/SDL.h>

#include <QCoreApplication>
#include <QLoggingCategory>
#include <QMetaObject>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace dish::input {

namespace {

Q_LOGGING_CATEGORY(lcDishInput, "dish.input")

// Noise floor for every newly-attached controller: ~10 % of the int16 stick
// range and ~5 % of the 0..255 trigger range. Fixed values because SDL2 exposes
// no per-device flat/fuzz the way the Android input framework does.
constexpr std::int16_t kDefaultStickFlat = 3277;
constexpr std::uint8_t kDefaultTriggerFlat = 13;

// Rejects loopback/virtual controllers while protecting Steam Virtual Gamepad
// when solo and built-in Windows handheld pads (ERR-WIRE-14, DESK-EDGE-01/03).
bool shouldRejectSdlIndex(int deviceIndex, bool isRawJoystick, bool hasOtherPhysicalOrBuiltInOpen,
                          bool allowSdlVirtualForTest) {
    const char* rawName = isRawJoystick ? SDL_JoystickNameForIndex(deviceIndex)
                                        : SDL_GameControllerNameForIndex(deviceIndex);
    const char* rawPath = isRawJoystick ? SDL_JoystickPathForIndex(deviceIndex)
                                        : SDL_GameControllerPathForIndex(deviceIndex);
    PadAdmissionFacts facts{};
    facts.name = rawName != nullptr ? std::string_view(rawName) : std::string_view{};
    facts.devicePath = rawPath != nullptr ? std::string_view(rawPath) : std::string_view{};
    facts.vendorId = SDL_JoystickGetDeviceVendor(deviceIndex);
    facts.productId = SDL_JoystickGetDeviceProduct(deviceIndex);
    facts.sdlIsVirtual =
        !allowSdlVirtualForTest && (SDL_JoystickIsVirtual(deviceIndex) == SDL_TRUE);
    facts.hasOtherPhysicalOrBuiltInOpen = hasOtherPhysicalOrBuiltInOpen;
    facts.isRawJoystickFallback = false;
    return evaluatePadAdmission(facts) != PadAdmissionVerdict::Accept;
}

// SDL exposes no continuous battery level on Windows: XInput pads report only
// EMPTY/LOW/MEDIUM/FULL, and HID DualSense and some 8BitDo pads report UNKNOWN
// because their charging info rides separate hidraw paths. The four real
// readings become a coarse percent; WIRED and UNKNOWN carry no controller charge
// at all, so the pad has no reading of its own rather than a fake number.
std::optional<reducer::BatterySample> padBatteryFromPowerLevel(SDL_JoystickPowerLevel pl) {
    switch (pl) {
    case SDL_JOYSTICK_POWER_EMPTY:
        return reducer::BatterySample{5, reducer::kBatteryStatusDischarging};
    case SDL_JOYSTICK_POWER_LOW:
        return reducer::BatterySample{25, reducer::kBatteryStatusDischarging};
    case SDL_JOYSTICK_POWER_MEDIUM:
        return reducer::BatterySample{60, reducer::kBatteryStatusDischarging};
    case SDL_JOYSTICK_POWER_FULL:
        return reducer::BatterySample{100, reducer::kBatteryStatusDischarging};
    case SDL_JOYSTICK_POWER_WIRED:
    case SDL_JOYSTICK_POWER_UNKNOWN:
    default:
        return std::nullopt;
    }
}

reducer::BatterySample decodeHostBattery(std::uint16_t packed) noexcept {
    const auto raw = static_cast<unsigned int>(packed);
    return reducer::BatterySample{static_cast<std::uint8_t>(raw & 0xFFU),
                                  static_cast<std::uint8_t>((raw >> 8U) & 0xFFU)};
}

std::uint16_t packHostBattery(const util::BatteryReading& reading) noexcept {
    return static_cast<std::uint16_t>((static_cast<unsigned int>(reading.status) << 8U) |
                                      static_cast<unsigned int>(reading.level));
}

constexpr std::chrono::seconds kBatteryPollInterval{30};
constexpr std::chrono::milliseconds kSdlFeedbackMinCadence{12};

#ifdef _WIN32
struct RawXInputVibration {
    WORD wLeftMotorSpeed = 0U;
    WORD wRightMotorSpeed = 0U;
};
using XInputSetStateFn = DWORD(WINAPI*)(DWORD, RawXInputVibration*);

XInputSetStateFn resolveXInputSetState() noexcept {
    static const XInputSetStateFn kFn = []() noexcept -> XInputSetStateFn {
        HMODULE mod = ::LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (mod == nullptr) {
            mod = ::LoadLibraryExW(L"xinput9_1_0.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
        if (mod == nullptr) { return nullptr; }
        const FARPROC raw = ::GetProcAddress(mod, "XInputSetState");
        if (raw == nullptr) { return nullptr; }
        XInputSetStateFn fn = nullptr;
        std::memcpy(static_cast<void*>(&fn), static_cast<const void*>(&raw), sizeof(fn));
        return fn;
    }();
    return kFn;
}

#endif

PadTransport transportOf(SDL_Joystick* js) {
    constexpr std::size_t kDriverSignature = 14;
    const char* path = SDL_JoystickPath(js);
    return padTransportOf(SDL_JoystickGetGUID(js).data[kDriverSignature],
                          path != nullptr ? std::string_view(path) : std::string_view{});
}

QString padIdentity(SDL_Joystick* js, const PadTransport& transport) {
    char guid[64] = {0};
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), guid, sizeof(guid));
    if (transport.xinputSlot.has_value()) {
        return QString::fromStdString(xinputPadIdentity(guid, *transport.xinputSlot));
    }
    QString model = QStringLiteral("guid:") + QString::fromLatin1(guid);
    if (const char* serial = SDL_JoystickGetSerial(js); serial != nullptr && serial[0] != '\0') {
        return model + QStringLiteral("/serial:") + QString::fromUtf8(serial);
    }
    if (const char* path = SDL_JoystickPath(js); path != nullptr && path[0] != '\0') {
        return model + QStringLiteral("/path:") + QString::fromUtf8(path);
    }
    return model;
}

} // namespace

#ifdef _WIN32
bool SDLGamepadBridge::vibrateXInputPad(std::uint8_t slot, std::uint16_t strong,
                                        std::uint16_t weak) noexcept {
    const XInputSetStateFn fn = resolveXInputSetState();
    if (fn == nullptr) { return false; }
    RawXInputVibration vib{strong, weak};
    return fn(slot, &vib) == ERROR_SUCCESS;
}
#else
bool SDLGamepadBridge::vibrateXInputPad(std::uint8_t, std::uint16_t, std::uint16_t) noexcept {
    return false;
}
#endif

// The family a pad's USB identity resolves to through the database in force when it attaches.
usbparse::HidParser SDLGamepadBridge::resolvedFamily(int vendorId, int productId) const {
    return models_->resolve(vendorId, productId).parser;
}

SDLGamepadBridge::SDLGamepadBridge(GamepadInputProcessor* processor,
                                   const controllerdb::PadModelResolver& models, QObject* parent)
    : QObject(parent), processor_(processor), models_(&models) {
    batteryPollTimer_.setInterval(1000);
    QObject::connect(&batteryPollTimer_, &QTimer::timeout, this,
                     &SDLGamepadBridge::onBatteryPollTick);
}

SDLGamepadBridge::~SDLGamepadBridge() { stop(); }

void SDLGamepadBridge::refreshCachedHostBattery() noexcept {
    cachedHostBattery_.store(packHostBattery(util::readHostBattery()), std::memory_order_release);
}

void SDLGamepadBridge::start(pump::PumpPolicy policy) {
    if (running_.exchange(true)) { return; }
    policy_ = policy;
    refreshCachedHostBattery();
    if (QCoreApplication::instance() != nullptr) {
        QMetaObject::invokeMethod(&batteryPollTimer_, "start", Qt::AutoConnection);
    }
    thread_ = std::thread([this] { runLoop(); });
}

void SDLGamepadBridge::stop() {
    if (!running_.exchange(false, std::memory_order_seq_cst)) {
        drainRetiredInputs();
        return;
    }
    if (QCoreApplication::instance() != nullptr) {
        QMetaObject::invokeMethod(&batteryPollTimer_, "stop", Qt::AutoConnection);
    }
    idleWake_.notify();
    if (thread_.joinable()) { thread_.join(); }
    drainRetiredInputs();
}

bool SDLGamepadBridge::overlayBatteriesLocked() const {
    bool moved = false;
    for (Device& d : devices_) {
        if (!d.id.startsWith(QLatin1String("sdl:"))) { continue; }
        bool ok = false;
        const int parsedIid = QStringView(d.id).mid(4).toInt(&ok);
        if (!ok) { continue; }
        for (const BatterySlot& slot : batterySlots_) {
            if (slot.iid.load(std::memory_order_acquire) != parsedIid) { continue; }
            const unsigned int packed = slot.reading.load(std::memory_order_acquire);
            const auto level = static_cast<std::uint8_t>(packed & 0xFFU);
            const auto status = static_cast<std::uint8_t>((packed >> 8U) & 0xFFU);
            if (d.batteryLevel != level || d.batteryStatus != status) {
                d.batteryLevel = level;
                d.batteryStatus = status;
                moved = true;
            }
            break;
        }
    }
    return moved;
}

void SDLGamepadBridge::onBatteryPollTick() {
    drainRetiredInputs();
    refreshCachedHostBattery();
    const std::uint64_t gen = batteryGeneration_.load(std::memory_order_acquire);
    if (gen == seenBatteryGeneration_) { return; }
    seenBatteryGeneration_ = gen;
    bool moved = false;
    {
        std::lock_guard<thread::TrackedMutex> lock(devicesMtx_);
        if (auto next = devicesBox_.take()) { devices_ = std::move(*next); }
        moved = overlayBatteriesLocked();
    }
    if (moved) { emit devicesChanged(); }
}

QList<SDLGamepadBridge::Device> SDLGamepadBridge::devices() const {
    std::lock_guard<thread::TrackedMutex> lock(devicesMtx_);
    if (auto next = devicesBox_.take()) { devices_ = std::move(*next); }
    static_cast<void>(overlayBatteriesLocked());
    return devices_;
}

void SDLGamepadBridge::publishDevices() {
    std::vector<const Pad*> open;
    open.reserve(kMaxPads);
    for (const Pad& pad : pads_) {
        if (pad.kind != PadKind::Free) { open.push_back(&pad); }
    }
    std::sort(open.begin(), open.end(), [](const Pad* a, const Pad* b) { return a->iid < b->iid; });
    auto list = std::make_unique<QList<Device>>();
    list->reserve(static_cast<qsizetype>(open.size()));
    for (const Pad* pad : open) { list->append(pad->device); }
    devicesBox_.publish(std::move(list));
    QMetaObject::invokeMethod(this, "devicesChanged", Qt::QueuedConnection);
}

void SDLGamepadBridge::applySdlHints() {
    // Allow controller input while Dish's window is unfocused (e.g. playing in
    // borderless/multi-monitor or background streaming, DESK-EDGE-03).
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    // Positional (Xbox-layout) buttons, not label-based, because the USB-direct
    // decoders map by physical position. Without this hint a Switch Pro would
    // disagree with itself across the SDL and Direct paths.
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "0");
    // SDL2's RawInput joystick backend leaks ~200 USER objects per second on
    // Windows 11 while any joystick is attached, exhausting the process's
    // 10,000-object quota in under a minute — after which no Qt timer or
    // window can be created and the app quietly stops working (measured via
    // GetGuiResources; the leak bisects exactly to SDL_JOYSTICK_RAWINPUT).
    // Xbox pads fall back to the XInput backend, whose semantics this app
    // already assumes; everything else rides HIDAPI/DirectInput. SDL_SetHint
    // is normal priority, so the environment variable still overrides for
    // diagnosis.
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    // A Sony pad on Bluetooth wakes in its simple report mode, where SDL's
    // HIDAPI driver sees buttons and sticks and nothing else: no rumble, no
    // lightbar, no gyro, no touchpad, no effects, and SDL reports none of them
    // as capabilities either. These hints open the pad in enhanced mode
    // instead, so a Bluetooth DualSense or DualShock 4 attaches with the same
    // surfaces as a wired one. The cost SDL documents is that the pad stays in
    // that mode until it is power-cycled, which confuses DirectInput apps that
    // are not SDL; a pad attached to Dish is being forwarded, not shared.
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_RUMBLE, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS4_RUMBLE, "1");
}

// False when SDL will not start at all, which leaves the bridge with no devices rather than a
// half-initialised one.
bool SDLGamepadBridge::initSdl() {
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) != 0) { return false; }
    SDL_GameControllerEventState(SDL_ENABLE);
    // Joystick event delivery is a separate opt-in even though SDL_INIT_JOYSTICK is already up.
    // Needed so generic pads SDL does not recognise as game controllers still surface.
    SDL_JoystickEventState(SDL_ENABLE);
    return true;
}

std::optional<std::size_t> SDLGamepadBridge::slotOf(int iid) const {
    for (std::size_t slot = 0; slot < pads_.size(); ++slot) {
        if (pads_[slot].kind != PadKind::Free && pads_[slot].iid == iid) { return slot; }
    }
    return std::nullopt;
}

SDLGamepadBridge::Pad* SDLGamepadBridge::padFor(int iid) {
    const auto slot = slotOf(iid);
    return slot.has_value() ? &pads_[*slot] : nullptr;
}

SDLGamepadBridge::Pad* SDLGamepadBridge::claimPad(int iid, PadKind kind) {
    for (std::size_t idx = 0; idx < pads_.size(); ++idx) {
        Pad& pad = pads_[idx];
        if (pad.kind != PadKind::Free) { continue; }
        pad = Pad{};
        pad.iid = iid;
        pad.kind = kind;
        pad.id = "sdl:" + std::to_string(iid);
        pad.device.id = QString::fromStdString(pad.id);
        batterySlots_[idx].reading.store(0x00FFU, std::memory_order_relaxed);
        batterySlots_[idx].iid.store(iid, std::memory_order_release);
        ++openPads_;
        return &pad;
    }
    return nullptr;
}

void SDLGamepadBridge::releasePad(Pad& pad) {
    const auto idx = static_cast<std::size_t>(&pad - pads_.data());
    if (idx < batterySlots_.size()) {
        batterySlots_[idx].iid.store(-1, std::memory_order_release);
        batterySlots_[idx].reading.store(0x00FFU, std::memory_order_relaxed);
    }
    if (!pad.id.empty()) { processor_->remove(pad.id); }
    pad = Pad{};
    --openPads_;
}

// Pushed from here rather than owned by the processor because the bridge is the only thing that
// knows when a device shows up; the processor learns the id before the GUI's device list does,
// so a user's dead zones set from that list land on the same record.
void SDLGamepadBridge::detachFeedbackTarget(const Pad& pad) noexcept {
    if (!pad.index.has_value() || *pad.index >= feedbackTargets_.size()) { return; }
    FeedbackTarget& target = feedbackTargets_[*pad.index];
    if (target.active.exchange(false, std::memory_order_acq_rel)) {
        feedbackEpoch_.waitQuiescent();
    }
    target.kind = PadKind::Free;
    target.gc = nullptr;
    target.js = nullptr;
    target.directRumble = {};
    target.parser = usbparse::HidParser::None;
    target.effectState = {};
    target.hasLastRumble = false;
    target.deferredRumble = false;
    target.xinputRumbleHasExpiry = false;
    target.hasLastLed = false;
    target.deferredLed = false;
}

void SDLGamepadBridge::registerPad(Pad& pad) {
    pad.index = processor_->add(pad.id);
    // Feedback left for a device that held this index before is not this pad's.
    if (pad.index.has_value()) {
        mailboxes_[*pad.index].clear();
        FeedbackTarget& target = feedbackTargets_[*pad.index];
        target.kind = pad.kind;
        target.gc = pad.gc;
        target.js = pad.js;
        const auto slot = directRumbleSlot(pad.transport);
        if (slot.has_value()) {
#ifdef _WIN32
            if (xinputRumble_ == &vibrateXInputPad) { static_cast<void>(resolveXInputSetState()); }
#endif
            target.directRumble = DirectRumble{xinputRumble_, *slot};
        } else {
            target.directRumble = {};
        }
        target.parser = pad.device.parser;
        target.effectState = {};
        target.hasLastRumble = false;
        target.deferredRumble = false;
        target.xinputRumbleHasExpiry = false;
        target.hasLastLed = false;
        target.deferredLed = false;
        target.active.store(true, std::memory_order_release);
    }
    processor_->setDeadzones(pad.id, {kDefaultStickFlat, kDefaultTriggerFlat});
    applyInputs(pad);
}

void SDLGamepadBridge::applyInputs(Pad& pad) const {
    pad.suppressed = inputs_->suppressed.count(pad.id) != 0;
    const auto it = inputs_->remaps.find({pad.device.vendorId, pad.device.productId});
    pad.remap = it != inputs_->remaps.end() ? it->second : JoystickRemap{};
}

void SDLGamepadBridge::drainRetiredInputs() {
    const Inputs* obsolete = nullptr;
    while (retiredInputs_.tryPop(obsolete)) { delete obsolete; }
}

void SDLGamepadBridge::adoptInputs() {
    // Wait until a retirement slot is free so SdlInput NEVER calls operator
    // delete on the 2 kHz hot thread.
    if (retiredInputs_.claim() == nullptr) { return; }
    auto next = inputsBox_.take();
    if (!next) { return; }
    const Inputs* prev = inputs_.release();
    inputs_ = std::move(next);
    if (prev != nullptr) { static_cast<void>(retiredInputs_.tryPush(prev)); }
    for (Pad& pad : pads_) {
        if (pad.kind != PadKind::Free) { applyInputs(pad); }
    }
}

void SDLGamepadBridge::onControllerAdded(const SDL_Event& ev) {
    const bool hasPhysicalOpen = std::any_of(pads_.begin(), pads_.end(), [](const Pad& p) {
        return p.kind != PadKind::Free &&
               !isSteamVirtualGamepad(p.device.vendorId, p.device.productId,
                                      p.device.name.toStdString());
    });
    if (shouldRejectSdlIndex(ev.cdevice.which, false, hasPhysicalOpen,
                             allowSdlVirtualForTest_.load(std::memory_order_acquire))) {
        return;
    }
    SDL_GameController* gc = SDL_GameControllerOpen(ev.cdevice.which);
    if (gc == nullptr) { return; }
    SDL_Joystick* js = SDL_GameControllerGetJoystick(gc);
    const int iid = SDL_JoystickInstanceID(js);
    Pad* const pad = claimPad(iid, PadKind::Controller);
    if (pad == nullptr) {
        qCWarning(lcDishInput) << "no room for another pad; closing" << iid;
        SDL_GameControllerClose(gc);
        return;
    }
    pad->gc = gc;
    pad->js = js;
    const auto* name = SDL_GameControllerName(gc);
    Device& d = pad->device;
    d.name = QString::fromUtf8(name != nullptr ? name : "Gamepad");
    // SDL's enable call returns success even for a device with no such sensor, so Has and Set
    // must both agree before a sensor is marked capable.
    const bool gyro = SDL_GameControllerHasSensor(gc, SDL_SENSOR_GYRO) == SDL_TRUE &&
                      SDL_GameControllerSetSensorEnabled(gc, SDL_SENSOR_GYRO, SDL_TRUE) == 0;
    const bool accel = SDL_GameControllerHasSensor(gc, SDL_SENSOR_ACCEL) == SDL_TRUE &&
                       SDL_GameControllerSetSensorEnabled(gc, SDL_SENSOR_ACCEL, SDL_TRUE) == 0;
    d.motionCapable = gyro || accel;
    d.hasLightbar = SDL_GameControllerHasLED(gc) == SDL_TRUE;
    d.hasTouchpad = SDL_GameControllerGetNumTouchpads(gc) > 0;
    d.hasRumble = SDL_GameControllerHasRumble(gc) == SDL_TRUE;
    d.hasTriggerRumble = SDL_GameControllerHasRumbleTriggers(gc) == SDL_TRUE;
    d.hasExtendedButtons = hasExtendedButtons(gc);
    // SDL returns 0 when it cannot read the descriptor, which the twin-dedup pairing treats as
    // "no identity".
    d.vendorId = SDL_GameControllerGetVendor(gc);
    d.productId = SDL_GameControllerGetProduct(gc);
    pad->transport = transportOf(js);
    // SDL's device path is the Win32 HID interface path for HIDAPI, RawInput and DirectInput pads,
    // so the marker check spots a Bluetooth link. XInput's names a slot and WGI has none: both read
    // as not-Bluetooth, which fails safe to the wired presentation.
    const char* devPath = SDL_GameControllerPath(gc);
    d.bluetooth = devPath != nullptr && dish::input::isBluetoothHidDevicePath(devPath);
    d.bluetoothLink = devPath != nullptr ? dish::input::bluetoothLinkOfHidPath(devPath)
                                         : dish::input::BluetoothLink::None;
    d.parser = resolvedFamily(d.vendorId, d.productId);
    d.identity = padIdentity(js, pad->transport);
    pad->shadow.seed(gc);

    // One-shot capability dump: type, ids and GUID together pin which mapping SDL applied, so a
    // "my pad doesn't work" report is diagnosable without a debugger.
    char guidBuf[64] = {0};
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), guidBuf, sizeof(guidBuf));
    qCInfo(lcDishInput) << "DEVCAPS id=" << d.id << "name=" << d.name
                        << "driver=" << QByteArrayView(padDriverName(pad->transport.driver))
                        << "type=" << static_cast<int>(SDL_GameControllerGetType(gc))
                        << "vid=" << QString::number(d.vendorId, 16)
                        << "pid=" << QString::number(d.productId, 16) << "guid=" << guidBuf
                        << "gyro=" << gyro << "accel=" << accel << "led=" << d.hasLightbar
                        << "rumble=" << d.hasRumble << "bt=" << d.bluetooth;

    registerPad(*pad);
    publishDevices();
    rebuildState(*pad);
}

void SDLGamepadBridge::onControllerRemoved(const SDL_Event& ev) {
    Pad* const pad = padFor(ev.cdevice.which);
    if (pad == nullptr || pad->kind != PadKind::Controller) { return; }
    thread::blockingRegion("sdl.close");
    detachFeedbackTarget(*pad);
    SDL_GameControllerClose(pad->gc);
    releasePad(*pad);
    publishDevices();
}

// One pass over what SDL knows about a raw joystick, in the order the tables need it; a split
// would put the DEVCAPS line on a different page from the reads it covers.
void SDLGamepadBridge::onJoystickAdded(const SDL_Event& ev) {
    // Unlike every other event here, this `which` is a device INDEX, not
    // an instance id — it matches SDL_JoystickOpen's argument.
    const int which = ev.jdevice.which;
    // A game controller ALSO emits joystick events, and the controller
    // path owns recognised pads. Opening one here would double it.
    if (SDL_IsGameController(which) == SDL_TRUE) { return; }
    const bool hasPhysicalOpen = std::any_of(pads_.begin(), pads_.end(), [](const Pad& p) {
        return p.kind != PadKind::Free &&
               !isSteamVirtualGamepad(p.device.vendorId, p.device.productId,
                                      p.device.name.toStdString());
    });
    if (shouldRejectSdlIndex(which, true, hasPhysicalOpen,
                             allowSdlVirtualForTest_.load(std::memory_order_acquire))) {
        return;
    }
    SDL_Joystick* js = SDL_JoystickOpen(which);
    if (js == nullptr) { return; }
    const int numButtons = SDL_JoystickNumButtons(js);
    const int numAxes = SDL_JoystickNumAxes(js);
    const int numHats = SDL_JoystickNumHats(js);
    const SDL_JoystickType jsType = SDL_JoystickGetType(js);
    const bool isSensorOrNonPad = (jsType == SDL_JOYSTICK_TYPE_UNKNOWN && numButtons < 4);
    if (!meetsRawJoystickCapabilityFloor(numButtons, numAxes, numHats, isSensorOrNonPad)) {
        SDL_JoystickClose(js);
        return;
    }
    const int iid = SDL_JoystickInstanceID(js);
    Pad* const pad = claimPad(iid, PadKind::Joystick);
    if (pad == nullptr) {
        qCWarning(lcDishInput) << "no room for another pad; closing" << iid;
        SDL_JoystickClose(js);
        return;
    }
    pad->js = js;
    const auto* name = SDL_JoystickName(js);
    Device& d = pad->device;
    d.name = QString::fromUtf8(name != nullptr ? name : "Joystick");
    // SDL's joystick API exposes no IMU, LED or controller type, so a raw
    // joystick surfaces as a plain Xbox-kind pad with neither.
    d.vendorId = SDL_JoystickGetVendor(js);
    d.productId = SDL_JoystickGetProduct(js);
    const char* devPath = SDL_JoystickPath(js);
    d.bluetooth = devPath != nullptr && dish::input::isBluetoothHidDevicePath(devPath);
    d.bluetoothLink = devPath != nullptr ? dish::input::bluetoothLinkOfHidPath(devPath)
                                         : dish::input::BluetoothLink::None;
    d.parser = resolvedFamily(d.vendorId, d.productId);
    d.hasRumble = SDL_JoystickHasRumble(js) == SDL_TRUE;
    d.isRawJoystick = true;
    pad->transport = transportOf(js);
    d.identity = padIdentity(js, pad->transport);
    char guidBuf[64] = {0};
    SDL_JoystickGetGUIDString(SDL_JoystickGetGUID(js), guidBuf, sizeof(guidBuf));
    qCInfo(lcDishInput) << "DEVCAPS(joystick) id=" << d.id << "name=" << d.name
                        << "axes=" << SDL_JoystickNumAxes(js)
                        << "buttons=" << SDL_JoystickNumButtons(js)
                        << "hats=" << SDL_JoystickNumHats(js)
                        << "vid=" << QString::number(d.vendorId, 16)
                        << "pid=" << QString::number(d.productId, 16) << "guid=" << guidBuf
                        << "bt=" << d.bluetooth;
    registerPad(*pad);
    publishDevices();
    rebuildJoystickState(*pad);
}

void SDLGamepadBridge::onJoystickRemoved(const SDL_Event& ev) {
    // Absent for a controller-path device, so this only acts on raw joysticks we actually opened.
    Pad* const pad = padFor(ev.jdevice.which);
    if (pad == nullptr || pad->kind != PadKind::Joystick) { return; }
    thread::blockingRegion("sdl.close");
    detachFeedbackTarget(*pad);
    SDL_JoystickClose(pad->js);
    releasePad(*pad);
    publishDevices();
}

bool SDLGamepadBridge::isRawJoystick(int iid) const {
    const auto slot = slotOf(iid);
    return slot.has_value() && pads_[*slot].kind == PadKind::Joystick;
}

void SDLGamepadBridge::markDirty(int iid) {
    if (const auto slot = slotOf(iid); slot.has_value()) { dirty_.mark(*slot); }
}

// One report per moved pad per cycle, however many of its axes and buttons SDL reported.
void SDLGamepadBridge::rebuildDirty() {
    dirty_.drain([this](std::size_t slot) {
        Pad& pad = pads_[slot];
        if (pad.kind == PadKind::Controller) { rebuildState(pad); }
        if (pad.kind == PadKind::Joystick) { rebuildJoystickState(pad); }
    });
}

// One raw-joystick event. The tracked state always rebuilds; the capture page is offered the event
// only when it is listening AND the event was deliberate, which is the gate that keeps idle stick
// jitter and button releases from being read as an assignment. The four call sites differ only in
// what "deliberate" means for their kind.
void SDLGamepadBridge::onRawJoystickInput(int iid, CaptureKind kind, int index, int value,
                                          bool deliberate) {
    // A game controller's own joystick events land here too; its controller events carry the input.
    if (isRawJoystick(iid)) { markDirty(iid); }
    if (!deliberate) { return; }
    // Checked second: the flag keeps capture free when off, and it is read per event rather than
    // held, because the page can be left at any point in this loop.
    if (!captureEnabled_.load(std::memory_order_relaxed)) { return; }
    maybeEmitCapture(iid, static_cast<int>(kind), index, value);
}

// One arm per SDL event kind, each a forward. Long because SDL has this many kinds; a split
// would put a second name between an event and the handler already named for it.
void SDLGamepadBridge::dispatchSdlEvent(const SDL_Event& ev) {
    switch (ev.type) {
    case SDL_CONTROLLERDEVICEADDED:
        onControllerAdded(ev);
        break;
    case SDL_CONTROLLERDEVICEREMOVED:
        onControllerRemoved(ev);
        break;
    case SDL_CONTROLLERDEVICEREMAPPED:
        if (Pad* pad = padFor(ev.cdevice.which); pad != nullptr && pad->gc != nullptr) {
            pad->shadow.seed(pad->gc);
            markDirty(pad->iid);
        }
        break;
    case SDL_JOYDEVICEADDED:
        onJoystickAdded(ev);
        break;
    case SDL_JOYDEVICEREMOVED:
        onJoystickRemoved(ev);
        break;
    case SDL_CONTROLLERAXISMOTION:
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
        if (Pad* pad = padFor(ev.cdevice.which); pad != nullptr && pad->shadow.apply(ev)) {
            markDirty(pad->iid);
        }
        break;
    case SDL_AUDIODEVICEADDED:
    case SDL_AUDIODEVICEREMOVED:
        // Delivered here because this loop is the process's one SDL event pump; the audio subsystem
        // itself is SdlAudioGateway's (see the signal's comment). A pad's own endpoints appear a
        // beat after its HID interface, so this edge is what re-runs the route matcher.
        QMetaObject::invokeMethod(this, "audioDevicesChanged", Qt::QueuedConnection);
        break;
    case SDL_JOYAXISMOTION:
        onRawJoystickInput(ev.jaxis.which, CaptureKind::Axis, ev.jaxis.axis, ev.jaxis.value,
                           captureAxisPasses(ev.jaxis.value));
        break;
    case SDL_JOYBUTTONDOWN:
        onRawJoystickInput(ev.jbutton.which, CaptureKind::Button, ev.jbutton.button, 1,
                           captureButtonPasses());
        break;
    case SDL_JOYBUTTONUP:
        // A release is not an assignment, so it rebuilds and offers nothing.
        onRawJoystickInput(ev.jbutton.which, CaptureKind::Button, ev.jbutton.button, 0,
                           /*deliberate=*/false);
        break;
    case SDL_JOYHATMOTION:
        onRawJoystickInput(ev.jhat.which, CaptureKind::Hat, ev.jhat.hat, ev.jhat.value,
                           captureHatPasses(ev.jhat.value));
        break;
    case SDL_CONTROLLERSENSORUPDATE:
        handleSensorEvent(ev.csensor);
        break;
    case SDL_CONTROLLERTOUCHPADDOWN:
    case SDL_CONTROLLERTOUCHPADMOTION:
    case SDL_CONTROLLERTOUCHPADUP:
        handleTouchpadEvent(ev.ctouchpad);
        break;
    default:
        break;
    }
}

// On the SDL thread, where every handle was opened: SDL's own documentation is explicit that a
// device must be closed from the thread that pumps its events.
void SDLGamepadBridge::closeAllDevices() {
    for (Pad& pad : pads_) {
        if (pad.kind == PadKind::Free) { continue; }
        thread::blockingRegion("sdl.close");
        detachFeedbackTarget(pad);
        if (pad.gc != nullptr) {
            SDL_GameControllerClose(pad.gc);
        } else if (pad.js != nullptr) {
            SDL_JoystickClose(pad.js);
        }
        releasePad(pad);
    }
    dirty_ = {};
    publishDevices();
}

int SDLGamepadBridge::nonSuppressedOpenPads() const {
    if (openPads_ == 0) { return 0; }
    int active = 0;
    for (const Pad& pad : pads_) {
        if (pad.kind != PadKind::Free && !pad.suppressed) { ++active; }
    }
    return active;
}

void SDLGamepadBridge::wakeIfIdle() noexcept {
    if (idleSleeping_.load(std::memory_order_seq_cst)) { idleWake_.notify(); }
}

void SDLGamepadBridge::markMailboxWork() noexcept {
    feedbackPending_.store(true, std::memory_order_seq_cst);
    feedbackWake_.notify();
}

void SDLGamepadBridge::stopFeedbackWorker() {
    feedbackRunning_.store(false, std::memory_order_seq_cst);
    feedbackWake_.notify();
    if (feedbackThread_.joinable()) { feedbackThread_.join(); }
}

void SDLGamepadBridge::feedbackLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Other);
    const source::ScopedThreadPriority priority(thread::ThreadRole::SdlInput);
    bool hasDeferred = false;
    while (feedbackRunning_.load(std::memory_order_acquire)) {
        if (!feedbackPending_.exchange(false, std::memory_order_seq_cst)) {
            const std::uint32_t sleepMs = hasDeferred ? 12U : 50U;
            feedbackWake_.sleepUnlessFor(
                [this] {
                    return !feedbackRunning_.load(std::memory_order_acquire) ||
                           feedbackPending_.load(std::memory_order_acquire);
                },
                sleepMs);
            feedbackPending_.store(false, std::memory_order_seq_cst);
        }
        hasDeferred = drainFeedbackWorker(std::chrono::steady_clock::now(), /*forceFlush=*/false);
    }
    // Final forced flush so bench give-back rumbles and lightbar resets posted
    // just before stop() always land before SdlInput tears down the handles.
    static_cast<void>(drainFeedbackWorker(std::chrono::steady_clock::now(), /*forceFlush=*/true));
    SDL_TLSCleanup();
}

bool SDLGamepadBridge::drainFeedbackWorker(TimePoint now, bool forceFlush) {
    bool anyDeferred = false;
    for (std::size_t idx = 0U; idx < mailboxes_.size(); ++idx) {
        const auto taken = forceFlush ? mailboxes_[idx].takeLast() : mailboxes_[idx].take();
        const thread::GraceGuard<thread::GraceEpoch<1>> guard(feedbackEpoch_, 0U);
        FeedbackTarget& target = feedbackTargets_[idx];
        if (!target.active.load(std::memory_order_acquire)) { continue; }
        if (taken.has_value()) {
            if (applyFeedbackTarget(target, *taken, now, forceFlush)) { anyDeferred = true; }
        }
        if (target.deferredRumble || target.deferredLed || target.xinputRumbleHasExpiry) {
            if (flushDeferredTarget(target, now, forceFlush)) { anyDeferred = true; }
        }
    }
    return anyDeferred;
}

void SDLGamepadBridge::runLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::SdlInput);
    const source::ScopedThreadPriority priority(thread::ThreadRole::SdlInput);
    applySdlHints();
    if (!initSdl()) {
        running_.store(false);
        SDL_TLSCleanup();
        return;
    }

    feedbackRunning_.store(true, std::memory_order_release);
    feedbackThread_ = std::thread([this] { feedbackLoop(); });

    // High-rate pacing (policy_.period, 500 us default) runs ONLY while at least
    // one non-suppressed SDL pad is actively routed, inspected, captured, or on
    // the bench. Otherwise the thread sleeps on a cancellable 50 ms idle wait
    // and wakes immediately on activation, feedback, suppression change, or stop.
    const PumpWaiter waiter(policy_.wait);
    pump::Schedule schedule(pump::Clock::now(), policy_.period);
    bool wasHighRate = false;
    while (running_.load(std::memory_order_relaxed)) {
        adoptInputs();
        const int activeOpenPads = nonSuppressedOpenPads();
        const bool activeSession = highRateActive_.load(std::memory_order_acquire) ||
                                   routedActive_.load(std::memory_order_acquire) ||
                                   captureEnabled_.load(std::memory_order_relaxed);
        const bool highRate =
            pump::cadenceFor(activeOpenPads, activeSession) == pump::PumpCadence::HighRate;
        highRatePumping_.store(highRate, std::memory_order_relaxed);
        if (highRate) {
            if (!wasHighRate) {
                schedule = pump::Schedule(pump::Clock::now(), policy_.period);
                wasHighRate = true;
            }
            waiter.waitUntil(schedule.deadline());
        } else {
            wasHighRate = false;
            idleSleeping_.store(true, std::memory_order_seq_cst);
            const bool sessionWantsHighRate =
                activeOpenPads > 0 && (highRateActive_.load(std::memory_order_seq_cst) ||
                                       routedActive_.load(std::memory_order_seq_cst) ||
                                       captureEnabled_.load(std::memory_order_seq_cst));
            const bool wakeNow = !running_.load(std::memory_order_seq_cst) ||
                                 sessionWantsHighRate ||
                                 suppressionPending_.exchange(false, std::memory_order_seq_cst);
            if (!wakeNow) { idleWake_.waitFor(pump::kIdlePollInterval); }
            idleSleeping_.store(false, std::memory_order_release);
        }
        pumpOnce(pump::Clock::now());
        pumpCycles_.fetch_add(1, std::memory_order_relaxed);
        if (highRate) { schedule.advance(pump::Clock::now()); }
    }
    highRatePumping_.store(false, std::memory_order_relaxed);

    // Stop and join SdlFeedbackWorker (which flushes final bench give-back
    // reports before exiting) BEFORE closing any SDL handles on this thread.
    thread::blockingRegion("sdl.close");
    stopFeedbackWorker();
    closeAllDevices();
    SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK);
    // SDL frees a thread's own storage (its error buffer) only on threads it started; this one is
    // a std::thread, so it hands that back itself.
    SDL_TLSCleanup();
}

void SDLGamepadBridge::pumpOnce(TimePoint now) {
    adoptInputs();
    SDL_PumpEvents();
    std::array<SDL_Event, kPeepBatch> events{};
    int got = 0;
    while ((got = SDL_PeepEvents(events.data(), kPeepBatch, SDL_GETEVENT, SDL_FIRSTEVENT,
                                 SDL_LASTEVENT)) > 0) {
        for (int i = 0; i < got; ++i) { dispatchSdlEvent(events[static_cast<std::size_t>(i)]); }
    }
    rebuildDirty();

    if (now - lastBatterySweep_ >= kBatterySweepInterval) {
        lastBatterySweep_ = now;
        pollBatteries(now);
    }
}

void SDLGamepadBridge::postRumble(GamepadInputProcessor::DeviceIndex device,
                                  std::uint16_t strongMagnitude, std::uint16_t weakMagnitude,
                                  std::uint16_t durationMs) {
    if (device < mailboxes_.size()) {
        mailboxes_[device].postRumble(strongMagnitude, weakMagnitude, durationMs);
        markMailboxWork();
    }
}

void SDLGamepadBridge::setSuppressedDeviceIds(const std::unordered_set<std::string>& ids) {
    drainRetiredInputs();
    {
        std::lock_guard<thread::TrackedMutex> lock(inputsMtx_);
        inputsDraft_.suppressed = ids;
        inputsBox_.publish(std::make_unique<const Inputs>(inputsDraft_));
    }
    suppressionPending_.store(true, std::memory_order_seq_cst);
    wakeIfIdle();
}

void SDLGamepadBridge::setJoystickRemap(int vendorId, int productId, const JoystickRemap& remap) {
    drainRetiredInputs();
    std::lock_guard<thread::TrackedMutex> lock(inputsMtx_);
    inputsDraft_.remaps[{vendorId, productId}] = remap;
    inputsBox_.publish(std::make_unique<const Inputs>(inputsDraft_));
}

void SDLGamepadBridge::clearJoystickRemap(int vendorId, int productId) {
    drainRetiredInputs();
    std::lock_guard<thread::TrackedMutex> lock(inputsMtx_);
    inputsDraft_.remaps.erase({vendorId, productId});
    inputsBox_.publish(std::make_unique<const Inputs>(inputsDraft_));
}

void SDLGamepadBridge::setJoystickCaptureEnabled(bool enabled) {
    captureEnabled_.store(enabled, std::memory_order_seq_cst);
    if (enabled) { wakeIfIdle(); }
}

void SDLGamepadBridge::setHighRateActive(bool active) {
    highRateActive_.store(active, std::memory_order_seq_cst);
    if (active) { wakeIfIdle(); }
}

void SDLGamepadBridge::setRoutedActive(bool active) {
    routedActive_.store(active, std::memory_order_seq_cst);
    if (active) { wakeIfIdle(); }
}

void SDLGamepadBridge::maybeEmitCapture(int iid, int kind, int index, int value) {
    // Re-checked despite the callers' guard, so this is a safe no-op if ever
    // called unguarded.
    if (!captureEnabled_.load(std::memory_order_relaxed)) { return; }
    const Pad* const pad = padFor(iid);
    if (pad == nullptr) { return; }
    // QueuedConnection hops SDL thread to GUI thread; the args are value types,
    // so the cross-thread copy is safe.
    QMetaObject::invokeMethod(this, "rawJoystickInput", Qt::QueuedConnection,
                              Q_ARG(QString, pad->device.id), Q_ARG(int, kind), Q_ARG(int, index),
                              Q_ARG(int, value));
}

// Accel piggy-backs on the next gyro event so the rate limiter sees one stream, not two; a
// gyro-less pad therefore never drives MSG_MOTION, which is fine since it cannot do gyro aim
// anyway. No gyro sample goes out before an accel exists: publishing accel{0,0,0} would ship a
// spurious zero-gravity triple.
//
// Deliberately no rotation here: SDL applies the per-model matrix internally for HIDAPI
// controllers, so samples already arrive in the satellite's right-handed frame and only the units
// need converting.
void SDLGamepadBridge::handleSensorEvent(const SDL_ControllerSensorEvent& ev) {
    const bool isGyro = ev.sensor == SDL_SENSOR_GYRO;
    const bool isAccel = ev.sensor == SDL_SENSOR_ACCEL;
    if (!isGyro && !isAccel) { return; }
    Pad* const pad = padFor(ev.which);
    if (pad == nullptr || !pad->device.motionCapable) { return; }
    if (isAccel) {
        pad->accel = AccelCache{ev.data[0], ev.data[1], ev.data[2]};
        return;
    }
    // Twin-dedup: suppress motion too while USB-direct owns this pad. The accel above is still
    // cached, so the stream resumes on the first gyro sample after the claim is released.
    if (!pad->accel.has_value() || pad->suppressed || !pad->index.has_value()) { return; }

    GamepadInputProcessor::MotionSample sample{};
    sample.gyroX = gyroRadPerSecToInt16(ev.data[0]);
    sample.gyroY = gyroRadPerSecToInt16(ev.data[1]);
    sample.gyroZ = gyroRadPerSecToInt16(ev.data[2]);
    sample.accelX = accelMps2ToInt16(pad->accel->ax);
    sample.accelY = accelMps2ToInt16(pad->accel->ay);
    sample.accelZ = accelMps2ToInt16(pad->accel->az);
    processor_->publishMotion(*pad->index, sample);
}

// `finger` is the 0-based slot; the wire carries only two, so anything higher is dropped.
//
// Only a false-to-true DOWN edge takes a new tracking id, so a MOTION on an already-active finger
// keeps its id. The counter wraps freely: the protocol needs the id to CHANGE on a new contact,
// not to be globally unique.
void SDLGamepadBridge::applyTouchFinger(TouchState& ts, const SDL_ControllerTouchpadEvent& ev) {
    if (ev.finger < 0 || ev.finger >= 2) { return; }
    TouchFinger& f = ts.fingers[static_cast<std::size_t>(ev.finger)];
    if (ev.type == SDL_CONTROLLERTOUCHPADUP) {
        f.active = false;
        return;
    }
    if (ev.type == SDL_CONTROLLERTOUCHPADDOWN && !f.active) { ++f.id; }
    f.active = true;
    f.x = touchpadCoordToInt16(ev.x);
    f.y = touchpadCoordToInt16(ev.y);
}

void SDLGamepadBridge::handleTouchpadEvent(const SDL_ControllerTouchpadEvent& ev) {
    Pad* const pad = padFor(ev.which);
    if (pad == nullptr) { return; }
    applyTouchFinger(pad->touch, ev);
    // Twin-dedup: the touchpad surface is suppressed too while USB-direct owns the pad. The state
    // above is still tracked, so the surface resumes mid-gesture without a stale finger.
    if (pad->suppressed || !pad->index.has_value()) { return; }

    GamepadInputProcessor::TouchpadSample sample{};
    sample.finger0Active = pad->touch.fingers[0].active;
    sample.finger0Id = pad->touch.fingers[0].id;
    sample.finger0X = pad->touch.fingers[0].x;
    sample.finger0Y = pad->touch.fingers[0].y;
    sample.finger1Active = pad->touch.fingers[1].active;
    sample.finger1Id = pad->touch.fingers[1].id;
    sample.finger1X = pad->touch.fingers[1].x;
    sample.finger1Y = pad->touch.fingers[1].y;
    // The clickable-pad switch is an ordinary SDL button, which the shadow already holds.
    sample.buttonPressed = pad->shadow.pressed(SDL_CONTROLLER_BUTTON_TOUCHPAD);
    processor_->publishTouchpad(*pad->index, sample);
}

// Forwarded unconditionally: MSG_BATTERY is a 30 s heartbeat, so the receiver expects a packet
// each interval even when the value is unchanged, and a lost one self-heals on the next tick. A
// device polled for the first time is always due, so a pad that has just attached shows a charge
// without waiting out the interval. Only a moved value hands the GUI a new device list.
//
// The wire takes the lower of the pad's level and this machine's battery (reducer::resolveBattery);
// the device list keeps the pad's own level, or this machine's where SDL has none. This machine's
// battery is read once per sweep, and only when a pad is due.
void SDLGamepadBridge::pollBatteries(TimePoint now) {
    bool anyChange = false;
    std::optional<reducer::BatterySample> host;
    for (std::size_t idx = 0; idx < pads_.size(); ++idx) {
        Pad& pad = pads_[idx];
        if (pad.kind == PadKind::Free || pad.js == nullptr) { continue; }
        const bool first = pad.lastBatteryPoll == TimePoint{};
        if (!first && (now - pad.lastBatteryPoll) < kBatteryPollInterval) { continue; }
        pad.lastBatteryPoll = now;
        if (!host.has_value()) {
            host = decodeHostBattery(cachedHostBattery_.load(std::memory_order_acquire));
        }
        const auto own = padBatteryFromPowerLevel(SDL_JoystickCurrentPowerLevel(pad.js));
        const reducer::RoutedBattery routed = reducer::resolveBattery(own, host);
        if (pad.index.has_value()) {
            const GamepadInputProcessor::BatterySample wire{routed.wire.level, routed.wire.status};
            processor_->publishBattery(*pad.index, wire);
        }
        const reducer::BatterySample shown = routed.display.value_or(*host);
        if (pad.device.batteryLevel == shown.level && pad.device.batteryStatus == shown.status) {
            continue;
        }
        pad.device.batteryLevel = shown.level;
        pad.device.batteryStatus = shown.status;
        const auto packed =
            static_cast<std::uint16_t>((static_cast<unsigned int>(shown.status) << 8U) |
                                       static_cast<unsigned int>(shown.level));
        batterySlots_[idx].reading.store(packed, std::memory_order_release);
        anyChange = true;
    }
    // Publish lock-free without allocating or touching Qt's event queue on SdlInput;
    // the GUI timer picks up the new generation and emits devicesChanged().
    if (anyChange) { batteryGeneration_.fetch_add(1ULL, std::memory_order_release); }
}

void SDLGamepadBridge::postTriggerRumble(GamepadInputProcessor::DeviceIndex device,
                                         std::uint16_t left, std::uint16_t right,
                                         std::uint16_t durationMs) {
    if (device < mailboxes_.size()) {
        mailboxes_[device].postTriggerRumble(left, right, durationMs);
        markMailboxWork();
    }
}

void SDLGamepadBridge::postLightbar(GamepadInputProcessor::DeviceIndex device, std::uint8_t r,
                                    std::uint8_t g, std::uint8_t b) {
    if (device < mailboxes_.size()) {
        mailboxes_[device].postLightbar(r, g, b);
        markMailboxWork();
    }
}

void SDLGamepadBridge::postTriggerEffects(
    GamepadInputProcessor::DeviceIndex device,
    const std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, usbout::kTriggerEffectBlockBytes>& right) {
    if (device < mailboxes_.size()) {
        mailboxes_[device].postTriggerEffects(left, right);
        markMailboxWork();
    }
}

void SDLGamepadBridge::postPlayerLeds(GamepadInputProcessor::DeviceIndex device,
                                      std::uint8_t ledMask) {
    if (device < mailboxes_.size()) {
        mailboxes_[device].postPlayerLeds(ledMask);
        markMailboxWork();
    }
}

void SDLGamepadBridge::postMicLed(GamepadInputProcessor::DeviceIndex device, std::uint8_t state) {
    if (device < mailboxes_.size()) {
        mailboxes_[device].postMicLed(state);
        markMailboxWork();
    }
}

void SDLGamepadBridge::stopMotors(GamepadInputProcessor::DeviceIndex device, bool releaseTriggers) {
    if (device < mailboxes_.size() && mailboxes_[device].stopMotors(releaseTriggers)) {
        markMailboxWork();
    }
}

bool SDLGamepadBridge::applyFeedbackTarget(FeedbackTarget& target,
                                           const OutputMailbox::Taken& taken, TimePoint now,
                                           bool forceFlush) {
    switch (target.kind) {
    case PadKind::Controller:
        return applyControllerTarget(target, taken, now, forceFlush);
    case PadKind::Joystick:
        applyJoystickTarget(target, taken);
        return false;
    case PadKind::Free:
        return false;
    }
    return false;
}

void SDLGamepadBridge::applyJoystickTarget(FeedbackTarget& target,
                                           const OutputMailbox::Taken& taken) {
    const bool wantsRumble = (taken.kinds & output::kRumble) != 0;
    if (!wantsRumble || target.js == nullptr) { return; }
    const OutputState& s = taken.state;
    if (target.hasLastRumble && target.lastStrong == s.strong && target.lastWeak == s.weak &&
        s.durationMs == 0U) {
        return;
    }
    target.hasLastRumble = true;
    target.lastStrong = s.strong;
    target.lastWeak = s.weak;
    SDL_JoystickRumble(target.js, s.strong, s.weak, s.durationMs);
}

bool SDLGamepadBridge::flushDeferredTarget(FeedbackTarget& target, TimePoint now, bool forceFlush) {
    if (target.kind != PadKind::Controller || target.gc == nullptr) {
        target.deferredRumble = false;
        target.deferredLed = false;
        target.xinputRumbleHasExpiry = false;
        return false;
    }
    bool stillDeferred = false;
    if (target.deferredRumble) {
        if (forceFlush || (now - target.lastRumbleAt) >= kSdlFeedbackMinCadence) {
            target.deferredRumble = false;
            target.hasLastRumble = true;
            target.lastStrong = target.deferredStrong;
            target.lastWeak = target.deferredWeak;
            target.lastRumbleAt = now;
            if (target.directRumble(target.deferredStrong, target.deferredWeak)) {
                const bool isZero = (target.deferredStrong == 0U && target.deferredWeak == 0U);
                if (!isZero && target.deferredDurationMs > 0U) {
                    target.xinputRumbleHasExpiry = true;
                    target.xinputRumbleExpiresAt =
                        now + std::chrono::milliseconds(target.deferredDurationMs);
                    stillDeferred = true;
                } else {
                    target.xinputRumbleHasExpiry = false;
                }
            } else {
                target.xinputRumbleHasExpiry = false;
                SDL_GameControllerRumble(target.gc, target.deferredStrong, target.deferredWeak,
                                         target.deferredDurationMs);
            }
        } else {
            stillDeferred = true;
        }
    }
    if (target.xinputRumbleHasExpiry) {
        if (forceFlush || now >= target.xinputRumbleExpiresAt) {
            target.xinputRumbleHasExpiry = false;
            target.hasLastRumble = true;
            target.lastStrong = 0U;
            target.lastWeak = 0U;
            target.lastRumbleAt = now;
            static_cast<void>(target.directRumble(0U, 0U));
        } else {
            stillDeferred = true;
        }
    }
    if (target.deferredLed) {
        if (forceFlush || (now - target.lastLedAt) >= kSdlFeedbackMinCadence) {
            target.deferredLed = false;
            target.hasLastLed = true;
            target.lastR = target.deferredR;
            target.lastG = target.deferredG;
            target.lastB = target.deferredB;
            target.lastLedAt = now;
            SDL_GameControllerSetLED(target.gc, target.deferredR, target.deferredG,
                                     target.deferredB);
        } else {
            stillDeferred = true;
        }
    }
    return stillDeferred;
}

bool SDLGamepadBridge::applyControllerTarget(FeedbackTarget& target,
                                             const OutputMailbox::Taken& taken, TimePoint now,
                                             bool forceFlush) {
    if (target.gc == nullptr) { return false; }
    bool anyDeferred = false;
    const OutputState& s = taken.state;
    if ((taken.kinds & output::kRumble) != 0) {
        const bool isZero = (s.strong == 0U && s.weak == 0U);
        const bool wasZero =
            !target.hasLastRumble || (target.lastStrong == 0U && target.lastWeak == 0U);
        const bool unchanged =
            target.hasLastRumble && target.lastStrong == s.strong && target.lastWeak == s.weak;
        if (unchanged && (isZero || s.durationMs == 0U)) {
            target.deferredRumble = false;
            if (isZero) { target.xinputRumbleHasExpiry = false; }
        } else if (target.directRumble(s.strong, s.weak)) {
            // Direct XInput bypasses SDL_joystick_lock completely; track
            // durationMs so motors stop automatically when the timer expires.
            target.deferredRumble = false;
            target.hasLastRumble = true;
            target.lastStrong = s.strong;
            target.lastWeak = s.weak;
            target.lastRumbleAt = now;
            if (!isZero && s.durationMs > 0U) {
                target.xinputRumbleHasExpiry = true;
                target.xinputRumbleExpiresAt = now + std::chrono::milliseconds(s.durationMs);
                anyDeferred = true;
            } else {
                target.xinputRumbleHasExpiry = false;
            }
        } else if (!forceFlush && !isZero && !wasZero && target.hasLastRumble &&
                   (now - target.lastRumbleAt) < kSdlFeedbackMinCadence) {
            // Coalesce high-frequency non-zero -> non-zero SDL rumble updates
            // to minimize SDL_joystick_lock contention with 2 kHz SdlInput.
            target.deferredRumble = true;
            target.deferredStrong = s.strong;
            target.deferredWeak = s.weak;
            target.deferredDurationMs = s.durationMs;
            anyDeferred = true;
        } else {
            target.deferredRumble = false;
            target.xinputRumbleHasExpiry = false;
            target.hasLastRumble = true;
            target.lastStrong = s.strong;
            target.lastWeak = s.weak;
            target.lastRumbleAt = now;
            SDL_GameControllerRumble(target.gc, s.strong, s.weak, s.durationMs);
        }
    }
    if ((taken.kinds & output::kTriggerRumble) != 0) {
        SDL_GameControllerRumbleTriggers(target.gc, s.leftTriggerMotor, s.rightTriggerMotor,
                                         s.triggerRumbleMs);
    }
    if ((taken.kinds & output::kLightbar) != 0) {
        const bool isOff = (s.r == 0U && s.g == 0U && s.b == 0U);
        const bool wasOff =
            !target.hasLastLed || (target.lastR == 0U && target.lastG == 0U && target.lastB == 0U);
        const bool unchanged =
            target.hasLastLed && target.lastR == s.r && target.lastG == s.g && target.lastB == s.b;
        if (unchanged && !forceFlush) {
            target.deferredLed = false;
        } else if (!forceFlush && !isOff && !wasOff && target.hasLastLed &&
                   (now - target.lastLedAt) < kSdlFeedbackMinCadence) {
            target.deferredLed = true;
            target.deferredR = s.r;
            target.deferredG = s.g;
            target.deferredB = s.b;
            anyDeferred = true;
        } else {
            target.deferredLed = false;
            target.hasLastLed = true;
            target.lastR = s.r;
            target.lastG = s.g;
            target.lastB = s.b;
            target.lastLedAt = now;
            SDL_GameControllerSetLED(target.gc, s.r, s.g, s.b);
        }
    }
    const usbparse::HidParser parser = target.parser;
    std::array<std::uint8_t, usbout::kMaxOutputReportBytes> report{};
    if ((taken.kinds & output::kTriggerEffects) != 0) {
        sendEffectTarget(
            target,
            usbout::buildTriggerEffectsReport(parser, target.effectState, s.leftTrigger.data(),
                                              s.rightTrigger.data(), report.data(), report.size()),
            report);
    }
    if ((taken.kinds & output::kPlayerLeds) != 0) {
        sendEffectTarget(target,
                         usbout::buildPlayerLedsReport(parser, target.effectState, s.ledMask,
                                                       /*seq=*/0, report.data(), report.size()),
                         report);
    }
    if ((taken.kinds & output::kMicLed) != 0) {
        sendEffectTarget(target,
                         usbout::buildMicMuteLedReport(parser, target.effectState, s.micLedState,
                                                       report.data(), report.size()),
                         report);
    }
    return anyDeferred;
}

void SDLGamepadBridge::sendEffectTarget(
    FeedbackTarget& target, std::size_t reportBytes,
    const std::array<std::uint8_t, usbout::kMaxOutputReportBytes>& report) {
    if (target.gc == nullptr ||
        reportBytes < usbout::kDs5EffectBodyOffset + usbout::kDs5EffectBodyBytes) {
        return;
    }
    SDL_GameControllerSendEffect(target.gc, report.data() + usbout::kDs5EffectBodyOffset,
                                 static_cast<int>(usbout::kDs5EffectBodyBytes));
}

// A pad claimed by USB-direct streams over raw-HID only, so dropping here is what stops the
// satellite seeing it twice.
void SDLGamepadBridge::rebuildState(Pad& pad) {
    if (pad.suppressed || !pad.index.has_value()) { return; }
    processor_->publish(*pad.index, mapGamepad(pad.shadow.snapshot()));
}

void SDLGamepadBridge::rebuildJoystickState(Pad& pad) {
    if (pad.suppressed || !pad.index.has_value() || pad.js == nullptr) { return; }
    // Fixed caps keep the hot path allocation-free, and the buffers live on this frame so the
    // snapshot can borrow rather than own them.
    std::int16_t axes[kMaxJoystickAxes] = {0};
    bool buttons[kMaxJoystickButtons] = {false};
    std::uint8_t hats[kMaxJoystickHats] = {0};
    const JoystickSnapshot snap = readJoystick(pad.js, axes, buttons, hats);
    processor_->publish(*pad.index, mapJoystick(snap, pad.remap));
}

// Sized to the device's real counts, so the mapper's bounds checks see the true extent.
JoystickSnapshot SDLGamepadBridge::readJoystick(SDL_Joystick* js,
                                                std::int16_t (&axes)[kMaxJoystickAxes],
                                                bool (&buttons)[kMaxJoystickButtons],
                                                std::uint8_t (&hats)[kMaxJoystickHats]) {
    const int axisCount = std::min(SDL_JoystickNumAxes(js), kMaxJoystickAxes);
    const int buttonCount = std::min(SDL_JoystickNumButtons(js), kMaxJoystickButtons);
    const int hatCount = std::min(SDL_JoystickNumHats(js), kMaxJoystickHats);
    for (int i = 0; i < axisCount; ++i) { axes[i] = SDL_JoystickGetAxis(js, i); }
    for (int i = 0; i < buttonCount; ++i) { buttons[i] = SDL_JoystickGetButton(js, i) != 0; }
    for (int i = 0; i < hatCount; ++i) { hats[i] = SDL_JoystickGetHat(js, i); }

    JoystickSnapshot snap{};
    snap.axes = axes;
    snap.axisCount = axisCount;
    snap.buttons = buttons;
    snap.buttonCount = buttonCount;
    snap.hats = hats;
    snap.hatCount = hatCount;
    return snap;
}

} // namespace dish::input

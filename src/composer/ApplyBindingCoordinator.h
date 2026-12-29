// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// Owns the 2-step binding Apply sequencer (USB path switch + Satellite/Moonlight
// bind), 12-field transactional rollback on cancel, and bounded step/tick timers
// over ITimerScheduler. Pure Qt6::Core: zero QVariant*, zero tr().

#pragma once

#include "Models/Models.h"
#include "Models/MoonlightHost.h"
#include "core/ports/IClock.h"
#include "core/reducer/ApplyBindingMachine.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>
#include <optional>
#include <string>

namespace dish::composer {

struct ApplyBindingRequest {
    QString slotId;
    QString connectionId;
    int type = 0;
    QString desiredPath;
    bool motionOn = true;
    bool rumbleOn = true;
    int touchpadMode = 0;
    bool micOn = false;
    bool speakerOn = true;
};

struct ApplyBindingPort {
    std::function<QString(const QString& slotId)> resolveSlotForBind;
    std::function<QString(const QString& slotId)> resolveLiveSlot;
    std::function<std::optional<models::ControllerSlot>(const QString& slotId)> slotById;
    std::function<bool(const QString& connId)> isMoonlightHost;
    std::function<std::optional<models::MoonlightBinding>(const QString& slotId)>
        priorMoonlightBinding;
    std::function<QHash<QString, QString>()> satelliteBindings;
    std::function<std::optional<int>(const std::string& connId, const std::string& slotId)>
        savedControllerType;
    std::function<std::optional<std::string>(const std::string& connId)> savedTouchpadMode;
    std::function<bool(const QString& slotId)> motionEnabled;
    std::function<bool(const QString& slotId)> rumbleEnabled;
    std::function<bool(const QString& slotId)> micEnabled;
    std::function<bool(const QString& slotId)> speakerEnabled;

    std::function<void(const QString& slotId, const QString& choice)> setSlotPath;
    std::function<void(const std::string& connId, const std::string& slotId, int type)>
        setControllerType;
    std::function<void(const std::string& connId, const std::string& slotId)> clearControllerType;
    std::function<void(const std::string& connId, const std::string& mode)> setTouchpadMode;
    std::function<void(const std::string& connId)> clearTouchpadMode;
    std::function<void(const QString& slotId, bool on)> setMotionEnabled;
    std::function<void(const QString& slotId, bool on)> setRumbleEnabled;
    std::function<void(const QString& slotId, bool on)> setMicEnabled;
    std::function<void(const QString& slotId, bool on)> setSpeakerEnabled;
    std::function<void(const QString& slotId)> forgetAndUnbindMoonlight;
    std::function<void(const models::MoonlightBinding& binding)> rememberMoonlightAndReattach;
    std::function<QString(const QString& slotId, const QString& hostId, int type)>
        applyMoonlightBinding;
    std::function<void(const QString& slotId, const QString& connId)> bindSatellite;
    std::function<void(const QString& slotId)> unbindSatellite;
    std::function<void(bool inFlight)> setTaskbarApplyInFlight;
};

class ApplyBindingCoordinator : public QObject {
    Q_OBJECT

  public:
    static constexpr int kPathBudgetMs = 20'000;
    static constexpr int kBindBudgetMs = 8'000;
    static constexpr int kApplyTickMs = 250;

    ApplyBindingCoordinator(ApplyBindingPort port, ports::ITimerScheduler* scheduler,
                            QObject* parent = nullptr);
    ~ApplyBindingCoordinator() override;

    ApplyBindingCoordinator(const ApplyBindingCoordinator&) = delete;
    ApplyBindingCoordinator& operator=(const ApplyBindingCoordinator&) = delete;

    const reducer::ApplyState& state() const noexcept { return state_; }
    bool inFlight() const noexcept { return reducer::applyInFlight(state_); }
    bool cancellable() const noexcept { return reducer::applyCancellable(state_); }
    int elapsedMsOnStep() const noexcept { return state_.elapsedMsOnStep; }

    void apply(const ApplyBindingRequest& request);
    void cancel();
    void stop();

  signals:
    void applyChanged();
    void applyFinished(bool ok, const QString& reasonToken, bool directFellBack);

  private:
    struct ApplyRollback {
        QString priorSlotId;
        QString priorBoundConnectionId;
        std::optional<models::MoonlightBinding> priorMoonlight;
        QString displacedSlotId;
        std::optional<int> priorTypeOnInitialSlot;
        std::optional<int> priorTypeOnLiveSlot;
        bool priorMotionOn = true;
        bool priorRumbleOn = true;
        std::optional<std::string> priorTouchpadMode;
        bool priorMicOn = false;
        bool priorSpeakerOn = true;
        bool bindStarted = false;
    };

    static std::optional<std::string> touchpadChoiceForDraftMode(int draftMode);
    static QString failureToken(reducer::ApplyFailure f);

    void dispatch(const reducer::ApplyEvent& event);
    void beginBind();
    void onTick();
    void rollbackHalfApplied(const ApplyRollback& rollback, const QString& attemptedConnId,
                             const QString& activeSlotId, bool revertDirect,
                             const QString& slotToRevert);
    void cancelTimers();

    ApplyBindingPort port_;
    ports::ITimerScheduler* scheduler_ = nullptr;
    ports::TimerHandle pathTimer_ = ports::kInvalidTimerHandle;
    ports::TimerHandle bindTimer_ = ports::kInvalidTimerHandle;
    ports::TimerHandle tickTimer_ = ports::kInvalidTimerHandle;

    reducer::ApplyState state_;
    ApplyRollback rollback_;
    ApplyBindingRequest activeReq_;
};

} // namespace dish::composer

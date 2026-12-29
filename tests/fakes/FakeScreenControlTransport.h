// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#pragma once

#include "source/screen/IScreenControlTransport.h"

#include <QHash>
#include <QPointer>
#include <QString>

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace dish::test {

class FakeScreenControlTransport final : public dish::source::screen::IScreenControlTransport {
  public:
    struct PcRecord {
        QString pcId;
        QString label;
        QString ip;
        QString sharedKeyHex = QString(64, QLatin1Char('a'));
        dish::source::screen::PcLinkPhase linkPhase = dish::source::screen::PcLinkPhase::Live;
        bool screenGranted = true;
        std::uint64_t sessionRevision = 1U;
        bool speaksV8 = true;
        bool hostSound = true;
        dish::models::HostSoundCapabilitiesDto soundCaps;
        dish::models::HostScreenCapabilitiesDto screenCaps;
    };

    struct RecordedPost {
        QString pcId;
        dish::models::ScreenPostDto write;
        std::function<void(const dish::models::ScreenStateDto&)> cb;
    };

    struct RecordedCloseApp {
        QString pcId;
        QString appId;
        bool force = false;
        std::function<void(const dish::models::ScreenStateDto&)> cb;
    };

    struct RecordedCreateV8 {
        QString pcId;
        dish::models::ScreenStreamCreateDto create;
        std::function<void(const dish::models::ScreenStreamResponseDto&)> cb;
    };

    struct RecordedPatchV8 {
        QString pcId;
        QString streamId;
        dish::models::ScreenStreamPatchDto patch;
        std::function<void(const dish::models::ScreenStreamResponseDto&)> cb;
    };

    struct RecordedDeleteV8 {
        QString pcId;
        QString streamId;
        bool stopApp = false;
        std::function<void(const dish::models::ScreenStateDto&)> cb;
    };

    struct RecordedInputPolicy {
        QString pcId;
        QString streamId;
        QString inputPolicy;
        std::function<void(const dish::models::ScreenStateDto&)> cb;
    };

    struct RecordedPanicMute {
        QString pcId;
        bool paused = false;
        std::function<void(const dish::models::ScreenStateDto&)> cb;
    };

    struct RecordedCastPoll {
        QString pcId;
        std::function<void(const dish::models::CastTargetsDto&)> cb;
    };

    struct RecordedOverlay {
        QString pcId;
        dish::models::ScreenOverlayPostDto dto;
    };

    explicit FakeScreenControlTransport(QObject* parent = nullptr)
        : IScreenControlTransport(parent) {}

    void addPc(const QString& pcId, const QString& label, const QString& ip, bool live = true,
               bool granted = true, bool speaksV8 = true, bool hostSound = true) {
        PcRecord rec;
        rec.pcId = pcId;
        rec.label = label;
        rec.ip = ip;
        rec.linkPhase = live ? dish::source::screen::PcLinkPhase::Live
                             : dish::source::screen::PcLinkPhase::Idle;
        rec.screenGranted = granted;
        rec.speaksV8 = speaksV8;
        rec.hostSound = hostSound;
        rec.sessionRevision = nextRev_++;
        pcs_.insert(pcId, rec);
    }

    void setPcLive(const QString& pcId, bool live, bool granted) {
        if (!pcs_.contains(pcId)) { return; }
        pcs_[pcId].linkPhase = live ? dish::source::screen::PcLinkPhase::Live
                                    : dish::source::screen::PcLinkPhase::Idle;
        pcs_[pcId].screenGranted = granted;
        if (live) { pcs_[pcId].sessionRevision = nextRev_++; }
    }

    void setPcGrant(const QString& pcId, const dish::models::RememberedScreenGrant& grant) {
        grants_.insert(pcId, grant);
    }

    void removePc(const QString& pcId) { pcs_.remove(pcId); }

    void triggerPoolChanged() { emit poolChanged(); }
    void triggerScreenGrantChanged(const QString& pcId) { emit screenGrantChanged(pcId); }
    void triggerScreenEpochChanged(const QString& pcId, std::uint32_t epoch) {
        emit screenStateEpochChanged(pcId, epoch);
    }

    QString deviceId() const override { return deviceId_; }

    QString pcLabelFor(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() && !it->label.isEmpty() ? it->label : pcId;
    }

    bool pcIsLiveAndGranted(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() && it->linkPhase == dish::source::screen::PcLinkPhase::Live &&
               it->screenGranted;
    }

    bool speaksProtocolV8(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() && it->speaksV8;
    }

    QString serverIpFor(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() ? it->ip : QString();
    }

    std::optional<QString> sharedKeyHexFor(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        if (it == pcs_.constEnd() || it->sharedKeyHex.isEmpty()) { return std::nullopt; }
        return it->sharedKeyHex;
    }

    bool hostSoundSupported(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() && it->hostSound;
    }

    dish::models::HostSoundCapabilitiesDto
    hostSoundCapabilities(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() ? it->soundCaps : dish::models::HostSoundCapabilitiesDto{};
    }

    dish::models::HostScreenCapabilitiesDto
    hostScreenCapabilities(const QString& pcId) const override {
        const auto it = pcs_.constFind(pcId);
        return it != pcs_.constEnd() ? it->screenCaps : dish::models::HostScreenCapabilitiesDto{};
    }

    QList<dish::models::RememberedScreenGrant> rememberedScreenGrants() const override {
        return grants_.values();
    }

    QSet<QString> knownPcIds() const override {
        QSet<QString> out;
        for (auto it = pcs_.cbegin(); it != pcs_.cend(); ++it) { out.insert(it.key()); }
        for (auto it = grants_.cbegin(); it != grants_.cend(); ++it) { out.insert(it.key()); }
        return out;
    }

    std::vector<dish::source::screen::PcTransportSnapshot> connectedPcs() const override {
        std::vector<dish::source::screen::PcTransportSnapshot> out;
        for (const auto& rec : pcs_) {
            out.push_back(dish::source::screen::PcTransportSnapshot{
                rec.pcId, rec.linkPhase, rec.screenGranted, rec.sessionRevision, rec.speaksV8});
        }
        return out;
    }

    void reconnectRemembered(const QString& pcId) override { reconnectCalls_.push_back(pcId); }

    bool fetchScreenState(const QString& pcId, const QString&, QObject* receiver,
                          std::function<void(const dish::models::ScreenStateDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        fetchScreenCalls_.push_back({pcId, guarded(receiver, std::move(cb))});
        if (autoAnswerFetch_ && !fetchScreenCalls_.empty()) {
            auto call = std::move(fetchScreenCalls_.back());
            fetchScreenCalls_.pop_back();
            call.second(autoFetchReply_);
        }
        return true;
    }

    bool postScreenAction(const QString& pcId, const QString&,
                          const dish::models::ScreenPostDto& write, QObject* receiver,
                          std::function<void(const dish::models::ScreenStateDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        postCalls_.push_back(RecordedPost{pcId, write, guarded(receiver, std::move(cb))});
        return true;
    }

    bool closeScreenApp(const QString& pcId, const QString& appId, const QString&, bool force,
                        QObject* receiver,
                        std::function<void(const dish::models::ScreenStateDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        closeAppCalls_.push_back(
            RecordedCloseApp{pcId, appId, force, guarded(receiver, std::move(cb))});
        return true;
    }

    bool fetchScreenTargets(const QString& pcId, QObject* receiver,
                            std::function<void(const dish::models::CastTargetsDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        castPolls_.push_back(RecordedCastPoll{pcId, guarded(receiver, std::move(cb))});
        return true;
    }

    bool
    fetchScreenDisplays(const QString& pcId, QObject* receiver,
                        std::function<void(const dish::models::ScreenDisplaysDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        displayCalls_.push_back({pcId, guarded(receiver, std::move(cb))});
        return true;
    }

    bool
    fetchScreenStreams(const QString& pcId, QObject* receiver,
                       std::function<void(const dish::models::ScreenStreamsListDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        rosterCalls_.push_back({pcId, guarded(receiver, std::move(cb))});
        return true;
    }

    bool createScreenStream(
        const QString& pcId, const QString&, const dish::models::ScreenStreamCreateDto& create,
        QObject* receiver,
        std::function<void(const dish::models::ScreenStreamResponseDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        createV8Calls_.push_back(
            RecordedCreateV8{pcId, create, guarded(receiver, std::move(cb))});
        return true;
    }

    bool patchScreenStream(
        const QString& pcId, const QString& streamId, const QString&,
        const dish::models::ScreenStreamPatchDto& patch, QObject* receiver,
        std::function<void(const dish::models::ScreenStreamResponseDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        patchV8Calls_.push_back(
            RecordedPatchV8{pcId, streamId, patch, guarded(receiver, std::move(cb))});
        return true;
    }

    bool deleteScreenStream(const QString& pcId, const QString& streamId, const QString&,
                            bool stopApp, QObject* receiver,
                            std::function<void(const dish::models::ScreenStateDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        deleteV8Calls_.push_back(
            RecordedDeleteV8{pcId, streamId, stopApp, guarded(receiver, std::move(cb))});
        return true;
    }

    bool setScreenStreamInputPolicy(
        const QString& pcId, const QString& streamId, const QString& inputPolicy, const QString&,
        QObject* receiver, std::function<void(const dish::models::ScreenStateDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        inputPolicyCalls_.push_back(
            RecordedInputPolicy{pcId, streamId, inputPolicy, guarded(receiver, std::move(cb))});
        return true;
    }

    bool
    setScreenRosterPanicMute(const QString& pcId, bool paused, const QString&, QObject* receiver,
                             std::function<void(const dish::models::ScreenStateDto&)> cb) override {
        if (!pcIsLiveAndGranted(pcId)) { return false; }
        panicCalls_.push_back(RecordedPanicMute{pcId, paused, guarded(receiver, std::move(cb))});
        return true;
    }

    void postScreenOverlay(const QString& pcId, const dish::models::ScreenOverlayPostDto& dto,
                           QObject*, std::function<void(int, bool, const QString&)>) override {
        if (!pcIsLiveAndGranted(pcId)) { return; }
        overlayCalls_.push_back(RecordedOverlay{pcId, dto});
    }

    QString deviceId_ = QStringLiteral("dish-test-dev");
    bool autoAnswerFetch_ = false;
    dish::models::ScreenStateDto autoFetchReply_;

    QHash<QString, PcRecord> pcs_;
    QHash<QString, dish::models::RememberedScreenGrant> grants_;

    std::vector<QString> reconnectCalls_;
    std::vector<std::pair<QString, std::function<void(const dish::models::ScreenStateDto&)>>>
        fetchScreenCalls_;
    std::vector<RecordedPost> postCalls_;
    std::vector<RecordedCloseApp> closeAppCalls_;
    std::vector<RecordedCastPoll> castPolls_;
    std::vector<RecordedOverlay> overlayCalls_;
    std::vector<std::pair<QString, std::function<void(const dish::models::ScreenDisplaysDto&)>>>
        displayCalls_;
    std::vector<std::pair<QString, std::function<void(const dish::models::ScreenStreamsListDto&)>>>
        rosterCalls_;
    std::vector<RecordedCreateV8> createV8Calls_;
    std::vector<RecordedPatchV8> patchV8Calls_;
    std::vector<RecordedDeleteV8> deleteV8Calls_;
    std::vector<RecordedInputPolicy> inputPolicyCalls_;
    std::vector<RecordedPanicMute> panicCalls_;

  private:
    template <typename Fn>
    static Fn guarded(QObject* receiver, Fn cb) {
        if (receiver == nullptr) { return cb; }
        QPointer<QObject> guard(receiver);
        return [guard, fn = std::move(cb)](const auto& arg) {
            if (guard != nullptr && fn) { fn(arg); }
        };
    }

    std::uint64_t nextRev_ = 1U;
};

} // namespace dish::test

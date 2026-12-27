// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/audio/SpeakerPlayoutEngine.h"

#include "core/audio/AudioEnginePolicy.h"
#include "core/model/Protocol.h"
#include "core/thread/TrackedMutex.h"
#include "source/audio/OpusAudioCodec.h"
#include "source/system/ThreadPriority.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <exception>
#include <utility>

namespace dish::source::audio {

namespace {

Q_LOGGING_CATEGORY(lcDishAudio, "dish.audio")

static_assert(proto::kAudioHapticChannels == proto::kAudioSpeakerChannels,
              "both lanes decode to one window shape");
constexpr std::size_t kWindowSamples = static_cast<std::size_t>(proto::kAudioFrameSamples) *
                                       static_cast<std::size_t>(proto::kAudioSpeakerChannels);

constexpr int laneOffset(PlayoutLane lane) {
    return lane == PlayoutLane::Speaker ? 0 : proto::kAudioSpeakerChannels;
}

constexpr std::size_t frameBytesFor(int channels) {
    return static_cast<std::size_t>(proto::kAudioFrameSamples) *
           static_cast<std::size_t>(channels) * sizeof(std::int16_t);
}

constexpr dish::audio::AudioLane ledgerLaneOf(PlayoutLane lane) {
    switch (lane) {
    case PlayoutLane::Speaker:
        return dish::audio::AudioLane::Speaker;
    case PlayoutLane::Haptic:
        return dish::audio::AudioLane::Haptic;
    }
    return dish::audio::AudioLane::Speaker;
}

} // namespace

SpeakerPlayoutEngine::SpeakerPlayoutEngine(AudioDeviceGateway* gateway,
                                           DecoderFactory decoderFactory, PlayoutDispatch dispatch)
    : gateway_(gateway), decoderFactory_(std::move(decoderFactory)), dispatch_(dispatch) {
    if (!decoderFactory_) {
        decoderFactory_ = [] {
            return std::unique_ptr<dish::audio::IAudioDecoder>(
                dish::audio::OpusStreamDecoder::create(dish::audio::Stream::Speaker));
        };
    }
    if (dispatch_ == PlayoutDispatch::Worker) {
        worker_ = std::thread([this] { workerLoop(); });
    }
}

SpeakerPlayoutEngine::~SpeakerPlayoutEngine() {
    stopping_.store(true, std::memory_order_seq_cst);
    wake_.notify();
    if (worker_.joinable()) { worker_.join(); }
    try {
        closeEverything();
    } catch (const std::exception& e) {
        qCWarning(lcDishAudio) << "speaker playout teardown failed:" << e.what();
    } catch (...) { qCWarning(lcDishAudio) << "speaker playout teardown failed"; }
}

void SpeakerPlayoutEngine::dispatchControl(ControlOp& op) {
    if (dispatch_ == PlayoutDispatch::Inline) {
        applyControl(op);
        return;
    }
    while (!controlQueue_.push([&](ControlOp*& slot) { slot = &op; })) {
        wake_.notify();
        std::this_thread::yield();
    }
    wake_.notify();
    op.ack.acquire();
}

void SpeakerPlayoutEngine::applyControl(ControlOp& op) {
    if (op.kind == ControlKind::AddVoice) {
        if (op.addVoice != nullptr) {
            bool placed = false;
            for (auto& slot : voices_) {
                if (slot == nullptr) {
                    slot.reset(op.addVoice);
                    op.addVoice = nullptr;
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                op.removedVoice.reset(op.addVoice);
                op.addVoice = nullptr;
            }
        }
    } else if (op.kind == ControlKind::RemoveVoice) {
        for (auto& slot : voices_) {
            if (slot != nullptr && slot->handle == op.removeHandle) {
                op.removedVoice = std::move(slot);
                break;
            }
        }
    }
    // Final touch of `op` on worker_: caller unblocks and destroys `op` on the stack
    // immediately after observing this release.
    op.ack.release();
}

void SpeakerPlayoutEngine::drainControlOnWorker() {
    ControlOp* op = nullptr;
    while (controlQueue_.pop(op)) {
        if (op != nullptr) { applyControl(*op); }
    }
}

dish::audio::RefusedSlots
SpeakerPlayoutEngine::reconcile(const std::vector<SpeakerVoiceTarget>& targets) {
    dish::audio::RefusedSlots moved;
    if (gateway_ == nullptr) { return moved; }

    // 1. Narrowing first: detach departed or reconfigured voices from worker_
    //    and close their audio handles on the main thread before opening new ones.
    std::vector<int> handlesToClose;
    for (auto it = activeRecords_.begin(); it != activeRecords_.end();) {
        const SpeakerVoiceTarget* wanted = nullptr;
        for (const auto& t : targets) {
            if (t.connectionId == it->connectionId && t.controllerIndex == it->controllerIndex &&
                t.lane == it->lane) {
                wanted = &t;
                break;
            }
        }
        if (wanted == nullptr || wanted->playbackDeviceName != it->deviceName ||
            wanted->slotId != it->slotId || wanted->deviceChannels != it->channels) {
            handlesToClose.push_back(it->handle);
            it = activeRecords_.erase(it);
        } else {
            ++it;
        }
    }

    for (const int handle : handlesToClose) {
        ControlOp removeOp;
        removeOp.kind = ControlKind::RemoveVoice;
        removeOp.removeHandle = handle;
        dispatchControl(removeOp);
        if (handle != kNoAudioDevice) { gateway_->closePlayback(handle); }
        // removeOp.removedVoice destroys here on the main thread.
    }

    // 2. Widening: open missing targets on the main thread and hand ready Voice
    //    objects to worker_.
    const auto hasActive = [&](const std::string& connId, int ctrlIdx, PlayoutLane lane) {
        for (const auto& rec : activeRecords_) {
            if (rec.connectionId == connId && rec.controllerIndex == ctrlIdx && rec.lane == lane) {
                return true;
            }
        }
        return false;
    };

    for (const auto& t : targets) {
        if (activeRecords_.size() >= kMaxVoices) { continue; }
        if (t.connectionId.empty() || t.playbackDeviceName.empty()) { continue; }
        if (t.deviceChannels < laneOffset(t.lane) + proto::kAudioSpeakerChannels) { continue; }
        if (hasActive(t.connectionId, t.controllerIndex, t.lane)) { continue; }

        const dish::audio::AudioLane lane = ledgerLaneOf(t.lane);
        const dish::audio::AudioEndpoint endpoint{t.playbackDeviceName, t.deviceChannels};
        if (refusals_.stands(t.slotId, lane, endpoint)) { continue; }

        auto voice = std::make_unique<Voice>();
        voice->connectionId = t.connectionId;
        voice->controllerIndex = t.controllerIndex;
        voice->slotId = t.slotId;
        voice->deviceName = t.playbackDeviceName;
        voice->lane = t.lane;
        voice->channels = t.deviceChannels;
        const std::size_t deviceWindow = static_cast<std::size_t>(proto::kAudioFrameSamples) *
                                         static_cast<std::size_t>(t.deviceChannels);
        voice->silence.assign(deviceWindow, 0);
        if (t.deviceChannels != proto::kAudioSpeakerChannels) {
            // Pre-size for the maximum possible Opus frame (60 ms @ 48 kHz = 2880 samples)
            // so decodeAndQueue never reallocates on ThreadRole::Playout.
            const std::size_t maxSpreadSamples =
                std::max<std::size_t>(kMaxOpusFrameSamples,
                                      static_cast<std::size_t>(proto::kAudioFrameSamples)) *
                static_cast<std::size_t>(t.deviceChannels);
            voice->spread.assign(maxSpreadSamples, 0);
        }
        voice->decoder = decoderFactory_();
        if (voice->decoder == nullptr) { continue; }
        voice->handle = gateway_->openPlayback(t.playbackDeviceName, t.deviceChannels);
        if (voice->handle == kNoAudioDevice) {
            if (refusals_.record(t.slotId, lane, endpoint)) { moved.insert(t.slotId); }
            continue;
        }
        if (refusals_.lift(t.slotId, lane)) { moved.insert(t.slotId); }

        ActiveRecord rec;
        rec.connectionId = voice->connectionId;
        rec.controllerIndex = voice->controllerIndex;
        rec.slotId = voice->slotId;
        rec.deviceName = voice->deviceName;
        rec.lane = voice->lane;
        rec.channels = voice->channels;
        rec.handle = voice->handle;
        activeRecords_.push_back(std::move(rec));

        ControlOp addOp;
        addOp.kind = ControlKind::AddVoice;
        addOp.addVoice = voice.release();
        dispatchControl(addOp);
    }

    return moved;
}

dish::audio::RefusedSlots
SpeakerPlayoutEngine::closeOnDevicesAbsent(const std::vector<std::string>& presentDevices) {
    std::vector<int> handlesToClose;
    for (auto it = activeRecords_.begin(); it != activeRecords_.end();) {
        const bool present = std::find(presentDevices.begin(), presentDevices.end(),
                                       it->deviceName) != presentDevices.end();
        if (present) {
            ++it;
            continue;
        }
        handlesToClose.push_back(it->handle);
        it = activeRecords_.erase(it);
    }
    for (const int handle : handlesToClose) {
        ControlOp removeOp;
        removeOp.kind = ControlKind::RemoveVoice;
        removeOp.removeHandle = handle;
        dispatchControl(removeOp);
        if (handle != kNoAudioDevice) { gateway_->closePlayback(handle); }
    }
    return refusals_.pruneAbsent(presentDevices);
}

void SpeakerPlayoutEngine::closeEverything() {
    if (gateway_ != nullptr) {
        for (auto& voice : voices_) {
            if (voice && voice->handle != kNoAudioDevice) {
                gateway_->closePlayback(voice->handle);
                voice->handle = kNoAudioDevice;
            }
            voice.reset();
        }
    } else {
        for (auto& voice : voices_) { voice.reset(); }
    }
    activeRecords_.clear();
}

void SpeakerPlayoutEngine::deliver(const std::string& connectionId, int controllerIndex,
                                   PlayoutLane lane, std::uint16_t seq, const std::uint8_t* opus,
                                   std::size_t opusLen) {
    if (opus == nullptr || opusLen == 0) { return; }
    if (dispatch_ == PlayoutDispatch::Inline) {
        decodeAndQueue(connectionId, controllerIndex, lane, seq, opus, opusLen);
        return;
    }
    if (connectionId.size() > kMaxConnectionIdBytes ||
        opusLen > dish::proto::kAudioWireMaxOpusBytes) {
        return;
    }
    const bool queued = pending_.push([&](PendingFrame& frame) {
        std::copy_n(connectionId.data(), connectionId.size(), frame.connectionId.data());
        frame.connectionIdLength = connectionId.size();
        frame.controllerIndex = controllerIndex;
        frame.lane = lane;
        frame.seq = seq;
        std::copy_n(opus, opusLen, frame.opus.data());
        frame.opusLength = opusLen;
    });
    if (queued) { wake_.notify(); }
}

void SpeakerPlayoutEngine::workerLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Playout);
    const source::ScopedThreadPriority priority(thread::ThreadRole::Playout);
    for (;;) {
        wake_.sleepUnless([this] {
            return stopping_.load(std::memory_order_seq_cst) || !pending_.empty() ||
                   !controlQueue_.empty();
        });
        drainControlOnWorker();
        PendingFrame frame;
        while (pending_.pop(frame)) {
            drainControlOnWorker();
            decodeAndQueue(std::string_view(frame.connectionId.data(), frame.connectionIdLength),
                           frame.controllerIndex, frame.lane, frame.seq, frame.opus.data(),
                           frame.opusLength);
        }
        drainControlOnWorker();
        if (stopping_.load(std::memory_order_seq_cst) && pending_.empty() &&
            controlQueue_.empty()) {
            return;
        }
    }
}

void SpeakerPlayoutEngine::decodeAndQueue(std::string_view connectionId, int controllerIndex,
                                          PlayoutLane lane, std::uint16_t seq,
                                          const std::uint8_t* opus, std::size_t opusLen) {
    using Accept = dish::audio::AudioJitterWindow::Accept;
    Voice* matched = nullptr;
    for (const auto& candidate : voices_) {
        if (candidate != nullptr && candidate->controllerIndex == controllerIndex &&
            candidate->lane == lane && candidate->connectionId == connectionId) {
            matched = candidate.get();
            break;
        }
    }
    if (matched == nullptr || matched->handle == kNoAudioDevice) { return; }
    Voice& voice = *matched;

    const std::size_t frameBytes = frameBytesFor(voice.channels);

    auto result = voice.window.push(seq, opus, opusLen);
    switch (result.accept) {
    case Accept::Ok:
        voice.lateRun = 0;
        break;
    case Accept::Late:
        voice.lateRun++;
        if (!dish::audio::playoutRestartNeeded(voice.lateRun)) { return; }
        voice.window.reset();
        voice.lateRun = 0;
        result = voice.window.push(seq, opus, opusLen);
        break;
    case Accept::Duplicate:
    case Accept::Rejected:
        break;
    }
    std::array<std::int16_t, kWindowSamples> pcm{};
    for (int i = 0; i < result.count; i++) {
        const auto& event = result.events[i];
        std::size_t frames = 0;
        if (event.kind == dish::audio::AudioJitterWindow::Event::Kind::Packet) {
            frames = voice.decoder->decode(event.data, event.len, pcm.data(),
                                           static_cast<std::size_t>(proto::kAudioFrameSamples));
        } else {
            frames = voice.decoder->decodeFec(event.fecCarrier, event.fecCarrierLen, pcm.data(),
                                              static_cast<std::size_t>(proto::kAudioFrameSamples));
        }
        if (frames == 0) { continue; }

        if (dish::audio::playoutQueueFull(gateway_->queuedPlaybackBytes(voice.handle),
                                          frameBytes)) {
            continue;
        }

        const int refill = dish::audio::playoutRefillFrames(
            voice.started, gateway_->queuedPlaybackBytes(voice.handle));
        if (refill > 0) {
            for (int f = 0; f < refill; f++) {
                gateway_->queuePlayback(voice.handle, voice.silence.data(), voice.silence.size());
            }
        }

        const std::int16_t* out = pcm.data();
        std::size_t outCount = frames * static_cast<std::size_t>(proto::kAudioSpeakerChannels);
        if (voice.channels != proto::kAudioSpeakerChannels) {
            const auto stride = static_cast<std::size_t>(voice.channels);
            const auto off = static_cast<std::size_t>(laneOffset(voice.lane));
            const std::size_t needed = frames * stride;
            if (needed > voice.spread.size()) { continue; }
            std::fill_n(voice.spread.begin(), needed, std::int16_t{0});
            for (std::size_t f = 0; f < frames; f++) {
                voice.spread[f * stride + off] = pcm[f * 2];
                voice.spread[f * stride + off + 1] = pcm[f * 2 + 1];
            }
            out = voice.spread.data();
            outCount = needed;
        }
        gateway_->queuePlayback(voice.handle, out, outCount);
        if (!voice.started &&
            gateway_->queuedPlaybackBytes(voice.handle) >=
                static_cast<std::size_t>(dish::audio::kPlayoutStartThresholdFrames) * frameBytes) {
            gateway_->resumePlayback(voice.handle);
            voice.started = true;
        }
    }
}

bool SpeakerPlayoutEngine::playingFor(const std::string& slotId, PlayoutLane lane) const {
    for (const auto& rec : activeRecords_) {
        if (rec.slotId == slotId && rec.lane == lane) { return true; }
    }
    return false;
}

bool SpeakerPlayoutEngine::playbackRefused(const std::string& slotId, PlayoutLane lane,
                                           const std::string& deviceName, int channels) const {
    const dish::audio::AudioEndpoint endpoint{deviceName, channels};
    return refusals_.stands(slotId, ledgerLaneOf(lane), endpoint);
}

} // namespace dish::source::audio

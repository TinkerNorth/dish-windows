// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The controller-audio playout pipeline: one open playback stream per eligible
// slot and lane (the pad's OWN speaker/headset endpoint; on a DualSense a
// second stream on the same endpoint for the haptic lanes).
//
// Single-owner playout architecture:
// - In Worker mode, worker_ (ThreadRole::Playout, MMCSS Pro Audio) is the SOLE
//   owner of active voices_ and takes ZERO TrackedMutexes and ZERO heap
//   allocations on the per-frame decode/queue hot path.
// - Main-thread reconcile() / closeOnDevicesAbsent() open and close device
//   handles outside the worker and hand voice additions/removals across a
//   lock-free MpscQueue<ControlCommand> without ever acquiring a mutex on
//   ThreadRole::Playout.

#pragma once

#include "core/audio/AudioCodec.h"
#include "core/audio/AudioEnginePolicy.h"
#include "core/audio/AudioJitter.h"
#include "core/audio/AudioRefusal.h"
#include "core/model/Protocol.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/WorkerWake.h"
#include "source/audio/AudioDeviceGateway.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace dish::source::audio {

// Which lane pair of the endpoint a voice writes.
enum class PlayoutLane : std::uint8_t { Speaker, Haptic };

// Where a delivered frame is decoded: on the engine's own thread, or before
// deliver() returns (the tests' choice, so a queue is inspectable the moment a
// frame lands).
enum class PlayoutDispatch : std::uint8_t { Inline, Worker };

// One eligible slot's voice: where its frames come from and where they play.
struct SpeakerVoiceTarget {
    std::string connectionId;
    int controllerIndex = 0;
    std::string slotId;
    std::string playbackDeviceName;
    PlayoutLane lane = PlayoutLane::Speaker;
    // The endpoint's channel count to open at: the wire's stereo, or the
    // pad's own 4 (the haptic lane needs 4; the speaker lane opens at 4 on the
    // same pad so its stereo never lands on the actuators).
    int deviceChannels = 2;
};

class SpeakerPlayoutEngine {
  public:
    using DecoderFactory = std::function<std::unique_ptr<dish::audio::IAudioDecoder>()>;

    // The default factory builds the wire's speaker decoder (Opus stereo);
    // tests inject a fake to observe the FEC/PLC dispatch and the queue math.
    explicit SpeakerPlayoutEngine(AudioDeviceGateway* gateway, DecoderFactory decoderFactory = {},
                                  PlayoutDispatch dispatch = PlayoutDispatch::Worker);
    // Drains what the receive thread already handed over, stops the playout
    // thread, then closes every voice.
    ~SpeakerPlayoutEngine();

    SpeakerPlayoutEngine(const SpeakerPlayoutEngine&) = delete;
    SpeakerPlayoutEngine& operator=(const SpeakerPlayoutEngine&) = delete;
    SpeakerPlayoutEngine(SpeakerPlayoutEngine&&) = delete;
    SpeakerPlayoutEngine& operator=(SpeakerPlayoutEngine&&) = delete;

    // Converge on exactly `targets` (main thread).
    dish::audio::RefusedSlots reconcile(const std::vector<SpeakerVoiceTarget>& targets);

    // One MSG_SPEAKER_AUDIO or MSG_HAPTIC_AUDIO frame, on the connection's
    // receive thread. Lock-free, zero heap allocation.
    void deliver(const std::string& connectionId, int controllerIndex, PlayoutLane lane,
                 std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen);

    // Close all voices whose playback device disappeared. Main thread.
    dish::audio::RefusedSlots closeOnDevicesAbsent(const std::vector<std::string>& presentDevices);

    // Whether a playback stream is open for the slot's lane right now
    // (main thread / tests).
    bool playingFor(const std::string& slotId, PlayoutLane lane = PlayoutLane::Speaker) const;

    // Whether the lane's open at this endpoint was refused and the refusal
    // still stands. Main thread.
    bool playbackRefused(const std::string& slotId, PlayoutLane lane, const std::string& deviceName,
                         int channels) const;

  private:
    struct Voice {
        std::string connectionId;
        int controllerIndex = 0;
        std::string slotId;
        std::string deviceName;
        PlayoutLane lane = PlayoutLane::Speaker;
        int channels = 2;
        int handle = kNoAudioDevice;
        dish::audio::AudioJitterWindow window;
        std::unique_ptr<dish::audio::IAudioDecoder> decoder;
        bool started = false;
        int lateRun = 0;
        std::vector<std::int16_t> silence;
        std::vector<std::int16_t> spread;
    };

    // Main-thread shadow metadata for active voices so reconcile / playingFor /
    // closeOnDevicesAbsent never touch worker-owned voices_ directly.
    struct ActiveRecord {
        std::string connectionId;
        int controllerIndex = 0;
        std::string slotId;
        std::string deviceName;
        PlayoutLane lane = PlayoutLane::Speaker;
        int channels = 2;
        int handle = kNoAudioDevice;
    };

    enum class ControlKind : std::uint8_t { AddVoice, RemoveVoice };

    // Passed from main thread to worker_ over controlQueue_; the caller blocks on
    // `ack` until worker_ finishes touching `op`, avoiding both heap allocation and
    // stack use-after-free.
    struct ControlOp {
        ControlKind kind = ControlKind::AddVoice;
        Voice* addVoice = nullptr; // owned across handoff on AddVoice
        int removeHandle = kNoAudioDevice;
        std::unique_ptr<Voice> removedVoice; // returned to main thread for destruction
        std::binary_semaphore ack{0};
    };

    // Every voice, at teardown (after worker_ has joined).
    void closeEverything();
    void dispatchControl(ControlOp& op);
    void applyControl(ControlOp& op);
    void drainControlOnWorker();

    // The whole per-frame pipeline, on the playout thread (or inline).
    void decodeAndQueue(std::string_view connectionId, int controllerIndex, PlayoutLane lane,
                        std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen);
    void workerLoop();

    static constexpr std::size_t kMaxVoices = 32;
    static constexpr std::size_t kMaxOpusFrameSamples = 2880;
    static constexpr std::size_t kMaxConnectionIdBytes = 96;
    struct PendingFrame {
        std::array<char, kMaxConnectionIdBytes> connectionId{};
        std::size_t connectionIdLength = 0;
        int controllerIndex = 0;
        PlayoutLane lane = PlayoutLane::Speaker;
        std::uint16_t seq = 0;
        std::size_t opusLength = 0;
        std::array<std::uint8_t, dish::proto::kAudioWireMaxOpusBytes> opus{};
    };

    AudioDeviceGateway* gateway_;
    DecoderFactory decoderFactory_;
    PlayoutDispatch dispatch_;

    thread::MpscQueue<PendingFrame, static_cast<std::size_t>(dish::audio::kPlayoutPendingFrames)>
        pending_;
    thread::MpscQueue<ControlOp*, 32> controlQueue_;
    thread::WorkerWake wake_;
    std::atomic<bool> stopping_{false};
    std::thread worker_;

    // Owned EXCLUSIVELY by worker_ (or main thread in Inline mode): fixed
    // capacity so AddVoice/RemoveVoice and decodeAndQueue never allocate.
    std::array<std::unique_ptr<Voice>, kMaxVoices> voices_{};

    // Main-thread-only tables: reconcile(), closeOnDevicesAbsent(), playingFor(),
    // playbackRefused(). Never read or written by worker_ or Receive.
    std::vector<ActiveRecord> activeRecords_;
    dish::audio::AudioRefusalLedger refusals_;
};

} // namespace dish::source::audio

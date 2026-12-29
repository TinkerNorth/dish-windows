// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/screen/ScreenViewer.h"

#include "core/screen/SoundDecoder.h"
#include "core/thread/WorkerWake.h"
#include "source/system/ThreadPriority.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

namespace dish::source::screen {

namespace {

using Lock = std::lock_guard<dish::thread::TrackedMutex>;

constexpr std::uint32_t kSoundIdleSleepMs = 50U;

class MediaReceiveLoop {
  public:
    MediaReceiveLoop(ScreenMediaSocket& socket, MediaEndpoint host,
                     const dish::screen::StreamOffer& offer, const dish::screen::StreamKeys& keys,
                     const dish::screen::StreamClock& clock, dish::screen::DecoderLink& frames,
                     dish::screen::SoundLink& packets, dish::screen::ViewerCounters& counters,
                     ScreenVideoSink& videoSink, void* wakeContext,
                     void (*frameReady)(void*) noexcept, void (*soundReady)(void*) noexcept)
        : socket_(socket), host_(host), clock_(clock), counters_(counters), videoSink_(videoSink),
          wakeContext_(wakeContext), frameReady_(frameReady), soundReady_(soundReady) {
        dish::screen::LanePort port{};
        port.context = this;
        port.send = [](void* self, const std::uint8_t* datagram, std::size_t len) noexcept {
            auto* loop = static_cast<MediaReceiveLoop*>(self);
            loop->socket_.sendTo(loop->host_, datagram, len);
        };
        port.frameReady = [](void* self) noexcept {
            const auto* loop = static_cast<const MediaReceiveLoop*>(self);
            if (loop->frameReady_ != nullptr) { loop->frameReady_(loop->wakeContext_); }
        };
        port.soundReady = [](void* self) noexcept {
            const auto* loop = static_cast<const MediaReceiveLoop*>(self);
            if (loop->soundReady_ != nullptr) { loop->soundReady_(loop->wakeContext_); }
        };
        lane_ = std::make_unique<dish::screen::LaneReceiver>(offer, keys, frames, packets, counters,
                                                             port);
    }

    ~MediaReceiveLoop() { stop(); }
    MediaReceiveLoop(const MediaReceiveLoop&) = delete;
    MediaReceiveLoop& operator=(const MediaReceiveLoop&) = delete;

    bool start() {
        if (!lane_ || !lane_->isArmed()) { return false; }
        socket_.attachHostQos(host_);
        stopping_.store(false, std::memory_order_release);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() noexcept {
        stopping_.store(true, std::memory_order_seq_cst);
        socket_.wake();
        if (thread_.joinable()) { thread_.join(); }
        socket_.detachHostQos();
    }

    void wake() noexcept { socket_.wake(); }
    void setTargetFps(std::uint32_t fps) noexcept {
        if (lane_) { lane_->setTargetFps(fps); }
    }
    void setAudioChannels(std::uint8_t channels) noexcept {
        if (lane_) { lane_->setAudioChannels(channels); }
    }

  private:
    void run() noexcept {
        const thread::ScopedThreadRole role(thread::ThreadRole::MediaReceive);
        const ScopedThreadPriority priority(thread::ThreadRole::MediaReceive);
        while (!stopping_.load(std::memory_order_seq_cst)) {
            const std::size_t n = socket_.receiveBatch(batch_);
            const std::uint64_t nowUs = clock_.nowUs();
            for (std::size_t i = 0U; i < n; ++i) {
                if (batch_.sender(i) != host_) { continue; }
                lane_->onDatagram(batch_.bytes(i), batch_.length(i), nowUs);
            }
            lane_->settle(clock_.nowUs());
            syncCursorToSink();
            const std::uint64_t nextUs = lane_->deadlineUs();
            if (stopping_.load(std::memory_order_seq_cst)) { break; }
            const std::uint64_t afterUs = clock_.nowUs();
            const std::uint64_t waitUs =
                nextUs == UINT64_MAX ? UINT64_MAX : (nextUs > afterUs ? (nextUs - afterUs) : 0ULL);
            socket_.wait(waitUs);
        }
    }

    void syncCursorToSink() noexcept {
        constexpr auto kRelaxed = std::memory_order_relaxed;
        const bool vis = counters_.cursorVisible.load(kRelaxed);
        const std::int16_t cx = counters_.cursorX.load(kRelaxed);
        const std::int16_t cy = counters_.cursorY.load(kRelaxed);
        const std::uint16_t gen = counters_.cursorShapeGen.load(kRelaxed);
        const bool isStd = counters_.cursorIsStandardShape.load(kRelaxed);
        const std::uint8_t stdId = counters_.cursorStandardShape.load(kRelaxed);
        if (vis == lastCurVis_ && cx == lastCurX_ && cy == lastCurY_ && gen == lastCurGen_ &&
            isStd == lastCurIsStd_ && stdId == lastCurStdId_) {
            return;
        }
        lastCurVis_ = vis;
        lastCurX_ = cx;
        lastCurY_ = cy;
        lastCurGen_ = gen;
        lastCurIsStd_ = isStd;
        lastCurStdId_ = stdId;
        ScreenVideoSink::CursorOverlaySnapshot snap{};
        snap.visible = vis;
        snap.x = cx;
        snap.y = cy;
        snap.shapeGen = gen;
        snap.isStandardShape = isStd;
        snap.standardShapeId = stdId;
        snap.hotspotX = counters_.cursorHotspotX.load(kRelaxed);
        snap.hotspotY = counters_.cursorHotspotY.load(kRelaxed);
        videoSink_.updateCursor(snap);
    }

    ScreenMediaSocket& socket_;
    MediaEndpoint host_{};
    const dish::screen::StreamClock& clock_;
    dish::screen::ViewerCounters& counters_;
    ScreenVideoSink& videoSink_;
    void* wakeContext_ = nullptr;
    void (*frameReady_)(void*) noexcept = nullptr;
    void (*soundReady_)(void*) noexcept = nullptr;
    std::unique_ptr<dish::screen::LaneReceiver> lane_;
    DatagramBatch batch_;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
    bool lastCurVis_ = false;
    std::int16_t lastCurX_ = 0;
    std::int16_t lastCurY_ = 0;
    std::uint16_t lastCurGen_ = 0U;
    bool lastCurIsStd_ = false;
    std::uint8_t lastCurStdId_ = 0U;
};

class SoundDecodeLoop {
  public:
    SoundDecodeLoop(dish::screen::SoundLink& packets,
                    ScreenAudioOutput::SystemStoppedCallback onSystemStopped)
        : packets_(packets), decoder_(playbackBuffer_),
          output_(playbackBuffer_, std::move(onSystemStopped)) {}

    ~SoundDecodeLoop() { stop(); }
    SoundDecodeLoop(const SoundDecodeLoop&) = delete;
    SoundDecodeLoop& operator=(const SoundDecodeLoop&) = delete;

    bool start(bool initialOn) {
        if (!decoder_.isReady()) { return false; }
        on_.store(initialOn, std::memory_order_seq_cst);
        stopping_.store(false, std::memory_order_seq_cst);
        if (!output_.start()) { return false; }
        output_.setPlaying(initialOn);
        thread_ = std::thread([this] { run(); });
        return true;
    }

    void stop() noexcept {
        stopping_.store(true, std::memory_order_seq_cst);
        wake_.notify();
        if (thread_.joinable()) { thread_.join(); }
        output_.stop();
    }

    void setOn(bool on) noexcept {
        const bool prev = on_.exchange(on, std::memory_order_seq_cst);
        if (prev && !on) { offGen_.fetch_add(1ULL, std::memory_order_seq_cst); }
        output_.setPlaying(on);
        wake_.notify();
    }

    void wake() noexcept { wake_.notify(); }

    bool soundPlaying() const noexcept { return output_.isPlaying(); }
    std::uint32_t soundChannels() const noexcept { return playbackBuffer_.channels(); }
    std::uint32_t soundWaitingFrames() const noexcept { return playbackBuffer_.waitingFrames(); }
    std::uint32_t soundWantedFrames() const noexcept { return playbackBuffer_.wantedFrames(); }
    std::uint32_t soundEnginePeriodFrames() const noexcept { return output_.enginePeriodFrames(); }
    bool soundUsedAudioClient3() const noexcept { return output_.usedAudioClient3(); }
    std::uint32_t soundUnderruns() const noexcept { return playbackBuffer_.timesDry(); }
    std::string activeEndpointFriendlyName() const { return output_.activeEndpointFriendlyName(); }
    std::uint32_t activeEndpointChannels() const noexcept {
        return output_.activeEndpointChannels();
    }

  private:
    void run() noexcept {
        const thread::ScopedThreadRole role(thread::ThreadRole::MediaAudio);
        const ScopedThreadPriority priority(thread::ThreadRole::MediaAudio);
        std::uint64_t seenOffGen = 0ULL;
        while (!stopping_.load(std::memory_order_seq_cst)) {
            const std::uint64_t offGen = offGen_.load(std::memory_order_seq_cst);
            if (offGen != seenOffGen) {
                seenOffGen = offGen;
                decoder_.forget();
                playbackBuffer_.requestFlush();
            }
            const bool isOn = on_.load(std::memory_order_seq_cst);

            dish::screen::SoundPacket pkt;
            while (packets_.packets.tryPop(pkt)) {
                if (isOn) { decoder_.take(pkt); }
            }
            wake_.sleepUnlessFor(
                [this, seenOffGen] {
                    return stopping_.load(std::memory_order_seq_cst) ||
                           offGen_.load(std::memory_order_seq_cst) != seenOffGen ||
                           !packets_.packets.empty();
                },
                kSoundIdleSleepMs);
        }
    }

    dish::screen::SoundLink& packets_;
    dish::screen::PlaybackBuffer playbackBuffer_;
    dish::screen::SoundDecoder decoder_;
    ScreenAudioOutput output_;
    dish::thread::WorkerWake wake_;
    std::atomic<bool> on_{false};
    std::atomic<std::uint64_t> offGen_{0ULL};
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

} // namespace

struct ScreenViewer::Stream {
    Stream() = default;
    ~Stream() { halt(); }
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    std::uint32_t streamId = 0U;
    std::uint32_t targetFps = 60U;
    std::string codec;
    std::string captureStrategy;
    dish::screen::StreamClock clock;
    dish::screen::DecoderLink frames;
    dish::screen::SoundLink packets;
    std::unique_ptr<ScreenVideoDecoder> decoder;
    std::unique_ptr<SoundDecodeLoop> sound;
    std::unique_ptr<MediaReceiveLoop> receiver;

    void halt() noexcept {
        if (receiver) { receiver->stop(); }
        if (decoder) { decoder->stop(); }
        if (sound) { sound->stop(); }
    }
};

std::unique_ptr<ScreenViewer> ScreenViewer::bind() {
    auto viewer = std::unique_ptr<ScreenViewer>(new ScreenViewer());
    if (!viewer->socket_.open()) { return nullptr; }
    return viewer;
}

ScreenViewer::~ScreenViewer() {
    close();
    socket_.close();
}

std::shared_ptr<ScreenViewer::Stream> ScreenViewer::current() {
    const Lock lock(guard_);
    return stream_;
}

void ScreenViewer::replaceWith(std::shared_ptr<Stream> next) {
    const bool active = next != nullptr;
    {
        const Lock lock(guard_);
        if (next && next->sound) { next->sound->setOn(soundOn_); }
        std::swap(stream_, next);
        streamActive_.store(active, std::memory_order_release);
    }
    if (next) { next->halt(); }
}

bool ScreenViewer::open(const dish::screen::StreamOffer& offer,
                        const std::array<std::uint8_t, dish::screen::kMediaKeyBytes>& pairingKey,
                        const dish::screen::StreamSalt& streamSalt,
                        const dish::screen::ViewerTag& offeredTag, MediaEndpoint host,
                        const std::string& videoCodec, bool wantPicture, bool wantSound,
                        bool initialSoundOn,
                        ScreenAudioOutput::SystemStoppedCallback onAudioSystemStopped,
                        const std::string& captureStrategy) {
    const Lock turn(turn_);
    dish::screen::StreamKeys keys;
    if (closed_ || !host.valid() ||
        !identity_.deriveOnce(offer.streamId, pairingKey, streamSalt, offeredTag, keys)) {
        return false;
    }

    replaceWith(nullptr);
    videoSink_.clear();
    liveCounters_.reset();
    setSound(initialSoundOn);
    try {
        std::shared_ptr<Stream> next =
            makeStream(offer, keys, host, videoCodec, wantPicture, wantSound,
                       std::move(onAudioSystemStopped), captureStrategy);
        if (!next) { return false; }
        replaceWith(std::move(next));
        return true;
    } catch (const std::exception&) { return false; }
}

std::shared_ptr<ScreenViewer::Stream>
ScreenViewer::makeStream(const dish::screen::StreamOffer& offer,
                         const dish::screen::StreamKeys& keys, MediaEndpoint host,
                         const std::string& videoCodec, bool wantPicture, bool wantSound,
                         ScreenAudioOutput::SystemStoppedCallback onAudioSystemStopped,
                         const std::string& captureStrategy) {
    auto stream = std::make_shared<Stream>();
    Stream* const raw = stream.get();
    raw->streamId = offer.streamId;
    raw->targetFps = offer.fps > 0U ? offer.fps : 60U;
    raw->codec = videoCodec;
    raw->captureStrategy = captureStrategy;

    const auto wakeFrame = [](void* self) noexcept {
        const auto* st = static_cast<const Stream*>(self);
        if (st->decoder) { st->decoder->wake(); }
    };
    const auto wakeSound = [](void* self) noexcept {
        const auto* st = static_cast<const Stream*>(self);
        if (st->sound) { st->sound->wake(); }
    };

    raw->receiver = std::make_unique<MediaReceiveLoop>(socket_, host, offer, keys, raw->clock,
                                                       raw->frames, raw->packets, liveCounters_,
                                                       videoSink_, raw, wakeFrame, wakeSound);

    if (wantPicture && !videoCodec.empty()) {
        VideoDecoderLadder& ladder = ladders_[videoCodec];
        raw->decoder = std::make_unique<ScreenVideoDecoder>(
            videoCodec, raw->frames, liveCounters_, raw->clock, videoSink_, ladder, offer.hdr10);
        raw->decoder->setTargetFps(offer.fps > 0U ? offer.fps : 60U);
        raw->decoder->start(raw->receiver.get(),
                            [](void* rx) { static_cast<MediaReceiveLoop*>(rx)->wake(); });
    }

    // Always construct a paused SoundDecodeLoop when opening a picture or sound
    // stream so a video-only stream can gain sound mid-stream on the same
    // stream.id without recreating the receiver or racing wakeSound.
    // WASAPI is not opened until setOn(true) is called.
    if (wantSound || wantPicture) {
        raw->sound =
            std::make_unique<SoundDecodeLoop>(raw->packets, std::move(onAudioSystemStopped));
        if (!raw->sound->start(false)) { raw->sound.reset(); }
        if (wantSound && !wantPicture && !raw->sound) { return nullptr; }
    }

    if (!raw->receiver->start()) { return nullptr; }
    return stream;
}

void ScreenViewer::setSound(bool on) {
    const Lock lock(guard_);
    soundOn_ = on;
    if (stream_ && stream_->sound) { stream_->sound->setOn(on); }
}

void ScreenViewer::setAudioChannels(std::uint8_t channels) noexcept {
    const std::shared_ptr<Stream> stream = current();
    if (stream && stream->receiver) { stream->receiver->setAudioChannels(channels); }
}

std::string ScreenViewer::activeAudioEndpointName() const {
    const Lock lock(guard_);
    if (stream_ && stream_->sound) { return stream_->sound->activeEndpointFriendlyName(); }
    return {};
}

std::uint32_t ScreenViewer::activeAudioEndpointChannels() const noexcept {
    const Lock lock(guard_);
    if (stream_ && stream_->sound) { return stream_->sound->activeEndpointChannels(); }
    return 0U;
}

void ScreenViewer::updateTargetFps(std::uint32_t fps) {
    if (fps == 0U) { return; }
    const std::shared_ptr<Stream> stream = current();
    if (stream) { stream->targetFps = fps; }
    if (stream && stream->receiver) { stream->receiver->setTargetFps(fps); }
    if (stream && stream->decoder) { stream->decoder->setTargetFps(fps); }
}

void ScreenViewer::setStreamMetadata(const StreamDescriptorMetadata& meta) noexcept {
    dish::screen::ScreenTelemetryPod pod{};
    pod.codec = meta.codec;
    pod.hdr = meta.hdr;
    pod.displayMode = meta.displayMode;
    pod.strategyActive = meta.strategyActive;
    pod.soundStrategyActive = meta.soundStrategyActive;
    pod.virtualRefreshHz = meta.virtualRefreshHz;
    pod.hdrActive = meta.hdr == dish::screen::ScreenHdrProfile::Hdr10 ? 1U : 0U;
    pod.softwareEncoder = meta.softwareEncoder ? 1U : 0U;
    pod.setEncoderName(meta.encoderBackend);
    telemetryMeta_.publish(pod);
}

void ScreenViewer::stopVideoPipelineOnly() {
    const Lock turn(turn_);
    std::unique_ptr<ScreenVideoDecoder> oldDecoder;
    {
        const Lock lock(guard_);
        if (stream_) {
            oldDecoder = std::move(stream_->decoder);
            stream_->codec.clear();
        }
    }
    if (oldDecoder) { oldDecoder->stop(); }
    videoSink_.clear();
}

bool ScreenViewer::reconfigureVideoDecoder(const std::string& videoCodec, bool hdr10) {
    const Lock turn(turn_);
    if (closed_ || videoCodec.empty()) { return false; }
    std::shared_ptr<Stream> stream = current();
    if (!stream || !stream->receiver) { return false; }

    std::unique_ptr<ScreenVideoDecoder> oldDecoder;
    {
        const Lock lock(guard_);
        if (stream_ != stream) { return false; }
        oldDecoder = std::move(stream->decoder);
    }
    if (oldDecoder) { oldDecoder->stop(); }
    videoSink_.clear();

    // DESK-EDGE-15: Bump decoder epoch, drain stale frames back to givenBack
    // (zero slot leak), reset hardware-first ladder, and wake LaneReceiver for IDR.
    stream->frames.life.fetch_add(1U, std::memory_order_acq_rel);
    dish::screen::ReadyFrame stale{};
    while (stream->frames.ready.tryPop(stale)) { stream->frames.givenBack.tryPush(stale.slot); }
    ladders_[videoCodec] = VideoDecoderLadder{};
    VideoDecoderLadder& ladder = ladders_[videoCodec];
    auto nextDecoder = std::make_unique<ScreenVideoDecoder>(
        videoCodec, stream->frames, liveCounters_, stream->clock, videoSink_, ladder, hdr10);
    nextDecoder->setTargetFps(stream->targetFps > 0U ? stream->targetFps : 60U);
    nextDecoder->start(stream->receiver.get(),
                       [](void* rx) { static_cast<MediaReceiveLoop*>(rx)->wake(); });
    stream->receiver->wake();
    {
        const Lock lock(guard_);
        if (stream_ != stream) {
            nextDecoder->stop();
            return false;
        }
        stream->codec = videoCodec;
        stream->decoder = std::move(nextDecoder);
    }
    return true;
}

void ScreenViewer::stopStream() {
    const Lock turn(turn_);
    replaceWith(nullptr);
    videoSink_.clear();
    liveCounters_.reset();
    telemetryMeta_.reset();
}

void ScreenViewer::close() {
    const Lock turn(turn_);
    closed_ = true;
    replaceWith(nullptr);
    videoSink_.clear();
    liveCounters_.reset();
    telemetryMeta_.reset();
}

ViewerPhase ScreenViewer::phaseOf(const Stream& stream) const noexcept {
    if (liveCounters_.ended.load(std::memory_order_acquire)) { return ViewerPhase::Ended; }
    const std::uint64_t heard = liveCounters_.heardUs.load(std::memory_order_relaxed);
    const std::uint64_t now = stream.clock.nowUs();
    const bool opened = heard != dish::screen::kUnknownUs;
    const std::uint64_t since = opened ? heard : 0ULL;
    const std::uint64_t quiet = now > since ? (now - since) : 0ULL;
    if (quiet >= kSilentAfterUs) { return ViewerPhase::Silent; }
    if (!opened) { return ViewerPhase::Opening; }
    return quiet >= kStalledAfterUs ? ViewerPhase::Stalled : ViewerPhase::Streaming;
}

ViewerReading ScreenViewer::read() {
    const std::shared_ptr<Stream> stream = current();
    ViewerReading reading;
    reading.lastFrameUs = videoSink_.lastFrameUs();
    reading.videoWidth = videoSink_.videoWidth();
    reading.videoHeight = videoSink_.videoHeight();
    if (!stream) { return reading; }

    constexpr auto kRelaxed = std::memory_order_relaxed;
    const dish::screen::ViewerCounters& c = liveCounters_;
    reading.phase = phaseOf(*stream);
    reading.activeStreamId = stream->streamId;
    reading.endReason = c.endReason.load(kRelaxed);
    reading.cannotCapture = c.cannotCapture.load(kRelaxed);
    reading.decoderRunning = c.decoderRunning.load(kRelaxed);
    reading.decoderSpent = c.decoderSpent.load(std::memory_order_acquire);
    reading.soundReady = stream->sound != nullptr;
    reading.behind = c.behind.load(kRelaxed);
    if (stream->decoder) { reading.activeBackend = stream->decoder->activeBackend(); }
    reading.framesShown = c.framesShown.load(kRelaxed);
    reading.framesLost = c.framesLost.load(kRelaxed);
    reading.framesRepaired = c.framesRepaired.load(kRelaxed);
    reading.framesDropped = c.framesDropped.load(kRelaxed);
    reading.roundTripUs = c.roundTripUs.load(kRelaxed);
    reading.latencyUs = c.latencyUs.load(kRelaxed);
    std::uint16_t decode10 = c.decode10us.load(kRelaxed);
    if (decode10 == 0U) { decode10 = stream->frames.decode10us.load(kRelaxed); }
    reading.decodeUs =
        decode10 > 0U ? (static_cast<std::uint64_t>(decode10) * 10ULL) : dish::screen::kUnknownUs;
    reading.bitsPerSecond = c.bitsPerSecond.load(kRelaxed);
    reading.shownPerSecond = c.shownPerSecond.load(kRelaxed);
    reading.codec = stream->codec;
    reading.captureStrategy = stream->captureStrategy;
    reading.captureUs = c.captureUs.load(kRelaxed);
    reading.encodeUs = c.encodeUs.load(kRelaxed);
    reading.hostQueueUs = c.hostQueueUs.load(kRelaxed);
    reading.pipelineUs = c.pipelineUs.load(kRelaxed);
    reading.jitterUs = c.jitterUs.load(kRelaxed);
    reading.decode10us = decode10;
    reading.lossPerMillion = c.lossPerMillion.load(kRelaxed);
    reading.hdr10Active = c.hdr10Active.load(kRelaxed) || videoSink_.isHdr10();
    if (stream->sound) {
        reading.soundPlaying = stream->sound->soundPlaying();
        reading.soundChannels = stream->sound->soundChannels();
        reading.soundWaitingFrames = stream->sound->soundWaitingFrames();
        reading.soundWantedFrames = stream->sound->soundWantedFrames();
        reading.soundEnginePeriodFrames = stream->sound->soundEnginePeriodFrames();
        reading.soundUsedAudioClient3 = stream->sound->soundUsedAudioClient3();
        reading.soundUnderruns = stream->sound->soundUnderruns();
    }
    return reading;
}

dish::screen::ScreenTelemetrySnapshot ScreenViewer::telemetrySnapshot() const {
    dish::screen::ScreenTelemetryPod pod = telemetryMeta_.readPod();
    pod.videoWidth = videoSink_.videoWidth();
    pod.videoHeight = videoSink_.videoHeight();

    if (streamActive_.load(std::memory_order_acquire)) {
        constexpr auto kRelaxed = std::memory_order_relaxed;
        const dish::screen::ViewerCounters& c = liveCounters_;
        pod.captureUs = c.captureUs.load(kRelaxed);
        pod.encodeUs = c.encodeUs.load(kRelaxed);
        pod.hostQueueUs = c.hostQueueUs.load(kRelaxed);
        constexpr auto kMaxU32 = std::numeric_limits<std::uint32_t>::max();
        static_assert(dish::screen::kUnknownUs > kMaxU32);
        const std::uint64_t rtt = c.roundTripUs.load(kRelaxed);
        pod.networkRttUs = (rtt <= kMaxU32) ? static_cast<std::uint32_t>(rtt) : 0U;
        const std::uint32_t decUs = static_cast<std::uint32_t>(c.decode10us.load(kRelaxed)) * 10U;
        const std::uint32_t pipeUs = c.pipelineUs.load(kRelaxed);
        pod.clientDecodeUs = decUs;
        pod.clientPipelineUs = pipeUs;
        pod.renderUs = pipeUs > decUs ? (pipeUs - decUs) : 0U;
        pod.fps = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(c.shownPerSecond.load(kRelaxed), kMaxU32));
        pod.bitrateBps = c.bitsPerSecond.load(kRelaxed);
        pod.lossPerMillionRaw = c.lossPerMillion.load(kRelaxed);
        pod.jitterUs = c.jitterUs.load(kRelaxed);
        pod.framesDropped = c.framesLost.load(kRelaxed) + c.framesDropped.load(kRelaxed);
        const bool wireHdr = c.hdr10Active.load(kRelaxed) || videoSink_.isHdr10();
        if (wireHdr) {
            pod.hdrActive = 1U;
            pod.hdr = dish::screen::ScreenHdrProfile::Hdr10;
        } else {
            pod.hdrActive = 0U;
            if (pod.videoWidth > 0U || pod.hdr == dish::screen::ScreenHdrProfile::Hdr10) {
                pod.hdr = dish::screen::ScreenHdrProfile::Sdr;
            }
        }
    }
    return dish::screen::ScreenTelemetrySnapshot::fromPod(pod);
}

} // namespace dish::source::screen

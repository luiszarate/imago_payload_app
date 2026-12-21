#pragma once

#include "imago/imago_core.h"
#include "rtp/depacketizer.h"
#include "rtsp/rtsp_client.h"
#include "util/stats.h"
#include "video/lag_tracker.h"
#include "video/playout_delay.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace imago {

// Owns the video thread: RTSP session, RTP reception, frame assembly and delivery.
// Reconnects on its own with a short backoff until stopped.
class VideoReceiver {
  public:
    using FrameCallback = std::function<void(const imago_video_frame&)>;
    using EventCallback =
        std::function<void(imago_event_type type, const std::string& text, uint32_t code)>;

    // Restarts the session when every frame for a while arrives at least maxLagNs late.
    struct LagGuard {
        bool enabled = true;
        int64_t maxLagNs = 500'000'000;
    };

    VideoReceiver(imago_rtsp_transport transport, imago_nal_format format, FrameCallback onFrame,
                  EventCallback onEvent, LagGuard lagGuard);
    ~VideoReceiver();

    // Playout smoothing (imago_video_frame.display_delay_ns). Set before start(); 0 = none.
    void setSmoothing(int64_t delayNs) {
        smoothingNs_ = std::clamp<int64_t>(delayNs, 0, kMaxSmoothingNs);
    }
    static constexpr int64_t kMaxSmoothingNs = 1'000'000'000;

    // View buffer (imago_config.video_buffer_ms): frames wait here and reach the platform at
    // the stream's pace, up to maxNs behind live. Set before start(); 0 = none.
    void setBuffer(int64_t maxNs) {
        bufferMaxNs_ = std::clamp<int64_t>(maxNs, 0, kMaxBufferNs);
        playout_ = PlayoutDelay(bufferMaxNs_);
    }
    static constexpr int64_t kMaxBufferNs = 2'000'000'000;

    // Starts the thread, or switches the running session to a new URL.
    void start(const std::string& url);
    void stop();
    bool running() const { return thread_.joinable(); }
    std::string url() const;

    // Fills the video fields of the state.
    void snapshot(int64_t nowNs, imago_state& out) const;

  private:
    int64_t smoothingNs_ = 0;
    enum class SessionEnd { Stopped, Restart, NoPackets, Stalled, Lagging, Failed };

    void run();
    // openNat: over UDP, send a datagram to the server's RTP port until its first packet
    // arrives, so a router doing NAT on the way maps the way back.
    // receivedPackets: whether an RTP packet arrived after PLAY.
    SessionEnd runSession(const std::string& url, bool tcp, bool openNat, std::string& reason,
                          bool& receivedPackets);
    void handleRtp(const uint8_t* data, size_t size, uint8_t payloadType);
    void deliverFrame(const AssembledFrame& frame);
    // View buffer: keeps a copy of the frame until its turn.
    void holdFrame(const imago_video_frame& frame, const AssembledFrame& assembled, int64_t lagNs);
    // Hands over the held frames whose turn has come; with all, every one (in order).
    void releaseHeld(int64_t nowNs);
    void dropHeld();
    // How long the session loop may sleep before a held frame is due.
    int waitMs(int64_t nowNs) const;
    int64_t maxLagNs() const;
    // Returns how much later than the fastest recent frame this one arrived.
    int64_t trackLag(const AssembledFrame& frame);
    void publishStats(int64_t nowNs);
    bool shouldExit() const;

    const imago_rtsp_transport transport_;
    const imago_nal_format format_;
    const LagGuard lagGuard_;
    FrameCallback onFrame_;
    EventCallback onEvent_;

    std::thread thread_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> restartRequested_{false};
    mutable std::mutex mutex_; // guards url_ and the published stats
    std::condition_variable wake_;
    std::string url_;

    // Video thread only.
    std::unique_ptr<Depacketizer> depacketizer_;
    int64_t lastPacketNs_ = 0;
    RateMeter packetMeter_;
    RateMeter frameMeter_;
    WindowedPercentile transferMs_;
    WindowedPercentile assemblyMs_;
    WindowedPercentile lagMs_;
    WindowedPercentile gapMs_;   // between consecutive frames' arrival
    int64_t lastFrameNs_ = 0;
    LagTracker lag_;
    int64_t lagSinceNs_ = 0;    // first packet of the first frame in the current late run
    uint32_t lagResyncMs_ = 0;  // set when the guard decides to restart
    int64_t lastResyncNs_ = 0;
    int64_t lastStatsNs_ = 0;
    bool keyframeSeen_ = false;
    uint32_t lastKeyframeTimestamp_ = 0;
    float keyframeIntervalMs_ = 0;

    // View buffer. A held frame owns its bytes: the depacketizer reuses its own.
    struct Held {
        std::vector<uint8_t> data;
        std::vector<uint8_t> vps, sps, pps;
        imago_video_frame frame{};
        int64_t showNs = 0;
    };
    int64_t bufferMaxNs_ = 0;
    PlayoutDelay playout_{0};
    std::deque<Held> held_;
    std::vector<Held> spare_;      // buffers of frames already handed over, to reuse
    bool waitingForClean_ = false; // packets were lost: nothing until the next keyframe
    int64_t waitingSinceNs_ = 0;
    // A frame that was not delivered announced new parameter sets: the next one must say so,
    // or the decoder keeps the old format (the depacketizer reports a change only once).
    bool parametersChangedUnseen_ = false;

    // Published for snapshot().
    struct Published {
        bool active = false;
        imago_codec codec = IMAGO_CODEC_UNKNOWN;
        int32_t transport = IMAGO_RTSP_AUTO;
        float fps = 0;
        float kbps = 0;
        DepacketizerStats stats;
        float transferP95 = 0;
        float assemblyP95 = 0;
        float lagMs = 0;
        float gapP95 = 0;
        float gapMax = 0;
        float bufferMs = 0;
        float keyframeIntervalMs = 0;
    } published_;
    uint32_t resyncs_ = 0; // guarded by mutex_, kept across sessions
};

} // namespace imago

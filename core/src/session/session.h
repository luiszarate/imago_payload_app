#pragma once

#include "imago/imago_core.h"
#include "mavlink/mavlink_link.h"
#include "payload/command_manager.h"
#include "payload/orus_protocol.h"
#include "payload/payload_model.h"
#include "session/aim_frame.h"
#include "session/fine_aim.h"
#include "session/gimbal_mode.h"
#include "session/head_tracking.h"
#include "session/media_manager.h"
#include "util/stats.h"
#include "video/video_receiver.h"
#include "web/orus_web.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace imago {

class Session {
  public:
    Session(const imago_config& config, imago_event_fn onEvent, imago_video_frame_fn onFrame,
            void* user);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    int start();
    void stop();
    void getState(imago_state& out);
    /// Watches only: the C API refuses every command (imago_config.view_only).
    bool viewOnly() const noexcept { return config_.view_only; }

    int startVideo(const char* url);
    void stopVideo();
    void reportPresented(int64_t receiveNs, int64_t decodedNs, int64_t presentedNs);

    // Gimbal
    void setGimbalRate(float pitchDps, float yawDps);
    uint32_t setGimbalAngle(float pitchDeg, float yawDeg);
    uint32_t setGimbalMode(imago_gimbal_mode mode);
    void setGimbalProtocol(imago_gimbal_protocol protocol);
    void setGimbalFineAim(float floorDps);
    uint32_t takeGimbalControl(bool take);

    // Head tracking (imago_head_track_*)
    void headTrackConfigure(const imago_head_track_config* cfg) { headTrack_.configure(cfg); }
    void headTrackSetMode(imago_head_track_mode mode);
    void headTrackRecentre() {
        headTrack_.recentre();
        headFrame_.rebase(); // "where the head looks now is the nose": the frame starts there again
    }
    void headTrackHold(bool hold) { headTrack_.setHold(hold); }
    void headTrackPose(float yawDeg, float pitchDeg, int64_t timeNs);

    // Camera
    uint32_t setCameraMode(imago_camera_mode mode);
    uint32_t takePhoto();
    uint32_t setRecording(bool recording);
    uint32_t zoom(int direction);
    uint32_t zoomTo(float level);
    uint32_t zoomRange(float percent);
    int startRecording(const std::string& path);
    int stopRecording();
    void setRecordingDetail(bool compact);

    // Web settings (imago_web_*)
    uint32_t webReadIrSettings();
    uint32_t webSetAutoSpeed(bool on);
    uint32_t webSetIsotherm(bool enabled, int thresholdC, int measurementRange);
    uint32_t webRestart(bool fullReboot);
    imago_web_ir_settings webIrSettings();

    // Media files (imago_media_*)
    uint32_t mediaRefresh();
    void mediaSetActive(bool active) { media_.setActive(active); }
    uint32_t mediaDownload(const std::string& name, const std::string& path);
    void mediaCancelDownloads() { media_.cancelDownloads(); }
    uint32_t mediaDelete(const std::string& name);
    uint32_t mediaSetStorage(uint32_t index);
    MediaManager& media() { return media_; }
    void setZoomTarget(float level);
    uint32_t focus(int direction);
    uint32_t autoFocus();
    uint32_t setCameraParam(std::string_view id, uint32_t value);
    int readCameraParam(std::string_view id);

    // Tracking
    uint32_t setTrackingMode(imago_tracking_mode mode);
    uint32_t trackAt(float x, float y, float w, float h);
    uint32_t pointAt(float x, float y);

    uint32_t irFfc();
    uint32_t setIrFfcMode(bool automatic);
    uint32_t setIsotherm(bool enabled, float lowC, float highC);
    uint32_t streamSetting(uint32_t cameraId, uint32_t setting, uint32_t value);

  private:
    void networkLoop();
    void handleMessage(const mavlink_message_t& msg, int64_t nowNs);
    // imago_config.telemetry_port: the forwarded stream beside the payload's own link.
    void openTelemetryPort();
    void drainTelemetry();
    void handleForwarded(const mavlink_message_t& msg, int64_t nowNs);
    void onLinkUp(int64_t nowNs);
    // error and text: the cause when it is not the heartbeats' silence (IMAGO_ERR_SOCKET).
    void onLinkDown(int32_t error = 0, const char* text = nullptr);
    // The MAVLink socket failed: says so once, then opens it again, backing off. Network thread.
    void recoverLink(int64_t nowNs, int waitMs);
    void sendDataIntervals();
    void periodicRequests(int64_t nowNs);
    void sendGimbalRate(float pitchDps, float yawDps, int64_t nowNs);
    // The rate command path (imago_gimbal_set_rate when head tracking is off). joystick: the
    // operator's rate, which fine aim may turn into angles; head tracking's own rates never are.
    void applyGimbalRate(float pitchDps, float yawDps, bool joystick = false);
    // The head tracking loop's rate: taken over by serviceGimbalRate at the gimbal period,
    // never sent at once, so the loop's 5 ms ticks do not double the traffic to the gimbal.
    void holdGimbalRate(float pitchDps, float yawDps);
    // Fine aim's angle or stop for this tick, under gimbalMutex_. false: not engaged.
    bool serviceFineAim(int64_t nowNs);
    // Zero rates through the autopilot's gimbal manager, under gimbalMutex_.
    void sendManagerStop();
    void serviceGimbalRate(int64_t nowNs);
    void serviceHeadTracking(int64_t nowNs);
    void applyHeadCommand(const HeadTracking::Command& cmd);
    void serviceZoomTarget(int64_t nowNs);
    void serviceParamReads(int64_t nowNs);
    void emitCameraParam(const char (&id)[16], const char (&value)[128]);
    float zoomRangeMax() const;
    int32_t zoomMode() const;
    float clampZoom(float level) const;
    float snapZoom(float level) const;
    mavlink_param_ext_set_t zoomCommand(float level) const;
    // The same level for the other zoom mode, while the camera's mode is unknown.
    std::optional<mavlink_param_ext_set_t> otherZoomCommand(float level) const;
    void sendZoomLevel(float level);
    void noteOwnZoom(int direction, float target, int64_t coastNs);
    void watchZoom(int64_t nowNs);
    void recordStats(int64_t nowNs);
    void expectTracking(bool stop, uint32_t requestId, float x, float y);
    void clearTrackingExpectation();
    void watchTracking(int64_t nowNs);
    void watchDetection(int64_t nowNs);
    void forgetDetectionWatch();
    void emitResult(const CommandManager::Result& r);
    void emit(imago_event_type type, uint32_t requestId, uint32_t code, int32_t result,
              const char* text);
    void onStreamUri(const std::string& uri, uint32_t streamId);
    void ensureVideoReceiver();
    bool running() const { return running_.load(std::memory_order_acquire); }
    friend struct SessionTestAccess;

    // Tracked command: registered with the command manager and sent now. `registered` runs
    // with the request id after registration and before the send, so an answer can never
    // arrive before whatever it sets up.
    uint32_t sendTracked(CommandManager::Message message, int retries = -1,
                         const std::function<void(uint32_t)>& registered = {},
                         int64_t minWaitNs = 0);
    // Gimbal mode (software v307.54: flags in every setpoint). Settles, resends or falls back
    // to GB_MODE for the pending change, from the gimbal's status (network thread).
    void serviceGimbalMode(int64_t nowNs);
    // Sends the pending mode as a zero-rate setpoint, `times` times; neutral: the reset's pulse.
    void sendModeSetpoint(int times, bool neutral = false);
    // Flags every gimbal setpoint carries: the gimbal's own, with the mode of a pending change
    // (or the reported one), never NEUTRAL outside a reset's pulse.
    uint16_t setpointFlags() const;
    void dropGimbalModeChange(int32_t result = IMAGO_RESULT_TIMEOUT);
    bool modeThroughManager() const;
    void dropPendingStop();
    // The tracker stop that goes ahead of a new target: its result is not an event.
    void sendInternalStop();
    std::atomic<uint32_t> pendingStopId_{0}; // the last tracker stop, resent until answered

    // Config with owned strings.
    imago_config config_{};
    std::string payloadIp_;
    std::string rtspUrl_;
    net::Endpoint remote_;
    uint16_t localPort_ = 0;

    imago_event_fn onEvent_;
    imago_video_frame_fn onFrame_;
    void* user_;

    MavlinkLink link_;
    PayloadModel model_;
    CommandManager commands_;
    std::unique_ptr<VideoReceiver> video_;
    std::mutex videoMutex_;
    std::string announcedUrl_; // guarded by videoMutex_

    // Web settings: one request at a time, on their own thread.
    struct WebJob {
        enum class Kind { Read, Isotherm, Restart, ReadGimbal, AutoSpeed } kind = Kind::Read;
        uint32_t id = 0;
        bool silent = false; // the core's own read: no IMAGO_EVENT_WEB_RESULT
        bool enabled = false; // the isotherm, or Auto Speed
        int thresholdC = 0;
        int measurementRange = 0;
        bool fullReboot = false;
    };
    uint32_t queueWeb(WebJob job);
    void webLoop();
    void runWebJob(const WebJob& job, const net::Endpoint& server);
    // Reads the IR page into webSettings_; false (and why) if it could not.
    bool readIrPage(const net::Endpoint& server, int& status, std::string& error);
    // Reads the GIMBAL page's "Auto Speed" into webAutoSpeed_.
    bool readGimbalPage(const net::Endpoint& server, int& status, std::string& error,
                        std::map<std::string, std::string>* fields = nullptr);
    // Saves it with the page's other fields as they are, then reads the page back.
    bool saveAutoSpeed(const net::Endpoint& server, bool on, int& status, std::string& error);
    std::string webHost_;
    uint16_t webPort_ = web::kOrusWebPort;
    std::thread webThread_;
    std::mutex webMutex_;
    std::condition_variable webWake_;
    std::deque<WebJob> webJobs_;          // guarded by webMutex_
    imago_web_ir_settings webSettings_{}; // guarded by webMutex_
    int32_t webAutoSpeed_ = -1;            // guarded by webMutex_
    int64_t nextGimbalPageNs_ = 0;         // network thread
    std::atomic<bool> webStopping_{false};

    // Media files: their own threads, started and stopped with the session.
    MediaManager media_{[this](uint32_t id, imago_media_op op, int32_t result, const char* text) {
        emit(IMAGO_EVENT_MEDIA_RESULT, id, static_cast<uint32_t>(op), result, text);
    }};

    // The forwarded stream's socket: opened by start() before the network thread, which is
    // the only one to read it; receive only.
    net::UdpSocket telemetrySocket_;
    mavlink_status_t telemetryStatus_{};
    mavlink_message_t telemetryBuffer_{};
    std::atomic<uint32_t> telemetryMessages_{0};

    std::thread networkThread_;
    std::atomic<bool> running_{false};
    std::mutex lifecycleMutex_;

    // The gimbal mode change the gimbal's status settles. Never held while sending.
    mutable std::mutex modeMutex_;
    GimbalModeChange modeChange_;

    // Gimbal rate command: written by any thread, serviced by the network thread.
    std::mutex gimbalMutex_;
    float gimbalPitchDps_ = 0;
    float gimbalYawDps_ = 0;
    int gimbalStopRepeats_ = 0;
    int64_t gimbalLastSentNs_ = 0;
    int64_t gimbalPeriodNs_ = 0;
    std::atomic<int> gimbalProtocol_{IMAGO_GIMBAL_PROTOCOL_V2};
    // Joystick rates under the gimbal's floor, as angles (imago_gimbal_set_fine_aim).
    FineAim fineAim_;
    AimFrame fineFrame_; // network thread
    AimFrame headFrame_; // network thread; rebase() from the caller's
    AimFrame::Out aimFrame(AimFrame& frame, bool engaged, const imago_state& state, int64_t nowNs);
    bool gimbalFine_ = false;    // the stored rate is fine aim's, not sent as a rate
    imago_state fineAimState_{}; // network thread only: the model's snapshot each tick

    // Head tracking: poses from any thread, serviced by the network thread.
    HeadTracking headTrack_;
    // Makes "work out a head tracking command and apply it" one step, on the network thread
    // and on whoever changes the mode. Taken before gimbalMutex_, never the other way round.
    std::mutex headApplyMutex_;
    imago_state headTrackState_{}; // network thread only: the model's snapshot each tick

    // Zoom level streamed from a dragged control: written by any thread, serviced by the
    // network thread.
    std::mutex zoomMutex_;
    float zoomTarget_ = 0;     // 0 = none
    bool zoomDirty_ = false;   // changed since the last send
    bool zoomRepeat_ = false;  // the final level still has to be sent once more
    int64_t zoomLastSentNs_ = 0;

    // Camera settings to read, sent one at a time by the network thread.
    std::mutex paramReadMutex_;
    std::deque<std::string> paramReads_;
    int64_t nextParamReadNs_ = 0;

    // This session's latest zoom intent, written by any caller and read by the network thread
    // to tell its own zoom from someone else's (IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY).
    std::atomic<int> ownZoomDirection_{0};
    std::atomic<float> ownZoomTarget_{0};        // 0 = none
    std::atomic<int64_t> ownZoomGraceUntilNs_{0}; // the lens may still be coasting until then
    std::atomic<uint32_t> ownZoomSerial_{0};      // bumped with every intent
    // Network thread only.
    uint32_t watchedZoomSerial_ = 0;
    bool zoomIntentLost_ = false;  // someone else moved the zoom since our last intent
    float zoomRefLevel_ = 0;       // held level, furthest level of our move, or nearest to target
    float zoomRefDistance_ = 0;    // log distance to our target at its nearest
    int64_t externalZoomQuietUntilNs_ = 0;

    // The last tracking command (stop, or track a point) and what the payload's tracker
    // should show for it, checked by the network thread once it had time to react after
    // accepting it. A later tracking command of any kind replaces it.
    struct TrackingExpectation {
        bool pending = false;
        bool stop = false;
        bool accepted = false; // the payload acknowledged the command, at acceptedNs
        uint32_t requestId = 0;
        int64_t acceptedNs = 0;
        float x = 0, y = 0;             // point asked for (normalized)
        int32_t stateBefore = 0;
        bool boxBefore = false;
        float boxXBefore = 0, boxYBefore = 0;
        bool gimbalBefore = false;
        float pitchBefore = 0, yawBefore = 0; // gimbal attitude, degrees
    };
    std::mutex trackingMutex_;
    TrackingExpectation tracking_; // guarded by trackingMutex_
    std::set<uint32_t> internalStops_; // unanswered yet; guarded by trackingMutex_

    // The last TRACK_MODE asked, until the payload shows it took it (watchDetection).
    struct DetectionWatch {
        bool pending = false;
        bool enabled = false;
        int64_t sentNs = 0;
        int resends = 0;
    };
    DetectionWatch detection_; // guarded by trackingMutex_

    std::mutex recordingMutex_;
    std::shared_ptr<TlogWriter> recorder_; // guarded by recordingMutex_
    std::atomic<bool> compactRecording_{false};
    // What a compact recording keeps: the payload's own components.
    std::shared_ptr<TlogFilter> compactFilter_ = std::make_shared<TlogFilter>([](uint8_t c) {
        return c == orus::kPayloadComponentId || orus::isCameraComponent(c) ||
               orus::isGimbalComponent(c);
    });

    // Network thread timers.
    int64_t nextHeartbeatNs_ = 0;
    int64_t nextKeepAwakeNs_ = 0;
    // The MAVLink socket failed and is not open again yet; when to try next, and how long to
    // wait after that try. Network thread only.
    bool linkBroken_ = false;
    int64_t nextReopenNs_ = 0;
    int64_t reopenWaitNs_ = 0;
    int64_t reopenedAtNs_ = 0; // the last time it was opened again, 0 = never
    int64_t nextTelemetryReopenNs_ = 0; // the forwarded stream's socket, the same way
    // The host the video comes from, as an IPv4 address in host byte order (0 = none, or a
    // name): where the Wi-Fi keep-awake goes when that is nearer than the MAVLink peer.
    std::atomic<uint32_t> keepAwakeVideoHost_{0};
    int64_t nextStatsRecordNs_ = 0;
    mavlink_status_t statsStatus_{}; // network thread only
    int64_t nextStreamInfoNs_ = 0;
    int64_t nextStatusNs_ = 0;
    int64_t nextIntervalsNs_ = 0;
    int64_t nextZoomModeNs_ = 0;

    std::mutex metricsMutex_;
    float rttLastMs_ = 0;
    float rttAvgMs_ = 0;
    WindowedPercentile decodeMs_;
    WindowedPercentile presentMs_;
};

} // namespace imago

#include "session/session.h"

#include "platform/clock.h"
#include "platform/thread.h"
#include "rtsp/rtsp_url.h"
#include "session/keep_awake.h"
#include "util/text.h"
#include "web/http_client.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace imago {

namespace {

constexpr int64_t kHeartbeatPeriodNs = kNsPerSec;
// The app's own measurements go into a recording this often, as NAMED_VALUE_FLOAT.
constexpr int64_t kStatsRecordPeriodNs = kNsPerSec;
// Forwarded telemetry: datagrams read per wake-up of the network thread (every 5 to 20 ms). An
// autopilot sends a few tens a second; the bound keeps a flood there from delaying a command.
constexpr int kTelemetryDatagramsPerWake = 64;
// Wi-Fi keep-awake: a datagram this often (the rate at which a moving joystick kept an iPad's
// radio awake in the field, 2026-10-14).
constexpr int64_t kKeepAwakePeriodNs = 33 * kNsPerMs;
// A MAVLink socket that failed is opened again at once, then after waits that double from the
// first to the longest: a bind that keeps failing (the port taken meanwhile) costs little.
constexpr int64_t kReopenFirstWaitNs = 250 * kNsPerMs;
constexpr int64_t kReopenLongestWaitNs = 2 * kNsPerSec;
// A new socket that fails again within this time has the same cause behind it: the waits go
// on from where they were instead of starting over, so a socket that opens but does not work
// cannot make the network thread spin.
constexpr int64_t kReopenSettledNs = 10 * kNsPerSec;
// The view buffer's limit in a view-only session (imago_config.video_buffer_ms = 0).
constexpr uint32_t kViewBufferMs = 1000;
constexpr int64_t kStreamInfoPeriodNs = 2 * kNsPerSec;
constexpr int64_t kStatusPeriodNs = 2 * kNsPerSec;
constexpr uint32_t kManagerStatusPeriodMs = 500;
// Lost SET_MESSAGE_INTERVAL commands are not acknowledged, so the whole set is repeated.
constexpr int64_t kIntervalsPeriodNs = 15 * kNsPerSec;
// The zoom mode decides the zoom range; re-read now and then in case another app changes it.
constexpr int64_t kZoomModeRetryNs = 2 * kNsPerSec;
constexpr int64_t kZoomModePeriodNs = 10 * kNsPerSec;
// The web GIMBAL page's Auto Speed, read like a browser would: often enough to notice a change.
constexpr int64_t kGimbalPagePeriodNs = 30 * kNsPerSec;
// Zoom level from a dragged control: at most one command per period, the final level twice.
constexpr int64_t kZoomTargetPeriodNs = 150'000'000;
constexpr int64_t kZoomRepeatDelayNs = 400'000'000;
// After this session stops a continuous zoom, the lens may coast this long.
constexpr int64_t kZoomCoastNs = 1'500'000'000;
// A range zoom lands somewhere unknown (imago-cli uses it to measure that); not judged meanwhile.
constexpr int64_t kZoomRangeCoastNs = 6 * kNsPerSec;
// A zoom move larger than this ratio that this session did not ask for is reported...
constexpr float kExternalZoomRatio = 1.15f;
// ...at most once per this period.
constexpr int64_t kExternalZoomQuietNs = 3 * kNsPerSec;
// Camera setting reads asked at once (a settings page) leave this far apart.
constexpr int64_t kParamReadSpacingNs = 40'000'000;
// How long the payload's tracker gets to follow a tracking command it accepted before it
// counts as ignored (its status streams at 20 Hz), and how far from the point asked for the
// box may sit: a tracker snaps to the object near the tap, not to the tap itself.
constexpr int64_t kTrackingApplyNs = 1'500'000'000;
// A TRACK_MODE the payload shows no sign of having taken is asked again this often, this many
// times. Its detection packets come every 100 ms while AI is on.
constexpr int64_t kDetectionApplyNs = 1'500'000'000;
constexpr int64_t kDetectionSilenceNs = 500'000'000;
constexpr int kDetectionResends = 3;
constexpr float kTrackingPointSlack = 0.08f;
// A gimbal that turned this much since a tracking command was steering to the new target.
constexpr float kTrackingSlewDeg = 2.0f;
constexpr int kGimbalStopRepeats = 3;
// A recentre is settled by the gimbal itself: the NEUTRAL flag (about 0.3 s after the set) or
// an attitude this close to the nose.
constexpr float kRecentrePitchDeg = 3.0f;
constexpr float kRecentreYawDeg = 5.0f;
constexpr float kMaxGimbalRateDps = 180.0f;
constexpr int64_t kLatencyWindowNs = 2 * kNsPerSec;
constexpr uint16_t kListenDefaultPort = 14550;

// Rates requested from the payload manager when the link comes up (milliseconds).
struct DataRate {
    orus::DataIndex index;
    uint32_t intervalMs;
};
constexpr DataRate kDataRates[] = {
    {orus::DataIndex::EoZoom, 250},     {orus::DataIndex::IrZoom, 500},
    {orus::DataIndex::LrfRange, 200},   {orus::DataIndex::TrackX, 50},
    {orus::DataIndex::TrackY, 50},      {orus::DataIndex::TrackW, 50},
    {orus::DataIndex::TrackH, 50},      {orus::DataIndex::TrackStatus, 50},
    {orus::DataIndex::ViewMode, 1000},  {orus::DataIndex::GimbalMode, 1000},
    {orus::DataIndex::IrTempMax, 1000}, {orus::DataIndex::IrTempMin, 1000},
    {orus::DataIndex::IrTempMean, 1000}, {orus::DataIndex::IrType, 5000},
    {orus::DataIndex::IrPalette, 1000},  {orus::DataIndex::IrFfcMode, 1000},
    {orus::DataIndex::TargetLon, 500},   {orus::DataIndex::TargetLat, 500},
    {orus::DataIndex::TargetAlt, 500},
};
constexpr uint32_t kDetectionIntervalMs = 100;

} // namespace

Session::Session(const imago_config& config, imago_event_fn onEvent, imago_video_frame_fn onFrame,
                 void* user)
    : config_(config), onEvent_(onEvent), onFrame_(onFrame), user_(user),
      model_(static_cast<int64_t>(config.link_timeout_ms) * kNsPerMs),
      commands_(static_cast<int64_t>(config.command_timeout_ms) * kNsPerMs,
                config.command_retries) {
    payloadIp_ = config.payload_ip != nullptr ? config.payload_ip : "";
    rtspUrl_ = config.rtsp_url != nullptr ? config.rtsp_url : "";
    config_.payload_ip = nullptr;
    config_.rtsp_url = nullptr;

    if (!payloadIp_.empty()) {
        remote_ = net::Endpoint::parse(payloadIp_, config.payload_port).value_or(net::Endpoint{});
    }
    localPort_ = config.local_port != 0
                     ? config.local_port
                     : (payloadIp_.empty() ? kListenDefaultPort : config.payload_port);
    gimbalPeriodNs_ = kNsPerSec / std::max<uint32_t>(config.gimbal_rate_hz, 1);
    gimbalProtocol_ = config.gimbal_protocol;
    webHost_ = config.web_host != nullptr && config.web_host[0] != '\0' ? config.web_host : payloadIp_;
    webPort_ = config.web_port != 0 ? config.web_port : web::kOrusWebPort;
    config_.web_host = nullptr;
}

Session::~Session() { stop(); }

int Session::start() {
    std::lock_guard lifecycle(lifecycleMutex_);
    if (running()) {
        return 0;
    }
    if (!payloadIp_.empty() && !remote_.valid()) {
        return IMAGO_ERR_INVALID_ARG;
    }
    std::string error;
    if (!link_.open(remote_, localPort_, config_.system_id, config_.component_id, &error)) {
        emit(IMAGO_EVENT_LINK_DOWN, 0, 0, IMAGO_ERR_SOCKET, error.c_str());
        return IMAGO_ERR_SOCKET;
    }
    openTelemetryPort();
    const int64_t now = monotonicNs();
    nextHeartbeatNs_ = now;
    nextKeepAwakeNs_ = now;
    linkBroken_ = false;
    reopenedAtNs_ = 0;
    nextTelemetryReopenNs_ = 0;
    nextStatsRecordNs_ = now + kStatsRecordPeriodNs;
    nextStreamInfoNs_ = now;
    nextStatusNs_ = now;
    nextIntervalsNs_ = now;
    running_.store(true, std::memory_order_release);
    networkThread_ = std::thread([this] { networkLoop(); });
    webStopping_.store(false);
    webThread_ = std::thread([this] { webLoop(); });
    if (!webHost_.empty()) {
        media_.start(webHost_, webPort_);
    }

    // A configured URL (e.g. the Herelink stream) does not depend on the MAVLink link.
    if (config_.auto_start_video && !rtspUrl_.empty()) {
        startVideo(nullptr);
    }
    return 0;
}

void Session::stop() {
    std::lock_guard lifecycle(lifecycleMutex_);
    if (!running()) {
        return;
    }
    // Never leave the gimbal turning. Through the autopilot the payload's own heartbeat says
    // nothing about that path, so then the stop goes out whenever the link is open.
    const bool viaManager =
        gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_MANAGER;
    if (link_.isOpen() && (model_.linkUp() || viaManager)) {
        std::lock_guard lock(gimbalMutex_);
        for (int i = 0; i < kGimbalStopRepeats; ++i) {
            sendGimbalRate(0, 0, monotonicNs());
        }
    }
    // Give the gimbal manager back, so the pilot or a GCS is not left without it. Whatever the
    // last status said (it may be seconds old): -3 only releases if we hold it, and it is
    // repeated because nothing will retry it after this.
    if (link_.isOpen() && viaManager) {
        for (int i = 0; i < kGimbalStopRepeats; ++i) {
            link_.send(orus::gimbalManagerReleaseControl(model_.targets()));
        }
    }
    {
        std::lock_guard lock(webMutex_);
        webJobs_.clear();
    }
    webStopping_.store(true);
    webWake_.notify_all();
    if (webThread_.joinable()) {
        webThread_.join(); // a request in flight gives up within 100 ms, or its connect within 1.5 s
    }
    media_.stop();
    // Network thread first, so a late stream announcement cannot restart video.
    running_.store(false, std::memory_order_release);
    if (networkThread_.joinable()) {
        networkThread_.join();
    }
    stopVideo();
    link_.close();
    telemetrySocket_.close();
    {
        std::lock_guard lock(paramReadMutex_);
        paramReads_.clear(); // a restarted session reads what its own screens ask for
    }
    stopRecording();
    for (const auto& r : commands_.clear()) {
        emitResult(r);
    }
    dropGimbalModeChange();
}

// ----------------------------------------------------------------------------------------------
// Network thread

void Session::networkLoop() {
    configureCurrentThread("imago-mavlink", ThreadRole::Network);
    const TimerResolution timerResolution; // for as long as the session runs
    std::vector<PayloadModel::Notice> notices;
    std::vector<CommandManager::Message> resend;
    std::vector<CommandManager::Result> expired;

    while (running()) {
        // Wake often enough for the gimbal rate period while the gimbal is commanded.
        int timeoutMs = 20;
        {
            std::lock_guard lock(gimbalMutex_);
            if (gimbalPitchDps_ != 0 || gimbalYawDps_ != 0 || gimbalStopRepeats_ > 0 ||
                fineAim_.engaged()) {
                timeoutMs = 5;
            }
        }
        if (headTrack_.mode() != IMAGO_HEAD_TRACK_OFF) {
            timeoutMs = 5; // the control loop runs at every wake-up
        }
        if (config_.wifi_keep_awake) {
            const int64_t untilNs = nextKeepAwakeNs_ - monotonicNs();
            timeoutMs = static_cast<int>(std::clamp<int64_t>(untilNs / kNsPerMs, 1, timeoutMs));
        }
        const int handled =
            linkBroken_ ? -1 : link_.poll(timeoutMs, [this](const mavlink_message_t& msg) {
                handleMessage(msg, monotonicNs());
            });
        if (handled < 0) {
            // The thread used to end here, and the session with it. Everything below keeps
            // running meanwhile: sends fail and commands time out, as with a link that is down.
            recoverLink(monotonicNs(), timeoutMs);
        }
        drainTelemetry();

        const int64_t now = monotonicNs();
        if (now >= nextHeartbeatNs_) {
            link_.send(orus::heartbeat());
            nextHeartbeatNs_ = now + kHeartbeatPeriodNs;
        }
        if (now >= nextStatsRecordNs_) {
            recordStats(now);
            nextStatsRecordNs_ = now + kStatsRecordPeriodNs;
        }
        if (config_.wifi_keep_awake && now >= nextKeepAwakeNs_) {
            link_.sendKeepAwake(
                keepAwakeTarget(payloadIp_.empty(), link_.peer(),
                                keepAwakeVideoHost_.load(std::memory_order_relaxed),
                                config_.wifi_keep_awake_port));
            // Keeps the period despite late wake-ups, without catching up a backlog.
            nextKeepAwakeNs_ = std::max(nextKeepAwakeNs_ + kKeepAwakePeriodNs, now);
        }

        notices.clear();
        model_.tick(now, notices);
        for (const auto& n : notices) {
            if (n.kind == PayloadModel::Notice::Kind::LinkDown) {
                onLinkDown();
            }
        }

        resend.clear();
        expired.clear();
        commands_.tick(now, resend, expired);
        for (const auto& m : resend) {
            std::visit([this](const auto& msg) { link_.send(msg); }, m);
        }
        for (const auto& r : expired) {
            emitResult(r);
        }

        serviceHeadTracking(now);
        serviceGimbalMode(now);
        serviceGimbalRate(now);
        serviceZoomTarget(now);
        watchZoom(now);
        watchTracking(now);
        watchDetection(now);
        if (model_.linkUp()) {
            serviceParamReads(now);
            periodicRequests(now);
        }
    }
}

// A Herelink forwards the aircraft's MAVLink to UDP 14550 of its clients; a session that talks
// to the Orus L's own address hears none of it on its link, so the Quest's map had no aircraft
// and a .tlog no flight (reported 2026-11-17). This socket listens for that stream and never
// sends: the payload is commanded over the link alone.
void Session::openTelemetryPort() {
    telemetrySocket_.close();
    std::memset(&telemetryStatus_, 0, sizeof(telemetryStatus_));
    telemetryMessages_.store(0, std::memory_order_relaxed);
    const uint16_t port = config_.telemetry_port;
    // In listen mode the link is that stream already.
    if (port == 0 || !remote_.valid()) {
        return;
    }
    std::string error;
    if (port == localPort_) {
        // Both sockets would bind, and each datagram would reach only one of them.
        error = "the MAVLink link uses that port";
    } else if (telemetrySocket_.open(port, 256 * 1024, net::TrafficClass::BestEffort, &error)) {
        return;
    }
    emit(IMAGO_EVENT_TELEMETRY_UNAVAILABLE, 0, port, IMAGO_ERR_SOCKET, error.c_str());
}

// Not a hot path: read between two waits on the link, a bounded number of datagrams at a time.
void Session::drainTelemetry() {
    if (!telemetrySocket_.isOpen()) {
        return;
    }
    uint8_t datagram[2048];
    for (int k = 0; k < kTelemetryDatagramsPerWake; ++k) {
        const long size = telemetrySocket_.receive(datagram, sizeof(datagram), nullptr);
        if (size == 0) {
            return; // nothing pending
        }
        const int64_t nowNs = monotonicNs();
        if (size < 0) {
            // As with the link's socket (recoverLink): a new one, at most this often.
            if (nowNs >= nextTelemetryReopenNs_) {
                nextTelemetryReopenNs_ = nowNs + kReopenLongestWaitNs;
                openTelemetryPort();
            }
            return;
        }
        for (long i = 0; i < size; ++i) {
            mavlink_message_t message;
            mavlink_status_t status;
            const uint8_t result = mavlink_frame_char_buffer(&telemetryBuffer_, &telemetryStatus_,
                                                             datagram[i], &message, &status);
            if (result == MAVLINK_FRAMING_OK && message.sysid <= 255) {
                handleForwarded(message, nowNs);
            }
        }
    }
}

void Session::handleForwarded(const mavlink_message_t& msg, int64_t nowNs) {
    // The stream repeats what the payload says on its own link (the autopilot relays it) and
    // may carry what this session sent: taken a second time, acknowledgements would settle
    // twice and a recording would hold every payload message double.
    if (model_.isPayloadSender(msg) ||
        (msg.sysid == config_.system_id && msg.compid == config_.component_id)) {
        return;
    }
    telemetryMessages_.fetch_add(1, std::memory_order_relaxed);
    model_.handleForwardedTelemetry(msg, nowNs);
    // A detailed recording keeps the aircraft's side too; a compact one is the payload's alone.
    if (compactRecording_.load()) {
        return;
    }
    std::shared_ptr<TlogWriter> recorder;
    {
        std::lock_guard lock(recordingMutex_);
        recorder = recorder_;
    }
    if (recorder) {
        uint8_t packet[MAVLINK_MAX_PACKET_LEN];
        recorder->record(packet, mavlink_msg_to_send_buffer(packet, &msg));
    }
}

void Session::handleMessage(const mavlink_message_t& msg, int64_t nowNs) {
    switch (msg.msgid) {
    case MAVLINK_MSG_ID_COMMAND_ACK: {
        mavlink_command_ack_t ack;
        mavlink_msg_command_ack_decode(&msg, &ack);
        // Only the payload's and the autopilot's (gimbal manager) acknowledgements addressed
        // to us. 0 means unset or broadcast.
        // The autopilot's only for the gimbal manager's control command, so it cannot settle
        // a payload command that shares an id.
        const auto targets = model_.targets();
        const bool fromAutopilot =
            msg.sysid == targets.autopilotSystem && msg.compid == targets.autopilotComponent &&
            ack.command == MAV_CMD_DO_GIMBAL_MANAGER_CONFIGURE &&
            gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_MANAGER;
        if (!model_.isPayloadSender(msg) && !fromAutopilot) {
            break;
        }
        if ((ack.target_system != 0 && ack.target_system != config_.system_id) ||
            (ack.target_component != 0 && ack.target_component != config_.component_id)) {
            // Someone else commands the payload (the autopilot, a GCS): worth knowing when the
            // camera does things nobody here asked for.
            const std::string from = std::to_string(ack.target_system) + "/" +
                                     std::to_string(ack.target_component);
            if (!fromAutopilot) {
                emit(IMAGO_EVENT_FOREIGN_COMMAND, 0, ack.command, ack.result, from.c_str());
            }
            break;
        }
        if (auto r = commands_.onCommandAck(ack, nowNs)) {
            emitResult(*r);
        }
        break;
    }
    case MAVLINK_MSG_ID_PARAM_EXT_ACK: {
        mavlink_param_ext_ack_t ack;
        mavlink_msg_param_ext_ack_decode(&msg, &ack);
        if (!model_.isPayloadSender(msg)) {
            break;
        }
        if (auto r = commands_.onParamExtAck(ack, nowNs)) {
            emitResult(*r);
        }
        if (ack.param_result == PARAM_ACK_ACCEPTED) {
            // Read it back rather than trust the ack's value field, which the Orus L may not
            // fill (unverified); the answer comes as PARAM_EXT_VALUE. Not the zoom levels a
            // dragged slider streams: the lens reports where it is anyway.
            const std::string_view id(ack.param_id, strnlen(ack.param_id, sizeof(ack.param_id)));
            if (id != orus::zoomLevelParam(IMAGO_ZOOM_MODE_COMBINED) &&
                id != orus::zoomLevelParam(IMAGO_ZOOM_MODE_SUPER_RESOLUTION)) {
                readCameraParam(id);
            }
        }
        break;
    }
    case MAVLINK_MSG_ID_PARAM_EXT_VALUE: {
        mavlink_param_ext_value_t value;
        mavlink_msg_param_ext_value_decode(&msg, &value);
        if (model_.isPayloadSender(msg)) {
            emitCameraParam(value.param_id, value.param_value);
        }
        break;
    }
    default:
        break;
    }

    std::vector<PayloadModel::Notice> notices;
    model_.handle(msg, nowNs, notices);
    if (msg.msgid == MAVLINK_MSG_ID_GIMBAL_DEVICE_ATTITUDE_STATUS && model_.isPayloadSender(msg)) {
        serviceGimbalMode(nowNs);
    }
    for (const auto& n : notices) {
        switch (n.kind) {
        case PayloadModel::Notice::Kind::LinkUp:
            onLinkUp(nowNs);
            break;
        case PayloadModel::Notice::Kind::LinkDown:
            onLinkDown();
            break;
        case PayloadModel::Notice::Kind::StreamUri:
            onStreamUri(n.text, n.code);
            break;
        case PayloadModel::Notice::Kind::StatusText:
            emit(IMAGO_EVENT_STATUS_TEXT, 0, n.code, 0, n.text.c_str());
            break;
        }
    }
}

void Session::onLinkUp(int64_t nowNs) {
    emit(IMAGO_EVENT_LINK_UP, 0, 0, 0, nullptr);
    // The lens may have moved while the link was down: judge zoom moves from the first level
    // the payload reports now (the model forgets the old one on link down).
    zoomRefLevel_ = 0;
    const auto t = model_.targets();
    link_.send(orus::requestComponentInformation(t));
    link_.send(orus::requestStorageInformation(t));
    link_.send(orus::requestCaptureStatus(t));
    link_.send(orus::requestFieldOfView(t, 0));
    sendDataIntervals();
    nextIntervalsNs_ = nowNs + kIntervalsPeriodNs;
    nextStreamInfoNs_ = nowNs; // ask for the video URL right away
    nextStatusNs_ = nowNs + kStatusPeriodNs;
    nextZoomModeNs_ = nowNs;
    nextGimbalPageNs_ = nowNs;
}

void Session::recoverLink(int64_t nowNs, int waitMs) {
    if (!linkBroken_) {
        // iOS takes the sockets of an app it suspended, and an interface can go away under
        // the app. The model is told too, so the heartbeat that answers the new socket is a
        // link up like any other and the state never shows a link that is not there.
        linkBroken_ = true;
        const bool again = reopenedAtNs_ != 0 && nowNs - reopenedAtNs_ < kReopenSettledNs;
        const bool wasUp = model_.dropLink();
        if (again) {
            nextReopenNs_ = nowNs + reopenWaitNs_;
            reopenWaitNs_ = std::min(reopenWaitNs_ * 2, kReopenLongestWaitNs);
        } else {
            nextReopenNs_ = nowNs; // the first try at once
            reopenWaitNs_ = kReopenFirstWaitNs;
        }
        // One notice for the whole episode, unless the link did come up in between.
        if (!again || wasUp) {
            onLinkDown(IMAGO_ERR_SOCKET, "MAVLink socket error");
        }
    }
    if (nowNs >= nextReopenNs_) {
        std::string error;
        if (link_.reopen(&error)) {
            linkBroken_ = false;
            reopenedAtNs_ = nowNs;
            nextHeartbeatNs_ = nowNs; // the payload answers the sender of the last heartbeat
            return;
        }
        nextReopenNs_ = nowNs + reopenWaitNs_;
        reopenWaitNs_ = std::min(reopenWaitNs_ * 2, kReopenLongestWaitNs);
    }
    // No socket to wait on: keep the loop's pace instead of spinning.
    std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
}

void Session::onLinkDown(int32_t error, const char* text) {
    clearTrackingExpectation(); // the tracker's state is unknown from here on
    forgetDetectionWatch();
    emit(IMAGO_EVENT_LINK_DOWN, 0, 0, error, text);
    for (const auto& r : commands_.clear()) {
        emitResult(r);
    }
    dropGimbalModeChange();
}

void Session::sendDataIntervals() {
    const auto t = model_.targets();
    for (const auto& rate : kDataRates) {
        link_.send(orus::setDataInterval(t, static_cast<uint32_t>(rate.index), rate.intervalMs));
    }
    link_.send(orus::setDataInterval(t, MAVLINK_MSG_ID_V2_EXTENSION, kDetectionIntervalMs));
}

void Session::periodicRequests(int64_t nowNs) {
    const auto t = model_.targets();
    if (rtspUrl_.empty() && !model_.hasStreamUri() && nowNs >= nextStreamInfoNs_) {
        link_.send(orus::requestVideoStreamInformation(t));
        nextStreamInfoNs_ = nowNs + kStreamInfoPeriodNs;
    }
    if (nowNs >= nextStatusNs_) {
        link_.send(orus::requestCaptureStatus(t));
        link_.send(orus::requestStorageInformation(t));
        if (gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_MANAGER) {
            // Who holds the gimbal, twice a second. Repeated: the autopilot may come up later.
            link_.send(orus::requestGimbalManagerStatus(t, kManagerStatusPeriodMs));
        }
        nextStatusNs_ = nowNs + kStatusPeriodNs;
    }
    if (nowNs >= nextIntervalsNs_) {
        sendDataIntervals();
        nextIntervalsNs_ = nowNs + kIntervalsPeriodNs;
    }
    if (nowNs >= nextZoomModeNs_) {
        link_.send(orus::requestCameraParam(t, orus::param::kZoomMode));
        link_.send(orus::requestCameraParam(t, orus::param::kControlFlags));
        if (!model_.hasIsothermThreshold()) {
            link_.send(orus::requestCameraParam(t, orus::param::kIsothermThreshold));
        }
        nextZoomModeNs_ = nowNs + (model_.zoomModeKnown() ? kZoomModePeriodNs : kZoomModeRetryNs);
    }
    if (nowNs >= nextGimbalPageNs_) {
        // Auto Speed lives only on the web page, and someone may change it in a browser.
        WebJob job{WebJob::Kind::ReadGimbal};
        job.silent = true;
        queueWeb(job);
        nextGimbalPageNs_ = nowNs + kGimbalPagePeriodNs;
    }
}

// ----------------------------------------------------------------------------------------------
// Events

void Session::emit(imago_event_type type, uint32_t requestId, uint32_t code, int32_t result,
                   const char* text) {
    if (onEvent_ == nullptr) {
        return;
    }
    imago_event event{type, requestId, code, result, text};
    onEvent_(&event, user_);
}

void Session::emitResult(const CommandManager::Result& r) {
    // A gimbal mode is settled by the gimbal's status, not by an answer: it says nothing about
    // the link.
    const bool slowParam = r.isParam && r.paramId == orus::param::kGimbalMode;
    // One cancelled here got no answer to time.
    if (r.result != IMAGO_RESULT_TIMEOUT && r.result != IMAGO_RESULT_CANCELLED && !slowParam) {
        std::lock_guard lock(metricsMutex_);
        rttLastMs_ = r.roundTripMs;
        rttAvgMs_ = rttAvgMs_ == 0 ? r.roundTripMs : rttAvgMs_ * 0.8f + r.roundTripMs * 0.2f;
        commands_.setRoundTrip(static_cast<int64_t>(rttAvgMs_ * 1e6f));
    }
    if (r.isParam) {
        if (r.paramId == orus::param::kTrackerFunction && r.result != IMAGO_RESULT_TIMEOUT) {
            forgetDetectionWatch(); // answered, whatever it said
        }
        emit(IMAGO_EVENT_PARAM_RESULT, r.requestId, 0, r.result, r.paramId.c_str());
    } else {
        {
            std::lock_guard lock(trackingMutex_);
            if (tracking_.pending && r.requestId == tracking_.requestId) {
                // Rejected or unanswered: that result is the news; only an accepted command
                // the tracker then ignores is worth a second event. The clock starts at the
                // acceptance, so a retried command gets its full time.
                tracking_.accepted = r.result == IMAGO_RESULT_ACCEPTED;
                tracking_.pending = tracking_.accepted;
                tracking_.acceptedNs = monotonicNs();
            }
            if (internalStops_.erase(r.requestId) > 0) {
                return; // the app never asked for it; the target sent with it has its own result
            }
        }
        emit(IMAGO_EVENT_COMMAND_RESULT, r.requestId, r.command, r.result, nullptr);
    }
}

// What the app measures (video, latencies, link) is not on the wire, so a recording gets it
// once a second as NAMED_VALUE_FLOAT from this component: one file holds everything, and
// any MAVLink tool plots it. Never sent.
void Session::recordStats(int64_t nowNs) {
    std::shared_ptr<TlogWriter> recorder;
    {
        std::lock_guard lock(recordingMutex_);
        recorder = recorder_;
    }
    if (!recorder || compactRecording_.load()) {
        return;
    }
    imago_state st;
    getState(st);
    const auto ms = static_cast<uint32_t>(nowNs / kNsPerMs);
    const struct {
        char name[11]; // the message copies 10 bytes: shorter names are zero padded here
        float value;
    } values[] = {
        {"vid_kbps", st.video_bitrate_kbps},
        {"vid_fps", st.video_fps},
        {"vid_gap95", st.video_frame_gap_p95_ms},
        {"vid_gapmax", st.video_frame_gap_max_ms},
        {"vid_lag_ms", st.video_lag_ms},
        {"vid_jitter", st.video_jitter_ms},
        {"vid_lost", static_cast<float>(st.video_packets_lost)},
        {"vid_late", static_cast<float>(st.video_packets_late)},
        {"vid_bad", static_cast<float>(st.video_frames_corrupt)},
        {"vid_buf_ms", st.video_buffer_delay_ms},
        {"vid_key_ms", st.video_keyframe_interval_ms},
        {"vid_decode", st.latency_decode_ms},
        {"vid_shown", st.latency_present_ms},
        {"cmd_rtt_ms", st.command_rtt_ms_avg},
        {"mav_gaps", static_cast<float>(st.mavlink_rx_dropped)},
        {"gb_pan_deg", st.gimbal_pan_valid ? st.gimbal_pan_deg : NAN},
    };
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN];
    for (const auto& v : values) {
        mavlink_message_t message;
        // Its own sequence counter: the sent stream's must not show gaps for these.
        mavlink_msg_named_value_float_pack_status(config_.system_id, config_.component_id,
                                                  &statsStatus_, &message, ms, v.name, v.value);
        const uint16_t length = mavlink_msg_to_send_buffer(buffer, &message);
        recorder->record(buffer, length);
    }
}

// Called before the command goes out (sendTracked's hook), so its answer cannot overtake it
// and the "before" snapshot predates it.
void Session::expectTracking(bool stop, uint32_t requestId, float x, float y) {
    TrackingExpectation e;
    e.pending = true;
    e.stop = stop;
    e.requestId = requestId;
    e.x = x;
    e.y = y;
    e.stateBefore = model_.trackingState();
    const int64_t now = monotonicNs();
    e.boxBefore = model_.trackingBoxCentre(now, e.boxXBefore, e.boxYBefore);
    imago_state st;
    model_.snapshot(now, st);
    e.gimbalBefore = st.gimbal_yaw_valid;
    e.pitchBefore = st.gimbal_pitch_deg;
    e.yawBefore = st.gimbal_yaw_deg;
    std::lock_guard lock(trackingMutex_);
    tracking_ = e;
}

void Session::clearTrackingExpectation() {
    std::lock_guard lock(trackingMutex_);
    tracking_.pending = false;
}

void Session::watchTracking(int64_t nowNs) {
    TrackingExpectation e;
    {
        std::lock_guard lock(trackingMutex_);
        if (!tracking_.pending || !tracking_.accepted ||
            nowNs - tracking_.acceptedNs < kTrackingApplyNs) {
            return; // nothing, not answered yet (its timeout reports that), or still early
        }
        e = tracking_;
        tracking_.pending = false;
    }
    if (!model_.linkUp()) {
        return;
    }
    const int32_t state = model_.trackingState();
    bool followed = false;
    if (e.stop) {
        followed = state != IMAGO_TRACKING_TRACKED;
    } else if (state == IMAGO_TRACKING_TRACKED) {
        // A tracker that just started obeyed. One that was already tracking obeyed when its box
        // sits near the point asked for, or when the gimbal turned: with a point far from the
        // centre the gimbal brings the new target in, so 1.5 s on the box is already on its way
        // to the centre, which is where the old target sat (field report 2026-10-16: every far
        // point raised the warning).
        float x = 0, y = 0;
        const bool box = model_.trackingBoxCentre(nowNs, x, y);
        imago_state st;
        model_.snapshot(nowNs, st);
        const bool turned = e.gimbalBefore && st.gimbal_yaw_valid &&
                            (std::fabs(st.gimbal_pitch_deg - e.pitchBefore) >= kTrackingSlewDeg ||
                             std::fabs(std::remainder(st.gimbal_yaw_deg - e.yawBefore, 360.0f)) >=
                                 kTrackingSlewDeg);
        followed = e.stateBefore != IMAGO_TRACKING_TRACKED || turned ||
                   (box && std::fabs(x - e.x) <= kTrackingPointSlack &&
                    std::fabs(y - e.y) <= kTrackingPointSlack);
    }
    if (!followed) {
        emit(IMAGO_EVENT_TRACKING_IGNORED, e.requestId, static_cast<uint32_t>(state), 0,
             e.stop ? "stop" : "track");
    }
}

void Session::forgetDetectionWatch() {
    std::lock_guard lock(trackingMutex_);
    detection_.pending = false;
}

// TRACK_MODE is sent once, and through Herelink + PX4 its acknowledgement does not come back, so
// a lost one left the AI button on and the camera without detection. The payload's detection
// packets tell: they run while AI is on. Without that sign it is asked again, except when it
// would cost a target: the tracker restarts on every TRACK_MODE.
void Session::watchDetection(int64_t nowNs) {
    const int64_t lastPacketNs = model_.lastDetectionNs();
    const bool following = model_.trackingState() == IMAGO_TRACKING_TRACKED;
    bool enabled = false;
    {
        std::lock_guard lock(trackingMutex_);
        if (!detection_.pending || nowNs - detection_.sentNs < kDetectionApplyNs) {
            return;
        }
        enabled = detection_.enabled;
        const bool applied = enabled ? lastPacketNs > detection_.sentNs
                                     : nowNs - lastPacketNs > kDetectionSilenceNs;
        if (applied || following || detection_.resends >= kDetectionResends) {
            detection_.pending = false;
            return;
        }
        ++detection_.resends;
        detection_.sentNs = nowNs;
    }
    link_.send(orus::setCameraParam(model_.targets(), orus::param::kTrackerFunction,
                                    enabled ? IMAGO_TRACKER_OBJECT_DETECTION
                                            : IMAGO_TRACKER_OBJECT_TRACKING));
}

// ----------------------------------------------------------------------------------------------
// Video

void Session::ensureVideoReceiver() {
    if (video_) {
        return;
    }
    video_ = std::make_unique<VideoReceiver>(
        config_.rtsp_transport, config_.nal_format,
        [this](const imago_video_frame& frame) {
            if (onFrame_ != nullptr) {
                onFrame_(&frame, user_);
            }
        },
        [this](imago_event_type type, const std::string& text, uint32_t code) {
            emit(type, 0, code, 0, text.c_str());
        },
        VideoReceiver::LagGuard{config_.video_resync_on_lag,
                                static_cast<int64_t>(config_.video_max_lag_ms) * kNsPerMs});
    video_->setSmoothing(static_cast<int64_t>(config_.video_smoothing_ms) * kNsPerMs);
    // A screen that only watches trades delay for a steady picture (flights of 2026-12-01:
    // holds of ~420 ms about twice a second on the Wi-Fi hop); one that steers never does.
    const uint32_t bufferMs = config_.video_buffer_ms != 0 ? config_.video_buffer_ms
                                                           : (config_.view_only ? kViewBufferMs : 0);
    video_->setBuffer(static_cast<int64_t>(bufferMs) * kNsPerMs);
}

int Session::startVideo(const char* url) {
    if (!running()) {
        return IMAGO_ERR_STATE;
    }
    std::lock_guard lock(videoMutex_);
    std::string target = url != nullptr && url[0] != '\0' ? std::string(url) : rtspUrl_;
    if (target.empty()) {
        target = announcedUrl_;
    }
    const auto parsed = RtspUrl::parse(target);
    if (target.empty() || !parsed) {
        return IMAGO_ERR_INVALID_ARG;
    }
    // Kept after the video stops too: the host stays the nearest hop known. A name is not
    // resolved for this (0).
    const auto host = net::Endpoint::parse(parsed->host, parsed->port);
    keepAwakeVideoHost_.store(host ? host->address : 0, std::memory_order_relaxed);
    ensureVideoReceiver();
    video_->start(target);
    return 0;
}

void Session::stopVideo() {
    std::unique_ptr<VideoReceiver> receiver;
    {
        std::lock_guard lock(videoMutex_);
        receiver = std::move(video_);
    }
    if (receiver) {
        receiver->stop(); // joins the video thread outside the lock
    }
}

void Session::onStreamUri(const std::string& uri, uint32_t streamId) {
    emit(IMAGO_EVENT_STREAM_URI, 0, streamId, 0, uri.c_str());
    std::string url = uri;
    if (config_.rtsp_use_payload_host && !payloadIp_.empty()) {
        if (auto parsed = RtspUrl::parse(uri)) {
            url = parsed->withHost(payloadIp_).toString();
        }
    }
    bool start = false;
    {
        std::lock_guard lock(videoMutex_);
        if (announcedUrl_.empty()) {
            announcedUrl_ = url;
            start = config_.auto_start_video && rtspUrl_.empty() && !video_;
        }
    }
    if (start) {
        startVideo(nullptr);
    }
}

void Session::reportPresented(int64_t receiveNs, int64_t decodedNs, int64_t presentedNs) {
    std::lock_guard lock(metricsMutex_);
    const int64_t now = monotonicNs();
    if (decodedNs > receiveNs) {
        decodeMs_.add(now, static_cast<float>(decodedNs - receiveNs) / 1e6f);
    }
    if (presentedNs > receiveNs) {
        presentMs_.add(now, static_cast<float>(presentedNs - receiveNs) / 1e6f);
    }
}

// ----------------------------------------------------------------------------------------------
// State

void Session::getState(imago_state& out) {
    std::memset(&out, 0, sizeof(out));
    const int64_t now = monotonicNs();
    model_.snapshot(now, out);
    if (out.gimbal_control == IMAGO_GIMBAL_CONTROL_OTHER &&
        out.gimbal_control_system == config_.system_id &&
        out.gimbal_control_component == config_.component_id) {
        out.gimbal_control = IMAGO_GIMBAL_CONTROL_THIS_APP;
    }
    out.mavlink_rx_messages = link_.messagesReceived();
    out.mavlink_tx_messages = link_.messagesSent();
    out.mavlink_rx_dropped = link_.messagesDropped();
    out.mavlink_telemetry_messages = telemetryMessages_.load(std::memory_order_relaxed);
    out.commands_pending = static_cast<uint32_t>(commands_.pending());
    {
        const HeadTracking::Status h = headTrack_.status(now);
        out.head_track_mode = h.mode;
        out.head_track_pose_fresh = h.poseFresh;
        out.head_track_following = h.following;
        out.head_track_held_by_tracker = h.heldByTracker;
        out.head_track_target_pitch_deg = h.targetPitchDeg;
        out.head_track_target_yaw_deg = h.targetYawDeg;
        out.head_track_error_deg = h.errorDeg;
        out.head_track_fault = h.fault;
        out.head_track_pitch_inverted = h.pitchInverted;
        out.head_track_yaw_inverted = h.yawInverted;
        out.head_track_scale = h.scale;
        out.head_track_held = h.held;
    }
    const auto peer = link_.peer();
    if (peer.valid()) {
        text::copyTo(out.mavlink_peer, peer.toString());
    }
    {
        std::lock_guard lock(metricsMutex_);
        out.command_rtt_ms_last = rttLastMs_;
        out.command_rtt_ms_avg = rttAvgMs_;
        out.latency_decode_ms = decodeMs_.percentile(now, kLatencyWindowNs, 0.95f);
        out.latency_present_ms = presentMs_.percentile(now, kLatencyWindowNs, 0.95f);
    }
    {
        std::lock_guard lock(webMutex_);
        out.gimbal_auto_speed = webAutoSpeed_;
    }
    std::lock_guard lock(videoMutex_);
    if (video_) {
        video_->snapshot(now, out);
    }
}

// ----------------------------------------------------------------------------------------------
// Commands

uint32_t Session::sendTracked(CommandManager::Message message, int retries,
                              const std::function<void(uint32_t)>& registered, int64_t minWaitNs) {
    if (!running()) {
        return 0;
    }
    const uint32_t id = commands_.add(message, monotonicNs(), retries, minWaitNs);
    if (registered) {
        registered(id);
    }
    std::visit([this](const auto& msg) { link_.send(msg); }, message);
    return id;
}

void Session::sendGimbalRate(float pitchDps, float yawDps, int64_t nowNs) {
    if (pitchDps != 0 || yawDps != 0) {
        fineAim_.rateSent(nowNs, pitchDps, yawDps); // the gimbal may coast after it
    }
    // Streamed, not tracked: the next command supersedes a lost one.
    switch (gimbalProtocol_.load(std::memory_order_relaxed)) {
    case IMAGO_GIMBAL_PROTOCOL_V1:
        link_.send(orus::mountControl(model_.targets(), pitchDps, yawDps, true));
        break;
    case IMAGO_GIMBAL_PROTOCOL_MANAGER:
        link_.send(orus::gimbalManagerRate(model_.targets(), setpointFlags(), pitchDps, yawDps));
        break;
    default:
        link_.send(orus::gimbalRate(model_.targets(), setpointFlags(), pitchDps, yawDps));
        break;
    }
    gimbalLastSentNs_ = nowNs;
}

void Session::setGimbalProtocol(imago_gimbal_protocol protocol) {
    if (protocol != IMAGO_GIMBAL_PROTOCOL_V1 && protocol != IMAGO_GIMBAL_PROTOCOL_V2 &&
        protocol != IMAGO_GIMBAL_PROTOCOL_MANAGER) {
        return;
    }
    std::lock_guard lock(gimbalMutex_);
    const int old = gimbalProtocol_.exchange(protocol, std::memory_order_relaxed);
    if (old == protocol) {
        return;
    }
    fineAim_.cancel();
    gimbalFine_ = false;
    if (old == IMAGO_GIMBAL_PROTOCOL_MANAGER && running()) {
        sendManagerStop();
    }
}

void Session::setGimbalFineAim(float floorDps) {
    std::lock_guard lock(gimbalMutex_);
    fineAim_.setFloor(floorDps);
}

void Session::setGimbalRate(float pitchDps, float yawDps) {
    if (!running()) {
        return;
    }
    if (headTrack_.mode() != IMAGO_HEAD_TRACK_OFF) {
        // A joystick while the head drives the gimbal trims the head-to-gimbal offset instead
        // of fighting the loop.
        headTrack_.setTrim(pitchDps, yawDps);
        return;
    }
    applyGimbalRate(pitchDps, yawDps, true);
}

void Session::applyGimbalRate(float pitchDps, float yawDps, bool joystick) {
    pitchDps = std::isfinite(pitchDps) ? std::clamp(pitchDps, -kMaxGimbalRateDps, kMaxGimbalRateDps) : 0;
    yawDps = std::isfinite(yawDps) ? std::clamp(yawDps, -kMaxGimbalRateDps, kMaxGimbalRateDps) : 0;
    const int64_t now = monotonicNs();
    std::lock_guard lock(gimbalMutex_);
    // Fine aim: the network thread turns the stored rate into angles at its next wake-up
    // (5 ms at most), so this thread never waits on the model. DO_MOUNT_CONTROL angles are
    // refused by the Orus L (2026-10-27), so protocol V1 stays on rates.
    const bool angles = gimbalProtocol_.load(std::memory_order_relaxed) != IMAGO_GIMBAL_PROTOCOL_V1;
    gimbalFine_ = joystick && angles && fineAim_.takes(pitchDps, yawDps);
    bool wasMoving = gimbalPitchDps_ != 0 || gimbalYawDps_ != 0;
    const bool moving = pitchDps != 0 || yawDps != 0;
    gimbalPitchDps_ = pitchDps;
    gimbalYawDps_ = yawDps;
    if (gimbalFine_) {
        gimbalStopRepeats_ = 0; // an angle replaces a rate in progress
        return;
    }
    if (fineAim_.engaged()) {
        if (!moving) {
            return; // the network thread holds the last angle instead of sending a stop
        }
        fineAim_.cancel(); // past the floor: rates again, starting now
        wasMoving = false;
    }
    if (!moving) {
        if (wasMoving) {
            // Stop now on the caller's thread, then repeat from the network thread.
            sendGimbalRate(0, 0, now);
            gimbalStopRepeats_ = kGimbalStopRepeats - 1;
        }
        return;
    }
    gimbalStopRepeats_ = 0;
    // Start immediately; while moving, send at most twice per period from here.
    if (!wasMoving || now - gimbalLastSentNs_ >= gimbalPeriodNs_ / 2) {
        sendGimbalRate(pitchDps, yawDps, now);
    }
}

void Session::holdGimbalRate(float pitchDps, float yawDps) {
    pitchDps = std::isfinite(pitchDps) ? std::clamp(pitchDps, -kMaxGimbalRateDps, kMaxGimbalRateDps) : 0;
    yawDps = std::isfinite(yawDps) ? std::clamp(yawDps, -kMaxGimbalRateDps, kMaxGimbalRateDps) : 0;
    std::lock_guard lock(gimbalMutex_);
    fineAim_.cancel(); // the head's rates take over from a joystick angle still being held
    gimbalFine_ = false;
    gimbalPitchDps_ = pitchDps;
    gimbalYawDps_ = yawDps;
    gimbalStopRepeats_ = 0;
}

bool Session::serviceFineAim(int64_t nowNs) {
    const int protocol = gimbalProtocol_.load(std::memory_order_relaxed);
    if (protocol == IMAGO_GIMBAL_PROTOCOL_V1) {
        fineAim_.cancel();
        gimbalFine_ = false;
        return false;
    }
    if (!gimbalFine_ && !fineAim_.engaged()) {
        fineFrame_.rebase(); // the next aim starts its frame from the nose again
        return false;
    }
    model_.snapshot(nowNs, fineAimState_);
    // To the nose, or fixed over the ground while the gimbal is in lock (AimFrame).
    const AimFrame::Out frame = aimFrame(fineFrame_, true, fineAimState_, nowNs);
    FineAim::Attitude gimbal;
    gimbal.valid = fineAimState_.gimbal_valid && frame.yawValid;
    gimbal.pitchDeg = fineAimState_.gimbal_pitch_deg;
    gimbal.yawDeg = frame.yawDeg;
    gimbal.yawOffsetValid = frame.offsetValid;
    gimbal.yawOffsetDeg = frame.offsetDeg;
    const FineAim::Command cmd =
        gimbalFine_ ? fineAim_.update(nowNs, gimbalPitchDps_, gimbalYawDps_, gimbal)
                    : fineAim_.update(nowNs, 0, 0, gimbal);
    switch (cmd.kind) {
    case FineAim::Command::Kind::Angle:
        if (protocol == IMAGO_GIMBAL_PROTOCOL_MANAGER) {
            link_.send(orus::gimbalManagerAngle(model_.targets(), setpointFlags(), cmd.pitchDeg,
                                                cmd.yawDeg));
        } else {
            link_.send(orus::gimbalAngle(model_.targets(), setpointFlags(), cmd.pitchDeg,
                                         cmd.yawDeg));
        }
        gimbalLastSentNs_ = nowNs;
        break;
    case FineAim::Command::Kind::Stop:
        sendGimbalRate(0, 0, nowNs);
        break;
    case FineAim::Command::Kind::None:
        break;
    }
    return true;
}

void Session::sendManagerStop() {
    // PX4's gimbal manager keeps resending the last setpoint it got, even after a release: an
    // old angle from fine aim then fought direct commands and the gimbal ran off (2026-11-09).
    // A zero rate as the last word leaves nothing to fight.
    for (int i = 0; i < kGimbalStopRepeats; ++i) {
        link_.send(orus::gimbalManagerRate(model_.targets(), setpointFlags(), 0, 0));
    }
}

void Session::serviceGimbalRate(int64_t nowNs) {
    std::lock_guard lock(gimbalMutex_);
    if (nowNs - gimbalLastSentNs_ < gimbalPeriodNs_) {
        return;
    }
    if (serviceFineAim(nowNs)) {
        return;
    }
    if (gimbalPitchDps_ != 0 || gimbalYawDps_ != 0) {
        sendGimbalRate(gimbalPitchDps_, gimbalYawDps_, nowNs);
    } else if (gimbalStopRepeats_ > 0) {
        sendGimbalRate(0, 0, nowNs);
        --gimbalStopRepeats_;
    }
}

// ----------------------------------------------------------------------------------------------
// Head tracking

AimFrame::Out Session::aimFrame(AimFrame& frame, bool engaged, const imago_state& state, int64_t nowNs) {
    AimFrame::In in;
    in.locked = (model_.gimbalFlags() & GIMBAL_DEVICE_FLAGS_YAW_LOCK) != 0;
    in.engaged = engaged;
    in.yawValid = state.gimbal_yaw_valid;
    in.yawDeg = state.gimbal_yaw_deg;
    in.offsetValid = model_.angleYawOffset(nowNs, in.offsetDeg, &in.absoluteDeg);
    return frame.update(in);
}

void Session::headTrackSetMode(imago_head_track_mode mode) {
    // One step with the control loop's update-and-apply, so a command it had already worked
    // out cannot land after this one: switching off, its stop must be the last word.
    std::lock_guard lock(headApplyMutex_);
    headFrame_.rebase(); // switched on: the frame starts from the nose
    applyHeadCommand(headTrack_.setMode(mode));
}

void Session::headTrackPose(float yawDeg, float pitchDeg, int64_t timeNs) {
    headTrack_.setPose(yawDeg, pitchDeg, timeNs != 0 ? timeNs : monotonicNs());
}

void Session::applyHeadCommand(const HeadTracking::Command& cmd) {
    if (!running()) {
        return;
    }
    switch (cmd.kind) {
    case HeadTracking::Command::Kind::Stop: {
        // Always a zero rate, also after angles: it is the last word to a gimbal manager,
        // which keeps resending its last setpoint (2026-11-09).
        std::lock_guard lock(gimbalMutex_);
        fineAim_.cancel();
        gimbalFine_ = false;
        gimbalPitchDps_ = gimbalYawDps_ = 0;
        sendGimbalRate(0, 0, monotonicNs());
        gimbalStopRepeats_ = kGimbalStopRepeats - 1;
        break;
    }
    case HeadTracking::Command::Kind::Rate:
        holdGimbalRate(cmd.pitch, cmd.yaw);
        break;
    case HeadTracking::Command::Kind::Angle: {
        // Streamed like fine aim's angles: the next one supersedes a lost one.
        std::lock_guard lock(gimbalMutex_);
        fineAim_.cancel();
        gimbalFine_ = false;
        gimbalPitchDps_ = gimbalYawDps_ = 0;
        gimbalStopRepeats_ = 0;
        if (gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_MANAGER) {
            link_.send(orus::gimbalManagerAngle(model_.targets(), setpointFlags(), cmd.pitch, cmd.yaw));
        } else {
            link_.send(orus::gimbalAngle(model_.targets(), setpointFlags(), cmd.pitch, cmd.yaw));
        }
        gimbalLastSentNs_ = monotonicNs();
        break;
    }
    case HeadTracking::Command::Kind::None:
        break;
    }
}

void Session::serviceHeadTracking(int64_t nowNs) {
    // One step with headTrackSetMode: a command worked out here and applied after another
    // thread had switched head tracking off came after that thread's zero rate, and was then
    // repeated (a rate) or kept by a gimbal manager (an angle) with nothing left to stop it.
    // Found reading the code after the macOS runner saw an angle follow the stop (2026-11-13).
    // The lock is held for one update and one send.
    std::lock_guard lock(headApplyMutex_);
    if (headTrack_.mode() == IMAGO_HEAD_TRACK_OFF) {
        return;
    }
    model_.snapshot(nowNs, headTrackState_);
    const imago_state& st = headTrackState_;
    HeadTracking::Gimbal gimbal;
    gimbal.valid = st.gimbal_valid;
    gimbal.pitchDeg = st.gimbal_pitch_deg;
    // In lock the head moves the camera about a direction fixed over the ground (where the
    // nose pointed when head tracking was switched on or recentred), so a turning aircraft
    // does not take the picture with it (flight 2026-11-13).
    const AimFrame::Out frame = aimFrame(headFrame_, true, st, nowNs);
    gimbal.yawValid = frame.yawValid;
    gimbal.yawDeg = frame.yawDeg;
    gimbal.yawOffsetValid = frame.offsetValid;
    gimbal.yawOffsetDeg = frame.offsetDeg;
    gimbal.anglesSupported = gimbalProtocol_.load(std::memory_order_relaxed) != IMAGO_GIMBAL_PROTOCOL_V1;
    gimbal.zoom = st.eo_zoom_level > 0 ? st.eo_zoom_level : 1.0f;
    // The payload's tracker steers the gimbal itself while it holds a target.
    const bool trackerActive = st.tracking_mode == IMAGO_TRACKING_ACTIVE ||
                               st.tracking_state == IMAGO_TRACKING_TRACKED;
    applyHeadCommand(headTrack_.update(nowNs, gimbal, trackerActive, gimbalPeriodNs_));
}

uint32_t Session::setGimbalAngle(float pitchDeg, float yawDeg) {
    if (!running()) {
        return 0;
    }
    if (gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_V1) {
        return sendTracked(orus::mountControl(model_.targets(), pitchDeg, yawDeg, false));
    }
    if (gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_MANAGER) {
        return link_.send(orus::gimbalManagerAngle(model_.targets(), setpointFlags(), pitchDeg,
                                                   yawDeg))
                   ? 1u
                   : 0u;
    }
    return link_.send(orus::gimbalAngle(model_.targets(), setpointFlags(), pitchDeg, yawDeg))
               ? 1u
               : 0u;
}

uint32_t Session::takeGimbalControl(bool take) {
    if (!running()) {
        return 0;
    }
    if (!take) {
        std::lock_guard lock(gimbalMutex_);
        fineAim_.cancel();
        gimbalFine_ = false;
        sendManagerStop(); // while still in control, so PX4 takes it
    }
    const auto t = model_.targets();
    return sendTracked(take ? orus::gimbalManagerTakeControl(t, config_.system_id, config_.component_id)
                            : orus::gimbalManagerReleaseControl(t));
}

uint32_t Session::setGimbalMode(imago_gimbal_mode mode) {
    if (mode < IMAGO_GIMBAL_MODE_OFF || mode > IMAGO_GIMBAL_MODE_RESET || !running()) {
        return 0;
    }
    // From payload software v307.54 the mode is in the flags of the gimbal's setpoints and
    // GB_MODE must not be used (Gremsy's command list v2.1.0, 2026-11-09); nothing acknowledges
    // it, the gimbal's status settles it (serviceGimbalMode). A reset is the payload's own: an
    // angle of 0/0 is the identity quaternion, which the Orus L ignores (flight and ground tests
    // 2026-10-27), while its reset centred cleanly from -56 to -87 deg pitch.
    const int64_t now = monotonicNs();
    const uint32_t id = commands_.reserveId();
    uint32_t replaced = 0;
    {
        // From what setpoints carry now: a change still pending is the mode to build on.
        const uint16_t current = setpointFlags();
        std::lock_guard lock(modeMutex_);
        replaced = modeChange_.start(id, mode, orus::gimbalModeFlags(current, mode), now);
    }
    if (replaced != 0) {
        CommandManager::Result r;
        r.requestId = replaced;
        r.isParam = true;
        r.paramId = std::string(orus::param::kGimbalMode);
        r.result = IMAGO_RESULT_TIMEOUT;
        emitResult(r);
    }
    sendModeSetpoint(1, mode == IMAGO_GIMBAL_MODE_RESET);
    return id;
}

uint16_t Session::setpointFlags() const {
    const uint16_t status = model_.gimbalFlags();
    std::optional<uint16_t> held;
    {
        std::lock_guard lock(modeMutex_);
        held = modeChange_.heldModeBits();
    }
    uint16_t mode = 0;
    if (held) {
        mode = *held;
    } else if (model_.hasGimbalStatus()) {
        // Never NEUTRAL: echoed while the gimbal centres, it would reset it again.
        mode = status & (orus::kGimbalModeFlags & ~GIMBAL_DEVICE_FLAGS_NEUTRAL);
    } else {
        // Before the gimbal's first status: the mode the payload manager reports (DEBUG 24).
        imago_state st;
        model_.snapshot(monotonicNs(), st);
        if (st.gimbal_mode >= IMAGO_GIMBAL_MODE_OFF && st.gimbal_mode != IMAGO_GIMBAL_MODE_RESET) {
            mode = orus::gimbalModeFlags(0, st.gimbal_mode);
        }
    }
    return static_cast<uint16_t>((status & ~orus::kGimbalModeFlags) | mode);
}

bool Session::modeThroughManager() const {
    imago_state st;
    model_.snapshot(monotonicNs(), st);
    return gimbalProtocol_.load(std::memory_order_relaxed) == IMAGO_GIMBAL_PROTOCOL_MANAGER &&
           st.gimbal_control_system == config_.system_id &&
           st.gimbal_control_component == config_.component_id;
}

void Session::sendModeSetpoint(int times, bool neutral) {
    const auto t = model_.targets();
    const auto flags = static_cast<uint16_t>(setpointFlags() | (neutral ? GIMBAL_DEVICE_FLAGS_NEUTRAL : 0));
    // Through PX4's gimbal manager while this app holds it: no direct commands then
    // (2026-11-09); PX4 hands lock, follow and neutral on to the gimbal, not mapping (bench
    // 2026-12-22). PX4
    // ignores the setpoints of anyone else, so without its control the mode goes to the gimbal
    // directly, as GB_MODE did (GB_MODE 4 centred it without the manager's control, 2026-10-27).
    const bool manager = modeThroughManager();
    for (int i = 0; i < times; ++i) {
        if (manager) {
            link_.send(orus::gimbalManagerRate(t, flags, 0, 0));
        } else {
            link_.send(orus::gimbalRate(t, flags, 0, 0));
        }
    }
}

void Session::serviceGimbalMode(int64_t nowNs) {
    imago_state st;
    model_.snapshot(nowNs, st);
    const bool known = model_.hasGimbalStatus();
    const uint16_t status = model_.gimbalFlags();
    const bool centred = st.gimbal_valid && st.gimbal_yaw_valid &&
                         std::fabs(st.gimbal_pitch_deg) <= kRecentrePitchDeg &&
                         std::fabs(st.gimbal_yaw_deg) <= kRecentreYawDeg;
    GimbalModeChange::Actions a;
    imago_gimbal_mode mode = IMAGO_GIMBAL_MODE_UNKNOWN;
    {
        std::lock_guard lock(modeMutex_);
        a = modeChange_.update(known, status, centred, nowNs);
        mode = modeChange_.mode();
    }
    if (a.sends > 0) {
        sendModeSetpoint(a.sends);
    }
    if (a.fallback && !modeThroughManager() &&
        model_.gimbalControlFlags() == static_cast<int32_t>(orus::kControlFlagsAutopilot)) {
        // The gimbal takes its mode from the autopilot alone (GB_FW_FLAG 0) and ignored ours
        // (bench 2026-12-22): say so now instead of a timeout, and leave the setting alone,
        // since it decides who commands the gimbal.
        dropGimbalModeChange(PARAM_ACK_FAILED);
        return;
    }
    if (a.fallback) {
        // Software before v307.54 ignores the flags: GB_MODE, once (it answers ~2 s late).
        link_.send(orus::setCameraParam(model_.targets(), orus::param::kGimbalMode,
                                        static_cast<uint32_t>(mode)));
    }
    if (a.doneId != 0) {
        CommandManager::Result r;
        r.requestId = a.doneId;
        r.isParam = true;
        r.paramId = std::string(orus::param::kGimbalMode);
        r.result = a.result;
        emitResult(r);
    }
}

void Session::dropGimbalModeChange(int32_t result) {
    uint32_t id = 0;
    {
        std::lock_guard lock(modeMutex_);
        id = modeChange_.cancel();
    }
    if (id != 0) {
        CommandManager::Result r;
        r.requestId = id;
        r.isParam = true;
        r.paramId = std::string(orus::param::kGimbalMode);
        r.result = result;
        emitResult(r);
    }
}

uint32_t Session::setCameraMode(imago_camera_mode mode) {
    const uint32_t id = sendTracked(orus::commandLong(
        model_.targets().cameraSystem, model_.targets().cameraComponent, MAV_CMD_SET_CAMERA_MODE,
        {0, static_cast<float>(mode), 0, 0, 0, 0, 0}));
    if (id != 0) {
        model_.setCameraMode(mode);
    }
    return id;
}

uint32_t Session::takePhoto() {
    if (model_.cameraMode() != IMAGO_CAMERA_MODE_PHOTO) {
        setCameraMode(IMAGO_CAMERA_MODE_PHOTO);
    }
    // Never resent: a lost ACK must not produce extra photos.
    return sendTracked(orus::takePhoto(model_.targets()), 0);
}

uint32_t Session::setRecording(bool recording) {
    if (recording) {
        if (model_.cameraMode() != IMAGO_CAMERA_MODE_VIDEO) {
            setCameraMode(IMAGO_CAMERA_MODE_VIDEO);
        }
        return sendTracked(orus::startRecording(model_.targets()), 0);
    }
    // Stopping is safe to repeat and must not be lost.
    return sendTracked(orus::stopRecording(model_.targets()));
}

uint32_t Session::zoom(int direction) {
    {
        // A continuous zoom takes over from a dragged level.
        std::lock_guard lock(zoomMutex_);
        zoomTarget_ = 0;
        zoomDirty_ = false;
        zoomRepeat_ = false;
    }
    noteOwnZoom(direction, 0, direction == 0 ? kZoomCoastNs : 0);
    return sendTracked(orus::zoomContinuous(model_.targets(), direction));
}

float Session::zoomRangeMax() const {
    const float max = model_.zoomMax();
    return max > 0 ? max : orus::kZoomCombinedMax;
}

float Session::clampZoom(float level) const { return std::clamp(level, 1.0f, zoomRangeMax()); }

int32_t Session::zoomMode() const {
    // The range tells the mode apart; unknown counts as combined, the camera's default.
    return zoomRangeMax() <= IMAGO_EO_ZOOM_OPTICAL_MAX ? IMAGO_ZOOM_MODE_SUPER_RESOLUTION
                                                       : IMAGO_ZOOM_MODE_COMBINED;
}

float Session::snapZoom(float level) const {
    const auto levels = orus::zoomLevels(zoomMode());
    return levels[orus::nearestZoomIndex(levels, clampZoom(level))];
}

mavlink_param_ext_set_t Session::zoomCommand(float level) const {
    // The camera's own level setting: the range zoom did not land on intermediate levels on a
    // real Orus L (field test 2026-10-14).
    const int32_t mode = zoomMode();
    const auto index = orus::nearestZoomIndex(orus::zoomLevels(mode), level);
    return orus::setCameraParam(model_.targets(), orus::zoomLevelParam(mode),
                                static_cast<uint32_t>(index));
}

std::optional<mavlink_param_ext_set_t> Session::otherZoomCommand(float level) const {
    if (model_.zoomModeKnown()) {
        return std::nullopt;
    }
    // The camera only follows the setting of the mode it is in and stores the other (bench
    // 2026-12-22), so until it says its mode both go out: a mode inferred wrong cannot stop
    // the lens.
    const int32_t other = zoomMode() == IMAGO_ZOOM_MODE_COMBINED ? IMAGO_ZOOM_MODE_SUPER_RESOLUTION
                                                                 : IMAGO_ZOOM_MODE_COMBINED;
    const auto index = orus::nearestZoomIndex(orus::zoomLevels(other), level);
    return orus::setCameraParam(model_.targets(), orus::zoomLevelParam(other),
                                static_cast<uint32_t>(index));
}

void Session::sendZoomLevel(float level) {
    if (const auto other = otherZoomCommand(level)) {
        link_.send(*other);
    }
    link_.send(zoomCommand(level));
}

uint32_t Session::zoomRange(float percent) {
    if (!std::isfinite(percent)) {
        return 0;
    }
    noteOwnZoom(0, 0, kZoomRangeCoastNs); // where it lands is what is being measured
    return sendTracked(orus::zoomRange(model_.targets(), percent));
}

uint32_t Session::zoomTo(float level) {
    if (!std::isfinite(level) || level < 1.0f) {
        return 0;
    }
    level = snapZoom(level);
    noteOwnZoom(0, level, 0);
    if (const auto other = otherZoomCommand(level)) {
        sendTracked(*other);
    }
    return sendTracked(zoomCommand(level));
}

void Session::setZoomTarget(float level) {
    if (!running() || !std::isfinite(level)) {
        return;
    }
    level = snapZoom(level);
    noteOwnZoom(0, level, 0);
    const int64_t now = monotonicNs();
    std::lock_guard lock(zoomMutex_);
    if (level == zoomTarget_) {
        return;
    }
    zoomTarget_ = level;
    zoomRepeat_ = true;
    // Send now on the caller's thread when allowed, so the first move has no added delay.
    if (now - zoomLastSentNs_ >= kZoomTargetPeriodNs) {
        sendZoomLevel(level);
        zoomLastSentNs_ = now;
        zoomDirty_ = false;
    } else {
        zoomDirty_ = true;
    }
}

void Session::serviceZoomTarget(int64_t nowNs) {
    std::lock_guard lock(zoomMutex_);
    if (zoomDirty_) {
        if (nowNs - zoomLastSentNs_ >= kZoomTargetPeriodNs) {
            sendZoomLevel(zoomTarget_);
            zoomLastSentNs_ = nowNs;
            zoomDirty_ = false;
        }
    } else if (zoomRepeat_ && nowNs - zoomLastSentNs_ >= kZoomRepeatDelayNs) {
        // Once more in case the last one was lost: the level is absolute, so a repeat is harmless.
        sendZoomLevel(zoomTarget_);
        zoomLastSentNs_ = nowNs;
        zoomRepeat_ = false;
    }
}

uint32_t Session::focus(int direction) {
    return sendTracked(orus::focusContinuous(model_.targets(), direction));
}

uint32_t Session::autoFocus() { return sendTracked(orus::autoFocus(model_.targets())); }

void Session::noteOwnZoom(int direction, float target, int64_t coastNs) {
    ownZoomDirection_.store(direction, std::memory_order_relaxed);
    ownZoomTarget_.store(target, std::memory_order_relaxed);
    ownZoomGraceUntilNs_.store(coastNs > 0 ? monotonicNs() + coastNs : 0, std::memory_order_relaxed);
    ownZoomSerial_.fetch_add(1, std::memory_order_release);
}

void Session::watchZoom(int64_t nowNs) {
    const float level = model_.zoomLevel();
    if (!(level > 0)) {
        return;
    }
    const uint32_t serial = ownZoomSerial_.load(std::memory_order_acquire);
    const int direction = ownZoomDirection_.load(std::memory_order_relaxed);
    const float target = ownZoomTarget_.load(std::memory_order_relaxed);
    const bool fresh = serial != watchedZoomSerial_ || zoomRefLevel_ <= 0;
    if (serial != watchedZoomSerial_) {
        watchedZoomSerial_ = serial;
        zoomIntentLost_ = false;
    }
    if (fresh || nowNs < ownZoomGraceUntilNs_.load(std::memory_order_relaxed) ||
        nowNs < externalZoomQuietUntilNs_) {
        zoomRefLevel_ = level;
        zoomRefDistance_ = target > 0 ? std::fabs(std::log(level / target)) : 0;
        return;
    }
    const float tolerance = std::log(kExternalZoomRatio);
    bool unexpected = false;
    if (zoomIntentLost_ || (direction == 0 && target <= 0)) {
        // Holding still: any real move is someone else's.
        unexpected = std::fabs(std::log(level / zoomRefLevel_)) > tolerance;
    } else if (direction != 0) {
        // Our continuous zoom: further along is ours, a way back is not.
        if ((direction > 0) == (level > zoomRefLevel_)) {
            zoomRefLevel_ = level;
        } else {
            unexpected = std::fabs(std::log(level / zoomRefLevel_)) > tolerance;
        }
    } else {
        // Heading to our level: closer is ours, a way away from it is not.
        const float distance = std::fabs(std::log(level / target));
        if (distance <= zoomRefDistance_) {
            zoomRefDistance_ = distance;
            zoomRefLevel_ = level;
        } else {
            unexpected = distance > zoomRefDistance_ + tolerance;
        }
    }
    if (!unexpected) {
        return;
    }
    char text[48];
    std::snprintf(text, sizeof(text), "%.1fx -> %.1fx", static_cast<double>(zoomRefLevel_),
                  static_cast<double>(level));
    emit(IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY, 0, static_cast<uint32_t>(std::lround(level * 10)),
         0, text);
    zoomIntentLost_ = true; // our level no longer stands; judge from where it is now
    zoomRefLevel_ = level;
    externalZoomQuietUntilNs_ = nowNs + kExternalZoomQuietNs;
}

int Session::startRecording(const std::string& path) {
    auto recorder = std::make_shared<TlogWriter>();
    if (path.empty() || !recorder->open(path, nullptr)) {
        return IMAGO_ERR_INVALID_ARG;
    }
    std::shared_ptr<TlogWriter> previous;
    {
        std::lock_guard lock(recordingMutex_);
        previous = std::exchange(recorder_, recorder);
        link_.setRecorder(std::move(recorder));
    }
    if (previous) {
        previous->close();
    }
    return 0;
}

void Session::setRecordingDetail(bool compact) {
    compactRecording_.store(compact);
    link_.setRecordingFilter(compact ? compactFilter_ : nullptr);
}

int Session::stopRecording() {
    std::shared_ptr<TlogWriter> recorder;
    {
        std::lock_guard lock(recordingMutex_);
        recorder.swap(recorder_);
        link_.setRecorder(nullptr);
    }
    if (!recorder) {
        return 0;
    }
    recorder->close(); // a send racing with this sees a closed writer and skips it
    return recorder->complete() ? 0 : IMAGO_ERR_SOCKET;
}

int Session::readCameraParam(std::string_view id) {
    if (!running()) {
        return IMAGO_ERR_STATE;
    }
    if (id.empty() || id.size() > 16) {
        return IMAGO_ERR_INVALID_ARG;
    }
    std::lock_guard lock(paramReadMutex_);
    if (std::find(paramReads_.begin(), paramReads_.end(), id) == paramReads_.end()) {
        paramReads_.emplace_back(id);
    }
    return 0;
}

void Session::serviceParamReads(int64_t nowNs) {
    std::string id;
    {
        std::lock_guard lock(paramReadMutex_);
        if (paramReads_.empty() || nowNs < nextParamReadNs_) {
            return;
        }
        id = std::move(paramReads_.front());
        paramReads_.pop_front();
    }
    nextParamReadNs_ = nowNs + kParamReadSpacingNs;
    link_.send(orus::requestCameraParam(model_.targets(), id));
}

void Session::emitCameraParam(const char (&id)[16], const char (&value)[128]) {
    const std::string name(id, strnlen(id, sizeof(id)));
    emit(IMAGO_EVENT_CAMERA_PARAM, 0, orus::paramExtUint(value), 0, name.c_str());
}

uint32_t Session::setCameraParam(std::string_view id, uint32_t value) {
    if (id.empty() || id.size() > 16) {
        return 0;
    }
    if (id == orus::param::kZoomMode) {
        noteOwnZoom(0, 0, kZoomRangeCoastNs); // a new mode can move the lens (300x -> 25x)
    }
    if (id == orus::param::kGimbalMode) {
        // A settings page writing GB_MODE: the mode goes as setpoint flags (software v307.54).
        return value <= IMAGO_GIMBAL_MODE_RESET ? setGimbalMode(static_cast<imago_gimbal_mode>(value)) : 0;
    }
    // Sent once: software v307.54 restarts its tracker on every TRACK_MODE, even the value it
    // has, and through Herelink + PX4 its acknowledgement never came, so each resend dropped
    // the target being followed (flight test 2026-12-21). watchDetection() asks again for one
    // that was lost.
    if (id == orus::param::kTrackerFunction) {
        return sendTracked(orus::setCameraParam(model_.targets(), id, value), 0,
                           [this, value](uint32_t) {
                               std::lock_guard lock(trackingMutex_);
                               detection_ = {true, value == IMAGO_TRACKER_OBJECT_DETECTION,
                                             monotonicNs(), 0};
                           });
    }
    return sendTracked(orus::setCameraParam(model_.targets(), id, value));
}

uint32_t Session::setTrackingMode(imago_tracking_mode mode) {
    if (mode < IMAGO_TRACKING_STOP || mode > IMAGO_TRACKING_EAGLE_EYE) {
        return 0;
    }
    if (mode != IMAGO_TRACKING_STOP) {
        forgetDetectionWatch(); // a TRACK_MODE now would drop the new target
        clearTrackingExpectation(); // a new intent; trackAt() sets its own right after
        dropPendingStop();
        // Sent once: software v307.54 restarts its tracker on every mode it receives, so a
        // resend after a late acknowledgement (or one taken by the point sent with it: both are
        // USER_4) dropped the target (flight test 2026-12-21). A lost one shows as
        // IMAGO_EVENT_TRACKING_IGNORED; a stop is still resent, stopping twice restarts nothing.
        return sendTracked(orus::trackingMode(model_.targets(), mode), 0);
    }
    return sendTracked(orus::trackingMode(model_.targets(), mode), -1, [this](uint32_t id) {
        pendingStopId_.store(id, std::memory_order_relaxed);
        expectTracking(true, id, 0, 0);
    });
}

void Session::dropPendingStop() {
    // An unanswered stop is resent: after a newer target it would stop that one.
    const uint32_t id = pendingStopId_.exchange(0, std::memory_order_relaxed);
    if (id == 0) {
        return;
    }
    if (const auto r = commands_.complete(id, IMAGO_RESULT_CANCELLED, monotonicNs())) {
        emitResult(*r);
    }
}

void Session::sendInternalStop() {
    sendTracked(orus::trackingMode(model_.targets(), IMAGO_TRACKING_STOP), 0, [this](uint32_t id) {
        std::lock_guard lock(trackingMutex_);
        internalStops_.insert(id);
    });
}

uint32_t Session::trackAt(float x, float y, float w, float h) {
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return 0;
    }
    const float px = std::clamp(x, 0.0f, 1.0f) * orus::kFrameWidth;
    const float py = std::clamp(y, 0.0f, 1.0f) * orus::kFrameHeight;
    const float pw = w > 0 ? std::min(w, 1.0f) * orus::kFrameWidth : orus::kDefaultTrackBoxPx;
    const float ph = h > 0 ? std::min(h, 1.0f) * orus::kFrameHeight : orus::kDefaultTrackBoxPx;
    // Software v307.54 (bench 2026-12-22): a mode sent to a tracker that follows a target makes
    // it let go, and points then do nothing until a stop. So a live tracker gets the point
    // alone, and any other a stop first. All once: a late stop would undo the start.
    if (model_.trackingState() == IMAGO_TRACKING_TRACKED) {
        forgetDetectionWatch();
        clearTrackingExpectation();
        dropPendingStop();
    } else {
        sendInternalStop();
        setTrackingMode(IMAGO_TRACKING_ACTIVE);
    }
    const float nx = px / orus::kFrameWidth, ny = py / orus::kFrameHeight;
    // Sent once, like a photo: the point is a place in the picture, and by the time a resend
    // goes out (an acknowledgement lost on the link) the gimbal has turned towards the target,
    // so the same pixel is somewhere else and the tracker restarts off it.
    return sendTracked(orus::trackingPosition(model_.targets(), px, py, pw, ph), 0,
                       [this, nx, ny](uint32_t id) { expectTracking(false, id, nx, ny); });
}

uint32_t Session::pointAt(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return 0;
    }
    // A stop first, as in trackAt(): with a tracker that follows a target, the mode alone made
    // it let go and the gimbal did not move (bench 2026-12-22).
    sendInternalStop();
    setTrackingMode(IMAGO_TRACKING_EAGLE_EYE); // also drops any pending tracking expectation
    // Sent once, as in trackAt(): a resend after the gimbal turned would aim further off.
    return sendTracked(orus::trackingPosition(
                           model_.targets(), std::clamp(x, 0.0f, 1.0f) * orus::kFrameWidth,
                           std::clamp(y, 0.0f, 1.0f) * orus::kFrameHeight,
                           orus::kDefaultTrackBoxPx, orus::kDefaultTrackBoxPx),
                       0);
}

uint32_t Session::irFfc() { return sendTracked(orus::irFfcTrigger(model_.targets())); }

uint32_t Session::setIrFfcMode(bool automatic) {
    return sendTracked(orus::irFfcMode(model_.targets(), automatic));
}

uint32_t Session::setIsotherm(bool enabled, float lowC, float highC) {
    namespace p = orus::param;
    if (!enabled) {
        return setCameraParam(p::kIsothermMode, 0);
    }
    if (!std::isfinite(lowC) || !std::isfinite(highC)) {
        return 0;
    }
    // Whole degrees: the camera takes the thresholds as unsigned integers, in Celsius from 0.
    const auto low = static_cast<uint32_t>(std::lround(std::clamp(lowC, 0.0f, IMAGO_IR_GAIN_LOW_MAX_C)));
    const auto high = static_cast<uint32_t>(std::lround(std::clamp(highC, 0.0f, IMAGO_IR_GAIN_LOW_MAX_C)));
    if (low >= high || !running()) {
        return 0;
    }
    if (model_.hasIsothermThreshold()) {
        // Software v307.54: everything warmer than one threshold, no upper end (2026-12-22).
        if (static_cast<float>(low) > IMAGO_IR_GAIN_HIGH_MAX_C) {
            setCameraParam(p::kIrGain, IMAGO_IR_GAIN_LOW);
        }
        setCameraParam(p::kIsothermThreshold, low);
        return setCameraParam(p::kIsothermMode, 1);
    }
    // Each setting is acknowledged and resent on its own, so none is written twice with
    // different values: a late resend can never undo a later one. Region 1 is never switched
    // off on the way, and the isotherm is turned on last, over a finished band.
    setCameraParam(p::kIsothermUnit, orus::kIsothermUnitCelsius);
    if (static_cast<float>(high) > IMAGO_IR_GAIN_HIGH_MAX_C) {
        setCameraParam(p::kIrGain, IMAGO_IR_GAIN_LOW);
    }
    for (int region = 0; region < orus::kIsothermRegions; ++region) {
        if (region != 1) {
            setCameraParam(orus::isothermParam(region, "CLR_M"), orus::kIsothermColourOff);
        }
    }
    setCameraParam(orus::isothermParam(0, "TMP"), low);
    setCameraParam(orus::isothermParam(1, "TMP"), high);
    setCameraParam(orus::isothermParam(1, "CLR_MN"), orus::kIsothermColourBlack);
    setCameraParam(orus::isothermParam(1, "CLR_MX"), orus::kIsothermColourRed);
    setCameraParam(orus::isothermParam(1, "CLR_M"), orus::kIsothermColourLinear);
    return setCameraParam(p::kIsothermMode, 1);
}

uint32_t Session::streamSetting(uint32_t cameraId, uint32_t setting, uint32_t value) {
    return sendTracked(orus::streamSetting(model_.targets(), cameraId, setting, value));
}

// ----------------------------------------------------------------------------------------------
// Web settings

namespace {

// The page answers in well under a second through Herelink; a restart may never answer.
constexpr int kWebTimeoutMs = 5000;
constexpr int kWebConnectTimeoutMs = 1500;

bool webOk(int status) { return status >= 200 && status < 400; }

} // namespace

uint32_t Session::queueWeb(WebJob job) {
    if (!running() || webHost_.empty()) {
        return 0;
    }
    job.id = commands_.reserveId();
    {
        std::lock_guard lock(webMutex_);
        webJobs_.push_back(job);
    }
    webWake_.notify_one();
    return job.id;
}

uint32_t Session::webReadIrSettings() { return queueWeb({WebJob::Kind::Read}); }

uint32_t Session::webSetIsotherm(bool enabled, int thresholdC, int measurementRange) {
    if (thresholdC < 0 || thresholdC > 550 || measurementRange < 0 || measurementRange > 1) {
        return 0;
    }
    WebJob job{WebJob::Kind::Isotherm};
    job.enabled = enabled;
    job.thresholdC = thresholdC;
    job.measurementRange = measurementRange;
    return queueWeb(job);
}

uint32_t Session::webSetAutoSpeed(bool on) {
    WebJob job{WebJob::Kind::AutoSpeed};
    job.enabled = on;
    return queueWeb(job);
}

uint32_t Session::webRestart(bool fullReboot) {
    WebJob job{WebJob::Kind::Restart};
    job.fullReboot = fullReboot;
    return queueWeb(job);
}

imago_web_ir_settings Session::webIrSettings() {
    std::lock_guard lock(webMutex_);
    return webSettings_;
}

void Session::webLoop() {
    configureCurrentThread("imago-web", ThreadRole::Background);
    std::optional<net::Endpoint> server;
    while (true) {
        WebJob job;
        {
            std::unique_lock lock(webMutex_);
            webWake_.wait(lock, [&] { return webStopping_.load() || !webJobs_.empty(); });
            if (webStopping_.load()) {
                return;
            }
            job = webJobs_.front();
            webJobs_.pop_front();
        }
        if (!server) {
            server = net::Endpoint::resolve(webHost_, webPort_); // blocking: only here
        }
        if (!server) {
            emit(IMAGO_EVENT_WEB_RESULT, job.id, 0, IMAGO_RESULT_FAILED,
                 ("unknown web host " + webHost_).c_str());
            continue;
        }
        runWebJob(job, *server);
    }
}

bool Session::readIrPage(const net::Endpoint& server, int& status, std::string& error) {
    const auto page = web::httpRequest(server, "GET", web::kIrCameraPath, "", kWebTimeoutMs,
                                       kWebConnectTimeoutMs, &webStopping_);
    status = page.status;
    if (page.status != 200) {
        error = page.status == 0 ? page.error : "the page answered " + std::to_string(page.status);
        return false;
    }
    const auto values = web::formValues(page.body);
    const auto status_ = values.find("IsoTherms_Status");
    const auto threshold = values.find("Threshold");
    if (status_ == values.end() || threshold == values.end()) {
        error = "the page has no isotherm settings";
        return false;
    }
    imago_web_ir_settings s{};
    s.valid = true;
    s.isotherm_enabled = status_->second == "1";
    s.isotherm_threshold_c = std::atoi(threshold->second.c_str());
    const auto range = values.find("Measurement_Range");
    s.measurement_range = range != values.end() ? std::atoi(range->second.c_str()) : 0;
    std::lock_guard lock(webMutex_);
    webSettings_ = s;
    return true;
}

bool Session::readGimbalPage(const net::Endpoint& server, int& status, std::string& error,
                             std::map<std::string, std::string>* fields) {
    const auto page = web::httpRequest(server, "GET", web::kGimbalPath, "", kWebTimeoutMs,
                                       kWebConnectTimeoutMs, &webStopping_);
    status = page.status;
    if (page.status != 200) {
        error = page.status == 0 ? page.error : "the page answered " + std::to_string(page.status);
        return false;
    }
    const auto values = web::formValues(page.body);
    const auto autoSpeed = values.find("Auto_Speed");
    if (autoSpeed == values.end()) {
        error = "the page has no Auto Speed";
        return false;
    }
    std::lock_guard lock(webMutex_);
    webAutoSpeed_ = autoSpeed->second == "1" ? 1 : 0;
    if (fields != nullptr) {
        *fields = values;
    }
    return true;
}

bool Session::saveAutoSpeed(const net::Endpoint& server, bool on, int& status, std::string& error) {
    std::map<std::string, std::string> fields;
    if (!readGimbalPage(server, status, error, &fields)) {
        return false;
    }
    const auto saved = web::httpRequest(server, "POST", web::kGimbalPath, web::gimbalForm(fields, on),
                                        kWebTimeoutMs, kWebConnectTimeoutMs, &webStopping_);
    status = saved.status;
    if (!webOk(saved.status)) {
        error = saved.status == 0 ? saved.error : "the page answered " + std::to_string(saved.status);
        return false;
    }
    if (!readGimbalPage(server, status, error, &fields)) {
        return false;
    }
    if (fields["Auto_Speed"] != (on ? "1" : "0")) {
        error = "the page did not keep the change";
        return false;
    }
    return true;
}

void Session::runWebJob(const WebJob& job, const net::Endpoint& server) {
    int status = 0;
    std::string error;
    bool ok = false;
    switch (job.kind) {
    case WebJob::Kind::Read:
        ok = readIrPage(server, status, error);
        break;
    case WebJob::Kind::ReadGimbal:
        ok = readGimbalPage(server, status, error);
        break;
    case WebJob::Kind::AutoSpeed:
        ok = saveAutoSpeed(server, job.enabled, status, error);
        break;
    case WebJob::Kind::Isotherm: {
        const auto saved = web::httpRequest(
            server, "POST", web::kIrCameraPath,
            web::isothermForm(job.enabled, job.thresholdC, job.measurementRange), kWebTimeoutMs,
            kWebConnectTimeoutMs, &webStopping_);
        status = saved.status;
        if (!webOk(saved.status)) {
            error = saved.status == 0 ? saved.error : "the page answered " + std::to_string(saved.status);
            break;
        }
        int readStatus = 0;
        ok = readIrPage(server, readStatus, error); // confirms what the page now holds
        break;
    }
    case WebJob::Kind::Restart: {
        const auto answer = web::httpRequest(server, "POST", web::kSystemsPath,
                                             web::restartForm(job.fullReboot), kWebTimeoutMs,
                                             kWebConnectTimeoutMs, &webStopping_);
        status = answer.status;
        ok = webOk(answer.status);
        if (!ok) {
            error = answer.status == 0 ? answer.error : "the page answered " + std::to_string(answer.status);
        }
        break;
    }
    }
    if (webStopping_.load() || job.silent) {
        return;
    }
    const int32_t result = ok ? IMAGO_RESULT_ACCEPTED
                              : (status == 0 ? IMAGO_RESULT_TIMEOUT : IMAGO_RESULT_FAILED);
    emit(IMAGO_EVENT_WEB_RESULT, job.id, static_cast<uint32_t>(status), result,
         ok ? "" : error.c_str());
}

// ----------------------------------------------------------------------------------------------
// Media files

uint32_t Session::mediaRefresh() {
    if (!running() || webHost_.empty()) {
        return 0;
    }
    const uint32_t id = commands_.reserveId();
    media_.refresh(id);
    return id;
}

uint32_t Session::mediaDownload(const std::string& name, const std::string& path) {
    if (!running() || webHost_.empty() || name.empty() || path.empty()) {
        return 0;
    }
    const uint32_t id = commands_.reserveId();
    media_.download(id, name, path);
    return id;
}

uint32_t Session::mediaDelete(const std::string& name) {
    if (!running() || webHost_.empty() || name.empty()) {
        return 0;
    }
    const uint32_t id = commands_.reserveId();
    media_.remove(id, name);
    return id;
}

uint32_t Session::mediaSetStorage(uint32_t index) {
    if (!running() || webHost_.empty()) {
        return 0;
    }
    const uint32_t id = commands_.reserveId();
    return media_.setStorage(id, index) ? id : 0;
}

} // namespace imago

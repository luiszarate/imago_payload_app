#include "operator.h"

#include "hud_layout.h"
#include "jni_util.h"

#include <android/log.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>

namespace imago::quest {

namespace {

constexpr const char* kTag = "imago-quest";
constexpr int64_t kNsPerSec = 1'000'000'000;
// Gimbal manager: retake control at most this often (as the other apps do).
constexpr int64_t kControlRetryNs = 5 * kNsPerSec;
// The range finder's rate is read back this long after setting it.
constexpr int64_t kLrfReadBackNs = 1'500'000'000;
// Where a Herelink forwards the aircraft's MAVLink on each of its clients.
constexpr uint16_t kForwardedTelemetryPort = 14550;
// The payload's web settings page is asked again this often until it has answered once.
constexpr int64_t kWebRetryNs = 10 * kNsPerSec;
// The label of the automatic read of the payload's web page (the ISO button's source).
constexpr const char* kWebReadLabel = "Web page";
// A stick past this is a click-like command on an analog input (triggers, grips).
constexpr float kStickZoomThreshold = 0.5f;
constexpr int kLeftHand = 1;
constexpr int kRightHand = 2;

void log(const char* text) { __android_log_print(ANDROID_LOG_INFO, kTag, "%s", text); }

} // namespace

Operator::Operator(jobject activity, std::vector<Profile> profiles)
    : activity_(activity), profiles_(std::move(profiles)) {
    JNIEnv* env = android::currentEnv();
    jclass cls = env->GetObjectClass(activity_);
    onVideoSize_ = env->GetMethodID(cls, "onVideoSize", "(II)V");
    onNotice_ = env->GetMethodID(cls, "onNotice", "([B)V");
    env->DeleteLocalRef(cls);
    // The decoder reports the picture size to the activity, like the Android renderer.
    decoder_ = std::make_unique<android::VideoDecoder>(env->NewGlobalRef(activity_));
}

Operator::~Operator() {
    disconnect();
    decoder_.reset();
}

void Operator::setVideoWindow(ANativeWindow* window) { decoder_->setSurface(window); }

void Operator::connect(size_t profileIndex) {
    disconnect();
    if (profiles_.empty()) {
        notice("No connection profile");
        return;
    }
    profileIndex_ = profileIndex % profiles_.size();
    const Profile& p = profiles_[profileIndex_];

    imago_config config;
    imago_config_init(&config);
    config.payload_ip = p.listen || p.payloadIp.empty() ? nullptr : p.payloadIp.c_str();
    config.payload_port = static_cast<uint16_t>(p.mavlinkPort);
    config.local_port = static_cast<uint16_t>(p.localPort);
    config.rtsp_url = p.videoUrl.empty() ? nullptr : p.videoUrl.c_str();
    config.rtsp_use_payload_host = true;
    // The payload's web settings page (the isotherm), as in the other apps: at the profile's
    // address also in listen mode, where MAVLink comes forwarded but the page is reached directly.
    config.web_host = p.payloadIp.empty() ? nullptr : p.payloadIp.c_str();
    // A profile with the payload's address hears nothing of the aircraft on that link: the
    // map had no aircraft and the log no flight (2026-11-17). Listen for what the ground unit
    // forwards, beside the link; the core ignores it in listen mode, where the link is that.
    config.telemetry_port = kForwardedTelemetryPort;
    config.auto_start_video = true;
    config.rtsp_transport = static_cast<imago_rtsp_transport>(p.transport);
    config.nal_format = IMAGO_NAL_ANNEXB; // what AMediaCodec takes
    config.gimbal_protocol = static_cast<imago_gimbal_protocol>(p.gimbalProtocol);
    config.video_smoothing_ms = static_cast<uint32_t>(std::max(0, p.videoSmoothingMs));
    config.wifi_keep_awake = p.keepWifiAwake;
    // A second seat beside the operator's: the core refuses every command, so this headset
    // can never take the gimbal from the operator (2026-11-30).
    config.view_only = p.viewOnly;
    config.video_resync_on_lag = p.maxVideoLagMs > 0;
    if (p.maxVideoLagMs > 0) {
        config.video_max_lag_ms = static_cast<uint32_t>(p.maxVideoLagMs);
    }
    session_ = imago_session_create(&config, &Operator::onEvent, &Operator::onVideoFrame, this);
    if (session_ == nullptr) {
        notice("Profile \"" + p.name + "\" is invalid");
        return;
    }
    imago_head_track_configure(session_, &p.head);
    // The Orus L ignores rates under about 2 deg/s (2026-11-09): slow stick moves go as angles.
    imago_gimbal_set_fine_aim(session_, p.fineAim ? p.fineAimDps : 0.0f);
    decoder_->setSession(session_);
    decoder_->reset();
    if (imago_session_start(session_) != 0) {
        notice("Could not open the MAVLink socket");
        decoder_->setSession(nullptr);
        imago_session_destroy(session_);
        session_ = nullptr;
        return;
    }
    // The profile decides whether a session leaves its MAVLink behind from the start
    // (tools/tlog-gimbal.py and tlog-rate-sign.py read what the gimbal was told and what it
    // did); Connections starts and stops it afterwards.
    logOn_ = false;
    if (p.recordLog) {
        startLog();
    }
    headOn_ = false;
    headHeld_ = false;
    headStarted_ = false;
    aiOn_ = false;
    lrfMode_ = -1;
    settingsRead_ = false;
    nextWebReadNs_ = 0;
    lrfReadAtNs_ = 0;
    streamKbps_.fill(0.0f);
    streamLevel_.fill(-1);
    controlReleasedByUs_ = false;
    nextControlNs_ = 0;
    zoomDirection_ = stickZoom_ = uiZoom_ = 0;
    connected_ = true;
    notice("Connecting: " + p.name);
}

void Operator::startLog() {
    if (session_ == nullptr || logDir_.empty()) {
        return;
    }
    // A new file each time (the core replaces a recording in progress).
    const std::string path = logDir_ + "/quest-" + std::to_string(time(nullptr)) + ".tlog";
    imago_session_set_recording_detail(session_, profile().detailedLog ? IMAGO_RECORDING_FULL
                                                                        : IMAGO_RECORDING_COMPACT);
    logOn_ = imago_session_start_recording(session_, path.c_str()) == 0;
    logStartNs_ = 0;
    if (!logOn_) {
        notice("Could not start the log");
    }
}

void Operator::stopLog() {
    if (session_ == nullptr || !logOn_) {
        return;
    }
    logOn_ = false;
    if (imago_session_stop_recording(session_) != 0) {
        notice("The log is incomplete: the headset's storage is full or fell behind");
    }
}

void Operator::disconnect() {
    if (session_ == nullptr) {
        return;
    }
    stopLog();
    connected_ = false;
    linkUp_ = false;
    decoder_->setSession(nullptr);
    imago_session_destroy(session_); // stops first: the gimbal gets a zero rate
    session_ = nullptr;
    std::lock_guard lock(stateMutex_);
    std::memset(&state_, 0, sizeof(state_));
}

// MARK: Core callbacks (core threads)

void Operator::onEvent(const imago_event* event, void* user) {
    static_cast<Operator*>(user)->handleEvent(*event);
}

void Operator::onVideoFrame(const imago_video_frame* frame, void* user) {
    auto* self = static_cast<Operator*>(user);
    self->decoder_->onFrame(*frame);
}

void Operator::label(uint32_t requestId, const char* what) {
    if (requestId == 0) {
        notice(std::string(what) + " not sent");
        return;
    }
    std::lock_guard lock(labelsMutex_);
    labels_[requestId] = what;
    if (labels_.size() > 64) {
        labels_.erase(labels_.begin());
    }
}

void Operator::handleEvent(const imago_event& e) {
    const std::string text = e.text != nullptr ? e.text : "";
    switch (e.type) {
    case IMAGO_EVENT_LINK_UP:
        linkUp_ = true;
        notice("Link up");
        break;
    case IMAGO_EVENT_LINK_DOWN:
        linkUp_ = false;
        notice("Link down");
        break;
    case IMAGO_EVENT_VIDEO_ERROR:
        notice("Video: " + text);
        break;
    case IMAGO_EVENT_VIDEO_RESYNC:
        notice("Video restarted: " + std::to_string(e.code) + " ms behind live");
        break;
    case IMAGO_EVENT_STATUS_TEXT:
        notice("Payload: " + text);
        break;
    case IMAGO_EVENT_TRACKING_IGNORED:
        notice(std::string("Tracker ignored the ") + text);
        break;
    case IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY:
        notice("Zoom moved by another controller: " + text);
        break;
    case IMAGO_EVENT_TELEMETRY_UNAVAILABLE:
        notice("No aircraft telemetry: port " + std::to_string(e.code) + " cannot be opened (" + text + ")");
        break;
    case IMAGO_EVENT_CAMERA_PARAM:
        // A setting's value, read or just accepted.
        if (text == "LRF_MODE") {
            lrfMode_ = static_cast<int>(e.code);
        }
        break;
    case IMAGO_EVENT_COMMAND_RESULT:
    case IMAGO_EVENT_PARAM_RESULT:
    case IMAGO_EVENT_WEB_RESULT: {
        std::string what;
        {
            std::lock_guard lock(labelsMutex_);
            auto it = labels_.find(e.request_id);
            if (it == labels_.end()) {
                return;
            }
            what = it->second;
            labels_.erase(it);
        }
        if (what == kWebReadLabel) {
            // The automatic read behind the ISO button: retried every few seconds, so a
            // failure is said once per link, not on every retry.
            webFailed_ = e.result != IMAGO_RESULT_ACCEPTED;
            if (webFailed_ && !webWarned_.exchange(true)) {
                notice("Isotherm: the payload's web page does not answer (profile address, port 8000)");
            }
            break;
        }
        if (e.result == IMAGO_RESULT_CANCELLED) {
            break; // a stop still unanswered when a new target replaced it
        }
        if (e.result == IMAGO_RESULT_ACCEPTED) {
            if (what == "Photo") {
                notice("Photo taken");
            }
        } else if (e.result == IMAGO_RESULT_TIMEOUT) {
            notice(what + ": no answer");
        } else {
            notice(what + " failed (code " + std::to_string(e.result) + ")");
        }
        break;
    }
    default:
        break;
    }
}

void Operator::notice(const std::string& text) {
    log(text.c_str());
    JNIEnv* env = android::currentEnv();
    if (env == nullptr || onNotice_ == nullptr) {
        return;
    }
    const auto length = static_cast<jsize>(text.size());
    jbyteArray bytes = env->NewByteArray(length);
    if (bytes == nullptr) {
        return;
    }
    env->SetByteArrayRegion(bytes, 0, length, reinterpret_cast<const jbyte*>(text.data()));
    env->CallVoidMethod(activity_, onNotice_, bytes);
    android::clearException(env);
    env->DeleteLocalRef(bytes);
}

void Operator::setVideoSize(int width, int height) {
    if (width > 0 && height > 0) {
        videoAspect_ = static_cast<float>(width) / static_cast<float>(height);
    }
}

// MARK: Per frame (XR thread)

float Operator::shape(float value) const {
    const Profile& p = profile();
    const float magnitude = std::min(std::fabs(value), 1.0f);
    if (magnitude <= p.deadzone) {
        return 0;
    }
    const float n = (magnitude - p.deadzone) / (1 - p.deadzone);
    const float curved = (1 - p.expo) * n + p.expo * n * n * n;
    return value < 0 ? -curved : curved;
}

void Operator::setHeadTracking(bool on) {
    if (session_ == nullptr || (on && profile().viewOnly)) {
        return; // a view-only seat never moves the gimbal with the head
    }
    headOn_ = on;
    imago_head_track_set_mode(session_, on ? static_cast<imago_head_track_mode>(profile().headMode)
                                           : IMAGO_HEAD_TRACK_OFF);
    notice(on ? "Head tracking on" : "Head tracking off");
}

void Operator::headPose(const XrQuaternionf& q, int64_t timeNs) {
    if (session_ != nullptr) {
        imago_head_track_pose_quaternion(session_, q.w, q.x, q.y, q.z, timeNs);
    }
}

void Operator::post(int command, float a, float b) {
    std::lock_guard lock(postedMutex_);
    if (posted_.size() < 64) {
        posted_.push_back({command, a, b});
    }
}

void Operator::applyZoom() {
    // The stick wins over a held button of the interface.
    const int zoom = stickZoom_ != 0 ? stickZoom_ : uiZoom_;
    if (zoom != zoomDirection_ && session_ != nullptr) {
        zoomDirection_ = zoom;
        imago_camera_zoom(session_, zoom);
    }
}

void Operator::run(int command, float a, float b, const imago_state& state, int64_t nowNs) {
    // Connections work without a session.
    switch (command) {
    case hud::kCmdConnect:
        connect(static_cast<size_t>(std::max(0.0f, a)));
        return;
    case hud::kCmdDisconnect:
        disconnect();
        notice("Disconnected");
        return;
    case hud::kCmdPlacePanel:
        placePanel_ = true;
        return;
    case hud::kCmdGrab:
        grab_ = a > 1.5f ? 2 : a > 0.5f ? 1 : 0;
        return;
    case hud::kCmdPictureOnly:
        pictureOnly_ = a > 0.5f;
        return;
    case hud::kCmdLog:
        if (a > 0.5f) {
            startLog();
            if (logOn_) {
                notice("Recording the log");
            }
        } else if (logOn_) {
            stopLog();
            notice("Log saved on the headset (files/logs)");
        }
        return;
    case hud::kCmdControl: {
        // The right stick's feel, from the Controls sheet: at once, for this session (the
        // activity writes it to the profile when the slider is let go).
        Profile& p = profiles_[profileIndex_];
        switch (static_cast<int>(a)) {
        case 0:
            p.maxYawDps = p.maxPitchDps = std::clamp(b, 5.0f, 200.0f);
            break;
        case 1:
            p.zoomCompensation = std::clamp(b, 0.0f, 1.0f);
            break;
        case 2:
            p.expo = std::clamp(b, 0.0f, 1.0f);
            break;
        case 3:
            p.fineAim = b >= 0.25f;
            if (p.fineAim) {
                p.fineAimDps = std::clamp(b, 0.5f, 20.0f);
            }
            if (session_ != nullptr) {
                imago_gimbal_set_fine_aim(session_, p.fineAim ? p.fineAimDps : 0.0f);
            }
            break;
        case 4:
            p.controllerLabels = b > 0.5f;
            break;
        default:
            break;
        }
        return;
    }
    case hud::kCmdLogDetail:
        profiles_[profileIndex_].detailedLog = a > 0.5f;
        if (session_ != nullptr) {
            // At once, also on a recording in progress.
            imago_session_set_recording_detail(session_, a > 0.5f ? IMAGO_RECORDING_FULL : IMAGO_RECORDING_COMPACT);
        }
        return;
    case hud::kCmdClutch:
        profiles_[profileIndex_].headClutch = a > 0.5f;
        notice(a > 0.5f ? "Clutch on: hold the left grip to move the camera with your head"
                        : "Clutch off: the camera follows your head");
        return;
    case hud::kCmdVignette:
        profiles_[profileIndex_].vignette = a > 0.5f;
        return;
    case hud::kCmdFollowHead:
        profiles_[profileIndex_].followHead = a > 0.5f;
        return;
    case hud::kCmdHeadZoomComp: {
        Profile& p = profiles_[profileIndex_];
        p.head.zoom_compensation = std::clamp(a, 0.0f, 1.0f);
        if (session_ != nullptr) {
            imago_head_track_configure(session_, &p.head);
        }
        return;
    }
    case hud::kCmdRoomDim:
        // Takes effect at the next frame: the renderer reads it from the profile.
        profiles_[profileIndex_].roomDim = std::clamp(a, 0.0f, 1.0f);
        return;
    case hud::kCmdHeadMode: {
        Profile& p = profiles_[profileIndex_];
        p.headMode = static_cast<int>(a) == IMAGO_HEAD_TRACK_RATE ? IMAGO_HEAD_TRACK_RATE : IMAGO_HEAD_TRACK_ANGLE;
        if (session_ != nullptr && headOn_) {
            imago_head_track_set_mode(session_, static_cast<imago_head_track_mode>(p.headMode));
        }
        notice(p.headMode == IMAGO_HEAD_TRACK_ANGLE ? "Head tracking by angles" : "Head tracking by rates");
        return;
    }
    case hud::kCmdGimbalProtocol: {
        Profile& p = profiles_[profileIndex_];
        const int protocol = static_cast<int>(a);
        if (protocol < IMAGO_GIMBAL_PROTOCOL_V2 || protocol > IMAGO_GIMBAL_PROTOCOL_MANAGER) {
            return;
        }
        p.gimbalProtocol = protocol;
        if (session_ != nullptr) {
            // The core leaves a zero rate with the manager when it is left.
            imago_gimbal_set_protocol(session_, static_cast<imago_gimbal_protocol>(protocol));
        }
        controlReleasedByUs_ = false;
        nextControlNs_ = 0;
        notice(protocol == IMAGO_GIMBAL_PROTOCOL_MANAGER ? "Gimbal commands: autopilot gimbal manager"
               : protocol == IMAGO_GIMBAL_PROTOCOL_V1 ? "Gimbal commands: mount control"
                                                       : "Gimbal commands: gimbal v2 (direct)");
        return;
    }
    case hud::kCmdHeadGain: {
        Profile& p = profiles_[profileIndex_];
        p.head.gain_dps_per_deg = std::clamp(a, 0.5f, 20.0f);
        if (session_ != nullptr) {
            imago_head_track_configure(session_, &p.head);
        }
        return;
    }
    default:
        break;
    }
    // Everything below commands the payload: a view-only seat shows none of it, and sends
    // none of it if a press slips through (the core would refuse it anyway).
    if (session_ == nullptr || profile().viewOnly) {
        return;
    }
    switch (command) {
    case hud::kCmdTrackAt:
        label(imago_tracking_start_at(session_, a, b, 0, 0), "Track");
        break;
    case hud::kCmdSetView:
        label(imago_camera_set_view(session_, static_cast<imago_view_source>(static_cast<int>(a))), "View");
        break;
    case hud::kCmdPhoto:
        label(imago_camera_take_photo(session_), "Photo");
        break;
    case hud::kCmdRecordToggle:
        label(imago_camera_set_recording(session_, !state.recording),
              state.recording ? "Stop recording" : "Record");
        break;
    case hud::kCmdZoom:
        uiZoom_ = a > 0.5f ? 1 : a < -0.5f ? -1 : 0;
        applyZoom();
        break;
    case hud::kCmdAutofocus:
        label(imago_camera_autofocus(session_), "Autofocus");
        break;
    case hud::kCmdHeadToggle:
        setHeadTracking(!headOn_);
        break;
    case hud::kCmdHeadRecentre:
        imago_head_track_recentre(session_);
        notice("Head recentred: looking at the nose");
        break;
    case hud::kCmdGimbalMode:
        label(imago_gimbal_set_mode(session_, static_cast<imago_gimbal_mode>(static_cast<int>(a))),
              static_cast<int>(a) == IMAGO_GIMBAL_MODE_RESET ? "Center" : "Gimbal mode");
        break;
    case hud::kCmdTakeControl: {
        const bool take = a > 0.5f;
        // Released by the operator: the app does not take it back by itself.
        controlReleasedByUs_ = !take;
        label(imago_gimbal_take_control(session_, take), take ? "Take control" : "Release control");
        break;
    }
    case hud::kCmdTrackStop:
        label(imago_tracking_stop(session_), "Stop tracking");
        break;
    case hud::kCmdTrackerFunction:
        label(imago_tracker_set_function(session_, static_cast<imago_tracker_function>(static_cast<int>(a))),
              "AI detection");
        aiOn_ = a > 0.5f;
        aiSinceNs_ = 0;
        aiFrame_ = state.detection_frame;
        aiWarned_ = false;
        notice(aiOn_ ? "AI detection on" : "AI detection off");
        break;
    case hud::kCmdPalette:
        label(imago_camera_set_param(session_, "C_T_PALETTE", static_cast<uint32_t>(std::max(0.0f, a))), "Palette");
        break;
    case hud::kCmdFfc:
        label(imago_ir_ffc(session_), "FFC");
        break;
    case hud::kCmdIsotherm: {
        // Our Orus L (G1 thermal core) has its isotherm on its web settings page only: one
        // threshold. a 1 switches it on at the page's threshold, 2 at b; the measurement
        // range follows the threshold (over 150 C only the high range reaches it).
        imago_web_ir_settings web{};
        imago_web_get_ir_settings(session_, &web);
        if (!web.valid) {
            notice("Isotherm: the payload's settings page has not been read");
            break;
        }
        const bool setThreshold = a > 1.5f && b >= 0.0f && b <= 550.0f;
        const int32_t threshold = setThreshold ? static_cast<int32_t>(std::lround(b)) : web.isotherm_threshold_c;
        label(imago_web_set_isotherm(session_, a > 0.5f, threshold,
                                     imago_web_isotherm_range_for(threshold, web.measurement_range)),
              "Isotherm");
        break;
    }
    case hud::kCmdLrfMode: {
        const int mode = static_cast<int>(a);
        if (mode < 0 || mode > 3) {
            break;
        }
        const uint32_t id = imago_lrf_set_mode(session_, static_cast<uint32_t>(mode));
        label(id, "Range finder");
        if (id != 0) {
            // Shown as asked: through Herelink the acknowledgement often never comes though
            // the setting applied (2026-11-13). A read a moment later corrects it if not.
            lrfMode_ = mode;
            lrfReadAtNs_ = nowNs + kLrfReadBackNs;
        }
        break;
    }
    case hud::kCmdIrZoom: {
        if (!(a >= 0.0f && a <= 7.0f)) {
            break;
        }
        label(imago_camera_set_param(session_, "C_T_ZOOM", static_cast<uint32_t>(std::lround(a))), "IR zoom");
        break;
    }
    // The bitrate shares the resolution's checks. It sat above kCmdIrZoom when that came in
    // (37cd4a2), so a bitrate press set the IR zoom instead (found 2026-11-30).
    case hud::kCmdStreamBitrate:
    case hud::kCmdStreamResolution: {
        const int camera = static_cast<int>(a);
        if (camera != IMAGO_STREAM_CAMERA_EO && camera != IMAGO_STREAM_CAMERA_IR) {
            break;
        }
        // A value that is no number or out of any range never reaches the casts.
        if (!(b >= 0.0f && b <= 100'000.0f)) {
            break;
        }
        const auto index = static_cast<size_t>(camera);
        const auto cam = static_cast<uint32_t>(camera);
        const auto value = static_cast<uint32_t>(b);
        if (command == hud::kCmdStreamBitrate) {
            const uint32_t id = imago_stream_set_bitrate(session_, cam, value * 1000u);
            label(id, "Stream bitrate");
            if (id != 0) {
                streamKbps_[index] = b;
            }
        } else {
            const uint32_t id = imago_stream_set_resolution(session_, cam, value);
            label(id, "Stream resolution");
            if (id != 0) {
                streamLevel_[index] = static_cast<int>(value);
            }
        }
        break;
    }
    default:
        break;
    }
}

void Operator::tick(const Input& in, const Pointer& pointer, int64_t nowNs) {
    const auto rose = [&](bool Input::*field) { return in.*field && !(last_.*field); };

    // Profiles and the screen work without a session.
    // The menu button clears the view: picture, attitude dial and warnings only. (It cycled
    // the profiles before, which restarts the session: not a thing to hit by accident in
    // flight. Connections switches profiles.)
    if (rose(&Input::menu)) {
        pictureOnly_ = !pictureOnly_;
        haptics_ |= kLeftHand;
    }
    if (rose(&Input::rightStickClick)) {
        placePanel_ = true;
    }

    imago_state state{};
    if (session_ != nullptr) {
        imago_session_get_state(session_, &state);
    }
    std::vector<Posted> posted;
    {
        std::lock_guard lock(postedMutex_);
        posted.swap(posted_);
    }
    for (const Posted& c : posted) {
        run(c.command, c.a, c.b, state, nowNs); // may connect or disconnect
    }
    imago_web_ir_settings web{};
    if (session_ != nullptr) {
        // What the Camera sheet and the ISO button show. The range finder's rate is asked for
        // once per link. The isotherm is on the payload's web page, which needs the profile's
        // payload address and may come up after MAVLink does: asked again every few seconds
        // until it has answered once (no answer, no ISO button).
        imago_web_get_ir_settings(session_, &web);
        if (!linkUp_) {
            settingsRead_ = false;
            webWarned_ = false;
            webFailed_ = false;
        } else if (!settingsRead_) {
            settingsRead_ = true;
            imago_camera_read_param(session_, "LRF_MODE");
        }
        if (linkUp_ && !web.valid && nowNs >= nextWebReadNs_) {
            nextWebReadNs_ = nowNs + kWebRetryNs;
            const uint32_t id = imago_web_read_ir_settings(session_);
            if (id != 0) {
                label(id, kWebReadLabel);
            } else {
                // No payload address in the profile (listen mode): no page to ask.
                webFailed_ = true;
                if (!webWarned_.exchange(true)) {
                    notice("Isotherm: needs the payload's address in the profile (its web page)");
                }
            }
        }
        if (lrfReadAtNs_ != 0 && nowNs >= lrfReadAtNs_) {
            lrfReadAtNs_ = 0;
            imago_camera_read_param(session_, "LRF_MODE");
        }
        keepGimbalControl(state, nowNs);
        if (state.head_track_fault != lastHeadFault_) {
            lastHeadFault_ = state.head_track_fault;
            if (state.head_track_fault == IMAGO_HEAD_TRACK_FAULT_NO_ANGLES) {
            notice("Head tracking by angles needs Gimbal v2 or the gimbal manager (Connections)");
            haptics_ |= kLeftHand | kRightHand;
        } else if (state.head_track_fault == IMAGO_HEAD_TRACK_FAULT_NO_MOTION) {
                notice("Head tracking stopped: the gimbal did not move. Recentre to retry");
                haptics_ |= kLeftHand | kRightHand;
            } else if (state.head_track_fault == IMAGO_HEAD_TRACK_FAULT_RAN_AWAY) {
                notice("Head tracking stopped: the gimbal moved away. Recentre to retry");
                haptics_ |= kLeftHand | kRightHand;
            }
        }
        if (linkUp_ && !headStarted_ && profile().headOnAtStart && !profile().viewOnly) {
            // On from the first link; the A button toggles it afterwards.
            headStarted_ = true;
            setHeadTracking(true);
        }
    }

    headFollowing_ = session_ != nullptr && state.head_track_following;

    // AI detection was asked for and no box has come: through Herelink with PX4 forwarding
    // they never did (flight 2026-11-13), so say it once instead of leaving the operator
    // pressing the button again.
    if (aiOn_ && session_ != nullptr && linkUp_) {
        if (aiSinceNs_ == 0) {
            aiSinceNs_ = nowNs;
        } else if (!aiWarned_ && nowNs - aiSinceNs_ > 6'000'000'000) {
            aiWarned_ = true;
            if (state.detection_frame == aiFrame_ && state.detection_count == 0) {
                notice("AI detection is on, but no boxes reach the headset on this link");
            }
        }
    }

    // Near the pan's mechanical stop (head tracking winds the gimbal up without the operator
    // noticing): both controllers buzz, and again for every 5 degrees further.
    const bool panNear = session_ != nullptr && state.gimbal_pan_valid && state.gimbal_pan_near_limit;
    const float panDeg = std::fabs(state.gimbal_pan_deg);
    if (panNear && (!panNear_ || panDeg >= panBuzzedDeg_ + 5.0f)) {
        panBuzzedDeg_ = panDeg;
        haptics_ |= kLeftHand | kRightHand;
    }
    panNear_ = panNear;

    const bool click = in.focused && rose(&Input::rightTrigger) && pointer.valid;
    if (click) {
        haptics_ |= kRightHand;
    }
    {
        std::lock_guard lock(stateMutex_);
        state_ = state;
        extra_.pointer = pointer;
        extra_.triggerDown = in.focused && in.rightTrigger;
        if (click) {
            // The interface decides what it hit: a button, or the picture (track there).
            ++extra_.clicks;
            extra_.clickX = pointer.x;
            extra_.clickY = pointer.y;
        }
        extra_.profileIndex = profileIndex_;
        const float gain = profile().head.gain_dps_per_deg;
        extra_.headGain = gain > 0 ? gain : 0.6f;
        extra_.gimbalProtocol = profile().gimbalProtocol;
        extra_.roomDim = profile().roomDim;
        extra_.headZoomComp = profile().head.zoom_compensation;
        extra_.followHead = profile().followHead;
        extra_.clutch = profile().headClutch;
        extra_.vignette = profile().vignette;
        extra_.held = headHeld_;
        extra_.grab = grab_;
        extra_.pictureOnly = pictureOnly_;
        extra_.ctlMaxSpeed = profile().maxYawDps;
        extra_.ctlZoomComp = profile().zoomCompensation;
        extra_.ctlExpo = profile().expo;
        extra_.ctlFineAim = profile().fineAim ? profile().fineAimDps : 0.0f;
        extra_.aiOn = aiOn_ && session_ != nullptr;
        extra_.controllerLabels = profile().controllerLabels;
        if (logOn_ && logStartNs_ == 0) {
            logStartNs_ = nowNs;
        }
        extra_.logOn = logOn_;
        extra_.logSeconds = logOn_ ? static_cast<float>(nowNs - logStartNs_) / 1e9f : 0.0f;
        extra_.logDetailed = profile().detailedLog;
        extra_.headMode = profile().headMode;
        extra_.maxVideoLagMs = profile().maxVideoLagMs;
        extra_.web = web;
        extra_.lrfMode = session_ != nullptr ? lrfMode_.load() : -1;
        extra_.viewOnly = session_ != nullptr && profile().viewOnly;
        extra_.streamKbps = streamKbps_;
        extra_.streamLevel = streamLevel_;
    }

    // The controllers command the payload, except in a view-only seat, where only the clear
    // view and placing the screen (above) work.
    if (session_ != nullptr && in.focused && !profile().viewOnly) {
        const Profile& p = profile();
        // Right stick: the gimbal joystick, or a trim while the head drives the gimbal.
        // With the payload's Auto Speed on the gimbal slows down with the zoom by itself, so
        // the stick is not scaled twice (as in the other apps).
        const float stickZoom = state.gimbal_auto_speed == 1 ? 1.0f : std::max(1.0f, state.eo_zoom_level);
        const float zoomFactor = std::pow(stickZoom, -p.zoomCompensation);
        // While the screen is held, the right stick pushes it away or pulls it in instead.
        const float stick = grab_ != 0 ? 0.0f : 1.0f;
        float yawDps = shape(in.rightStick.x) * p.maxYawDps * zoomFactor * stick;
        float pitchDps = shape(in.rightStick.y) * p.maxPitchDps * zoomFactor * stick;
        if (headOn_) {
            yawDps *= p.trimFactor;
            pitchDps *= p.trimFactor;
        }
        imago_gimbal_set_rate(session_, pitchDps, yawDps);

        // Left stick up/down: continuous zoom, one stop when released.
        stickZoom_ = in.leftStick.y > kStickZoomThreshold ? 1
                     : in.leftStick.y < -kStickZoomThreshold ? -1 : 0;
        applyZoom();

        if (rose(&Input::a)) {
            setHeadTracking(!headOn_);
            haptics_ |= kRightHand;
        }
        if (rose(&Input::b)) {
            label(imago_tracking_stop(session_), "Stop tracking");
        }
        if (rose(&Input::rightGrip) && pointer.onVideo) {
            label(imago_tracking_point_at(session_, pointer.x, pointer.y), "Point");
        }
        if (rose(&Input::x)) {
            label(imago_camera_take_photo(session_), "Photo");
            haptics_ |= kLeftHand;
        }
        if (rose(&Input::y)) {
            label(imago_camera_set_recording(session_, !state.recording),
                  state.recording ? "Stop recording" : "Record");
        }
        if (rose(&Input::leftTrigger)) {
            static constexpr imago_view_source kCycle[] = {IMAGO_VIEW_EO_IR, IMAGO_VIEW_EO,
                                                           IMAGO_VIEW_IR, IMAGO_VIEW_IR_EO};
            size_t next = 0;
            for (size_t k = 0; k < 4; ++k) {
                if (kCycle[k] == state.view_source) {
                    next = (k + 1) % 4;
                }
            }
            label(imago_camera_set_view(session_, kCycle[next]), "View");
        }
        // The clutch: with it on, the camera follows the head only while the left grip is
        // held, so the operator can look around or rest without moving it. The grip is then
        // no longer CENTER (which stays on the rail).
        const bool hold = headOn_ && p.headClutch && !in.leftGrip;
        if (hold != headHeld_) {
            headHeld_ = hold;
            imago_head_track_hold(session_, hold);
            haptics_ |= kLeftHand;
        }
        if (rose(&Input::leftGrip) && !p.headClutch) {
            label(imago_gimbal_set_mode(session_, IMAGO_GIMBAL_MODE_RESET), "Center");
        }
        if (rose(&Input::leftStickClick)) {
            imago_head_track_recentre(session_);
            notice("Head recentred: looking at the nose");
            haptics_ |= kLeftHand;
        }
    } else if (session_ != nullptr && last_.focused && !in.focused) {
        // Focus lost (the system menu): never leave anything moving.
        grab_ = 0;
        imago_gimbal_set_rate(session_, 0, 0);
        stickZoom_ = uiZoom_ = 0;
        applyZoom();
    }
    last_ = in;
}

void Operator::keepGimbalControl(const imago_state& state, int64_t nowNs) {
    // A view-only seat never takes the gimbal manager: it would take it from the operator.
    if (profile().gimbalProtocol != IMAGO_GIMBAL_PROTOCOL_MANAGER || !linkUp_ || profile().viewOnly) {
        return;
    }
    if (state.gimbal_control != IMAGO_GIMBAL_CONTROL_NOBODY &&
        state.gimbal_control != IMAGO_GIMBAL_CONTROL_OTHER) {
        return;
    }
    // A ground station (255, or component 190) in control is left alone, as in the other apps.
    if (state.gimbal_control == IMAGO_GIMBAL_CONTROL_OTHER &&
        (state.gimbal_control_system == 255 || state.gimbal_control_component == 190)) {
        return;
    }
    if (controlReleasedByUs_ || nowNs < nextControlNs_) {
        return;
    }
    nextControlNs_ = nowNs + kControlRetryNs;
    label(imago_gimbal_take_control(session_, true), "Take control");
}

// MARK: HUD

void Operator::hudSnapshot(float* out) const {
    std::memset(out, 0, sizeof(float) * hud::kSize);
    imago_state s;
    HudExtra x;
    {
        std::lock_guard lock(stateMutex_);
        s = state_;
        x = extra_;
    }
    out[hud::kLinkUp] = s.link_up ? 1.0f : 0.0f;
    out[hud::kConnected] = connected_ ? 1.0f : 0.0f;
    out[hud::kProfileIndex] = static_cast<float>(x.profileIndex);
    out[hud::kVideoActive] = s.video_active ? 1.0f : 0.0f;
    out[hud::kFps] = s.video_fps;
    out[hud::kBitrateKbps] = s.video_bitrate_kbps;
    out[hud::kLagMs] = s.video_lag_ms;
    out[hud::kLagStale] = x.maxVideoLagMs > 0 && s.video_lag_ms >= static_cast<float>(x.maxVideoLagMs) ? 1.0f : 0.0f;
    out[hud::kGimbalValid] = s.gimbal_valid ? 1.0f : 0.0f;
    out[hud::kPitch] = s.gimbal_pitch_deg;
    out[hud::kYaw] = s.gimbal_yaw_valid ? s.gimbal_yaw_deg : 0.0f;
    out[hud::kYawValid] = s.gimbal_yaw_valid ? 1.0f : 0.0f;
    out[hud::kYawNorthValid] = s.gimbal_yaw_north_valid ? 1.0f : 0.0f;
    out[hud::kYawNorth] = s.gimbal_yaw_north_deg;
    out[hud::kPanValid] = s.gimbal_pan_valid ? 1.0f : 0.0f;
    out[hud::kPan] = s.gimbal_pan_deg;
    out[hud::kHeadingValid] = s.vehicle_heading_valid ? 1.0f : 0.0f;
    out[hud::kHeading] = s.vehicle_heading_deg;
    out[hud::kHfov] = s.eo_hfov_deg;
    out[hud::kPanNearLimit] = s.gimbal_pan_near_limit ? 1.0f : 0.0f;
    out[hud::kGimbalMode] = static_cast<float>(s.gimbal_mode);
    out[hud::kZoom] = s.eo_zoom_level;
    out[hud::kViewSource] = static_cast<float>(s.view_source);
    out[hud::kRecording] = s.recording ? 1.0f : 0.0f;
    out[hud::kRecordingTimeMs] = static_cast<float>(s.recording_time_ms);
    out[hud::kTrackingMode] = static_cast<float>(s.tracking_mode);
    out[hud::kTrackingState] = static_cast<float>(s.tracking_state);
    out[hud::kBoxValid] = s.tracking_box_valid ? 1.0f : 0.0f;
    out[hud::kBoxX] = s.tracking_box.x;
    out[hud::kBoxY] = s.tracking_box.y;
    out[hud::kBoxW] = s.tracking_box.w;
    out[hud::kBoxH] = s.tracking_box.h;
    out[hud::kHeadMode] = static_cast<float>(s.head_track_mode);
    out[hud::kHeadFollowing] = s.head_track_following ? 1.0f : 0.0f;
    out[hud::kHeadHeld] = s.head_track_held_by_tracker ? 1.0f : 0.0f;
    out[hud::kHeadPoseFresh] = s.head_track_pose_fresh ? 1.0f : 0.0f;
    out[hud::kHeadError] = s.head_track_error_deg;
    out[hud::kHeadFault] = static_cast<float>(s.head_track_fault);
    out[hud::kHeadInverted] = static_cast<float>((s.head_track_pitch_inverted ? 1 : 0) |
                                                 (s.head_track_yaw_inverted ? 2 : 0));
    out[hud::kPointerValid] = x.pointer.valid ? 1.0f : 0.0f;
    out[hud::kPointerX] = x.pointer.x;
    out[hud::kPointerY] = x.pointer.y;
    out[hud::kTriggerDown] = x.triggerDown ? 1.0f : 0.0f;
    out[hud::kClickCount] = static_cast<float>(x.clicks & 0xFFFF);
    out[hud::kClickX] = x.clickX;
    out[hud::kClickY] = x.clickY;
    out[hud::kIrPalette] = static_cast<float>(s.ir_palette);
    out[hud::kIrCameraType] = static_cast<float>(s.ir_camera_type);
    out[hud::kHeadGain] = x.headGain;
    out[hud::kStorageValid] = s.storage_valid ? 1.0f : 0.0f;
    out[hud::kStorageFreeMib] = s.storage_available_mib;
    out[hud::kCameraMode] = static_cast<float>(s.camera_mode);
    out[hud::kGimbalProtocol] = static_cast<float>(x.gimbalProtocol);
    out[hud::kRoomDim] = x.roomDim;
    out[hud::kHeadScale] = s.head_track_scale > 0 ? s.head_track_scale : 1.0f;
    out[hud::kHeadZoomComp] = x.headZoomComp;
    out[hud::kFollowHead] = x.followHead ? 1.0f : 0.0f;
    out[hud::kClutch] = x.clutch ? 1.0f : 0.0f;
    out[hud::kVignette] = x.vignette ? 1.0f : 0.0f;
    out[hud::kHeadClutched] = x.held ? 1.0f : 0.0f;
    out[hud::kGrab] = static_cast<float>(x.grab);
    out[hud::kPictureOnly] = x.pictureOnly ? 1.0f : 0.0f;
    out[hud::kVehiclePositionValid] = s.vehicle_position_valid ? 1.0f : 0.0f;
    if (s.vehicle_position_valid) {
        const auto split = [&](double degrees, int hi, int lo) {
            const auto e7 = static_cast<int64_t>(std::llround(degrees * 1e7));
            const int64_t high = e7 >= 0 ? e7 / 65536 : -((-e7 + 65535) / 65536); // floor
            out[hi] = static_cast<float>(high);
            out[lo] = static_cast<float>(e7 - high * 65536);
        };
        split(s.vehicle_lat_deg, hud::kVehicleLatHi, hud::kVehicleLatLo);
        split(s.vehicle_lon_deg, hud::kVehicleLonHi, hud::kVehicleLonLo);
        if (s.target_valid) {
            // Flat earth is plenty for a point a few kilometres off.
            constexpr double kMetresPerDegree = 111'320.0;
            constexpr double kPi = 3.14159265358979323846;
            out[hud::kTargetValid] = 1.0f;
            out[hud::kTargetNorthM] = static_cast<float>((s.target_lat_deg - s.vehicle_lat_deg) * kMetresPerDegree);
            out[hud::kTargetEastM] = static_cast<float>((s.target_lon_deg - s.vehicle_lon_deg) * kMetresPerDegree *
                                                        std::cos(s.vehicle_lat_deg * kPi / 180.0));
        }
    }
    out[hud::kCtlMaxSpeed] = x.ctlMaxSpeed;
    out[hud::kCtlZoomComp] = x.ctlZoomComp;
    out[hud::kCtlExpo] = x.ctlExpo;
    out[hud::kCtlFineAim] = x.ctlFineAim;
    out[hud::kAiOn] = x.aiOn ? 1.0f : 0.0f;
    out[hud::kControllerLabels] = x.controllerLabels ? 1.0f : 0.0f;
    out[hud::kIsoValid] = x.web.valid ? 1.0f : 0.0f;
    out[hud::kIsoOn] = x.web.isotherm_enabled ? 1.0f : 0.0f;
    out[hud::kIsoThresholdC] = static_cast<float>(x.web.isotherm_threshold_c);
    out[hud::kIsoRange] = static_cast<float>(x.web.measurement_range);
    out[hud::kWebFailed] = webFailed_ && !x.web.valid ? 1.0f : 0.0f;
    out[hud::kViewOnly] = x.viewOnly ? 1.0f : 0.0f;
    out[hud::kIrZoom] = s.ir_zoom_level;
    out[hud::kLrfMode] = static_cast<float>(x.lrfMode);
    out[hud::kStreamKbpsEo] = x.streamKbps[IMAGO_STREAM_CAMERA_EO];
    out[hud::kStreamKbpsIr] = x.streamKbps[IMAGO_STREAM_CAMERA_IR];
    out[hud::kStreamLevelEo] = static_cast<float>(x.streamLevel[IMAGO_STREAM_CAMERA_EO]);
    out[hud::kStreamLevelIr] = static_cast<float>(x.streamLevel[IMAGO_STREAM_CAMERA_IR]);
    out[hud::kLogRecording] = x.logOn ? 1.0f : 0.0f;
    out[hud::kLogSeconds] = x.logSeconds;
    out[hud::kLogDetailed] = x.logDetailed ? 1.0f : 0.0f;
    out[hud::kVehicleAltitudeValid] = s.vehicle_altitude_valid ? 1.0f : 0.0f;
    out[hud::kVehicleAltitude] = s.vehicle_altitude_m;
    out[hud::kVehicleSpeedValid] = s.vehicle_speed_valid ? 1.0f : 0.0f;
    out[hud::kVehicleGroundspeed] = s.vehicle_groundspeed_mps;
    out[hud::kVehicleAirspeed] = s.vehicle_airspeed_mps;
    out[hud::kVehicleBatteryValid] = s.vehicle_battery_valid ? 1.0f : 0.0f;
    out[hud::kVehicleBatteryV] = s.vehicle_battery_v;
    out[hud::kVehicleBatteryPercent] = static_cast<float>(s.vehicle_battery_percent);
    out[hud::kRadioLevel] = static_cast<float>(s.radio_level);
    out[hud::kRadioValid] = s.radio_valid ? 1.0f : 0.0f;
    out[hud::kRadioRssiDbm] = static_cast<float>(s.radio_rssi_dbm);
    out[hud::kRadioSnrDb] = static_cast<float>(s.radio_snr_db);
    out[hud::kPassthroughActive] = passthroughActive_ ? 1.0f : 0.0f;
    out[hud::kHeadModeSetting] = static_cast<float>(x.headMode);
    out[hud::kControlSystem] = static_cast<float>(s.gimbal_control_system);
    out[hud::kControlComponent] = static_cast<float>(s.gimbal_control_component);
    out[hud::kLatencyPresentMs] = s.latency_present_ms;
    out[hud::kLrfValid] = s.lrf_valid ? 1.0f : 0.0f;
    out[hud::kLrfRangeM] = s.lrf_range_m;
    out[hud::kGimbalControl] = static_cast<float>(s.gimbal_control);
    const int count = std::min<int>(s.detection_count, hud::kMaxDetections);
    out[hud::kDetectionCount] = static_cast<float>(count);
    for (int k = 0; k < count; ++k) {
        float* d = out + hud::kDetections + k * hud::kDetectionStride;
        d[0] = s.detections[k].box.x;
        d[1] = s.detections[k].box.y;
        d[2] = s.detections[k].box.w;
        d[3] = s.detections[k].box.h;
        d[4] = static_cast<float>(s.detections[k].class_id);
        d[5] = s.detections[k].confidence;
    }
}

} // namespace imago::quest

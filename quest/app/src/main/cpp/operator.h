#pragma once

#include "video_decoder.h"

#include <imago/imago_core.h>

#include <jni.h>
#include <openxr/openxr.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace imago::quest {

/// One connection profile, as Kotlin's ProfileArgs flattened it.
struct Profile {
    std::string name;
    bool listen = false;
    std::string payloadIp;
    int mavlinkPort = 14566;
    int localPort = 0;
    std::string videoUrl;
    int transport = 0;
    int gimbalProtocol = IMAGO_GIMBAL_PROTOCOL_MANAGER;
    int maxVideoLagMs = 500;
    int videoSmoothingMs = 0;
    int headMode = IMAGO_HEAD_TRACK_RATE;
    bool headOnAtStart = false;
    imago_head_track_config head{};
    float maxYawDps = 60, maxPitchDps = 60, deadzone = 0.08f, expo = 0.2f;
    float zoomCompensation = 0.5f, trimFactor = 0.25f;
    float panelDistance = 2.2f, panelWidth = 2.6f, panelPitchDown = 8;
    bool passthrough = true;
    float roomDim = 0.35f; // how much the room is darkened around the screen, 0..1
    bool followHead = true; // the screen goes with the head while head tracking is on
    bool fineAim = true;    // slow stick moves become angles in the core (the Orus L's rate floor)
    float fineAimDps = 2.0f; // ... under this rate (2: where the Orus L stops obeying rates)
    bool controllerLabels = true; // a card over each controller, while looked at, says what its buttons do
    // Comfort with head tracking on.
    bool headClutch = false;   // the camera follows the head only while the left grip is held
    bool vignette = true;      // the picture's edge darkens while the head turns fast
    bool keepWifiAwake = true;
    bool recordLog = true;   // each session records its MAVLink to a .tlog from the start
    bool detailedLog = true; // every message and the app's measurements; false: the compact log
    // A second seat that only watches: the core refuses every command (imago_config.view_only),
    // the controllers command nothing, head tracking never starts and the gimbal manager is
    // never taken.
    bool viewOnly = false;
};

/// The controllers, once per headset frame. Clicks are levels; the operator finds the edges.
struct Input {
    bool focused = false; // actions are live (the app has the headset's focus)
    XrVector2f rightStick{0, 0};
    XrVector2f leftStick{0, 0};
    bool a = false, b = false, x = false, y = false, menu = false;
    bool leftTrigger = false, rightTrigger = false, leftGrip = false, rightGrip = false;
    bool leftStickClick = false, rightStickClick = false;
};

struct Pointer {
    bool valid = false;   // the right controller points at the interface (picture or rails)
    bool onVideo = false; // ... at the picture itself
    float x = 0, y = 0;   // picture coordinates, (0, 0) top-left; outside 0..1 on the rails
};

/// Ties the headset to the payload: owns the core session and the decoder, turns controller
/// input into commands, feeds the head pose to the core's head tracking, and makes the HUD
/// snapshot. Lives as long as the native app; the session comes and goes with the profile.
class Operator {
  public:
    /// activity: global reference; it gets onVideoSize(II)V and onNotice([B)V.
    Operator(jobject activity, std::vector<Profile> profiles);
    ~Operator();

    Operator(const Operator&) = delete;
    Operator& operator=(const Operator&) = delete;

    /// Where each session's MAVLink is recorded (.tlog), for looking at a test afterwards.
    void setLogDir(std::string dir) { logDir_ = std::move(dir); }
    /// The decoder's output: a native window over the video SurfaceTexture.
    void setVideoWindow(ANativeWindow* window);
    void connect(size_t profileIndex);
    void disconnect();
    const Profile& profile() const { return profiles_[profileIndex_]; }
    const Profile& profileAt(size_t index) const { return profiles_[index % profiles_.size()]; }
    size_t profileIndex() const { return profileIndex_; }

    /// XR thread, once per frame, with the actions already synced.
    void tick(const Input& input, const Pointer& pointer, int64_t nowNs);
    /// XR thread, once per frame: the headset's orientation in the panel's reference space.
    void headPose(const XrQuaternionf& orientation, int64_t timeNs);
    /// The right stick was clicked: the XR app puts the screen in front of the operator.
    bool takePlacePanelRequest() { return placePanel_.exchange(false); }
    /// A sheet (Connections) is open over the picture: its layer comes forward.
    void setSheetOpen(bool open) { sheetOpen_ = open; }
    bool sheetOpen() const { return sheetOpen_.load(); }
    /// The runtime's passthrough is running: the room can be shown and dimmed.
    void setPassthroughActive(bool active) { passthroughActive_ = active; }
    /// The screen should go with the head now: head tracking is on and the profile says so.
    bool screenFollowsHead() const { return headOn_ && !headHeld_ && grab_ == 0 && profile().followHead; }
    /// The operator is moving (1) or resizing (2) the screen with the pointer, 0 otherwise.
    int grab() const { return grab_; }
    /// Where the operator left the screen: what following and re-placing use from now on.
    void setPanelGeometry(float distanceM, float widthM, float pitchDownDeg) {
        Profile& p = profiles_[profileIndex_];
        p.panelDistance = distanceM;
        p.panelWidth = widthM;
        p.panelPitchDown = pitchDownDeg;
    }
    /// Head tracking is moving the camera now and the profile wants the comfort vignette.
    bool vignetteWanted() const { return headFollowing_ && profile().vignette; }
    /// A short buzz asked for the left (bit 0) and right (bit 1) controller since the last call.
    int takeHapticRequests() { return haptics_.exchange(0); }

    /// Fills hud::kSize floats (hud_layout.h). Any thread.
    void hudSnapshot(float* out) const;
    /// A command from the interface (hud::Command), from any thread; runs at the next tick.
    void post(int command, float a, float b);
    void setVideoSize(int width, int height);
    float videoAspect() const { return videoAspect_.load(); }

  private:
    static void onEvent(const imago_event* event, void* user);
    static void onVideoFrame(const imago_video_frame* frame, void* user);
    void handleEvent(const imago_event& event);
    void notice(const std::string& text);
    void label(uint32_t requestId, const char* what);
    void keepGimbalControl(const imago_state& state, int64_t nowNs);
    float shape(float value) const;
    void setHeadTracking(bool on);
    void run(int command, float a, float b, const imago_state& state, int64_t nowNs);
    void applyZoom();
    void startLog();
    void stopLog();

    jobject activity_;
    jmethodID onVideoSize_ = nullptr;
    jmethodID onNotice_ = nullptr;
    std::vector<Profile> profiles_;
    std::string logDir_;
    size_t profileIndex_ = 0;

    std::unique_ptr<android::VideoDecoder> decoder_;
    imago_session* session_ = nullptr; // XR thread creates and destroys it
    std::atomic<bool> connected_{false};
    std::atomic<bool> linkUp_{false};

    Input last_;
    int zoomDirection_ = 0; // what the camera was last told
    int stickZoom_ = 0;
    int uiZoom_ = 0;
    struct Posted {
        int command;
        float a, b;
    };
    std::mutex postedMutex_;
    std::vector<Posted> posted_;
    bool headOn_ = false;
    bool headStarted_ = false; // headOnAtStart applied for this session
    bool headHeld_ = false;    // the clutch holds the gimbal (left grip not pressed)
    bool headFollowing_ = false;

    int32_t lastHeadFault_ = 0; // to notice a fault once
    std::atomic<bool> placePanel_{false};
    std::atomic<int> haptics_{0};
    std::atomic<bool> sheetOpen_{false};
    std::atomic<bool> passthroughActive_{false};
    int grab_ = 0; // XR thread
    // AI detection as asked: the payload reports no state, and its acknowledgement seldom
    // comes back through Herelink (flight 2026-11-13).
    bool aiOn_ = false;
    int64_t aiSinceNs_ = 0;       // 0 until the first tick after it was asked
    uint32_t aiFrame_ = 0;        // detection_frame then
    bool aiWarned_ = false;
    // The payload's settings behind the Camera sheet and the ISO button.
    std::atomic<int> lrfMode_{-1}; // LRF_MODE as the camera last told, or as asked; -1 unknown
    bool settingsRead_ = false;    // LRF_MODE asked for since this link came up (XR thread)
    int64_t nextWebReadNs_ = 0;    // when to ask the payload's web page again, until it answers
    // The page did not answer since this link came up: said once, and the ISO button greys.
    std::atomic<bool> webFailed_{false};
    std::atomic<bool> webWarned_{false};
    int64_t lrfReadAtNs_ = 0;      // when to read LRF_MODE back after setting it; 0: nothing due
    // The stream settings as asked, by imago_stream_camera: the payload reports none back.
    std::array<float, 3> streamKbps_{};        // 0 not asked
    std::array<int, 3> streamLevel_{-1, -1, -1}; // -1 not asked
    bool logOn_ = false;      // a .tlog is being written
    int64_t logStartNs_ = 0;  // 0 until the first tick after it started
    bool pictureOnly_ = false; // the interface is hidden (menu button, or its pill)
    // The pan limit's buzz: on coming near it, and again for every 5 degrees further.
    bool panNear_ = false;
    float panBuzzedDeg_ = 0;
    // Gimbal manager: when control is nobody's and we did not give it up, take it again.
    bool controlReleasedByUs_ = false;
    int64_t nextControlNs_ = 0;

    mutable std::mutex labelsMutex_;
    std::unordered_map<uint32_t, std::string> labels_; // request id -> what it was

    std::atomic<float> videoAspect_{16.0f / 9.0f};
    mutable std::mutex stateMutex_;
    imago_state state_{}; // the latest snapshot, for the HUD thread
    // What else the HUD shows, written by the XR thread under stateMutex_.
    struct HudExtra {
        Pointer pointer;
        bool triggerDown = false;
        uint32_t clicks = 0;
        float clickX = 0, clickY = 0;
        size_t profileIndex = 0;
        float headGain = 0.6f;
        int gimbalProtocol = 0;
        float roomDim = 0.35f;
        float headZoomComp = 0;
        bool followHead = true;
        bool clutch = false;
        bool vignette = true;
        bool held = false;
        int grab = 0;
        bool pictureOnly = false;
        bool logOn = false;
        float logSeconds = 0;
        bool logDetailed = true;
        float ctlMaxSpeed = 60, ctlZoomComp = 0.5f, ctlExpo = 0.2f, ctlFineAim = 2;
        bool aiOn = false;
        bool controllerLabels = true;
        int headMode = IMAGO_HEAD_TRACK_ANGLE;
        int maxVideoLagMs = 500;
        imago_web_ir_settings web{};
        int lrfMode = -1;
        bool viewOnly = false;
        std::array<float, 3> streamKbps{};
        std::array<int, 3> streamLevel{-1, -1, -1};
    } extra_;
};

} // namespace imago::quest

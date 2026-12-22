#pragma once

// Simulated Gremsy Orus L: answers the MAVLink protocol described in docs/protocol/orus-l.md.
// Used by the core's integration tests and as a development stand-in for the real payload.

#include "mavlink/mavlink.h"
#include "platform/socket.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <array>
#include <deque>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace imago::sim {

class OrusSimulator {
  public:
    struct Options {
        uint16_t port = 14566;            // MAVLink port we listen on (0 = any free port)
        std::string streamUri = "rtsp://127.0.0.1:8554/live";
        bool acknowledgeCommands = true;  // false: never send COMMAND_ACK / PARAM_EXT_ACK
        // false: PARAM_EXT_REQUEST_READ goes unanswered, as through Herelink + PX4 forwarding
        // (0 of 17 on 2026-12-22, against 21 of 21 by address).
        bool answerReads = true;
        // The first this many TRACK_MODE settings are lost on the way: received, but neither
        // applied nor acknowledged.
        int loseDetectionSets = 0;
        float headingDeg = 30;            // vehicle heading reported as delta_yaw
        // Push mode (like Herelink): send to this endpoint before anyone talks to us.
        std::optional<net::Endpoint> pushTo;
        bool verbose = false;
        // A ground unit forwarding the aircraft's MAVLink beside the payload's own link, as a
        // Herelink does to UDP 14550 of its clients while an app talks to the Orus L's address:
        // every message also goes to this endpoint, and the autopilot's go only there (the
        // autopilot is not on the payload's Ethernet).
        std::optional<net::Endpoint> forwardTo;
        // Also play a PX4-like autopilot (1/1) with a gimbal manager in front of the gimbal:
        // it holds primary control itself at first, and only moves the gimbal for whoever does.
        bool autopilot = false;
        // A Herelink's radio (42/68) reporting RADIO_STATUS once a second with these
        // magnitudes, as the real one does every 0.6 s (95 is -95 dBm). 0: no radio. With
        // forwardTo it is heard there alone, like the autopilot.
        int radioRssi = 0;
        int radioNoise = 0;
        // Acknowledge tracking commands but leave the tracker as it is, like a real Orus L did
        // in the field (2026-10-15).
        bool ignoreTracking = false;
        // The gimbal turns to a new tracking target at once and the box lands in the centre,
        // as a real tracker shows it a moment after a point far from the centre (2026-10-16).
        bool centreTarget = false;
        // The IR camera has Gremsy's F1 gain and isotherm settings (C_T_G, C_T_ISO_*,
        // C_T_RGn_*). false: it neither answers nor accepts them.
        bool isotherm = true;
        // With isotherm: software v307.54's single threshold (C_T_ISO_THR) instead of the
        // regions and the unit, which it rejects (bench 2026-12-22).
        bool isothermThreshold = false;
        // How fast the gimbal really turns for the rate asked. A real Orus L turned at about
        // a quarter of it (ground tests 2026-10-27, docs/protocol/orus-l.md).
        float gimbalRateScale = 1.0f;
        // -1: the gimbal turns the other way for a positive rate. The head tracking loop must
        // cope with either convention (it checks it against the attitude).
        float gimbalRateSign = 1.0f;
        // Rates under this are ignored, as the Orus L does under about 2 deg/s (ground test
        // 2026-11-09). 0: every rate moves the gimbal.
        float gimbalRateFloorDps = 0;
        // Angle setpoints land this far right in yaw, as the Orus L's did (+1.5-2.2 deg one
        // session, -18 the next; ground tests 2026-11-09). MOUNT_ORIENTATION's yaw_absolute
        // tells it, as the Orus L's does.
        float angleYawBiasDeg = 0;
        // The vehicle turns this fast (a loiter: 3-9 deg/s in the flight of 2026-11-13). In
        // lock the gimbal holds its direction over the ground, so its yaw to the nose runs
        // the other way, and yaw_absolute, the frame of its angle setpoints, stays put.
        float turnRateDps = 0;
        // A rate (and its stop) takes effect this late. With Autospeed off the Orus L starts
        // ~0.6 s late and keeps going ~0.7 s after the stop (ground test 2026-10-28): what
        // made the first head tracking loop run past its target.
        int gimbalRateDelayMs = 0;
        // Software before v307.54: the gimbal's mode is GB_MODE (PARAM_EXT_SET) and the flags of
        // GIMBAL_DEVICE_SET_ATTITUDE do not change it. From v307.54 it is the other way round:
        // every setpoint's flags set the mode (YAW_LOCK lock, RETRACT off, 0x4000 mapping,
        // NEUTRAL a reset) and GB_MODE is gone from the camera definition (Gremsy's command
        // list v2.1.0 and example gimbal_set_mode.cpp, read 2026-12-21).
        bool gimbalModeByParam = false;
        // A mode asked by flags shows in the gimbal's status this late. The Orus L reported
        // NEUTRAL about 0.3 s after a reset (ground tests 2026-10-27); the same is assumed for
        // the other modes (unverified).
        int gimbalModeDelayMs = 300;
    };

    struct Received {
        std::vector<mavlink_command_long_t> commands;
        std::vector<mavlink_param_ext_set_t> params;
        std::vector<std::pair<int64_t, mavlink_gimbal_device_set_attitude_t>> gimbal;
        int heartbeats = 0;
        int managerSetpoints = 0; // GIMBAL_MANAGER_SET_ATTITUDE the manager acted on
        std::vector<uint32_t> managerFlags; // and their flags, in order
        int namedValues = 0;      // NAMED_VALUE_FLOAT: the app records these, never sends them
    };

    ~OrusSimulator();

    bool start(const Options& options, std::string* error);
    void stop();
    uint16_t port() const { return socket_.localPort(); }

    Received received() const;
    void clearReceived();

    // Current simulated values, for tests.
    uint32_t param(const std::string& id) const;

    // Another controller (the autopilot on the payload's serial port, a GCS) zooms the camera
    // to `level`; the payload acknowledges that command to (system, component).
    void zoomFromElsewhere(float level, uint8_t system, uint8_t component);
    // Options::ignoreTracking, switchable while running.
    void setIgnoreTracking(bool ignore) { ignoreTracking_.store(ignore); }
    // Changes a camera setting as if from the camera's own page: nobody is told.
    void setParam(const std::string& id, uint32_t value);
    // IR flat-field corrections triggered so far.
    int ffcCount() const { return ffcCount_.load(); }
    // The encoder settings of a camera's stream (imago_stream_camera), as last set: bit/s and
    // resolution level. 0 for a camera the payload does not have.
    uint32_t streamBitrate(uint32_t camera) const {
        return camera < streamBitrate_.size() ? streamBitrate_[camera].load() : 0;
    }
    uint32_t streamResolution(uint32_t camera) const {
        return camera < streamLevel_.size() ? streamLevel_[camera].load() : 0;
    }

  private:
    void run();
    // The autopilot's part (Options::autopilot): true if the message was for it.
    bool handleAutopilotMessage(const mavlink_message_t& msg, int64_t nowNs);
    void sendManagerStatus();
    void handle(const mavlink_message_t& msg, const net::Endpoint& from, int64_t nowNs);
    void handleCommand(const mavlink_command_long_t& cmd, int64_t nowNs);
    void handleCustom(const mavlink_command_long_t& cmd);
    // The mode part of a setpoint's flags (software v307.54 and later).
    void takeModeFlags(uint16_t flags, int64_t nowNs);
    void tick(int64_t nowNs);

    void sendHeartbeats();
    void sendAck(uint16_t command, uint8_t result);
    void sendGimbalStatus(int64_t nowNs);
    void sendDebug(uint8_t index, float value);
    void sendDetections();
    void sendCaptureStatus();
    void sendCameraSettings();
    void sendStorage();
    void sendStreamInfo();
    void sendComponentInfo();
    float dataValue(uint8_t index) const;
    float zoomMax() const;
    void moveZoom(float dt);

    template <typename Encode> void send(uint8_t compid, Encode encode);

    Options options_;
    std::atomic<bool> ignoreTracking_{false};
    net::UdpSocket socket_;
    std::thread thread_;
    std::atomic<bool> running_{false};

    mutable std::mutex mutex_;
    Received received_;
    std::map<std::string, uint32_t> params_;

    // Simulation state (simulator thread only, except params_ under mutex_).
    std::optional<net::Endpoint> peer_;
    mavlink_status_t txStatus_{};
    mavlink_status_t autopilotTxStatus_{}; // the autopilot's own sequence numbers
    mavlink_status_t radioTxStatus_{};     // the ground unit's radio's
    mavlink_status_t rxStatus_{};
    mavlink_message_t rxBuffer_{};
    uint8_t clientSystem_ = 1;
    uint8_t clientComponent_ = 0;
    float pitchDeg_ = 0, yawDeg_ = 0;
    float turnedDeg_ = 0; // how far the vehicle has turned (Options::turnRateDps)
    float pitchRate_ = 0, yawRate_ = 0;
    // Rates asked, by time, while gimbalRateDelayMs holds them back.
    std::deque<std::array<float, 3>> delayedRates_; // seconds, pitch, yaw
    float actingPitchRate_ = 0, actingYawRate_ = 0;
    int64_t lastRateNs_ = 0;
    uint16_t gimbalFlags_ = GIMBAL_DEVICE_FLAGS_YAW_LOCK;
    // A mode asked by a setpoint's flags (software v307.54): the latest one, applied when due.
    uint16_t pendingModeFlags_ = 0;
    int64_t pendingModeNs_ = -1; // -1: none
    int64_t neutralFromNs_ = 0;  // the status shows NEUTRAL from..until (a reset)
    int64_t neutralUntilNs_ = 0;
    std::atomic<int> ffcMode_{1}; // 0 manual, 1 auto
    std::atomic<int> ffcCount_{0};
    // Stream encoder settings by imago_stream_camera (index 0 is no camera).
    std::array<std::atomic<uint32_t>, 3> streamBitrate_{0, 4'000'000, 4'000'000};
    std::array<std::atomic<uint32_t>, 3> streamLevel_{};
    int trackingMode_ = 0;   // 0 stop, 1 active, 2 eagle eye
    int trackingState_ = 0;  // 0 idle, 1 tracking, 2 lost
    // The tracker let go because it got a mode or TRACK_MODE while tracking: points do nothing
    // until a stop (bench 2026-12-22).
    bool trackerStuck_ = false;
    float trackX_ = 0, trackY_ = 0, trackW_ = 0, trackH_ = 0;
    bool recording_ = false;
    int64_t recordingStartNs_ = 0;
    int imageCount_ = 0;
    int cameraMode_ = 0;
    float zoomLevel_ = 1.0f;
    int zoomDirection_ = 0;
    float zoomTarget_ = 0; // level the lens travels to, 0 = none
    float reportedZoom_ = 1; // level the last CAMERA_SETTINGS was sent for
    int64_t zoomMovedNs_ = 0;
    // zoomFromElsewhere(), applied by the simulator thread: level (0 = none), ACK target.
    std::atomic<float> foreignZoom_{0};
    std::atomic<uint16_t> foreignTarget_{0};
    uint32_t detectionFrame_ = 0;
    std::map<uint32_t, int64_t> intervalsNs_;  // data index or message id -> interval
    std::map<uint32_t, int64_t> nextSendNs_;
    int64_t nextHeartbeatNs_ = 0;
    int64_t nextGimbalNs_ = 0;
    int64_t nextManagerStatusNs_ = 0;
    // Gimbal manager primary control (autopilot option), simulator thread only.
    uint8_t primarySystem_ = 1;
    uint8_t primaryComponent_ = MAV_COMP_ID_AUTOPILOT1;
};

} // namespace imago::sim

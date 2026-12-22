#pragma once

// Gremsy Orus L wire protocol. See docs/protocol/orus-l.md for the source of every value.
// Functions here are pure: they build MAVLink structs or decode payloads, they never send.

#include "imago/imago_core.h"
#include "mavlink/mavlink.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace imago::orus {

constexpr uint16_t kDefaultPort = 14566;
constexpr uint8_t kPayloadComponentId = MAV_COMP_ID_USER2; // 26
constexpr uint16_t kCustomCommand = MAV_CMD_USER_4;        // 31013

// Coordinate space for tracking and detection boxes on the wire.
constexpr float kFrameWidth = 1920.0f;
constexpr float kFrameHeight = 1080.0f;
// Box the payload uses when the caller does not choose a size.
constexpr float kDefaultTrackBoxPx = 128.0f;

// Camera settings written with PARAM_EXT_SET (uint32 values).
namespace param {
inline constexpr std::string_view kViewSource = "C_SOURCE";
inline constexpr std::string_view kRecordSource = "C_V_REC";
inline constexpr std::string_view kTrackerFunction = "TRACK_MODE";
inline constexpr std::string_view kOsdMode = "OSD_MODE";
inline constexpr std::string_view kGimbalMode = "GB_MODE";
inline constexpr std::string_view kLrfMode = "LRF_MODE";
inline constexpr std::string_view kIrPalette = "C_T_PALETTE";
inline constexpr std::string_view kZoomMode = "C_V_ZM_MODE";
// IR gain and isotherm (Gremsy's F1 thermal core, camera definition version 12 or later).
inline constexpr std::string_view kIrGain = "C_T_G";
inline constexpr std::string_view kIsothermUnit = "C_T_ISO_U"; // 0 Kelvin, 1 Celsius
inline constexpr std::string_view kIsothermMode = "C_T_ISO_M"; // 0 off, 1 on
// Software v307.54: one threshold in Celsius instead of the unit and the regions (2026-12-22).
inline constexpr std::string_view kIsothermThreshold = "C_T_ISO_THR";
// Who the gimbal takes its mode flags from ("Control Flags", new in software v307.54).
inline constexpr std::string_view kControlFlags = "GB_FW_FLAG";
} // namespace param

// Isotherm regions 0..5 split the temperature axis: region n runs from the threshold of
// region n-1 (C_T_RG<n-1>_TMP) to its own; region 0 starts at the camera's minimum and region 5
// has no threshold. Each region has a colour mode (0 off: the palette shows through, 2 linear
// RGB) and a colour at each end of its band.
constexpr uint32_t kControlFlagsAutopilot = 0; // GB_FW_FLAG; 1 onboard computer, 2 SBUS

constexpr int kIsothermRegions = 6;
constexpr uint32_t kIsothermColourOff = 0;
constexpr uint32_t kIsothermColourLinear = 2;
constexpr uint32_t kIsothermColourBlack = 0;
constexpr uint32_t kIsothermColourRed = 9;
constexpr uint32_t kIsothermUnitCelsius = 1;
std::string isothermParam(int region, std::string_view field); // field "CLR_M", "TMP", ...

// IR palettes by thermal core (imago_ir_palette_name).
struct IrPalette {
    std::string_view name;
    std::array<uint32_t, 8> colours; // 0xRRGGBB, cold to hot
    size_t count;
};
const IrPalette* irPalette(int32_t irCameraType, uint32_t index);

// Top of the EO zoom range for a C_V_ZM_MODE value; 0 when the mode is unknown.
constexpr float kZoomCombinedMax = 300.0f;
float zoomMaxForMode(int32_t mode);

// The levels the camera steps through, by the index of its level setting: C_V_ZM_CB_LV in
// combined mode (1, 2, 4, ..., 22, 25, 50, ..., 300x), C_V_ZM_SR_LV in super resolution
// (1, 2, 4, ..., 22, 25x). An unknown mode uses the combined table.
std::span<const float> zoomLevels(int32_t mode);
std::string_view zoomLevelParam(int32_t mode);
// CAMERA_SETTINGS.zoomLevel is a percentage of the current mode's own range, so with the level
// it tells the mode apart (2x: 16.9 % combined, 32.4 % super resolution; bench 2026-12-22).
float zoomPercentForLevel(int32_t mode, float level);
// The mode in which `level` reads as `percent`, IMAGO_ZOOM_MODE_UNKNOWN when they do not tell
// (near 1x both modes read 0 %).
int32_t zoomModeFromPercent(float level, float percent);
// Index of the level nearest to `level` on a log scale (each step weighs the same).
size_t nearestZoomIndex(std::span<const float> levels, float level);

// Values the payload manager streams as DEBUG(ind, value) once a rate is requested.
enum class DataIndex : uint8_t {
    EoZoom = 0,
    IrZoom = 1,
    LrfRange = 2,
    TrackX = 3,
    TrackY = 4,
    TrackW = 5,
    TrackH = 6,
    TrackStatus = 7,
    LrfOffsetX = 8,
    LrfOffsetY = 9,
    TargetLon = 10,
    TargetLat = 11,
    TargetAlt = 12,
    PayloadLon = 13,
    PayloadLat = 14,
    PayloadAlt = 15,
    AppVersionX = 16,
    AppVersionY = 17,
    AppVersionZ = 18,
    ViewMode = 19,
    RecordSource = 20,
    IrType = 21,
    IrPalette = 22,
    IrFfcMode = 23,
    GimbalMode = 24,
    IrTempMax = 25,
    IrTempMin = 26,
    IrTempMean = 27,
    Count = 28,
};

// Where commands go. IDs are learned from the payload's own messages.
struct Targets {
    uint8_t payloadSystem = 1;
    uint8_t payloadComponent = kPayloadComponentId;
    uint8_t cameraSystem = 1;
    uint8_t cameraComponent = MAV_COMP_ID_CAMERA2; // 101
    uint8_t gimbalSystem = 1;
    uint8_t gimbalComponent = MAV_COMP_ID_GIMBAL; // 154
    // The autopilot, where the gimbal manager runs (PX4).
    uint8_t autopilotSystem = 1;
    uint8_t autopilotComponent = MAV_COMP_ID_AUTOPILOT1;
};

bool isCameraComponent(uint8_t componentId);
bool isGimbalComponent(uint8_t componentId);
// Payload manager, camera or gimbal: every component that belongs to the Orus L.
bool isPayloadComponent(uint8_t componentId);

// --- Builders ---------------------------------------------------------------------------------

mavlink_heartbeat_t heartbeat();

mavlink_command_long_t commandLong(uint8_t system, uint8_t component, uint16_t command,
                                   const std::array<float, 7>& params);

// PARAM_EXT_SET with a uint32 value, as the Orus L expects for every camera setting.
mavlink_param_ext_set_t setCameraParam(const Targets& t, std::string_view id, uint32_t value);
mavlink_param_ext_request_list_t requestCameraParams(const Targets& t);
mavlink_param_ext_request_read_t requestCameraParam(const Targets& t, std::string_view id);
// Value of a PARAM_EXT_VALUE or PARAM_EXT_ACK, read the way setCameraParam writes it.
uint32_t paramExtUint(const char (&value)[128]);

mavlink_command_long_t takePhoto(const Targets& t);
mavlink_command_long_t startRecording(const Targets& t);
mavlink_command_long_t stopRecording(const Targets& t);
mavlink_command_long_t zoomContinuous(const Targets& t, int direction);
// Standard MAV_CMD_SET_CAMERA_ZOOM with ZOOM_TYPE_RANGE: percent 0..100 of the current mode's
// range. Gremsy's custom "zoom to level" (group 2, function 0, sub 4) did not move a real
// Orus L (field test 2026-10-14); this is how Gremsy's SDK zooms to a position.
mavlink_command_long_t zoomRange(const Targets& t, float percent);
// Level <-> range percent, linear over the zoom factor from 1x to maxLevel.
// (Unverified on the Orus L: it may map the percent differently, e.g. over its level table.)
float zoomPercentForLevel(float level, float maxLevel);
float zoomLevelForPercent(float percent, float maxLevel);
mavlink_command_long_t focusContinuous(const Targets& t, int direction);
mavlink_command_long_t autoFocus(const Targets& t);

mavlink_command_long_t trackingMode(const Targets& t, imago_tracking_mode mode);
// Box in wire pixels (1920 x 1080), (x, y) = centre point.
mavlink_command_long_t trackingPosition(const Targets& t, float x, float y, float w, float h);

// IR flat-field correction: trigger one now, or set the mode (automatic or manual).
mavlink_command_long_t irFfcTrigger(const Targets& t);
mavlink_command_long_t irFfcMode(const Targets& t, bool automatic);

// Stream settings (custom command, group 4 function 2): setting 0 bitrate in bit/s, 1 resolution
// level. cameraId is an imago_stream_camera.
mavlink_command_long_t streamSetting(const Targets& t, uint32_t cameraId, uint32_t setting,
                                     uint32_t value);
// The picture size of each resolution level of a camera's stream; empty for an unknown camera.
struct StreamSize {
    uint32_t width;
    uint32_t height;
};
std::span<const StreamSize> streamResolutions(uint32_t cameraId);

mavlink_command_long_t requestVideoStreamInformation(const Targets& t);
mavlink_command_long_t requestComponentInformation(const Targets& t);
mavlink_command_long_t requestStorageInformation(const Targets& t);
mavlink_command_long_t requestCaptureStatus(const Targets& t);
mavlink_command_long_t requestFieldOfView(const Targets& t, uint8_t cameraId);
// Rate for one DataIndex value (or a real message ID such as MAVLINK_MSG_ID_V2_EXTENSION).
// intervalMs = 0 stops it.
mavlink_command_long_t setDataInterval(const Targets& t, uint32_t indexOrMessageId,
                                       uint32_t intervalMs);

// Gimbal modes as GIMBAL_DEVICE_SET_ATTITUDE flags. From payload software v307.54 every
// setpoint's flags set the gimbal's mode and GB_MODE must not be used (Gremsy's command list
// v2.1.0, 2026-11-09; example gimbal_set_mode.cpp): YAW_LOCK lock, none follow, RETRACT off
// (motors down), bit 14 mapping, NEUTRAL a reset (a pulse: set, then cleared).
inline constexpr uint16_t kGimbalFlagMapping = 0x4000;
inline constexpr uint16_t kGimbalModeFlags = GIMBAL_DEVICE_FLAGS_RETRACT | GIMBAL_DEVICE_FLAGS_NEUTRAL |
                                             GIMBAL_DEVICE_FLAGS_YAW_LOCK | kGimbalFlagMapping;
// current with its mode bits replaced by those of mode, as Gremsy's examples build them: off and
// mapping keep the lock bit, so leaving them returns to lock or follow; a reset (home) adds
// NEUTRAL to lock or follow, motors on, out of mapping.
uint16_t gimbalModeFlags(uint16_t current, imago_gimbal_mode mode);

// flags: the gimbal's mode as the session holds it (gimbalModeFlags), since the gimbal takes
// its mode from every setpoint.
mavlink_gimbal_device_set_attitude_t gimbalRate(const Targets& t, uint16_t flags, float pitchDps,
                                                float yawDps);
mavlink_gimbal_device_set_attitude_t gimbalAngle(const Targets& t, uint16_t flags, float pitchDeg,
                                                 float yawDeg);

// MAV_CMD_DO_MOUNT_CONTROL to the gimbal. rate = true: values are deg/s, else degrees.
mavlink_command_long_t mountControl(const Targets& t, float pitch, float yaw, bool rate);

// Gimbal manager (MAVLink gimbal protocol v2) on the autopilot. Primary control: take it with
// our own ids (PX4 reads -2 as "the autopilot itself", not the sender), give it back with -3
// ("remove control if the sender holds it").
mavlink_command_long_t gimbalManagerTakeControl(const Targets& t, uint8_t ourSystem,
                                                uint8_t ourComponent);
mavlink_command_long_t gimbalManagerReleaseControl(const Targets& t);
mavlink_gimbal_manager_set_attitude_t gimbalManagerRate(const Targets& t, uint32_t flags,
                                                        float pitchDps, float yawDps);
mavlink_gimbal_manager_set_attitude_t gimbalManagerAngle(const Targets& t, uint32_t flags,
                                                         float pitchDeg, float yawDeg);
// GIMBAL_MANAGER_STATUS from the autopilot every intervalMs.
mavlink_command_long_t requestGimbalManagerStatus(const Targets& t, uint32_t intervalMs);

// --- Decoders ---------------------------------------------------------------------------------

imago_gimbal_mode gimbalModeFromFlags(uint16_t flags);
// Whether GIMBAL_DEVICE_ATTITUDE_STATUS reports yaw relative to North rather than to the
// vehicle. Explicit frame flags win; without them, YAW_LOCK means North (MAVLink legacy rule).
bool yawInEarthFrame(uint16_t flags);

struct TrackStatus {
    imago_tracking_mode mode;
    imago_tracking_state state;
};
TrackStatus decodeTrackStatus(float raw);

struct DetectionPacket {
    uint32_t frameId = 0;
    uint8_t count = 0;
    imago_detection boxes[IMAGO_MAX_DETECTIONS] = {};
};

// Decodes a V2_EXTENSION detection payload. Boxes are converted to normalized coordinates.
// Returns nullopt for other message types, a bad magic or an unknown version.
std::optional<DetectionPacket> decodeDetections(const mavlink_v2_extension_t& ext);

} // namespace imago::orus

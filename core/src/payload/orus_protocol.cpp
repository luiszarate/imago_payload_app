#include "payload/orus_protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace imago::orus {

namespace {

constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// Custom command groups (param1 of MAV_CMD_USER_4).
constexpr float kGroupCamera = 2.0f;
constexpr float kGroupPayload = 4.0f;

constexpr uint16_t kDetectionMessageType = 0x4001;
constexpr uint16_t kDetectionMagic = 0x4744;
constexpr uint8_t kDetectionVersion = 1;
constexpr size_t kDetectionHeaderSize = 8;
constexpr size_t kDetectionBoxSize = 12;

uint16_t readU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

uint32_t readU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

mavlink_command_long_t toPayload(const Targets& t, const std::array<float, 7>& params) {
    return commandLong(t.payloadSystem, t.payloadComponent, kCustomCommand, params);
}

mavlink_command_long_t toCamera(const Targets& t, uint16_t command,
                                const std::array<float, 7>& params) {
    return commandLong(t.cameraSystem, t.cameraComponent, command, params);
}

} // namespace

bool isCameraComponent(uint8_t componentId) {
    return componentId >= MAV_COMP_ID_CAMERA && componentId <= MAV_COMP_ID_CAMERA6;
}

bool isGimbalComponent(uint8_t componentId) {
    return componentId == MAV_COMP_ID_GIMBAL ||
           (componentId >= MAV_COMP_ID_GIMBAL2 && componentId <= MAV_COMP_ID_GIMBAL6);
}

bool isPayloadComponent(uint8_t componentId) {
    return componentId == kPayloadComponentId || isCameraComponent(componentId) ||
           isGimbalComponent(componentId);
}

mavlink_heartbeat_t heartbeat() {
    mavlink_heartbeat_t m{};
    m.type = MAV_TYPE_ONBOARD_CONTROLLER;
    m.autopilot = MAV_AUTOPILOT_INVALID;
    m.base_mode = 0;
    m.custom_mode = 0;
    m.system_status = MAV_STATE_ACTIVE;
    m.mavlink_version = 3;
    return m;
}

mavlink_command_long_t commandLong(uint8_t system, uint8_t component, uint16_t command,
                                   const std::array<float, 7>& params) {
    mavlink_command_long_t m{};
    m.target_system = system;
    m.target_component = component;
    m.command = command;
    m.confirmation = 0;
    m.param1 = params[0];
    m.param2 = params[1];
    m.param3 = params[2];
    m.param4 = params[3];
    m.param5 = params[4];
    m.param6 = params[5];
    m.param7 = params[6];
    return m;
}

mavlink_param_ext_set_t setCameraParam(const Targets& t, std::string_view id, uint32_t value) {
    mavlink_param_ext_set_t m{};
    m.target_system = t.cameraSystem;
    m.target_component = t.cameraComponent;
    std::memcpy(m.param_id, id.data(), std::min(id.size(), sizeof(m.param_id)));
    // The Orus L reads the value as raw little-endian bytes of a uint32.
    const uint8_t bytes[4] = {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8),
                              static_cast<uint8_t>(value >> 16), static_cast<uint8_t>(value >> 24)};
    std::memcpy(m.param_value, bytes, sizeof(bytes));
    m.param_type = MAV_PARAM_EXT_TYPE_UINT32;
    return m;
}

mavlink_param_ext_request_list_t requestCameraParams(const Targets& t) {
    mavlink_param_ext_request_list_t m{};
    m.target_system = t.cameraSystem;
    m.target_component = t.cameraComponent;
    return m;
}

mavlink_param_ext_request_read_t requestCameraParam(const Targets& t, std::string_view id) {
    mavlink_param_ext_request_read_t m{};
    m.target_system = t.cameraSystem;
    m.target_component = t.cameraComponent;
    m.param_index = -1; // by name
    std::memcpy(m.param_id, id.data(), std::min(id.size(), sizeof(m.param_id)));
    return m;
}

uint32_t paramExtUint(const char (&value)[128]) {
    return readU32(reinterpret_cast<const uint8_t*>(value));
}

namespace {

constexpr std::array<float, 24> kCombinedZoomLevels = {
    1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300};
constexpr std::array<float, 13> kSuperResolutionZoomLevels = {1,  2,  4,  6,  8,  10, 12,
                                                              14, 16, 18, 20, 22, 25};

} // namespace

std::span<const float> zoomLevels(int32_t mode) {
    if (mode == IMAGO_ZOOM_MODE_SUPER_RESOLUTION) {
        return kSuperResolutionZoomLevels;
    }
    return kCombinedZoomLevels;
}

std::string_view zoomLevelParam(int32_t mode) {
    return mode == IMAGO_ZOOM_MODE_SUPER_RESOLUTION ? "C_V_ZM_SR_LV" : "C_V_ZM_CB_LV";
}

size_t nearestZoomIndex(std::span<const float> levels, float level) {
    const float target = std::log(std::max(level, 1e-3f));
    size_t best = 0;
    float bestDistance = std::numeric_limits<float>::max();
    for (size_t i = 0; i < levels.size(); ++i) {
        const float distance = std::fabs(std::log(levels[i]) - target);
        if (distance < bestDistance) {
            best = i;
            bestDistance = distance;
        }
    }
    return best;
}

namespace {

struct ZoomPercent {
    float level;
    float percent;
};

// Combined mode as measured on our Orus L (2026-12-22, logs/cli-20261222-zoom.tlog); 300x is the
// end of the range. Super resolution is the same curve scaled to end at 25x.
constexpr std::array<ZoomPercent, 9> kCombinedPercents{{{1, 0},
                                                        {2, 16.9f},
                                                        {4, 29.2f},
                                                        {6, 35.3f},
                                                        {10, 42.0f},
                                                        {20, 49.7f},
                                                        {25, 52.1f},
                                                        {50, 78.2f},
                                                        {300, 100}}};
constexpr float kCombinedPercentAt25x = 52.1f;

float combinedPercent(float level) {
    for (size_t i = 1; i < kCombinedPercents.size(); ++i) {
        const auto& a = kCombinedPercents[i - 1];
        const auto& b = kCombinedPercents[i];
        if (level <= b.level) {
            const float t = std::log(std::max(level, a.level) / a.level) / std::log(b.level / a.level);
            return a.percent + t * (b.percent - a.percent);
        }
    }
    return 100;
}

} // namespace

float zoomPercentForLevel(int32_t mode, float level) {
    const float percent = combinedPercent(level);
    return mode == IMAGO_ZOOM_MODE_SUPER_RESOLUTION
               ? std::min(100.0f, percent * 100 / kCombinedPercentAt25x)
               : percent;
}

int32_t zoomModeFromPercent(float level, float percent) {
    // Under this both modes read close to 0 % and the curve is not measured.
    constexpr float kMinLevel = 1.9f;
    if (!std::isfinite(level) || !std::isfinite(percent) || level < kMinLevel || percent <= 0) {
        return IMAGO_ZOOM_MODE_UNKNOWN;
    }
    if (level > IMAGO_EO_ZOOM_OPTICAL_MAX * 1.02f) {
        return IMAGO_ZOOM_MODE_COMBINED; // super resolution ends there
    }
    // Super resolution reads 1.92 times the combined percentage; in between, neither.
    const float ratio = percent / combinedPercent(level);
    if (ratio > 0.8f && ratio < 1.25f) {
        return IMAGO_ZOOM_MODE_COMBINED;
    }
    return ratio > 1.6f && ratio < 2.3f ? IMAGO_ZOOM_MODE_SUPER_RESOLUTION : IMAGO_ZOOM_MODE_UNKNOWN;
}

float zoomMaxForMode(int32_t mode) {
    switch (mode) {
    case IMAGO_ZOOM_MODE_COMBINED:
        return kZoomCombinedMax;
    case IMAGO_ZOOM_MODE_SUPER_RESOLUTION:
        return IMAGO_EO_ZOOM_OPTICAL_MAX;
    default:
        return 0;
    }
}

mavlink_command_long_t takePhoto(const Targets& t) {
    return toCamera(t, MAV_CMD_IMAGE_START_CAPTURE, {0, 0, 1, 0, 0, 0, 0});
}

mavlink_command_long_t startRecording(const Targets& t) {
    return toCamera(t, MAV_CMD_VIDEO_START_CAPTURE, {0, 0, 0, 0, 0, 0, 0});
}

mavlink_command_long_t stopRecording(const Targets& t) {
    return toCamera(t, MAV_CMD_VIDEO_STOP_CAPTURE, {0, 0, 0, 0, 0, 0, 0});
}

mavlink_command_long_t zoomContinuous(const Targets& t, int direction) {
    const float value = direction > 0 ? 1.0f : (direction < 0 ? -1.0f : 0.0f);
    return toCamera(t, MAV_CMD_SET_CAMERA_ZOOM,
                    {static_cast<float>(ZOOM_TYPE_CONTINUOUS), value, 0, 0, 0, 0, 0});
}

mavlink_command_long_t zoomRange(const Targets& t, float percent) {
    return toCamera(t, MAV_CMD_SET_CAMERA_ZOOM,
                    {static_cast<float>(ZOOM_TYPE_RANGE), std::clamp(percent, 0.0f, 100.0f), 0, 0,
                     0, 0, 0});
}

float zoomPercentForLevel(float level, float maxLevel) {
    if (!(maxLevel > 1.0f)) {
        return 0.0f;
    }
    return std::clamp((level - 1.0f) / (maxLevel - 1.0f) * 100.0f, 0.0f, 100.0f);
}

float zoomLevelForPercent(float percent, float maxLevel) {
    if (!(maxLevel > 1.0f)) {
        return 1.0f;
    }
    return 1.0f + std::clamp(percent, 0.0f, 100.0f) / 100.0f * (maxLevel - 1.0f);
}

mavlink_command_long_t focusContinuous(const Targets& t, int direction) {
    const float value = direction > 0 ? 1.0f : (direction < 0 ? -1.0f : 0.0f);
    return toCamera(t, MAV_CMD_SET_CAMERA_FOCUS,
                    {static_cast<float>(FOCUS_TYPE_CONTINUOUS), value, 0, 0, 0, 0, 0});
}

mavlink_command_long_t autoFocus(const Targets& t) {
    return toCamera(t, MAV_CMD_SET_CAMERA_FOCUS,
                    {static_cast<float>(FOCUS_TYPE_AUTO), 0, 0, 0, 0, 0, 0});
}

mavlink_command_long_t trackingMode(const Targets& t, imago_tracking_mode mode) {
    return toPayload(t, {kGroupPayload, 0.0f, 0.0f, static_cast<float>(mode), 0, 0, 0});
}

mavlink_command_long_t trackingPosition(const Targets& t, float x, float y, float w, float h) {
    return toPayload(t, {kGroupPayload, 0.0f, 1.0f, x, y, w, h});
}

mavlink_command_long_t irFfcTrigger(const Targets& t) {
    return toPayload(t, {kGroupCamera, 7.0f, 0, 0, 0, 0, 0});
}

mavlink_command_long_t irFfcMode(const Targets& t, bool automatic) {
    return toPayload(t, {kGroupCamera, 6.0f, automatic ? 1.0f : 0.0f, 0, 0, 0, 0});
}

std::string isothermParam(int region, std::string_view field) {
    std::string id = "C_T_RG";
    id += static_cast<char>('0' + region);
    id += '_';
    id += field;
    return id;
}

namespace {

// Names from Gremsy's SDK (orusl_sdk.h). F1 colours are our approximation of each palette.
constexpr IrPalette kF1Palettes[IMAGO_IR_PALETTE_COUNT] = {
    {"White hot", {0x000000, 0xFFFFFF}, 2},
    {"Black hot", {0xFFFFFF, 0x000000}, 2},
    {"Rainbow", {0x1E0A6E, 0x0050FF, 0x00C8C8, 0x00D200, 0xFFE600, 0xFF7800, 0xE60000}, 7},
    {"Rainbow HC",
     {0x000000, 0x5000A0, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFFFF00, 0xFF0000, 0xFFFFFF}, 8},
    {"Ironbow", {0x000000, 0x2A0A6E, 0x8C1A8C, 0xE0402A, 0xFF9A00, 0xFFE060, 0xFFFFFF}, 7},
    {"Lava", {0x000000, 0x1A1A7A, 0x7A1A9A, 0xD02040, 0xFF7A00, 0xFFE000}, 6},
    {"Arctic", {0x000040, 0x0040C0, 0x00A0E0, 0xA0E0FF, 0xFFD060, 0xFFA000}, 6},
    {"Globow", {0x000000, 0x6A1B9A, 0xD04080, 0xFF9050, 0xFFE0A0, 0xFFFFFF}, 6},
    {"Graded fire", {0x000000, 0x600000, 0xC02000, 0xFF7000, 0xFFC000, 0xFFFFA0}, 6},
    {"Hottest", {0x000000, 0x808080, 0xD0D0D0, 0xFF2000}, 4},
};

// G1: the core in our Orus L (field check 2026-10-16: each index looked like its G1 name). The
// colours are sampled from that day's pictures, coldest first.
constexpr IrPalette kG1Palettes[IMAGO_IR_PALETTE_COUNT] = {
    {"White hot", {0x000000, 0xFFFFFF}, 2},
    {"Fulgurite", {0x400000, 0xA00000, 0xF02000, 0xFF6000, 0xFFC000, 0xFFFF80, 0xFFFFFF}, 7},
    {"Iron red",
     {0x10104A, 0x3A1A8A, 0x8A1AA0, 0xD02080, 0xFF5020, 0xFFA000, 0xFFE040, 0xFFFFC0}, 8},
    {"Hot iron", {0x0A2828, 0x1E5A5A, 0x3C8070, 0x90B058, 0xFFE030, 0xFF8000, 0xF01000}, 7},
    {"Medical",
     {0x9020C0, 0x4030E0, 0x20A0F0, 0x30E0A0, 0x80F040, 0xF0F020, 0xFF3010, 0xFF80A0}, 8},
    {"Arctic",
     {0x1010A0, 0x1050E0, 0x20B080, 0x70E020, 0xE0F000, 0xFF6000, 0xFF1040, 0xFF60D0}, 8},
    {"Rainbow 1",
     {0xC020D0, 0x6020F0, 0x2040FF, 0x20C0FF, 0x40F060, 0xF0F020, 0xFF6000, 0xF01010}, 8},
    {"Rainbow 2",
     {0x1020B0, 0x1060F0, 0x20C0F0, 0x60F0A0, 0xC0F040, 0xFFC000, 0xFF4000, 0xC00000}, 8},
    {"Tint", {0x101010, 0x606060, 0xA0A0A0, 0xE0E0E0, 0xFF4040, 0xE00000}, 6},
    {"Black hot", {0xFFFFFF, 0x000000}, 2},
};

// Which raw ir_camera_type values are the F1 core: none seen yet. Our Orus L has the G1, so
// every type gets the G1 names until a payload with the F1 shows up and reports its value.
bool isF1(int32_t /*irCameraType*/) { return false; }

} // namespace

const IrPalette* irPalette(int32_t irCameraType, uint32_t index) {
    if (index >= IMAGO_IR_PALETTE_COUNT) {
        return nullptr;
    }
    return isF1(irCameraType) ? &kF1Palettes[index] : &kG1Palettes[index];
}

mavlink_command_long_t streamSetting(const Targets& t, uint32_t cameraId, uint32_t setting,
                                     uint32_t value) {
    return toPayload(t, {kGroupPayload, 2.0f, static_cast<float>(cameraId),
                         static_cast<float>(setting), static_cast<float>(value), 0, 0});
}

std::span<const StreamSize> streamResolutions(uint32_t cameraId) {
    // From the usage text of Gremsy's stream resolution example (read 2026-11-13).
    static constexpr StreamSize kEo[] = {{1920, 1080}, {1280, 720}, {960, 540}};
    static constexpr StreamSize kIr[] = {{1280, 1024}, {640, 512}, {480, 384}, {320, 256},
                                         {160, 128}};
    switch (cameraId) {
    case IMAGO_STREAM_CAMERA_EO:
        return kEo;
    case IMAGO_STREAM_CAMERA_IR:
        return kIr;
    default:
        return {};
    }
}

mavlink_command_long_t requestVideoStreamInformation(const Targets& t) {
    return toCamera(t, MAV_CMD_REQUEST_VIDEO_STREAM_INFORMATION, {0, 0, 0, 0, 0, 0, 0});
}

mavlink_command_long_t requestComponentInformation(const Targets& t) {
    return commandLong(t.payloadSystem, t.payloadComponent, MAV_CMD_REQUEST_MESSAGE,
                       {static_cast<float>(MAVLINK_MSG_ID_COMPONENT_INFORMATION_BASIC), 0, 0, 0, 0,
                        0, 0});
}

mavlink_command_long_t requestStorageInformation(const Targets& t) {
    return toCamera(t, MAV_CMD_REQUEST_STORAGE_INFORMATION, {0, 0, 0, 0, 0, 0, 0});
}

mavlink_command_long_t requestCaptureStatus(const Targets& t) {
    return toCamera(t, MAV_CMD_REQUEST_CAMERA_CAPTURE_STATUS, {0, 0, 0, 0, 0, 0, 0});
}

mavlink_command_long_t requestFieldOfView(const Targets& t, uint8_t cameraId) {
    return toCamera(t, MAV_CMD_REQUEST_MESSAGE,
                    {static_cast<float>(MAVLINK_MSG_ID_CAMERA_FOV_STATUS),
                     static_cast<float>(cameraId), 0, 0, 0, 0, 0});
}

mavlink_command_long_t setDataInterval(const Targets& t, uint32_t indexOrMessageId,
                                       uint32_t intervalMs) {
    // p7 = 1: the payload answers to the requester.
    return commandLong(t.payloadSystem, t.payloadComponent, MAV_CMD_SET_MESSAGE_INTERVAL,
                       {static_cast<float>(indexOrMessageId),
                        static_cast<float>(intervalMs) * 1000.0f, 0, 0, 0, 0, 1.0f});
}

mavlink_gimbal_device_set_attitude_t gimbalRate(const Targets& t, uint16_t flags, float pitchDps,
                                                float yawDps) {
    mavlink_gimbal_device_set_attitude_t m{};
    m.target_system = t.gimbalSystem;
    m.target_component = t.gimbalComponent;
    m.flags = flags;
    m.q[0] = m.q[1] = m.q[2] = m.q[3] = kNaN;
    m.angular_velocity_x = 0.0f; // roll
    m.angular_velocity_y = pitchDps * kDegToRad;
    m.angular_velocity_z = yawDps * kDegToRad;
    return m;
}

mavlink_gimbal_device_set_attitude_t gimbalAngle(const Targets& t, uint16_t flags, float pitchDeg,
                                                 float yawDeg) {
    mavlink_gimbal_device_set_attitude_t m{};
    m.target_system = t.gimbalSystem;
    m.target_component = t.gimbalComponent;
    m.flags = flags;
    mavlink_euler_to_quaternion(0.0f, std::clamp(pitchDeg, -90.0f, 90.0f) * kDegToRad,
                                std::clamp(yawDeg, -180.0f, 180.0f) * kDegToRad, m.q);
    m.angular_velocity_x = m.angular_velocity_y = m.angular_velocity_z = kNaN;
    return m;
}

mavlink_command_long_t mountControl(const Targets& t, float pitch, float yaw, bool rate) {
    // p6: input mode, 1 angle / 2 rate (Gremsy convention); p7: MAVLink targeting.
    return commandLong(t.gimbalSystem, t.gimbalComponent, MAV_CMD_DO_MOUNT_CONTROL,
                       {pitch, 0.0f, yaw, 0, 0, rate ? 2.0f : 1.0f,
                        static_cast<float>(MAV_MOUNT_MODE_MAVLINK_TARGETING)});
}

mavlink_command_long_t gimbalManagerTakeControl(const Targets& t, uint8_t ourSystem,
                                                uint8_t ourComponent) {
    // p1/p2 primary sysid/compid, p3/p4 secondary (-1 unchanged), p7 gimbal device (0 all).
    return commandLong(t.autopilotSystem, t.autopilotComponent, MAV_CMD_DO_GIMBAL_MANAGER_CONFIGURE,
                       {static_cast<float>(ourSystem), static_cast<float>(ourComponent), -1.0f,
                        -1.0f, 0, 0, 0});
}

mavlink_command_long_t gimbalManagerReleaseControl(const Targets& t) {
    return commandLong(t.autopilotSystem, t.autopilotComponent, MAV_CMD_DO_GIMBAL_MANAGER_CONFIGURE,
                       {-3.0f, -3.0f, -1.0f, -1.0f, 0, 0, 0});
}

mavlink_gimbal_manager_set_attitude_t gimbalManagerRate(const Targets& t, uint32_t flags,
                                                        float pitchDps, float yawDps) {
    mavlink_gimbal_manager_set_attitude_t m{};
    m.target_system = t.autopilotSystem;
    m.target_component = t.autopilotComponent;
    m.gimbal_device_id = 0; // all (the Orus L is the only one)
    m.flags = flags;
    m.q[0] = m.q[1] = m.q[2] = m.q[3] = kNaN;
    m.angular_velocity_x = 0.0f;
    m.angular_velocity_y = pitchDps * kDegToRad;
    m.angular_velocity_z = yawDps * kDegToRad;
    return m;
}

mavlink_gimbal_manager_set_attitude_t gimbalManagerAngle(const Targets& t, uint32_t flags,
                                                         float pitchDeg, float yawDeg) {
    mavlink_gimbal_manager_set_attitude_t m{};
    m.target_system = t.autopilotSystem;
    m.target_component = t.autopilotComponent;
    m.gimbal_device_id = 0;
    m.flags = flags;
    mavlink_euler_to_quaternion(0.0f, std::clamp(pitchDeg, -90.0f, 90.0f) * kDegToRad,
                                std::clamp(yawDeg, -180.0f, 180.0f) * kDegToRad, m.q);
    m.angular_velocity_x = m.angular_velocity_y = m.angular_velocity_z = kNaN;
    return m;
}

mavlink_command_long_t requestGimbalManagerStatus(const Targets& t, uint32_t intervalMs) {
    return commandLong(t.autopilotSystem, t.autopilotComponent, MAV_CMD_SET_MESSAGE_INTERVAL,
                       {static_cast<float>(MAVLINK_MSG_ID_GIMBAL_MANAGER_STATUS),
                        static_cast<float>(intervalMs) * 1000.0f, 0, 0, 0, 0, 0});
}

uint16_t gimbalModeFlags(uint16_t current, imago_gimbal_mode mode) {
    const auto base = static_cast<uint16_t>(current & ~kGimbalModeFlags);
    const auto lock = static_cast<uint16_t>(current & GIMBAL_DEVICE_FLAGS_YAW_LOCK);
    switch (mode) {
    case IMAGO_GIMBAL_MODE_OFF:
        return static_cast<uint16_t>(base | lock | GIMBAL_DEVICE_FLAGS_RETRACT);
    case IMAGO_GIMBAL_MODE_LOCK:
        return static_cast<uint16_t>(base | GIMBAL_DEVICE_FLAGS_YAW_LOCK);
    case IMAGO_GIMBAL_MODE_MAPPING:
        // Gremsy's gamepad example enters mapping from lock without clearing YAW_LOCK.
        return static_cast<uint16_t>(base | lock | kGimbalFlagMapping);
    case IMAGO_GIMBAL_MODE_RESET:
        // Home leaves mapping and powers on (same example): back to lock or follow.
        return static_cast<uint16_t>(base | lock | GIMBAL_DEVICE_FLAGS_NEUTRAL);
    default:
        return base; // follow
    }
}

imago_gimbal_mode gimbalModeFromFlags(uint16_t flags) {
    // Off and mapping before lock: Gremsy's examples keep the lock bit in both
    // (gimbal_set_mode.cpp and the gamepad example, v307.54).
    if ((flags & GIMBAL_DEVICE_FLAGS_RETRACT) != 0) {
        return IMAGO_GIMBAL_MODE_OFF;
    }
    if ((flags & kGimbalFlagMapping) != 0) {
        return IMAGO_GIMBAL_MODE_MAPPING;
    }
    if ((flags & GIMBAL_DEVICE_FLAGS_YAW_LOCK) != 0) {
        return IMAGO_GIMBAL_MODE_LOCK;
    }
    if ((flags & GIMBAL_DEVICE_FLAGS_NEUTRAL) != 0) {
        return IMAGO_GIMBAL_MODE_RESET;
    }
    return IMAGO_GIMBAL_MODE_FOLLOW;
}

bool yawInEarthFrame(uint16_t flags) {
    if ((flags & GIMBAL_DEVICE_FLAGS_YAW_IN_EARTH_FRAME) != 0) {
        return true;
    }
    if ((flags & GIMBAL_DEVICE_FLAGS_YAW_IN_VEHICLE_FRAME) != 0) {
        return false;
    }
    return (flags & GIMBAL_DEVICE_FLAGS_YAW_LOCK) != 0;
}

TrackStatus decodeTrackStatus(float raw) {
    const auto value = static_cast<uint32_t>(std::max(raw, 0.0f));
    const uint32_t mode = (value >> 8) & 0xFF;
    const uint32_t state = value & 0xFF;
    return TrackStatus{
        mode <= 2 ? static_cast<imago_tracking_mode>(mode) : IMAGO_TRACKING_STOP,
        state <= 2 ? static_cast<imago_tracking_state>(state) : IMAGO_TRACKING_IDLE,
    };
}

std::optional<DetectionPacket> decodeDetections(const mavlink_v2_extension_t& ext) {
    if (ext.message_type != kDetectionMessageType) {
        return std::nullopt;
    }
    const uint8_t* p = ext.payload;
    if (readU16(p) != kDetectionMagic || p[2] != kDetectionVersion) {
        return std::nullopt;
    }
    DetectionPacket packet;
    const size_t maxBoxes = (sizeof(ext.payload) - kDetectionHeaderSize) / kDetectionBoxSize;
    packet.count = static_cast<uint8_t>(
        std::min<size_t>({p[3], static_cast<size_t>(IMAGO_MAX_DETECTIONS), maxBoxes}));
    packet.frameId = readU32(p + 4);
    for (uint8_t i = 0; i < packet.count; ++i) {
        const uint8_t* b = p + kDetectionHeaderSize + i * kDetectionBoxSize;
        imago_detection& d = packet.boxes[i];
        d.box.x = static_cast<float>(readU16(b)) / kFrameWidth;
        d.box.y = static_cast<float>(readU16(b + 2)) / kFrameHeight;
        d.box.w = static_cast<float>(readU16(b + 4)) / kFrameWidth;
        d.box.h = static_cast<float>(readU16(b + 6)) / kFrameHeight;
        d.track_id = readU16(b + 8);
        d.class_id = b[10];
        d.confidence = static_cast<float>(b[11]) / 255.0f;
    }
    return packet;
}

} // namespace imago::orus

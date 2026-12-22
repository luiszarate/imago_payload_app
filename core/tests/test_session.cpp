// Integration: the whole core (C API) against the Orus L simulator over real UDP sockets.

#include "imago/imago_core.h"
#include "integration_helpers.h"
#include "orus_simulator.h"
#include "web_server.h"
#include "payload/orus_protocol.h"
#include "session/session.h"

#include <doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace imago;
using namespace imago::test;

namespace {

struct Fixture {
    sim::OrusSimulator simulator;
    EventLog events;
    imago_session* session = nullptr;

    explicit Fixture(sim::OrusSimulator::Options simOptions = {},
                     std::function<void(imago_config&)> tweak = {}) {
        simOptions.port = 0;
        std::string error;
        REQUIRE(simulator.start(simOptions, &error));
        imago_config cfg;
        imago_config_init(&cfg);
        cfg.payload_ip = "127.0.0.1";
        cfg.payload_port = simulator.port();
        cfg.local_port = freeUdpPort();
        cfg.auto_start_video = false;
        if (tweak) {
            tweak(cfg);
        }
        session = imago_session_create(&cfg, &EventLog::callback, nullptr, &events);
        REQUIRE(session != nullptr);
        REQUIRE(imago_session_start(session) == 0);
    }

    ~Fixture() {
        imago_session_destroy(session);
        simulator.stop();
    }

    imago_state state() const {
        imago_state s;
        imago_session_get_state(session, &s);
        return s;
    }

    bool waitResult(uint32_t id, int32_t& result, int timeoutMs = 1000) const {
        return waitFor([&] { return events.result(id, result); }, timeoutMs);
    }

    size_t countCommands(uint16_t command) const {
        size_t n = 0;
        for (const auto& c : simulator.received().commands) {
            if (c.command == command) ++n;
        }
        return n;
    }
};

} // namespace

TEST_CASE("session: link comes up and the payload is configured") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    CHECK(waitFor([&] { return f.simulator.received().heartbeats > 0; }, 1500));

    // Data rates, identity and the stream URL are requested on link up.
    CHECK(waitFor([&] { return f.countCommands(MAV_CMD_SET_MESSAGE_INTERVAL) >= 14; }, 1000));
    CHECK(waitFor([&] { return std::strcmp(f.state().model_name, "ORUS L (simulated)") == 0; }, 1000));
    CHECK(waitFor([&] { return f.events.has(IMAGO_EVENT_STREAM_URI); }, 1000));

    const auto st = f.state();
    CHECK(st.link_up);
    CHECK(st.camera_component_id == MAV_COMP_ID_CAMERA2);
    CHECK(st.gimbal_component_id == MAV_COMP_ID_GIMBAL);
    CHECK(st.mavlink_rx_dropped == 0); // no false loss on a lossless link
    CHECK(waitFor([&] { return f.state().storage_valid; }, 3000));
    CHECK(f.state().storage_available_mib == doctest::Approx(104000.0f));
}

TEST_CASE("session: photo and recording switch the camera mode first") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));

    int32_t result = 99;
    const uint32_t photo = imago_camera_take_photo(f.session);
    REQUIRE(photo != 0);
    REQUIRE(f.waitResult(photo, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);

    const uint32_t rec = imago_camera_set_recording(f.session, true);
    REQUIRE(f.waitResult(rec, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(waitFor([&] { return f.state().recording; }, 3000));

    const uint32_t stop = imago_camera_set_recording(f.session, false);
    REQUIRE(f.waitResult(stop, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.state().command_rtt_ms_avg > 0.0f);
    CHECK(f.state().command_rtt_ms_avg < 50.0f);
}

TEST_CASE("session: camera settings round trip through PARAM_EXT_SET") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    int32_t result = 99;
    const uint32_t id = imago_camera_set_view(f.session, IMAGO_VIEW_IR);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.simulator.param("C_SOURCE") == IMAGO_VIEW_IR);
    CHECK(waitFor([&] { return f.state().view_source == IMAGO_VIEW_IR; }, 2000));

    const uint32_t mode = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_FOLLOW);
    REQUIRE(f.waitResult(mode, result));
    CHECK(waitFor([&] { return f.state().gimbal_mode == IMAGO_GIMBAL_MODE_FOLLOW; }, 500));
}

TEST_CASE("session: gimbal rate starts immediately, repeats at 30 Hz and stops three times") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.state().gimbal_valid; }, 2000));
    f.simulator.clearReceived();

    const int64_t start = imago_now_ns();
    imago_gimbal_set_rate(f.session, 20.0f, -10.0f);
    REQUIRE(waitFor([&] { return !f.simulator.received().gimbal.empty(); }, 100));
    const int64_t firstArrival = f.simulator.received().gimbal.front().first;
    CHECK((firstArrival - start) / 1'000'000 < 10); // left within a few milliseconds

    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    imago_gimbal_set_rate(f.session, 0.0f, 0.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    const auto gimbal = f.simulator.received().gimbal;
    size_t moving = 0;
    size_t stops = 0;
    for (const auto& [t, m] : gimbal) {
        CHECK(std::isnan(m.q[0]));
        CHECK((m.flags & GIMBAL_DEVICE_FLAGS_YAW_LOCK) != 0); // mode preserved from the status
        if (m.angular_velocity_y != 0.0f || m.angular_velocity_z != 0.0f) {
            ++moving;
        } else {
            ++stops;
        }
    }
    CHECK(moving >= 13); // 500 ms at 30 Hz
    CHECK(moving <= 20);
    CHECK(stops == 3);
    // The simulated gimbal moved up by about 20 deg/s * 0.5 s.
    CHECK(f.state().gimbal_pitch_deg == doctest::Approx(10.0f).epsilon(0.3));
}

// The Orus L ignores rates under about 2 deg/s and follows slow angle setpoints (2026-11-09).
TEST_CASE("session: under the gimbal's floor the joystick aims by angle") {
    sim::OrusSimulator::Options simOptions;
    simOptions.gimbalRateFloorDps = 2; // like the Orus L
    Fixture f(simOptions);
    REQUIRE(waitFor([&] { return f.state().gimbal_valid && f.state().gimbal_yaw_valid; }, 2000));

    // Off: 1 deg/s is a rate, and the gimbal ignores it.
    const float yaw0 = f.state().gimbal_yaw_deg;
    imago_gimbal_set_rate(f.session, 0, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    imago_gimbal_set_rate(f.session, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(std::fabs(f.state().gimbal_yaw_deg - yaw0) < 0.1f);

    // On: the same joystick moves a target the gimbal follows, by angle setpoints.
    imago_gimbal_set_fine_aim(f.session, 2);
    f.simulator.clearReceived();
    const float yaw1 = f.state().gimbal_yaw_deg;
    imago_gimbal_set_rate(f.session, 0, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    imago_gimbal_set_rate(f.session, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const float moved = f.state().gimbal_yaw_deg - yaw1;
    CHECK(moved > 1.0f);
    CHECK(moved < 2.0f);
    // Angles, plus stops (a rate of zero) but never a moving rate.
    size_t angles = 0;
    for (const auto& [t, m] : f.simulator.received().gimbal) {
        if (std::isnan(m.q[0])) {
            CHECK(m.angular_velocity_y == 0.0f);
            CHECK(m.angular_velocity_z == 0.0f);
        } else {
            ++angles;
        }
    }
    CHECK(angles >= 25);

    // The hold ends in a stop, so whoever repeats the last setpoint repeats a stop (2026-11-09).
    std::this_thread::sleep_for(std::chrono::milliseconds(2500));
    const auto held = f.simulator.received().gimbal;
    REQUIRE_FALSE(held.empty());
    CHECK(std::isnan(held.back().second.q[0]));
    CHECK(held.back().second.angular_velocity_z == 0.0f);

    // Past the floor it is a rate again, and fast.
    f.simulator.clearReceived();
    const float yaw2 = f.state().gimbal_yaw_deg;
    imago_gimbal_set_rate(f.session, 0, 20);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    imago_gimbal_set_rate(f.session, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(f.state().gimbal_yaw_deg - yaw2 > 5.0f);
    const auto rates = f.simulator.received().gimbal;
    REQUIRE_FALSE(rates.empty());
    CHECK(std::isnan(rates.front().second.q[0]));
}

// The Orus L takes an angle's yaw in its own absolute frame, MOUNT_ORIENTATION's yaw_absolute:
// angles landed 18 deg left one session, and the old fine aim, tied to the reported attitude,
// chased that and spun the gimbal off to one side (2026-11-09).
TEST_CASE("session: fine aim allows for the gimbal's absolute yaw and never runs off") {
    sim::OrusSimulator::Options simOptions;
    simOptions.gimbalRateFloorDps = 2;
    simOptions.angleYawBiasDeg = -18;
    Fixture f(simOptions);
    REQUIRE(waitFor([&] { return f.state().gimbal_valid && f.state().gimbal_yaw_valid; }, 2000));
    imago_gimbal_set_fine_aim(f.session, 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // MOUNT_ORIENTATION seen

    const float before = f.state().gimbal_yaw_deg;
    imago_gimbal_set_rate(f.session, 0, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const float early = f.state().gimbal_yaw_deg;
    CHECK(std::fabs(early - before) < 0.6f); // 0.3 deg asked, not an 18 deg jump
    std::this_thread::sleep_for(std::chrono::milliseconds(1700));
    const float moved = f.state().gimbal_yaw_deg - before;
    imago_gimbal_set_rate(f.session, 0, 0);
    CHECK(moved > 1.4f); // the way the stick asks, at its rate
    CHECK(moved < 2.6f);
}

// Flight 2026-11-13 (loiter at 3-9 deg/s, gimbal in lock, 19x): the first touch of the stick
// under the floor made fine aim hold an angle to the nose, and the gimbal, which had kept a
// point on the ground in the picture, went round with the aircraft: 22 deg in 2 s.
TEST_CASE("session: fine aim keeps the gimbal's direction over the ground while the aircraft turns") {
    sim::OrusSimulator::Options simOptions;
    simOptions.gimbalRateFloorDps = 2;
    simOptions.angleYawBiasDeg = -18;
    simOptions.turnRateDps = 8;
    Fixture f(simOptions);
    REQUIRE(waitFor([&] { return f.state().gimbal_valid && f.state().gimbal_yaw_north_valid; }, 2000));
    imago_gimbal_set_fine_aim(f.session, 2);
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // MOUNT_ORIENTATION seen
    const auto turn = [](float a, float b) { return std::remainder(a - b, 360.0f); };

    // Nothing asked: lock holds the direction over the ground while the nose goes round.
    const float north0 = f.state().gimbal_yaw_north_deg;
    const float nose0 = f.state().gimbal_yaw_deg;
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    CHECK(std::fabs(turn(f.state().gimbal_yaw_north_deg, north0)) < 1.0f);
    CHECK(turn(f.state().gimbal_yaw_deg, nose0) < -5.0f);

    // Half a degree a second to the right for two seconds: one degree over the ground, while
    // the aircraft turns sixteen.
    const float before = f.state().gimbal_yaw_north_deg;
    imago_gimbal_set_rate(f.session, 0, 0.5f);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(std::fabs(turn(f.state().gimbal_yaw_north_deg, before)) < 1.0f); // no jump at the start
    std::this_thread::sleep_for(std::chrono::milliseconds(1700));
    const float moved = turn(f.state().gimbal_yaw_north_deg, before);
    imago_gimbal_set_rate(f.session, 0, 0);
    CHECK(moved > 0.3f);
    CHECK(moved < 2.2f);
    // Let go: it stays there.
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    CHECK(std::fabs(turn(f.state().gimbal_yaw_north_deg, before) - moved) < 1.5f);
}

TEST_CASE("session: gimbal rate through DO_MOUNT_CONTROL (protocol V1)") {
    Fixture f({}, [](imago_config& cfg) { cfg.gimbal_protocol = IMAGO_GIMBAL_PROTOCOL_V1; });
    REQUIRE(waitFor([&] { return f.state().gimbal_valid; }, 2000));
    imago_gimbal_set_rate(f.session, 20.0f, 0.0f);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    imago_gimbal_set_rate(f.session, 0.0f, 0.0f);
    REQUIRE(waitFor([&] { return f.countCommands(MAV_CMD_DO_MOUNT_CONTROL) >= 10; }, 500));
    CHECK(f.simulator.received().gimbal.empty()); // nothing sent with the V2 message
    CHECK(waitFor([&] { return f.state().gimbal_pitch_deg > 5.0f; }, 500));

    // Switching at runtime goes back to GIMBAL_DEVICE_SET_ATTITUDE.
    imago_gimbal_set_protocol(f.session, IMAGO_GIMBAL_PROTOCOL_V2);
    imago_gimbal_set_rate(f.session, 0.0f, 10.0f);
    CHECK(waitFor([&] { return !f.simulator.received().gimbal.empty(); }, 200));
    imago_gimbal_set_rate(f.session, 0.0f, 0.0f);
}

TEST_CASE("session: unacknowledged commands are retried, photos are not") {
    sim::OrusSimulator::Options options;
    options.acknowledgeCommands = false;
    Fixture f(options, [](imago_config& cfg) {
        cfg.command_timeout_ms = 40;
        cfg.command_retries = 2;
    });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));

    int32_t result = 99;
    const uint32_t zoom = imago_camera_zoom(f.session, 1);
    REQUIRE(f.waitResult(zoom, result));
    CHECK(result == IMAGO_RESULT_TIMEOUT);
    CHECK(f.countCommands(MAV_CMD_SET_CAMERA_ZOOM) == 3);

    const uint32_t photo = imago_camera_take_photo(f.session);
    REQUIRE(f.waitResult(photo, result, 2500)); // single attempt: waits at least 1.5 s
    CHECK(result == IMAGO_RESULT_TIMEOUT);
    CHECK(f.countCommands(MAV_CMD_IMAGE_START_CAPTURE) == 1);
}

TEST_CASE("session: tracking and AI detection") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));

    int32_t result = 99;
    const uint32_t track = imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    REQUIRE(f.waitResult(track, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    // The box arrives one value at a time (x, y, w, h), so wait for the last of them.
    REQUIRE(waitFor([&] { return f.state().tracking_box_valid && f.state().tracking_box.h > 0; }, 1000));
    const auto st = f.state();
    CHECK(st.tracking_mode == IMAGO_TRACKING_ACTIVE);
    CHECK(st.tracking_state == IMAGO_TRACKING_TRACKED);
    CHECK(st.tracking_box.w == doctest::Approx(0.1f));
    CHECK(st.tracking_box.x == doctest::Approx(0.45f));

    // A new point while tracking: the box moves there.
    imago_tracking_start_at(f.session, 0.2f, 0.3f, 0.1f, 0.1f);
    REQUIRE(waitFor([&] { return f.state().tracking_box.x == doctest::Approx(0.15f); }, 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    CHECK_FALSE(f.events.has(IMAGO_EVENT_TRACKING_IGNORED)); // the point was followed

    imago_tracking_stop(f.session);
    CHECK(waitFor([&] { return f.state().tracking_state == IMAGO_TRACKING_IDLE; }, 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    CHECK_FALSE(f.events.has(IMAGO_EVENT_TRACKING_IGNORED)); // and so was the stop

    imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_DETECTION);
    REQUIRE(waitFor([&] { return f.state().detection_count == 2; }, 1500));
    CHECK(f.state().detections[0].class_id == 2);
    imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_TRACKING);
    CHECK(waitFor([&] { return f.state().detection_count == 0; }, 2500)); // stale boxes expire
}

TEST_CASE("session: a tracking command the payload accepts but ignores is reported") {
    // Field test 2026-10-15: for minutes every stop and every new point got MAV_RESULT_ACCEPTED
    // while the tracker stayed where it was. The command's own result says "accepted", so the
    // core watches the tracker's status and raises IMAGO_EVENT_TRACKING_IGNORED.
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    auto ignored = [&](const char* text) {
        int n = 0;
        for (const auto& e : f.events.events()) {
            if (e.type == IMAGO_EVENT_TRACKING_IGNORED && e.text == text) ++n;
        }
        return n;
    };

    // Tracking an object, then the tracker stops listening: a new point and a stop are
    // accepted and ignored, each reported once.
    imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    REQUIRE(waitFor([&] { return f.state().tracking_box_valid && f.state().tracking_box.h > 0; }, 1000));
    f.simulator.setIgnoreTracking(true);
    int32_t result = 99;
    const uint32_t point = imago_tracking_start_at(f.session, 0.2f, 0.3f, 0.1f, 0.1f);
    REQUIRE(f.waitResult(point, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    REQUIRE(waitFor([&] { return ignored("track") == 1; }, 2500));
    CHECK(f.state().tracking_state == IMAGO_TRACKING_TRACKED);

    const uint32_t stop = imago_tracking_stop(f.session);
    REQUIRE(f.waitResult(stop, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    REQUIRE(waitFor([&] { return ignored("stop") == 1; }, 2500));
    CHECK(ignored("track") == 1);

    // Once it listens again, a stop is followed and nothing more is reported.
    f.simulator.setIgnoreTracking(false);
    imago_tracking_stop(f.session);
    REQUIRE(waitFor([&] { return f.state().tracking_state == IMAGO_TRACKING_IDLE; }, 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    CHECK(ignored("stop") == 1);
}

TEST_CASE("session: the isotherm through the payload's web settings page") {
    // Our Orus L has its isotherm only on the web page (field check 2026-10-16).
    sim::WebServer web;
    std::string error;
    REQUIRE(web.start(0, &error));
    const uint16_t webPort = web.port();
    Fixture f({}, [&](imago_config& cfg) { cfg.web_port = webPort; });

    int32_t result = 99;
    uint32_t id = imago_web_read_ir_settings(f.session);
    REQUIRE(id != 0);
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    imago_web_ir_settings s;
    imago_web_get_ir_settings(f.session, &s);
    CHECK(s.valid);
    CHECK(s.isotherm_enabled);
    CHECK(s.isotherm_threshold_c == 35);
    CHECK(s.measurement_range == 0);

    id = imago_web_set_isotherm(f.session, true, 25, 1);
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    imago_web_get_ir_settings(f.session, &s); // read back from the page after saving
    CHECK(s.isotherm_threshold_c == 25);
    CHECK(s.measurement_range == 1);
    CHECK(web.isotherm().thresholdC == 25);
    CHECK(imago_web_set_isotherm(f.session, true, 600, 0) == 0); // out of range: not sent
    CHECK(web.posts() == 1);

    id = imago_web_restart(f.session, false);
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(web.restarts() == 1);
    CHECK(web.reboots() == 0);

    // Nobody on the port: no answer, reported as such.
    web.stop();
    id = imago_web_read_ir_settings(f.session);
    REQUIRE(f.waitResult(id, result, 4000));
    CHECK(result == IMAGO_RESULT_TIMEOUT);
}

TEST_CASE("session: the gimbal's Auto Speed from the payload's web page") {
    // Only on the web GIMBAL page (/setup-gimbal, read 2026-11-09); the core reads it by itself.
    sim::WebServer web;
    std::string error;
    REQUIRE(web.start(0, &error));
    web.setAutoSpeed(true);
    const uint16_t webPort = web.port();
    Fixture f({}, [&](imago_config& cfg) { cfg.web_port = webPort; });
    CHECK(waitFor([&] { return f.state().gimbal_auto_speed == 1; }, 3000));
    CHECK_FALSE(f.events.has(IMAGO_EVENT_WEB_RESULT)); // its own read, reported in the state

    // Nothing to read: unknown.
    Fixture none({}, [](imago_config& cfg) { cfg.web_port = 1; });
    REQUIRE(waitFor([&] { return none.state().link_up; }, 2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(none.state().gimbal_auto_speed == -1);
}

TEST_CASE("session: Auto Speed is saved on the web page without touching its neighbours") {
    // The page's Apply posts the whole "Gimbal Control" form, so the others go as read.
    sim::WebServer web;
    std::string error;
    REQUIRE(web.start(0, &error));
    web.setGimbalField("Motors_Power", "85");
    web.setGimbalField("Angle_Ctrl_Mode", "1");
    web.setGimbalField("Gimbal_Baudrate", "460800");
    const uint16_t webPort = web.port();
    Fixture f({}, [&](imago_config& cfg) { cfg.web_port = webPort; });
    REQUIRE(waitFor([&] { return f.state().gimbal_auto_speed == 0; }, 3000));
    for (const bool on : {true, false}) {
        const uint32_t id = imago_web_set_auto_speed(f.session, on);
        REQUIRE(id != 0);
        int32_t saved = 99;
        REQUIRE(f.waitResult(id, saved, 3000));
        CHECK(saved == IMAGO_RESULT_ACCEPTED);
        CHECK(f.state().gimbal_auto_speed == (on ? 1 : 0));
        CHECK(web.gimbalField("Auto_Speed") == (on ? "1" : "0"));
    }
    CHECK(web.gimbalField("Motors_Power") == "85");
    CHECK(web.gimbalField("Angle_Ctrl_Mode") == "1");
    CHECK(web.gimbalField("Gimbal_Baudrate") == "460800");

    // A page that does not keep the change is a failure, not a success.
    web.setKeepsGimbalForm(false);
    const uint32_t id = imago_web_set_auto_speed(f.session, true);
    int32_t result = 0;
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_FAILED);
    CHECK(f.state().gimbal_auto_speed == 0);
}

TEST_CASE("session: the payload's media files through its web server") {
    sim::WebServer web;
    std::string error;
    REQUIRE(web.start(0, &error));
    const uint16_t webPort = web.port();
    Fixture f({}, [&](imago_config& cfg) { cfg.web_port = webPort; });
    auto mediaState = [&] {
        imago_media_state m;
        imago_media_get_state(f.session, &m);
        return m;
    };
    auto files = [&] {
        std::vector<imago_media_file> out(imago_media_get_files(f.session, nullptr, 0));
        out.resize(imago_media_get_files(f.session, out.data(), static_cast<uint32_t>(out.size())));
        return out;
    };
    auto find = [&](const std::string& name) -> std::optional<imago_media_file> {
        for (const auto& m : files()) {
            if (name == m.name) return m;
        }
        return std::nullopt;
    };

    CHECK(mediaState().status == IMAGO_MEDIA_STATUS_IDLE);
    int32_t result = 99;
    uint32_t id = imago_media_refresh(f.session);
    REQUIRE(id != 0);
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    auto m = mediaState();
    CHECK(m.status == IMAGO_MEDIA_STATUS_READY);
    CHECK(m.file_count == web.media().count());
    CHECK(m.storage_count == 0);

    // Sizes, times and thumbnails arrive in the background; then every flight is complete.
    REQUIRE(waitFor([&] {
        const auto all = files();
        return std::all_of(all.begin(), all.end(), [](const imago_media_file& x) {
            return x.size_bytes >= 0 && x.capture_time >= 0 && (x.thumbnail || x.thumbnail_failed);
        });
    }, 15000));
    std::vector<imago_media_flight> flights(imago_media_get_flights(f.session, nullptr, 0));
    flights.resize(imago_media_get_flights(f.session, flights.data(), static_cast<uint32_t>(flights.size())));
    REQUIRE(flights.size() == 3); // by Last-Modified: the names carry no date
    CHECK(flights[0].start_time == 1792407753); // 2026-10-19 11:02:33, newest flight first
    CHECK(flights[0].photos == 16); // shots: EO + IR count once
    CHECK(flights[0].videos == 2);
    CHECK(flights[1].videos == 3);
    CHECK(flights[2].photos == 6);
    uint32_t total = 0;
    for (const auto& fl : flights) total += fl.file_count;
    CHECK(total == m.file_count);

    // A shot: the EO photo (10 MB, no embedded thumbnail) shows its IR twin's picture.
    const auto eo = find("IMG_EO_159.jpeg");
    const auto ir = find("IMG_IR_159.jpeg");
    REQUIRE(eo);
    REQUIRE(ir);
    CHECK(eo->kind == IMAGO_MEDIA_PHOTO);
    CHECK(eo->camera == IMAGO_MEDIA_CAMERA_EO);
    CHECK(ir->camera == IMAGO_MEDIA_CAMERA_IR);
    CHECK(eo->primary);
    CHECK_FALSE(ir->primary);
    CHECK(std::string(eo->pair) == "IMG_IR_159.jpeg");
    CHECK(std::string(ir->pair) == "IMG_EO_159.jpeg");
    CHECK(eo->capture_time == 1792407753);
    CHECK(eo->size_bytes == 9000000);
    CHECK(ir->thermal);
    CHECK(ir->thumbnail);
    CHECK_FALSE(ir->thumbnail_from_pair);
    CHECK(eo->thumbnail);
    CHECK(eo->thumbnail_from_pair);
    const size_t thumbSize = imago_media_copy_thumbnail(f.session, eo->name, nullptr, 0);
    CHECK(thumbSize == static_cast<size_t>(ir->size_bytes)); // the IR photo, whole
    std::vector<uint8_t> thumb(thumbSize);
    CHECK(imago_media_copy_thumbnail(f.session, eo->name, thumb.data(), thumb.size()) == thumbSize);
    CHECK(thumb[0] == 0xFF);
    CHECK(thumb[1] == 0xD8);
    // Only the start of each EO photo was read, never the whole 10 MB.
    CHECK(web.mediaBytesSent() < 32 * 1024 * 1024);
    const auto video = find("VID_EO_29.mp4");
    REQUIRE(video);
    CHECK(video->kind == IMAGO_MEDIA_VIDEO);
    CHECK(video->primary);
    CHECK(std::string(video->pair) == "VID_IR_29.mp4");
    CHECK(video->size_bytes == 12000000);
    CHECK(video->thumbnail_failed);

    // Download: whole, renamed from .part when complete.
    const auto dir = std::filesystem::temp_directory_path() / ("imago-media-" + std::to_string(webPort));
    std::filesystem::remove_all(dir);
    const std::string target = (dir / "flight 1" / "VID_EO_29.mp4").string();
    id = imago_media_download(f.session, video->name, target.c_str());
    REQUIRE(f.waitResult(id, result, 10000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(std::filesystem::file_size(target) == 12000000);
    CHECK_FALSE(std::filesystem::exists(target + ".part"));
    CHECK(mediaState().downloads_done == 1);

    // Cancel: a slow download and a queued one end cancelled, nothing left on disk.
    web.setMediaRateKBps(200);
    const std::string slow = (dir / "slow.mp4").string();
    id = imago_media_download(f.session, "VID_EO_28.mp4", slow.c_str());
    const uint32_t queued = imago_media_download(f.session, "VID_EO_30.mp4", (dir / "q.mp4").string().c_str());
    REQUIRE(waitFor([&] {
        const auto now = mediaState();
        return now.downloading && now.download_bytes > 0;
    }, 3000));
    m = mediaState();
    CHECK(m.downloading);
    CHECK(std::string(m.download_name) == "VID_EO_28.mp4");
    CHECK(m.download_total == 186000000);
    CHECK(m.downloads_queued == 1);
    imago_media_cancel_downloads(f.session);
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_CANCELLED);
    REQUIRE(f.waitResult(queued, result, 1000));
    CHECK(result == IMAGO_RESULT_CANCELLED);
    REQUIRE(waitFor([&] { return !mediaState().downloading; }, 1000));
    CHECK_FALSE(std::filesystem::exists(slow));
    CHECK_FALSE(std::filesystem::exists(slow + ".part"));
    web.setMediaRateKBps(0);

    // Delete a shot: both files, each checked gone afterwards.
    const uint32_t before = mediaState().file_count;
    id = imago_media_delete(f.session, "IMG_EO_160.jpeg");
    const uint32_t second = imago_media_delete(f.session, "IMG_IR_160.jpeg");
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    REQUIRE(f.waitResult(second, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(mediaState().file_count == before - 2);
    CHECK_FALSE(find("IMG_EO_160.jpeg"));
    CHECK_FALSE(web.media().find("IMG_IR_160.jpeg"));
    // A file the payload no longer has: the same redirect, and the check finds it gone.
    id = imago_media_delete(f.session, "IMG_EO_9999.jpeg");
    REQUIRE(f.waitResult(id, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    std::filesystem::remove_all(dir);

    // Nobody on the port.
    web.stop();
    id = imago_media_refresh(f.session);
    REQUIRE(f.waitResult(id, result, 4000));
    CHECK(result == IMAGO_RESULT_TIMEOUT);
    CHECK(mediaState().status == IMAGO_MEDIA_STATUS_FAILED);
}

TEST_CASE("session: the target position the payload works out") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.state().target_valid; }, 3000));
    const auto st = f.state();
    // The simulator puts the target 412.5 m along the camera's bearing (30°) from 22.16984,
    // -101.05302; float resolution is about 1 m.
    CHECK(st.target_lat_deg == doctest::Approx(22.16984 + 412.5 * std::cos(30 / 57.29578) / 111320)
                                   .epsilon(1e-7));
    CHECK(st.target_lon_deg == doctest::Approx(-101.05302 + 412.5 * std::sin(30 / 57.29578) /
                                                                (111320 * std::cos(22.16984 / 57.29578)))
                                   .epsilon(1e-7));
    CHECK(st.target_alt_m == doctest::Approx(1981.0f));
}

TEST_CASE("session: a far tracking point the gimbal brings to the centre is not reported") {
    // Field report 2026-10-16: every point far from the centre raised the "accepted but not
    // tracking" warning, because by the time it was checked the gimbal had already turned and
    // the box sat in the centre again, far from the point asked for.
    sim::OrusSimulator::Options options;
    options.centreTarget = true;
    Fixture f(options);
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    REQUIRE(waitFor([&] { return f.state().gimbal_yaw_valid; }, 2000));

    imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    REQUIRE(waitFor([&] { return f.state().tracking_state == IMAGO_TRACKING_TRACKED; }, 1000));
    const float yawBefore = f.state().gimbal_yaw_deg;
    int32_t result = 99;
    const uint32_t point = imago_tracking_start_at(f.session, 0.1f, 0.2f, 0.1f, 0.1f);
    REQUIRE(f.waitResult(point, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    REQUIRE(waitFor([&] { return std::fabs(f.state().gimbal_yaw_deg - yawBefore) > 5; }, 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    CHECK(f.state().tracking_box.x == doctest::Approx(0.45f));
    CHECK_FALSE(f.events.has(IMAGO_EVENT_TRACKING_IGNORED));

    // The same retarget with a tracker that does not listen is still reported.
    f.simulator.setIgnoreTracking(true);
    imago_tracking_start_at(f.session, 0.1f, 0.2f, 0.1f, 0.1f);
    CHECK(waitFor([&] { return f.events.has(IMAGO_EVENT_TRACKING_IGNORED); }, 2500));
}

TEST_CASE("session: listen mode learns the peer, as through Herelink") {
    const uint16_t listenPort = freeUdpPort();
    sim::OrusSimulator::Options options;
    options.pushTo = net::Endpoint::parse("127.0.0.1", listenPort);
    Fixture f(options, [&](imago_config& cfg) {
        cfg.payload_ip = nullptr;
        cfg.local_port = listenPort;
    });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    CHECK(waitFor([&] { return f.simulator.received().heartbeats > 0; }, 1500));
    CHECK(std::string(f.state().mavlink_peer) ==
          "127.0.0.1:" + std::to_string(f.simulator.port()));
}

TEST_CASE("session: Wi-Fi keep-awake pokes the MAVLink peer's discard port, off by default") {
    // The peer is the ground unit on the Wi-Fi hop with Herelink forwarding (listen mode), so
    // the datagram wakes the radio without crossing the air link; it starts once the peer is
    // known and does not depend on video.
    net::UdpSocket sink;
    REQUIRE(sink.open(0, 64 * 1024, net::TrafficClass::BestEffort, nullptr));
    auto drain = [&] {
        int n = 0;
        uint8_t byte[16];
        while (sink.receive(byte, sizeof(byte), nullptr) > 0) ++n;
        return n;
    };
    auto listening = [&](bool keepAwake) {
        const uint16_t listenPort = freeUdpPort();
        sim::OrusSimulator::Options options;
        options.pushTo = net::Endpoint::parse("127.0.0.1", listenPort);
        return std::make_unique<Fixture>(options, [&](imago_config& cfg) {
            cfg.payload_ip = nullptr;
            cfg.local_port = listenPort;
            cfg.wifi_keep_awake = keepAwake;
            cfg.wifi_keep_awake_port = sink.localPort();
        });
    };

    auto off = listening(false);
    REQUIRE(waitFor([&] { return off->events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(drain() == 0);
    off.reset();

    auto on = listening(true);
    REQUIRE(waitFor([&] { return on->events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    const int pokes = drain();
    CHECK(pokes >= 20); // ~30 a second
    CHECK(pokes <= 40);
    // MAVLink itself is unaffected (the first heartbeat waits for the peer to be known).
    CHECK(waitFor([&] { return on->simulator.received().heartbeats > 0; }, 1500));
}

namespace imago {
struct SessionTestAccess {
    // What a system does to the sockets of an app it suspended (iOS), or an interface that
    // goes away: the descriptor is no longer there.
    static void loseLinkSocket(Session& session) { session.link_.close(); }
};
} // namespace imago

TEST_CASE("session: a MAVLink socket that fails is opened again and the link comes back") {
    // The network thread used to end at the first socket error: the session stayed dead, with
    // link_up frozen at true, until the app made a new one.
    sim::OrusSimulator simulator;
    sim::OrusSimulator::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(simulator.start(options, &error));
    EventLog events;
    imago_config cfg;
    imago_config_init(&cfg);
    cfg.payload_ip = "127.0.0.1";
    cfg.payload_port = simulator.port();
    cfg.local_port = freeUdpPort();
    cfg.auto_start_video = false;
    cfg.link_timeout_ms = 30000; // a link down here can only be the socket's
    imago::Session session(cfg, &EventLog::callback, nullptr, &events);
    REQUIRE(session.start() == 0);
    REQUIRE(waitFor([&] { return events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    auto count = [&](imago_event_type type) {
        int n = 0;
        for (const auto& e : events.events()) {
            if (e.type == type) ++n;
        }
        return n;
    };
    auto state = [&] {
        imago_state s;
        session.getState(s);
        return s;
    };

    imago::SessionTestAccess::loseLinkSocket(session);
    REQUIRE(waitFor([&] { return count(IMAGO_EVENT_LINK_DOWN) == 1; }, 1000));
    for (const auto& e : events.events()) {
        if (e.type == IMAGO_EVENT_LINK_DOWN) {
            CHECK(e.result == IMAGO_ERR_SOCKET);
        }
    }
    // Opened again by itself: the payload answers the next heartbeat and the link is up, with
    // everything asked for anew as after any link up.
    const auto heartbeatsBefore = simulator.received().heartbeats;
    REQUIRE(waitFor([&] { return count(IMAGO_EVENT_LINK_UP) == 2; }, 3000));
    CHECK(state().link_up);
    CHECK(waitFor([&] { return simulator.received().heartbeats > heartbeatsBefore; }, 2500));
    CHECK(count(IMAGO_EVENT_LINK_DOWN) == 1);

    // Lost again right away: the cause may still be there, so the new socket waits its turn
    // (250 ms here) instead of being opened at once, and the link comes back just the same.
    const auto lostAt = std::chrono::steady_clock::now();
    imago::SessionTestAccess::loseLinkSocket(session);
    REQUIRE(waitFor([&] { return count(IMAGO_EVENT_LINK_DOWN) == 2; }, 1000));
    CHECK_FALSE(state().link_up);
    REQUIRE(waitFor([&] { return count(IMAGO_EVENT_LINK_UP) == 3; }, 4000));
    CHECK(std::chrono::steady_clock::now() - lostAt >= std::chrono::milliseconds(240));
    session.stop();
    simulator.stop();
}

TEST_CASE("session: the link goes down when heartbeats stop") {
    Fixture f({}, [](imago_config& cfg) { cfg.link_timeout_ms = 300; });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    f.simulator.stop();
    CHECK(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_DOWN); }, 1000));
    CHECK_FALSE(f.state().link_up);
}

TEST_CASE("C API rejects invalid input without crashing") {
    imago_config cfg;
    imago_config_init(&cfg);
    cfg.payload_ip = "not-an-ip";
    CHECK(imago_session_create(&cfg, nullptr, nullptr, nullptr) == nullptr);
    CHECK(imago_session_create(nullptr, nullptr, nullptr, nullptr) == nullptr);
    CHECK(imago_camera_take_photo(nullptr) == 0);
    imago_gimbal_set_rate(nullptr, 1, 1);
    imago_state st;
    imago_session_get_state(nullptr, &st);
    CHECK_FALSE(st.link_up);

    cfg.payload_ip = "127.0.0.1";
    imago_session* s = imago_session_create(&cfg, nullptr, nullptr, nullptr);
    REQUIRE(s != nullptr);
    CHECK(imago_camera_take_photo(s) == 0); // not started
    CHECK(imago_video_start(s, "rtsp://127.0.0.1/x") == IMAGO_ERR_STATE);
    imago_session_destroy(s);
}

namespace {

// The latest value the session reported for a camera setting, if any.
std::optional<uint32_t> cameraParam(const EventLog& log, const std::string& id) {
    std::optional<uint32_t> value;
    for (const auto& e : log.events()) {
        if (e.type == IMAGO_EVENT_CAMERA_PARAM && e.text == id) {
            value = e.code;
        }
    }
    return value;
}

} // namespace

TEST_CASE("session: camera settings are read on request and reported with every change") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));

    // Several reads at once are queued and paced, and each value is reported.
    CHECK(imago_camera_read_param(f.session, "C_T_PALETTE") == 0);
    CHECK(imago_camera_read_param(f.session, "LRF_MODE") == 0);
    CHECK(imago_camera_read_param(f.session, "RC_MODE") == 0);
    CHECK(waitFor([&] { return cameraParam(f.events, "C_T_PALETTE") == 0u; }, 1000));
    CHECK(waitFor([&] { return cameraParam(f.events, "LRF_MODE") == 3u; }, 1000));
    CHECK(waitFor([&] { return cameraParam(f.events, "RC_MODE") == 0u; }, 1000));

    // A setting the camera accepts is reported with its new value.
    int32_t result = 99;
    const uint32_t id = imago_camera_set_param(f.session, "C_T_PALETTE", 4);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(waitFor([&] { return cameraParam(f.events, "C_T_PALETTE") == 4u; }, 1000));

    CHECK(imago_camera_read_param(f.session, "") == IMAGO_ERR_INVALID_ARG);
    CHECK(imago_camera_read_param(f.session, "MUCH_TOO_LONG_PARAM_ID") == IMAGO_ERR_INVALID_ARG);
}

TEST_CASE("session: stream bitrate and resolution go to the EO or the IR camera") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));

    int32_t result = 99;
    uint32_t id = imago_stream_set_bitrate(f.session, IMAGO_STREAM_CAMERA_EO, 2'000'000);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.simulator.streamBitrate(IMAGO_STREAM_CAMERA_EO) == 2'000'000u);
    CHECK(f.simulator.streamBitrate(IMAGO_STREAM_CAMERA_IR) == 4'000'000u); // untouched

    id = imago_stream_set_resolution(f.session, IMAGO_STREAM_CAMERA_EO, 1);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.simulator.streamResolution(IMAGO_STREAM_CAMERA_EO) == 1);

    id = imago_stream_set_resolution(f.session, IMAGO_STREAM_CAMERA_IR, 4);
    REQUIRE(f.waitResult(id, result));
    CHECK(f.simulator.streamResolution(IMAGO_STREAM_CAMERA_IR) == 4);
    CHECK(f.simulator.streamResolution(IMAGO_STREAM_CAMERA_EO) == 1);

    // Nothing is sent for a bitrate or a level the payload does not have.
    CHECK(imago_stream_set_bitrate(f.session, IMAGO_STREAM_CAMERA_EO, IMAGO_STREAM_BITRATE_MIN - 1) == 0);
    CHECK(imago_stream_set_bitrate(f.session, IMAGO_STREAM_CAMERA_EO, IMAGO_STREAM_BITRATE_MAX + 1) == 0);
    CHECK(imago_stream_set_resolution(f.session, IMAGO_STREAM_CAMERA_EO, 3) == 0);
    CHECK(imago_stream_set_resolution(f.session, 3, 0) == 0);
    // Camera 0, what the iOS, Android and desktop apps still send, goes out as given; a
    // payload numbered as Gremsy's examples takes it for no camera.
    id = imago_stream_set_bitrate(f.session, 0, 3'000'000);
    REQUIRE(f.waitResult(id, result));
    CHECK(f.simulator.streamBitrate(IMAGO_STREAM_CAMERA_EO) == 2'000'000u);
    CHECK(f.simulator.streamBitrate(IMAGO_STREAM_CAMERA_IR) == 4'000'000u);
}

TEST_CASE("session: IR state, flat-field correction and palettes") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    CHECK(waitFor([&] { return f.state().ir_palette == 0 && f.state().ir_ffc_mode == 1; }, 2000));
    CHECK(waitFor([&] { return f.state().ir_camera_type == 2; }, 2000));

    int32_t result = 99;
    uint32_t id = imago_camera_set_param(f.session, "C_T_PALETTE", 4);
    REQUIRE(f.waitResult(id, result));
    CHECK(waitFor([&] { return f.state().ir_palette == 4; }, 2000));

    id = imago_ir_set_ffc_mode(f.session, false);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(waitFor([&] { return f.state().ir_ffc_mode == 0; }, 2000));

    id = imago_ir_ffc(f.session);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.simulator.ffcCount() == 1);

    // The G1 names, those of our Orus L's thermal core (2026-10-16).
    CHECK(std::string(imago_ir_palette_name(0, 4)) == "Medical");
    CHECK(std::string(imago_ir_palette_name(0, 9)) == "Black hot");
    CHECK(std::string(imago_ir_palette_name(-1, 0)) == "White hot");
    CHECK(std::string(imago_ir_palette_name(0, IMAGO_IR_PALETTE_COUNT)).empty());
    uint32_t colours[8] = {};
    CHECK(imago_ir_palette_colors(0, 9, colours, 8) == 2);
    CHECK(colours[0] == 0xFFFFFFu);
    CHECK(colours[1] == 0x000000u);
    CHECK(imago_ir_palette_colors(0, 99, colours, 8) == 0);
}

TEST_CASE("session: isotherm band as settings, low gain above 150 C") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    CHECK(imago_ir_set_isotherm(f.session, true, 40, 35) == 0);

    int32_t result = 99;
    uint32_t id = imago_ir_set_isotherm(f.session, true, 35.4f, 40.0f);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.simulator.param("C_T_ISO_M") == 1);
    CHECK(f.simulator.param("C_T_ISO_U") == 1);
    CHECK(f.simulator.param("C_T_RG0_TMP") == 35);
    CHECK(f.simulator.param("C_T_RG1_TMP") == 40);
    CHECK(f.simulator.param("C_T_RG1_CLR_M") == 2);
    CHECK(f.simulator.param("C_T_RG1_CLR_MX") == 9);
    CHECK(f.simulator.param("C_T_RG0_CLR_M") == 0);
    CHECK(f.simulator.param("C_T_G") == 0); // within high gain

    // The isotherm setting goes out last, over a finished band.
    const auto params = f.simulator.received().params;
    REQUIRE(!params.empty());
    CHECK(std::string(params.back().param_id, strnlen(params.back().param_id, 16)) == "C_T_ISO_M");

    id = imago_ir_set_isotherm(f.session, true, 100, 400);
    REQUIRE(f.waitResult(id, result));
    CHECK(f.simulator.param("C_T_G") == 1);
    CHECK(f.simulator.param("C_T_RG1_TMP") == 400);

    id = imago_ir_set_isotherm(f.session, false, 0, 0);
    REQUIRE(f.waitResult(id, result));
    CHECK(f.simulator.param("C_T_ISO_M") == 0);
}

TEST_CASE("session: the isotherm of software v307.54 is one threshold") {
    sim::OrusSimulator::Options options;
    options.isothermThreshold = true;
    Fixture f(options);
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    // The session asks for the threshold itself on link up.
    REQUIRE(waitFor([&] { return cameraParam(f.events, "C_T_ISO_THR") == 30u; }, 2000));

    int32_t result = 99;
    uint32_t id = imago_ir_set_isotherm(f.session, true, 35.4f, 40.0f);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.simulator.param("C_T_ISO_M") == 1);
    CHECK(f.simulator.param("C_T_ISO_THR") == 35);
    CHECK(f.simulator.param("C_T_G") == 0);
    for (const auto& p : f.simulator.received().params) {
        CHECK(std::string(p.param_id, strnlen(p.param_id, 16)).rfind("C_T_RG", 0) != 0);
    }

    id = imago_ir_set_isotherm(f.session, true, 200, 400);
    REQUIRE(f.waitResult(id, result));
    CHECK(f.simulator.param("C_T_G") == 1);
    CHECK(f.simulator.param("C_T_ISO_THR") == 200);
}

TEST_CASE("session: a camera without isotherm settings answers no read and rejects them") {
    sim::OrusSimulator::Options options;
    options.isotherm = false;
    Fixture f(options);
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    CHECK(imago_camera_read_param(f.session, "C_T_ISO_M") == 0);
    CHECK(imago_camera_read_param(f.session, "C_T_PALETTE") == 0);
    CHECK(waitFor([&] { return cameraParam(f.events, "C_T_PALETTE") == 0u; }, 1000));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(!cameraParam(f.events, "C_T_ISO_M").has_value());

    int32_t result = 0;
    const uint32_t id = imago_ir_set_isotherm(f.session, true, 35, 40);
    REQUIRE(f.waitResult(id, result));
    CHECK(result != IMAGO_RESULT_ACCEPTED);
}

namespace {

// Levels the simulator was asked for through the zoom level settings, in order.
std::vector<float> zoomLevelsSent(const sim::OrusSimulator& simulator) {
    std::vector<float> levels;
    for (const auto& p : simulator.received().params) {
        const std::string id(p.param_id, strnlen(p.param_id, sizeof(p.param_id)));
        uint32_t index = 0;
        std::memcpy(&index, p.param_value, sizeof(index));
        const int32_t mode = id == "C_V_ZM_SR_LV"   ? IMAGO_ZOOM_MODE_SUPER_RESOLUTION
                             : id == "C_V_ZM_CB_LV" ? IMAGO_ZOOM_MODE_COMBINED
                                                    : IMAGO_ZOOM_MODE_UNKNOWN;
        const auto table = orus::zoomLevels(mode);
        if (mode != IMAGO_ZOOM_MODE_UNKNOWN && index < table.size()) {
            levels.push_back(table[index]);
        }
    }
    return levels;
}

} // namespace

TEST_CASE("session: a dragged zoom level snaps to the camera's levels, is rate limited and clamped") {
    Fixture f;
    // The zoom mode is read on link up.
    REQUIRE(waitFor([&] { return f.state().eo_zoom_mode == IMAGO_ZOOM_MODE_COMBINED; }, 3000));
    CHECK(f.state().eo_zoom_max == 300.0f);
    f.simulator.clearReceived();

    // A drag of about 400 ms with a new level every 10 ms. The first level leaves at once.
    // The clock starts with it: the wait below also counts toward the send window.
    const int64_t start = imago_now_ns();
    imago_camera_zoom_target(f.session, 1.0f);
    CHECK(waitFor([&] { return !zoomLevelsSent(f.simulator).empty(); }, 100));
    for (int i = 1; i <= 38; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        imago_camera_zoom_target(f.session, 1.0f + static_cast<float>(i) * 0.25f);
    }
    // Sleeps run long on loaded machines (macOS CI), so the bound follows the real duration.
    const int64_t dragMs = (imago_now_ns() - start) / 1'000'000;
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    auto levels = zoomLevelsSent(f.simulator);
    CHECK(levels.size() >= 3);
    // About one per 150 ms, plus the first, the final and its repeat.
    CHECK(levels.size() <= static_cast<size_t>(dragMs / 150 + 3));
    REQUIRE(levels.size() >= 2);
    CHECK(levels.back() == 10.0f); // 10.5x snaps to the camera's 10x
    CHECK(levels[levels.size() - 2] == 10.0f); // the repeat
    // The simulated lens gets there.
    CHECK(waitFor([&] { return std::fabs(f.state().eo_zoom_level - 10.0f) < 0.05f; }, 4000));

    // Super resolution has its own table and stops at 25x.
    int32_t result = 99;
    const uint32_t id = imago_camera_set_param(f.session, "C_V_ZM_MODE", 2);
    REQUIRE(f.waitResult(id, result));
    CHECK(waitFor([&] { return f.state().eo_zoom_max == 25.0f; }, 1000));
    f.simulator.clearReceived();
    imago_camera_zoom_target(f.session, 100.0f);
    REQUIRE(waitFor([&] { return !zoomLevelsSent(f.simulator).empty(); }, 500));
    CHECK(zoomLevelsSent(f.simulator).front() == 25.0f);

    // A continuous zoom cancels the pending repeat.
    imago_camera_zoom(f.session, 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(zoomLevelsSent(f.simulator).size() == 1);
}

namespace {

size_t countEvents(const EventLog& log, imago_event_type type) {
    size_t n = 0;
    for (const auto& e : log.events()) {
        if (e.type == type) ++n;
    }
    return n;
}

} // namespace

TEST_CASE("session: the zoom level works in super resolution when the camera's settings go unread") {
    // iPad test 2026-12-21: through Herelink + PX4 no setting read is answered, the camera was
    // in super resolution and the slider's level went to the combined mode's setting: accepted,
    // and the lens did not move.
    sim::OrusSimulator::Options options;
    options.answerReads = false;
    Fixture f(options);
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    f.simulator.setParam("C_V_ZM_MODE", 2);
    imago_camera_zoom_target(f.session, 10.0f);
    CHECK(waitFor([&] { return std::fabs(f.state().eo_zoom_level - 10.0f) < 0.05f; }, 4000));
    // Once it stands there, CAMERA_SETTINGS tells the mode, and never reads as the level.
    CHECK(waitFor([&] { return f.state().eo_zoom_mode == IMAGO_ZOOM_MODE_SUPER_RESOLUTION; }, 8000));
    CHECK(f.state().eo_zoom_max == 25.0f);
    CHECK(std::fabs(f.state().eo_zoom_level - 10.0f) < 0.05f);
}

TEST_CASE("session: zoom from another controller is reported") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.state().eo_zoom_mode == IMAGO_ZOOM_MODE_COMBINED; }, 3000));

    // This session's own zoom is not reported.
    imago_camera_zoom_target(f.session, 4.0f);
    CHECK(waitFor([&] { return std::fabs(f.state().eo_zoom_level - 4.0f) < 0.05f; }, 3000));
    CHECK(countEvents(f.events, IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY) == 0);
    CHECK(countEvents(f.events, IMAGO_EVENT_FOREIGN_COMMAND) == 0);

    // The autopilot zooms out; the payload acknowledges it to the autopilot.
    f.simulator.zoomFromElsewhere(1.0f, 1, MAV_COMP_ID_AUTOPILOT1);
    CHECK(waitFor([&] {
        for (const auto& e : f.events.events()) {
            if (e.type == IMAGO_EVENT_FOREIGN_COMMAND && e.code == MAV_CMD_SET_CAMERA_ZOOM &&
                e.text.find("1/1") != std::string::npos) {
                return true;
            }
        }
        return false;
    }, 1000));
    // Once this session's own zoom is a few seconds old, a lens moving on its own is reported.
    CHECK(waitFor([&] { return countEvents(f.events, IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY) > 0; },
                  8000));
}

namespace {

// What a recording holds: how many records each (component, message id) has.
std::map<std::pair<uint8_t, uint32_t>, int> tlogRecords(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), {});
    std::map<std::pair<uint8_t, uint32_t>, int> records;
    size_t offset = 0;
    while (offset + 8 + 12 <= data.size()) {
        const uint8_t* p = &data[offset + 8];
        REQUIRE(p[0] == 0xFD);
        const uint32_t msgid = p[7] | p[8] << 8 | p[9] << 16;
        ++records[{p[6], msgid}];
        offset += 8 + 10 + p[1] + 2 + ((p[2] & 0x01) != 0 ? 13 : 0);
    }
    CHECK(offset == data.size());
    return records;
}

} // namespace

TEST_CASE("session: with the payload's address, the aircraft's telemetry comes from the port a ground unit forwards to") {
    // A Herelink forwards the autopilot's MAVLink to UDP 14550 of its clients. A session that
    // talks to the Orus L's own address hears none of it on that link: no aircraft position
    // for the Quest's map, none in the .tlog (reported 2026-11-17). telemetry_port listens
    // for it beside the link, and sends nothing there.
    const uint16_t telemetryPort = freeUdpPort();
    sim::OrusSimulator::Options options;
    options.autopilot = true;
    options.forwardTo = net::Endpoint::parse("127.0.0.1", telemetryPort);
    // Its own file per run: two runs of this case at once must not write the same one.
    const std::string path = (std::filesystem::temp_directory_path() /
                              ("imago_session_telemetry_" + std::to_string(telemetryPort) + ".tlog"))
                                 .string();
    std::filesystem::remove(path);

    SUBCASE("off by default: the link alone has no aircraft telemetry") {
        Fixture f(options);
        REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        CHECK_FALSE(f.state().vehicle_position_valid);
        CHECK_FALSE(f.state().vehicle_altitude_valid);
        CHECK(f.state().mavlink_telemetry_messages == 0);
    }
    SUBCASE("on: position, altitude, speeds and battery, and all of it in the detailed log") {
        Fixture f(options, [&](imago_config& cfg) { cfg.telemetry_port = telemetryPort; });
        REQUIRE(imago_session_start_recording(f.session, path.c_str()) == 0);
        REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
        REQUIRE(waitFor([&] { return f.state().vehicle_position_valid; }, 3000));
        const imago_state st = f.state();
        CHECK(st.vehicle_lat_deg == doctest::Approx(19.4326));
        CHECK(st.vehicle_lon_deg == doctest::Approx(-99.1332));
        CHECK(st.vehicle_altitude_valid);
        CHECK(st.vehicle_altitude_m == doctest::Approx(120.0));
        CHECK(st.vehicle_speed_valid);
        CHECK(st.vehicle_battery_valid);
        CHECK(st.mavlink_telemetry_messages > 0);

        // The payload is still commanded over its own link, and what it says there is not
        // taken a second time from the forwarded copy: one result per command.
        int32_t result = 99;
        const uint32_t id = imago_ir_ffc(f.session);
        REQUIRE(f.waitResult(id, result));
        CHECK(result == IMAGO_RESULT_ACCEPTED);
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        size_t results = 0;
        for (const auto& e : f.events.events()) {
            results += e.type == IMAGO_EVENT_COMMAND_RESULT && e.requestId == id ? 1 : 0;
        }
        CHECK(results == 1);
        // Listening only: the autopilot is not in control of anything here.
        CHECK(f.state().gimbal_control == IMAGO_GIMBAL_CONTROL_UNKNOWN);
        CHECK_FALSE(f.events.has(IMAGO_EVENT_TELEMETRY_UNAVAILABLE));

        imago_session_stop_recording(f.session);
        const auto records = tlogRecords(path);
        const auto count = [&](uint8_t comp, uint32_t msgid) {
            const auto it = records.find({comp, msgid});
            return it == records.end() ? 0 : it->second;
        };
        // The autopilot's messages are in the log...
        CHECK(count(MAV_COMP_ID_AUTOPILOT1, MAVLINK_MSG_ID_GLOBAL_POSITION_INT) >= 2);
        // ...and the payload's only once each. Both send a heartbeat a second, the autopilot's
        // recorded from the forwarded stream and the payload's from the link: as many of
        // each, where a second copy of the payload's would double them.
        const int payloadBeats = count(orus::kPayloadComponentId, MAVLINK_MSG_ID_HEARTBEAT);
        const int autopilotBeats = count(MAV_COMP_ID_AUTOPILOT1, MAVLINK_MSG_ID_HEARTBEAT);
        CHECK(autopilotBeats >= 2);
        CHECK(payloadBeats >= 1);
        CHECK(payloadBeats <= autopilotBeats + 1);
        std::filesystem::remove(path);
    }
    SUBCASE("a compact log leaves the other senders out, as before") {
        Fixture f(options, [&](imago_config& cfg) { cfg.telemetry_port = telemetryPort; });
        imago_session_set_recording_detail(f.session, IMAGO_RECORDING_COMPACT);
        REQUIRE(imago_session_start_recording(f.session, path.c_str()) == 0);
        REQUIRE(waitFor([&] { return f.state().vehicle_position_valid; }, 3000));
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        imago_session_stop_recording(f.session);
        for (const auto& [key, n] : tlogRecords(path)) {
            CHECK(key.first != MAV_COMP_ID_AUTOPILOT1);
        }
        std::filesystem::remove(path);
    }
    SUBCASE("a port that cannot be had: the session runs without it and says so") {
        // The link's own port is the one port the listener must never share.
        const uint16_t linkPort = freeUdpPort();
        Fixture f(options, [&](imago_config& cfg) {
            cfg.local_port = linkPort;
            cfg.telemetry_port = linkPort;
        });
        REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
        CHECK(f.events.has(IMAGO_EVENT_TELEMETRY_UNAVAILABLE));
        CHECK_FALSE(f.state().vehicle_position_valid);
    }
}

TEST_CASE("session: every MAVLink message in and out is recorded to a tlog") {
    const std::string path =
        (std::filesystem::temp_directory_path() / "imago_session_test.tlog").string();
    std::filesystem::remove(path);
    Fixture f;
    REQUIRE(imago_session_start_recording(f.session, path.c_str()) == 0);
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(2000)); // heartbeats both ways, stats
    imago_session_stop_recording(f.session);

    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), {});
    const auto nowUs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    size_t offset = 0;
    int records = 0;
    int sent = 0;
    int received = 0;
    int stats = 0; // the app's own NAMED_VALUE_FLOAT, once a second
    while (offset + 8 + 12 <= data.size()) {
        uint64_t us = 0;
        for (int i = 0; i < 8; ++i) us = (us << 8) | data[offset + i];
        CHECK(us + 60'000'000 > nowUs); // big-endian µs since 1970, recent
        CHECK(us < nowUs + 1'000'000);
        const uint8_t* p = &data[offset + 8];
        REQUIRE(p[0] == 0xFD); // MAVLink 2
        const size_t length = 10 + p[1] + 2 + ((p[2] & 0x01) != 0 ? 13 : 0);
        const uint8_t compid = p[6];
        const uint32_t msgid = p[7] | p[8] << 8 | p[9] << 16;
        if (compid == MAV_COMP_ID_ONBOARD_COMPUTER3 && msgid == MAVLINK_MSG_ID_NAMED_VALUE_FLOAT) {
            ++stats;
        } else {
            (compid == MAV_COMP_ID_ONBOARD_COMPUTER3 ? sent : received)++;
        }
        offset += 8 + length;
        ++records;
    }
    CHECK(offset == data.size());
    CHECK(records > 5);
    CHECK(sent > 0);
    CHECK(received > 0);
    CHECK(stats >= 12); // one batch at least (12 values)
    CHECK(f.simulator.received().heartbeats > 0);
    CHECK(f.simulator.received().namedValues == 0); // recorded, never sent
    in.close(); // Windows does not remove a file that is still open
    std::filesystem::remove(path);

    CHECK(imago_session_start_recording(f.session, "/no/such/dir/x.tlog") == IMAGO_ERR_INVALID_ARG);
}

namespace {

struct TlogRecord {
    uint8_t compid;
    uint32_t msgid;
};

std::vector<TlogRecord> readTlog(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), {});
    std::vector<TlogRecord> records;
    size_t offset = 0;
    while (offset + 8 + 12 <= data.size()) {
        const uint8_t* p = &data[offset + 8];
        const size_t length = 10 + p[1] + 2 + ((p[2] & 0x01) != 0 ? 13 : 0);
        records.push_back({p[6], static_cast<uint32_t>(p[7] | p[8] << 8 | p[9] << 16)});
        offset += 8 + length;
    }
    return records;
}

} // namespace

TEST_CASE("session: a compact recording keeps the payload's side, streams once a second") {
    const std::string path =
        (std::filesystem::temp_directory_path() / "imago_session_compact.tlog").string();
    std::filesystem::remove(path);
    sim::OrusSimulator::Options options;
    options.autopilot = true; // someone else on the link, as through Herelink
    Fixture f(options);
    imago_session_set_recording_detail(f.session, IMAGO_RECORDING_COMPACT);
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    REQUIRE(imago_session_start_recording(f.session, path.c_str()) == 0);
    imago_gimbal_set_rate(f.session, 0, 10); // setpoints at the joystick's rate
    const uint32_t photo = imago_camera_take_photo(f.session);
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    imago_gimbal_set_rate(f.session, 0, 0);
    int32_t result = 0;
    REQUIRE(f.waitResult(photo, result));
    imago_session_stop_recording(f.session);

    int gimbalStatus = 0, setpoints = 0, stats = 0, autopilot = 0, commands = 0, acks = 0;
    for (const auto& r : readTlog(path)) {
        if (r.compid == MAV_COMP_ID_ONBOARD_COMPUTER3) {
            setpoints += r.msgid == MAVLINK_MSG_ID_GIMBAL_DEVICE_SET_ATTITUDE;
            stats += r.msgid == MAVLINK_MSG_ID_NAMED_VALUE_FLOAT;
            commands += r.msgid == MAVLINK_MSG_ID_COMMAND_LONG;
        } else {
            autopilot += r.compid == MAV_COMP_ID_AUTOPILOT1;
            gimbalStatus += r.msgid == MAVLINK_MSG_ID_GIMBAL_DEVICE_ATTITUDE_STATUS;
            acks += r.msgid == MAVLINK_MSG_ID_COMMAND_ACK;
        }
    }
    CHECK(stats == 0);
    CHECK(autopilot == 0);
    CHECK(gimbalStatus >= 2);
    CHECK(gimbalStatus <= 5); // a few seconds, once a second
    CHECK(setpoints >= 2);
    CHECK(setpoints <= 5);
    CHECK(commands >= 1); // the photo, kept in full
    CHECK(acks >= 1);
    std::filesystem::remove(path);
}

TEST_CASE("session: gimbal through the autopilot's gimbal manager, once in control") {
    sim::OrusSimulator::Options simOptions;
    simOptions.autopilot = true; // a PX4-like gimbal manager in front of the gimbal
    Fixture f(simOptions, [](imago_config& c) { c.gimbal_protocol = IMAGO_GIMBAL_PROTOCOL_MANAGER; });
    REQUIRE(waitFor([&] { return f.state().link_up; }, 2000));

    // The autopilot holds control at first, as PX4 does: our rates are ignored.
    REQUIRE(waitFor([&] { return f.state().gimbal_control == IMAGO_GIMBAL_CONTROL_OTHER; }, 2000));
    CHECK(f.state().gimbal_control_system == 1);
    CHECK(f.state().gimbal_control_component == MAV_COMP_ID_AUTOPILOT1);
    // The aircraft's telemetry travels on the same link (the simulator's: 120 m, 22 m/s, 64 %).
    REQUIRE(waitFor([&] { return f.state().vehicle_battery_valid && f.state().vehicle_altitude_valid &&
                                 f.state().vehicle_speed_valid; }, 2500));
    CHECK(f.state().vehicle_altitude_m == doctest::Approx(120.0f));
    CHECK(f.state().vehicle_groundspeed_mps == doctest::Approx(22.0f));
    CHECK(f.state().vehicle_battery_percent == 64);
    const float yaw0 = f.state().gimbal_yaw_deg;
    imago_gimbal_set_rate(f.session, 0, 30);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    imago_gimbal_set_rate(f.session, 0, 0);
    CHECK(std::fabs(f.state().gimbal_yaw_deg - yaw0) < 1.0f);

    // Take control: the manager now follows our rates. Nothing goes to the gimbal directly.
    f.simulator.clearReceived();
    int32_t result = 99;
    const uint32_t id = imago_gimbal_take_control(f.session, true);
    REQUIRE(f.waitResult(id, result));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    REQUIRE(waitFor([&] { return f.state().gimbal_control == IMAGO_GIMBAL_CONTROL_THIS_APP; }, 2000));
    imago_gimbal_set_rate(f.session, 0, 30);
    CHECK(waitFor([&] { return f.state().gimbal_yaw_deg - yaw0 > 5.0f; }, 2000));
    imago_gimbal_set_rate(f.session, 0, 0);
    CHECK(f.simulator.received().gimbal.empty());
    CHECK(f.simulator.received().managerSetpoints > 0);

    // Recentre is the payload's own reset (a NEUTRAL pulse in the setpoint's flags, software
    // v307.54), through the manager too, never direct: the Orus L ignores an angle of 0/0 (the
    // identity quaternion; tests of 2026-10-27). The pulse ends with setpoints without NEUTRAL,
    // since PX4 keeps resending the last one.
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the rate stop's repeats
    f.simulator.clearReceived();
    const uint32_t recentre = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_RESET);
    REQUIRE(recentre != 0);
    REQUIRE(f.waitResult(recentre, result, 2000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(waitFor([&] { return std::fabs(f.state().gimbal_yaw_deg) < 1.0f; }, 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK(f.simulator.received().gimbal.empty());
    const auto managerFlags = f.simulator.received().managerFlags;
    REQUIRE(managerFlags.size() >= 2);
    CHECK(std::count_if(managerFlags.begin(), managerFlags.end(), [](uint32_t flags) {
              return (flags & GIMBAL_MANAGER_FLAGS_NEUTRAL) != 0;
          }) == 1);
    CHECK((managerFlags.back() & GIMBAL_MANAGER_FLAGS_NEUTRAL) == 0);
    for (const auto& p : f.simulator.received().params) {
        CHECK(std::string(p.param_id, strnlen(p.param_id, sizeof(p.param_id))) != "GB_MODE");
    }

    // Release it.
    const uint32_t releaseId = imago_gimbal_take_control(f.session, false);
    REQUIRE(f.waitResult(releaseId, result));
    CHECK(waitFor([&] { return f.state().gimbal_control == IMAGO_GIMBAL_CONTROL_NOBODY; }, 2000));
}

TEST_CASE("session: stopping gives the gimbal manager back, even right after taking it") {
    sim::OrusSimulator::Options simOptions;
    simOptions.autopilot = true;
    Fixture f(simOptions, [](imago_config& c) { c.gimbal_protocol = IMAGO_GIMBAL_PROTOCOL_MANAGER; });
    REQUIRE(waitFor([&] { return f.state().link_up; }, 2000));
    int32_t result = 99;
    REQUIRE(f.waitResult(imago_gimbal_take_control(f.session, true), result));
    // Stop before the next status could say we hold it: the release goes out anyway.
    f.simulator.clearReceived();
    imago_session_stop(f.session);
    CHECK(waitFor([&] {
        int releases = 0;
        for (const auto& c : f.simulator.received().commands) {
            if (c.command == MAV_CMD_DO_GIMBAL_MANAGER_CONFIGURE && c.param1 == -3.0f) ++releases;
        }
        return releases >= 1;
    }, 1000));
}

TEST_CASE("session: a point in the picture is sent once, even unanswered") {
    // A resend lands after the gimbal turned, on another spot of the scene (Quest, 2026-11-17:
    // the box jumped a little after the first point, as if a second one had been given).
    sim::OrusSimulator::Options options;
    options.acknowledgeCommands = false;
    Fixture f(options, [](imago_config& cfg) { cfg.command_timeout_ms = 40; });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    const auto points = [&] {
        int n = 0;
        for (const auto& c : f.simulator.received().commands) {
            n += c.command == MAV_CMD_USER_4 && c.param1 == 4.0f && c.param2 == 0.0f &&
                 c.param3 == 1.0f;
        }
        return n;
    };

    f.simulator.clearReceived();
    imago_tracking_start_at(f.session, 0.3f, 0.4f, 0, 0);
    imago_tracking_point_at(f.session, 0.6f, 0.5f);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(points() == 2);
}

TEST_CASE("session: a new point keeps a live tracker, and revives one that let go") {
    // Bench 2026-12-22: a mode sent to a tracker that follows a target makes it let go, and
    // points then do nothing until a stop.
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    const auto tracked = [&] { return f.state().tracking_state == IMAGO_TRACKING_TRACKED; };
    const auto modeCommands = [&] {
        int n = 0;
        for (const auto& c : f.simulator.received().commands) {
            n += c.command == MAV_CMD_USER_4 && c.param1 == 4.0f && c.param2 == 0.0f && c.param3 == 0.0f;
        }
        return n;
    };
    imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    REQUIRE(waitFor(tracked, 1000));

    f.simulator.clearReceived();
    imago_tracking_start_at(f.session, 0.2f, 0.3f, 0.1f, 0.1f);
    CHECK(waitFor([&] { return f.state().tracking_box.x == doctest::Approx(0.15f); }, 1000));
    CHECK(tracked());
    CHECK(modeCommands() == 0);

    imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_DETECTION);
    REQUIRE(waitFor([&] { return !tracked(); }, 1000));
    imago_tracking_start_at(f.session, 0.6f, 0.6f, 0.1f, 0.1f);
    CHECK(waitFor(tracked, 1000));
}

TEST_CASE("session: pointing the camera works while the tracker follows a target") {
    // Bench 2026-12-22: Eagle Eye without a stop first left the gimbal where it was.
    Fixture f;
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP) && f.state().gimbal_yaw_valid; }, 2000));
    imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    REQUIRE(waitFor([&] { return f.state().tracking_state == IMAGO_TRACKING_TRACKED; }, 1000));
    const float yaw = f.state().gimbal_yaw_deg;
    imago_tracking_point_at(f.session, 0.75f, 0.5f);
    CHECK(waitFor([&] { return f.state().gimbal_yaw_deg > yaw + 5; }, 1000));
    CHECK(waitFor([&] { return f.state().tracking_state != IMAGO_TRACKING_TRACKED; }, 1000));
}

TEST_CASE("session: an unanswered stop is not resent over a newer target") {
    sim::OrusSimulator::Options options;
    options.acknowledgeCommands = false;
    Fixture f(options, [](imago_config& cfg) { cfg.command_timeout_ms = 150; });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    const uint32_t stop = imago_tracking_stop(f.session);
    imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    int32_t result = 99;
    REQUIRE(f.waitResult(stop, result));
    CHECK(result == IMAGO_RESULT_CANCELLED);
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    CHECK(f.state().tracking_state == IMAGO_TRACKING_TRACKED);
}

TEST_CASE("session: the stop ahead of a new target reports no result of its own") {
    // The app never asked for it, so its silence would be a notice about nothing.
    sim::OrusSimulator::Options options;
    options.acknowledgeCommands = false;
    Fixture f(options, [](imago_config& cfg) { cfg.command_timeout_ms = 100; });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    const float rtt = f.state().command_rtt_ms_avg;
    const uint32_t cancelled = imago_tracking_stop(f.session);
    const uint32_t point = imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
    int32_t result = 99;
    REQUIRE(f.waitResult(cancelled, result));
    CHECK(result == IMAGO_RESULT_CANCELLED);
    CHECK(f.state().command_rtt_ms_avg == rtt); // no answer came, so nothing to time
    REQUIRE(f.waitResult(point, result, 3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    int results = 0;
    for (const auto& e : f.events.events()) {
        results += e.type == IMAGO_EVENT_COMMAND_RESULT && e.code == MAV_CMD_USER_4;
    }
    CHECK(results == 3); // the cancelled stop, the tracker's mode and the point
}

TEST_CASE("session: tracker mode and AI detection are sent once, even unanswered") {
    // Payload software v307.54 restarts its tracker on every tracker mode or TRACK_MODE it
    // receives, even the value it has (flight test 2026-12-21, Herelink + PX4: all eight times
    // the tracker let go of a target it followed came 0.4-0.8 s after a resend of ours).
    sim::OrusSimulator::Options options;
    options.acknowledgeCommands = false;
    Fixture f(options, [](imago_config& cfg) { cfg.command_timeout_ms = 40; });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    const auto modes = [&](float mode) {
        int n = 0;
        for (const auto& c : f.simulator.received().commands) {
            n += c.command == MAV_CMD_USER_4 && c.param1 == 4.0f && c.param2 == 0.0f &&
                 c.param3 == 0.0f && c.param4 == mode;
        }
        return n;
    };
    const auto trackModeSets = [&] {
        int n = 0;
        for (const auto& p : f.simulator.received().params) {
            n += std::string(p.param_id, strnlen(p.param_id, sizeof(p.param_id))) == "TRACK_MODE";
        }
        return n;
    };

    f.simulator.clearReceived();
    imago_tracking_start_at(f.session, 0.3f, 0.4f, 0.1f, 0.1f);
    imago_tracking_set_mode(f.session, IMAGO_TRACKING_EAGLE_EYE);
    imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_DETECTION);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(modes(IMAGO_TRACKING_ACTIVE) == 1);
    CHECK(modes(IMAGO_TRACKING_EAGLE_EYE) == 1);
    CHECK(trackModeSets() == 1);

    // A stop is still resent: stopping twice restarts nothing.
    imago_tracking_stop(f.session);
    CHECK(waitFor([&] { return modes(IMAGO_TRACKING_STOP) >= 2; }, 1000));
}

TEST_CASE("session: AI detection lost on the way is asked again, unless a target is at stake") {
    // Sent once and never confirmed, a lost TRACK_MODE left the AI button on and the camera
    // without detection. The payload's detection stream says which: it runs while AI is on.
    sim::OrusSimulator::Options options;
    options.acknowledgeCommands = false;
    options.loseDetectionSets = 1;
    Fixture f(options, [](imago_config& cfg) { cfg.command_timeout_ms = 40; });
    REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
    const auto sets = [&] {
        int n = 0;
        for (const auto& p : f.simulator.received().params) {
            n += std::string(p.param_id, strnlen(p.param_id, sizeof(p.param_id))) == "TRACK_MODE";
        }
        return n;
    };
    f.simulator.clearReceived();

    SUBCASE("asked again until the boxes come, then left alone") {
        imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_DETECTION);
        CHECK(waitFor([&] { return f.state().detection_count > 0; }, 5000));
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        CHECK(sets() == 2);
        // Off is confirmed by the silence.
        imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_TRACKING);
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        CHECK(sets() == 3);
        CHECK(f.state().detection_count == 0);
    }
    SUBCASE("not once a target was given: it would make the tracker let go") {
        imago_tracker_set_function(f.session, IMAGO_TRACKER_OBJECT_DETECTION);
        imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f);
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        CHECK(sets() == 1);
    }
}

namespace {

int gbModeSets(const sim::OrusSimulator& simulator, uint32_t* lastValue = nullptr) {
    int n = 0;
    for (const auto& p : simulator.received().params) {
        if (std::string(p.param_id, strnlen(p.param_id, sizeof(p.param_id))) == "GB_MODE") {
            ++n;
            if (lastValue != nullptr) {
                std::memcpy(lastValue, p.param_value, sizeof(*lastValue));
            }
        }
    }
    return n;
}

int neutralSetpoints(const sim::OrusSimulator& simulator) {
    int n = 0;
    for (const auto& [ns, att] : simulator.received().gimbal) {
        n += (att.flags & GIMBAL_DEVICE_FLAGS_NEUTRAL) != 0;
    }
    return n;
}

} // namespace

TEST_CASE("session: the gimbal mode goes as setpoint flags (software v307.54 and later)") {
    Fixture f;
    REQUIRE(waitFor([&] { return f.state().gimbal_mode == IMAGO_GIMBAL_MODE_LOCK; }, 2000));
    f.simulator.clearReceived();

    int32_t result = 99;
    const uint32_t follow = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_FOLLOW);
    REQUIRE(follow != 0);
    REQUIRE(f.waitResult(follow, result, 2000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.state().gimbal_mode == IMAGO_GIMBAL_MODE_FOLLOW);
    const auto sent = f.simulator.received().gimbal;
    REQUIRE_FALSE(sent.empty());
    const auto& first = sent.front().second;
    CHECK(std::isnan(first.q[0]));
    CHECK(first.angular_velocity_y == 0.0f);
    CHECK(first.angular_velocity_z == 0.0f);
    CHECK((first.flags & GIMBAL_DEVICE_FLAGS_YAW_LOCK) == 0);
    CHECK(gbModeSets(f.simulator) == 0); // "must not be used" from v307 (command list v2.1.0)

    // The payload's reset: one NEUTRAL setpoint, then the same without it.
    f.simulator.clearReceived();
    imago_gimbal_set_rate(f.session, 0, 20);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    imago_gimbal_set_rate(f.session, 0, 0);
    const uint32_t lock = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_LOCK);
    REQUIRE(f.waitResult(lock, result, 2000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    const uint32_t reset = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_RESET);
    REQUIRE(f.waitResult(reset, result, 2000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(waitFor([&] { return std::fabs(f.state().gimbal_yaw_deg) < 1.0f; }, 2000));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(neutralSetpoints(f.simulator) == 1);
    CHECK((f.simulator.received().gimbal.back().second.flags & GIMBAL_DEVICE_FLAGS_NEUTRAL) == 0);
    CHECK(waitFor([&] { return f.state().gimbal_mode == IMAGO_GIMBAL_MODE_LOCK; }, 1000));
    CHECK(gbModeSets(f.simulator) == 0);
}

TEST_CASE("session: the joystick never undoes a gimbal mode change") {
    // The gimbal takes the mode from every setpoint's flags and reports it ~0.3 s later: a
    // joystick that echoed the reported flags would keep asking for the old mode.
    Fixture f;
    REQUIRE(waitFor([&] { return f.state().gimbal_mode == IMAGO_GIMBAL_MODE_LOCK; }, 2000));
    imago_gimbal_set_rate(f.session, 0, 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    f.simulator.clearReceived();

    int32_t result = 99;
    const uint32_t follow = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_FOLLOW);
    REQUIRE(f.waitResult(follow, result, 3000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(f.state().gimbal_mode == IMAGO_GIMBAL_MODE_FOLLOW);
    int locked = 0;
    for (const auto& [ns, att] : f.simulator.received().gimbal) {
        locked += (att.flags & GIMBAL_DEVICE_FLAGS_YAW_LOCK) != 0;
    }
    CHECK(locked == 0);

    // Nor does it repeat a reset: the gimbal reports NEUTRAL while it centres.
    f.simulator.clearReceived();
    const uint32_t reset = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_RESET);
    REQUIRE(f.waitResult(reset, result, 2000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    CHECK(neutralSetpoints(f.simulator) == 1);
    CHECK(f.state().gimbal_mode == IMAGO_GIMBAL_MODE_FOLLOW);
    imago_gimbal_set_rate(f.session, 0, 0);
}

TEST_CASE("session: a gimbal that takes its mode from the autopilot alone refuses a direct one") {
    // Bench 2026-12-22, GB_FW_FLAG 0: rates obeyed, lock, mapping and neutral ignored. The simulator starts in lock.
    Fixture f;
    f.simulator.setParam("GB_FW_FLAG", 0);
    REQUIRE(waitFor([&] { return f.state().gimbal_control_flags == 0 && f.state().gimbal_valid; }, 3000));
    int32_t result = 99;
    const uint32_t follow = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_FOLLOW);
    REQUIRE(f.waitResult(follow, result, 4000)); // well before the 6 s timeout
    CHECK(result == PARAM_ACK_FAILED);
    CHECK(f.state().gimbal_mode == IMAGO_GIMBAL_MODE_LOCK);
    for (const auto& p : f.simulator.received().params) {
        const std::string id(p.param_id, strnlen(p.param_id, sizeof(p.param_id)));
        CHECK(id != "GB_MODE");
        CHECK(id != "GB_FW_FLAG"); // who commands the gimbal is the operator's choice
    }
}

TEST_CASE("session: software before v307.54 gets GB_MODE once") {
    sim::OrusSimulator::Options options;
    options.gimbalModeByParam = true;
    Fixture f(options);
    REQUIRE(waitFor([&] { return f.state().gimbal_mode == IMAGO_GIMBAL_MODE_LOCK; }, 2000));
    f.simulator.clearReceived();

    int32_t result = 99;
    const uint32_t follow = imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_FOLLOW);
    REQUIRE(f.waitResult(follow, result, 4000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.state().gimbal_mode == IMAGO_GIMBAL_MODE_FOLLOW);
    uint32_t value = 99;
    CHECK(gbModeSets(f.simulator, &value) == 1);
    CHECK(value == IMAGO_GIMBAL_MODE_FOLLOW);

    // A settings page that writes GB_MODE takes the same road.
    f.simulator.clearReceived();
    const uint32_t lock = imago_camera_set_param(f.session, "GB_MODE", IMAGO_GIMBAL_MODE_LOCK);
    REQUIRE(f.waitResult(lock, result, 4000));
    CHECK(result == IMAGO_RESULT_ACCEPTED);
    CHECK(f.state().gimbal_mode == IMAGO_GIMBAL_MODE_LOCK);
    CHECK(gbModeSets(f.simulator) == 1);
}

TEST_CASE("session: the radio's RSSI and SNR from the Herelink's RADIO_STATUS") {
    sim::OrusSimulator::Options options;
    options.radioRssi = 72; // -72 dBm over -100: SNR 28, a bench reading of 2026-11-10
    options.radioNoise = 100;
    SUBCASE("on the payload's link, as through the Herelink") {
        Fixture f(options);
        REQUIRE(waitFor([&] { return f.state().radio_valid; }, 3000));
        const imago_state st = f.state();
        CHECK(st.radio_rssi_dbm == -72);
        CHECK(st.radio_noise_dbm == -100);
        CHECK(st.radio_snr_db == 28);
        CHECK(st.radio_level == IMAGO_RADIO_GOOD);
    }
    SUBCASE("by the payload's address, from the forwarded telemetry") {
        const uint16_t telemetryPort = freeUdpPort();
        options.forwardTo = net::Endpoint::parse("127.0.0.1", telemetryPort);
        SUBCASE("without telemetry_port the link has none") {
            Fixture f(options);
            REQUIRE(waitFor([&] { return f.events.has(IMAGO_EVENT_LINK_UP); }, 2000));
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            CHECK_FALSE(f.state().radio_valid);
            CHECK(f.state().radio_level == IMAGO_RADIO_UNKNOWN);
        }
        SUBCASE("with it") {
            Fixture f(options, [&](imago_config& cfg) { cfg.telemetry_port = telemetryPort; });
            REQUIRE(waitFor([&] { return f.state().radio_valid; }, 3000));
            CHECK(f.state().radio_snr_db == 28);
        }
    }
}

TEST_CASE("session: a view-only session watches and never commands") {
    sim::OrusSimulator::Options simOptions;
    simOptions.autopilot = true; // a gimbal manager the viewer must not take
    Fixture f(simOptions, [](imago_config& c) {
        c.gimbal_protocol = IMAGO_GIMBAL_PROTOCOL_MANAGER;
        c.view_only = true;
    });
    REQUIRE(waitFor([&] { return f.state().link_up; }, 2000));
    // It still sees everything: telemetry, the gimbal's attitude, the manager's holder.
    REQUIRE(waitFor([&] { return f.state().vehicle_altitude_valid && f.state().gimbal_valid; }, 2500));
    REQUIRE(waitFor([&] { return f.state().gimbal_control == IMAGO_GIMBAL_CONTROL_OTHER; }, 2000));

    f.simulator.clearReceived();
    const float yaw0 = f.state().gimbal_yaw_deg;
    // Every command is refused with no request id, and nothing reaches the payload.
    CHECK(imago_gimbal_take_control(f.session, true) == 0);
    imago_gimbal_set_rate(f.session, 0, 30);
    CHECK(imago_gimbal_set_angle(f.session, -30, 10) == 0);
    CHECK(imago_gimbal_set_mode(f.session, IMAGO_GIMBAL_MODE_FOLLOW) == 0);
    CHECK(imago_camera_take_photo(f.session) == 0);
    CHECK(imago_camera_set_recording(f.session, true) == 0);
    CHECK(imago_camera_zoom(f.session, 1) == 0);
    CHECK(imago_camera_zoom_to(f.session, 4) == 0);
    imago_camera_zoom_target(f.session, 4);
    CHECK(imago_camera_set_view(f.session, IMAGO_VIEW_IR) == 0);
    CHECK(imago_camera_set_param(f.session, "C_SOURCE", IMAGO_VIEW_IR) == 0);
    CHECK(imago_tracking_start_at(f.session, 0.5f, 0.5f, 0.1f, 0.1f) == 0);
    CHECK(imago_tracking_point_at(f.session, 0.5f, 0.5f) == 0);
    CHECK(imago_tracking_stop(f.session) == 0);
    CHECK(imago_lrf_set_mode(f.session, 1) == 0);
    CHECK(imago_ir_ffc(f.session) == 0);
    CHECK(imago_web_set_isotherm(f.session, true, 35, 0) == 0);
    CHECK(imago_web_restart(f.session, false) == 0);
    CHECK(imago_media_delete(f.session, "DSC00001.JPG") == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));

    const auto received = f.simulator.received();
    for (const auto& c : received.commands) {
        // Only the requests any session sends on its own: message rates and reads (capture and
        // storage status come every second, so a slow run, ASan in CI, sees them too).
        INFO("command ", c.command);
        CHECK((c.command == MAV_CMD_SET_MESSAGE_INTERVAL || c.command == MAV_CMD_REQUEST_MESSAGE ||
               c.command == MAV_CMD_REQUEST_CAMERA_CAPTURE_STATUS ||
               c.command == MAV_CMD_REQUEST_STORAGE_INFORMATION ||
               c.command == MAV_CMD_REQUEST_VIDEO_STREAM_INFORMATION));
    }
    CHECK(received.params.empty());
    CHECK(received.gimbal.empty());
    CHECK(received.managerSetpoints == 0);
    CHECK(f.state().gimbal_control == IMAGO_GIMBAL_CONTROL_OTHER);
    CHECK(std::fabs(f.state().gimbal_yaw_deg - yaw0) < 1.0f);
    CHECK(f.state().view_source != IMAGO_VIEW_IR);
}

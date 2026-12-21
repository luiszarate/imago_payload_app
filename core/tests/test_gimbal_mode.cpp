// The gimbal mode change of software v307.54 and later: flags in GIMBAL_DEVICE_SET_ATTITUDE,
// settled by the gimbal's own status (pure logic, no sockets or clocks).

#include "imago/imago_core.h"
#include "payload/orus_protocol.h"
#include "session/gimbal_mode.h"

#include <doctest.h>

using namespace imago;

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr uint16_t kLock = GIMBAL_DEVICE_FLAGS_YAW_LOCK;
constexpr uint16_t kNeutral = GIMBAL_DEVICE_FLAGS_NEUTRAL;

} // namespace

TEST_CASE("gimbal mode change: confirmed by the gimbal's flags") {
    GimbalModeChange change;
    CHECK_FALSE(change.heldModeBits().has_value());
    CHECK(change.start(7, IMAGO_GIMBAL_MODE_FOLLOW, 0, 0) == 0);

    // Until the gimbal reports it, every setpoint asks for the new mode, whatever the status says.
    REQUIRE(change.heldModeBits().has_value());
    CHECK(*change.heldModeBits() == 0);
    auto a = change.update(true, kLock, false, 100 * kMs);
    CHECK(a.sends == 0);
    CHECK(a.doneId == 0);

    a = change.update(true, 0, false, 300 * kMs);
    CHECK(a.doneId == 7);
    CHECK(a.result == IMAGO_RESULT_ACCEPTED);
    CHECK_FALSE(change.heldModeBits().has_value());
    CHECK(change.update(true, 0, false, 400 * kMs).doneId == 0); // reported once
}

TEST_CASE("gimbal mode change: resent, then GB_MODE once for older software, then a timeout") {
    GimbalModeChange change;
    change.start(3, IMAGO_GIMBAL_MODE_LOCK, kLock, 0);
    int sends = 0, fallbacks = 0;
    uint32_t done = 0;
    int32_t result = 0;
    for (int64_t t = 0; t <= 7000 * kMs; t += 20 * kMs) {
        const auto a = change.update(true, 0, false, t);
        sends += a.sends;
        fallbacks += a.fallback ? 1 : 0;
        if (a.fallback) {
            CHECK(t >= GimbalModeChange::kFallbackNs);
            CHECK(t < GimbalModeChange::kFallbackNs + 50 * kMs);
        }
        if (a.doneId != 0) {
            CHECK(done == 0);
            done = a.doneId;
            result = a.result;
            CHECK(t >= GimbalModeChange::kTimeoutNs);
        }
    }
    // Every 500 ms until the timeout: 0.5, 1.0, ... 5.5 s.
    CHECK(sends == 11);
    CHECK(fallbacks == 1);
    CHECK(done == 3);
    CHECK(result == IMAGO_RESULT_TIMEOUT);
    CHECK_FALSE(change.heldModeBits().has_value());
}

TEST_CASE("gimbal mode change: older software follows GB_MODE, which settles it") {
    GimbalModeChange change;
    change.start(4, IMAGO_GIMBAL_MODE_FOLLOW, 0, 0);
    bool fallback = false;
    int64_t t = 0;
    for (; t < GimbalModeChange::kFallbackNs + 100 * kMs && !fallback; t += 20 * kMs) {
        fallback = change.update(true, kLock, false, t).fallback;
    }
    REQUIRE(fallback);
    const auto a = change.update(true, 0, false, t + 2000 * kMs); // GB_MODE took ~2 s
    CHECK(a.doneId == 4);
    CHECK(a.result == IMAGO_RESULT_ACCEPTED);
}

TEST_CASE("gimbal mode change: a reset is a NEUTRAL pulse, never resent") {
    GimbalModeChange change;
    change.start(9, IMAGO_GIMBAL_MODE_RESET, kLock | kNeutral, 0);
    // The pulse: NEUTRAL in the reset's own setpoint only, cleared after 100 ms as Gremsy's
    // example does; other setpoints never repeat it.
    CHECK(*change.heldModeBits() == kLock);
    CHECK(change.update(true, kLock, false, 50 * kMs).sends == 0);
    // Its end goes out at once, repeated like a stop: a lost one would leave NEUTRAL as the
    // last setpoint, which PX4's gimbal manager keeps resending.
    const auto a = change.update(true, kLock, false, 110 * kMs);
    CHECK(a.sends == GimbalModeChange::kPulseEndRepeats);
    CHECK(*change.heldModeBits() == kLock);
    int sends = 0;
    for (int64_t t = 130 * kMs; t < 1900 * kMs; t += 20 * kMs) {
        sends += change.update(true, kLock, false, t).sends;
    }
    CHECK(sends == 0);

    const auto done = change.update(true, kLock | kNeutral, false, 1900 * kMs);
    CHECK(done.doneId == 9);
    CHECK(done.result == IMAGO_RESULT_ACCEPTED);
}

TEST_CASE("gimbal mode change: a reset settled before its pulse ended still ends it") {
    GimbalModeChange change;
    change.start(5, IMAGO_GIMBAL_MODE_RESET, kNeutral, 0);
    const auto a = change.update(true, 0, true, 30 * kMs); // already at the nose
    CHECK(a.doneId == 5);
    CHECK(a.result == IMAGO_RESULT_ACCEPTED);
    CHECK(a.sends == GimbalModeChange::kPulseEndRepeats);
    CHECK_FALSE(change.heldModeBits().has_value());
}

TEST_CASE("gimbal mode change: a new request replaces the pending one; a link loss drops it") {
    GimbalModeChange change;
    change.start(1, IMAGO_GIMBAL_MODE_LOCK, kLock, 0);
    CHECK(change.start(2, IMAGO_GIMBAL_MODE_FOLLOW, 0, 10 * kMs) == 1);
    CHECK(*change.heldModeBits() == 0);
    CHECK(change.cancel() == 2);
    CHECK(change.cancel() == 0);
    CHECK_FALSE(change.heldModeBits().has_value());
    // Without the gimbal's status nothing settles it before the fallback and the timeout.
    change.start(6, IMAGO_GIMBAL_MODE_FOLLOW, 0, 0);
    CHECK(change.update(false, 0, false, 1000 * kMs).doneId == 0);
}

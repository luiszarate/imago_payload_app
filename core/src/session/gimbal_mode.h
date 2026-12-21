#pragma once

#include "imago/imago_core.h"

#include <cstdint>
#include <optional>

namespace imago {

// One gimbal mode change at a time, as payload software v307.54 and later takes it: the mode is
// in the flags of every GIMBAL_DEVICE_SET_ATTITUDE (or the manager's setpoint PX4 hands on), so
// nothing acknowledges it; the gimbal's own GIMBAL_DEVICE_ATTITUDE_STATUS settles it.
//
// While a change is pending, every setpoint carries its mode (heldModeBits): the gimbal reports
// a new mode some time later, and a joystick that echoed the reported flags meanwhile would ask
// for the old mode again. A reset is a pulse: NEUTRAL in one setpoint, then after
// kNeutralPulseNs the same flags without it, never resent (four resets for one press, ground
// tests 2026-10-27). Other setpoints never carry NEUTRAL, so a joystick moved within the pulse
// ends it early (whether the gimbal needs NEUTRAL held for a while is unverified).
//
// Software before v307.54 ignores the flags and takes GB_MODE instead: a change the gimbal has
// not shown after kFallbackNs gets GB_MODE once. Pure logic: the caller sends and keeps time.
class GimbalModeChange {
  public:
    static constexpr int64_t kNeutralPulseNs = 100'000'000; // Gremsy's example clears it after 100 ms
    static constexpr int kPulseEndRepeats = 3;                // as a rate stop
    static constexpr int64_t kResendNs = 500'000'000;
    static constexpr int64_t kFallbackNs = 2'000'000'000;
    // GB_MODE was acknowledged 1.7-2.1 s after the set (ground tests 2026-10-27), on top of
    // the fallback's own wait.
    static constexpr int64_t kTimeoutNs = 6'000'000'000;

    struct Actions {
        int sends = 0;         // send the mode setpoint (with heldModeBits) this many times
        bool fallback = false; // send GB_MODE = mode()
        uint32_t doneId = 0;   // the request settled now, 0 none
        int32_t result = 0;    // its IMAGO_RESULT_*
    };

    // Starts a change whose setpoint carries flags (orus::gimbalModeFlags); the caller sends it
    // once now. Returns the id of the change it replaces, 0 none.
    uint32_t start(uint32_t id, imago_gimbal_mode mode, uint16_t flags, int64_t nowNs);
    // statusKnown: the gimbal has reported its flags; centred: it sits at the nose.
    Actions update(bool statusKnown, uint16_t statusFlags, bool centred, int64_t nowNs);
    // Drops the pending change (link lost). Returns its id, 0 none.
    uint32_t cancel();

    // The mode bits every setpoint carries while a change is pending, never NEUTRAL; nullopt:
    // none pending.
    std::optional<uint16_t> heldModeBits() const;
    imago_gimbal_mode mode() const { return mode_; }

  private:
    Actions finish(int32_t result);

    uint32_t id_ = 0; // 0: nothing pending
    imago_gimbal_mode mode_ = IMAGO_GIMBAL_MODE_UNKNOWN;
    uint16_t flags_ = 0;
    int64_t startNs_ = 0;
    int64_t lastSendNs_ = 0;
    bool pulseEnded_ = false;
    bool fallbackSent_ = false;
};

} // namespace imago

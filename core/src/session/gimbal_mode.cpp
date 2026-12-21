#include "session/gimbal_mode.h"

#include "payload/orus_protocol.h"

namespace imago {

uint32_t GimbalModeChange::start(uint32_t id, imago_gimbal_mode mode, uint16_t flags, int64_t nowNs) {
    const uint32_t replaced = id_;
    id_ = id;
    mode_ = mode;
    flags_ = flags;
    startNs_ = nowNs;
    lastSendNs_ = nowNs;
    pulseEnded_ = mode != IMAGO_GIMBAL_MODE_RESET;
    fallbackSent_ = false;
    return replaced;
}

GimbalModeChange::Actions GimbalModeChange::update(bool statusKnown, uint16_t statusFlags,
                                                   bool centred, int64_t nowNs) {
    Actions a;
    if (id_ == 0) {
        return a;
    }
    const bool reset = mode_ == IMAGO_GIMBAL_MODE_RESET;
    const bool shown = reset ? ((statusKnown && (statusFlags & GIMBAL_DEVICE_FLAGS_NEUTRAL) != 0) || centred)
                             : statusKnown && orus::gimbalModeFromFlags(statusFlags) == mode_;
    if (shown) {
        return finish(IMAGO_RESULT_ACCEPTED);
    }
    const int64_t elapsed = nowNs - startNs_;
    if (elapsed >= kTimeoutNs) {
        return finish(IMAGO_RESULT_TIMEOUT);
    }
    if (!pulseEnded_ && elapsed >= kNeutralPulseNs) {
        pulseEnded_ = true;
        a.sends = kPulseEndRepeats;
    } else if (!reset && nowNs - lastSendNs_ >= kResendNs) {
        lastSendNs_ = nowNs;
        a.sends = 1;
    }
    if (!fallbackSent_ && elapsed >= kFallbackNs) {
        fallbackSent_ = true;
        a.fallback = true;
    }
    return a;
}

GimbalModeChange::Actions GimbalModeChange::finish(int32_t result) {
    Actions a;
    a.doneId = id_;
    a.result = result;
    if (!pulseEnded_) {
        // The pulse must still end: NEUTRAL must never be the last setpoint.
        a.sends = kPulseEndRepeats;
    }
    id_ = 0;
    return a;
}

uint32_t GimbalModeChange::cancel() {
    const uint32_t id = id_;
    id_ = 0;
    return id;
}

std::optional<uint16_t> GimbalModeChange::heldModeBits() const {
    if (id_ == 0) {
        return std::nullopt;
    }
    // NEUTRAL only ever goes in the reset's own setpoint (start): a joystick frame inside the
    // pulse would otherwise reset the gimbal again.
    return static_cast<uint16_t>(flags_ & orus::kGimbalModeFlags & ~GIMBAL_DEVICE_FLAGS_NEUTRAL);
}

} // namespace imago

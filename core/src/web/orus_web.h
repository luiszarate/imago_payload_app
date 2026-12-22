#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace imago::web {

// The Orus L's web settings pages (firmware 3.0.5, read 2026-10-16; see
// docs/protocol/orus-l.md, "Web settings"). Plain HTML forms: the current values are in the
// page, and each section's Apply posts its own fields to the same URL.
inline constexpr uint16_t kOrusWebPort = 8000;
inline constexpr const char* kIrCameraPath = "/setup-ir-camera";
inline constexpr const char* kSystemsPath = "/setup-systems";
inline constexpr const char* kGimbalPath = "/setup-gimbal"; // "Auto Speed" (read 2026-11-09)

// Field name -> current value: each <input>'s value and each <select>'s selected option.
// Tolerant of the page's broken markup (repeated ids, a <head> inside <body>).
std::map<std::string, std::string> formValues(const std::string& html);

// Body of the "Isotherms Regions" Apply. measurementRange 0: -20..150 °C, 1: -20..550 °C.
std::string isothermForm(bool enabled, int thresholdC, int measurementRange);
// The measurement range a threshold needs: over the low range's top (150 °C) only the high
// range (-20..550 °C) can reach it; otherwise the current one stays (the low range measures
// finer). Out-of-range inputs come back clamped to 0..1.
int isothermRangeFor(int thresholdC, int currentRange);

// Body of the "Gimbal Control" Apply with Auto Speed changed and the page's other fields (motor
// power, angle mode, baud rate) as `page` (formValues) has them: the page posts them together.
std::string gimbalForm(const std::map<std::string, std::string>& page, bool autoSpeed);

// Body that restarts the payload's VIO service (fullReboot false) or the whole system.
std::string restartForm(bool fullReboot);

} // namespace imago::web

#include "core/CameraSettings.h"

#include "core/StreamSettings.h"
#include "core/Thermal.h"

#include <algorithm>
#include <utility>

namespace {

/// Most Orus L switches use 2 = on, 3 = off.
CameraSetting toggle(const char* id, const char* title, int on = 2, int off = 3) {
    CameraSetting s;
    s.id = QString::fromLatin1(id);
    s.title = QString::fromUtf8(title);
    s.toggle = true;
    s.on = on;
    s.off = off;
    return s;
}

CameraSetting choice(const char* id, const char* title, QList<CameraSetting::Option> options,
                     const char* note = nullptr) {
    CameraSetting s;
    s.id = QString::fromLatin1(id);
    s.title = QString::fromUtf8(title);
    s.options = std::move(options);
    if (note != nullptr) {
        s.note = QString::fromUtf8(note);
    }
    return s;
}

/// value 0 until count, shown as 1, 2, 3... with an optional suffix.
CameraSetting steps(const char* id, const char* title, int count, const char* suffix = "") {
    QList<CameraSetting::Option> options;
    for (int i = 0; i < count; ++i) {
        options.append({i, QString::number(i + 1) + QString::fromUtf8(suffix)});
    }
    return choice(id, title, options);
}

/// Names for the values from `first` on.
CameraSetting named(const char* id, const char* title, int first, const QStringList& names) {
    QList<CameraSetting::Option> options;
    for (int i = 0; i < names.size(); ++i) {
        options.append({first + i, names[i]});
    }
    return choice(id, title, options);
}

CameraSetting reversed(CameraSetting setting) {
    std::reverse(setting.options.begin(), setting.options.end());
    return setting;
}

CameraSetting range(const char* id, const char* title, int min, int max, int step = 1, const char* unit = "") {
    CameraSetting s;
    s.id = QString::fromLatin1(id);
    s.title = QString::fromUtf8(title);
    s.min = min;
    s.max = max;
    s.step = step;
    s.unit = QString::fromUtf8(unit);
    return s;
}

// Names from the camera's own definition (http://<payload>:9000), values counted up.
QStringList shutterSpeeds() {
    return QStringLiteral("1/1 1/2 1/4 1/8 1/15 1/30 1/60 1/90 1/100 1/125 1/180 1/250 1/350 1/500 1/725 1/1000 "
                          "1/1500 1/2000 1/3000 1/4000 1/6000 1/10000").split(QLatin1Char(' '));
}
QStringList apertures() {
    return QStringLiteral("F14 F11 F9.6 F8.0 F6.8 F5.6 F4.0 F3.4 F2.8 F2.4 F2.0 F1.6").split(QLatin1Char(' '));
}
QStringList gains() {
    return QStringLiteral("0.0 dB|3.6 dB|7.1 dB|10.7 dB|14.3 dB|17.9 dB|21.4 dB|25.0 dB|28.6 dB|32.1 dB|35.7 dB|"
                          "39.3 dB|42.9 dB|46.4 dB|50.0 dB").split(QLatin1Char('|'));
}
/// The camera names two gains per limit: normal and high sensitivity, as it seems.
QStringList gainLimits() {
    return QStringLiteral("10.7 / 15 dB|14.3 / 20 dB|17.9 / 25 dB|21.4 / 30 dB|25.0 / 35 dB|28.6 / 40 dB|"
                          "32.1 / 45 dB|35.7 / 50 dB|39.3 / 55 dB|42.9 / 60 dB|46.4 / 65 dB|50.0 / 70 dB")
        .split(QLatin1Char('|'));
}
QStringList compensations() {
    return QStringLiteral("Off|−10.5 dB|−9 dB|−7.5 dB|−6 dB|−4.5 dB|−3 dB|−1.5 dB|0 dB|+1.5 dB|+3 dB|+4.5 dB|"
                          "+6 dB|+7.5 dB|+9 dB|+10.5 dB").split(QLatin1Char('|'));
}

/// LRF_MODE goes out through imago_lrf_set_mode (AppModel::setCameraSetting).
CameraSetting rangeFinder() {
    QList<CameraSetting::Option> options;
    const QStringList rates = StreamSettings::rangeFinderRates();
    for (int mode = 0; mode < rates.size(); ++mode) {
        options.append({mode, rates[mode]});
    }
    return choice("LRF_MODE", "Measurements", options);
}

QList<CameraSettingSection> image() {
    return {
        {QStringLiteral("zoom"), QStringLiteral("Zoom"),
         {
             choice("C_V_ZM_MODE", "Zoom mode", {{0, QStringLiteral("Combined · 300×")}, {2, QStringLiteral("Super resolution · 25×")}}),
             steps("C_V_Z_SPD", "Zoom speed", 8),
             toggle("C_V_STZOOM", "Stable zoom", 1, 0),
         },
         QStringLiteral("Zoom speed applies to the + and − buttons, the mouse wheel and the gamepad.")},
        {QStringLiteral("focus"), QStringLiteral("Focus"),
         {
             choice("C_V_FM", "Focus mode", {{1, QStringLiteral("Auto")}, {0, QStringLiteral("Manual")}, {2, QStringLiteral("One-push")}}),
             steps("C_V_F_SPD", "Focus speed", 8),
             choice("C_V_AF_SEN", "Autofocus sensitivity", {{2, QStringLiteral("Normal")}, {3, QStringLiteral("Low")}})
                 .onlyWhen("C_V_FM", {1}),
         },
         {}},
        {QStringLiteral("exposure"), QStringLiteral("Exposure"),
         {
             choice("C_V_AE", "Exposure mode",
                    {{0, QStringLiteral("Auto")}, {10, QStringLiteral("Shutter priority")},
                     {11, QStringLiteral("Iris priority")}, {3, QStringLiteral("Manual")}}),
             named("C_V_SP", "Shutter", 0, shutterSpeeds()).onlyWhen("C_V_AE", {3, 10}),
             reversed(named("C_V_IrP", "Aperture", 5, apertures())).onlyWhen("C_V_AE", {3, 11}), // widest first
             named("C_V_GAIN", "Gain", 1, gains()).onlyWhen("C_V_AE", {3}),
             named("C_V_EXCOMP", "Exposure compensation", 0, compensations()).onlyWhen("C_V_AE", {0, 10, 11}),
             named("C_V_GAINLIMIT", "Gain limit", 4, gainLimits()).onlyWhen("C_V_AE", {0, 10, 11}),
             toggle("C_V_HS", "High sensitivity"),
         },
         QStringLiteral("Shutter, aperture and gain show in the modes that use them.")},
        {QStringLiteral("rangeFinder"), QStringLiteral("Laser range finder"),
         {rangeFinder()},
         QStringLiteral("How often the range finder measures. Shown as chosen at once, then read back from the payload: through Herelink its answer often does not come back, though the setting applies.")},
        {QStringLiteral("image"), QStringLiteral("Image"),
         {
             toggle("C_V_DEFOG", "Defog"),
             steps("C_V_DEFOG_LV", "Defog level", 4),
             choice("C_V_EIS", "Stabilization (EIS)", {{2, QStringLiteral("On")}, {3, QStringLiteral("Off")}, {0, QStringLiteral("Hold")}}),
             choice("C_V_EIS_LV", "Stabilization level", {{2, QStringLiteral("Super")}, {3, QStringLiteral("Super+")}}),
             choice("C_V_NSREDUCT", "Noise reduction",
                    {{0, QStringLiteral("Off")}, {1, QStringLiteral("1")}, {2, QStringLiteral("2")},
                     {3, QStringLiteral("3")}, {4, QStringLiteral("4")}, {5, QStringLiteral("5")}}),
             toggle("C_V_FLREDUCT", "Flicker reduction"),
             toggle("C_V_FLIP", "Flip image"),
         },
         {}},
        {QStringLiteral("enhance"), QStringLiteral("Visibility"),
         {
             toggle("C_V_VE", "Visibility enhancer", 6, 3),
             range("C_V_VE_BR", "Enhancer brightness", 0, 6).onlyWhen("C_V_VE", {6}),
             choice("C_V_VE_COMP", "Enhancer compensation",
                    {{0, QStringLiteral("Very dark")}, {1, QStringLiteral("Dark")}, {2, QStringLiteral("Standard")},
                     {3, QStringLiteral("Bright")}}).onlyWhen("C_V_VE", {6}),
             choice("C_V_VE_COMP_LV", "Compensation level",
                    {{0, QStringLiteral("Low")}, {1, QStringLiteral("Mid")}, {2, QStringLiteral("High")}})
                 .onlyWhen("C_V_VE", {6}),
             choice("ADV_EO_IMG_ENH", "Payload enhancement",
                    {{0, QStringLiteral("Off")}, {1, QStringLiteral("CV")}, {2, QStringLiteral("SR")},
                     {3, QStringLiteral("CV + SR")}}),
             toggle("ADV_EO_EIS", "Payload stabilization", 1, 0),
             toggle("ADV_DRIFT_COMP", "Drift compensation", 1, 0).onlyWhen("ADV_EO_EIS", {1}),
         },
         QStringLiteral("The enhancer is the EO camera's own; the payload settings are its \"Advanced\" ones. Try them on the ground first: their effect on the video's delay has not been measured.")},
        {QStringLiteral("night"), QStringLiteral("Day / night"),
         {
             choice("C_V_ICR", "IR-cut filter", {{2, QStringLiteral("Auto")}, {3, QStringLiteral("Manual")}}),
             choice("C_V_ICR_MAN", "IR-cut (manual)", {{3, QStringLiteral("Day")}, {2, QStringLiteral("Night")}},
                    "Only with the IR-cut filter on manual."),
             range("C_V_ICR_THR", "IR-cut threshold", 0, 255).onlyWhen("C_V_ICR", {2}),
         },
         {}},
        {QStringLiteral("fans"), QStringLiteral("Fans"),
         {
             choice("C_F_DEFOG", "Lens defog", {{0, QStringLiteral("Auto")}, {2, QStringLiteral("On")}, {1, QStringLiteral("Off")}}),
             range("C_F_DEFOG_THR", "Lens defog threshold", 10, 90).onlyWhen("C_F_DEFOG", {0}),
             choice("C_F_HSINK", "Heatsink",
                    {{0, QStringLiteral("Auto")}, {2, QStringLiteral("25 %")}, {3, QStringLiteral("50 %")},
                     {4, QStringLiteral("75 %")}, {5, QStringLiteral("Full")}, {1, QStringLiteral("Off")}}),
             range("C_F_HSINK_THR", "Heatsink threshold", 10, 90).onlyWhen("C_F_HSINK", {0}),
         },
         QStringLiteral("On Auto each fan follows its threshold. Leave the heatsink on Auto unless Gremsy says otherwise.")},
        {QStringLiteral("osd"), QStringLiteral("Overlay"),
         {
             choice("OSD_MODE", "Payload OSD in the video", {{0, QStringLiteral("Off")}, {2, QStringLiteral("Status")}, {1, QStringLiteral("Debug")}}),
         },
         QStringLiteral("The text the payload draws into the picture itself (and into recordings).")},
        {QStringLiteral("storage"), QStringLiteral("Storage"),
         {
             choice("STORAGE_TYPE", "Photos and videos go to",
                    {{0, QStringLiteral("Internal storage")}, {1, QStringLiteral("SD card")}}),
         },
         {}},
    };
}

QList<CameraSettingSection> infrared() {
    QList<CameraSetting::Option> palettes;
    for (int i = 0; i < IMAGO_IR_PALETTE_COUNT; ++i) {
        palettes.append({i, Thermal::paletteName(-1, i)});
    }
    return {
        {QStringLiteral("ir"), QStringLiteral("Thermal"),
         {
             choice("C_T_PALETTE", "Palette", palettes),
             steps("C_T_ZOOM", "Digital zoom", Thermal::kMaxZoom, "×"),
         },
         QStringLiteral("Also on the thermal bar under the video while the view is IR or IR + EO.")},
        {QStringLiteral("irImage"), QStringLiteral("Thermal image"),
         {
             choice("C_T_IMG_MODE", "Image mode",
                    {{0, QStringLiteral("Soft")}, {1, QStringLiteral("Standard")}, {2, QStringLiteral("Enhanced")}}),
             choice("C_T_IMG_TONE", "Tone", {{0, QStringLiteral("Warm")}, {1, QStringLiteral("Cool")}}),
             choice("C_T_DIMMING_MODE", "Dimming",
                    {{0, QStringLiteral("Mode 0")}, {1, QStringLiteral("Mode 1")}, {2, QStringLiteral("Mode 2")}}),
             choice("C_T_OBSER_MODE", "Observation mode",
                    {{0, QStringLiteral("Observation")}, {1, QStringLiteral("Temperature")}}),
             toggle("C_T_STRIATION", "Anti-striation", 1, 0),
             toggle("ADV_IR_IMG_ENH", "Payload enhancement", 1, 0),
             toggle("ADV_IR_EIS", "Payload stabilization", 1, 0),
         },
         {}},
        {QStringLiteral("irSpot"), QStringLiteral("Spot meter"),
         {
             toggle("C_T_SPOT_M", "Spot meter", 1, 0),
             choice("C_T_SPOT_U", "Units", {{0, QStringLiteral("°C")}, {1, QStringLiteral("°F")}, {2, QStringLiteral("K")}})
                 .onlyWhen("C_T_SPOT_M", {1}),
             range("C_T_SPOT_S", "Size", 16, 128, 4).onlyWhen("C_T_SPOT_M", {1}),
         },
         {}},
    };
}

QList<CameraSettingSection> gimbal() {
    return {
        {QStringLiteral("gimbal"), QStringLiteral("Gimbal"),
         {
             choice("GB_MODE", "Mode", {{1, QStringLiteral("Lock")}, {2, QStringLiteral("Follow")}, {3, QStringLiteral("Mapping")}, {0, QStringLiteral("Off")}})
                 .replacedWith(CameraSettingsCatalog::kControlFlags),
             choice("GB_FW_FLAG", "Mode commands from",
                    {{0, QStringLiteral("Autopilot")}, {1, QStringLiteral("Onboard computer")}, {2, QStringLiteral("SBUS")}},
                    "Lock and follow sent straight to the payload (Payload IP, without the autopilot's gimbal manager) need Onboard computer; through the autopilot either works. Mapping does not get through the autopilot."),
             choice("RC_MODE", "RC input", {{0, QStringLiteral("Gremsy")}, {1, QStringLiteral("Standard")}},
                    "How the pilot's RC drives the gimbal."),
             toggle("GB_P_PANDRIFT", "Reduce yaw drift", 1, 0),
         },
         {}},
        {QStringLiteral("gimbalSpeed"), QStringLiteral("Gimbal speed limits"),
         {
             range("GB_SPD_Y", "Pan limit", 1, 180, 1, "°/s"),
             range("GB_SPD_P", "Tilt limit", 1, 180, 1, "°/s"),
         },
         QStringLiteral("The payload never turns the gimbal faster than this, whatever the sticks ask. A limit under the Pan or Tilt speed below cuts it short.")},
    };
}

} // namespace

CameraSetting CameraSetting::onlyWhen(const char* otherId, QList<int> values) const {
    CameraSetting copy = *this;
    copy.conditionId = QString::fromLatin1(otherId);
    copy.conditionValues = std::move(values);
    return copy;
}

CameraSetting CameraSetting::replacedWith(const QString& otherId) const {
    CameraSetting copy = *this;
    copy.replacedBy = otherId;
    return copy;
}

bool CameraSetting::applies(const QVariantMap& values) const {
    if (!replacedBy.isEmpty() && values.contains(replacedBy)) {
        return false;
    }
    const auto current = values.constFind(conditionId);
    return conditionId.isEmpty() || current == values.cend() || conditionValues.contains(current->toInt());
}

QString CameraSetting::label(int value) const {
    for (const Option& option : options) {
        if (option.value == value) {
            return option.label;
        }
    }
    return QString::number(value);
}

void SettingReads::start(const QStringList& ids) {
    ids_ = ids;
    answered_.clear();
    written_.clear();
}

void SettingReads::arrived(const QString& id) {
    if (!written_.contains(id)) {
        answered_.insert(id);
    }
}

QStringList SettingReads::missing() const {
    QStringList result;
    for (const QString& id : ids_) {
        if (!answered_.contains(id) && !written_.contains(id)) {
            result.append(id);
        }
    }
    return result;
}

bool SettingReads::silent() const {
    return std::none_of(ids_.cbegin(), ids_.cend(), [this](const QString& id) { return answered_.contains(id); });
}

QStringList CameraSettingsCatalog::ids(int page) {
    QStringList result;
    for (const CameraSettingSection& section : sections(page)) {
        for (const CameraSetting& setting : section.settings) {
            result.append(setting.id);
        }
    }
    return result;
}

QStringList CameraSettingsCatalog::pageTitles() {
    return {QStringLiteral("Camera"), QStringLiteral("Thermal & stream"), QStringLiteral("Gimbal"),
            QStringLiteral("Controller"), QStringLiteral("Map")};
}

QList<CameraSettingSection> CameraSettingsCatalog::sections(int page) {
    switch (page) {
    case CameraPage:
        return image();
    case ThermalPage:
        return infrared();
    case GimbalPage:
        return gimbal();
    default:
        return {};
    }
}

QVariantList CameraSettingsCatalog::sectionsVariant(int page) {
    QVariantList result;
    for (const CameraSettingSection& section : sections(page)) {
        QVariantList settings;
        for (const CameraSetting& setting : section.settings) {
            QVariantList options;
            if (setting.toggle) {
                options = {QVariantMap{{QStringLiteral("value"), setting.on}, {QStringLiteral("label"), QStringLiteral("On")}},
                           QVariantMap{{QStringLiteral("value"), setting.off}, {QStringLiteral("label"), QStringLiteral("Off")}}};
            }
            for (const CameraSetting::Option& option : setting.options) {
                options.append(QVariantMap{{QStringLiteral("value"), option.value}, {QStringLiteral("label"), option.label}});
            }
            settings.append(QVariantMap{
                {QStringLiteral("id"), setting.id},
                {QStringLiteral("title"), setting.title},
                {QStringLiteral("note"), setting.note},
                {QStringLiteral("toggle"), setting.toggle},
                {QStringLiteral("on"), setting.on},
                {QStringLiteral("off"), setting.off},
                {QStringLiteral("range"), setting.isRange()},
                {QStringLiteral("min"), setting.min},
                {QStringLiteral("max"), setting.max},
                {QStringLiteral("step"), setting.step},
                {QStringLiteral("unit"), setting.unit},
                {QStringLiteral("options"), options},
            });
        }
        result.append(QVariantMap{
            {QStringLiteral("id"), section.id},
            {QStringLiteral("title"), section.title},
            {QStringLiteral("footer"), section.footer},
            {QStringLiteral("settings"), settings},
        });
    }
    return result;
}

QList<int> CameraSettingsCatalog::bitrates() {
    QList<int> result;
    for (const int mbps : {1, 2, 3, 4, 6, 8}) {
        result.append(mbps * 1'000'000);
    }
    return result;
}

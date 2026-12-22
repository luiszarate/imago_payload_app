import Foundation

/// A setting the payload keeps, written with PARAM_EXT_SET and read with PARAM_EXT_REQUEST_READ
/// (values in docs/protocol/orus-l.md).
struct CameraSetting: Identifiable {
    struct Option: Hashable {
        let value: UInt32
        let label: String
    }

    enum Kind {
        /// Shown as a switch.
        case toggle(on: UInt32, off: UInt32)
        /// Shown as a menu, or as segments when there are few short options.
        case choice([Option])
        /// Shown as a slider, sent when let go.
        case range(ClosedRange<UInt32>, step: UInt32, unit: String)
    }

    /// The other setting this one depends on: without one of these values it does nothing.
    struct Condition {
        let id: String
        let values: Set<UInt32>
    }

    /// The param_id.
    let id: String
    let title: String
    let kind: Kind
    var note: String?
    /// Hidden while the setting it depends on has another value.
    var condition: Condition?
    /// Newer payload software has this setting instead: hidden once that one answers.
    var replacedBy: String?

    func only(when id: String, _ values: UInt32...) -> CameraSetting {
        var copy = self
        copy.condition = Condition(id: id, values: Set(values))
        return copy
    }

    func replaced(by id: String) -> CameraSetting {
        var copy = self
        copy.replacedBy = id
        return copy
    }

    /// Whether to show it, given what the payload answered. An unread condition hides nothing:
    /// through Herelink reads may go unanswered while changes still apply.
    func applies(given values: [String: UInt32]) -> Bool {
        if let replacedBy, values[replacedBy] != nil { return false }
        guard let condition, let current = values[condition.id] else { return true }
        return condition.values.contains(current)
    }

    var options: [Option] {
        switch kind {
        case let .toggle(on, off): [Option(value: on, label: "On"), Option(value: off, label: "Off")]
        case let .choice(options): options
        case .range: []
        }
    }

    func label(for value: UInt32) -> String {
        options.first { $0.value == value }?.label ?? "\(value)"
    }

    /// Most Orus L switches use 2 = on, 3 = off.
    static func toggle(_ id: String, _ title: String, on: UInt32 = 2, off: UInt32 = 3,
                       note: String? = nil) -> CameraSetting {
        CameraSetting(id: id, title: title, kind: .toggle(on: on, off: off), note: note)
    }

    static func choice(_ id: String, _ title: String, _ options: [(UInt32, String)],
                       note: String? = nil) -> CameraSetting {
        CameraSetting(id: id, title: title,
                      kind: .choice(options.map { Option(value: $0.0, label: $0.1) }), note: note)
    }

    static func range(_ id: String, _ title: String, _ limits: ClosedRange<UInt32>, step: UInt32 = 1,
                      unit: String = "", note: String? = nil) -> CameraSetting {
        CameraSetting(id: id, title: title, kind: .range(limits, step: step, unit: unit), note: note)
    }

    /// value 0..<count shown as labels from `label`.
    static func steps(_ id: String, _ title: String, count: UInt32, note: String? = nil,
                      label: (UInt32) -> String) -> CameraSetting {
        choice(id, title, (0..<count).map { ($0, label($0)) }, note: note)
    }
}

struct CameraSettingSection: Identifiable {
    let id: String
    let title: String
    let settings: [CameraSetting]
    var footer: String?
}

/// The settings the app shows, grouped as on the settings screen.
enum CameraSettingsCatalog {
    static let image: [CameraSettingSection] = [
        CameraSettingSection(id: "zoom", title: "Zoom", settings: [
            .choice("C_V_ZM_MODE", "Zoom mode", [(0, "Combined · 300×"), (2, "Super resolution · 25×")]),
            .steps("C_V_Z_SPD", "Zoom speed", count: 8) { "\($0 + 1)" },
            .toggle("C_V_STZOOM", "Stable zoom", on: 1, off: 0),
        ], footer: "Zoom speed applies to the + and − buttons, a pinch and the gamepad."),
        CameraSettingSection(id: "focus", title: "Focus", settings: [
            .choice("C_V_FM", "Focus mode", [(1, "Auto"), (0, "Manual"), (2, "One-push")]),
            .steps("C_V_F_SPD", "Focus speed", count: 8) { "\($0 + 1)" },
            .choice("C_V_AF_SEN", "Autofocus sensitivity", [(2, "Normal"), (3, "Low")])
                .only(when: "C_V_FM", 1),
        ]),
        CameraSettingSection(id: "exposure", title: "Exposure", settings: [
            .choice("C_V_AE", "Exposure mode",
                    [(0, "Auto"), (10, "Shutter priority"), (11, "Iris priority"), (3, "Manual")]),
            .choice("C_V_SP", "Shutter", labels(from: 0, shutterSpeeds)).only(when: "C_V_AE", 3, 10),
            .choice("C_V_IrP", "Aperture", labels(from: 5, apertures).reversed()).only(when: "C_V_AE", 3, 11),
            .choice("C_V_GAIN", "Gain", labels(from: 1, gains)).only(when: "C_V_AE", 3),
            .choice("C_V_EXCOMP", "Exposure compensation", [(0, "Off")] + labels(from: 1, compensations))
                .only(when: "C_V_AE", 0, 10, 11),
            .choice("C_V_GAINLIMIT", "Gain limit", labels(from: 4, gainLimits)).only(when: "C_V_AE", 0, 10, 11),
            .toggle("C_V_HS", "High sensitivity"),
        ], footer: "Shutter, aperture and gain show in the modes that use them."),
        CameraSettingSection(id: "image", title: "Image", settings: [
            .toggle("C_V_DEFOG", "Defog"),
            .steps("C_V_DEFOG_LV", "Defog level", count: 4) { "\($0 + 1)" },
            .choice("C_V_EIS", "Stabilization (EIS)", [(2, "On"), (3, "Off"), (0, "Hold")]),
            .choice("C_V_EIS_LV", "Stabilization level", [(2, "Super"), (3, "Super+")]),
            .choice("C_V_NSREDUCT", "Noise reduction",
                    [(0, "Off"), (1, "1"), (2, "2"), (3, "3"), (4, "4"), (5, "5")]),
            .toggle("C_V_FLREDUCT", "Flicker reduction"),
            .toggle("C_V_FLIP", "Flip image"),
        ]),
        CameraSettingSection(id: "enhance", title: "Visibility", settings: [
            .toggle("C_V_VE", "Visibility enhancer", on: 6, off: 3),
            .range("C_V_VE_BR", "Enhancer brightness", 0...6).only(when: "C_V_VE", 6),
            .choice("C_V_VE_COMP", "Enhancer compensation",
                    [(0, "Very dark"), (1, "Dark"), (2, "Standard"), (3, "Bright")]).only(when: "C_V_VE", 6),
            .choice("C_V_VE_COMP_LV", "Compensation level", [(0, "Low"), (1, "Mid"), (2, "High")])
                .only(when: "C_V_VE", 6),
            .choice("ADV_EO_IMG_ENH", "Payload enhancement",
                    [(0, "Off"), (1, "CV"), (2, "SR"), (3, "CV + SR")]),
            .toggle("ADV_EO_EIS", "Payload stabilization", on: 1, off: 0),
            .toggle("ADV_DRIFT_COMP", "Drift compensation", on: 1, off: 0).only(when: "ADV_EO_EIS", 1),
        ], footer: "The enhancer is the EO camera's own; the payload settings are its \"Advanced\" ones. Try them on the ground first: their effect on the video's delay has not been measured."),
        CameraSettingSection(id: "night", title: "Day / night", settings: [
            .choice("C_V_ICR", "IR-cut filter", [(2, "Auto"), (3, "Manual")]),
            .choice("C_V_ICR_MAN", "IR-cut (manual)", [(3, "Day"), (2, "Night")],
                    note: "Only with the IR-cut filter on manual."),
            .range("C_V_ICR_THR", "IR-cut threshold", 0...255).only(when: "C_V_ICR", 2),
        ]),
        CameraSettingSection(id: "fans", title: "Fans", settings: [
            .choice("C_F_DEFOG", "Lens defog", [(0, "Auto"), (2, "On"), (1, "Off")]),
            .range("C_F_DEFOG_THR", "Lens defog threshold", 10...90).only(when: "C_F_DEFOG", 0),
            .choice("C_F_HSINK", "Heatsink",
                    [(0, "Auto"), (2, "25 %"), (3, "50 %"), (4, "75 %"), (5, "Full"), (1, "Off")]),
            .range("C_F_HSINK_THR", "Heatsink threshold", 10...90).only(when: "C_F_HSINK", 0),
        ], footer: "On Auto each fan follows its threshold. Leave the heatsink on Auto unless Gremsy says otherwise."),
        CameraSettingSection(id: "lrf", title: "Laser range finder", settings: [
            .choice(rangeFinderID, "Measurements per second", [(0, "1 Hz"), (1, "4 Hz"), (2, "10 Hz"), (3, "Off")]),
        ], footer: "How often the laser range finder measures; its distance shows in the top bar. Through Herelink the payload may not confirm the change, so the rate asked shows at once and is read back from the payload a moment later."),
        CameraSettingSection(id: "osd", title: "Overlay", settings: [
            .choice("OSD_MODE", "Payload OSD in the video", [(0, "Off"), (2, "Status"), (1, "Debug")]),
        ], footer: "The text the payload draws into the picture itself (and into recordings)."),
        CameraSettingSection(id: "storage", title: "Storage", settings: [
            .choice("STORAGE_TYPE", "Photos and videos go to", [(0, "Internal storage"), (1, "SD card")]),
        ]),
    ]

    static let infrared: [CameraSettingSection] = [
        CameraSettingSection(id: "ir", title: "Thermal", settings: [
            .steps("C_T_PALETTE", "Palette", count: UInt32(IRPalette.count)) { IRPalette.name(Int($0)) },
            .steps("C_T_ZOOM", "Digital zoom", count: 8) { "\($0 + 1)×" },
        ], footer: "Also on the thermal bar under the video while the view is IR or IR + EO."),
        CameraSettingSection(id: "irImage", title: "Thermal image", settings: [
            .choice("C_T_IMG_MODE", "Image mode", [(0, "Soft"), (1, "Standard"), (2, "Enhanced")]),
            .choice("C_T_IMG_TONE", "Tone", [(0, "Warm"), (1, "Cool")]),
            .choice("C_T_DIMMING_MODE", "Dimming", [(0, "Mode 0"), (1, "Mode 1"), (2, "Mode 2")]),
            .choice("C_T_OBSER_MODE", "Observation mode", [(0, "Observation"), (1, "Temperature")]),
            .toggle("C_T_STRIATION", "Anti-striation", on: 1, off: 0),
            .toggle("ADV_IR_IMG_ENH", "Payload enhancement", on: 1, off: 0),
            .toggle("ADV_IR_EIS", "Payload stabilization", on: 1, off: 0),
        ]),
        CameraSettingSection(id: "irSpot", title: "Spot meter", settings: [
            .toggle("C_T_SPOT_M", "Spot meter", on: 1, off: 0),
            .choice("C_T_SPOT_U", "Units", [(0, "°C"), (1, "°F"), (2, "K")]).only(when: "C_T_SPOT_M", 1),
            .range("C_T_SPOT_S", "Size", 16...128, step: 4).only(when: "C_T_SPOT_M", 1),
        ]),
    ]

    static let gimbal: [CameraSettingSection] = [
        CameraSettingSection(id: "gimbal", title: "Gimbal", settings: [
            .choice("GB_MODE", "Mode", [(1, "Lock"), (2, "Follow"), (3, "Mapping"), (0, "Off")])
                .replaced(by: controlFlagsID),
            .choice(controlFlagsID, "Mode commands from",
                    [(0, "Autopilot"), (1, "Onboard computer"), (2, "SBUS")],
                    note: "Lock and follow sent straight to the payload (Payload IP, without the autopilot's gimbal manager) need Onboard computer; through the autopilot either works. Mapping does not get through the autopilot."),
            .choice("RC_MODE", "RC input", [(0, "Gremsy"), (1, "Standard")],
                    note: "How the pilot's RC drives the gimbal."),
            .toggle("GB_P_PANDRIFT", "Reduce yaw drift", on: 1, off: 0),
        ]),
        CameraSettingSection(id: "gimbalSpeed", title: "Gimbal speed limits", settings: [
            .range("GB_SPD_Y", "Pan limit", 1...180, unit: "°/s"),
            .range("GB_SPD_P", "Tilt limit", 1...180, unit: "°/s"),
        ], footer: "The payload never turns the gimbal faster than this, whatever the sticks ask. A limit under the Pan or Tilt speed below cuts it short."),
    ]

    static var all: [CameraSettingSection] { image + infrared + gimbal }

    /// The range finder's rate: read as a setting, but set with its own command
    /// (imago_lrf_set_mode), so `AppModel.set` sends it apart.
    static let rangeFinderID = "LRF_MODE"
    /// Whose mode commands the gimbal obeys; new in payload software v307.54, which dropped
    /// GB_MODE (the mode is on the gimbal rail either way).
    static let controlFlagsID = "GB_FW_FLAG"

    // Names from the camera's own definition (http://<payload>:9000), values counted up.
    private static let shutterSpeeds = [
        "1/1", "1/2", "1/4", "1/8", "1/15", "1/30", "1/60", "1/90", "1/100", "1/125", "1/180",
        "1/250", "1/350", "1/500", "1/725", "1/1000", "1/1500", "1/2000", "1/3000", "1/4000",
        "1/6000", "1/10000",
    ]
    private static let apertures = ["F14", "F11", "F9.6", "F8.0", "F6.8", "F5.6", "F4.0", "F3.4",
                                    "F2.8", "F2.4", "F2.0", "F1.6"]
    private static let gains = [
        "0.0 dB", "3.6 dB", "7.1 dB", "10.7 dB", "14.3 dB", "17.9 dB", "21.4 dB", "25.0 dB",
        "28.6 dB", "32.1 dB", "35.7 dB", "39.3 dB", "42.9 dB", "46.4 dB", "50.0 dB",
    ]
    /// The camera names two gains per limit: normal and high sensitivity, as it seems.
    private static let gainLimits = [
        "10.7 / 15 dB", "14.3 / 20 dB", "17.9 / 25 dB", "21.4 / 30 dB", "25.0 / 35 dB",
        "28.6 / 40 dB", "32.1 / 45 dB", "35.7 / 50 dB", "39.3 / 55 dB", "42.9 / 60 dB",
        "46.4 / 65 dB", "50.0 / 70 dB",
    ]
    private static let compensations = [
        "−10.5 dB", "−9 dB", "−7.5 dB", "−6 dB", "−4.5 dB", "−3 dB", "−1.5 dB", "0 dB",
        "+1.5 dB", "+3 dB", "+4.5 dB", "+6 dB", "+7.5 dB", "+9 dB", "+10.5 dB",
    ]

    private static func labels(from first: UInt32, _ names: [String]) -> [(UInt32, String)] {
        names.enumerated().map { (first + UInt32($0.offset), $0.element) }
    }
}

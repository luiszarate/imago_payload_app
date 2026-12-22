package aero.imago.payloadcontrol.core

/**
 * A setting the payload keeps, written with PARAM_EXT_SET and read with PARAM_EXT_REQUEST_READ
 * (values in docs/protocol/orus-l.md).
 */
data class CameraSetting(
    /** The param_id. */
    val id: String,
    val title: String,
    val kind: Kind,
    val note: String? = null,
    /** Hidden while the setting it depends on has another value. */
    val condition: Condition? = null,
    /** Newer payload software has this setting instead: hidden once that one answers. */
    val replacedBy: String? = null,
) {
    data class Option(val value: Int, val label: String)

    /** The other setting this one depends on: without one of these values it does nothing. */
    data class Condition(val id: String, val values: Set<Int>)

    sealed interface Kind {
        /** Shown as a switch. */
        data class Toggle(val on: Int, val off: Int) : Kind
        /** Shown as a menu. */
        data class Choice(val options: List<Option>) : Kind
        /** Shown as a slider, sent when let go. */
        data class Range(val limits: IntRange, val step: Int, val unit: String) : Kind
    }

    fun onlyWhen(id: String, vararg values: Int) = copy(condition = Condition(id, values.toSet()))

    /**
     * Whether to show it, given what the payload answered. An unread condition hides nothing:
     * through Herelink reads may go unanswered while changes still apply.
     */
    fun applies(values: Map<String, Int>): Boolean {
        if (replacedBy != null && replacedBy in values) return false
        val current = condition?.let { values[it.id] } ?: return true
        return current in condition.values
    }

    val options: List<Option>
        get() = when (kind) {
            is Kind.Toggle -> listOf(Option(kind.on, "On"), Option(kind.off, "Off"))
            is Kind.Choice -> kind.options
            is Kind.Range -> emptyList()
        }

    fun label(value: Int): String = options.firstOrNull { it.value == value }?.label ?: "$value"

    companion object {
        /** Most Orus L switches use 2 = on, 3 = off. */
        fun toggle(id: String, title: String, on: Int = 2, off: Int = 3, note: String? = null) =
            CameraSetting(id, title, Kind.Toggle(on, off), note)

        fun choice(id: String, title: String, vararg options: Pair<Int, String>, note: String? = null) =
            CameraSetting(id, title, Kind.Choice(options.map { Option(it.first, it.second) }), note)

        /** Names for the values from `first` on. */
        fun named(id: String, title: String, first: Int, names: List<String>) =
            CameraSetting(id, title, Kind.Choice(names.mapIndexed { i, name -> Option(first + i, name) }))

        fun range(id: String, title: String, limits: IntRange, step: Int = 1, unit: String = "") =
            CameraSetting(id, title, Kind.Range(limits, step, unit))

        /** value 0 until count shown as labels from `label`. */
        fun steps(id: String, title: String, count: Int, note: String? = null, label: (Int) -> String) =
            CameraSetting(id, title, Kind.Choice((0 until count).map { Option(it, label(it)) }), note)
    }
}

data class CameraSettingSection(
    val id: String,
    val title: String,
    val settings: List<CameraSetting>,
    val footer: String? = null,
)

/** The settings the app shows, grouped as on the settings screen. */
object CameraSettingsCatalog {
    private fun toggle(id: String, title: String, on: Int = 2, off: Int = 3, note: String? = null) =
        CameraSetting.toggle(id, title, on, off, note)

    // Names from the camera's own definition (http://<payload>:9000), values counted up.
    private val shutterSpeeds = listOf(
        "1/1", "1/2", "1/4", "1/8", "1/15", "1/30", "1/60", "1/90", "1/100", "1/125", "1/180",
        "1/250", "1/350", "1/500", "1/725", "1/1000", "1/1500", "1/2000", "1/3000", "1/4000",
        "1/6000", "1/10000",
    )
    private val apertures = listOf("F14", "F11", "F9.6", "F8.0", "F6.8", "F5.6", "F4.0", "F3.4",
                                   "F2.8", "F2.4", "F2.0", "F1.6")
    private val gains = listOf(
        "0.0 dB", "3.6 dB", "7.1 dB", "10.7 dB", "14.3 dB", "17.9 dB", "21.4 dB", "25.0 dB",
        "28.6 dB", "32.1 dB", "35.7 dB", "39.3 dB", "42.9 dB", "46.4 dB", "50.0 dB",
    )
    /** The camera names two gains per limit: normal and high sensitivity, as it seems. */
    private val gainLimits = listOf(
        "10.7 / 15 dB", "14.3 / 20 dB", "17.9 / 25 dB", "21.4 / 30 dB", "25.0 / 35 dB",
        "28.6 / 40 dB", "32.1 / 45 dB", "35.7 / 50 dB", "39.3 / 55 dB", "42.9 / 60 dB",
        "46.4 / 65 dB", "50.0 / 70 dB",
    )
    private val compensations = listOf(
        "Off", "−10.5 dB", "−9 dB", "−7.5 dB", "−6 dB", "−4.5 dB", "−3 dB", "−1.5 dB", "0 dB",
        "+1.5 dB", "+3 dB", "+4.5 dB", "+6 dB", "+7.5 dB", "+9 dB", "+10.5 dB",
    )

    /**
     * Whose mode commands the gimbal obeys; new in payload software v307.54, which dropped
     * GB_MODE (the mode is on the gimbal rail either way).
     */
    const val CONTROL_FLAGS = "GB_FW_FLAG"

    val image = listOf(
        CameraSettingSection("zoom", "Zoom", listOf(
            CameraSetting.choice("C_V_ZM_MODE", "Zoom mode", 0 to "Combined · 300×", 2 to "Super resolution · 25×"),
            CameraSetting.steps("C_V_Z_SPD", "Zoom speed", 8) { "${it + 1}" },
            toggle("C_V_STZOOM", "Stable zoom", on = 1, off = 0),
        ), footer = "Zoom speed applies to the + and − buttons, a pinch and the gamepad."),
        CameraSettingSection("focus", "Focus", listOf(
            CameraSetting.choice("C_V_FM", "Focus mode", 1 to "Auto", 0 to "Manual", 2 to "One-push"),
            CameraSetting.steps("C_V_F_SPD", "Focus speed", 8) { "${it + 1}" },
            CameraSetting.choice("C_V_AF_SEN", "Autofocus sensitivity", 2 to "Normal", 3 to "Low")
                .onlyWhen("C_V_FM", 1),
        )),
        CameraSettingSection("exposure", "Exposure", listOf(
            CameraSetting.choice("C_V_AE", "Exposure mode",
                0 to "Auto", 10 to "Shutter priority", 11 to "Iris priority", 3 to "Manual"),
            CameraSetting.named("C_V_SP", "Shutter", 0, shutterSpeeds).onlyWhen("C_V_AE", 3, 10),
            CameraSetting("C_V_IrP", "Aperture", // widest first
                CameraSetting.Kind.Choice(apertures.mapIndexed { i, name -> CameraSetting.Option(5 + i, name) }.reversed()),
            ).onlyWhen("C_V_AE", 3, 11),
            CameraSetting.named("C_V_GAIN", "Gain", 1, gains).onlyWhen("C_V_AE", 3),
            CameraSetting.named("C_V_EXCOMP", "Exposure compensation", 0, compensations)
                .onlyWhen("C_V_AE", 0, 10, 11),
            CameraSetting.named("C_V_GAINLIMIT", "Gain limit", 4, gainLimits).onlyWhen("C_V_AE", 0, 10, 11),
            toggle("C_V_HS", "High sensitivity"),
        ), footer = "Shutter, aperture and gain show in the modes that use them."),
        CameraSettingSection("image", "Image", listOf(
            toggle("C_V_DEFOG", "Defog"),
            CameraSetting.steps("C_V_DEFOG_LV", "Defog level", 4) { "${it + 1}" },
            CameraSetting.choice("C_V_EIS", "Stabilization (EIS)", 2 to "On", 3 to "Off", 0 to "Hold"),
            CameraSetting.choice("C_V_EIS_LV", "Stabilization level", 2 to "Super", 3 to "Super+"),
            CameraSetting.choice("C_V_NSREDUCT", "Noise reduction",
                0 to "Off", 1 to "1", 2 to "2", 3 to "3", 4 to "4", 5 to "5"),
            toggle("C_V_FLREDUCT", "Flicker reduction"),
            toggle("C_V_FLIP", "Flip image"),
        )),
        CameraSettingSection("enhance", "Visibility", listOf(
            toggle("C_V_VE", "Visibility enhancer", on = 6, off = 3),
            CameraSetting.range("C_V_VE_BR", "Enhancer brightness", 0..6).onlyWhen("C_V_VE", 6),
            CameraSetting.choice("C_V_VE_COMP", "Enhancer compensation",
                0 to "Very dark", 1 to "Dark", 2 to "Standard", 3 to "Bright").onlyWhen("C_V_VE", 6),
            CameraSetting.choice("C_V_VE_COMP_LV", "Compensation level", 0 to "Low", 1 to "Mid", 2 to "High")
                .onlyWhen("C_V_VE", 6),
            CameraSetting.choice("ADV_EO_IMG_ENH", "Payload enhancement",
                0 to "Off", 1 to "CV", 2 to "SR", 3 to "CV + SR"),
            toggle("ADV_EO_EIS", "Payload stabilization", on = 1, off = 0),
            toggle("ADV_DRIFT_COMP", "Drift compensation", on = 1, off = 0).onlyWhen("ADV_EO_EIS", 1),
        ), footer = "The enhancer is the EO camera's own; the payload settings are its \"Advanced\" ones. Try them on the ground first: their effect on the video's delay has not been measured."),
        CameraSettingSection("night", "Day / night", listOf(
            CameraSetting.choice("C_V_ICR", "IR-cut filter", 2 to "Auto", 3 to "Manual"),
            CameraSetting.choice("C_V_ICR_MAN", "IR-cut (manual)", 3 to "Day", 2 to "Night",
                note = "Only with the IR-cut filter on manual."),
            CameraSetting.range("C_V_ICR_THR", "IR-cut threshold", 0..255).onlyWhen("C_V_ICR", 2),
        )),
        CameraSettingSection("fans", "Fans", listOf(
            CameraSetting.choice("C_F_DEFOG", "Lens defog", 0 to "Auto", 2 to "On", 1 to "Off"),
            CameraSetting.range("C_F_DEFOG_THR", "Lens defog threshold", 10..90).onlyWhen("C_F_DEFOG", 0),
            CameraSetting.choice("C_F_HSINK", "Heatsink",
                0 to "Auto", 2 to "25 %", 3 to "50 %", 4 to "75 %", 5 to "Full", 1 to "Off"),
            CameraSetting.range("C_F_HSINK_THR", "Heatsink threshold", 10..90).onlyWhen("C_F_HSINK", 0),
        ), footer = "On Auto each fan follows its threshold. Leave the heatsink on Auto unless Gremsy says otherwise."),
        CameraSettingSection("lrf", "Laser range finder", listOf(
            CameraSetting.choice(LRF_MODE, "Measurements per second", 0 to "1 Hz", 1 to "4 Hz", 2 to "10 Hz", LRF_OFF to "Off"),
        ), footer = "Shown as asked at once, then read back from the payload: through Herelink its answer often does not come although the setting applies."),
        CameraSettingSection("osd", "Overlay", listOf(
            CameraSetting.choice("OSD_MODE", "Payload OSD in the video", 0 to "Off", 2 to "Status", 1 to "Debug"),
        ), footer = "The text the payload draws into the picture itself (and into recordings)."),
        CameraSettingSection("storage", "Storage", listOf(
            CameraSetting.choice("STORAGE_TYPE", "Photos and videos go to", 0 to "Internal storage", 1 to "SD card"),
        )),
    )

    val thermalImage = listOf(
        CameraSettingSection("irImage", "Thermal image", listOf(
            CameraSetting.choice("C_T_IMG_MODE", "Image mode", 0 to "Soft", 1 to "Standard", 2 to "Enhanced"),
            CameraSetting.choice("C_T_IMG_TONE", "Tone", 0 to "Warm", 1 to "Cool"),
            CameraSetting.choice("C_T_DIMMING_MODE", "Dimming", 0 to "Mode 0", 1 to "Mode 1", 2 to "Mode 2"),
            CameraSetting.choice("C_T_OBSER_MODE", "Observation mode", 0 to "Observation", 1 to "Temperature"),
            toggle("C_T_STRIATION", "Anti-striation", on = 1, off = 0),
            toggle("ADV_IR_IMG_ENH", "Payload enhancement", on = 1, off = 0),
            toggle("ADV_IR_EIS", "Payload stabilization", on = 1, off = 0),
        )),
        CameraSettingSection("irSpot", "Spot meter", listOf(
            toggle("C_T_SPOT_M", "Spot meter", on = 1, off = 0),
            CameraSetting.choice("C_T_SPOT_U", "Units", 0 to "°C", 1 to "°F", 2 to "K").onlyWhen("C_T_SPOT_M", 1),
            CameraSetting.range("C_T_SPOT_S", "Size", 16..128, step = 4).onlyWhen("C_T_SPOT_M", 1),
        )),
    )

    /** Lazy: the palettes' names come from the native core. */
    val infrared by lazy { listOf(
        CameraSettingSection("ir", "Thermal", listOf(
            CameraSetting.steps("C_T_PALETTE", "Palette", IRPalette.COUNT) { IRPalette.name(it) },
            CameraSetting.steps("C_T_ZOOM", "Digital zoom", 8) { "${it + 1}×" },
        ), footer = "Also on the thermal bar under the video while the view is IR or IR + EO."),
    ) + thermalImage }

    val gimbal = listOf(
        CameraSettingSection("gimbal", "Gimbal", listOf(
            CameraSetting.choice("GB_MODE", "Mode", 1 to "Lock", 2 to "Follow", 3 to "Mapping", 0 to "Off")
                .copy(replacedBy = CONTROL_FLAGS),
            CameraSetting.choice(CONTROL_FLAGS, "Mode commands from",
                0 to "Autopilot", 1 to "Onboard computer", 2 to "SBUS",
                note = "Lock and follow sent straight to the payload (Payload IP, without the autopilot's gimbal manager) need Onboard computer; through the autopilot either works. Mapping does not get through the autopilot."),
            CameraSetting.choice("RC_MODE", "RC input", 0 to "Gremsy", 1 to "Standard",
                note = "How the pilot's RC drives the gimbal."),
            toggle("GB_P_PANDRIFT", "Reduce yaw drift", on = 1, off = 0),
        )),
        CameraSettingSection("gimbalSpeed", "Gimbal speed limits", listOf(
            CameraSetting.range("GB_SPD_Y", "Pan limit", 1..180, unit = "°/s"),
            CameraSetting.range("GB_SPD_P", "Tilt limit", 1..180, unit = "°/s"),
        ), footer = "The payload never turns the gimbal faster than this, whatever the sticks ask. A limit under the Pan or Tilt speed below cuts it short."),
    )

    /**
     * The range finder's rate. Sent with imago_lrf_set_mode, not as a plain setting; read like
     * the others.
     */
    const val LRF_MODE = "LRF_MODE"
    /** LRF_MODE's value for the range finder switched off. */
    const val LRF_OFF = 3

    /** Stream bitrates offered, bit/s (the payload takes 0.512 to 16 Mb/s). */
    val bitrates = listOf(1, 2, 3, 4, 6, 8).map { it * 1_000_000 }
}

/** The cameras of the Orus L's own stream, one encoder each, numbered as Gremsy's examples do. */
enum class StreamCamera(val raw: Int, val title: String) {
    EO(Imago.STREAM_CAMERA_EO, "EO"),
    IR(Imago.STREAM_CAMERA_IR, "IR"),
}

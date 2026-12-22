package aero.imago.payloadcontrol.ui

import aero.imago.payloadcontrol.app.AppModel
import aero.imago.payloadcontrol.core.CameraSetting
import aero.imago.payloadcontrol.core.CameraSettingSection
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlin.math.roundToInt

// The payload's own settings on the settings screen (iOS: UI/PayloadSettingRows.swift).

/** Above a page's settings when the payload answered none of its reads, instead of endless spinners. */
fun LazyListScope.payloadSettingsNotice(model: AppModel, readAgain: () -> Unit) {
    if (!model.settingsSilent) return
    formSection("settingsSilent") {
        FormRow {
            Text("The payload does not answer when its settings are read, so their current values are unknown. " +
                     "Changing one may still work. Through a forwarded link the answers may not arrive: " +
                     "a Payload IP connection shows them.",
                 style = AppFont.body(14, 500, Theme.textSecondary))
        }
        RowDivider()
        FormRow(Modifier.clickable(role = Role.Button, onClick = readAgain)) {
            Text("Read again", style = AppFont.body(15, 600, Theme.magenta))
        }
    }
}

/** One group of payload settings: those that apply now, without the ones this payload lacks. */
fun LazyListScope.payloadSection(model: AppModel, section: CameraSettingSection) {
    if (section.settings.none { model.shows(it) }) return
    formSection(section.id, section.title, section.footer) {
        section.settings.filter { model.shows(it) }.forEachIndexed { index, setting ->
            key(setting.id) {
                if (index > 0) RowDivider()
                PayloadSettingRow(setting, model.cameraValues[setting.id])
            }
        }
    }
}

/** A setting as a switch, a menu or a slider. Until the payload answers, it shows a dash. */
@Composable
private fun PayloadSettingRow(setting: CameraSetting, value: Int?) {
    val model = LocalModel.current
    val state: @Composable () -> Unit = {
        if (value == null) {
            if (setting.id in model.unansweredSettings) TitleNote("No answer") else TitleSpinner()
        }
    }
    when (val kind = setting.kind) {
        is CameraSetting.Kind.Toggle ->
            if (value == null && setting.id in model.unansweredSettings) {
                // Unknown: a switch would show Off and could only send On.
                ChoiceRow(setting.title, null, setting.options.map { it.value to it.label }, setting.note, state) {
                    model.set(setting, it)
                }
            } else SwitchRow(setting.title, value == kind.on, setting.note, titleExtra = state) {
                model.set(setting, if (it) kind.on else kind.off)
            }
        is CameraSetting.Kind.Choice -> {
            val named = kind.options.map { it.value to it.label }
            // One the payload holds and we have no name for shows as its number.
            val unnamed = value?.takeIf { v -> named.none { it.first == v } }?.let { it to setting.label(it) }
            ChoiceRow(setting.title, value, listOfNotNull(unnamed) + named, setting.note, state) {
                model.set(setting, it)
            }
        }
        is CameraSetting.Kind.Range -> PayloadSettingSlider(setting, kind, value, state)
    }
}

/** Follows the finger on screen and writes to the payload once, when let go. */
@Composable
private fun PayloadSettingSlider(setting: CameraSetting, kind: CameraSetting.Kind.Range, value: Int?,
                                 state: @Composable () -> Unit) {
    val model = LocalModel.current
    var draft by remember { mutableStateOf<Int?>(null) }
    var sliding by remember { mutableStateOf(false) }
    LaunchedEffect(value) { if (!sliding) draft = null }
    LaunchedEffect(sliding, draft) { // both: a tap moves and lets go in one frame
        // Once let go, a refused or unanswered change goes back to what the payload holds.
        if (!sliding && draft != null) {
            delay(4000)
            draft = null
        }
    }
    val shown = draft ?: value
    val limits = kind.limits
    SliderRow(
        setting.title,
        shown?.let { if (kind.unit.isEmpty()) "$it" else "$it ${kind.unit}" } ?: "—",
        (shown ?: limits.first).coerceIn(limits).toFloat(),
        limits.first.toFloat()..limits.last.toFloat(), kind.step.toFloat(),
        note = setting.note, titleExtra = state,
        onChangeFinished = {
            sliding = false
            draft?.let { model.set(setting, it) }
        },
    ) {
        sliding = true
        draft = it.roundToInt()
    }
}

/**
 * The payload's own "slower as the zoom grows", from its web page. While on, the app's zoom
 * compensation stands aside (AppModel.joystickZoom), so the two never add up.
 */
fun LazyListScope.autoSpeedSection() {
    formSection("autoSpeed", "Auto Speed (payload web settings)") {
        val model = LocalModel.current
        val known = model.gimbal.autoSpeed != null
        val asked = model.autoSpeedAsked
        SwitchRow(
            "Auto Speed", asked ?: model.gimbal.autoSpeed ?: false,
            note = if (known) "The payload slows the gimbal down as you zoom in, for every app and stick that moves it. While it is on, this app's Zoom compensation is off, so the two do not add up."
                   else "Read from the payload's web page every 30 s: it needs the payload IP in the connection profile.",
            enabled = known && asked == null,
            titleExtra = { if (asked != null) TitleSpinner() else if (!known) TitleNote("Not read") },
        ) { model.setAutoSpeed(it) }
    }
}

@Composable
private fun TitleNote(text: String) {
    Text(text, style = AppFont.body(12, 500, Theme.textTertiary), modifier = Modifier.padding(start = 8.dp))
}

@Composable
private fun TitleSpinner() {
    CircularProgressIndicator(
        color = Theme.textSecondary, strokeWidth = 1.5.dp,
        modifier = Modifier.padding(start = 8.dp).size(12.dp).semantics { contentDescription = "Reading from the payload" },
    )
}

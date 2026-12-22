package aero.imago.payloadcontrol

import aero.imago.payloadcontrol.core.CameraSettingsCatalog
import aero.imago.payloadcontrol.core.SettingReads
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** Which payload settings a page shows, from what the payload answered (iOS: CameraSettingsTests). */
class CameraSettingsTest {
    // Without the palettes, whose names need the native core.
    private val settings = with(CameraSettingsCatalog) { image + thermalImage + gimbal }.flatMap { it.settings }

    private fun setting(id: String) = settings.first { it.id == id }

    @Test
    fun exposureShowsOnlyWhatTheModeUses() {
        val used = mapOf(
            0 to setOf("C_V_EXCOMP", "C_V_GAINLIMIT"),
            10 to setOf("C_V_SP", "C_V_EXCOMP", "C_V_GAINLIMIT"),
            11 to setOf("C_V_IrP", "C_V_EXCOMP", "C_V_GAINLIMIT"),
            3 to setOf("C_V_SP", "C_V_IrP", "C_V_GAIN"),
        )
        val all = setOf("C_V_SP", "C_V_IrP", "C_V_GAIN", "C_V_EXCOMP", "C_V_GAINLIMIT")
        for ((mode, expected) in used) {
            assertEquals("mode $mode", expected, all.filter { setting(it).applies(mapOf("C_V_AE" to mode)) }.toSet())
        }
    }

    @Test
    fun anUnreadConditionHidesNothing() {
        for (setting in settings) assertTrue(setting.id, setting.applies(emptyMap()))
    }

    @Test
    fun theGimbalModeGivesWayToTheControlFlags() {
        assertTrue(setting("GB_MODE").applies(mapOf("GB_MODE" to 1)))
        assertFalse(setting("GB_MODE").applies(mapOf(CameraSettingsCatalog.CONTROL_FLAGS to 0)))
    }

    @Test
    fun namesMatchTheCamerasDefinition() {
        // Values read from the camera's own definition on 2026-12-22.
        assertEquals("1/250", setting("C_V_SP").label(11))
        assertEquals("1/10000", setting("C_V_SP").label(21))
        assertEquals("F1.6", setting("C_V_IrP").label(16))
        assertEquals("F14", setting("C_V_IrP").label(5))
        assertEquals("42.9 dB", setting("C_V_GAIN").label(13))
        assertEquals("50.0 / 70 dB", setting("C_V_GAINLIMIT").label(15))
        assertEquals("0 dB", setting("C_V_EXCOMP").label(8))
        assertEquals("+10.5 dB", setting("C_V_EXCOMP").label(15))
    }

    @Test
    fun everySettingIsListedOnceWithDistinctValues() {
        assertEquals(settings.size, settings.map { it.id }.toSet().size)
        for (setting in settings) {
            assertEquals(setting.id, setting.options.size, setting.options.map { it.value }.toSet().size)
        }
    }

    @Test
    fun readsAskAgainOnlyForWhatStaysSilent() {
        val reads = SettingReads()
        val ids = listOf("A", "B", "C")
        reads.start()
        assertTrue(reads.silent(ids))
        reads.arrived("A")
        assertEquals(listOf("B", "C"), reads.missing(ids))
        assertFalse(reads.silent(ids))
    }

    @Test
    fun anAcknowledgementIsNotAnAnswerToARead() {
        val reads = SettingReads()
        reads.start()
        reads.wrote("A")
        reads.arrived("A")
        assertTrue(reads.silent(listOf("A", "B")))
        assertEquals(listOf("B"), reads.missing(listOf("A", "B")))
        reads.start()
        assertEquals(listOf("A", "B"), reads.missing(listOf("A", "B")))
    }
}

package aero.imago.payloadcontrol

import aero.imago.payloadcontrol.control.GimbalInputShaper
import aero.imago.payloadcontrol.core.AppJson
import aero.imago.payloadcontrol.core.ConnectionProfile
import aero.imago.payloadcontrol.core.ConnectionProfile.GimbalProtocol
import aero.imago.payloadcontrol.core.ProfileStore
import android.content.SharedPreferences
import org.junit.Assert.assertEquals
import org.junit.Assert.assertSame
import org.junit.Test

/** The one-time moves to the defaults of 2026-11-30: the gimbal manager and a 0.2 curve. */
class GimbalManagerDefaultTest {
    @Test
    fun newAndBuiltInProfilesUseTheManagerButTheSimulator() {
        assertEquals(GimbalProtocol.MANAGER, ConnectionProfile().gimbalProtocol)
        assertEquals(GimbalProtocol.MANAGER, ConnectionProfile.herelink.gimbalProtocol)
        assertEquals(GimbalProtocol.MANAGER, ConnectionProfile.direct.gimbalProtocol)
        // orus-sim has a gimbal manager only with --autopilot.
        assertEquals(GimbalProtocol.ATTITUDE, ConnectionProfile.simulator.gimbalProtocol)
        assertEquals(false, ConnectionProfile().viewOnly)
    }

    @Test
    fun directMovesToTheManagerExceptOnASimulator() {
        val moved = ConnectionProfile.movedToGimbalManager(listOf(
            ConnectionProfile(id = "a", payloadIP = "192.168.144.240", gimbalProtocol = GimbalProtocol.ATTITUDE),
            ConnectionProfile(id = "b", payloadIP = "192.168.55.1", gimbalProtocol = GimbalProtocol.MOUNT_CONTROL),
            ConnectionProfile(id = "c", payloadIP = "127.0.0.1", gimbalProtocol = GimbalProtocol.ATTITUDE),
            ConnectionProfile(id = "d", payloadIP = "10.0.2.2", gimbalProtocol = GimbalProtocol.ATTITUDE),
        ))
        assertEquals(listOf(GimbalProtocol.MANAGER, GimbalProtocol.MOUNT_CONTROL, GimbalProtocol.ATTITUDE,
                            GimbalProtocol.ATTITUDE),
                     moved.map { it.gimbalProtocol })
    }

    @Test
    fun storeMovesSavedProfilesOnceAndSavesThem() {
        val prefs = FakePreferences()
        prefs.edit().putString("connectionProfiles.v1", AppJson.encodeToString(listOf(
            ConnectionProfile(id = "a", payloadIP = "192.168.144.240", gimbalProtocol = GimbalProtocol.ATTITUDE),
        ))).apply()
        val store = ProfileStore(prefs)
        assertEquals(GimbalProtocol.MANAGER, store.load().single().gimbalProtocol)
        // Saved: a later load reads it so, and direct chosen afterwards stays.
        assertEquals(GimbalProtocol.MANAGER, store.load().single().gimbalProtocol)
        store.save(listOf(store.load().single().copy(gimbalProtocol = GimbalProtocol.ATTITUDE)))
        assertEquals(GimbalProtocol.ATTITUDE, store.load().single().gimbalProtocol)
    }

    @Test
    fun directChosenOnTheFirstDayStays() {
        val prefs = FakePreferences()
        val store = ProfileStore(prefs)
        store.load() // first launch: nothing saved, the built-in profiles
        store.save(listOf(ConnectionProfile(id = "a", payloadIP = "192.168.144.240",
                                            gimbalProtocol = GimbalProtocol.ATTITUDE)))
        assertEquals(GimbalProtocol.ATTITUDE, store.load().single().gimbalProtocol)
    }

    @Test
    fun aProfileSavedWithoutTheFieldGetsTheManager() {
        val json = """[{"id":"a","name":"Old","payloadIP":"10.0.0.1"}]"""
        assertEquals(GimbalProtocol.MANAGER, AppJson.decodeFromString<List<ConnectionProfile>>(json).single().gimbalProtocol)
    }
}

class CurveDefaultTest {
    @Test
    fun theDefaultCurveIsMostlyLinear() {
        assertEquals(0.2f, GimbalInputShaper().expo)
    }

    @Test
    fun onlyTheOldDefaultCurveMoves() {
        val old = GimbalInputShaper(maxYawDps = 40f, expo = 0.55f)
        assertEquals(GimbalInputShaper(maxYawDps = 40f, expo = 0.2f), GimbalInputShaper.withNewDefaultCurve(old))
        assertEquals(0.2f, GimbalInputShaper.withNewDefaultCurve(old.copy(expo = 0.5505f)).expo)
        val chosen = old.copy(expo = 0.6f)
        assertSame(chosen, GimbalInputShaper.withNewDefaultCurve(chosen))
    }

    @Test
    fun loadMovesTheOldCurveOnce() {
        val prefs = FakePreferences()
        GimbalInputShaper(maxYawDps = 40f, expo = 0.55f).save(prefs)
        val loaded = GimbalInputShaper.load(prefs)
        assertEquals(0.2f, loaded.expo)
        assertEquals(40f, loaded.maxYawDps)
        // 0.55 chosen again afterwards stays.
        loaded.copy(expo = 0.55f).save(prefs)
        assertEquals(0.55f, GimbalInputShaper.load(prefs).expo)
    }

    @Test
    fun aCurveChosenOnTheFirstDayStays() {
        val prefs = FakePreferences()
        GimbalInputShaper.load(prefs) // first launch: nothing saved
        GimbalInputShaper(expo = 0.55f).save(prefs)
        assertEquals(0.55f, GimbalInputShaper.load(prefs).expo)
    }

    @Test
    fun nothingStoredGivesTheDefaults() {
        assertEquals(GimbalInputShaper(), GimbalInputShaper.load(FakePreferences()))
    }
}

/** SharedPreferences in memory, enough for the stores. */
private class FakePreferences : SharedPreferences {
    private val values = mutableMapOf<String, Any?>()

    override fun getAll(): Map<String, *> = values.toMap()
    override fun getString(key: String, defValue: String?) = values[key] as String? ?: defValue
    override fun getStringSet(key: String, defValues: Set<String>?): Set<String>? =
        @Suppress("UNCHECKED_CAST") (values[key] as Set<String>?) ?: defValues
    override fun getInt(key: String, defValue: Int) = values[key] as Int? ?: defValue
    override fun getLong(key: String, defValue: Long) = values[key] as Long? ?: defValue
    override fun getFloat(key: String, defValue: Float) = values[key] as Float? ?: defValue
    override fun getBoolean(key: String, defValue: Boolean) = values[key] as Boolean? ?: defValue
    override fun contains(key: String) = key in values
    override fun registerOnSharedPreferenceChangeListener(l: SharedPreferences.OnSharedPreferenceChangeListener) = Unit
    override fun unregisterOnSharedPreferenceChangeListener(l: SharedPreferences.OnSharedPreferenceChangeListener) = Unit

    override fun edit(): SharedPreferences.Editor = object : SharedPreferences.Editor {
        private val pending = mutableMapOf<String, Any?>()
        private val removed = mutableSetOf<String>()
        private var clear = false

        override fun putString(key: String, value: String?) = put(key, value)
        override fun putStringSet(key: String, values: Set<String>?) = put(key, values)
        override fun putInt(key: String, value: Int) = put(key, value)
        override fun putLong(key: String, value: Long) = put(key, value)
        override fun putFloat(key: String, value: Float) = put(key, value)
        override fun putBoolean(key: String, value: Boolean) = put(key, value)
        override fun remove(key: String): SharedPreferences.Editor {
            removed += key
            return this
        }
        override fun clear(): SharedPreferences.Editor {
            clear = true
            return this
        }
        private fun put(key: String, value: Any?): SharedPreferences.Editor {
            pending[key] = value
            return this
        }
        override fun commit(): Boolean {
            if (clear) values.clear()
            values -= removed
            values += pending
            return true
        }
        override fun apply() {
            commit()
        }
    }
}

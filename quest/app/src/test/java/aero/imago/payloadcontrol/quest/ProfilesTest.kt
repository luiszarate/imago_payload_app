package aero.imago.payloadcontrol.quest

import kotlinx.serialization.encodeToString
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.file.Files

class ProfilesTest {
    @Test
    fun defaultsAreValidAndRoundTrip() {
        Profiles.defaults.forEach { assertNull(it.name, it.validationError) }
        val text = Profiles.json.encodeToString(ProfilesFile(Profiles.defaults, ProfilesFile.CURRENT))
        assertEquals(Profiles.defaults, Profiles.parse(text))
    }

    @Test
    fun invalidProfilesAreDropped() {
        val parsed = Profiles.parse(
            """{"profiles":[
                {"name":"bad ip","mavlinkMode":"direct","payloadIP":"300.1.1.1"},
                {"name":"listen without video","mavlinkMode":"listen"},
                {"name":"ok","mavlinkMode":"listen","videoURL":"rtsp://192.168.43.1:8554/fpv_stream","unknownField":1}
            ]}""",
        )
        assertEquals(listOf("ok"), parsed.map { it.name })
        assertTrue(parsed[0].isListen)
    }

    @Test
    fun filesFromBeforeTheAngleDefaultMoveToAngles() {
        val old = """{"profiles":[{"name":"a","payloadIP":"10.0.0.1","headTracking":{"mode":"rate","gainDpsPerDeg":3.0}}]}"""
        val migrated = Profiles.parse(old).single()
        assertEquals("angle", migrated.headTracking.mode)
        assertEquals(0f, migrated.headTracking.gainDpsPerDeg, 0f)
        // A current file keeps what the operator chose.
        val current = """{"version":2,"profiles":[{"name":"a","payloadIP":"10.0.0.1","headTracking":{"mode":"rate","gainDpsPerDeg":0.8}}]}"""
        assertEquals("rate", Profiles.parse(current).single().headTracking.mode)
    }

    @Test
    fun gimbalCommandsGoThroughTheManagerByDefault() {
        assertEquals("manager", ConnectionProfile(payloadIP = "10.0.0.1").gimbalProtocol)
        val parsed = Profiles.parse("""{"version":3,"profiles":[{"name":"a","payloadIP":"10.0.0.1"}]}""").single()
        assertEquals("manager", parsed.gimbalProtocol)
        assertEquals(0.2f, parsed.controls.expo, 0f)
        assertEquals(false, parsed.viewOnly)
        // The built-in simulator has no gimbal manager (orus-sim without --autopilot).
        assertEquals("attitude", Profiles.defaults.single { it.name.startsWith("orus-sim") }.gimbalProtocol)
    }

    @Test
    fun filesFromBeforeTheManagerDefaultMoveOnce() {
        val old = """{"version":2,"profiles":[
            {"name":"field","payloadIP":"192.168.144.240","gimbalProtocol":"attitude","controls":{"expo":0.55}},
            {"name":"sim here","payloadIP":"127.0.0.1","gimbalProtocol":"attitude","controls":{"expo":0.5505}},
            {"name":"mount","payloadIP":"10.0.0.2","gimbalProtocol":"mountControl","controls":{"expo":0.7}}
        ]}"""
        val migrated = Profiles.parse(old)
        assertEquals(listOf("manager", "attitude", "mountControl"), migrated.map { it.gimbalProtocol })
        assertEquals(listOf(0.2f, 0.2f, 0.7f), migrated.map { it.controls.expo })
        // A current file keeps what the operator chose afterwards.
        val current = """{"version":3,"profiles":[{"name":"a","payloadIP":"10.0.0.1","gimbalProtocol":"attitude","controls":{"expo":0.55}}]}"""
        val kept = Profiles.parse(current).single()
        assertEquals("attitude", kept.gimbalProtocol)
        assertEquals(0.55f, kept.controls.expo, 0f)
    }

    @Test
    fun loadingAnOldFileWritesItBackOnceSoALaterChoiceStays() {
        val dir = Files.createTempDirectory("profiles").toFile()
        try {
            File(dir, Profiles.FILE_NAME).writeText(
                """{"version":2,"profiles":[{"name":"a","payloadIP":"10.0.0.1","gimbalProtocol":"attitude"},
                   {"name":"bad","payloadIP":"300.0.0.1"}]}""",
            )
            assertEquals("manager", Profiles.load(dir).single().gimbalProtocol)
            val written = Profiles.json.decodeFromString<ProfilesFile>(File(dir, Profiles.FILE_NAME).readText())
            assertEquals(ProfilesFile.CURRENT, written.version)
            assertEquals(2, written.profiles.size) // the invalid profile is kept in the file
            // Set back to direct on the panel: loading again leaves it.
            Profiles.save(dir, listOf(written.profiles[0].copy(gimbalProtocol = "attitude")))
            assertEquals("attitude", Profiles.load(dir).single().gimbalProtocol)
        } finally {
            dir.deleteRecursively()
        }
    }

    @Test
    fun viewOnlyRoundTrips() {
        val p = ConnectionProfile(payloadIP = "10.0.0.1", viewOnly = true)
        val text = Profiles.json.encodeToString(ProfilesFile(listOf(p), ProfilesFile.CURRENT))
        assertEquals(true, Profiles.parse(text).single().viewOnly)
        assertEquals(true, ProfileArgs(p).viewOnly) // what JNI reads
    }

    @Test
    fun rawValuesMatchTheCoreEnums() {
        val p = ConnectionProfile(payloadIP = "10.0.0.1", videoTransport = "tcp", gimbalProtocol = "manager",
            headTracking = HeadTrackingSettings(mode = "angle"))
        assertEquals(2, p.transportRaw)
        assertEquals(2, p.gimbalProtocolRaw)
        assertEquals(2, p.headTracking.modeRaw)
        assertEquals(2, ConnectionProfile(payloadIP = "10.0.0.1").headTracking.modeRaw) // angles by default
        assertEquals(1, HeadTrackingSettings(mode = "rate").modeRaw)
        assertNotNull(ConnectionProfile(payloadIP = "10.0.0.1", videoURL = "http://x").validationError)
    }
}

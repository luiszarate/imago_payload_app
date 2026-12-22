import XCTest

/// Which payload settings a page shows, from what the payload answered.
final class CameraSettingsTests: XCTestCase {
    private var settings: [CameraSetting] { CameraSettingsCatalog.all.flatMap(\.settings) }

    private func setting(_ id: String) throws -> CameraSetting {
        try XCTUnwrap(settings.first { $0.id == id }, id)
    }

    func testExposureShowsOnlyWhatTheModeUses() throws {
        let used: [UInt32: Set<String>] = [
            0: ["C_V_EXCOMP", "C_V_GAINLIMIT"],
            10: ["C_V_SP", "C_V_EXCOMP", "C_V_GAINLIMIT"],
            11: ["C_V_IrP", "C_V_EXCOMP", "C_V_GAINLIMIT"],
            3: ["C_V_SP", "C_V_IrP", "C_V_GAIN"],
        ]
        let all: Set<String> = ["C_V_SP", "C_V_IrP", "C_V_GAIN", "C_V_EXCOMP", "C_V_GAINLIMIT"]
        for (mode, expected) in used {
            let shown = try all.filter { try setting($0).applies(given: ["C_V_AE": mode]) }
            XCTAssertEqual(shown, expected, "mode \(mode)")
        }
    }

    func testAnUnreadConditionHidesNothing() {
        for setting in settings {
            XCTAssertTrue(setting.applies(given: [:]), setting.id)
        }
    }

    func testTheGimbalModeGivesWayToTheControlFlags() throws {
        XCTAssertTrue(try setting("GB_MODE").applies(given: ["GB_MODE": 1]))
        XCTAssertFalse(try setting("GB_MODE").applies(given: [CameraSettingsCatalog.controlFlagsID: 0]))
    }

    func testNamesMatchTheCamerasDefinition() throws {
        // Values read from the camera's own definition on 2026-12-22.
        XCTAssertEqual(try setting("C_V_SP").label(for: 11), "1/250")
        XCTAssertEqual(try setting("C_V_SP").label(for: 21), "1/10000")
        XCTAssertEqual(try setting("C_V_IrP").label(for: 16), "F1.6")
        XCTAssertEqual(try setting("C_V_IrP").label(for: 5), "F14")
        XCTAssertEqual(try setting("C_V_GAIN").label(for: 13), "42.9 dB")
        XCTAssertEqual(try setting("C_V_GAINLIMIT").label(for: 15), "50.0 / 70 dB")
        XCTAssertEqual(try setting("C_V_EXCOMP").label(for: 8), "0 dB")
        XCTAssertEqual(try setting("C_V_EXCOMP").label(for: 15), "+10.5 dB")
    }

    func testEverySettingIsListedOnceWithDistinctValues() {
        XCTAssertEqual(Set(settings.map(\.id)).count, settings.count)
        for setting in settings {
            XCTAssertEqual(Set(setting.options.map(\.value)).count, setting.options.count, setting.id)
        }
    }
}

import Foundation

/// Turns a stick deflection into gimbal rates. Shared by the on-screen joystick and gamepads so
/// both feel the same. Every field is a user setting (Settings › Gimbal), saved across launches.
struct GimbalInputShaper: Codable, Equatable {
    /// Rate at full deflection with no zoom, degrees per second, for pan (yaw) and tilt (pitch).
    var maxYawDps: Float = 60
    var maxPitchDps: Float = 60
    /// Ignore deflections below this, so a resting thumb does not drift the gimbal.
    var deadzone: Float = 0.08
    /// 0 = linear, 1 = fully cubic. Higher values give finer control near the centre.
    /// 0.2: mostly linear, a little finer near the centre (operator, 2026-11-30; it was 0.55).
    var expo: Float = 0.2
    /// Rate of a D-pad or button: always fully "pressed", so it gets its own, usually lower, speed.
    var digitalYawDps: Float = 20
    var digitalPitchDps: Float = 20
    /// How much the rate shrinks as the camera zooms in: rate × zoom^-compensation. 0 keeps the
    /// same °/s at any zoom, 1 keeps the picture moving at the same pace on screen, 0.5 (√zoom)
    /// is in between. Operators found 0.5 too slow at full zoom to follow a target (2026-10-28).
    var zoomCompensation: Float = 0.5
    /// Fine aim: slow stick moves become angle setpoints in the core (imago_gimbal_set_fine_aim).
    /// The Orus L ignores rates under about 2 deg/s, which left a dead stretch of stick when
    /// zoomed in, and follows slow angles smoothly (ground tests 2026-11-09).
    var fineAim = true

    static let speedRange: ClosedRange<Float> = 2...120
    static let deadzoneRange: ClosedRange<Float> = 0...0.3
    static let zoomCompensationRange: ClosedRange<Float> = 0...1
    /// The slowest rate the Orus L obeys (2026-11-09); fine aim takes over under it.
    static let fineAimFloorDps: Float = 2
    /// What the core's fine aim gets: the floor, or 0 when off.
    var fineAimFloor: Float { fineAim ? Self.fineAimFloorDps : 0 }

    /// x: right positive, y: up positive, both in -1...1. zoom: current EO zoom (x).
    /// digital: the input is a D-pad or button (on or off) rather than a stick.
    func rates(x: Float, y: Float, zoom: Float, digitalX: Bool = false,
               digitalY: Bool = false) -> (pitch: Float, yaw: Float) {
        let zoomFactor = pow(max(1, zoom), -zoomCompensation)
        let yaw = digitalX ? sign(x) * digitalYawDps : shape(x) * maxYawDps
        let pitch = digitalY ? sign(y) * digitalPitchDps : shape(y) * maxPitchDps
        return (pitch: pitch * zoomFactor, yaw: yaw * zoomFactor)
    }

    func shape(_ value: Float) -> Float {
        let magnitude = min(abs(value), 1)
        guard magnitude > deadzone else { return 0 }
        let normalized = (magnitude - deadzone) / (1 - deadzone)
        let curved = (1 - expo) * normalized + expo * normalized * normalized * normalized
        return value < 0 ? -curved : curved
    }

    /// A digital input: -1, 0 or 1 (a half-pressed analog button counts once past half way).
    private func sign(_ value: Float) -> Float {
        abs(value) < 0.5 ? 0 : (value < 0 ? -1 : 1)
    }

    // MARK: Storage

    private static let key = "controls.gimbalShaper"
    /// Set once a stored curve still at the old default (0.55) moved to the new one.
    private static let curveDefaultKey = "controls.gimbalShaper.curveDefault"
    private static let oldDefaultExpo: Float = 0.55
    private static let legacyMaxRateKey = "controls.gimbalMaxRateDps"

    static func load(from defaults: UserDefaults = .standard) -> GimbalInputShaper {
        if let data = defaults.data(forKey: key),
           let shaper = try? JSONDecoder().decode(GimbalInputShaper.self, from: data) {
            guard !defaults.bool(forKey: curveDefaultKey) else { return shaper }
            // Saved when another setting changed, with the curve left at the old default.
            var moved = shaper
            if abs(moved.expo - oldDefaultExpo) < 0.001 {
                moved.expo = GimbalInputShaper().expo
                moved.save(to: defaults)
            }
            defaults.set(true, forKey: curveDefaultKey)
            return moved
        }
        // Nothing saved: the new default from the start, and a curve chosen later stays.
        defaults.set(true, forKey: curveDefaultKey)
        var shaper = GimbalInputShaper()
        if let legacy = defaults.object(forKey: legacyMaxRateKey) as? Float {
            shaper.maxYawDps = legacy // the single speed setting of the previous version
            shaper.maxPitchDps = legacy
        }
        return shaper
    }

    func save(to defaults: UserDefaults = .standard) {
        if let data = try? JSONEncoder().encode(self) {
            defaults.set(data, forKey: Self.key)
        }
    }
}

extension GimbalInputShaper {
    private enum CodingKeys: String, CodingKey {
        case maxYawDps, maxPitchDps, deadzone, expo, digitalYawDps, digitalPitchDps, zoomCompensation
        case fineAim
    }

    /// Missing fields keep their defaults, so settings saved by an older version still load.
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = GimbalInputShaper()
        self.init(
            maxYawDps: try c.decodeIfPresent(Float.self, forKey: .maxYawDps) ?? d.maxYawDps,
            maxPitchDps: try c.decodeIfPresent(Float.self, forKey: .maxPitchDps) ?? d.maxPitchDps,
            deadzone: try c.decodeIfPresent(Float.self, forKey: .deadzone) ?? d.deadzone,
            expo: try c.decodeIfPresent(Float.self, forKey: .expo) ?? d.expo,
            digitalYawDps: try c.decodeIfPresent(Float.self, forKey: .digitalYawDps) ?? d.digitalYawDps,
            digitalPitchDps: try c.decodeIfPresent(Float.self, forKey: .digitalPitchDps)
                ?? d.digitalPitchDps,
            zoomCompensation: try c.decodeIfPresent(Float.self, forKey: .zoomCompensation)
                ?? d.zoomCompensation,
            fineAim: try c.decodeIfPresent(Bool.self, forKey: .fineAim) ?? d.fineAim)
    }
}

/// Value written on one thread and read on another without a data race.
final class Locked<Value>: @unchecked Sendable {
    private var value: Value
    private let lock = NSLock()

    init(_ value: Value) { self.value = value }

    func get() -> Value {
        lock.lock()
        defer { lock.unlock() }
        return value
    }

    func set(_ newValue: Value) {
        lock.lock()
        value = newValue
        lock.unlock()
    }
}

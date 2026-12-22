import Observation
import ImagoCore
import SwiftUI
import UIKit

/// App state and actions. Lives on the main actor; anything latency-critical (gimbal rates from
/// the joystick or a gamepad) goes straight to the session, which sends it on the calling thread.
@MainActor
@Observable
final class AppModel {
    struct Toast: Identifiable, Equatable {
        enum Style { case info, error }
        /// Who the notice is for. The operator can turn off the last two in Settings → Display.
        enum Kind {
            /// The link, this app's commands, photos, recording, media: always shown.
            case status
            /// Someone else commands the camera (zoom moved, a ground station's command).
            case others
            /// How the video is carried and kept live, and the payload's own messages.
            case diagnostic
        }
        let id = UUID()
        let text: String
        let style: Style
        let kind: Kind
    }

    // MARK: Connection

    private(set) var profiles: [ConnectionProfile]
    private(set) var selectedProfileID: UUID?
    private(set) var isConnected = false
    private(set) var videoActive = false
    private(set) var videoMessage: String?
    private(set) var connectError: String?

    // MARK: Payload state (each part updated only when it changes)

    private(set) var link = LinkStatus()
    private(set) var gimbal = GimbalStatus()
    /// The zoom the joystick speed allows for. With the payload's Auto Speed on, the gimbal
    /// adjusts its own speed, so the app's zoom compensation steps aside (operator's request,
    /// 2026-11-09).
    var joystickZoom: Float { gimbal.autoSpeed == true ? 1 : max(1, camera.zoom) }
    private(set) var camera = CameraStatus()
    private(set) var tracking = TrackingStatus()
    private(set) var metrics = VideoMetrics()
    private(set) var info = PayloadInfo()
    /// IR camera state; written by `updateThermal` (AppModel+Thermal).
    var thermal = ThermalStatus()
    private(set) var videoSize = CGSize.zero
    /// Aircraft heading from North, when the gimbal or the autopilot reports it.
    private(set) var vehicleHeading: Float?
    /// The aircraft's altitude, speeds and battery, and where it is (the map), when its
    /// telemetry reaches the app.
    private(set) var aircraft = AircraftFigures()
    private(set) var aircraftPosition: AircraftPosition?
    /// The radio link's RSSI and SNR, from the Herelink.
    private(set) var radio = RadioStatus()
    /// How far behind live the picture is (a queue upstream), in 50 ms steps. 0 = live.
    private(set) var videoLagMs = 0
    /// The core is restarting the stream to catch up; the last picture stays on screen.
    private(set) var videoResyncing = false
    /// The video started at least once this connection: when it drops, the last picture stays
    /// with a badge instead of the connect panel.
    private(set) var videoHadPicture = false
    /// How long no new picture has reached the screen while the video runs, in 100 ms steps;
    /// 0 under a second.
    private(set) var videoFrozenMs = 0

    // MARK: UI state

    var showHUD = false
    /// Gimbal attitude instrument at the bottom of the video. Remembered across launches.
    var showAttitude: Bool {
        didSet { UserDefaults.standard.set(showAttitude, forKey: Self.showAttitudeKey) }
    }
    /// The picture fits right of the camera rail, so the rail never covers the payload's OSD.
    /// Remembered across launches.
    var videoClearOfCameraRail: Bool {
        didSet { UserDefaults.standard.set(videoClearOfCameraRail, forKey: Self.videoClearOfCameraRailKey) }
    }
    /// Notices at all: off hides every one, the badges over the picture stay. Remembered across
    /// launches.
    var noticesShown: Bool {
        didSet { UserDefaults.standard.set(noticesShown, forKey: Self.noticesShownKey) }
    }
    /// Notices when someone else commands the camera. Remembered across launches.
    var noticesOthers: Bool {
        didSet { UserDefaults.standard.set(noticesOthers, forKey: Self.noticesOthersKey) }
    }
    /// Notices about the video transport, catching up with live video, and the payload's own
    /// messages. Remembered across launches.
    var noticesDiagnostics: Bool {
        didSet { UserDefaults.standard.set(noticesDiagnostics, forKey: Self.noticesDiagnosticsKey) }
    }
    var showConnections = false
    var showSettings = false
    /// When on, a tap on the video re-points the gimbal (Eagle Eye) instead of tracking.
    var pointMode = false
    /// AI detection as last asked: the payload reports no state for it (DetectionWatch).
    private(set) var detectionEnabled = false
    @ObservationIgnored private var detectionWatch = DetectionWatch()
    /// Photo or video, as chosen on the camera rail. The payload confirms it in `camera.mode`.
    private(set) var captureMode: CameraMode = .photo
    private(set) var gamepadName: String?
    private(set) var toast: Toast?

    // MARK: Settings

    /// Camera and gimbal settings as the payload last reported them (param_id -> value).
    /// Filled when the settings screen asks; cleared on disconnect.
    var cameraValues: [String: UInt32] = [:]
    /// Settings asked for three times without an answer (Settings, loadSettings).
    var unansweredSettings: Set<String> = []
    /// The settings page's last read brought no answer at all.
    var settingsSilent = false
    @ObservationIgnored var settingReads = SettingReads()
    /// Auto Speed as just asked of the payload's web page, until it answers.
    var autoSpeedAsked: Bool?
    /// What this session asked of the payload's own stream, which reports nothing back.
    var streamRequests = StreamRequests()
    /// The range finder's rate is read back a moment after it is set (AppModel+Settings).
    @ObservationIgnored var rangeFinderReadBack: Task<Void, Never>?
    /// How sticks, the on-screen joystick, D-pads and buttons turn into gimbal rates.
    var gimbalTuning: GimbalInputShaper {
        didSet {
            gimbalTuning.save()
            gamepad.setShaper(gimbalTuning)
            session?.setFineAim(floorDps: gimbalTuning.fineAimFloor)
        }
    }
    /// Which controller inputs drive what.
    var gamepadMapping: GamepadMapping {
        didSet {
            gamepadMapping.save()
            gamepad.setMapping(gamepadMapping)
        }
    }
    /// The action or axis waiting for a controller input, while the user assigns one.
    var gamepadLearning: GamepadLearnTarget?

    // MARK: Diagnostics

    /// A .tlog of MAVLink is being written (AppModel+Diagnostics).
    var isRecordingLog = false
    /// Logs keep everything (link debugging) instead of the payload's side once a second.
    /// Remembered across launches; off by default, so everyday logs stay small.
    var detailedLog: Bool {
        didSet {
            UserDefaults.standard.set(detailedLog, forKey: Self.detailedLogKey)
            session?.setRecordingDetail(compact: !detailedLog)
        }
    }

    // MARK: Target

    /// Where the camera points, while the payload reports it.
    private(set) var target: TargetPosition?
    /// Points the operator marked (AppModel+Target), kept in Documents/marked-points.json.
    var markedPoints: [MarkedPoint] = [] {
        didSet { saveMarkedPoints() }
    }
    /// The last log written, to share.
    var lastLogURL: URL?
    /// Commands the payload acknowledged to someone else (autopilot, GCS) this session.
    var foreignCommandCount = 0
    private var panLimitWarned = false
    /// The radio level last warned about, so a warning is shown once per worsening.
    private var radioWarned = RadioStatus.Level.unknown
    @ObservationIgnored var lastForeignToast: Date?
    /// The gimbal manager was heard this connection and the first automatic take is settled.
    @ObservationIgnored var gimbalControlSettled = false
    /// The operator gave the gimbal manager back (rail button): no automatic take until they
    /// take it again.
    @ObservationIgnored var gimbalControlReleased = false
    @ObservationIgnored var lastGimbalTake: Date?
    /// The thermal bar asked the camera for its IR settings since the view became IR.
    @ObservationIgnored var thermalSettingsRead = false
    /// The isotherm as the payload's web settings page holds it; nil until read.
    var webIsotherm: WebIsotherm?
    /// A web settings request is on its way (Settings shows a spinner, buttons wait).
    var webBusy = false
    @ObservationIgnored var webRequests: [UInt32: WebRequest] = [:]
    /// The thermal bar's own read of that page failed (or there is no payload IP to read it
    /// from): ISO greys and its panel says why. Said once per connection.
    var webIsothermFailed = false
    @ObservationIgnored var webIsothermWarned = false
    @ObservationIgnored var nextWebIsothermRead: TimeInterval = 0

    // MARK: Media

    /// The Media screen is up, full screen over the video (AppModel+Media).
    var showMedia = false
    /// The payload's photos and videos for the running session, made when Media first opens.
    var media: MediaStore?

    // MARK: Plumbing

    let video = VideoPipeline()
    let gamepad = GamepadController()
    /// The map in the picture's corner, its tiles and Settings › Offline map.
    let offlineMap = OfflineMap()
    @ObservationIgnored private(set) var session: PayloadSession?
    /// The session as seen from the gamepad queue.
    private let sharedSession = Locked<PayloadSession?>(nil)
    @ObservationIgnored private var pollTimer: Timer?
    private let store = ProfileStore()
    @ObservationIgnored private var pendingLabels: [UInt32: String] = [:]
    @ObservationIgnored private var resumeOnForeground = false
    /// The screen (and on a Mac, the computer) stays awake while connected.
    @ObservationIgnored private let awake = SystemAwake()
    @ObservationIgnored private var toastTask: Task<Void, Never>?
    /// Incremented on every disconnect; events from an older session are ignored.
    @ObservationIgnored private var generation = 0
    /// Zoom direction currently commanded, so it can be stopped if the app loses focus.
    /// Observed so the zoom slider lets go of its target when a continuous zoom takes over.
    private(set) var zoomDirection: Int32 = 0
    @ObservationIgnored private var lastResync: Date?
    /// "Video over TCP" was said this connection: on a poor link the stream restarts often,
    /// over TCP each time.
    @ObservationIgnored private var tcpNoticeShown = false
    /// The decoder's picture count at the last poll, and when it last changed (system uptime).
    @ObservationIgnored private var lastRendered: UInt32 = 0
    @ObservationIgnored private var lastPictureAt: TimeInterval = 0
    /// The picture is flagged as frozen once nothing new has been shown for this long.
    private static let frozenAfter: TimeInterval = 1
    private static let showAttitudeKey = "ui.showAttitude"
    private static let videoClearOfCameraRailKey = "ui.videoClearOfCameraRail"
    private static let noticesShownKey = "ui.notices"
    private static let noticesOthersKey = "ui.noticesOthers"
    private static let noticesDiagnosticsKey = "ui.noticesDiagnostics"
    private static let detailedLogKey = "log.detailed"

    init() {
        showAttitude = UserDefaults.standard.object(forKey: Self.showAttitudeKey) as? Bool ?? true
        videoClearOfCameraRail = UserDefaults.standard.object(forKey: Self.videoClearOfCameraRailKey)
            as? Bool ?? true
        noticesShown = UserDefaults.standard.object(forKey: Self.noticesShownKey) as? Bool ?? true
        noticesOthers = UserDefaults.standard.object(forKey: Self.noticesOthersKey) as? Bool ?? true
        noticesDiagnostics = UserDefaults.standard.object(forKey: Self.noticesDiagnosticsKey) as? Bool ?? true
        detailedLog = UserDefaults.standard.bool(forKey: Self.detailedLogKey)
        markedPoints = Self.loadMarkedPoints()
        gimbalTuning = GimbalInputShaper.load()
        gamepadMapping = GamepadMapping.load()
        let store = ProfileStore()
        let loaded = store.load()
        profiles = loaded
        // Persist the built-in profiles once, so their IDs (and the selection) survive relaunch.
        store.save(loaded)
        selectedProfileID = store.selectedID.flatMap { id in loaded.first { $0.id == id }?.id }
            ?? loaded.first?.id

        video.onVideoSizeChange = { [weak self] size in
            MainActor.assumeIsolated { self?.videoSize = size }
        }
        let shared = sharedSession
        gamepad.onGimbalRate = { pitch, yaw in
            shared.get()?.setGimbalRate(pitch: pitch, yaw: yaw)
        }
        gamepad.onZoom = { [weak self] direction in
            // Sent from the gamepad queue, so it never waits for the main thread; the
            // bookkeeping (slider target, result label) follows on main like a button's.
            let id = shared.get()?.zoom(direction)
            DispatchQueue.main.async {
                MainActor.assumeIsolated { self?.noteZoom(direction, requestID: id) }
            }
        }
        gamepad.onAction = { [weak self] action in
            MainActor.assumeIsolated { self?.handleGamepadAction(action) }
        }
        gamepad.onLearned = { [weak self] target, learned in
            MainActor.assumeIsolated { self?.gamepadLearned(target, learned) }
        }
        gamepad.setMapping(gamepadMapping)
        gamepad.setShaper(gimbalTuning)
        gamepad.onConnectionChange = { [weak self] name in
            MainActor.assumeIsolated {
                self?.gamepadName = name
                if let name { self?.show("\(name) connected", .info) }
            }
        }
        gamepad.start()
    }

    var selectedProfile: ConnectionProfile? {
        profiles.first { $0.id == selectedProfileID }
    }

    /// The profile the running session was opened with (profiles can be edited meanwhile).
    var connectedProfile: ConnectionProfile? {
        isConnected ? session?.profile : nil
    }

    // MARK: Connect / disconnect

    func connect() {
        guard let profile = selectedProfile else {
            showConnections = true
            return
        }
        if let problem = profile.validationError {
            connectError = problem
            showConnections = true
            return
        }
        disconnect()
        connectError = nil
        let currentGeneration = generation
        // A view-only session's frames come from the core's view buffer shortly before their
        // turn (imago_config.video_buffer_ms), to be shown on time like smoothed ones.
        video.setSmoothing(min(max(profile.videoSmoothingMs, 0), 500) > 0 || profile.viewOnly)
        let created = PayloadSession(profile: profile, videoSink: video) { [weak self] event in
            MainActor.assumeIsolated {
                guard let self, self.generation == currentGeneration else { return }
                self.handle(event)
            }
        }
        guard let created else {
            connectError = "The payload address is not valid."
            return
        }
        video.setTimingReporter { [weak created] receive, decoded, presented in
            created?.reportFrameTimes(receive: receive, decoded: decoded, presented: presented)
        }
        guard created.start() else {
            video.setTimingReporter(nil)
            connectError = "Cannot open the MAVLink port. Another app may be using it."
            return
        }
        created.setRecordingDetail(compact: !detailedLog)
        created.setFineAim(floorDps: gimbalTuning.fineAimFloor)
        session = created
        sharedSession.set(created)
        isConnected = true
        videoHadPicture = false
        tcpNoticeShown = false
        videoMessage = profile.videoURL.isEmpty ? "Waiting for the payload's video address…" : "Connecting video…"
        startPolling()
        awake.hold(true)
    }

    func disconnect() {
        guard let current = session else { return }
        generation += 1
        current.setGimbalRate(pitch: 0, yaw: 0)
        if zoomDirection != 0 {
            current.zoom(0)
            zoomDirection = 0
        }
        sharedSession.set(nil)
        session = nil
        // Its downloads end with the session; a new session starts the video by itself.
        media?.end()
        media = nil
        video.setTimingReporter(nil)
        current.stop() // joins the core threads: no more frames after this
        stopPolling()
        video.reset()
        isConnected = false
        videoActive = false
        videoMessage = nil
        link = LinkStatus()
        gimbal = GimbalStatus()
        panLimitWarned = false
        camera = CameraStatus()
        thermal = ThermalStatus()
        thermalSettingsRead = false
        tracking = TrackingStatus()
        target = nil
        webIsotherm = nil
        webBusy = false
        webRequests = [:]
        webIsothermFailed = false
        webIsothermWarned = false
        nextWebIsothermRead = 0
        metrics = VideoMetrics()
        vehicleHeading = nil
        if let position = aircraftPosition {
            offlineMap.rememberPosition(lat: position.latitude, lon: position.longitude)
        }
        aircraft = AircraftFigures()
        aircraftPosition = nil
        radio = RadioStatus()
        radioWarned = .unknown
        videoLagMs = 0
        videoResyncing = false
        lastResync = nil
        videoHadPicture = false
        videoFrozenMs = 0
        tcpNoticeShown = false
        lastRendered = 0 // video.reset() zeroed the decoder's counters
        lastPictureAt = 0
        detectionEnabled = false
        detectionWatch.reset()
        cameraValues.removeAll()
        unansweredSettings.removeAll()
        settingsSilent = false
        autoSpeedAsked = nil
        streamRequests = StreamRequests()
        rangeFinderReadBack?.cancel()
        rangeFinderReadBack = nil
        gimbalControlSettled = false
        gimbalControlReleased = false
        lastGimbalTake = nil
        isRecordingLog = false // the core closes the file with the session
        foreignCommandCount = 0
        pendingLabels.removeAll()
        awake.hold(false)
    }

    func scenePhaseChanged(_ phase: ScenePhase) {
        switch phase {
        case .inactive:
            // Control Center, a call or an alert took over: never leave anything moving.
            session?.setGimbalRate(pitch: 0, yaw: 0)
            if zoomDirection != 0 {
                zoom(0)
            }
        case .background:
            #if !targetEnvironment(macCatalyst)
            // iOS suspends the sockets soon after; stop cleanly and come back on return. A Mac
            // keeps them: a hidden or minimised window stays connected, recording included.
            resumeOnForeground = isConnected
            disconnect()
            #endif
        case .active:
            if resumeOnForeground {
                resumeOnForeground = false
                connect()
            }
        default:
            break
        }
    }

    // MARK: State polling

    private func startPolling() {
        stopPolling()
        let timer = Timer(timeInterval: 1.0 / 30.0, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.poll() }
        }
        RunLoop.main.add(timer, forMode: .common)
        pollTimer = timer
    }

    private func stopPolling() {
        pollTimer?.invalidate()
        pollTimer = nil
    }

    private func poll() {
        guard let session else { return }
        let state = session.state()
        assign(state.linkStatus, to: \.link)
        assign(state.gimbalStatus, to: \.gimbal)
        warnNearPanLimit()
        keepGimbalControl()
        assign(state.cameraStatus, to: \.camera)
        updateThermal(state.thermalStatus)
        assign(state.trackingStatus, to: \.tracking)
        assign(state.targetPosition, to: \.target)
        assign(state.payloadInfo, to: \.info)
        assign(state.vehicleHeading, to: \.vehicleHeading)
        assign(state.aircraftFigures, to: \.aircraft)
        assign(state.aircraftPosition, to: \.aircraftPosition)
        assign(state.radioStatus, to: \.radio)
        warnRadio()
        if detectionWatch.check(at: ProcessInfo.processInfo.systemUptime, linkUp: state.link_up,
                                frame: state.detection_frame, count: Int(state.detection_count)) {
            show("AI detection is on, but no boxes reach the app on this link", .error)
        }
        assign(state.videoLagSteps, to: \.videoLagMs)
        let display = video.displayCounters()
        updateVideoFrozen(rendered: display.rendered)
        if showHUD {
            var metrics = state.videoMetrics
            metrics.decodeFailures = display.decodeFailures
            metrics.framesSkipped = display.skipped
            assign(metrics, to: \.metrics)
        }
        gamepad.zoomLevel.set(joystickZoom)
    }

    /// Once each time the pan gets within 30° of its ±320° stop: the yaw readouts stay amber
    /// meanwhile. Recentre, or turn the other way, before it hits the stop.
    private func warnNearPanLimit() {
        guard gimbal.panNearLimit != panLimitWarned else { return }
        panLimitWarned = gimbal.panNearLimit
        if panLimitWarned, let pan = gimbal.pan {
            show(String(format: "Gimbal pan %+.0f°: near its ±%.0f° limit", pan, GimbalStatus.panLimit),
                 .error)
        }
    }

    /// Once when the radio link turns critical or is lost; the chip in the top bar keeps
    /// showing it. Weak is only the chip's colour.
    private func warnRadio() {
        let level = radio.level
        defer { radioWarned = level }
        guard level != radioWarned, level == .critical || level == .lost,
              radioWarned != .critical && radioWarned != .lost else { return }
        if level == .lost {
            show("Radio link: no status from the Herelink for 5 s", .error)
        } else if let snr = radio.snr, let rssi = radio.rssi {
            show("Radio link critical: SNR \(snr) dB, RSSI \(rssi) dBm", .error)
        }
    }

    /// Measured here, from the pictures that reach the screen: packets can keep arriving while
    /// nothing new is shown. Counted from the stream's start, so a stream that never shows a
    /// picture is flagged too.
    private func updateVideoFrozen(rendered: UInt32) {
        let now = ProcessInfo.processInfo.systemUptime
        if rendered != lastRendered {
            lastRendered = rendered
            lastPictureAt = now
        }
        let frozen = videoActive ? now - lastPictureAt : 0
        assign(frozen >= Self.frozenAfter ? Int(frozen * 10) * 100 : 0, to: \.videoFrozenMs)
    }

    /// Writes only real changes, so SwiftUI re-renders only the views that read that part.
    private func assign<T: Equatable>(_ value: T, to keyPath: ReferenceWritableKeyPath<AppModel, T>) {
        if self[keyPath: keyPath] != value {
            self[keyPath: keyPath] = value
        }
    }

    // MARK: Events

    private func handle(_ event: PayloadEvent) {
        switch event {
        case .linkUp:
            show("Payload connected", .info)
            if session?.profile.setStandardRCMode == true {
                session?.setCameraParam("RC_MODE", 1)
            }
            // Keep the payload's camera mode in line with the rail.
            register(session?.setCameraMode(captureMode), "Camera mode")

        case .linkDown:
            if isConnected {
                show("Payload link lost", .error)
            }
        case let .videoStarted(_, tcp):
            videoActive = true
            videoResyncing = false
            videoMessage = nil
            // The frozen-picture clock starts with the connection's first stream, before its
            // first picture. A restart (stall, catch-up) keeps counting from the last picture
            // shown: the old one stays on screen, and VIDEO_STARTED precedes any packet.
            if !videoHadPicture {
                lastPictureAt = ProcessInfo.processInfo.systemUptime
            }
            videoHadPicture = true
            // Once per connection: on a poor link (field test over the sea, Herelink hotspot)
            // the stream restarts often, over TCP again each time. Back on UDP, nothing to say.
            if tcp, !tcpNoticeShown, session?.profile.videoTransport == .auto {
                tcpNoticeShown = true
                show("Video over TCP: UDP did not get through", .info, kind: .diagnostic)
            }
        case .videoStopped:
            videoActive = false
        case let .videoError(message):
            videoActive = false
            videoResyncing = false
            videoMessage = "Video: \(message)"
        case let .videoResync(lagMs):
            videoResyncing = true
            let now = Date()
            if let last = lastResync, now.timeIntervalSince(last) < 30 {
                // Falling behind again right away: the link cannot carry this stream.
                show("Video keeps falling behind. Lower the stream bitrate or resolution.", .error,
                     kind: .diagnostic)
            } else {
                show(String(format: "Video was %.1f s behind live. Catching up…", Double(lagMs) / 1000), .info,
                     kind: .diagnostic)
            }
            lastResync = now
        case let .commandResult(requestID, command, result):
            finish(requestID, result: result, fallback: Self.commandName(command))
        case let .paramResult(requestID, paramID, result):
            finish(requestID, result: result, fallback: Self.paramName(paramID))
        case .streamURI:
            break
        case let .cameraParam(id, value):
            cameraValues[id] = value
            settingReads.arrived(id)
        case let .foreignCommand(command, result, from):
            foreignCommandSeen(command: command, result: result, from: from)
        case let .zoomChangedExternally(change):
            show("Zoom moved without this app: \(change.replacingOccurrences(of: "x", with: "×"))", .error,
                 kind: .others)
        case let .trackingIgnored(command, state):
            // Field test 2026-10-15: accepted for minutes, never applied, until the view changed.
            let still = state == .tracked ? "still tracking" : (state == .lost ? "target lost" : "idle")
            show(command == "stop" ? "Payload accepted Stop but is \(still). Try changing the view, or restart the camera service in Settings."
                                   : "Payload accepted the point but did not track it (\(still)). Try changing the view, or restart the camera service in Settings.",
                 .error)
        case let .webResult(requestID, status, result, error):
            webRequestEnded(requestID, status: status, result: result, error: error)
        case let .mediaResult(requestID, op, result, name):
            media?.requestEnded(requestID, op: op, result: result, name: name)
        case let .telemetryUnavailable(port, reason):
            show("No aircraft telemetry: port \(port) cannot be opened (\(reason))", .error)
        case let .statusText(text):
            if !text.isEmpty {
                show(text, .info, kind: .diagnostic)
            }
        }
    }

    func register(_ requestID: UInt32?, _ label: String) {
        guard let requestID, requestID != 0 else { return }
        pendingLabels[requestID] = label
    }

    private func finish(_ requestID: UInt32, result: Int32, fallback: String) {
        let label = pendingLabels.removeValue(forKey: requestID) ?? fallback
        // Cancelled: a stop still unanswered when a new target replaced it.
        guard result != 0, result != IMAGO_RESULT_CANCELLED else { return }
        Haptics.error()
        if result == -1 {
            show("\(label): no response from the payload", .error)
        } else {
            show("\(label) was rejected (code \(result))", .error)
        }
    }

    func show(_ text: String, _ style: Toast.Style, kind: Toast.Kind = .status) {
        // Settings → Display can silence every notice, or just the optional kinds.
        if !noticesShown || (kind == .others && !noticesOthers) || (kind == .diagnostic && !noticesDiagnostics) {
            return
        }
        let toast = Toast(text: text, style: style, kind: kind)
        self.toast = toast
        toastTask?.cancel()
        toastTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(style == .error ? 4 : 2.5))
            guard !Task.isCancelled else { return }
            if self?.toast == toast {
                self?.toast = nil
            }
        }
    }

    // MARK: Gimbal

    /// Joystick deflection: x right, y up, both -1...1.
    func joystickMoved(x: Float, y: Float) {
        let rates = gimbalTuning.rates(x: x, y: y, zoom: joystickZoom)
        session?.setGimbalRate(pitch: rates.pitch, yaw: rates.yaw)
    }

    func setGimbalMode(_ mode: GimbalMode) {
        register(session?.setGimbalMode(mode), "Gimbal mode")
    }

    /// With the autopilot's gimbal manager: take control, or give it back to the pilot / GCS.
    func toggleGimbalControl() {
        Haptics.tap()
        let take = gimbal.control != .thisApp
        gimbalControlReleased = !take
        register(session?.takeGimbalControl(take), take ? "Take gimbal control" : "Release gimbal control")
    }

    var usesGimbalManager: Bool { connectedProfile?.gimbalProtocol == .manager }

    /// A view-only profile: the core refuses every command, and the controls are not shown.
    var viewOnly: Bool { connectedProfile?.viewOnly == true }

    /// Minimum time between automatic takes, so a manager that refuses is not flooded.
    private static let gimbalRetakeInterval: TimeInterval = 5

    /// As soon as the gimbal manager answers: take control, unless a ground station holds it
    /// (then the rail button decides). Afterwards, take it back whenever nobody holds it and
    /// the operator did not release it. Flight 2026-10-27: the first status still named this
    /// app (the previous connection's), control went to nobody 3 s later, and the take-once
    /// rule never took it back, so CENTER and the joystick did nothing for the rest of the
    /// flight. A GCS that took over is left alone.
    private func keepGimbalControl() {
        guard usesGimbalManager, !viewOnly, gimbal.control != .unknown else { return }
        let first = !gimbalControlSettled
        gimbalControlSettled = true
        switch gimbal.control {
        case .thisApp, .unknown:
            return
        case let .other(system, component) where system == 255 || component == 190:
            if first {
                show("\(gimbal.control.holder) holds the gimbal. Tap TAKE CONTROL to drive it from here.", .info)
            }
            return
        case .other:
            guard first else { return }
        case .nobody:
            guard !gimbalControlReleased else { return }
        }
        let now = Date()
        if let last = lastGimbalTake, now.timeIntervalSince(last) < Self.gimbalRetakeInterval {
            return
        }
        lastGimbalTake = now
        register(session?.takeGimbalControl(true), "Take gimbal control")
    }

    func recenterGimbal() {
        Haptics.tap()
        // The payload's own reset in every gimbal protocol; the core settles it from the
        // gimbal's status, since the acknowledgement comes about 2 s late.
        register(session?.setGimbalMode(.reset), "Recenter")
    }

    // MARK: Camera

    func setCaptureMode(_ mode: CameraMode) {
        guard mode != captureMode else { return }
        captureMode = mode
        register(session?.setCameraMode(mode), "Camera mode")
    }

    /// Shutter: a photo in photo mode, start/stop recording in video mode.
    func shutter() {
        Haptics.tap()
        if captureMode == .video {
            toggleRecording()
        } else {
            register(session?.takePhoto(), "Photo")
        }
    }

    func toggleRecording() {
        if captureMode != .video {
            captureMode = .video
        }
        let start = !camera.recording
        register(session?.setRecording(start), start ? "Start recording" : "Stop recording")
    }

    func zoom(_ direction: Int32) {
        guard !viewOnly else { return }
        noteZoom(direction, requestID: session?.zoom(direction))
    }

    /// A zoom command went out (button, pinch or gamepad): the slider drops its target and a
    /// failed command gets its label.
    private func noteZoom(_ direction: Int32, requestID: UInt32?) {
        guard !viewOnly else { return }
        zoomDirection = direction
        if direction != 0 {
            register(requestID, "Zoom")
        }
    }

    /// Exact level from the zoom slider, on every change while it is dragged. The core paces
    /// the commands and sends the final level once more.
    func zoomTo(_ level: Float) {
        session?.zoomTarget(level)
    }

    func setView(_ source: ViewSource) {
        register(session?.setView(source), "View \(source.title)")
    }

    func cycleView(by step: Int) {
        let all = ViewSource.allCases
        let current = camera.view.flatMap { all.firstIndex(of: $0) } ?? 0
        let next = (current + step + all.count) % all.count
        setView(all[next])
    }

    // MARK: Tracking

    /// Tap on the video at a normalized point.
    func videoTapped(at point: CGPoint) {
        guard !viewOnly else { return }
        Haptics.tap()
        if pointMode {
            register(session?.pointGimbal(at: point), "Point gimbal")
        } else if let detection = tracking.detections.hit(at: point) {
            // The detection's own box, not a fixed square around the tap: the tracker then
            // starts on the whole object the AI found.
            register(session?.track(box: detection.rect), "Track \(detection.label)")
        } else {
            register(session?.track(at: point), "Track")
        }
    }

    func stopTracking() {
        register(session?.stopTracking(), "Stop tracking")
    }

    /// The AI button and the gamepad action. A second press within a second of the last one
    /// is the same press: the acknowledgement seldom comes back, so the operator presses again.
    func toggleDetection() {
        guard let enabled = detectionWatch.press(at: ProcessInfo.processInfo.systemUptime) else { return }
        detectionEnabled = enabled
        register(session?.setDetection(enabled), "AI detection")
    }

    // MARK: Gamepad

    private func handleGamepadAction(_ action: GamepadAction) {
        guard !viewOnly else { return }
        switch action {
        case .shutter: shutter()
        case .record: toggleRecording()
        case .stopTracking: stopTracking()
        case .toggleDetection: toggleDetection()
        case .previousView: cycleView(by: -1)
        case .nextView: cycleView(by: 1)
        case .recenter: recenterGimbal()
        case .togglePointMode: pointMode.toggle()
        case .toggleLockFollow: setGimbalMode(gimbal.mode == .lock ? .follow : .lock)
        case .zoomIn, .zoomOut: break // held: sent from the gamepad queue
        }
    }

    // MARK: Profiles

    func selectProfile(_ id: UUID) {
        selectedProfileID = id
        store.selectedID = id
    }

    func saveProfile(_ profile: ConnectionProfile) {
        if let index = profiles.firstIndex(where: { $0.id == profile.id }) {
            profiles[index] = profile
        } else {
            profiles.append(profile)
        }
        store.save(profiles)
        if selectedProfileID == nil {
            selectProfile(profile.id)
        }
    }

    func deleteProfiles(at offsets: IndexSet) {
        let removed = offsets.map { profiles[$0].id }
        profiles.remove(atOffsets: offsets)
        store.save(profiles)
        if let selected = selectedProfileID, removed.contains(selected) {
            if let first = profiles.first {
                selectProfile(first.id)
            } else {
                selectedProfileID = nil
                store.selectedID = nil
            }
        }
    }
}

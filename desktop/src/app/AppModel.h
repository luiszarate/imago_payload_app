#pragma once

#include "control/GamepadController.h"
#include "control/GamepadMapping.h"
#include "control/GimbalInputShaper.h"
#include "app/MapModel.h"
#include "app/MediaModel.h"
#include "core/AiDetection.h"
#include "core/Aircraft.h"
#include "core/CameraSettings.h"
#include "core/ConnectionProfile.h"
#include "core/PayloadSession.h"
#include "core/PayloadMessages.h"
#include "core/PayloadStatus.h"
#include "core/Thermal.h"
#include "video/VideoDecoder.h"

#include <QElapsedTimer>
#include <QQmlEngine>
#include <QHash>
#include <QObject>
#include <QSettings>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

class QQuickWindow;

/// App state and actions, on the main thread, for QML (the App singleton). Each part of the
/// payload state is updated only when it changes, so only the bindings that read it re-evaluate.
/// Gimbal rates from the joystick or a gamepad go straight to the session, which sends them on
/// the calling thread.
class AppModel : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(App)
    QML_SINGLETON

    // Connection
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QString selectedProfileId READ selectedProfileId NOTIFY profilesChanged)
    Q_PROPERTY(QVariantMap selectedProfile READ selectedProfile NOTIFY profilesChanged)
    Q_PROPERTY(QVariantMap connectedProfile READ connectedProfile NOTIFY connectionChanged)
    Q_PROPERTY(bool isConnected READ isConnected NOTIFY connectionChanged)
    Q_PROPERTY(bool videoActive READ videoActive NOTIFY videoStateChanged)
    Q_PROPERTY(QString videoMessage READ videoMessage NOTIFY videoStateChanged)
    Q_PROPERTY(bool videoResyncing READ videoResyncing NOTIFY videoStateChanged)
    /// The video started at least once this connection: when it drops, the last picture stays
    /// with a badge instead of the connect panel.
    Q_PROPERTY(bool videoHadPicture READ videoHadPicture NOTIFY videoStateChanged)
    Q_PROPERTY(QString connectError READ connectError NOTIFY connectErrorChanged)

    // Payload state
    Q_PROPERTY(LinkStatus link READ link NOTIFY linkChanged)
    Q_PROPERTY(GimbalStatus gimbal READ gimbal NOTIFY gimbalChanged)
    Q_PROPERTY(CameraStatus camera READ camera NOTIFY cameraChanged)
    Q_PROPERTY(ThermalStatus thermal READ thermal NOTIFY thermalChanged)
    Q_PROPERTY(TrackingStatus tracking READ tracking NOTIFY trackingChanged)
    Q_PROPERTY(VideoMetrics metrics READ metrics NOTIFY metricsChanged)
    Q_PROPERTY(PayloadInfo info READ info NOTIFY infoChanged)
    /// The Herelink's radio link (RSSI, SNR and the level the core works out).
    Q_PROPERTY(RadioStatus radio READ radio NOTIFY radioChanged)
    /// Aircraft heading from North, when the gimbal or the autopilot reports it; -1 unknown.
    Q_PROPERTY(float vehicleHeading READ vehicleHeading NOTIFY vehicleHeadingChanged)
    /// The aircraft's own figures, when its telemetry reaches the app: [{caption, value, level}]
    /// (level 0 normal, 1 warning, 2 danger); empty hides the pill.
    Q_PROPERTY(QVariantList aircraft READ aircraft NOTIFY aircraftChanged)
    /// How far behind live the picture is (a queue upstream), in 50 ms steps. 0 = live.
    Q_PROPERTY(int videoLagMs READ videoLagMs NOTIFY videoLagChanged)
    /// How long no new picture has reached the screen while the video runs, in 100 ms steps;
    /// 0 under a second.
    Q_PROPERTY(int videoFrozenMs READ videoFrozenMs NOTIFY videoFrozenChanged)
    /// Picture size in pixels; 0 until the decoder reports it.
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY videoSizeChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY videoSizeChanged)

    // UI state
    Q_PROPERTY(bool showHud MEMBER showHud_ NOTIFY uiChanged)
    /// Gimbal attitude instrument at the bottom of the video. Remembered across launches.
    Q_PROPERTY(bool showAttitude READ showAttitude NOTIFY uiChanged)
    /// The picture fits right of the camera rail, so the rail never covers the payload's OSD.
    /// Remembered across launches.
    Q_PROPERTY(bool videoClearOfCameraRail READ videoClearOfCameraRail WRITE setVideoClearOfCameraRail NOTIFY uiChanged)
    /// Notices at all: off hides every one, the badges over the picture stay. Remembered across
    /// launches.
    Q_PROPERTY(bool noticesShown READ noticesShown WRITE setNoticesShown NOTIFY uiChanged)
    /// Notices when someone else commands the camera. Remembered across launches.
    Q_PROPERTY(bool noticesOthers READ noticesOthers WRITE setNoticesOthers NOTIFY uiChanged)
    /// Notices about the video transport, catching up with live video, and the payload's own
    /// messages. Remembered across launches.
    Q_PROPERTY(bool noticesDiagnostics READ noticesDiagnostics WRITE setNoticesDiagnostics NOTIFY uiChanged)
    Q_PROPERTY(bool showConnections MEMBER showConnections_ NOTIFY uiChanged)
    Q_PROPERTY(bool showSettings MEMBER showSettings_ NOTIFY uiChanged)
    /// When on, a click on the video re-points the gimbal (Eagle Eye) instead of tracking.
    Q_PROPERTY(bool pointMode MEMBER pointMode_ NOTIFY uiChanged)
    /// AI detection as last asked: the payload reports no state for it.
    Q_PROPERTY(bool detectionEnabled READ detectionEnabled NOTIFY uiChanged)
    /// Photo or video, as chosen on the camera rail. The payload confirms it in camera.mode.
    Q_PROPERTY(int captureMode READ captureMode NOTIFY uiChanged)
    Q_PROPERTY(QString gamepadName READ gamepadName NOTIFY gamepadChanged)
    /// {id, text, error} or empty.
    Q_PROPERTY(QVariantMap toast READ toast NOTIFY toastChanged)
    /// Zoom direction currently commanded, so the slider lets go when a continuous zoom takes over.
    Q_PROPERTY(int zoomDirection READ zoomDirection NOTIFY zoomDirectionChanged)
    Q_PROPERTY(bool usesGimbalManager READ usesGimbalManager NOTIFY connectionChanged)
    /// Connected with a view-only profile: the core refuses every command, and the controls are
    /// not shown.
    Q_PROPERTY(bool viewOnly READ viewOnly NOTIFY connectionChanged)

    // Thermal bar: shown while the view is IR or IR + EO.
    Q_PROPERTY(bool showsThermalBar READ showsThermalBar NOTIFY thermalChanged)
    /// C_T_PALETTE as the camera last confirmed it, else its data stream; -1 unknown.
    Q_PROPERTY(int irPalette READ irPalette NOTIFY thermalChanged)
    /// [{value, title}] with the names for the payload's IR sensor.
    Q_PROPERTY(QVariantList irPalettes READ irPalettes NOTIFY thermalChanged)
    /// The current palette's colours from cold to hot (the first palette's while unknown).
    Q_PROPERTY(QStringList irPaletteColors READ irPaletteColors NOTIFY thermalChanged)
    /// IR digital zoom 1..8; 0 unknown.
    Q_PROPERTY(int irZoom READ irZoom NOTIFY thermalChanged)
    Q_PROPERTY(int irZoomMax READ irZoomMax CONSTANT)
    /// The camera answered a read of its isotherm switch.
    Q_PROPERTY(bool isothermSupported READ isothermSupported NOTIFY thermalChanged)
    Q_PROPERTY(bool isothermOn READ isothermOn NOTIFY thermalChanged)
    /// The band on the camera when on and known, else the last one applied here (°C).
    Q_PROPERTY(int isothermLow READ isothermLow NOTIFY thermalChanged)
    Q_PROPERTY(int isothermHigh READ isothermHigh NOTIFY thermalChanged)
    /// -1 the camera has no gain setting, 0 high gain (to 150 °C), 1 low gain (to 550 °C).
    Q_PROPERTY(int irLowGain READ irLowGain NOTIFY thermalChanged)
    /// {valid, minText, maxText, meanText, meanAt, bandFrom, bandTo}: positions 0..1 on the
    /// scale, -1 when not shown.
    Q_PROPERTY(QVariantMap thermalScale READ thermalScale NOTIFY thermalChanged)
    /// [{name, low, high}]
    Q_PROPERTY(QVariantList isothermPresets READ isothermPresets CONSTANT)
    Q_PROPERTY(int isothermMinC READ isothermMinC CONSTANT)
    Q_PROPERTY(int isothermMaxC READ isothermMaxC CONSTANT)
    Q_PROPERTY(int highGainMaxC READ highGainMaxC CONSTANT)

    // Target
    /// Where the camera points, while the payload reports it: {text, altitude}, else empty.
    Q_PROPERTY(QVariantMap target READ target NOTIFY targetChanged)
    /// [{id, name, timeText, text, altitude}], oldest first, kept in marked-points.json.
    Q_PROPERTY(QVariantList markedPoints READ markedPoints NOTIFY markedPointsChanged)

    // Web settings
    /// The isotherm as the payload's web settings page holds it: {enabled, threshold, range},
    /// empty until read.
    Q_PROPERTY(QVariantMap webIsotherm READ webIsotherm NOTIFY webChanged)
    /// A web settings request is on its way (Settings shows a spinner, buttons wait).
    Q_PROPERTY(bool webBusy READ webBusy NOTIFY webChanged)
    /// The thermal bar's own read of the page failed (no payload IP, no answer); it keeps trying.
    Q_PROPERTY(bool webIsothermFailed READ webIsothermFailed NOTIFY webChanged)
    /// The thermal bar's presets: [{name, threshold}].
    Q_PROPERTY(QVariantList webIsothermPresets READ webIsothermPresets CONSTANT)
    Q_PROPERTY(int webThresholdMinC READ webThresholdMinC CONSTANT)
    Q_PROPERTY(int webThresholdMaxC READ webThresholdMaxC CONSTANT)
    /// Over this threshold the camera measures in its high range (-20..550 °C).
    Q_PROPERTY(int webLowRangeMaxC READ webLowRangeMaxC CONSTANT)

    // Settings
    /// Camera and gimbal settings as the payload last reported them (param_id -> value).
    /// Settings not to show: those this payload lacks, and those that do nothing with the values
    /// it holds.
    Q_PROPERTY(QStringList hiddenSettings READ hiddenSettings NOTIFY settingReadsChanged)
    /// Asked for three times without an answer.
    Q_PROPERTY(QStringList unansweredSettings READ unansweredSettings NOTIFY settingReadsChanged)
    /// The settings page's last read brought no answer at all.
    Q_PROPERTY(bool settingsSilent READ settingsSilent NOTIFY settingReadsChanged)
    /// Auto Speed as just asked of the payload's web page: 0 or 1, -1 when nothing is under way.
    Q_PROPERTY(int autoSpeedAsked READ autoSpeedAsked NOTIFY webChanged)
    Q_PROPERTY(QVariantMap cameraValues READ cameraValues NOTIFY cameraValuesChanged)
    Q_PROPERTY(QVariantMap gimbalTuning READ gimbalTuning NOTIFY gimbalTuningChanged)
    /// [{key, title, label, bound, inverted}] per axis function and per button action.
    Q_PROPERTY(QVariantList gamepadAxes READ gamepadAxes NOTIFY gamepadMappingChanged)
    Q_PROPERTY(QVariantList gamepadButtons READ gamepadButtons NOTIFY gamepadMappingChanged)
    /// "axis:gimbalYaw", "action:shutter"... while waiting for a controller input; else empty.
    Q_PROPERTY(QString gamepadLearning READ gamepadLearning NOTIFY gamepadMappingChanged)

    /// The Orus L's own stream as asked this session (it reports nothing back): camera number
    /// -> {bitrate, level}, each missing until asked.
    Q_PROPERTY(QVariantMap streamAsked READ streamAsked NOTIFY streamAskedChanged)
    /// [{value, title}]: EO and IR.
    Q_PROPERTY(QVariantList streamCameras READ streamCameras CONSTANT)

    // Media
    /// The payload's photos and videos (the Media window).
    Q_PROPERTY(MediaModel* media READ media CONSTANT)
    /// The small map over the picture and its offline tiles.
    Q_PROPERTY(MapModel* map READ map CONSTANT)

    // Diagnostics
    Q_PROPERTY(bool isRecordingLog READ isRecordingLog NOTIFY logChanged)
    /// Logs keep everything (link debugging) instead of the payload's side once a second.
    /// Remembered across launches; off by default, so everyday logs stay small.
    Q_PROPERTY(bool detailedLog READ detailedLog WRITE setDetailedLog NOTIFY logChanged)
    Q_PROPERTY(QString lastLogFile READ lastLogFile NOTIFY logChanged)
    /// Commands the payload acknowledged to someone else (autopilot, GCS) this session.
    Q_PROPERTY(int foreignCommandCount READ foreignCommandCount NOTIFY logChanged)

    // Fixed lists for menus
    Q_PROPERTY(QVariantList viewSources READ viewSources CONSTANT)
    Q_PROPERTY(QVariantList gimbalModes READ gimbalModes CONSTANT)
    Q_PROPERTY(QStringList settingsPages READ settingsPages CONSTANT)
    Q_PROPERTY(QVariantList bitrates READ bitrates CONSTANT)
    Q_PROPERTY(QVariantList videoLagChoices READ videoLagChoices CONSTANT)
    Q_PROPERTY(QVariantList smoothingChoices READ smoothingChoices CONSTANT)
    Q_PROPERTY(float speedMin READ speedMin CONSTANT)
    Q_PROPERTY(float speedMax READ speedMax CONSTANT)
    Q_PROPERTY(float deadzoneMax READ deadzoneMax CONSTANT)
    Q_PROPERTY(QString version READ version CONSTANT)

  public:
    /// Not default-constructible, so QML takes the instance from create() instead of making one.
    explicit AppModel(QObject* parent);
    ~AppModel() override;

    /// QML gets the one instance main() creates.
    static AppModel* create(QQmlEngine* qml, QJSEngine* js);
    static void setInstance(AppModel* model);

    /// The picture goes to this window's VideoOutput; its swaps time the presentation.
    void attachWindow(QQuickWindow* window);

    /// Development aid (--view-only): the next connections are view only, without changing the
    /// profile.
    void setViewOnlyThisRun(bool on) { viewOnlyThisRun_ = on; }

    /// The current picture, for a still or a check of the video path.
    QImage videoSnapshot() { return video_.snapshot(); }

    /// The picture size goes to QML, the frames to this sink.
    Q_INVOKABLE void setVideoSink(QObject* sink);

    // Connect / disconnect
    Q_INVOKABLE void connectToPayload();
    Q_INVOKABLE void disconnectFromPayload();

    // Gimbal
    /// Joystick deflection: x right, y up, both -1..1.
    Q_INVOKABLE void joystickMoved(double x, double y);
    Q_INVOKABLE void setGimbalMode(int mode);
    /// With the autopilot's gimbal manager: take control, or give it back to the pilot / GCS.
    Q_INVOKABLE void toggleGimbalControl();
    Q_INVOKABLE void recenterGimbal();

    // Camera
    Q_INVOKABLE void chooseCaptureMode(int mode);
    /// Shutter: a photo in photo mode, start/stop recording in video mode.
    Q_INVOKABLE void shutter();
    Q_INVOKABLE void toggleRecording();
    Q_INVOKABLE void zoom(int direction);
    /// Exact level from the zoom slider, on every change while it is dragged. The core paces it.
    Q_INVOKABLE void zoomTo(double level);
    /// The levels the camera can stop at in the current zoom range.
    Q_INVOKABLE QVariantList zoomLevels(bool superResolution) const;
    Q_INVOKABLE void setView(int source);
    Q_INVOKABLE void cycleView(int step);

    // Thermal bar
    Q_INVOKABLE void setIRPalette(int index);
    /// One step of IR digital zoom (1..8×).
    Q_INVOKABLE void stepIRZoom(int step);
    Q_INVOKABLE void setIRZoom(int zoom);
    Q_INVOKABLE void setIRLowGain(bool low);
    /// Colours the band over the palette; above 150 °C the core also sets low gain.
    Q_INVOKABLE void applyIsotherm(int low, int high);
    Q_INVOKABLE void disableIsotherm();
    /// The isotherm steppers' ranges: From up to To - 1, To from From + 1.
    Q_INVOKABLE int clampIsothermLow(int value, int high) const { return Thermal::clampLow(value, high); }
    Q_INVOKABLE int clampIsothermHigh(int value, int low) const { return Thermal::clampHigh(value, low); }

    // Target
    Q_INVOKABLE void copyTarget();
    /// Copies a map link: the desktop's Share.
    Q_INVOKABLE void copyTargetLink();
    Q_INVOKABLE void openTargetInMaps();
    Q_INVOKABLE void markTarget();
    Q_INVOKABLE void deleteMarkedPoint(const QString& id);
    /// Writes the marked points as KML and CSV next to the list and opens that folder.
    Q_INVOKABLE void exportMarkedPoints();

    // Web settings
    Q_INVOKABLE void readWebIsotherm();
    Q_INVOKABLE void saveWebIsotherm(bool enabled, int thresholdC, int measurementRange);
    /// The thermal bar's isotherm on at thresholdC (-1: the page's own), or off; the
    /// measurement range follows the threshold. Nothing until the page has been read.
    Q_INVOKABLE void setWebIsotherm(bool on, int thresholdC = -1);
    /// The tracker that stops obeying in long sessions (2026-10-15, again 2026-10-19) may come
    /// back with a restart of the payload's camera service *(unverified)*.
    Q_INVOKABLE void restartPayloadService();

    // Tracking
    /// Click on the video at a normalized point.
    Q_INVOKABLE void videoTapped(double x, double y);
    Q_INVOKABLE void stopTracking();
    Q_INVOKABLE void toggleDetection();

    // Profiles
    Q_INVOKABLE void selectProfile(const QString& id);
    Q_INVOKABLE QVariantMap newProfile() const;
    /// The problem with a profile being edited, or an empty string.
    Q_INVOKABLE QString validateProfile(const QVariantMap& profile) const;
    Q_INVOKABLE void saveProfile(const QVariantMap& profile);
    Q_INVOKABLE void deleteProfile(const QString& id);

    // Settings
    Q_INVOKABLE void toggleAttitude();
    /// Reads the settings of a page, asking again for what stays silent; values arrive in
    /// cameraValues. If others were answered, the silent ones are settings this payload's
    /// software lacks; if none was, reads do not get through (Herelink's forwarding, iPad test
    /// 2026-12-21).
    Q_INVOKABLE void loadSettings(int page);
    /// Asks once for a few settings by param id (the Payload panel's).
    Q_INVOKABLE void readCameraSettings(const QStringList& ids, bool onlyMissing);
    Q_INVOKABLE QVariantList settingsSections(int page) const;
    /// The payload confirms the new value, which then shows up in cameraValues.
    Q_INVOKABLE void setCameraSetting(const QString& id, const QString& title, int value);
    /// The gimbal's Auto Speed, on the payload's web page.
    Q_INVOKABLE void setAutoSpeed(bool on);
    /// The encoder of the Orus L's own stream, per camera (1 EO, 2 IR). Lower bitrates survive a
    /// weak link with fewer lost packets (frozen picture).
    Q_INVOKABLE void setStreamBitrate(int camera, int bitsPerSecond);
    Q_INVOKABLE void setStreamResolution(int camera, int level);
    /// [{value: level, title: "1920×1080"}] for a camera's stream.
    Q_INVOKABLE QVariantList streamSizes(int camera) const;
    Q_INVOKABLE void setGimbalTuning(const QString& field, double value);
    Q_INVOKABLE void resetGimbalTuning();

    // Gamepad mapping
    /// Waits for the next button press or axis movement on the controller; empty cancels.
    Q_INVOKABLE void learnGamepadInput(const QString& target);
    Q_INVOKABLE void clearGamepadAxis(const QString& function);
    Q_INVOKABLE void clearGamepadButton(const QString& action);
    Q_INVOKABLE void setGamepadAxisInverted(const QString& function, bool inverted);
    Q_INVOKABLE void resetGamepadMapping();

    // Diagnostics
    /// Starts or stops recording all MAVLink to a .tlog (QGroundControl, MAVExplorer, pymavlink).
    Q_INVOKABLE void toggleLogRecording();
    /// Opens the folder with the logs in the file manager.
    Q_INVOKABLE void showLogFolder();

    // Property readers
    QVariantList profiles() const;
    QString selectedProfileId() const { return selectedProfileId_; }
    QVariantMap selectedProfile() const;
    QVariantMap connectedProfile() const;
    bool isConnected() const { return session_ != nullptr; }
    bool videoActive() const { return videoActive_; }
    QString videoMessage() const { return videoMessage_; }
    bool videoResyncing() const { return videoResyncing_; }
    bool videoHadPicture() const { return videoHadPicture_; }
    QString connectError() const { return connectError_; }
    LinkStatus link() const { return link_; }
    GimbalStatus gimbal() const { return gimbal_; }
    CameraStatus camera() const { return camera_; }
    ThermalStatus thermal() const { return thermal_; }
    bool showsThermalBar() const { return showsThermalBar_; }
    int irPalette() const { return irSettings_.palette; }
    QVariantList irPalettes() const;
    QStringList irPaletteColors() const;
    int irZoom() const { return irSettings_.zoom; }
    int irZoomMax() const { return Thermal::kMaxZoom; }
    bool isothermSupported() const { return irSettings_.isothermSupported; }
    bool isothermOn() const { return irSettings_.isothermOn; }
    int isothermLow() const { return irSettings_.band.low; }
    int isothermHigh() const { return irSettings_.band.high; }
    int irLowGain() const { return irSettings_.lowGain; }
    QVariantMap thermalScale() const;
    QVariantList isothermPresets() const;
    int isothermMinC() const { return Thermal::kMinC; }
    int isothermMaxC() const { return Thermal::kMaxC; }
    int highGainMaxC() const { return Thermal::kHighGainMaxC; }
    TrackingStatus tracking() const { return tracking_; }
    VideoMetrics metrics() const { return metrics_; }
    PayloadInfo info() const { return info_; }
    RadioStatus radio() const { return radio_; }
    float vehicleHeading() const { return vehicleHeading_; }
    QVariantList aircraft() const { return Aircraft::toVariant(aircraft_); }
    int videoLagMs() const { return videoLagMs_; }
    int videoFrozenMs() const { return videoFrozenMs_; }
    int videoWidth() const { return videoWidth_; }
    int videoHeight() const { return videoHeight_; }
    bool showAttitude() const { return showAttitude_; }
    bool videoClearOfCameraRail() const { return videoClearOfCameraRail_; }
    void setVideoClearOfCameraRail(bool on);
    bool noticesShown() const { return noticesShown_; }
    void setNoticesShown(bool on);
    bool noticesOthers() const { return noticesOthers_; }
    void setNoticesOthers(bool on);
    bool noticesDiagnostics() const { return noticesDiagnostics_; }
    void setNoticesDiagnostics(bool on);
    QVariantMap target() const;
    QVariantList markedPoints() const;
    QVariantMap webIsotherm() const;
    bool webBusy() const { return !webRequests_.isEmpty(); }
    bool webIsothermFailed() const { return webIsothermFailed_; }
    QVariantList webIsothermPresets() const;
    int webThresholdMinC() const { return Thermal::kWebThresholdMinC; }
    int webThresholdMaxC() const { return Thermal::kWebThresholdMaxC; }
    int webLowRangeMaxC() const { return IMAGO_WEB_ISOTHERM_LOW_RANGE_MAX_C; }
    bool detailedLog() const { return detailedLog_; }
    void setDetailedLog(bool on);
    bool detectionEnabled() const { return aiButton_.enabled(); }
    int captureMode() const { return captureMode_; }
    QString gamepadName() const { return gamepadName_; }
    QVariantMap toast() const { return toast_; }
    int zoomDirection() const { return zoomDirection_; }
    bool usesGimbalManager() const;
    bool viewOnly() const { return session_ && session_->profile().viewOnly; }
    QVariantMap cameraValues() const { return cameraValues_; }
    QStringList hiddenSettings() const { return hiddenSettings_; }
    QStringList unansweredSettings() const { return unansweredSettings_; }
    bool settingsSilent() const { return settingsSilent_; }
    int autoSpeedAsked() const { return autoSpeedAsked_; }
    QVariantMap gimbalTuning() const { return gimbalTuning_.toVariant(); }
    QVariantList gamepadAxes() const;
    QVariantList gamepadButtons() const;
    QString gamepadLearning() const { return gamepadLearning_ ? gamepadLearning_->key() : QString(); }
    bool isRecordingLog() const { return isRecordingLog_; }
    QString lastLogFile() const { return lastLogFile_; }
    int foreignCommandCount() const { return foreignCommandCount_; }
    QVariantList viewSources() const;
    QVariantList gimbalModes() const;
    QStringList settingsPages() const;
    QVariantList bitrates() const;
    QVariantList videoLagChoices() const;
    QVariantList smoothingChoices() const;
    float speedMin() const { return GimbalInputShaper::kMinSpeed; }
    float speedMax() const { return GimbalInputShaper::kMaxSpeed; }
    float deadzoneMax() const { return GimbalInputShaper::kMaxDeadzone; }
    QString version() const;
    MediaModel* media() { return &media_; }
    MapModel* map() { return &map_; }
    QVariantMap streamAsked() const { return streamAsked_; }
    QVariantList streamCameras() const;

    /// The picture is flagged as stale from this lag on.
    static constexpr int kLagWarningMs = 250;
    /// The picture is flagged as frozen once nothing new has been shown for this long.
    static constexpr qint64 kFrozenAfterMs = 1000;

  signals:
    void profilesChanged();
    void connectionChanged();
    void videoStateChanged();
    void connectErrorChanged();
    void linkChanged();
    void gimbalChanged();
    void cameraChanged();
    void thermalChanged();
    void trackingChanged();
    void metricsChanged();
    void infoChanged();
    void radioChanged();
    void vehicleHeadingChanged();
    void aircraftChanged();
    void streamAskedChanged();
    void videoLagChanged();
    void videoFrozenChanged();
    void videoSizeChanged();
    void uiChanged();
    void gamepadChanged();
    void toastChanged();
    void zoomDirectionChanged();
    void cameraValuesChanged();
    void settingReadsChanged();
    void gimbalTuningChanged();
    void gamepadMappingChanged();
    void logChanged();
    void targetChanged();
    void markedPointsChanged();
    void webChanged();

  private:
    /// Who a notice is for. The operator can turn off the last two in Settings → Display.
    enum class NoticeKind {
        Status,     // the link, this app's commands, photos, recording, media: always shown
        Others,     // someone else commands the camera (zoom moved, a ground station's command)
        Diagnostic, // how the video is carried and kept live, and the payload's own messages
    };

    void handle(const PayloadEvent& event);
    void poll();
    void updateVideoFrozen(uint32_t rendered);
    void keepGimbalControl();
    void updateThermal(const ThermalStatus& status);
    void refreshThermal(bool statusChanged);
    void registerRequest(uint32_t requestId, const QString& label);
    bool startWebRequest(uint32_t requestId, WebRequest kind);
    /// Asks for what the page's read still misses, or settles it after the last try.
    void continueSettingsRead();
    void resetSettingReads();
    void refreshHiddenSettings();
    void webRequestEnded(uint32_t requestId, uint32_t status, int32_t result, const QString& error);
    void setWebIsothermFailed(bool failed);
    void warnWebIsothermOnce(const QString& text);
    /// The radio chip's status and its one notice per episode, from each poll.
    void pollRadio(const imago_state& s);
    QString markedPointsDirectory() const;
    void saveMarkedPoints();
    void finish(uint32_t requestId, int32_t result, const QString& fallback);
    void show(const QString& text, bool error, NoticeKind kind = NoticeKind::Status);
    void handleGamepadAction(GamepadAction action);
    void gamepadLearned(const GamepadLearnTarget& target, const QString& input, bool inverted);
    void updateGamepadMapping(const GamepadMapping& mapping);
    void updateGimbalTuning(const GimbalInputShaper& tuning);
    /// The zoom the joystick speed allows for: 1 while the payload's Auto Speed is on.
    float joystickZoom() const;
    void foreignCommandSeen(int command, const QString& from);
    void resetPayloadState();
    /// The aircraft, the map and the AI button's wait, from each poll (AppModelAircraft.cpp).
    void pollAircraft(const imago_state& s);
    /// LRF_MODE: shown as asked at once and read back a moment later.
    void setRangeFinderMode(int mode);
    void rememberStreamAsked(int camera, const QString& field, int value);
    void setConnectError(const QString& error);
    QString logsDirectory() const;

    QSettings settings_;
    ProfileStore store_;
    MediaModel media_;
    MapModel map_;
    QList<ConnectionProfile> profiles_;
    QString selectedProfileId_;
    bool viewOnlyThisRun_ = false;
    std::unique_ptr<PayloadSession> session_;
    VideoDecoder video_;
    GamepadController gamepad_;
    QTimer pollTimer_;
    QTimer toastTimer_;
    /// Incremented on every disconnect; events from an older session are ignored.
    int generation_ = 0;

    bool videoActive_ = false;
    QString videoMessage_;
    bool videoResyncing_ = false;
    bool videoHadPicture_ = false;
    /// "Video over TCP" was said this connection: on a poor link the stream restarts often,
    /// over TCP each time.
    bool tcpNoticeShown_ = false;
    QString connectError_;
    LinkStatus link_;
    GimbalStatus gimbal_;
    CameraStatus camera_;
    ThermalStatus thermal_;
    /// What the thermal bar shows, from cameraValues_ and thermal_.
    Thermal::Settings irSettings_;
    bool showsThermalBar_ = false;
    /// The thermal bar asked the camera for its IR settings since the view became IR.
    bool thermalSettingsRead_ = false;
    /// The last isotherm band applied here, remembered across launches.
    Thermal::Band isothermBand_;
    TrackingStatus tracking_;
    VideoMetrics metrics_;
    PayloadInfo info_;
    RadioStatus radio_;
    RadioWarning radioWarning_;
    float vehicleHeading_ = -1.0f;
    QList<Aircraft::Figure> aircraft_;
    /// Monotonic, for the AI button's timing.
    QElapsedTimer clock_;
    AiDetectionButton aiButton_;
    uint32_t detectionFrame_ = 0;
    QVariantMap streamAsked_;
    int videoLagMs_ = 0;
    int videoFrozenMs_ = 0;
    /// The decoder's picture count at the last poll, and the time since it last changed.
    uint32_t lastRendered_ = 0;
    QElapsedTimer sincePicture_;
    int videoWidth_ = 0;
    int videoHeight_ = 0;
    QElapsedTimer sinceResync_;

    bool showHud_ = false;
    bool showAttitude_ = true;
    bool videoClearOfCameraRail_ = true;
    bool noticesShown_ = true;
    bool noticesOthers_ = true;
    bool noticesDiagnostics_ = true;
    bool showConnections_ = false;
    bool showSettings_ = false;
    bool pointMode_ = false;
    int captureMode_ = Payload::PhotoMode;
    QString gamepadName_;
    QVariantMap toast_;
    int toastCounter_ = 0;
    int zoomDirection_ = 0;

    QVariantMap cameraValues_;
    SettingReads settingReads_;
    QTimer settingReadsTimer_;
    int settingReadsLeft_ = 0;
    QStringList hiddenSettings_;
    QStringList unansweredSettings_;
    bool settingsSilent_ = false;
    int autoSpeedAsked_ = -1;
    GimbalInputShaper gimbalTuning_;
    GamepadMapping gamepadMapping_;
    std::optional<GamepadLearnTarget> gamepadLearning_;
    QHash<uint32_t, QString> pendingLabels_;
    /// The gimbal manager was heard this connection and the first automatic take is settled.
    bool gimbalControlSettled_ = false;
    /// The operator gave the gimbal manager back (rail button): no automatic take until they
    /// take it again.
    bool gimbalControlReleased_ = false;
    QElapsedTimer sinceGimbalTake_;
    PanLimitWarning panLimitWarning_;

    std::optional<TargetPosition> target_;
    QList<MarkedPoint> markedPoints_;
    std::optional<imago_web_ir_settings> webIsotherm_;
    QHash<uint32_t, WebRequest> webRequests_;
    bool webIsothermFailed_ = false;
    /// The thermal bar's failed read was said this connection.
    bool webIsothermWarned_ = false;
    /// clock_ time of the thermal bar's next read of the page, while it has not answered.
    qint64 nextWebIsothermReadMs_ = 0;

    bool isRecordingLog_ = false;
    bool detailedLog_ = false;
    QString lastLogFile_;
    int foreignCommandCount_ = 0;
    QElapsedTimer sinceForeignToast_;
};

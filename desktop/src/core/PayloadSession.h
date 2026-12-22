#pragma once

#include "core/ConnectionProfile.h"

#include <imago/imago_core.h>

#include <QByteArray>
#include <QRectF>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

class VideoDecoder;

/// Something the payload or the video link reported (imago_event), on a core thread.
struct PayloadEvent {
    imago_event_type type = IMAGO_EVENT_STATUS_TEXT;
    uint32_t requestId = 0;
    uint32_t code = 0;
    int32_t result = 0;
    QString text;
};

/// One connection to a payload, wrapping an imago_session.
///
/// Every command may be called from any thread. The core encodes and sends it on the calling
/// thread immediately, so the joystick and the gamepad never wait for anything. Commands return
/// the request ID reported later in a result event, or 0 if nothing was sent.
class PayloadSession {
  public:
    using EventHandler = std::function<void(const PayloadEvent&)>;

    /// nullptr if the profile cannot make a session (invalid address). Events arrive on core
    /// threads; video frames go to the decoder, which must outlive the session.
    static std::unique_ptr<PayloadSession> create(const ConnectionProfile& profile, VideoDecoder* video,
                                                  EventHandler onEvent);
    ~PayloadSession();

    PayloadSession(const PayloadSession&) = delete;
    PayloadSession& operator=(const PayloadSession&) = delete;

    const ConnectionProfile& profile() const { return profile_; }

    /// Opens the sockets and starts the core. false if the local port is taken.
    bool start();
    /// Stops the core threads. No callback runs after this returns.
    void stop();

    imago_state state() const;

    /// Live video on and off while the session runs (Media pauses it for downloads).
    void stopVideo();
    bool startVideo();

    // Gimbal
    void setGimbalRate(float pitch, float yaw);
    /// Rates under this (deg/s) go out as angle setpoints; 0 turns fine aim off.
    void setFineAim(float floorDps);
    uint32_t setGimbalMode(int mode);
    /// Takes or gives back primary control of the autopilot's gimbal manager.
    uint32_t takeGimbalControl(bool take);

    // Camera
    uint32_t setCameraMode(int mode);
    uint32_t takePhoto();
    uint32_t setRecording(bool on);
    /// -1 zoom out, 0 stop, 1 zoom in.
    uint32_t zoom(int direction);
    /// Exact level from a dragged control: paced and not tracked (imago_camera_zoom_target).
    void zoomTarget(float level);
    uint32_t setView(int source);
    uint32_t setCameraParam(const QString& id, int value);
    /// Asks for a setting's current value; it arrives as a CAMERA_PARAM event.
    void readCameraParam(const QString& id);
    // IR camera
    /// Colours the band low..high °C over the palette; disabled turns the isotherm off. The ID
    /// is the isotherm switch's, sent last (see imago_ir_set_isotherm).
    uint32_t setIsotherm(bool enabled, int lowC = 0, int highC = 0);

    /// The encoder of the stream the Orus L serves itself, per camera (imago_stream_camera: 1 EO,
    /// 2 IR): bitrate in bit/s, and picture size as a resolution level. 0 and nothing sent for
    /// an unknown camera, a bitrate out of range or a level the camera does not have.
    uint32_t setStreamBitrate(int cameraId, int bitsPerSecond);
    uint32_t setStreamResolution(int cameraId, int level);
    /// Range finder rate: 0 = 1 Hz, 1 = 4 Hz, 2 = 10 Hz, 3 = off (LRF_MODE).
    uint32_t setRangeFinderMode(int mode);

    /// Records all MAVLink in and out to a .tlog until stopRecording() or the session ends.
    bool startRecording(const QString& path);
    /// false if part of the log could not be written (full disk).
    bool stopRecording();
    /// Compact: the payload's side only, streams once a second, no app measurements (see
    /// imago_recording_detail). Takes effect at once.
    void setRecordingDetail(bool compact);

    // Web settings
    /// Reads the payload's web IR page; the values arrive with a WEB_RESULT event, then
    /// webIRSettings().
    uint32_t readWebIRSettings();
    /// Saves the isotherm on the web page (it shows at once), then reads back.
    uint32_t setWebIsotherm(bool enabled, int thresholdC, int measurementRange);
    /// The gimbal's Auto Speed on the web page.
    uint32_t setAutoSpeed(bool on);
    /// Restarts the payload's camera software (its VIO service) through the web page: video,
    /// tracking and control drop for a while and come back by themselves.
    uint32_t restartPayloadService();
    imago_web_ir_settings webIRSettings() const;

    // Media files on the payload's storage (imago_media_*). Any thread.
    imago_media_state mediaState() const;
    uint32_t refreshMedia();
    void setMediaActive(bool active);
    std::vector<imago_media_file> mediaFiles() const;
    std::vector<imago_media_flight> mediaFlights() const;
    void requestMediaThumbnail(const QString& name);
    /// The thumbnail's JPEG bytes; empty if there is none (yet).
    QByteArray mediaThumbnail(const QString& name) const;
    uint32_t downloadMedia(const QString& name, const QString& path);
    void cancelMediaDownloads();
    uint32_t deleteMedia(const QString& name);
    uint32_t setMediaStorage(int index);

    // Tracking (normalized image coordinates, (0, 0) top-left)
    uint32_t track(float x, float y);
    /// Locks onto an object with its own box, e.g. an AI detection.
    uint32_t track(const QRectF& box);
    uint32_t pointGimbal(float x, float y);
    uint32_t stopTracking();
    uint32_t setDetection(bool enabled);

    /// The levels the camera steps through in a zoom mode (C_V_ZM_CB_LV / C_V_ZM_SR_LV).
    static QList<float> zoomLevels(bool superResolution);

  private:
    PayloadSession(const ConnectionProfile& profile, VideoDecoder* video, EventHandler onEvent);
    static void eventCallback(const imago_event* event, void* user);
    static void frameCallback(const imago_video_frame* frame, void* user);

    ConnectionProfile profile_;
    VideoDecoder* video_;
    EventHandler onEvent_;
    imago_session* session_ = nullptr;
};

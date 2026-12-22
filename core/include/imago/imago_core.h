/*
 * Imago Payload Control core — public C API.
 *
 * One imago_session talks to one Gremsy Orus L: MAVLink v2 over UDP for control and telemetry,
 * RTSP/RTP for video. Video leaves the core still compressed; the platform decodes it.
 *
 * Threading
 * - Every function may be called from any thread.
 * - Command functions encode and send on the caller's thread; they never wait for the network.
 * - Callbacks run on the core's internal threads. They must return quickly and must not call
 *   imago_session_stop() or imago_session_destroy().
 * - imago_session_get_state() copies a consistent snapshot; poll it at display rate.
 */
#ifndef IMAGO_CORE_H
#define IMAGO_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IMAGO_CORE_API_VERSION 1

typedef struct imago_session imago_session;

/* Negative return codes. */
typedef enum imago_error {
    IMAGO_ERR_INVALID_ARG = -1,
    IMAGO_ERR_SOCKET = -2,
    IMAGO_ERR_STATE = -3, /* session not started */
} imago_error;

/* ------------------------------------------------------------------------------------------ */
/* Configuration                                                                               */
/* ------------------------------------------------------------------------------------------ */

typedef enum imago_rtsp_transport {
    IMAGO_RTSP_AUTO = 0, /* RTP over UDP; falls back to TCP only if UDP never worked: two
                            sessions in a row got no packet and none before ever did. The
                            second one first sends a datagram to the server's RTP port, which
                            opens the way back through a router doing NAT */
    IMAGO_RTSP_UDP = 1,  /* Never TCP; opens a NAT like AUTO from the second session on */
    IMAGO_RTSP_TCP = 2,
} imago_rtsp_transport;

typedef enum imago_nal_format {
    IMAGO_NAL_AVCC = 0,   /* 4-byte big-endian length before each NAL (VideoToolbox) */
    IMAGO_NAL_ANNEXB = 1, /* 00 00 00 01 start code before each NAL (MediaCodec) */
} imago_nal_format;

/*
 * Two ways to reach the payload's MAVLink:
 * - Direct: payload_ip set (e.g. the Orus L at "192.168.55.1"); we send to payload_ip:payload_port.
 * - Listen: payload_ip NULL or "" (e.g. through a Herelink ground unit, which forwards MAVLink to
 *   its Wi-Fi clients). We bind local_port and reply to whoever sends us MAVLink first.
 *
 * Video is independent of MAVLink: rtsp_url can point at the Orus L or at a Herelink stream such
 * as "rtsp://192.168.43.1:8554/fpv_stream".
 */
typedef enum imago_gimbal_protocol {
    IMAGO_GIMBAL_PROTOCOL_V2 = 0, /* GIMBAL_DEVICE_SET_ATTITUDE, as the Gremsy SDK sends it */
    IMAGO_GIMBAL_PROTOCOL_V1 = 1, /* MAV_CMD_DO_MOUNT_CONTROL (older MAVLink gimbal protocol) */
    /* Through the autopilot's gimbal manager (MAVLink gimbal protocol v2, e.g. PX4 with
       MNT_MODE_IN/OUT = MAVLink v2): GIMBAL_MANAGER_SET_ATTITUDE, accepted only once this
       session holds primary control (imago_gimbal_take_control). */
    IMAGO_GIMBAL_PROTOCOL_MANAGER = 2,
} imago_gimbal_protocol;

/* Who holds primary control of the gimbal manager (GIMBAL_MANAGER_STATUS). */
typedef enum imago_gimbal_control {
    IMAGO_GIMBAL_CONTROL_UNKNOWN = 0,  /* no manager heard */
    IMAGO_GIMBAL_CONTROL_THIS_APP = 1,
    IMAGO_GIMBAL_CONTROL_OTHER = 2,    /* the autopilot itself, a GCS... see the ids */
    IMAGO_GIMBAL_CONTROL_NOBODY = 3,
} imago_gimbal_control;

typedef struct imago_config {
    const char* payload_ip;      /* IPv4 of the MAVLink peer, or NULL/"" for listen mode. */
    uint16_t payload_port;       /* MAVLink UDP port on the peer. 0 = 14566. */
    uint16_t local_port;         /* Local MAVLink UDP port. 0 = payload_port (direct) or
                                    14550 (listen, the port Herelink forwards to). */
    uint8_t system_id;           /* Our MAVLink system ID. 0 = 1. */
    uint8_t component_id;        /* Our MAVLink component ID. 0 = 193 (ONBOARD_COMPUTER3). */
    const char* rtsp_url;        /* Used as given. NULL or "" = use the URL the payload announces. */
    bool rtsp_use_payload_host;  /* For announced URLs only: replace their host with payload_ip. */
    bool auto_start_video;       /* Start video as soon as a URL is known. */
    imago_rtsp_transport rtsp_transport;
    imago_nal_format nal_format;
    uint32_t link_timeout_ms;    /* Link is down after this long without a heartbeat. 0 = 3000. */
    uint32_t gimbal_rate_hz;     /* Resend rate for gimbal rate commands. 0 = 30. */
    uint32_t command_timeout_ms; /* Minimum wait for an ACK before resending. 0 = 500. The wait
                                    grows to 2 x measured round trip + 100 ms on slow links. */
    uint8_t command_retries;     /* Resends after the first attempt. 0 = 3. */
    imago_gimbal_protocol gimbal_protocol; /* How rate and angle commands are sent. */
    /* Video lag guard. Lag is how much later than its own pace the stream arrives, i.e. time
       spent waiting in a queue (sender, datalink, Wi-Fi or socket). When every frame for 2 s
       is at least video_max_lag_ms late, the RTSP session is restarted to drop that queue. */
    bool video_resync_on_lag;
    uint32_t video_max_lag_ms;   /* 0 = 500. */
    /* Send a 1-byte datagram ~30 times a second to a discard port on the nearest hop,
       whether or not video runs. A phone or tablet's Wi-Fi radio dozes while the app sends
       nothing and then gets video and telemetry in bursts (an iPad: ~410 ms holds about twice
       a second, field test 2026-10-14); steady outgoing traffic keeps it awake. Default false.
       Where it goes: the MAVLink peer when the session listens for a ground unit's forwarding
       (that ground unit); otherwise the host the video comes from when rtsp_url, or the URL
       the camera announced, names a private IPv4 address (the travel router, the ground unit),
       so nothing crosses the radio link; otherwise the MAVLink peer. Never the stream's RTP or
       RTCP port: a first version sent RTCP there and the Herelink's server stalled the
       video. */
    bool wifi_keep_awake;
    uint16_t wifi_keep_awake_port; /* 0 = 9 (discard) */
    /* With payload_ip set, also listen on this UDP port for the aircraft's MAVLink as a ground
       unit forwards it (a Herelink: to 14550 of each of its clients). The payload's own link
       never carries it, so without this a session by address has no imago_state.vehicle_*
       (no aircraft on a map) and none of it in a recording. From that stream the autopilot's
       telemetry fills vehicle_*, and a detailed recording keeps every message that is not
       the payload's own (those come on the link) or this session's. Receive only: nothing is
       ever sent from this port. 0 = off, the default. Ignored in listen mode, where the link
       is that stream. If the port cannot be opened the session runs without it and says so
       once (IMAGO_EVENT_TELEMETRY_UNAVAILABLE). A ground station listening on the same port
       of this device would share it: each datagram reaches only one of the two. */
    uint16_t telemetry_port;
    /* Playout smoothing: up to this many ms of delay to show frames at their own pace when
       the link delivers them in bursts (see imago_video_frame.display_delay_ns). 0 = none,
       every frame at once (lowest latency). */
    uint32_t video_smoothing_ms;
    /* View buffer, for a screen that only watches: frames wait in the core and reach the
       platform at the stream's own pace, behind live by a delay that follows the link (the
       longest recent hold plus a margin, from 150 ms up to this many ms). Holds shorter than
       the delay do not show at all. While it is on, video_smoothing_ms is not used, the lag
       guard restarts the session only beyond this delay plus 500 ms, and after lost packets
       no picture is delivered until the next keyframe (a still picture instead of a damaged
       one). 0 = automatic: 1000 in a view_only session, none otherwise, so a session that
       steers the gimbal keeps showing every frame at once. At most 2000. */
    uint32_t video_buffer_ms;
    /* The payload's web settings server (imago_web_*): host, NULL or "" = payload_ip, and port,
       0 = 8000. */
    const char* web_host;
    uint16_t web_port;
    /* A viewer: video, telemetry, tracking and detections as usual, but no command ever goes to
       the payload, the gimbal or the autopilot's gimbal manager. Every function that would send
       one (gimbal, head tracking, camera, zoom, tracking, range finder, IR, stream, the web
       page's isotherm and restart, media delete and storage) does nothing and returns 0, so a
       second screen cannot take the gimbal from the operator by mistake. Requests that only
       read (status, settings, the web page, media lists and downloads) still go. Default
       false. */
    bool view_only;
} imago_config;

/* Fills cfg with defaults. payload_ip stays NULL and must be set by the caller. */
void imago_config_init(imago_config* cfg);

/* ------------------------------------------------------------------------------------------ */
/* Video                                                                                       */
/* ------------------------------------------------------------------------------------------ */

typedef enum imago_codec {
    IMAGO_CODEC_UNKNOWN = 0,
    IMAGO_CODEC_H264 = 1,
    IMAGO_CODEC_H265 = 2,
} imago_codec;

/* One access unit (one picture). Pointers are valid only during the callback. */
typedef struct imago_video_frame {
    imago_codec codec;
    const uint8_t* data; /* NAL units in the configured imago_nal_format, parameter sets removed */
    size_t size;
    /* Latest parameter sets, raw NAL units without start code or length prefix.
       vps is only set for H.265. */
    const uint8_t* vps;
    size_t vps_size;
    const uint8_t* sps;
    size_t sps_size;
    const uint8_t* pps;
    size_t pps_size;
    bool parameter_sets_changed; /* The decoder must be (re)configured before this frame. */
    bool keyframe;               /* IDR (H.264) or IRAP (H.265) picture. */
    bool corrupt;                /* Packets were lost; the picture may show artifacts. */
    uint32_t rtp_timestamp;      /* 90 kHz clock */
    uint32_t frame_number;       /* Increments for every delivered frame. */
    int64_t receive_time_ns;     /* Monotonic time when the frame's last packet arrived. */
    /* Show the picture this long after receive_time_ns (0 = at once). Non-zero only with
       video_smoothing_ms: frames that arrived together in a burst are spread back to the
       stream's own pace, within that delay; a frame later than it is shown at once. With the
       view buffer (video_buffer_ms) the frame is handed over shortly before its turn, and
       this is the whole time it spent waiting plus what is left of it. */
    int64_t display_delay_ns;
} imago_video_frame;

typedef void (*imago_video_frame_fn)(const imago_video_frame* frame, void* user);

/* Platform layers report their own stages so the HUD shows the full app-side latency.
   Times are monotonic nanoseconds on the same clock as imago_now_ns(). */
void imago_report_frame_presented(imago_session* session, int64_t receive_time_ns,
                                  int64_t decoded_time_ns, int64_t presented_time_ns);

/* Monotonic clock used for every *_ns value in this API. */
int64_t imago_now_ns(void);

/* ------------------------------------------------------------------------------------------ */
/* Events                                                                                      */
/* ------------------------------------------------------------------------------------------ */

typedef enum imago_event_type {
    IMAGO_EVENT_LINK_UP = 1,
    /* result = 0: the payload's heartbeats stopped. result = IMAGO_ERR_SOCKET: the MAVLink
       socket failed (text says so); the session opens it again on its own and LINK_UP follows
       when the payload answers. */
    IMAGO_EVENT_LINK_DOWN = 2,
    IMAGO_EVENT_VIDEO_STARTED = 3,    /* text = URL, code = transport (imago_rtsp_transport) */
    IMAGO_EVENT_VIDEO_STOPPED = 4,
    IMAGO_EVENT_VIDEO_ERROR = 5,      /* text = reason; the core retries on its own */
    IMAGO_EVENT_COMMAND_RESULT = 6,   /* request_id, code = MAV_CMD, result */
    IMAGO_EVENT_PARAM_RESULT = 7,     /* request_id, text = param id, result */
    IMAGO_EVENT_STREAM_URI = 8,       /* text = URL announced by the payload, code = stream id */
    IMAGO_EVENT_STATUS_TEXT = 9,      /* text = message from the payload, code = severity */
    IMAGO_EVENT_VIDEO_RESYNC = 10,    /* code = lag in ms; the session restarts right after */
    IMAGO_EVENT_CAMERA_PARAM = 11,    /* text = param id, code = its value: read, or accepted */
    /* The payload acknowledged a command this session did not send, i.e. someone else
       commands it (the autopilot, a GCS). code = MAV_CMD, result = MAV_RESULT,
       text = "<target sys>/<target comp>" of the acknowledgement: who sent it. */
    IMAGO_EVENT_FOREIGN_COMMAND = 12,
    /* The EO zoom moved while this session had not zoomed for a few seconds.
       text = "<from>x -> <to>x", code = new level x 10. */
    IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY = 13,
    /* The payload accepted a tracking command (track a point, or stop) but 1.5 s after the
       acknowledgement its tracker had not followed: still tracking after a stop, or not
       tracking near the point asked for (field test 2026-10-15). A later tracking command
       replaces the check. text = "track" or "stop", code = the tracking state reported
       (imago_tracking_state). */
    IMAGO_EVENT_TRACKING_IGNORED = 14,
    /* A web settings request finished (imago_web_*). request_id, code = HTTP status (0: no
       answer), result = IMAGO_RESULT_ACCEPTED, IMAGO_RESULT_TIMEOUT (no answer) or
       IMAGO_RESULT_FAILED, text = what failed. After a read or a change the values are in
       imago_web_get_ir_settings. */
    IMAGO_EVENT_WEB_RESULT = 15,
    /* A media request finished (imago_media_*). request_id, code = imago_media_op,
       result = IMAGO_RESULT_ACCEPTED, IMAGO_RESULT_TIMEOUT (no answer), IMAGO_RESULT_FAILED or
       IMAGO_RESULT_CANCELLED, text = the file name, or what failed for a listing. The list and
       the transfer progress are in imago_media_get_state and imago_media_get_files. */
    IMAGO_EVENT_MEDIA_RESULT = 16,
    /* imago_config.telemetry_port could not be opened: the session runs without the aircraft's
       forwarded telemetry. code = the port, text = why. */
    IMAGO_EVENT_TELEMETRY_UNAVAILABLE = 17,
} imago_event_type;

/* Gimbal pan travel (Orus L: +-320) and where imago_state.gimbal_pan_near_limit starts. */
#define IMAGO_GIMBAL_PAN_LIMIT_DEG 320.0f
#define IMAGO_GIMBAL_PAN_WARN_DEG 290.0f

/* result values for COMMAND_RESULT and PARAM_RESULT */
#define IMAGO_RESULT_ACCEPTED 0  /* MAV_RESULT_ACCEPTED / PARAM_ACK_ACCEPTED */
#define IMAGO_RESULT_TIMEOUT (-1) /* No acknowledgement after every retry */
#define IMAGO_RESULT_FAILED 4     /* MAV_RESULT_FAILED; also a web request the server refused */
#define IMAGO_RESULT_CANCELLED 6  /* MAV_RESULT_CANCELLED; also a download cancelled here */
/* Any other value is the MAV_RESULT or PARAM_ACK code returned by the payload. */

typedef struct imago_event {
    imago_event_type type;
    uint32_t request_id;
    uint32_t code;
    int32_t result;
    const char* text; /* Valid only during the callback. May be NULL. */
} imago_event;

typedef void (*imago_event_fn)(const imago_event* event, void* user);

/* ------------------------------------------------------------------------------------------ */
/* State snapshot                                                                              */
/* ------------------------------------------------------------------------------------------ */

#define IMAGO_MAX_DETECTIONS 20

typedef enum imago_gimbal_mode {
    IMAGO_GIMBAL_MODE_UNKNOWN = -1,
    IMAGO_GIMBAL_MODE_OFF = 0,
    IMAGO_GIMBAL_MODE_LOCK = 1,
    IMAGO_GIMBAL_MODE_FOLLOW = 2,
    IMAGO_GIMBAL_MODE_MAPPING = 3,
    IMAGO_GIMBAL_MODE_RESET = 4,
} imago_gimbal_mode;

typedef enum imago_view_source {
    IMAGO_VIEW_EO_IR = 0, /* EO with IR picture-in-picture */
    IMAGO_VIEW_EO = 1,
    IMAGO_VIEW_IR = 2,
    IMAGO_VIEW_IR_EO = 3, /* IR with EO picture-in-picture */
    IMAGO_VIEW_SYNC = 4,
    IMAGO_VIEW_SIDE_BY_SIDE = 6,
} imago_view_source;

/* EO zoom mode (camera setting C_V_ZM_MODE). */
typedef enum imago_zoom_mode {
    IMAGO_ZOOM_MODE_UNKNOWN = -1,
    IMAGO_ZOOM_MODE_COMBINED = 0,          /* optical, then digital up to 300x */
    IMAGO_ZOOM_MODE_SUPER_RESOLUTION = 2,  /* up to 25x */
} imago_zoom_mode;

/* Above this EO zoom level the camera magnifies digitally. */
#define IMAGO_EO_ZOOM_OPTICAL_MAX 25.0f

typedef enum imago_tracker_function {
    IMAGO_TRACKER_OBJECT_TRACKING = 0,
    IMAGO_TRACKER_OBJECT_DETECTION = 1,
} imago_tracker_function;

typedef enum imago_tracking_mode {
    IMAGO_TRACKING_STOP = 0,
    IMAGO_TRACKING_ACTIVE = 1,
    IMAGO_TRACKING_EAGLE_EYE = 2,
} imago_tracking_mode;

typedef enum imago_tracking_state {
    IMAGO_TRACKING_IDLE = 0,
    IMAGO_TRACKING_TRACKED = 1,
    IMAGO_TRACKING_LOST = 2,
} imago_tracking_state;

/* The radio link's state, from the Herelink's RADIO_STATUS (imago_state.radio_level). Ordered
   from better to worse up to CRITICAL. The SNR anticipates a cut better than the RSSI: it fell
   to about 0 dB before each loss of the 2026-11-17 flight. -99 dBm is the Herelink's
   sensitivity at 20 MHz (some 3 dB less at 10 MHz). A pause of 3-4 s in RADIO_STATUS happens
   in every flight and means nothing on its own; over 5 s it is lost. */
typedef enum imago_radio_level {
    IMAGO_RADIO_UNKNOWN = 0,  /* no RADIO_STATUS heard in this session */
    IMAGO_RADIO_GOOD = 1,
    IMAGO_RADIO_WEAK = 2,     /* SNR under IMAGO_RADIO_WEAK_SNR_DB */
    IMAGO_RADIO_CRITICAL = 3, /* SNR under IMAGO_RADIO_CRITICAL_SNR_DB or RSSI under
                                 IMAGO_RADIO_CRITICAL_RSSI_DBM */
    IMAGO_RADIO_LOST = 4,     /* heard before, nothing for IMAGO_RADIO_LOST_MS */
} imago_radio_level;

#define IMAGO_RADIO_WEAK_SNR_DB 6
#define IMAGO_RADIO_CRITICAL_SNR_DB 3
#define IMAGO_RADIO_CRITICAL_RSSI_DBM (-99)
#define IMAGO_RADIO_LOST_MS 5000

/* Normalized image rectangle: (0, 0) top-left, (1, 1) bottom-right. */
typedef struct imago_rect {
    float x, y, w, h;
} imago_rect;

typedef struct imago_detection {
    imago_rect box;
    uint16_t track_id; /* 0 = not tracked yet */
    uint8_t class_id;  /* COCO-80 index on the EO camera */
    float confidence;  /* 0..1 */
} imago_detection;

typedef struct imago_state {
    /* Link */
    bool link_up;
    char mavlink_peer[24]; /* "ip:port" we exchange MAVLink with, "" until known */
    int64_t last_heartbeat_ns;
    uint8_t payload_system_id;
    uint8_t camera_component_id;
    uint8_t gimbal_component_id;
    uint32_t mavlink_rx_messages;
    uint32_t mavlink_tx_messages;
    /* Bad CRC plus sequence gaps. Through a router (Herelink, an autopilot) the gaps also count
       messages the router chose not to forward, so treat it as a trend, not as radio loss. */
    uint32_t mavlink_rx_dropped;
    /* Messages taken from imago_config.telemetry_port (the forwarded stream, without the
       payload's own); 0 while that port is off or nothing reaches it. */
    uint32_t mavlink_telemetry_messages;
    float command_rtt_ms_last;
    float command_rtt_ms_avg;
    uint32_t commands_pending;

    /* Payload identity (from COMPONENT_INFORMATION_BASIC) */
    char model_name[32];
    char software_version[24];
    char serial_number[32];

    /* Gimbal. Roll and pitch are relative to the horizon. */
    bool gimbal_valid;
    float gimbal_roll_deg;
    float gimbal_pitch_deg;
    imago_gimbal_mode gimbal_mode;
    /* Gimbal manager primary control (imago_gimbal_control) and who holds it. */
    int32_t gimbal_control;
    uint8_t gimbal_control_system;
    uint8_t gimbal_control_component;
    /* Yaw relative to the vehicle's nose, -180..180, positive to the right. Not valid when
       the gimbal reports yaw relative to North and the vehicle heading is unknown. */
    bool gimbal_yaw_valid;
    float gimbal_yaw_deg;
    /* Yaw relative to North, 0..360. Needs the vehicle heading or a North-referenced gimbal. */
    bool gimbal_yaw_north_valid;
    float gimbal_yaw_north_deg;
    /* Pan: the yaw relative to the nose followed across +-180, so it shows how far along its
       mechanical travel the gimbal is (Orus L: +-IMAGO_GIMBAL_PAN_LIMIT_DEG). The gimbal
       reports wrapped angles, so this assumes it sat within +-180 when first seen; any pass
       through the front +-30 (e.g. a recentre) or a reading past the travel corrects it.
       Not valid until the gimbal is seen, or when its attitude stops. near_limit from
       IMAGO_GIMBAL_PAN_WARN_DEG, with hysteresis. */
    bool gimbal_pan_valid;
    float gimbal_pan_deg;
    bool gimbal_pan_near_limit;

    /* Vehicle heading, 0..360 from North: from the gimbal (delta_yaw) or from the autopilot's
       ATTITUDE when its telemetry shares the link (Herelink forwarding). */
    bool vehicle_heading_valid;
    float vehicle_heading_deg;
    /* The aircraft's own telemetry, from the autopilot when it shares the link (Herelink
       forwarding); each is valid while its message arrived within the last 3 s (the battery
       10 s: SYS_STATUS came every 3 s in the flight of 2026-11-13).
       Altitude above home (GLOBAL_POSITION_INT.relative_alt), speeds from VFR_HUD (airspeed
       0 on a vehicle without the sensor), battery from SYS_STATUS (percent -1 when the
       autopilot does not estimate it). */
    bool vehicle_altitude_valid;
    float vehicle_altitude_m;
    /* Where the aircraft is (GLOBAL_POSITION_INT lat / lon; 0, 0 is "no fix" and not valid). */
    bool vehicle_position_valid;
    double vehicle_lat_deg;
    double vehicle_lon_deg;
    bool vehicle_speed_valid;
    float vehicle_groundspeed_mps;
    float vehicle_airspeed_mps;
    bool vehicle_battery_valid;
    float vehicle_battery_v;
    int32_t vehicle_battery_percent;

    /* The radio link, from RADIO_STATUS of the Herelink's radio (42/68, every 0.6 s), on the
       payload's link or the forwarded telemetry (imago_config.telemetry_port). Valid while one
       arrived within IMAGO_RADIO_LOST_MS. RSSI and noise in dBm, SNR = RSSI - noise in dB.
       radio_level is an imago_radio_level: worse at once, better only after 3 s, so a single
       better reading does not clear a warning. */
    bool radio_valid;
    int32_t radio_rssi_dbm;
    int32_t radio_noise_dbm;
    int32_t radio_snr_db;
    int32_t radio_level;

    /* Camera */
    int32_t view_source;    /* imago_view_source, -1 unknown */
    int32_t camera_mode;    /* imago_camera_mode, -1 unknown */
    float eo_zoom_level;    /* x, 0 unknown */
    int32_t eo_zoom_mode;   /* imago_zoom_mode */
    float eo_zoom_max;      /* top of the EO zoom range in the current mode, 0 unknown */
    float ir_zoom_level;    /* x, 0 unknown */
    float eo_hfov_deg;      /* 0 unknown */
    bool recording;
    uint32_t recording_time_ms;
    int32_t image_count;
    bool storage_valid;
    float storage_total_mib;
    float storage_available_mib;

    /* Laser rangefinder */
    bool lrf_valid;
    float lrf_range_m;

    /* Tracking */
    int32_t tracking_mode;  /* imago_tracking_mode as reported by the payload */
    int32_t tracking_state; /* imago_tracking_state */
    bool tracking_box_valid;
    imago_rect tracking_box;

    /* AI detection: cleared 1.5 s after the last packet */
    uint32_t detection_frame;
    uint8_t detection_count;
    imago_detection detections[IMAGO_MAX_DETECTIONS];

    /* IR temperature statistics of the whole IR picture, degrees Celsius */
    bool ir_temp_valid;
    float ir_temp_max_c;
    float ir_temp_min_c;
    float ir_temp_mean_c;
    /* IR camera, from the payload's data stream; -1 until reported. ir_camera_type is the raw
       sensor type (2 on our Orus L, its G1 core; see imago_ir_palette_name); ir_palette the
       C_T_PALETTE index; ir_ffc_mode 0 manual, 1 auto. */
    int32_t ir_camera_type;
    int32_t ir_palette;
    int32_t ir_ffc_mode;

    /* Where the camera points, as the payload works it out (its OSD's TARGET line, from the
       laser range, the gimbal attitude and the GPS position it gets from the autopilot).
       target_valid while the payload reports a position other than 0, 0 within the last 3 s.
       The payload sends 32-bit floats: about 1 m of resolution. */
    bool target_valid;
    double target_lat_deg;
    double target_lon_deg;
    float target_alt_m; /* as the payload reports it (its OSD's ALT) */

    /* Video */
    bool video_active;
    imago_codec video_codec;
    int32_t video_transport; /* imago_rtsp_transport actually in use */
    float video_fps;
    float video_bitrate_kbps;
    uint32_t video_packets_received;
    uint32_t video_packets_lost;
    uint32_t video_packets_late; /* Arrived after their frame was delivered: dropped */
    uint32_t video_frames_delivered;
    uint32_t video_frames_corrupt;
    float video_jitter_ms;
    float video_frame_transfer_ms; /* p95 first -> last packet of a frame: sender and network */
    /* Time between consecutive frames arriving, last 2 s: p95 and max. About one frame period
       on a smooth link; a burst shows as gaps of several periods. */
    float video_frame_gap_p95_ms;
    float video_frame_gap_max_ms;
    /* App-side latency, p95 over the last 2 s (0 = no data yet) */
    float latency_assembly_ms; /* last packet of a frame -> frame delivered to the platform */
    float latency_decode_ms;   /* delivered -> decoded (reported by the platform) */
    float latency_present_ms;  /* last packet -> on screen (reported by the platform) */
    /* Lag: how much later than the stream's own pace frames arrive (lowest value over the last
       second, so short bursts do not count). Grows when a queue builds up anywhere upstream. */
    float video_lag_ms;
    uint32_t video_resyncs;    /* Sessions restarted by the lag guard. */
    /* View buffer (imago_config.video_buffer_ms): how far behind live pictures are shown now.
       0 = no buffer. */
    float video_buffer_delay_ms;
    /* Time between the last two keyframes, by the sender's clock (0 = fewer than two so far).
       How long a picture stays damaged, or still with the view buffer, after lost packets. */
    float video_keyframe_interval_ms;

    /* Who the gimbal takes its mode from: the camera setting GB_FW_FLAG of payload software
       v307.54 and later. 0 the autopilot, 1 an onboard computer, 2 SBUS; -1 not read (older
       software, or a forwarded link, where the camera's settings go unanswered). With 0 the
       gimbal obeys this app's rates and angles sent to it directly but ignores its modes and
       recentre: imago_gimbal_set_mode then ends in a PARAM_RESULT with result 2 after 2 s.
       Through the autopilot's gimbal manager, lock, follow and recentre work. */
    int32_t gimbal_control_flags;

    /* Head tracking (imago_head_track_*) */
    int32_t head_track_mode;         /* imago_head_track_mode */
    bool head_track_pose_fresh;      /* a pose arrived within pose_timeout_ms */
    /* Commands are going to the gimbal: mode on, pose fresh, gimbal attitude known and the
       payload's tracker not holding it. */
    bool head_track_following;
    bool head_track_held_by_tracker; /* the payload tracks a target: head tracking waits */
    /* Where the head points, in the gimbal's terms (pitch to the horizon, yaw to the nose),
       after the offset, limits and smoothing. */
    float head_track_target_pitch_deg;
    float head_track_target_yaw_deg;
    float head_track_error_deg;      /* largest of the pitch and yaw errors, gimbal -> target */
    /* RATE mode safety (see imago_head_track_config.invert_*): why the loop stopped itself,
       imago_head_track_fault; cleared by switching the mode or a recentre. */
    int32_t head_track_fault;
    /* The direction the rate of each axis is sent with, after the loop checked it against
       the attitude the gimbal reports (field test 2026-11-09: a plain loop ran to the stop). */
    bool head_track_pitch_inverted;
    bool head_track_yaw_inverted;
    /* Degrees of gimbal per degree of head right now (zoom_compensation and the zoom): 1
       without scaling. */
    float head_track_scale;
    bool head_track_held;            /* imago_head_track_hold: the clutch is holding the gimbal */
    /* "Auto Speed" on the payload's web GIMBAL page (/setup-gimbal): -1 not read yet, 0 off,
       1 on. With it on, software v307.54 divides the rate asked by the zoom (bench 2026-12-22);
       older software turned at about a quarter of it (2026-10-27/28).
       Read on its own when the link comes up and every 30 s, like a browser. */
    int32_t gimbal_auto_speed;
} imago_state;

/* ------------------------------------------------------------------------------------------ */
/* Session                                                                                     */
/* ------------------------------------------------------------------------------------------ */

/* Returns NULL if cfg is invalid. Callbacks may be NULL. Nothing runs until start. */
imago_session* imago_session_create(const imago_config* cfg, imago_event_fn on_event,
                                    imago_video_frame_fn on_video_frame, void* user);

/* Opens the MAVLink socket and starts the core threads. 0 on success, negative on error. */
int imago_session_start(imago_session* session);

/* Stops all threads and closes sockets. The gimbal receives a zero-rate command first. */
void imago_session_stop(imago_session* session);

/* Records every MAVLink message the session sends and receives to a telemetry log: each
   record is 8 bytes of big-endian microseconds since 1970 followed by the raw packet, the
   .tlog format QGroundControl, MAVExplorer and pymavlink read. Disk writes happen on their
   own thread, never on the control path. Replaces a recording in progress.
   0, or IMAGO_ERR_INVALID_ARG if the file cannot be created. */
int imago_session_start_recording(imago_session* session, const char* path);
/* Flushes and closes the recording, if any. 0, or IMAGO_ERR_SOCKET if part of it could not be
   written (full disk) or was dropped because the disk fell behind. */
int imago_session_stop_recording(imago_session* session);

/* How much a recording keeps. FULL (the default): every message in and out, plus the app's
   own measurements once a second (video, latencies, link gaps) as NAMED_VALUE_FLOAT, for
   debugging the link. COMPACT: only the payload's messages and ours to it; commands, their
   answers, settings and status texts in full, every other stream (attitude, data values such
   as the target position, setpoints) once a second, and no app measurements. Takes effect at
   once, also on a recording in progress. */
typedef enum {
    IMAGO_RECORDING_FULL = 0,
    IMAGO_RECORDING_COMPACT = 1,
} imago_recording_detail;
void imago_session_set_recording_detail(imago_session* session, imago_recording_detail detail);

/* Stops the session if needed and frees it. */
void imago_session_destroy(imago_session* session);

void imago_session_get_state(imago_session* session, imago_state* out);

/* Starts video now. url = NULL uses the configured or announced URL. 0 on success. */
int imago_video_start(imago_session* session, const char* url);
void imago_video_stop(imago_session* session);

/* ------------------------------------------------------------------------------------------ */
/* Commands. Each returns a request ID (> 0) reported later in a *_RESULT event, or 0 if it    */
/* could not be sent (session stopped, invalid argument).                                      */
/* ------------------------------------------------------------------------------------------ */

/* Gimbal rate in degrees per second. Sent immediately, then repeated at gimbal_rate_hz while
   non-zero. Setting both to zero sends a stop three times. Returns nothing: rate commands are
   not acknowledged by the payload. */
void imago_gimbal_set_rate(imago_session* session, float pitch_dps, float yaw_dps);

/* Absolute attitude: pitch -90..90, yaw -180..180 degrees. Not acknowledged; returns 1 if sent.
   The Orus L ignores exactly 0/0 (the identity quaternion); use IMAGO_GIMBAL_MODE_RESET. */
uint32_t imago_gimbal_set_angle(imago_session* session, float pitch_deg, float yaw_deg);

/* Gimbal mode through the payload's GB_MODE setting (PARAM_RESULT follows), in every gimbal
   protocol. GB_MODE is acknowledged about 2 s late, so it is resent only after 3 s. RESET
   (recentre) is sent once and is accepted as soon as the gimbal reports NEUTRAL or points at
   the nose, whatever the acknowledgement does. */
uint32_t imago_gimbal_set_mode(imago_session* session, imago_gimbal_mode mode);

/* Switches how gimbal rate and angle commands are sent, while running. */
void imago_gimbal_set_protocol(imago_session* session, imago_gimbal_protocol protocol);

/* Fine aim: joystick rates (imago_gimbal_set_rate) under floor_dps on both axes become angle
   setpoints, every gimbal period, from a target that starts where the gimbal points and moves
   at the rate asked, open loop (tilt -90..+40, yaw to the nose within +-179.5). The yaw sent
   adds MOUNT_ORIENTATION's (yaw_absolute - yaw): the Orus L takes an angle's yaw in that frame.
   It lets go only past 1.25 x floor_dps. Right after a rate the gimbal obeys, it stops the
   gimbal and starts once the gimbal reports it still (1.5 s at most). Letting go holds the
   angle at least 1.2 s, then sends three zero rates, so the last setpoint is a stop.
   0 (the default) turns it off. Not with IMAGO_GIMBAL_PROTOCOL_V1, whose angles the Orus L
   refuses. The Orus L ignores rates under about 2 deg/s and follows slow angle setpoints
   smoothly (ground tests 2026-11-09, docs/protocol/orus-l.md), so 2 suits it. */
void imago_gimbal_set_fine_aim(imago_session* session, float floor_dps);
/* Takes (true) or gives back (false) primary control of the autopilot's gimbal manager with
   MAV_CMD_DO_GIMBAL_MANAGER_CONFIGURE, as one tracked command. Needed with
   IMAGO_GIMBAL_PROTOCOL_MANAGER; the session also gives control back when it stops. */
uint32_t imago_gimbal_take_control(imago_session* session, bool take);

/* Head tracking --------------------------------------------------------------------------- */

/* The gimbal follows the operator's head (a VR headset): the app feeds the headset's pose,
   the core aims the gimbal at it. Everything protocol-related stays here; the app only
   supplies poses and the operator's switches.

   ANGLE (use this with the Orus L): an open-loop stream of attitude setpoints, one per
   gimbal period while the head moves and one every 500 ms while it holds. The setpoint
   trails the smoothed head with a slack of deadband_deg / 2 and no faster than max_rate_dps;
   its yaw goes out plus (yaw_absolute - yaw) from MOUNT_ORIENTATION, the frame the Orus L
   takes angles in, and exactly 0/0 is nudged, since the Orus L ignores it. Angles stepped
   every 1/30 s were followed exactly and smoothly (ground tests 2026-11-09, 2026-11-10,
   docs/protocol/orus-l.md). Not with IMAGO_GIMBAL_PROTOCOL_V1, whose angles the Orus L
   refuses (IMAGO_HEAD_TRACK_FAULT_NO_ANGLES).
   RATE: a closed loop on the attitude the gimbal reports, streaming a rate proportional to
   the error (gain, saturated at max_rate_dps, zero within deadband_deg) through the joystick's
   path. For gimbals that take no angles. The Orus L starts a rate ~0.6 s late and coasts
   ~0.7 s after a stop (2026-10-28), so the loop is only stable at a low gain: with the first
   default of 3 it ran past the head's angle to the stops (Quest tests 2026-11-09 and
   2026-11-10); the default is now 0.6, slow but stable, and rates under the gimbal's floor
   of ~2 deg/s are ignored by it, so it settles a few degrees short. It needs the gimbal's
   yaw relative to the nose (imago_state.gimbal_yaw_valid); until then nothing is sent.

   Switching on captures an offset so the gimbal does not jump: where the head points now
   maps to where the gimbal points now (0/0 if the attitude is unknown yet).
   imago_head_track_recentre maps the head's current direction to the nose and the horizon.
   While on, imago_gimbal_set_rate (a joystick) does not fight it: it shifts that offset at
   the rate given (a trim), so the operator can look at the screen and still aim a little to
   one side. The mode is kept while poses stop (a headset taken off): after pose_timeout_ms
   the gimbal is stopped and following resumes with the next pose. While the payload's
   tracker holds a target (tracking active or tracked), head tracking waits. Switching off
   stops the gimbal (a zero rate is the last word, also to a gimbal manager, which keeps
   resending its last setpoint) and leaves it where it is. */
typedef enum imago_head_track_mode {
    IMAGO_HEAD_TRACK_OFF = 0,
    IMAGO_HEAD_TRACK_RATE = 1,
    IMAGO_HEAD_TRACK_ANGLE = 2,
} imago_head_track_mode;

typedef struct imago_head_track_config {
    float gain_dps_per_deg;   /* RATE: rate asked per degree of error. 0 = 0.6. */
    float max_rate_dps;       /* RATE: saturation. ANGLE: how fast the setpoint moves. 0 = 90. */
    float deadband_deg;       /* RATE: no command within this error. ANGLE: twice the slack
                                 between the head and the setpoint. 0 = 0.7. */
    uint32_t smoothing_ms;    /* Time constant of the pose filter, first order. 0 = 80. */
    float pitch_min_deg;      /* Target pitch limits, to the horizon. 0 and 0 = -90..40, the */
    float pitch_max_deg;      /*   Orus L's tilt travel. */
    float yaw_range_deg;      /* Target yaw within +-this of the nose. 0 = 150: never the far
                                 side of the pan travel (+-320) through the +-180 wrap. */
    uint32_t pose_timeout_ms; /* The gimbal is stopped this long after the last pose. 0 = 500. */
    /* RATE mode: start with the rate of this axis reversed. The loop checks the convention
       itself: once the gimbal has moved 2 degrees under a steady command, the direction the
       reported attitude moved in decides the sign for the rest of the session (a first Quest
       test on the Orus L, 2026-11-09, ran pitch and yaw to the stops, cause not
       established, so the convention is no longer taken on trust). These only choose which
       way the first 2 degrees go. */
    bool invert_pitch;
    bool invert_yaw;
    /* How much less the gimbal turns per degree of head as the camera zooms in: the head's
       motion is scaled by zoom^-zoom_compensation (the EO zoom level), like the joystick's
       rates in the apps. 0 (the default): the gimbal turns what the head turns at any zoom;
       1: the picture moves across the screen the same for a given head turn at any zoom
       (10 degrees of head at 10x are 1 degree of gimbal). A first flight-like test with a
       headset (2026-11-11) found unscaled head moves far too wide when zoomed in. The scale
       changes with the zoom without moving the gimbal; after it, straight ahead is no longer
       the nose until a recentre. Unlike the joystick's, it applies with Auto Speed on too:
       that setting scales rates, and these are angles. */
    float zoom_compensation;
} imago_head_track_config;

/* Why RATE mode stopped driving the gimbal (imago_state.head_track_fault). */
typedef enum imago_head_track_fault {
    IMAGO_HEAD_TRACK_FAULT_NONE = 0,
    /* RATE: a rate was asked for 3 s and the reported attitude did not move half a degree.
       ANGLE: the gimbal stayed 15 degrees from the setpoint for 6 s. No command reaches the
       gimbal (no control of the gimbal manager, motors off), or its attitude does not arrive. */
    IMAGO_HEAD_TRACK_FAULT_NO_MOTION = 1,
    /* The error grew 15 degrees past where the command started: the gimbal moved away from
       the target. The loop stops before the mechanical stop does. */
    IMAGO_HEAD_TRACK_FAULT_RAN_AWAY = 2,
    /* ANGLE mode with IMAGO_GIMBAL_PROTOCOL_V1: the Orus L refuses DO_MOUNT_CONTROL angles. */
    IMAGO_HEAD_TRACK_FAULT_NO_ANGLES = 3,
} imago_head_track_fault;

/* Fills cfg with zeros: every field at its default. */
void imago_head_track_config_init(imago_head_track_config* cfg);
/* Applies the configuration, also while head tracking is on. NULL = defaults. */
void imago_head_track_configure(imago_session* session, const imago_head_track_config* cfg);
void imago_head_track_set_mode(imago_session* session, imago_head_track_mode mode);
/* A clutch: while held (true) the gimbal is stopped and stays where it is, whatever the head
   does; letting go (false) resumes from where the head and the gimbal are then, with no jump,
   as switching on does. For an operator who wants to look around, or rest the neck, without
   moving the camera. imago_state.head_track_held says so. */
void imago_head_track_hold(imago_session* session, bool hold);
/* The head's current direction becomes pitch 0 (horizon) and yaw 0 (the nose). */
void imago_head_track_recentre(imago_session* session);
/* Where the head points: yaw positive to the right, pitch positive up, degrees. Called from
   the headset's tracking thread at its own rate; never blocks on the network. time_ns is the
   pose's time on the imago_now_ns clock, 0 = now. */
void imago_head_track_pose(imago_session* session, float yaw_deg, float pitch_deg, int64_t time_ns);
/* The same from the headset's orientation quaternion in an OpenXR reference space (right-
   handed, +X right, +Y up, -Z forward): the yaw and pitch of the direction it looks along. */
void imago_head_track_pose_quaternion(imago_session* session, float w, float x, float y, float z,
                                      int64_t time_ns);
/* The conversion imago_head_track_pose_quaternion uses, for apps that draw the same angles. */
void imago_head_track_angles_from_quaternion(float w, float x, float y, float z, float* yaw_deg,
                                             float* pitch_deg);

typedef enum imago_camera_mode {
    IMAGO_CAMERA_MODE_PHOTO = 0,
    IMAGO_CAMERA_MODE_VIDEO = 1,
} imago_camera_mode;

uint32_t imago_camera_set_mode(imago_session* session, imago_camera_mode mode);

/* Both switch the camera mode first when it is not already the right one. */
uint32_t imago_camera_take_photo(imago_session* session);
uint32_t imago_camera_set_recording(imago_session* session, bool recording);

/* direction: -1 zoom out (wide), 0 stop, 1 zoom in (tele) */
uint32_t imago_camera_zoom(imago_session* session, int direction);
/* Exact zoom level in x (1..25 optical, up to 300 combined), as one tracked command.
   Sent as a range zoom: the level becomes a percent of the current zoom mode's range. */
uint32_t imago_camera_zoom_to(imago_session* session, float level);
/* Range zoom as the camera takes it: percent 0..100 of the current mode's range. For checking
   how a camera maps the percent to a level. */
uint32_t imago_camera_zoom_range(imago_session* session, float percent);
/* The levels the camera steps through in a zoom mode (imago_zoom_mode; unknown = combined).
   Copies up to `capacity` into `out` and returns how many there are (24 combined, 13 super
   resolution). */
size_t imago_zoom_levels(int32_t zoom_mode, float* out, size_t capacity);
/* Exact zoom level from a control being dragged, snapped to the camera's nearest level and
   sent as its level setting (C_V_ZM_CB_LV / C_V_ZM_SR_LV). Not tracked: the core sends the latest level
   at most every 150 ms and repeats the final one once, so a lost or late command is replaced
   by a newer one instead of being retried after it. A continuous zoom cancels it. */
void imago_camera_zoom_target(imago_session* session, float level);

/* direction: -1 focus out, 0 stop, 1 focus in */
uint32_t imago_camera_focus(imago_session* session, int direction);
uint32_t imago_camera_autofocus(imago_session* session);

uint32_t imago_camera_set_view(imago_session* session, imago_view_source source);

/* Any camera setting by its param_id (see docs/protocol/orus-l.md), e.g. "C_T_PALETTE". */
uint32_t imago_camera_set_param(imago_session* session, const char* param_id, uint32_t value);
/* Asks the camera for a setting's current value; it arrives as IMAGO_EVENT_CAMERA_PARAM.
   Reads are queued and sent a few tens of ms apart, so a whole settings page can ask at once.
   A setting the camera does not know gets no answer. 0, or IMAGO_ERR_INVALID_ARG for an
   empty or over-long (> 16 chars) id, or IMAGO_ERR_STATE. */
int imago_camera_read_param(imago_session* session, const char* param_id);

/* Selects what the payload's tracker does: object tracking or AI detection. */
uint32_t imago_tracker_set_function(imago_session* session, imago_tracker_function function);

/* Any mode but stop makes a tracker that follows a target let go of it (payload software
   v307.54, even the mode it is in), and so does imago_tracker_set_function. */
uint32_t imago_tracking_set_mode(imago_session* session, imago_tracking_mode mode);

/* Activates the tracker and locks onto the object at the normalized point (x, y) with a box of
   normalized size (w, h). w or h <= 0 uses the payload's default box. */
uint32_t imago_tracking_start_at(imago_session* session, float x, float y, float w, float h);

/* Re-points the gimbal at the normalized point without tracking (Eagle Eye). */
uint32_t imago_tracking_point_at(imago_session* session, float x, float y);

uint32_t imago_tracking_stop(imago_session* session);

/* Laser rangefinder: 0 = 1 Hz, 1 = 4 Hz, 2 = 10 Hz, 3 = off */
uint32_t imago_lrf_set_mode(imago_session* session, uint32_t mode);

/* IR camera ------------------------------------------------------------------------------ */

/* Palettes the IR camera offers (C_T_PALETTE 0..IMAGO_IR_PALETTE_COUNT-1). Their names and
   look depend on the thermal core inside the payload: Gremsy lists two (F1 and G1). Our Orus L
   has the G1 (field check 2026-10-16), so every type uses the G1 list until a payload with the
   F1 reports its ir_camera_type value. */
#define IMAGO_IR_PALETTE_COUNT 10
/* English name for the palette, e.g. "Iron red"; "" for an index out of range. */
const char* imago_ir_palette_name(int32_t ir_camera_type, uint32_t index);
/* Approximate colours of the palette from cold to hot, 0xRRGGBB, for swatches and the
   temperature scale (not exact: the camera does not publish them). Copies up to `capacity`
   and returns how many there are (2..8), 0 for an index out of range. */
size_t imago_ir_palette_colors(int32_t ir_camera_type, uint32_t index, uint32_t* out_rgb,
                               size_t capacity);

/* Flat-field correction: recalibrates the IR sensor now (the picture freezes for a moment). */
uint32_t imago_ir_ffc(imago_session* session);
/* FFC automatic (the camera recalibrates by itself when it drifts) or manual (only on
   imago_ir_ffc). */
uint32_t imago_ir_set_ffc_mode(imago_session* session, bool automatic);

/* IR gain (camera setting C_T_G): high gain measures -50..150 C, low gain -50..550 C. */
#define IMAGO_IR_GAIN_HIGH 0
#define IMAGO_IR_GAIN_LOW 1
#define IMAGO_IR_GAIN_HIGH_MAX_C 150.0f
#define IMAGO_IR_GAIN_LOW_MAX_C 550.0f

/* Isotherm: colours everything between low_c and high_c (degrees Celsius, 0..550) from black
   to red over the palette, so objects in that band stand out (people 35..40, fire above 100).
   Gremsy documents it for its F1 thermal core (camera settings C_T_ISO_M, C_T_ISO_U and
   C_T_RGn_*); a camera without it answers no read of C_T_ISO_M, which is how an app knows
   whether to offer it. Enabling sends the whole band as settings: Celsius, region 1 from
   low_c to high_c in linear colour, the other regions off, then the isotherm on; a band above
   IMAGO_IR_GAIN_HIGH_MAX_C also switches the camera to low gain. Disabling only turns the
   isotherm off. Payload software v307.54 on our Orus L has one threshold instead of the
   regions (C_T_ISO_THR; it answers C_T_ISO_M, but no C_T_RG0_TMP): everything warmer than
   low_c is coloured and high_c is ignored. Returns the request ID of the C_T_ISO_M setting, sent last; the others
   report their own PARAM_RESULT. 0 if the band is invalid (low >= high). */
uint32_t imago_ir_set_isotherm(imago_session* session, bool enabled, float low_c, float high_c);

/* Web settings ----------------------------------------------------------------------------- */

/* Some of the Orus L's settings exist only on its web settings page (port 8000), not over
   MAVLink: on our Orus L (firmware 3.0.5, G1 thermal core) the isotherm is one of them. The
   core reads and writes that page like a browser, one request at a time on its own thread,
   never on the control or video path. Each call returns a request ID (0 if the session is
   not running or no web host is known) and ends with IMAGO_EVENT_WEB_RESULT. */
typedef struct imago_web_ir_settings {
    bool valid;                   /* the page was read at least once */
    bool isotherm_enabled;
    int32_t isotherm_threshold_c; /* 0..550 */
    /* 0: -20..150 C, 1: -20..550 C (the IR gain, as far as the page tells) */
    int32_t measurement_range;
} imago_web_ir_settings;

/* Reads the IR page's current values. */
uint32_t imago_web_read_ir_settings(imago_session* session);
/* Saves the isotherm, then reads the page back. Although the page says these settings apply on
   the next restart, enabling the isotherm and changing its threshold show in the picture at
   once (field test 2026-10-19). threshold_c 0..550; 0 if out of range. */
uint32_t imago_web_set_isotherm(imago_session* session, bool enabled, int32_t threshold_c,
                                int32_t measurement_range);
/* Turns the gimbal's "Auto Speed" (web GIMBAL page) on or off: the payload then slows the gimbal
   as the zoom grows, by itself. Applied at once (bench 2026-12-22); the page's other fields are
   posted back as read. The new value is in imago_state.gimbal_auto_speed when the event comes. */
uint32_t imago_web_set_auto_speed(imago_session* session, bool on);
/* The top of the low measurement range (0: -20..150 C). */
#define IMAGO_WEB_ISOTHERM_LOW_RANGE_MAX_C 150
/* The measurement range to save with a threshold: 1 (-20..550 C) when the threshold is over
   IMAGO_WEB_ISOTHERM_LOW_RANGE_MAX_C, else current_range (the low range measures finer). */
int32_t imago_web_isotherm_range_for(int32_t threshold_c, int32_t current_range);
/* Restarts the payload's VIO service (full_reboot false) or the whole system. Video, MAVLink
   and the web page drop while it restarts; the session reconnects on its own. */
uint32_t imago_web_restart(imago_session* session, bool full_reboot);
/* The values from the last successful read. */
void imago_web_get_ir_settings(imago_session* session, imago_web_ir_settings* out);

/* Media files ------------------------------------------------------------------------------ */

/* The photos and videos on the payload's storage, through its web server (port 8000, the
   same host as imago_web_*): a list page, one download and one delete link per file (field
   report on our Orus L, 2026-10-20, docs/protocol/orus-l.md "Media files"). Everything runs on two core
   threads of its own (one for the list, thumbnails and deletes, one for downloads), never on
   the control or video path; downloads share the datalink with the live video, so an app
   may stop video meanwhile (imago_video_stop). Request functions return a request ID (0 if
   the session is not running or no web host is known) and end with IMAGO_EVENT_MEDIA_RESULT. */

typedef enum imago_media_op {
    IMAGO_MEDIA_OP_LIST = 1,
    IMAGO_MEDIA_OP_DOWNLOAD = 2,
    IMAGO_MEDIA_OP_DELETE = 3,
    IMAGO_MEDIA_OP_STORAGE = 4,
} imago_media_op;

typedef enum imago_media_kind {
    IMAGO_MEDIA_PHOTO = 0,
    IMAGO_MEDIA_VIDEO = 1,
    IMAGO_MEDIA_RADIOMETRIC = 2, /* the IR camera's TIFF with a temperature per pixel */
    IMAGO_MEDIA_OTHER = 3,
} imago_media_kind;

typedef enum imago_media_status {
    IMAGO_MEDIA_STATUS_IDLE = 0,      /* never listed */
    IMAGO_MEDIA_STATUS_LOADING = 1,
    IMAGO_MEDIA_STATUS_READY = 2,
    IMAGO_MEDIA_STATUS_FAILED = 3,    /* no answer or an error: imago_media_state.error */
    /* The payload answered with its login form; signing in is not supported yet. */
    IMAGO_MEDIA_STATUS_LOGIN_REQUIRED = 4,
    /* 404: the payload is still detecting its cameras (Gremsy's SDK); try again shortly. */
    IMAGO_MEDIA_STATUS_STARTING = 5,
} imago_media_status;

/* Which camera made the file, from its name (IMG_EO_205.jpeg, VID_IR_36.mp4). */
typedef enum imago_media_camera {
    IMAGO_MEDIA_CAMERA_UNKNOWN = 0,
    IMAGO_MEDIA_CAMERA_EO = 1,
    IMAGO_MEDIA_CAMERA_IR = 2,
} imago_media_camera;

#define IMAGO_MEDIA_NAME_MAX 128
#define IMAGO_MEDIA_MAX_STORAGES 4

typedef struct imago_media_file {
    char name[IMAGO_MEDIA_NAME_MAX];
    imago_media_kind kind;
    bool thermal;         /* an IR camera file, as far as the name tells */
    imago_media_camera camera;
    /* The Orus L makes two files per shot, one per camera, with the same number
       (IMG_EO_205.jpeg + IMG_IR_205.jpeg). pair = the other file's name, "" if none. primary:
       this file stands for its shot (the EO file of a pair, or a file without a pair); an app
       showing one cell per shot shows the primary files only and acts on both. */
    char pair[IMAGO_MEDIA_NAME_MAX];
    bool primary;
    int64_t size_bytes;   /* -1 until known */
    /* UTC seconds since 1970 from the name, the EXIF capture time or the server's file date,
       in that order; -1 unknown. The payload's own clock: it may be wrong (ours was 8 days
       behind, 2026-10-16). */
    int64_t capture_time;
    uint32_t flight;      /* index into imago_media_get_flights */
    bool thumbnail;       /* imago_media_copy_thumbnail has the picture */
    /* The picture is the pair's: the Orus L's EO photos carry no embedded thumbnail and are
       about 10 MB, so an EO photo shows its IR twin, which is small enough to fetch whole. */
    bool thumbnail_from_pair;
    bool thumbnail_failed; /* none could be made (not a photo, or no embedded thumbnail, too
                              big to fetch whole and no pair to borrow from) */
} imago_media_file;

/* Files grouped by capture time: a gap of more than 30 minutes starts a new flight. Newest
   first; files without a time form the last group (start_time -1). */
typedef struct imago_media_flight {
    int64_t start_time;
    int64_t end_time;
    uint32_t first_file; /* index into imago_media_get_files */
    uint32_t file_count;
    uint32_t photos;     /* shots: a pair of photos counts once; radiometric pictures count */
    uint32_t videos;     /* recordings: a pair counts once */
    int64_t size_bytes;  /* of the files whose size is known */
} imago_media_flight;

typedef struct imago_media_state {
    imago_media_status status;
    /* Bumps whenever the list, a size, a time or a thumbnail changes: re-read the files. */
    uint32_t revision;
    uint32_t file_count;
    uint32_t flight_count;
    /* The last failure: why the list could not be read, or "<file>: <why>" for a download or
       a delete. Cleared by a successful list. */
    char error[160];
    /* Storages to choose from (internal memory, SD card); 0 when the payload has one. */
    uint32_t storage_count;
    char storage_label[IMAGO_MEDIA_MAX_STORAGES][32];
    int32_t storage_current; /* -1 unknown */
    /* Downloads: the batch since the queue was last empty. */
    bool downloading;
    char download_name[IMAGO_MEDIA_NAME_MAX];
    int64_t download_bytes;
    int64_t download_total;   /* -1 unknown */
    float download_bytes_per_s; /* over the last few seconds */
    uint32_t downloads_queued;  /* waiting, not counting the one in progress */
    uint32_t downloads_done;
    uint32_t downloads_failed;
    uint32_t deletes_pending;
} imago_media_state;

void imago_media_get_state(imago_session* session, imago_media_state* out);
/* (Re)reads the list. Thumbnails, sizes and times of new files are then fetched in the
   background, newest first. */
uint32_t imago_media_refresh(imago_session* session);
/* Copies up to capacity files, newest first and in flight order; returns how many exist. */
uint32_t imago_media_get_files(imago_session* session, imago_media_file* out, uint32_t capacity);
uint32_t imago_media_get_flights(imago_session* session, imago_media_flight* out, uint32_t capacity);
/* The Media screen is open (true, the default) or closed: while closed, the background
   lookup of sizes, times and thumbnails pauses (downloads and deletes go on). */
void imago_media_set_active(imago_session* session, bool active);
/* Moves this file's thumbnail to the front of the queue (the file is on screen). */
void imago_media_request_thumbnail(imago_session* session, const char* name);
/* Copies the thumbnail (a JPEG: the photo's embedded thumbnail, or a small photo whole) into
   out if it fits; returns its size, 0 if none. Call with capacity 0 to learn the size. */
size_t imago_media_copy_thumbnail(imago_session* session, const char* name, uint8_t* out,
                                  size_t capacity);
/* Queues a download to path (UTF-8; folders are created). The file is written as
   "<path>.part" and renamed when complete, so a file at path is always whole. */
uint32_t imago_media_download(imago_session* session, const char* name, const char* path);
/* Cancels the download in progress and the queued ones (IMAGO_RESULT_CANCELLED for each). */
void imago_media_cancel_downloads(imago_session* session);
/* Deletes the file from the payload's storage (one file: delete a pair's other file too). The
   payload answers the same whether or not it deleted, so the core then checks that the file
   is gone. Cannot be undone. */
uint32_t imago_media_delete(imago_session* session, const char* name);
/* Switches storage (index into imago_media_state.storage_label), then reads the list again. */
uint32_t imago_media_set_storage(imago_session* session, uint32_t index);

/* The Orus L's own RTSP stream ------------------------------------------------------------ */

/* The encoder settings of the stream the payload serves itself: what plays when the video
   URL is the Orus L's (a Herelink's HDMI stream has its own encoder and does not change with
   these). One encoder per camera, numbered as Gremsy's examples do (payload_set_stream_*.cpp):
   1 EO, 2 IR. Unverified on our Orus L. The iOS, Android and desktop apps still send camera 0
   for the bitrate, which those examples do not list (docs/pending-android-desktop.md). The
   payload reports neither setting back. */
typedef enum imago_stream_camera {
    IMAGO_STREAM_CAMERA_EO = 1,
    IMAGO_STREAM_CAMERA_IR = 2,
} imago_stream_camera;

#define IMAGO_STREAM_BITRATE_MIN 512000u /* bit/s */
#define IMAGO_STREAM_BITRATE_MAX 16000000u

/* Resolution levels of a camera's stream: how many it has (0 for an unknown camera), and the
   picture size of one (false for an unknown camera or level, or a NULL pointer). EO: 0
   1920x1080, 1 1280x720, 2 960x540. IR: 0 1280x1024, 1 640x512, 2 480x384, 3 320x256,
   4 160x128. */
uint32_t imago_stream_resolution_count(uint32_t cam_id);
bool imago_stream_resolution_size(uint32_t cam_id, uint32_t level, uint32_t* width,
                                  uint32_t* height);

/* Both end with COMMAND_RESULT and take effect at once. 0, and nothing is sent, for a bitrate
   outside IMAGO_STREAM_BITRATE_MIN..MAX, or for a level the camera does not have (so also
   for an unknown camera). The bitrate's cam_id goes to the payload as given. */
uint32_t imago_stream_set_bitrate(imago_session* session, uint32_t cam_id, uint32_t bits_per_s);
uint32_t imago_stream_set_resolution(imago_session* session, uint32_t cam_id, uint32_t level);

#ifdef __cplusplus
}
#endif

#endif /* IMAGO_CORE_H */

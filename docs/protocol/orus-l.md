# Gremsy Orus L protocol notes

How the Orus L is controlled over Ethernet. Facts here come from:

- Gremsy's public MAVLink command list:
  https://docs.gremsy.com/payloads/general/gremsy-payload-sdk/mavlink-command-list
- The behaviour of the official PayloadSdk, branch `payloadsdk_v3` (SDK 3.2.0, Aug 2026; read
  again 2026-12-21 at commit e34e780 of 2026-11-25):
  https://github.com/Gremsy/PayloadSdk/tree/payloadsdk_v3
- Gremsy's command list v2.1.0 (2026-11-09), `Mavlink_Command_List_v2.1.0.pdf` in that branch.

The SDK is GPLv3. **Do not copy its code into this repository.** This file describes the wire
protocol in our own words so the core can implement it independently.

Items marked *(unverified)* still need confirmation against a real Orus L or a Payload Plus capture.

## Transport

Two network layouts are in use:

- **Direct**: the app sends MAVLink to the Orus L's IP on UDP 14566 and plays its RTSP stream.
- **Through Herelink**: video comes from the Herelink ground unit's own RTSP server
  (`rtsp://192.168.43.1:8554/fpv_stream` on its Wi-Fi hotspot), which avoids sending a second
  stream over the radio. MAVLink can take two paths:
  - to the Orus L's IP over Herelink's Ethernet bridge (UDP 14566, what Payload Plus uses), or
  - Herelink's MAVLink forwarding: the ground unit sends to UDP 14550 on its Wi-Fi clients
    (confirmed 2026-10-13: payload components, gimbal attitude and DEBUG data streams arrive from
    192.168.43.1, and our commands reach the payload). The app listens and replies to the sender.
- macOS and iOS block local-network traffic until the user grants the Local Network permission;
  until then connections fail with "Network is unreachable" and the core keeps retrying.

- MAVLink v2 over UDP. The payload listens on **UDP 14566**. The SDK binds the same local port and
  sends to `<payload-ip>:14566`. Default payload IP in the SDK: `192.168.55.1`.
- Video over RTSP. The URL is announced in `VIDEO_STREAM_INFORMATION` (269), requested with
  `MAV_CMD_REQUEST_VIDEO_STREAM_INFORMATION` (2504). Codec and transport *(unverified)*.
- The ground side sends a `HEARTBEAT` about once per second (the SDK uses
  `MAV_TYPE_ONBOARD_CONTROLLER`, `MAV_AUTOPILOT_INVALID`, `MAV_STATE_ACTIVE`).
- SDK identity: system 1, component `MAV_COMP_ID_ONBOARD_COMPUTER3` (193). Ours is configurable.

## Components on the payload side

| Component | ID | Used for |
| --- | --- | --- |
| Payload manager | `MAV_COMP_ID_USER2` (26) | Custom commands (`MAV_CMD_USER_4`), data streams, parameter rates |
| Camera | `MAV_COMP_ID_CAMERA` .. `CAMERA6` (100..105), usually 101 | Standard camera commands, `PARAM_EXT_*` camera settings |
| Gimbal | `MAV_COMP_ID_GIMBAL` (154) or `GIMBAL2..6` | `GIMBAL_DEVICE_SET_ATTITUDE`, gimbal `PARAM_*` |

The system and component IDs are learned from whatever the payload sends: any message from a
component in the camera range sets the camera target, any message from a gimbal component sets the
gimbal target, and any message from component 26 sets the payload manager's system ID.

Through Herelink (2026-10-16) imago-cli showed `cam=101` in two state lines and `cam=100` in
the one between: some other component in the camera range (possibly the Herelink air unit's
own camera) also sends, so the camera target may flip between them and camera commands go to
the wrong one for a while. The same session counted 695 sequence gaps in 7274 messages (≈10 %)
against 3 lost video packets.

Settled by the `.tlog`s of the flight of 2026-10-27: it is **42/100**, a camera component of the
Herelink ground unit (system 42, with 42/68 radio, 42/190 GCS, 42/236 Remote ID, 42/250). It
got `REQUEST_CAMERA_SETTINGS`, `REQUEST_CAMERA_CAPTURE_STATUS`, `C_V_ZM_MODE` reads and once a
zoom level (`C_V_ZM_SR_LV` = 5, which reached the Orus L 0.4 s later by the retry); 42/250
answered one with `MAV_RESULT_FAILED`. The core now counts only payload components of the
payload manager's system (`PayloadModel::isPayloadSender`): once component 26 is heard, a
camera or gimbal learned from another system is forgotten and that system's components
neither keep the link up nor settle commands.

## Camera settings (`PARAM_EXT_SET`, 323, to the camera)

Values are written as a `uint32` in the first 4 bytes of `param_value`, `param_type` = 5
(`MAV_PARAM_EXT_TYPE_UINT32`). The payload answers with `PARAM_EXT_ACK` (324).

A single setting is read with `PARAM_EXT_REQUEST_READ` (320, `param_id` set, `param_index` = -1)
and comes back as `PARAM_EXT_VALUE` (322) with the same value layout; `PARAM_EXT_REQUEST_LIST`
(321) returns them all. The core reads `C_V_ZM_MODE` this way on link up and every 10 s, since
it sets the zoom range; the app's settings screen reads each setting it shows the same way
(the core sends them 40 ms apart). The Orus L answers a read by name (field test 2026-10-14:
the app showed the super resolution zoom range it read).

| param_id | Meaning | Values |
| --- | --- | --- |
| `C_SOURCE` | View source | 0 EO/IR (PiP), 1 EO, 2 IR, 3 IR/EO (PiP), 4 Sync, 6 side by side |
| `C_V_REC` | Record source | 0 both, 1 EO, 2 IR, 5 OSD |
| `TRACK_MODE` | Tracker function. With 1 the tracker only locks on a detected object, given its box (2026-12-22) | 0 object tracking, 1 AI object detection |
| `OSD_MODE` | On-screen display | 0 off, 1 debug, 2 status |
| `RC_MODE` | RC input mode | 0 Gremsy, 1 standard |
| `GB_MODE` | Gimbal mode, **software before v307.54 only** (see "Gimbal mode" below) | 0 off, 1 lock, 2 follow, 3 mapping, 4 reset |
| `GB_FW_FLAG` | "Control Flags", new in v307.54: whose **mode flags** the gimbal obeys (measured 2026-12-22, see "Bench test by address") | 0 autopilot, 1 onboard computer, 2 SBUS convert |
| `LRF_MODE` | Laser rangefinder | 0 1 Hz, 1 4 Hz, 2 10 Hz, 3 off |
| `C_V_ZM_MODE` | EO zoom mode | 0 combine (optical + digital), 2 super resolution |
| `C_V_ZM_CB_LV` | Combine zoom level | index 0..23 → 1, 2, 4, 6, ..., 22, 25, 50, 75, ..., 300x. The app's zoom slider stops on these levels and sends this index. In super resolution mode it is acknowledged but does not set the zoom (2026-12-22, see "Bench test with the updated payload") |
| `C_V_ZM_SR_LV` | Super resolution level | index 0..12 → 1, 2, 4, ..., 22, 25x. Same, in super resolution mode |
| `C_V_Z_SPD` | EO zoom speed | 0..7 |
| `C_T_ZOOM` | IR digital zoom | 0..7 → 1x..8x |
| `C_T_PALETTE` | IR palette | 0..9, names per thermal core below |
| `C_T_G` | IR gain (F1 core; on our Orus L since v307.54) | 0 high (F1 −50..150 °C, ours −20..150), 1 low (up to 550 °C) |
| `C_T_ISO_M` | Isotherm (F1 core; on our Orus L since v307.54) | 0 off, 1 on |
| `C_T_ISO_THR` | Isotherm threshold, v307.54 on our Orus L instead of the unit and regions below | −20..1022 °C; everything warmer is coloured red |
| `C_T_ISO_U` | Isotherm unit (F1 core; **not on our Orus L**) | 0 Kelvin, 1 Celsius |
| `C_T_RG<n>_TMP` | Isotherm threshold, n = 0..4 (**not on our Orus L**) | upper end of region n, lower end of region n+1, in the unit above |
| `C_T_RG<n>_CLR_M` | Isotherm region colour mode, n = 0..5 (**not on our Orus L**) | 0 off (palette shows), 2 linear RGB |
| `C_T_RG<n>_CLR_MN` / `_CLR_MX` | Region colours at its cold / hot end (**not on our Orus L**) | colour index: 0 black, 9 red, 10 magenta (others undocumented) |
| `C_V_FLIP` | Image flip | 2 on, 3 off |
| `C_V_FREEZE` | Freeze image | 2 on, 3 off |
| `C_V_DEFOG` | Defog | 2 on, 3 off |
| `C_V_DEFOG_LV` | Defog level | 0..3 |
| `C_V_HS` | EO high sensitivity | 2 on, 3 off |
| `C_V_AE` | Exposure mode | 0 auto, 3 manual, 10 shutter priority, 11 iris priority |
| `C_V_SP` | Shutter speed | 0..21 → 1/1 .. 1/10000 |
| `C_V_MinSP` | Shutter lower limit | same scale |
| `C_V_IrP` | Aperture | 5..16 → F14 .. F1.6 |
| `C_V_BrP_HS` / `C_V_BrP_LS` | Brightness (HS on / off); gone in v307.54, which has `C_V_BrP` | 0..41 / 0..37 |
| `C_V_WB` | White balance | 0 auto, 1 indoor, 2 outdoor, 3 one push, 4 ATW, 5 manual |
| `C_V_RGAIN`, `C_V_BGAIN` | Manual WB gains | 0..255 |
| `C_V_FM` | Focus mode | 0 manual, 1 auto, 2 one-push auto |
| `C_V_FV` | Manual focus position | 0..61440 |
| `C_V_F_SPD` | Focus speed | 0..7 |
| `C_V_ICR`, `C_V_ICR_THR`, `C_V_ICR_MAN` | IR-cut filter | auto 2 / manual 3; threshold 0..255; manual on 2 / off 3 |
| `C_V_EIS`, `C_V_EIS_LV` | Electronic stabilisation | hold 0, on 2, off 3; level super 2, super+ 3 |
| `C_V_SPAVOID` | Spot light avoidance | 1 on, 0 off |
| `C_V_FLREDUCT` | Flicker reduction | 2 on, 3 off |
| `C_V_NSREDUCT` (+ `2D`, `3D`) | Noise reduction | 0 off, 1..5, 127 manual |
| `C_V_STZOOM` | Stable zoom | 1 on, 0 off |
| `C_F_DEFOG` | Lens defog fan | 0 auto, 1 off, 2 on |

New in v307.54, names and values from the camera's own definition *(effects not measured, except
`GB_SPD_Y`)*. "With" is the value of another setting without which the definition hides it.

| Setting | What | Values | With |
| --- | --- | --- | --- |
| `C_F_DEFOG_THR`, `C_F_HSINK_THR` | Fan thresholds | 10..90 (no unit given) | `C_F_DEFOG` 0; `C_F_HSINK` 0 |
| `C_F_HSINK` (older) | Heatsink fan | 0 auto, 1 off, 2..4 = 25, 50, 75 %, 5 full | |
| `C_V_GAIN` | Gain | 1..15 → 0..50 dB | `C_V_AE` 3 |
| `C_V_EXCOMP` | Exposure compensation | 0 off, 1..15 → −10.5..+10.5 dB, 8 = 0 dB | `C_V_AE` not 3 |
| `C_V_GAINLIMIT` | Gain limit | 4..15 → 10.7..50 dB (two figures each) | |
| `C_V_AF_SEN` | Autofocus sensitivity | 2 normal, 3 low | |
| `C_V_VE` | Visibility enhancer | 6 on, 3 off | |
| `C_V_VE_BR`, `C_V_VE_COMP`, `C_V_VE_COMP_LV` | Its brightness, compensation, level | 0..6; 0 very dark .. 3 bright; 0..2 | `C_V_VE` 6 |
| `ADV_EO_IMG_ENH` | EO image enhancement | 0 off, 1 CV, 2 SR, 3 both | |
| `ADV_EO_EIS`, `ADV_DRIFT_COMP` | EO stabilizer, drift compensation | 0 off, 1 on | the second: `ADV_EO_EIS` 1 |
| `ADV_IR_IMG_ENH`, `ADV_IR_EIS` | IR image enhancement, stabilizer | 0 off, 1 on | |
| `C_T_IMG_MODE`, `C_T_IMG_TONE` | IR image mode, tone | 0 soft, 1 standard, 2 enhance; 0 warm, 1 cool | |
| `C_T_DIMMING_MODE`, `C_T_OBSER_MODE` | IR dimming, observation mode | 0..2; 0 observation, 1 temperature | |
| `C_T_STRIATION` | IR anti-striation | 0 off, 1 on | |
| `C_T_SPOT_M`, `C_T_SPOT_U`, `C_T_SPOT_S` | IR spot meter, units, size | 0/1; 0 °C, 1 °F, 2 K; 16..128 (ours read 0) | the last two: `C_T_SPOT_M` 1 |
| `GB_SPD_P`, `GB_SPD_Y` | Gimbal speed limits, tilt and pan | 1..180 °/s (ours 140 and 155) | |
| `GB_P_PANDRIFT` | Reduce yaw drift | 0 off, 1 on | |
| `GB_BAUD` | Gimbal serial baud (not in the apps: it could cut the autopilot off) | 1152, 2304, 4608, 9216 (× 100) | |
| `STORAGE_TYPE` | Photos and videos | 0 internal, 1 SD card | |

IR palettes (`C_T_PALETTE`) as Gremsy's SDK names them for its two thermal cores. **Our Orus L
has the G1 core**: on 2026-10-16 the operator stepped through the ten indices and each picture
matched its G1 name (0 white hot, 1 red to yellow, 2 iron, 3 teal to red, 4 and 6 rainbows from
magenta, 5 blue-green-yellow-red-pink, 7 rainbow from dark blue, 8 grey with the hottest in red,
9 black hot), and none its F1 name. The payload reports its core as data value 21 (IR camera
type); which value is which core is still unknown, so the core uses the G1 names and colours
(sampled from those pictures) for every type until a payload with the F1 reports its value
(`isF1()` in `core/src/payload/orus_protocol.cpp`, and the HUD's "IR sensor type" row):

| Index | F1 | G1 |
| --- | --- | --- |
| 0 | White hot | White hot |
| 1 | Black hot | Fulgurite |
| 2 | Rainbow | Iron red |
| 3 | Rainbow HC | Hot iron |
| 4 | Ironbow | Medical |
| 5 | Lava | Arctic |
| 6 | Arctic | Rainbow 1 |
| 7 | Globow | Rainbow 2 |
| 8 | Graded fire | Tint |
| 9 | Hottest | Black hot |

Gain and isotherm come from Gremsy's example for the Vio F1 (camera definition version 12,
payload software 3.0.3 or later). There is no setting to fix the palette's temperature span
(manual min/max): the camera stretches the palette over the picture by itself, and the
isotherm is the way to single out a band. How the core sets a band (`imago_ir_set_isotherm`):
unit Celsius; regions 0 and 2..5 colour off; `C_T_RG0_TMP` = low, `C_T_RG1_TMP` = high;
region 1 linear from black (0) to red (9); `C_T_ISO_M` = 1 last. Above 150 °C it also sets
`C_T_G` = 1 (low gain). Each setting is written once, so retries cannot reorder them into a
wrong state. The thresholds are unsigned, so the band starts at 0 °C. Whether the Orus L's IR
core has these settings is what the app checks by reading `C_T_ISO_M`: no answer, no isotherm
controls.

**Our Orus L had neither before software v307.54** (now it has `C_T_G`, `C_T_ISO_M` and one
threshold, see "Bench test by address") (imago-cli through Herelink at 192.168.144.240, 2026-10-16): reads
of `C_T_ISO_M`, `C_T_G`, `C_T_ISO_U` and `C_T_RG0_TMP` went unanswered while `C_V_ZM_MODE`
was answered, and the full parameter list the payload sent the same session (see "Recentre")
has no `C_T_G`, `C_T_ISO_*` or `C_T_RG*`. Its thermal settings are only `C_T_PALETTE` and
`C_T_ZOOM`. The app's bar therefore shows no ISO button on it, as designed; the isotherm code
stays for payloads whose thermal core has it.

The isotherm our Orus L does have lives on its web settings page (seen 2026-10-16), outside
MAVLink: "Isotherms Regions" with Status (Enable), one Threshold in °C (20) and a Measurement
Range (−20 °C~150 °C), so a single threshold rather than the F1's band. The same page holds
"Environmental Factors" (Atmos_Temp K, Distance m, Emissivity %, Humidity %, ModifyB, ModifyK,
Window Reflect Temp K, Temperature Unit) and "IR Camera" (Scale: Original; Overlay Roi; Roi
Measurement: Medium; FFC Mode; FFC Period in minutes). With Overlay Roi on, the camera draws a
measurement box and "Max/Min/Mean" in white at the top left of the IR picture. A later read of
the page and of data value 23 agreed (both auto, same coding 0 manual / 1 auto); the "Manual"
seen once was probably the browser restoring an old form. How the page works: "Web settings"
below.

The payload's parameter list on that day, 46 settings: `CAM_MODE`, `C_F_DEFOG`, `C_F_HSINK`,
`C_SOURCE`, `C_T_PALETTE`, `C_T_ZOOM`, `C_V_AE`, `C_V_BGAIN`, `C_V_BrP_HS`, `C_V_BrP_LS`,
`C_V_DEFOG`, `C_V_DEFOG_LV`, `C_V_EIS`, `C_V_EIS_LV`, `C_V_FA`, `C_V_FLIP`, `C_V_FLREDUCT`,
`C_V_FM`, `C_V_FREEZE`, `C_V_FV`, `C_V_GAIN_HS`, `C_V_GAIN_LS`, `C_V_HS`, `C_V_ICR`,
`C_V_ICR_MAN`, `C_V_ICR_THR`, `C_V_IrP`, `C_V_MinSP`, `C_V_NSREDUCT`, `C_V_NSREDUCT2D`,
`C_V_NSREDUCT3D`, `C_V_REC`, `C_V_RGAIN`, `C_V_SP`, `C_V_SPAVOID`, `C_V_STZOOM`, `C_V_WB`,
`C_V_ZM_CB_LV`, `C_V_ZM_MODE`, `C_V_ZM_SR_LV`, `GB_MODE`, `LRF_MODE`, `OSD_MODE`, `RC_MODE`,
`SETTING_TARGET`, `TRACK_MODE`. Not in the table above yet: `C_F_HSINK`, `C_V_FA`,
`C_V_GAIN_HS`, `C_V_GAIN_LS`, `SETTING_TARGET` *(meanings unknown)*. `C_V_Z_SPD` and
`C_V_F_SPD` are absent although the app offers them. `RC_MODE` read 1 (standard), `OSD_MODE`
2 (status), `C_T_PALETTE` 9.

Current values can be read with `PARAM_EXT_REQUEST_LIST` (321) / `PARAM_EXT_REQUEST_READ` (320);
the payload answers with `PARAM_EXT_VALUE` (322).

The settings can stop answering while everything else runs (2026-11-09, `logs/lento-20261109-1304`):
the camera kept its heartbeat and the payload its data streams, but `PARAM_EXT_SET` and
`PARAM_EXT_REQUEST_READ` got no answer at all (1 of 18 in that run; 5 of 163 an hour earlier),
so zoom levels and `GB_MODE` were not applied and the iPad app showed "no response from the
payload". Restarting the payload's service (web, `restart service` in `imago-cli`) fixed it.
*(Unverified: what stops it.)*

## Standard camera commands (`COMMAND_LONG` to the camera, `confirmation` starts at 1)

| Command | ID | Parameters |
| --- | --- | --- |
| `MAV_CMD_SET_CAMERA_MODE` | 530 | p2: 0 photo, 1 video. The SDK sets it before every capture or recording |
| `MAV_CMD_SET_CAMERA_ZOOM` | 531 | p1: 0 step, 1 continuous, 2 range; p2: value (continuous: -1 out, 0 stop, 1 in; range: 0..100 % of the current zoom mode). Range is how Gremsy's SDK zooms to a position. On a real Orus L (field test 2026-10-14) 0 % and 100 % land on the ends, but intermediate percents do not map linearly in x (10x in super resolution ended near 4x), so the slider uses `C_V_ZM_CB_LV` / `C_V_ZM_SR_LV` instead. `zoomrange` in `imago-cli` still sends it, to measure the mapping. |
| `MAV_CMD_SET_CAMERA_FOCUS` | 532 | p1: 1 continuous, 4 auto; p2: -1 out, 0 stop, 1 in |
| `MAV_CMD_IMAGE_START_CAPTURE` | 2000 | p2: interval s |
| `MAV_CMD_IMAGE_STOP_CAPTURE` | 2001 | |
| `MAV_CMD_VIDEO_START_CAPTURE` | 2500 | |
| `MAV_CMD_VIDEO_STOP_CAPTURE` | 2501 | |
| `MAV_CMD_REQUEST_CAMERA_INFORMATION` | 521 | |
| `MAV_CMD_REQUEST_CAMERA_SETTINGS` | 522 | |
| `MAV_CMD_REQUEST_STORAGE_INFORMATION` | 525 | |
| `MAV_CMD_REQUEST_CAMERA_CAPTURE_STATUS` | 527 | |
| `MAV_CMD_REQUEST_VIDEO_STREAM_INFORMATION` | 2504 | p1: stream id (0 = all) |
| `MAV_CMD_REQUEST_MESSAGE` | 512 | p1: `CAMERA_FOV_STATUS` (271), p2: 0 EO / 1 IR |

The payload answers with `COMMAND_ACK` (77).

## Custom commands (`COMMAND_LONG` `MAV_CMD_USER_4` = 31013, to the payload manager, component 26)

`param1` selects a group and `param2` a function inside it.

| p1 | p2 | p3 | p4..p7 | Function |
| --- | --- | --- | --- | --- |
| 4 | 0 | 0 | p4: 0 stop, 1 active, 2 Eagle Eye | Tracker mode. *Active* waits for a target; *Eagle Eye* only re-points the gimbal. Software v307.54 lets go of its target on each *active*, and then ignores points until a stop (2026-12-22): sent once, and not at all to a tracker that follows something |
| 4 | 0 | 1 | x, y, w, h | Track the object centred at (x, y) with a w × h box, in pixels of a 1920 × 1080 frame. Sent while the tracker is not active, the gimbal only re-points (Eagle Eye behaviour) |
| 2 | 0 | 4 | p4: level | Zoom to an exact level (1..25x in super resolution mode, up to 300x combined). Did not move a real Orus L in super resolution mode (field test 2026-10-14); the core uses the range zoom instead |
| 2 | 6 | mode | | IR flat-field correction mode: 0 manual, 1 auto (`imago_ir_set_ffc_mode`) |
| 2 | 7 | | | Trigger IR flat-field correction (`imago_ir_ffc`) |
| 2 | 8 | | | Trigger EO one-push white balance |
| 4 | 2 | cam | p4: 0 bitrate (p5 = bit/s), 1 resolution (p5 = level), 2 encoder profile (p5) | Stream settings: see "Stream settings" below |
| 4 | 3 | 0 | p4: 0/1 | Standby mode |
| 4 | 4 | app | | Restart a payload application: 0 payload app, 1 streaming, 2 tracking, 3 web UI, 4 gimbal, 5 reboot the payload (command list v2.1.0) |
| 4 | 6 | feature | p4: 0 off, 1 on | Advanced features (PayloadSdk example `payload_set_advance_features_trigger.cpp`): 0 EO stabilisation (EIS), 1 EO image enhancement and 2 IR EIS ("not ready"), 3 IR image enhancement, 4 payload yaw drift compensation *(none tried on our Orus L)* |
| 4 | 5 | 0 / 1 / 2 | display / mode / x, y, w, h | EO spot auto-exposure |

### Stream settings *(unverified on our Orus L)*

They set the encoder of the stream the payload serves itself, the one that plays when the
video URL is the Orus L's; a Herelink's stream comes from its own HDMI encoder. From the usage
text of Gremsy's examples `payload_set_stream_bitrate.cpp` and
`payload_set_stream_resolution.cpp` (PayloadSdk, read 2026-11-13), which say the change
applies at once:

- `cam`: 1 the EO camera, 2 the IR camera (`imago_stream_camera`).
- Bitrate: 512 000 to 16 000 000 bit/s.
- Resolution level, EO: 0 1920×1080, 1 1280×720, 2 960×540. IR: 0 1280×1024, 1 640×512,
  2 480×384, 3 320×256, 4 160×128 (`imago_stream_resolution_count` / `_size`).

The payload reports neither setting back. The iOS, Android and desktop apps sent the bitrate
to `cam` 0 until 2026-11-18, which those examples do not list: whether the Orus L ever applied
it is unknown. Every app now sends 1 or 2 (the Quest app since 2026-11-13). To settle on the bench:
`imago-cli` connected to the Orus L with `--rtsp` on its own stream, then `bitrate 1 1000000`
and `resolution 1 1`, and watch the measured bitrate and the picture size.

Field test 2026-10-15 (in flight, 24 min `.tlog`): for six minutes every tracker command got
`MAV_RESULT_ACCEPTED` within 20-150 ms while the tracker status (value 7) stayed "tracking":
some fifty stops and forty new points, none applied. It happened while the view was EO + IR
(value 19 = 0) and the stops before it, in EO and IR + EO, had worked; switching the view to IR
set the status back to idle, but the two points sent in IR right after did not start tracking
either, so the view may be a trigger rather than the whole cause. *(Cause unverified.)* The
core therefore watches the status after each stop or point: if the command was accepted and
1.5 s later the tracker is still tracking (stop), or not tracking the new point (the box did
not move), it raises `IMAGO_EVENT_TRACKING_IGNORED`; the apps show it as a warning. A point
counts as followed when the tracker just started, when the box sits near the point, or when
the gimbal turned 2° or more since the command: with a point far from the centre the gimbal
brings the new target in, so 1.5 s later the box is back near the centre (field report
2026-10-16: every far point raised a false warning until the gimbal's turn counted). To narrow
it down: start and stop tracking several times in EO alone, EO + IR and IR, with a `.tlog`, and
try Payload Plus when it happens. It also happens after long sessions (operator, 2026-10-19);
the iOS app offers a restart of the payload's VIO service (`Restart_Service`, web page) for
it *(whether that clears it is unverified)*.

A point (`trackAt`, `pointAt`) is sent once and never resent, like a photo. It is a place in the
picture: a resend after a lost acknowledgement goes out while the gimbal is already turning
towards the target, so the same pixel lands elsewhere and the tracker restarts a little off the
first point. Operator report 2026-11-17 (Quest): the box seemed to take a second point just
after the first; that report had a second cause in the Quest's trigger (no hysteresis). The
tracker mode command before it is still resent.

## Gimbal mode (software v307.54 and later)

Gremsy's command list v2.1.0 (2026-11-09): "For Software Package v307 and later, PARAM_EXT_SET
must not be used to configure the gimbal mode". The SDK's example `gimbal_set_mode.cpp`
(commit e90fb33, 2026-08-23) says from **v307.54**, and that the camera definition loses its
gimbal mode options. The mode now travels in the `flags` of `GIMBAL_DEVICE_SET_ATTITUDE` (284)
to the gimbal (154), and the gimbal takes it from **every** setpoint, rates and angles included:

| Mode | Flags |
| --- | --- |
| Lock | `YAW_LOCK` (16) |
| Follow | no `YAW_LOCK` |
| Mapping | bit 14 (`0x4000`); the gamepad example enters it from lock and keeps the lock bit |
| Off (motors down) | `RETRACT` (1); the example keeps the lock bit, so turning it on returns to it |
| Reset (home) | `NEUTRAL` (2) in one setpoint, the same flags without it ~100 ms later; it clears `RETRACT` and the mapping bit, keeps the lock bit |

A mode setpoint has `q` all NaN and zero rates (it also stops the gimbal). Nothing acknowledges
it: the gimbal's `GIMBAL_DEVICE_ATTITUDE_STATUS` flags show the mode. The SDK keeps the last
status flags and copies them into every rate and angle it sends.

Gremsy's sample apps (read 2026-12-21): the gamepad example (`tests/gamepad_control`, Oct 2026)
builds the mode flags from its own memory, starting from 0, cycles follow → lock → mapping →
home, sets `RC_MODE` = 1 (standard) at start, and waits 3 s after a home. Its joystick rates go
through the SDK, so they carry the gimbal's reported flags, `NEUTRAL` included while it centres
(the core does not). It tracks with `USER_4` 4/0/0 (active) then 4/0/1 with a 128 × 128 box at
the centre of 1920 × 1080, never `TRACK_MODE`. The GTK `ui_demo` was not updated for v307.54:
it still sets the mode with `GB_MODE`; its "object detection" setting is the MB1's
`DETECTION_EN`, not an Orus L one.

What the core does (`orus::gimbalModeFlags`, `GimbalModeChange`, `Session::setGimbalMode`):

- A mode change sends that zero-rate setpoint (through PX4's manager while this app holds it,
  else to the gimbal directly) and resends it every 0.5 s until the status shows the mode.
- Until then every setpoint (joystick, fine aim, head tracking) carries the **new** mode, not
  the reported one: the gimbal shows a new mode some time later, and echoing the old flags
  would ask for the old mode again. Outside a reset's own setpoint, setpoints never carry
  `NEUTRAL`: echoed while the gimbal centres (it reports `NEUTRAL` ~0.3 s), it would reset it
  again. The end of the pulse goes out three times, like a rate stop, because PX4's manager
  keeps resending the last setpoint it got.
- Software before v307.54 ignores the flags: a change not shown after 2 s gets `GB_MODE` once;
  6 s without it is a timeout. `imago_camera_set_param("GB_MODE", …)` takes the same road.
- Off is decoded before lock (off keeps the lock bit).

How all this behaves on our updated Orus L: "Bench test by address, 2026-12-22" below.
*(Unverified: whether a joystick moved within the 100 ms pulse cuts the reset short.)*

Any other controller that sends setpoints now changes the mode too: QGroundControl, directly or
through PX4's manager, or another copy of this app. Field report 2026-12-21, after updating the
payload software: with QGroundControl connected beside the app "many things" worked differently
*(details and `.tlog` pending)*, and QGroundControl could start tracking on its own, without
Gremsy's overlay app and without turning on the AI detection (`TRACK_MODE` = 1) first.
Neither the SDK nor the command list v2.1.0 mentions MAVLink's camera tracking commands
(`MAV_CMD_CAMERA_TRACK_POINT` / `_RECTANGLE`, `CAMERA_TRACKING_IMAGE_STATUS`); the command list
now titles `TRACK_MODE` "Do object detection" (0 disable, 1 enable), and the SDK's gamepad
example tracks with `USER_4` 4/0 alone. *(How QGroundControl tracks is unverified: its `.tlog`
will say.)*

### Bench test with the updated payload, 2026-12-21 (`logs/imago-2026-12-21T171025.tlog`)

iPad app through Herelink, PX4's gimbal manager in control (primary 1/193). Modes and the
joystick worked. Two findings:

- **The tracker restarts on every tracker mode and every `TRACK_MODE` it receives**, even the
  value it already has. The tracker let go of a target it was following eight times, each
  0.4-0.8 s after a message of ours: five resends of `TRACK_MODE` (the AI button: no
  `PARAM_EXT_ACK` ever came, so the core resent it four times, ~3.5 s apart) and three resends
  of `USER_4` 4/0/0 *active* (its acknowledgement came late, or the one for the point sent with
  it settled it instead: both are `COMMAND_ACK` 31013). Without such a message the tracker held
  for 7-17 s until stopped. The core now sends tracker modes other than stop, and `TRACK_MODE`,
  only once. Not measured on software before v307.54.
- **The zoom slider did nothing because the camera was in super resolution and the app did not
  know.** `C_V_ZM_CB_LV` 2, 4, 5, then 14, 11, 7, 0, 8 were sent (several acknowledged, result 0)
  and the EO zoom (`DEBUG` 0) stayed at 2.0, except once from 1.0 to 2.0 after the 14. Reads of
  `C_V_ZM_MODE` went unanswered (next point), so the core assumed combine mode.
  Reproduced on 2026-12-22 with `imago-cli` by address (`logs/cli-20261222-sr.tlog`): with
  `C_V_ZM_MODE` = 2, every `C_V_ZM_CB_LV` is acknowledged but the lens only goes to the stored
  `C_V_ZM_SR_LV` (1 = 2x), as in the app; `C_V_ZM_SR_LV` moves it. In combine mode
  `C_V_ZM_CB_LV` 1, 2, 3, 5, 10, 12, 13 and 0 landed exactly on 2, 4, 6, 10, 20, 25, 50 and 1x
  (`logs/cli-20261222-zoom.tlog`): the level table is unchanged.
  Since 2026-12-22 the core sends both level settings until the camera has said its mode: the one
  of the other mode is stored and moves nothing (`logs/cli-20261222-zoomboth.tlog`). Checked on
  the camera through the forwarded route in super resolution: 4x and 10x reached
  (`logs/cli-20261222-fix-listen.tlog`).
- **`CAMERA_SETTINGS.zoomLevel` tells the mode apart** away from 1x: it is a percentage of the
  mode's own range, sent ~0.5 s after the lens settles. The core infers the mode from it while the
  setting is unread, and no longer takes it for the zoom factor. Combine: 2x 16.9, 4x 29.2, 6x 35.3, 10x 42.0, 20x 49.7, 25x 52.1, 50x 78.2;
  super resolution: 2x 32.4, 10x 80.6; 1x is 0 in both. The iPad log showed 32.4 at 2x.
- **Setting reads are answered by address, not through the forwarded route.** The iPad log has
  0 `PARAM_EXT_VALUE` for 84 reads, so the settings screen kept waiting on every value. On
  2026-12-22, same camera, minutes apart: 21 of 21 reads answered by address
  (`logs/cli-20261222-read.tlog`), 0 of 17 on UDP 14550 (Herelink + PX4 forwarding,
  `logs/cli-20261222-listen.tlog`) with the payload's data streams arriving. So the new software
  answers reads, and restarting the camera service is not the remedy for this case. *(Unverified:
  which hop drops the answers or the reads.)* The payload read `GB_FW_FLAG` 0, and its web page
  shows version v3.7.0.14.

### Bench test by address, 2026-12-22

Mac to 192.168.144.240:14566 (`imago-cli` and scripts sending as 1/193). Every setting changed
was put back.

- **Direct mode flags only work with `GB_FW_FLAG` = 1.** With 0 (as we found it) the gimbal obeyed
  direct rates but ignored lock, mapping and `NEUTRAL` (`logs/cli-20261222-modes.tlog`). With 1 all
  worked and showed in ~0.15 s; mapping reads as `DEBUG` 24 = 16384 and pitches to −90°; a reset
  recentred in ~3.5 s (`…-fwflag.tlog`). The core reads the setting (`gimbal_control_flags`), and
  with 0 refuses a direct mode after 2 s (result 2). It never writes it: it decides who commands
  the gimbal.
- **Through PX4's manager** lock, follow and center work with 0 (`…-mgr.tlog`), and lock, follow and
  rates with 1 too (`…-mgr-fw1.tlog`). PX4 drops the mapping bit, so mapping does not. PX4 does not
  force `YAW_LOCK`: it forwards what was asked (60 as 28, 44 as 12).
- **`GB_MODE` is gone.** The list now has 78 settings. Gone too: `C_V_BrP_HS/_LS`,
  `C_V_GAIN_HS/_LS` (now `C_V_BrP`, `C_V_GAIN`). New: `ADV_*`, `C_F_DEFOG_THR`, `C_F_HSINK_THR`,
  `C_T_DIMMING_MODE`, `C_T_G`, `C_T_IMG_*`, `C_T_ISO_M/THR`, `C_T_OBSER_MODE`, `C_T_SPOT_*`,
  `C_T_STRIATION`, `C_V_AF_SEN`, `C_V_EXCOMP`, `C_V_F_SPD`, `C_V_GAINLIMIT`, `C_V_VE*`, `C_V_Z_SPD`,
  `GB_BAUD`, `GB_DEBUG_MODE`, `GB_FW_FLAG`, `GB_P_PANDRIFT`, `GB_SPD_P/Y`, `OSD_VALUE`,
  `STORAGE_TYPE`. The camera serves their names and values itself:
  `http://<payload>:9000/orusL_camera_g1_def.xml`. All 77 it defines answered a read by name.
- **`GB_SPD_Y` caps the joystick** (`logs/bench-20261222-speedlimit.tlog`, direct, Auto Speed off):
  asked for ±40°/s, the gimbal panned at 41-44 with the limit at 155, 24.8-25.7 at 25 and 10.3-10.6
  at 10; applied at once. *(`GB_SPD_P` for tilt, and either one's effect on angles and tracking, not
  measured.)*
- **Tracker** (`logs/bench-20261222-track*.tlog`, `…-person1.tlog`), `TRACK_MODE` 0:
  - *active*, or `TRACK_MODE` even with the same value, sent while it follows a target makes it
    let go (state 0) every time. Points are then ignored (0 of 4) until a stop.
  - A point alone, while it follows, moves it to the new target (5 of 5).
  - Stop + active + point, back to back, locked 11 of 11 from stopped or let go, 5 of 6 while
    following. The core sends the point alone to a live tracker and this otherwise.
- **With `TRACK_MODE` 1 it only locks on what the camera detects**, with the size of its box: a
  128 × 128 box on empty wall, or at the centre of a detected object, never locked; a person's own
  box did 16 of 16, with or without the stop. While it follows, no detection boxes arrive.
- **Eagle Eye** while the tracker follows a target makes it let go and does not turn the gimbal
  (+0.1°); with a stop first it did (+15.9°, `logs/bench-20261222-eagle.tlog`), so the core sends
  one.
- **Centring depends on the zoom.** At 1x the gimbal always brought an off-centre target in (15.5° in
  1 s, up to 33°/s). At 2x and 4x the tracker locked but the box usually stayed off-centre and the
  gimbal still (1 of 12 centred; `…-eagle.tlog`, `…-zoomcentre.tlog`). *(Cause unverified; the target
  at that spot was a dark wall.)* Auto Speed on made no difference at 1x (1.05 s against 0.99, peak
  22-26°/s against 29-33); zoomed in, a walking person was lost with it on and off.
- **Zoom while tracking** keeps the target, and the box grows with it: 1x to 3.7x and back with the
  continuous zoom, 1x to 10x by levels, on a still object. It was lost (state 2) after the jump
  10x → 2x, and with a walking person once zooming out from 2.7x and once going from 2x to 4x.
- **MAVLink's standard tracking works**: `CAMERA_INFORMATION.flags` 4047 announces it and
  component 101 accepts `CAMERA_TRACK_POINT`, `_RECTANGLE` and `CAMERA_STOP_TRACKING`; they drive
  the same tracker and let go of a target in the same way. Probably how QGroundControl tracks.
- **Isotherm** (`logs/bench-20261222-heater*.tlog`, a patio heater): `C_T_ISO_M` / `C_T_ISO_THR` are
  the web page's isotherm, whole °C, applied at once; `C_T_ISO_U` and `C_T_RG*` are rejected
  (result 2). For 2-6 s after switching it on or lowering the threshold the camera colours the
  **whole** picture red, then only what is warmer.
- Versions: `DEBUG` 16..18 = 1.0.9, web page v3.7.0.14.

### Also new in the SDK and the command list (read 2026-12-21; not used by the core)

- Gimbal calibration, to the gimbal (154): gyro with `MAV_CMD_GIMBAL_REQUEST_AXIS_CALIBRATION`
  (42503), auto-tune with `MAV_CMD_USER_3` (31012), both p7 = 1; progress comes as
  `COMMAND_ACK` "in progress" with a percentage.
- Gimbal tuning parameters with plain `PARAM_SET` / `PARAM_REQUEST_READ` to the gimbal (154),
  float values: `STIFF_*`, `PWR_*`, `FILTER_OUT`, `MAPPING_ANGLE`, `GYRO_LPF`,
  `FLW_SP_*` / `FLW_LPF_*` / `FLW_WD_*` (follow), `RC_LIM_*`, `RC_TRIM_*`, `RC_TYPE`,
  `ENABLE_ADRC` and others (example `gimbal_param_loader.cpp`, which retries because the gimbal
  drops some). *(Unverified: whether `FLW_*` or `RC_TRIM_TILT` set the ~−16° the gimbal drifts
  to in follow.)*
- The payload takes the aircraft's position from the ground link (`GPS_RAW_INT` and
  `GLOBAL_POSITION_INT`, the latter's `relative_alt` as height above ground; example
  `gps_simulator.hpp`) for its target geolocation (values 10..12) and its KLV metadata.
- KLV (MISB 0601) metadata in an MPEG-TS stream over RTP (example `parse_klv_stream`); how the
  payload is told to send it is not shown.
- The command list's identity page names 1/191 as the controller; the SDK still sends as 1/193.
  Its value tables (zoom levels, shutter, `C_SOURCE`) are the generic ones of Gremsy's other
  payloads and differ from the SDK's Orus L header, which the table above follows.

## Recentre with the autopilot's gimbal manager

Everything in this section was measured on software before v307.54, with `GB_MODE`.


Flight 2026-10-15, 11:05: a recentre (`GB_MODE` = 4) sent with the gimbal at pitch −76° made
it flip its yaw by 180° (through the nadir), overshoot to +49° and swing between −89° and
+49° for ten seconds, with nobody sending rates; the app was in "Autopilot gimbal manager"
mode, in which PX4 re-sends its last setpoint ("hold", rate 0, pitch lock) to the gimbal five
times a second. The four other recentres of the flight, from pitch −6° to −22°, were clean.
The core then recentred through the manager with an angle of 0/0, which never worked:

- Flight 2026-10-27, 12:07: eight CENTER presses with the app holding primary control; PX4
  passed `GIMBAL_DEVICE_SET_ATTITUDE` 0/0 to the gimbal several times a second and the gimbal
  stayed at pitch −20°.
- Ground tests 2026-10-27 with `imago-cli` (`logs/centrado-20261027-1308`, `-1320`, `-1329`,
  read with `tools/tlog-gimbal.py`; procedure in `docs/pruebas/centrado-en-tierra.md`): with
  control held, in lock, PX4 forwarded `angle 0 0` ten times and the gimbal did not move;
  `angle 1 1` and `angle -30 45` were reached in about 2 s. **The Orus L ignores exactly the
  identity quaternion**, from the manager and directly alike. Directly (no manager control)
  a non-zero angle went only about a quarter of the way and stopped; `DO_MOUNT_CONTROL` by
  angle was denied (`MAV_RESULT_DENIED`) or ignored.
- `GB_MODE` = 4 centred pitch and yaw in about 3 s from −56°, −69° and −77° with the manager's
  control held (PX4 re-sending its setpoint) and from −87° without it, with no swing. What
  caused the swing of 2026-10-15 is still unknown.

The core therefore recentred with `GB_MODE` = 4 in every gimbal protocol, sent once, and the
gimbal settled it (next paragraph); since 2026-12-21 it sends the `NEUTRAL` pulse described in
"Gimbal mode", also once. *(What `GB_MODE` = 4 does beyond centring, a motor reset or
not, is unverified.)*

`GB_MODE` timing (same tests): the payload sends its whole parameter list and only then the
`PARAM_EXT_ACK`, 1.7-2.1 s after the set, sometimes never; with the 500 ms retry every change
went out four times (four resets for one CENTER). The gimbal reports `NEUTRAL` in
`GIMBAL_DEVICE_ATTITUDE_STATUS` about 0.3 s after a reset. The core never resends a reset and
takes `NEUTRAL` (or an attitude within 3° pitch and 5° yaw of the nose) as its acceptance; it
sends `GB_MODE` only as the fallback for older software, once. A `PARAM_EXT_REQUEST_READ` of `GB_MODE` gets no answer
(other parameters do); the mode is known from the gimbal's flags.

After a reset in **follow**, the pitch creeps back by itself at about 0.3°/s to −16°…−17° and
stays there (twice, 2026-10-27, aircraft level at −0.8°); in **lock** it stays at the nose.
*(Unverified: which payload setting sets that tilt.)*

imago-cli, 2026-10-16, from pitch 15.5° yaw 24.4° in follow: `GB_MODE` = 4 was acknowledged,
the payload reported `GB_MODE` 4 and then its whole parameter list (unrequested, as after a
restart of its settings service) with `GB_MODE` back to 2, and the gimbal was at pitch −0.3°
yaw 0.2°: it centres and returns to the mode it was in.

## Gimbal travel

Orus L: tilt +40° to −120°, pan ±320°, roll ±40° (operator's figures, 2026-10-15). The gimbal
reports its yaw wrapped to ±180 in both `GIMBAL_DEVICE_ATTITUDE_STATUS` and
`MOUNT_ORIENTATION` (checked on a 24 min flight log: never beyond ±180), so nothing on the wire
says how far along the pan travel it is. The core follows the yaw against the nose across the
±180 wrap (`imago_state.gimbal_pan_deg`, "pan"), assuming the gimbal sat within ±180 when first
seen. Whenever the yaw is within ±30° of the nose the pan is the yaw itself (±360 is out of
reach with ±320 of travel), which heals a wrong start, a change of heading source or a slew
missed in a gap; a reading past ±335 also shifts it by 360. Within 30° of the stop,
`gimbal_pan_near_limit` is set (cleared 10° lower) and the apps warn. *(The limits themselves are unverified
against the gimbal: it is not known what it reports when it hits the stop.)*

## Gimbal control (`GIMBAL_DEVICE_SET_ATTITUDE`, 284, to the gimbal)

- By rate: `q` all NaN, `angular_velocity_x/y/z` = roll / pitch / yaw rate in rad/s.
- By angle: `q` from roll / pitch / yaw (yaw −180..180, pitch −90..90), angular velocities NaN.
  0/0 exactly (the identity quaternion) is ignored (2026-10-27, see the recentre section).
- `flags` are copied from the latest `GIMBAL_DEVICE_ATTITUDE_STATUS` so the mode is preserved.
- Rates: with the web setting "Gimbal Control – Autospeed" (GIMBAL page, port 8000) **on**,
  the gimbal turns at about a quarter of the rate asked, the same directly and through PX4
  (−20°/s gave 4.7-5.5°/s, −30°/s gave 7.8°/s; zoom 1x, ground tests 2026-10-27; pitch 26 %,
  pan 16 % on 2026-10-28). With it **off** it turns at what is asked once under way (pitch
  ~17-19°/s for 20, pan ~30°/s for 30; 2026-10-28), but starts ~0.5-0.7 s late and keeps going
  at full speed ~0.7 s after the stop, so it stops ~1.5 s later (15-30° past at 20-30°/s).
  *(Unverified: whether gTune's control smoothing, `RC_LPF_*`, causes that lag.)*
- **Software v307.54 (2026-12-22, `logs/bench-20261222-autospeed.tlog`, pan at ±15°/s, direct): both are
  fixed.** Autospeed off: 14.2-16.6°/s at 1x, 4x and 10x, and no coast after the stop. On: 15-20°/s
  at 1x, 4.1-4.3 at 4x, 1.6-1.7 at 10x, so the rate is divided by the zoom, as it should. The apps
  already stop their own zoom compensation while it is on. *(Not measured: pitch, through PX4,
  and slow rates with it on: at 10x a rate under ~20°/s should fall below the 2°/s floor, though
  15°/s still turned at 1.6.)*
- Rate floor (Autospeed off, through PX4's gimbal manager, 2026-11-09, `logs/umbral-20261109-1234`):
  rates under about 2°/s are **ignored**: 0.25, 0.5, 0.75, 1 and 1.5°/s did not move it in 5-9 s,
  pan or pitch, either direction; 2 and 3°/s gave 1.94-2.06 and 2.98-3.07°/s. The same at zoom
  1x and 10x (the camera reported 10.0x), and 20°/s at 10x gave 18-19.5°/s: zoom does not change
  the gimbal. PX4 forwarded 0.5°/s unchanged. *(Unverified: whether the floor is exactly 2 or
  somewhere in 1.5-2, and whether the firmware truncates to whole degrees per second.)*
- Under the floor (same setup, `logs/lento-20261109-1311`, zoom 10x): pulsing 2°/s and 0 does not
  work. On 0.1 s pulses only 20-36 % of the average asked came out, longer pulses showed as
  jerks, and a 30 Hz sigma-delta gave 138 % of 1°/s and 50 % of 0.5°/s. Angle setpoints stepped
  every 1/30 s are followed exactly and smoothly: 8.06° for 8° at 1°/s, 4.02° for 4° at 0.5°/s,
  2.13° for 2° at 0.25°/s. The core's fine aim (`imago_gimbal_set_fine_aim`) uses that.
  The first angle, the gimbal's own reported attitude, moved it +1.5° in yaw (24.30 asked,
  25.84 reached) and every later angle kept that offset. PX4 forwarded our setpoint (flags 60,
  `YAW_IN_VEHICLE_FRAME`) with flags 28 (no frame flag, `YAW_LOCK`).
  *(Unverified: the cause of the offset; whether it also appears directly to the gimbal or with
  the yaw in the earth frame; how fast the gimbal follows angle setpoints.)*
- The yaw offset again (2026-11-09 16:23, `logs/fino-20261109-1623`): at every settled hold the
  gimbal sat 1.5-2.2° right of the yaw sent (+1.58, +1.90, +2.14, +2.21, +2.03 through PX4's
  manager; +2.01 directly with `GIMBAL_DEVICE_SET_ATTITUDE`), whichever way it came from, and
  0 in pitch. Not the heading: PX4's `ATTITUDE.yaw` was −9° and the gimbal's `delta_yaw` 0
  throughout.
- **The cause** (2026-11-09 16:58, `logs/fino2-20261109-1658`): the Orus L takes the yaw of an
  angle setpoint in its own absolute frame, the `yaw_absolute` it reports in
  `MOUNT_ORIENTATION` (265, about 6 Hz), whatever the frame flags say. In every session the
  offset was exactly −(`yaw_absolute` − `yaw`): −1.5..−1.7 at 13:11 (offset +1.5..+1.7),
  −1.6..−2.2 at 16:23 (+1.6..+2.2, also directly), +15..+18 at 16:58 (−17..−18: angles of −50.8,
  −91.0 and 172.0 settled at −69.1, −109.3 and 155.0). That reference moved between sessions,
  perhaps with the reset (CENTER) of 16:23 *(unverified)*. Fine aim now sends
  nose yaw + (`yaw_absolute` − `yaw`). Its earlier version kept the target within 2° of the
  reported attitude; with the 18° offset that chased the gimbal and spun it off to one side at
  ~25°/s for every small stick input.
- In flight `yaw_absolute` is fixed over the ground and the offset is not constant (flight
  2026-11-13, Quest, through Herelink and PX4's manager, `quest-1794589738.tlog`): loitering
  at 3-9°/s with the gimbal in lock (flags 60: roll, pitch and yaw lock, yaw in the vehicle
  frame), `yaw_absolute` stayed within 0.2° (93.1..93.3 over 4 s) while `yaw` ran from 156° to
  128° and `yaw_absolute − yaw` followed the heading. Fine aim's target, a yaw to the nose
  with the live offset added, was therefore a direction off the nose: at 19× the first
  setpoint was 7° off (the two reports it combined were 0.15 s apart) and the gimbal was
  dragged 22° in 2 s; it happened again and again in that flight. Since then, while the gimbal is in
  yaw lock and something aims, the offset is frozen where the aiming started and the gimbal's
  yaw in that frame is `yaw_absolute` minus it (`AimFrame`); head tracking by angles uses the
  same frame, so in lock the head moves the camera about a direction fixed over the ground.
  `orus-sim --turn-rate` turns the vehicle. *(Unverified in flight with the fix.)*
- Through Herelink with PX4 forwarding (same flight): `COMMAND_ACK` came back for every
  command, but `PARAM_EXT_ACK` for 7 of about 40 settings (the settings themselves were
  applied: the payload's data streams showed the new view and palette within 1-10 s), and no
  `V2_EXTENSION` (248) at all, with `TRACK_MODE` = 1 acknowledged: AI detection boxes do not
  reach the app on that route. The autopilot's `GLOBAL_POSITION_INT` (1.7 Hz), `VFR_HUD`
  (1.4 Hz), `SYS_STATUS` (0.3 Hz) and `ATTITUDE` (5 Hz) do.
- Fine aim with that fix, through PX4's manager (2026-11-10, `logs/claude-fino-20261110-1022`,
  zoom 2x, offset −0.1..−2.4° that session): 0.5, 1.5 and 1°/s gave 3.01, 7.62 and 3.99/3.94° for
  3, 7.5 and 4°; 5°/s then 1°/s and 1.8/2.2/1.8°/s gave 14.48 and 11.86° for 14 and 11.6°. No
  start moved it more than 0.11° in its first 0.6 s, nothing moved backwards, and after the
  release the last setpoints (ours and PX4's) were zero rates and it stayed put for 8 s.
- The same morning the gimbal hung at pitch −88.7° (yaw −173.8°) reporting `YAW_LOCK` flags
  (60) and ignored rates through the manager (forwarded by PX4) for 4 s: its motors were
  off. `GB_MODE` 4 made it report `RETRACT` (mode off, sagging to −34.7°), and `GB_MODE` 1 (lock)
  powered it: pitch swung to +33°, then it centred itself to 0/0 within ~6 s and obeyed again.
  Neither `GB_MODE` set was acknowledged. *(Unverified: how it got there; the flags it
  reported did not tell.)*
- Starting angles from the reported attitude right after a fast rate pulled the gimbal back
  (5°/s then 1°/s): it keeps going ~0.7 s and the report lags. Fine aim now stops it and waits
  for the reports to settle.
- PX4's manager keeps resending its last setpoint to the gimbal (about every 0.5 s in the
  forwarded copies) also after the release (primary 0/0): an angle from fine aim stayed in
  force. With "Gimbal direct" (`proto 2`) our commands then fought it, the gimbal jumped
  between the two, and after `rate 0 0.5` directly it turned on its own at ~5°/s (its own
  report: 4.6-5.5°/s) for 17 s through three zero rates, until the app's CENTER (GB_MODE 4).
  *(Unverified: why the gimbal ran.)* The core now leaves a zero rate as the manager's last
  setpoint (end of every hold, release, protocol change, session stop). Do not send direct
  commands while PX4 is the gimbal manager (its output keeps streaming), and do not run the
  app and `imago-cli` at the same time (same identity, 1/193).
- Sign of the rates against the reported attitude. Yaw, through PX4's gimbal manager, lock
  mode, zoom 10x (2026-11-09, `lento-20261109-1311`): `rate 0 2` raised the yaw and
  `rate 0 -2` lowered it: **a positive yaw rate raises the reported yaw**. *(Unverified: the
  pitch sign.)* `tools/tlog-rate-sign.py` reports the sign and the rate ratio from any `.tlog`.
- Head tracking (a VR headset driving the gimbal, `imago_head_track_*`). Two Quest tests
  (2026-11-09 and 2026-11-10) with a loop of rates on `GIMBAL_DEVICE_ATTITUDE_STATUS` (gain 3
  deg/s per degree) turned the gimbal the right way but past the head's angle, to its stops,
  the second time ending in the loop's own "moved away" guard: the late start and the coast of
  rates (above) make that loop unstable. It now streams angle setpoints with the
  `yaw_absolute − yaw` offset, as fine aim does. *(Unverified on the headset: how fast the
  gimbal follows angles that move at head speed, tens of degrees per second; the ground tests
  stepped them at 0.25 to 1°/s, and single jumps of 30-45° took about 2 s.)*
- Fallback for angles beyond the quaternion range: `MAV_CMD_DO_MOUNT_CONTROL` (205) with
  p1 pitch, p2 roll, p3 yaw, p6 input mode (1 angle, 2 rate), p7 `MAV_MOUNT_MODE_MAVLINK_TARGETING`.

Before rate control, the SDK example sets `RC_MODE` = 1 (standard) with `PARAM_EXT_SET`
*(unverified whether this is required; it may also change how the pilot's RC drives the gimbal)*.

Telemetry: `GIMBAL_DEVICE_ATTITUDE_STATUS` (285) gives the quaternion, rates and flags.
Mode from flags: `RETRACT` → off, `YAW_LOCK` → lock, `NEUTRAL` → reset, bit `0x4000` → mapping,
otherwise follow. Some firmware also sends `MOUNT_ORIENTATION` (265).

Frames, as MAVLink defines them: roll and pitch are always relative to the horizon. Yaw is
relative to North when `YAW_IN_EARTH_FRAME` (64) is set, relative to the vehicle's nose when
`YAW_IN_VEHICLE_FRAME` (32) is set, and, with neither, relative to North only if `YAW_LOCK` is
set. `delta_yaw` (an extension field, rad) is the vehicle heading that relates both frames; it
is missing from older senders. Without it the core uses the autopilot's `ATTITUDE.yaw` when
the autopilot's telemetry shares the link (Herelink forwarding). *(Unverified on the Orus L:
which frame flags it sets in lock mode and whether it fills `delta_yaw`. Check by turning the
aircraft in lock mode and watching yaw, bearing and heading in `imago-cli`.)*

## Gimbal through the autopilot (gimbal manager, MAVLink gimbal protocol v2)

When PX4 sits between the ground and the Orus L (TELEM2), it can act as the gimbal manager and
the Orus L as the gimbal device. Field test 2026-10-14: with PX4's mount on RC input
(`MNT_MAN_ROLL` on AUX2 driving the zoom), neither this app nor QGroundControl could move the
gimbal until the AUX2 dial was turned, and tracking found targets but did not turn to them:
PX4 and the app were both commanding the gimbal. The app's "Autopilot gimbal manager" option:

- PX4: `MNT_MODE_IN` and `MNT_MODE_OUT` = MAVLink gimbal protocol v2. The app must reach PX4,
  e.g. through Herelink MAVLink forwarding.
- Take primary control: `MAV_CMD_DO_GIMBAL_MANAGER_CONFIGURE` (1001) to the autopilot,
  p1/p2 = **our own** sysid/compid (PX4 reads -2 as the autopilot itself, not the sender),
  p3/p4 = -1, p7 = 0. Give it back: p1/p2 = -3 (release if the sender holds it). The app takes
  control once per connection, as soon as the manager's status arrives, unless a ground station
  holds it, and not again after a link blip. On disconnect the core sends the release three
  times whatever the last status said (it is a no-op if someone else holds it). The gimbal rail
  toggles it.
- Move: `GIMBAL_MANAGER_SET_ATTITUDE` (282) to the autopilot, same q / angular velocity layout
  as `GIMBAL_DEVICE_SET_ATTITUDE`, `gimbal_device_id` 0. PX4 ignores it from anyone but the
  primary controller.
- Who holds it: `GIMBAL_MANAGER_STATUS` (281) from the autopilot, asked every 2 s with
  `MAV_CMD_SET_MESSAGE_INTERVAL` at 500 ms.
- RC takes it back (2026-11-09, `logs/lento-20261109-1304`, `umbral-20261109-1305`): with the app
  in control, a touch of the Herelink's sticks or wheel (RC channel 5 from 1514 to 1541, or
  channels 3-5) made PX4 give primary control to itself (1/1) within a second, with no
  MAVLink command. The app then could not move the gimbal through the manager ("Gimbal
  direct" still worked), since it takes control only once per connection and never from
  someone who holds it. *(Unverified: PX4's `MNT_MODE_IN` on that aircraft; MAVLink gimbal
  protocol v2 alone should leave RC out.)*

Zoom, photo, video, gimbal mode, recenter and tracking still go to the Orus L directly.

## Wi-Fi bursts

Field logs 2026-10-14 (Herelink hotspot, iPad Pro, two `.tlog` of 4 min, analysed with
`tools/tlog-bursts.py`), while the app sent nothing but its heartbeat:

- 144 holds longer than 250 ms in 252 s, **124 of them 410-430 ms long**: four beacon
  intervals of the access point (4 x 102.4 ms). Their timing bears no relation to our
  heartbeat, so the radio wakes on the beacon, not on our sends.
- The autopilot's messages (serial into the Herelink air unit) and the payload's (Ethernet
  into it) never share a datagram yet stop and resume together: the hold is after the point
  where they join, on the Wi-Fi hop or in the iPad, not on the air link.
- The screen recording of the same minutes shows the video frozen 400-500 ms about twice a
  second, then ~80 ms of motion. The HUD meanwhile said lost 0, jitter 1.4 ms, "behind live"
  8 ms (that figure is the minimum over the last second); only "Frame gaps" shows it.
- While the joystick streamed commands (30 a second), the holds were gone: largest gap
  ~100 ms, p99 48 ms.
- Lost messages by sequence number (autopilot 9-10 %, gimbal 34-38 %) are the same idle and
  active: upstream limits (TELEM2, forwarding), unrelated to the bursts; the access point held
  everything back without loss.

So the iPad's Wi-Fi dozes while it transmits nothing (Apple's adaptive beacon skipping) and
gets the downlink in bursts, video included; steady outgoing traffic keeps it awake. The
remedy is that traffic: `wifi_keep_awake` ("Keep Wi-Fi awake (experimental)" in the profile,
off by default) sends one zero byte every 33 ms to a discard port (9) on the nearest hop,
whether or not video runs: with Herelink forwarding (listen mode) the MAVLink peer, which is
the ground unit on the Wi-Fi hop; otherwise the host the video comes from when its URL names
a private IPv4 address (the ground unit, a travel router), so nothing crosses the air link;
only without one, the MAVLink peer *(since 2026-12-02; unverified with a real Herelink or
Beryl that the nearer target keeps the radio awake just as well)*. A first version sent an empty RTCP receiver report to the
stream's RTCP port: with the Herelink the video then stalled again and again (field test
2026-10-14), so the RTSP server must never get these. Whether the discard-port version removes
the holds with the Herelink is still to be measured ("Frame gaps" and a `.tlog` idle, with the
option on, and with the joystick moving).

Another RTSP viewer on the same iPad looks smooth because it buffers: it shows each frame by
its timestamp, typically 0.5-1.5 s behind, which swallows a 430 ms hold. This app shows each
frame the moment it arrives, so a hold shows as a freeze. Optional playout smoothing
(`video_smoothing_ms`, "Smoothing" in the profile, off by default) delays each frame by the
smoothing minus how late it already is against the fastest frame of the last 2 s: frames of a
burst go back to the stream's own pace, a frame later than the smoothing is shown at once, and
the delay never grows. With orus-sim `--burst 3` and 100 ms, no screen update gap above 51 ms
remained (without it, most gaps were 85-102 ms). It cannot hide the 410 ms holds above (that
would take ~500 ms of delay); it is for the 30-100 ms clumping that remains with the radio
awake. The HUD's "Frame gaps p95 / max" shows how bursty the link is (about one frame period
when smooth).

## Video holds through the Herelink (field test 2026-11)

Flight over the sea, aircraft about 1 km out, Herelink ground unit and an Android tablet on
its Wi-Fi hotspot 3 m apart with no other networks around, video from the ground unit's RTSP
server; no `.tlog` was recorded. The same symptoms had been seen on a Windows PC on the ground
unit's USB tethering, where there is no Wi-Fi hop at all. On the Herelink's own screen the
video almost never froze; on the tablet it froze repeatedly, the app said "Video over TCP:
UDP did not get through" several times, "Video: no video packets after PLAY" at each freeze
and "VIDEO 1.0 s BEHIND", and the operator felt it got worse while slewing or zooming (bigger
P-frames: more packets per frame, so more loss per frame, which is consistent but unmeasured).

Reading the core explained the chain, which is the same on every platform because the whole
reception policy lives in `core/src/video/video_receiver.cpp`:

1. A hold of 2 s without RTP packets tore the RTSP session down and reconnected. The
   reconnect's PLAY landed while the hold was still on, and 3 s later the session ended with
   "no video packets after PLAY".
2. In AUTO transport that one empty UDP session switched the receiver to TCP for the rest of
   the connection (hence the repeated TCP notice, once per later restart).
3. Over interleaved TCP every lost packet becomes a retransmission and head-of-line blocking:
   frames arrive late in bursts (the "1 s behind"), the lag guard restarts the session every
   10 s, and each restart was another multi-second freeze, with the connect panel over the
   picture.

Where the holds come from is not settled: the tethered PC shows they are not only the
tablet's Wi-Fi; the ground unit's RTSP output stalling while its own player conceals the loss
of the radio link is the likely source *(unverified; needs a `.tlog` with the detailed log
and the HUD's "Frame gaps" next to the Herelink's own RSSI)*. What the app does about it
since this test: a stall restarts the session only after 5 s, AUTO falls back to TCP only when
UDP has never delivered a packet in the connection (two empty UDP sessions in a row), and the
apps keep the last picture with a "VIDEO FROZEN x.x s" or "VIDEO RECONNECTING…" badge instead
of the panel. `orus-sim --udp-hold MS` reproduces the hold on the bench.

Windows on the ground unit's USB tethering, to check before the next flight *(unverified)*:
the firewall must allow the app on private networks (inbound UDP blocked is the one case where
the fall-back to TCP is right), and the RNDIS adapter's power management should be off.

## Holds on the ground side, and what a buffer covers (flights of 2026-12-01)

Two flights with the Herelink's video through the travel router (ground unit → USB tethering →
Beryl with MediaMTX → Wi-Fi → the device), detailed logs `imago-2026-12-01T174045.tlog` and
`imago-2026-12-01T190220.tlog`, read with the app's own `vid_*` figures:

- **Far leg, weak radio** (second flight, 2.2–2.8 km from take-off): the Herelink reported
  RSSI −104…−106 dBm with noise near −111 dBm (SNR ≈ 6 dB); its stream fell from 4.3 to
  2.1–2.6 Mb/s and 23–28 fps, the lag had peaks of 0.7–1.4 s and the lag guard restarted the
  session four times in 27 min, each costing 1–2 s without frames. Video gaps of 300 ms or
  more came with an equal MAVLink hold only 6 % of the time: this part is upstream of the
  ground unit's RTSP output, not the Wi-Fi hop.
- **Holds of 410–430 ms about 1.6 times a second** from 13:17:55 of the second flight, with a
  better radio (−91…−102 dBm, 0.3–1.8 km): every sender's MAVLink rate halved, including the
  ground unit's own messages (42/x, its `RADIO_STATUS` from one every 0.6 s to one every 3 s),
  which never cross the radio, while the video lost 3 packets in the whole flight. So these
  are on the ground side (ground unit → router → device). *(Unverified: what started them,
  which device recorded, and whether "Keep Wi-Fi awake" was on.)*
- **What the gaps look like** over both flights: the longest gap between frames in each 2 s
  window was 220–416 ms at the median, ~600–680 ms at the 99th percentile and over 1 s in
  0.1–0.2 % of the windows; no stall reached the 5 s that restart a session. Packets lost on
  our hop: 3–16 per session in the second flight, up to 224 in one session of the first.
- **Keyframes**: a sample of the stream kept from 2026-10-13 (1080p H.264 High, no B-frames)
  has one every 61 frames, about 2 s, each ~155 kB against ~9 kB for the other frames
  *(unverified that the Herelink still sends that; detailed recordings now carry it
  as `vid_key_ms`)*.

What the app does about it since: a view-only session shows the video through a buffer
(`imago_config.video_buffer_ms`, `core/src/video/playout_delay.*`) whose delay follows the
link from 150 ms up to 1 s, which covers nearly all of those gaps; a session that steers is
unchanged, because 150 ms of smoothing would cover only 3–13 % of them and the cure there is
the source of the holds (a cabled operator device, "Keep Wi-Fi awake"). Bench: `orus-sim
--burst N` and the "view buffer" tests in `core/tests/test_video.cpp`.

## UDP video through a router doing NAT *(unverified)*

Written 2026-11-13, before the bench test of `docs/pruebas/video-beryl-mediamtx.md`: a travel
router (GL.iNet Beryl AX) on the Herelink ground unit's USB tethering, the devices on the
router's own network. Nothing here has been measured on that set-up yet.

The receiver names its UDP port in SETUP (`client_port`) and the server sends RTP to that port
at the address the RTSP connection came from, which behind such a router is the router's.
The router maps a way back only for a port something has left from, and the receiver sends
nothing from its RTP port, so the packets should be dropped there: the session gets no packet,
and in AUTO transport the receiver used to end on TCP, with every loss on the Wi-Fi hop turned
into delay.

What the core does about it (`video_receiver.cpp`): once a UDP session has ended with no
packet, and none ever had one in this run of the receiver, the next UDP sessions send a
12-byte datagram (an RTP header with nothing after it, as other RTSP players send for the same
purpose) from the RTP port to the server's RTP port (`server_port` of the SETUP answer),
before PLAY and then every 500 ms until the first RTP packet arrives. After that nothing more
is sent: the server's own packets keep the mapping alive. The event text is "no RTP over UDP,
opening the NAT". In AUTO, if that session gets no packet either, the receiver goes to TCP as
before ("no RTP over UDP, switching to TCP"), after the same two sessions.

It is never done in the first session, and nothing ever goes to the RTCP port, because of
the 2026-10-14 finding above (30 receiver reports a second to the Herelink's RTCP port
stalled its video): a server gets nothing from us while UDP gets through by itself. The
exposure that remains is a first session that fails for another reason (a hold right at
connect on the Herelink's own hotspot): the receiver cannot tell that from a NAT, so for the
rest of that run every new session sends the datagram to the Herelink's RTP port, once if
video starts at once and up to seven times over 3 s if the session starts during a hold. The
target is the RTSP server's address; a `source=` in the SETUP answer is not used.

To confirm on the bench with the Herelink:

- that the router drops the RTP of the first session (the event above appears ~3 s after
  connecting);
- that the Herelink's SETUP answer carries `server_port` and its RTP leaves from that port
  (without it the receiver has nothing to send to, and AUTO ends on TCP as before);
- that the video then arrives over UDP and the Herelink's server keeps sending: no repeated
  "video stalled" in the minutes after.

`orus-sim --nat` reproduces the router: its UDP reaches the client only once a datagram has
arrived from the client's RTP port (`test_video.cpp`: "gets through a NAT once the receiver
opens it", "with UDP transport keeps opening the NAT").

MAVLink behind the same router (reported by the operator on 2026-11-17, with the Beryl AX on
the ground unit's USB tethering; no log): a profile in listen mode got nothing, and a profile
with the Orus L's address (192.168.144.240) works. That is what a NAT does to each route: the
Herelink forwards MAVLink to UDP 14550 of its own clients, which here is the router, and the
router has no mapping for it; MAVLink sent to the payload's address opens its own way back.
Without the forwarded stream the app gets none of the autopilot's messages, so
`imago_state.vehicle_altitude_*`, `vehicle_position_*`, `vehicle_speed_*` and
`vehicle_battery_*` stay invalid (the Quest's map shows "No aircraft position" on a dark
panel, whatever tiles are stored), and the autopilot's gimbal manager is out of reach. A UDP
port forward on the router (14550 to one device) should bring the forwarded stream back to
that device *(unverified)*.

Bench, 2026-12-01 (Beryl AX on the ground unit's USB tethering, a Mac on the router's
network, measured with `traceroute`, `ping` and a read of the payload's web page): the path to
the Orus L is router → ground unit (192.168.42.129) → 192.168.144.240, so the Herelink does
route its tethering clients to the 192.168.144.x network; 5 of 5 pings, 20 to 173 ms, and
`/setup-ir-camera` answered 200. That held only once the router had a route for
192.168.144.0/24 through the ground unit: with a second uplink (the office network) as its
default route, the router sent everything for 192.168.144.x out that way, while video still
worked because 192.168.42.x is directly attached. In the field the tethering is the only
uplink and no route is needed. MediaMTX on the router served the ground unit's stream as
`rtsp://192.168.8.1:8554/herelink` (H264) the same day.

Both at once, since 2026-11-17: `imago_config.telemetry_port` makes a session by address
also listen on a UDP port for that forwarded stream (the Quest app sets 14550; `imago-cli
--telemetry-port N`). It is a second socket that only receives. From it the autopilot's
`ATTITUDE`, `VFR_HUD`, `GLOBAL_POSITION_INT` and `SYS_STATUS` fill `vehicle_*`, and a
detailed recording keeps every message that is not the payload's own (those come on the
link; taken twice their acknowledgements would settle twice) nor this session's. The
autopilot's heartbeat and gimbal manager status are not taken: that session does not go
through the autopilot. Assumed and *(unverified)*: that the Herelink keeps forwarding to a
client that never sends anything back on that port (in listen mode the app answers the
sender). Behind a router doing NAT the stream still has to reach the device (the port
forward above). `orus-sim --autopilot --forward HOST:PORT` plays the ground unit: everything
also goes to that endpoint and the autopilot's messages only there (`test_session.cpp`:
"the aircraft's telemetry comes from the port a ground unit forwards to"). With `wifi_keep_awake` on, the keep-awake datagrams go to the
nearest hop: in listen mode the ground unit; with the payload's address, the host of the
video URL when it is a private IPv4 address (the ground unit or the router), and only without
one the Orus L itself, across the radio link (one byte, about 30 a second).

Rate by route behind the same router (reported by the operator on 2026-12-16; no log, and
the day of the test was not given; two devices ran the app, the one measuring and another,
beside the ground unit itself): in
listen mode the tracker's values arrived about 18 times a second, which is what the core
asks for (`TrackX`…`TrackStatus` every 50 ms, 20 a second); with the Orus L's address, about
6 a second with silences between them, and on other occasions MAVLink by address was slow or
did not work at all through the Beryl. So behind the router the route by address, the one
the 2026-11-17 note found working, is the poorer one for everything that follows the
payload's streams (the tracking box, the AI boxes, the laser range), and the forwarded
stream is the one to prefer where the router lets it reach the device (the port forward
above). Not established *(unverified)*:

- whether the listen-mode figure was taken through the router too (with a port forward) or
  on the ground unit's hotspot, and whether the route by address is just as slow on that
  hotspot, without the router;
- the cause. Two candidates, in the order to check. Several devices by address at once:
  behind the router they all reach the payload from one address, and if the payload sends
  its UDP to one peer, or to whoever spoke last, each device gets a share and silence for
  the rest: with the two devices of this test, about half on average, in runs and silences
  as reported, and less for the one that speaks less often (a view-only session counts, it
  still sends the periodic requests; which route the second device used was not given, and
  in listen mode it would not take part). Or the path: by address the datagrams cross the
  router's NAT, the ground unit's tethering and the Herelink's Ethernet bridge, where the
  2026-12-01 bench saw pings from 20 to 173 ms, while the forwarded stream comes down the
  autopilot's serial port and the radio's own MAVLink channel.

To tell them apart: one device alone by address through the router, counting the tracker's
values again (close to 20 a second means the devices were sharing); the same device by
address on the ground unit's hotspot; and a detailed `.tlog` of each run for
`tools/tlog-bursts.py` (gaps and loss per sender).

## Other controllers

The Orus L takes commands from more than one place: over Ethernet (this app, Payload Plus) and on
its serial port from the autopilot (TELEM2 on a Cube), which also relays a GCS such as
QGroundControl. Field test 2026-10-14: the zoom sometimes went back to 1x on its own, in this
app and in QGroundControl alike. The autopilot is PX4, which routes MAVLink between its links:
a zoom command from QGroundControl or from a Herelink controller button mapped to the camera
reaches the payload through PX4 on the serial port, invisible on Ethernet. *(Unverified which.)*
PX4's flight log (`vehicle_command` topic) and a passive tap on the TELEM2 wires show it; with
`MAV_<n>_FORWARD` on for TELEM2, the payload's acknowledgements also reach the Herelink side.

Several apps at once (flight 2026-10-27): every copy of this app is 1/193, the SDK's identity,
so the payload, PX4's gimbal manager and the apps cannot tell them apart. The iPad received the
acknowledgements of an Android tablet's commands (a `GB_MODE` 4 and failed `C_V_Z_SPD` /
`C_V_F_SPD` sets it never sent), PX4 passed on gimbal rates the iPad did not send, every copy
reports "this app" holding the manager when one does, and one copy releasing it (or closing,
which releases it) takes it from all. A distinct identity per device needs the payload to
accept another one *(unverified; `imago-cli --sysid N --compid N` is there to try it)*.

The payload acknowledges each command to its sender, so a `COMMAND_ACK` from the payload whose
target is another system/component is a command someone else sent; the core reports it as
`IMAGO_EVENT_FOREIGN_COMMAND`. Whether those acknowledgements reach this app depends on the
route: with Herelink MAVLink forwarding (listen mode) it sees what the ground unit routes,
direct to the payload's IP it may not. A zoom move this session did not ask for is reported as
`IMAGO_EVENT_ZOOM_CHANGED_EXTERNALLY` either way. Recording a `.tlog` (app HUD, or `imago-cli
--tlog`) keeps everything, including the autopilot's `RC_CHANNELS` when it is forwarded, plus
once a second the app's own measurements as `NAMED_VALUE_FLOAT` from its component (written,
never sent): `vid_kbps`, `vid_fps`, `vid_gap95`, `vid_gapmax`, `vid_lag_ms`, `vid_jitter`,
`vid_lost`, `vid_late` (packets that arrived after their successor), `vid_bad` (frames with
packets missing), `vid_buf_ms` (the view buffer's delay), `vid_key_ms` (time between
keyframes), `vid_decode`, `vid_shown`, `cmd_rtt_ms`, `mav_gaps`, `gb_pan_deg`.
`tools/tlog-bursts.py` summarises them.

## Web settings (HTTP, port 8000)

Read on 2026-10-16 from a Mac through Herelink (firmware v3.0.5, build August 7, 2025; the
server is Werkzeug's development server on Python). Plain HTML forms rendered on the server:

- No JSON API, no authentication, cookies or CSRF token. The current values are in the page:
  each `<input>`'s `value` and the `selected` `<option>` of each `<select>`.
- `GET /setup-ir-camera` → 200 with the IR page. Each section's Apply is
  `POST /setup-ir-camera` (`application/x-www-form-urlencoded`) with only that section's fields
  plus `submit=Apply`; the answer is `302` back to the page. A post of one section leaves the
  others as they were (checked byte for byte).
- "Isotherms Regions": `IsoTherms_Status` (0 disable, 1 enable), `Threshold` (°C, 0..550,
  integer), `Measurement_Range` (0 "-20~150 °C", 1 "-20~550 °C"; probably the IR gain). The
  page's script for it belongs to another camera variant (12 colour regions) and fails on this
  one, so nothing in the page says what the threshold colours *(to be seen on the payload)*.
- "Environmental Factors": `Atmos_Temp` (K, 100..500), `Distance` (m, 0..255),
  `Emissivity_Target` (%), `Humidity` (%), `ModifyB`, `ModifyK` (0..255, undocumented; 100
  looks like 1.00), `Window_Reflect_Temp` (K), `Temperature_Unit` (0 °C, 1 °F, 2 K).
- "IR Camera": `Scale` (0 original, 1 full screen), `Draw_Overlay` (the measurement box and
  Max/Min/Mean text in the picture), `Roi_Measurement` (0 small .. 2 large, 3 full screen),
  `FFC_Mode` (0 manual, 1 auto), `FFC_Period` (minutes, 0..100). Comments in the page hide
  some FFC fields for `Camera_Type` 2, which is what data value 21 reports here.
- Isotherm and environmental changes ask "These changes will apply on the next reboot
  system"; the post itself only saves (link and video stay up). Yet enabling the isotherm and
  changing its threshold show in the picture right after saving, with no restart of the
  service or the system (field test 2026-10-19) *(the measurement range and the environmental
  factors not checked)*. The page's restart actions are `POST /setup-systems` with
  `Reboot_Service=1` (whole system) or `Restart_Service=1` (the VIO service). The second one,
  sent from the app's "Restart camera service…" four times in the flights of 2026-12-01
  (`imago-2026-12-01T174045.tlog`, `…T190220.tlog`): components 26, 101 and 154 fall silent
  for 12.8–13.1 s and the video stays up as a still picture (20–40 kb/s for about 15 s); the
  link and the video come back by themselves. *(`Reboot_Service` not tried.)*
- The same endpoint also takes `Format_Trigger=1` and `Factory_Reset=1`, unprotected; the core
  never sends them. The camera's clock was 8 days behind.

- `GET /setup-gimbal` (read 2026-11-09, `logs/web-gimbal.html`): "Gimbal Control" has
  `<select name="Auto_Speed">` (1 Enable, 0 Disable) and posts to the same URL with
  `submit=Apply` (it worked on 2026-12-22 with the whole form, `Motors_Power`, `Angle_Ctrl_Mode` and
  `Gimbal_Baudrate` as read; applied at once). The page also uploads gimbal and heat-controller
  firmware and loads the gimbal's settings by script from `GET /get-gimbal-settings` (JSON
  with the gTune parameters `STIFF_*`, `PWR_*`, `FILTER_OUT`, `GYRO_LPF`, `FLW_*`, …)
  *(not read yet)*.

The core implements the isotherm and the restarts (`imago_web_*`, `core/src/web/`), and reads
Auto Speed by itself (`imago_state.gimbal_auto_speed`). `imago_web_set_auto_speed` reads the page,
posts the four fields with only that one changed and reads it back (checked on the camera on
2026-12-22, from `imago-cli` and from the iOS app; the other three stayed). What a post with only
some of the fields does is not known; `orus-sim` answers it with a 400.

## Media files (HTTP, port 8000)

Measured on our Orus L on 2026-10-20 from a Mac on the Herelink Wi-Fi (`Werkzeug/3.1.3
Python/3.13.5+gremsy.1`, 174 photos and 24 videos on the card); the request shapes first came
from Gremsy's SDK (`examples/payload_download_media_files.cpp`). Every answer is
`Connection: close`.

- `GET /list-file`: one HTML page with everything, not paginated, no login, no storage
  selector (`/smb-login` is 404; `?storage=sd` changes nothing). Two sections,
  `<div class="important-title">IMAGES</div>` and `VIDEOS`, each a list of `<li class="file-item">`
  with a download link and `<a href="/delete/<name>" class="delete-link">` (on every entry, so
  that link is the reliable way to find the files). No size, date or thumbnail in the page.
  Newest first by file time. The HTML is sloppy (a second `<head>` in `<body>`,
  `</ul class="class-ul">`).
- **Names**: `IMG_EO_<n>.jpeg`, `IMG_IR_<n>.jpeg`, `VID_EO_<n>.mp4`, `VID_IR_<n>.mp4`. One
  shutter press makes the EO and the IR file with the same number and the same time; a
  recording, the two videos. No date in the name, and **the number is not chronological** (the
  10-08 shots were numbered after the 10-19 ones). No radiometric TIFF was on the card.
- `GET /download/<name>` (`HEAD` gives the same headers): `Content-Type`, `Content-Length`,
  `Last-Modified` (the capture time in UTC: the payload's clock was right), `ETag`
  (`"<mtime>-<size>-<checksum>"`), `Content-Disposition: attachment; filename=<name>`. Sizes
  seen: EO photo 9-11 MB (3840 x 2160), IR photo 0.4-0.8 MB (640 x 512), EO video up to 974 MB.
- **Range** is honoured on every file (`206` with `Content-Range: bytes a-b/total`;
  `bytes=0-0` gives the size; past the end `416`; no multi-range). `If-Range` with the ETag
  works, so a download can resume. `If-None-Match` / `If-Modified-Since` answer `304`.
- **No embedded thumbnails**: neither the EO nor the IR JPEGs have an IFD1 or a second JPEG;
  all metadata ends before byte 4 KiB (APP0, APP1 Exif ~600 B, APP1 XMP ~2.7 KB, then the
  image). Exif `Make` `GREMSY`, `Model` `Orus`, `DateTimeOriginal` written as **ISO 8601 with
  the UTC offset** (`2026-10-19T11:53:14-0600`, not Exif's `YYYY:MM:DD HH:MM:SS`), GPS position
  and altitude; XMP has the gimbal attitude in radians and `PinPoint:Latitude/Longitude/
  Altitude/Range` *(presumably the point the camera looks at)*. There is no thumbnail endpoint
  either (`/thumbnail/`, `/view/`, `/preview/` are 404); the page's hover preview loads the
  whole photo.
- **Videos**: `moov` at the end of the file (a player needs the whole file); a recording cut by
  a power loss is left with `mdat` size 0 and no `moov` (unplayable). No audio.
- `GET /delete/<name>`: deletes and answers `302` to `/list-file` **whether or not the file
  existed**; `POST` is `405`. The only proof is the file gone (`/download/<name>` → `404`).
  `Allow` lists `HEAD`, which Werkzeug serves with the GET handler: never send `HEAD` to
  `/delete/`. Deleting one file leaves the other camera's file of the shot.
- `POST /delete-all-images`, `/delete-all-videos`, `/download-all-images`: forms in the page,
  not used and not tried.
- Speed through Herelink: about 1.2-1.6 MB/s (11 Mbit/s); a download with the live video on
  left the video smooth (operator, 2026-10-20). The server answers requests in parallel: the
  list and a Range read during a download took 2-4 times longer, never blocked.

What the core does with it (`core/src/web/orus_media.*`, `core/src/session/media_manager.*`):

- Capture time from the name when it has one, else Exif (both formats), else
  `Last-Modified`; on the Orus L the last two agree.
- Thumbnails: the first bytes of each photo with `Range`, reading stops once the Exif segment
  is in (a few KB here); an embedded thumbnail would be used if a payload had one. A photo
  under 1.5 MiB is fetched whole as its own thumbnail (the IR ones); an EO photo of a pair
  shows its IR twin's picture (user's choice, 2026-10-20), so a 10 MB EO photo is never
  fetched for a thumbnail.
- Pairs: `IMG|VID_<EO|IR>_<n>` with the same number form a shot; the apps show one cell per
  shot and download and delete both files.
- Deletes are checked with `HEAD /download/<name>`: gone (`404`) is success.
- Payloads with a login form or an SD/internal storage choice (described by the SDK, not on
  ours) are recognised: login is reported as unsupported, storages can be switched.

## Payload data streams

The payload manager exposes numbered values. Their rate is set with `MAV_CMD_SET_MESSAGE_INTERVAL`
(511) sent to component 26, where **p1 is the value index below, not a message ID**, p2 is the
interval in µs (0 stops it) and p7 = 1. The values arrive as `DEBUG` (254) with `ind` = index and
`value` = value (older firmware: `PARAM_VALUE` with `param_index`).

| Index | Value |
| --- | --- |
| 0 | EO zoom level |
| 1 | IR zoom level |
| 2 | Laser range (m) |
| 3..6 | Tracked box x, y, w, h (1920 × 1080 pixels; corner or centre *(unverified; 2026-10-16 a box last seen as 0.47, 0.44, 0.07 × 0.12 normalised, presumably from a track at the centre, points to the top-left corner)*) |
| 7 | Tracker status: `(mode << 8) \| state`, state 0 idle, 1 tracking, 2 lost; mode 0 stopped, 1 active |
| 8, 9 | LRF offset x, y |
| 10..12 | Target longitude, latitude, altitude: the point the camera looks at, worked out by the payload (its OSD's TARGET line; requested every 500 ms; 0, 0 without a GPS fix *(the payload's behaviour without a laser return is unverified)*) |
| 13..15 | Payload GPS longitude, latitude, altitude |
| 16..18 | Payload app version x.y.z |
| 19 | View mode |
| 20 | Record source |
| 21 | IR camera type (`ir_camera_type`; requested every 5 s; 2 on our Orus L, its G1 core, 2026-10-16) |
| 22 | IR palette ID (`ir_palette`, 1 s) |
| 23 | IR FFC mode (`ir_ffc_mode`, 0 manual, 1 auto, 1 s) |
| 24 | Gimbal mode |
| 25..27 | IR temperature max, min, mean |

## AI detection boxes (`V2_EXTENSION`, 248)

Enabled with `TRACK_MODE` = 1. The stream rate is set with `MAV_CMD_SET_MESSAGE_INTERVAL` to
component 26 with p1 = 248 (a real message ID this time), e.g. 100 ms. The payload sends nothing
when detection is off, so silence for 1.5 s means "no boxes".

`message_type` = `0x4001`. Payload layout, little-endian, packed:

| Offset | Type | Field |
| --- | --- | --- |
| 0 | u16 | magic `0x4744` |
| 2 | u8 | version (1) |
| 3 | u8 | box count (≤ 20) |
| 4 | u32 | frame counter, increments per packet |
| 8 + 12·i | u16 × 4 | box x, y, w, h (top-left origin, 1920 × 1080 pixels) |
| +8 | u16 | track ID (0 = none yet) |
| +10 | u8 | class ID (COCO-80 on EO; a different model on IR) |
| +11 | u8 | confidence, 0..255 → 0..1 |

The core sends `TRACK_MODE` once (it restarts the tracker) and checks these packets: with none
1.5 s after asking for 1, or packets still coming after asking for 0, it asks again, up to three
times, never while the tracker follows a target or after a new one was given.

**No packets at all with `TRACK_MODE` 1: the detection model** (software v307.54, bench 2026-12-22,
12:57-13:03). `TRACK_MODE` read back 1, a person in the picture, and no packet, neither through the
Herelink's forwarding nor by address with the stream asked for again; the same in Sync with the
tracker in Eagle Eye and in EO with the tracker stopped, and all 77 settings as at 12:21. At 12:02
the boxes had come. Setting the model again on the web page (`/setup-custom-models`, "Default
Models", **Apply**) brought them back. That page lists the models of each camera (ours:
`GREMSY_EO_COCO_CONFIG`, `GREMSY_IR_CUSTOM_CONFIG`) but does not mark the one in use, so an app
cannot tell. Neither the core nor the bench scripts ever wrote to it; what changed the model is not
known *(whether saving another page, such as the gimbal's, does it is unverified)*.

## Other telemetry

| Message | Content |
| --- | --- |
| `CAMERA_CAPTURE_STATUS` (262) | Image and video status, image count, recording time |
| `STORAGE_INFORMATION` (261) | Total, used, available capacity, status |
| `CAMERA_SETTINGS` (260) | Mode, zoom level, focus level |
| `CAMERA_FOV_STATUS` (271) | `camera_device_id`, hfov, vfov |
| `DISTANCE_SENSOR` (132) | Laser range |
| `COMPONENT_INFORMATION_BASIC` (396) | Model, software version, serial number (request with 512 to component 26) |
| `STATUSTEXT` (253) | Recording status text, possibly chunked (`id`, `chunk_seq`) |

From the autopilot (component 1) when its telemetry shares the link, as a Herelink forwarding
MAVLink does. The core follows one vehicle (the first heard, or the payload's system) and
drops each value 3 s after its last message. Seen on a real link in the flight of 2026-11-13
(rates above). `SYS_STATUS` every 3 s is at the edge of that 3 s: the core keeps the battery
for 10 s.

| Message | Content |
| --- | --- |
| `ATTITUDE` (30) | `yaw`: the vehicle heading when the gimbal gives no `delta_yaw` |
| `GLOBAL_POSITION_INT` (33) | `relative_alt` (mm): altitude above home; `lat`, `lon` (0, 0 = no fix) |
| `VFR_HUD` (74) | `groundspeed`, `airspeed` (m/s) |
| `SYS_STATUS` (1) | `voltage_battery` (mV, 65535 = not measured), `battery_remaining` (%, -1 = no estimate) |

### Radio link (`RADIO_STATUS`, 109, from the Herelink)

The Herelink ground unit reports its radio link as `RADIO_STATUS` from **42/68** (its own
system, `MAV_COMP_ID_TELEMETRY_RADIO`). Every app `.tlog` through a Herelink from 2026-10-08
to 2026-11-10 has it, from that sender alone, every 0.60 s (median), with:

- `rssi` and `noise` as **magnitudes in dBm** (95 = -95 dBm): `rssi` 56-113, `noise` 83-122,
  never over 127. SNR = `noise` - `rssi` in those bytes (= RSSI - noise in dBm): 22-33 dB on
  the ground, down to -4 dB in the flight of 2026-10-15 and 0-2 dB in those of 2026-10-08,
  -09 and -27.
- `remrssi`, `remnoise`, `rxerrors`, `fixed` always 0; `txbuf` 100.
- Pauses up to 1-2 s on the ground; 4-20 s in the flights of 2026-10-08 and -27.

Which end measures it (ground or air unit) is *(unverified)*. The air unit also sends
`RADIO_STATUS` to the autopilot every 0.6 s (seen on the Cube's side, 2026-11-17).
QGroundControl reads the byte of a non-SiK radio as signed dBm, and users report -50 to
-102 dBm there: the core takes a byte over 127 as signed dBm (161 = -95) and one under as a
magnitude, so both encodings read right *(the signed form unverified on a Herelink)*. 0 and
255 are no reading.

The core (`core/src/payload/radio_link.*`) takes it from component 68 of the first system
heard, on the payload's link or the forwarded stream (`telemetry_port`), and gives
`imago_state.radio_*`: RSSI, noise and SNR in dBm/dB, and a level. The thresholds follow the
analysis of the flight of 2026-11-17 (the SNR fell to about 0 dB before each cut) and the
Herelink's sensitivity (-99 dBm at 20 MHz, some 3 dB less at 10 MHz): weak under SNR 6 dB;
critical under SNR 3 dB or RSSI -99 dBm; lost after 5 s without one (a pause of 3-4 s
happens in every flight). The level worsens at once and improves only after 3 s, since
readings swing a few dB every 0.6 s.

`RC_CHANNELS.rssi` is not the radio's: PX4 fills it from an analog RSSI pin that is not
connected on our aircraft (a constant 47; the Herelink's SBUS carries no RSSI). The core
ignores it. `orus-sim --radio 72,100` plays the ground unit's radio (`test_session.cpp`:
"the radio's RSSI and SNR from the Herelink's RADIO_STATUS").

// orus-sim: stand-in for a Gremsy Orus L during development.
//
//   orus-sim [--port 14566] [--rtsp-port 8554] [--video clip.h264] [--fps 30]
//            [--push 127.0.0.1:14550] [--forward 127.0.0.1:14550] [--no-ack] [--no-read] [--heading 30] [--rate-scale 0.25] [--rate-reversed]
//            [--rate-floor 2] [--rate-delay 700] [--angle-yaw-bias 2] [--turn-rate 6] [--autopilot]
//            [--radio 72,100]
//            [--lag 800] [--lag-every 20] [--lag-catch-up] [--burst 3] [--udp-hold 4000]
//            [--nat] [--gimbal-mode-param] [--no-isotherm] [--web-port 8000] [--media-rate 500] [--verbose]
//
// MAVLink is answered on --port. Video is served at rtsp://<this host>:<rtsp-port>/live, and
// the web settings page (the isotherm) at http://<this host>:<web-port>/setup-ir-camera, the
// media files (three invented flights) at http://<this host>:<web-port>/list-file;
// --media-rate caps downloads at that many kB/s, as a datalink would.
// Without --video the frames are synthetic and not decodable (enough for protocol tests).
// --lag MS stalls the stream every --lag-every seconds (queued, or sent at once with
// --lag-catch-up); --udp-hold MS drops the RTP over UDP for that long on the same schedule,
// like a Wi-Fi hop that goes down while the RTSP session stays up.
// Make a decodable clip with:
//   ffmpeg -f lavfi -i testsrc2=size=1280x720:rate=30 -t 10 -c:v libx264
//          -profile:v baseline -bf 0 -g 30 -x264-params slices=1 -pix_fmt yuv420p clip.h264

#include "orus_simulator.h"
#include "rtsp_server.h"
#include "web_server.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace {
std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }
} // namespace

int main(int argc, char** argv) {
    imago::sim::OrusSimulator::Options sim;
    imago::sim::RtspServer::Options rtsp;
    uint16_t webPort = 8000; // the payload's own port
    int mediaRate = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (arg == "--port") {
            sim.port = static_cast<uint16_t>(std::stoi(next()));
        } else if (arg == "--rtsp-port") {
            rtsp.port = static_cast<uint16_t>(std::stoi(next()));
        } else if (arg == "--video") {
            rtsp.h264File = next();
        } else if (arg == "--fps") {
            rtsp.fps = std::stoi(next());
        } else if (arg == "--push") {
            const std::string target = next();
            const size_t colon = target.rfind(':');
            sim.pushTo = imago::net::Endpoint::parse(
                target.substr(0, colon), static_cast<uint16_t>(std::stoi(target.substr(colon + 1))));
        } else if (arg == "--forward") {
            // A Herelink forwarding beside a direct connection: everything also goes there,
            // and the autopilot's messages (--autopilot) only there.
            const std::string target = next();
            const size_t colon = target.rfind(':');
            sim.forwardTo = imago::net::Endpoint::parse(
                target.substr(0, colon), static_cast<uint16_t>(std::stoi(target.substr(colon + 1))));
        } else if (arg == "--heading") {
            sim.headingDeg = std::stof(next());
        } else if (arg == "--rate-scale") {
            sim.gimbalRateScale = std::stof(next());
        } else if (arg == "--rate-reversed") {
            sim.gimbalRateSign = -1.0f;
        } else if (arg == "--rate-delay") {
            sim.gimbalRateDelayMs = std::stoi(next());
        } else if (arg == "--rate-floor") {
            sim.gimbalRateFloorDps = std::stof(next());
        } else if (arg == "--angle-yaw-bias") {
            sim.angleYawBiasDeg = std::stof(next());
        } else if (arg == "--turn-rate") {
            sim.turnRateDps = std::stof(next()); // the vehicle loiters: deg/s
        } else if (arg == "--radio") {
            // The Herelink's RADIO_STATUS: RSSI and noise magnitudes, "72,100" is -72 dBm
            // over a -100 dBm floor (SNR 28 dB, a bench reading of 2026-11-10).
            const std::string values = next();
            const size_t comma = values.find(',');
            sim.radioRssi = std::stoi(values.substr(0, comma));
            sim.radioNoise = comma == std::string::npos ? 100 : std::stoi(values.substr(comma + 1));
        } else if (arg == "--autopilot") {
            sim.autopilot = true; // PX4-like gimbal manager in front of the gimbal
        } else if (arg == "--lag") {
            rtsp.lagMs = std::stoi(next());
        } else if (arg == "--lag-every") {
            rtsp.lagEverySec = std::stoi(next());
        } else if (arg == "--lag-catch-up") {
            rtsp.lagCatchUp = true;
        } else if (arg == "--burst") {
            rtsp.burstFrames = std::stoi(next()); // frames sent back to back, like a dozing Wi-Fi
        } else if (arg == "--udp-hold") {
            rtsp.udpHoldMs = std::stoi(next()); // UDP dropped, RTSP up, like a Wi-Fi hold
        } else if (arg == "--nat") {
            rtsp.udpBehindNat = true; // UDP reaches the client only after it opens the way back
        } else if (arg == "--gimbal-mode-param") {
            sim.gimbalModeByParam = true; // software before v307.54: the mode is GB_MODE
        } else if (arg == "--no-isotherm") {
            sim.isotherm = false; // an IR core without Gremsy's F1 gain and isotherm settings
        } else if (arg == "--web-port") {
            webPort = static_cast<uint16_t>(std::stoi(next()));
        } else if (arg == "--media-rate") {
            mediaRate = std::stoi(next());
        } else if (arg == "--no-ack") {
            sim.acknowledgeCommands = false;
        } else if (arg == "--no-read") {
            sim.answerReads = false; // settings can be written but not read (Herelink forwarding)
        } else if (arg == "--verbose") {
            sim.verbose = rtsp.verbose = true;
        } else {
            std::fprintf(stderr, "unknown option %s\n", arg.c_str());
            return 2;
        }
    }

    imago::sim::RtspServer server;
    std::string error;
    if (!server.start(rtsp, &error)) {
        std::fprintf(stderr, "RTSP: %s\n", error.c_str());
        return 1;
    }
    sim.streamUri = server.url();
    imago::sim::OrusSimulator simulator;
    if (!simulator.start(sim, &error)) {
        std::fprintf(stderr, "MAVLink: %s\n", error.c_str());
        return 1;
    }
    imago::sim::WebServer web;
    web.setMediaRateKBps(mediaRate);
    if (!web.start(webPort, &error)) {
        std::fprintf(stderr, "Web: %s\n", error.c_str());
        return 1;
    }
    std::printf("Orus L simulator\n  MAVLink: UDP %u\n  Video:   %s (%s)\n  Web:     TCP %u (%zu media files)\n",
                simulator.port(), server.url().c_str(),
                rtsp.h264File.empty() ? "synthetic" : rtsp.h264File.c_str(), web.port(), web.media().count());
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    while (!gStop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    simulator.stop();
    server.stop();
    web.stop();
    return 0;
}

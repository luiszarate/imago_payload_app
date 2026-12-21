// Integration: RTSP/RTP video through the C API against the simulator's RTSP server.

#include "imago/imago_core.h"
#include "integration_helpers.h"
#include "orus_simulator.h"
#include "rtsp_server.h"
#include "test_helpers.h"

#include <doctest.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace imago;
using namespace imago::test;

namespace {

struct FrameLog {
    std::mutex mutex;
    std::vector<std::vector<uint8_t>> frames;
    std::vector<bool> keyframes;
    std::vector<uint8_t> sps, pps;
    int corrupt = 0;
    int64_t maxDeliveryUs = 0;
    std::vector<int64_t> shownAtNs; // receive time + display delay
    std::vector<int64_t> delaysNs;
    std::vector<int64_t> handedAtNs; // when the callback ran
    std::vector<uint32_t> numbers;

    static void callback(const imago_video_frame* f, void* user) {
        auto* self = static_cast<FrameLog*>(user);
        const int64_t delayUs = (imago_now_ns() - f->receive_time_ns) / 1000;
        std::lock_guard lock(self->mutex);
        self->frames.emplace_back(f->data, f->data + f->size);
        self->keyframes.push_back(f->keyframe);
        self->sps.assign(f->sps, f->sps + f->sps_size);
        self->pps.assign(f->pps, f->pps + f->pps_size);
        self->corrupt += f->corrupt ? 1 : 0;
        self->maxDeliveryUs = std::max(self->maxDeliveryUs, delayUs);
        self->shownAtNs.push_back(f->receive_time_ns + f->display_delay_ns);
        self->delaysNs.push_back(f->display_delay_ns);
        self->handedAtNs.push_back(imago_now_ns());
        self->numbers.push_back(f->frame_number);
    }

    size_t count() {
        std::lock_guard lock(mutex);
        return frames.size();
    }
};

// Bridges the C callbacks of one session to an event log and a frame log.
struct Callbacks {
    EventLog events;
    FrameLog frames;
    static void onEvent(const imago_event* e, void* user) {
        EventLog::callback(e, &static_cast<Callbacks*>(user)->events);
    }
    static void onFrame(const imago_video_frame* f, void* user) {
        FrameLog::callback(f, &static_cast<Callbacks*>(user)->frames);
    }
};

imago_session* startSession(Callbacks& cb, const std::string& rtspUrl,
                            imago_rtsp_transport transport, uint16_t mavlinkPort = 0,
                            uint32_t maxLagMs = 0, uint16_t keepAwakePort = 0,
                            uint32_t smoothingMs = 0, uint32_t bufferMs = 0,
                            bool viewOnly = false) {
    imago_config cfg;
    imago_config_init(&cfg);
    cfg.video_smoothing_ms = smoothingMs;
    cfg.video_buffer_ms = bufferMs;
    cfg.view_only = viewOnly;
    if (keepAwakePort != 0) {
        cfg.wifi_keep_awake = true;
        cfg.wifi_keep_awake_port = keepAwakePort;
    }
    if (maxLagMs != 0) {
        cfg.video_max_lag_ms = maxLagMs;
    }
    cfg.payload_ip = "127.0.0.1";
    cfg.payload_port = mavlinkPort != 0 ? mavlinkPort : freeUdpPort();
    cfg.local_port = freeUdpPort();
    cfg.rtsp_url = rtspUrl.empty() ? nullptr : rtspUrl.c_str();
    cfg.rtsp_transport = transport;
    imago_session* s = imago_session_create(&cfg, &Callbacks::onEvent, &Callbacks::onFrame, &cb);
    REQUIRE(s != nullptr);
    REQUIRE(imago_session_start(s) == 0);
    return s;
}

std::vector<uint8_t> expectedIdr() {
    const auto frames = sim::RtspServer::syntheticFrames(1, 30);
    return avcc(frames[0].back()); // SPS/PPS are stripped from the access unit
}

} // namespace

TEST_CASE("video over RTP/UDP: frames arrive intact, starting at a keyframe") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 40; }, 4000));
    {
        std::lock_guard lock(cb.frames.mutex);
        CHECK(cb.frames.keyframes.front());
        CHECK(cb.frames.frames.front() == expectedIdr());
        CHECK(cb.frames.sps == sim::RtspServer::syntheticSps());
        CHECK(cb.frames.pps == sim::RtspServer::syntheticPps());
        CHECK(cb.frames.corrupt == 0);
        // The core hands a frame over within a millisecond of its last packet.
        CHECK(cb.frames.maxDeliveryUs < 1000);
    }
    CHECK(waitFor([&] {
        imago_state st;
        imago_session_get_state(s, &st);
        return st.video_fps > 20.0f;
    }, 2000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_active);
    CHECK(st.video_transport == IMAGO_RTSP_UDP);
    CHECK(st.video_codec == IMAGO_CODEC_H264);
    CHECK(st.video_packets_lost == 0);
    CHECK(cb.events.has(IMAGO_EVENT_VIDEO_STARTED));
    // UDP got through by itself: the server's ports get nothing from us.
    CHECK(server.rtpPortReceived() == 0);
    CHECK(server.rtcpReceived() == 0);
    imago_session_destroy(s);
    CHECK(cb.events.has(IMAGO_EVENT_VIDEO_STOPPED));
}

TEST_CASE("video over RTSP interleaved TCP") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_TCP);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 20; }, 4000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_transport == IMAGO_RTSP_TCP);
    {
        std::lock_guard lock(cb.frames.mutex);
        CHECK(cb.frames.frames.front() == expectedIdr());
        CHECK(cb.frames.corrupt == 0);
    }
    imago_session_destroy(s);
}

TEST_CASE("Wi-Fi keep-awake never touches the RTSP server") {
    // An iPad's Wi-Fi dozes while it sends nothing and gets packets in bursts; a small datagram
    // ~30 times a second keeps it listening. Sent as RTCP to the stream, it stalled the
    // Herelink's video: it now goes to a discard port, of the video host or of the MAVLink
    // peer (session/keep_awake.h, test_session.cpp), and the video session sends nothing but
    // RTSP. Both are 127.0.0.1 here: what matters is that the RTSP server gets none.
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));
    net::UdpSocket sink;
    REQUIRE(sink.open(0, 64 * 1024, net::TrafficClass::BestEffort, nullptr));
    auto drain = [&] {
        int n = 0;
        uint8_t byte[16];
        while (sink.receive(byte, sizeof(byte), nullptr) > 0) ++n;
        return n;
    };

    Callbacks quiet;
    imago_session* off = startSession(quiet, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return quiet.frames.count() >= 5; }, 4000));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(drain() == 0);
    imago_session_destroy(off);

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP, 0, 0, sink.localPort());
    REQUIRE(waitFor([&] { return cb.frames.count() >= 5; }, 4000));
    drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    CHECK(drain() >= 15); // the pokes are flowing...
    CHECK(server.rtcpReceived() == 0); // ...and none reached the stream's RTCP port
    imago_session_destroy(s);
}

TEST_CASE("Wi-Fi keep-awake goes to the video host while no MAVLink peer is known") {
    // A screen that listens for a ground unit's forwarding and has heard nothing yet (or never
    // will: it only shows the stream) dozes just the same. The pokes used to wait for the
    // MAVLink peer; now the host the video comes from, on this side of the radio, gets them.
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));
    net::UdpSocket sink;
    REQUIRE(sink.open(0, 64 * 1024, net::TrafficClass::BestEffort, nullptr));
    auto drain = [&] {
        int n = 0;
        uint8_t byte[16];
        while (sink.receive(byte, sizeof(byte), nullptr) > 0) ++n;
        return n;
    };

    Callbacks cb;
    imago_config cfg;
    imago_config_init(&cfg);
    cfg.payload_ip = nullptr; // listen mode, and nobody sends MAVLink
    cfg.local_port = freeUdpPort();
    const std::string url = server.url();
    cfg.rtsp_url = url.c_str();
    cfg.rtsp_transport = IMAGO_RTSP_UDP;
    cfg.wifi_keep_awake = true;
    cfg.wifi_keep_awake_port = sink.localPort();
    imago_session* s = imago_session_create(&cfg, &Callbacks::onEvent, &Callbacks::onFrame, &cb);
    REQUIRE(s != nullptr);
    REQUIRE(imago_session_start(s) == 0);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 5; }, 4000));
    drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    const int pokes = drain();
    CHECK(pokes >= 20); // ~30 a second
    CHECK(pokes <= 40);
    CHECK(server.rtcpReceived() == 0);
    imago_session_destroy(s);
}

namespace {

// Largest gap between consecutive values, skipping the first `skip` (start-up).
int64_t maxGapNs(const std::vector<int64_t>& times, size_t skip) {
    int64_t gap = 0;
    for (size_t i = skip + 1; i < times.size(); ++i) {
        gap = std::max(gap, times[i] - times[i - 1]);
    }
    return gap;
}

} // namespace

TEST_CASE("video smoothing spaces out frames that arrive in bursts, within its delay") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.burstFrames = 3; // three frames back to back every three periods
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks raw;
    imago_session* now = startSession(raw, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return raw.frames.count() >= 40; }, 6000));
    imago_state st;
    imago_session_get_state(now, &st);
    // The gap metric shows the bursts: about three frame periods.
    CHECK(st.video_frame_gap_p95_ms > 70.0f);
    imago_session_destroy(now);
    {
        std::lock_guard lock(raw.frames.mutex);
        for (int64_t d : raw.frames.delaysNs) CHECK(d == 0); // no smoothing: shown at once
        CHECK(maxGapNs(raw.frames.shownAtNs, 10) > 80'000'000);
    }

    Callbacks smooth;
    imago_session* s = startSession(smooth, server.url(), IMAGO_RTSP_UDP, 0, 0, 0, 100);
    REQUIRE(waitFor([&] { return smooth.frames.count() >= 40; }, 6000));
    imago_session_destroy(s);
    std::lock_guard lock(smooth.frames.mutex);
    for (int64_t d : smooth.frames.delaysNs) CHECK(d <= 100'000'000);
    // Shown at the stream's own pace (33 ms), not in bursts.
    CHECK(maxGapNs(smooth.frames.shownAtNs, 10) < 55'000'000);
}

TEST_CASE("view buffer: bursts reach the platform at the stream's pace, behind live (~6 s)") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.burstFrames = 9; // nine frames back to back every 300 ms, like a dozing Wi-Fi
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP, 0, 0, 0, 0, 1000);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 120; }, 9000));
    imago_state st;
    imago_session_get_state(s, &st);
    // The link is bursty and the buffer has grown to cover it, well inside its limit.
    CHECK(st.video_frame_gap_p95_ms > 200.0f);
    CHECK(st.video_buffer_delay_ms > 250.0f);
    CHECK(st.video_buffer_delay_ms < 600.0f);
    // A keyframe every 30 frames at 30 fps.
    CHECK(st.video_keyframe_interval_ms == doctest::Approx(1000.0f).epsilon(0.05));
    // Behind live on purpose: the lag guard leaves it alone.
    CHECK(st.video_resyncs == 0);
    imago_session_destroy(s);

    std::lock_guard lock(cb.frames.mutex);
    const size_t n = cb.frames.shownAtNs.size();
    // Once the buffer has seen the link (the first bursts), every picture has its turn at the
    // stream's own pace: no burst and no freeze.
    for (size_t i = n - 60; i < n; ++i) {
        const int64_t step = cb.frames.shownAtNs[i] - cb.frames.shownAtNs[i - 1];
        CHECK(step > 25'000'000);
        CHECK(step < 42'000'000);
        CHECK(cb.frames.delaysNs[i] <= 1'000'000'000);
        // Handed over shortly before its turn, never after it: the platform has time to decode.
        const int64_t early = cb.frames.shownAtNs[i] - cb.frames.handedAtNs[i];
        CHECK(early > 5'000'000);
        CHECK(early < 60'000'000);
    }
    CHECK(cb.frames.corrupt == 0);
}

TEST_CASE("view buffer: on by itself in a view-only session, off in one that steers") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks viewer;
    imago_session* v = startSession(viewer, server.url(), IMAGO_RTSP_UDP, 0, 0, 0, 0, 0, true);
    REQUIRE(waitFor([&] { return viewer.frames.count() >= 40; }, 5000));
    CHECK(waitFor([&] {
        imago_state st;
        imago_session_get_state(v, &st);
        return st.video_buffer_delay_ms >= 150.0f;
    }, 2000));
    imago_session_destroy(v);
    {
        std::lock_guard lock(viewer.frames.mutex);
        CHECK(viewer.frames.delaysNs.back() >= 100'000'000);
    }

    Callbacks pilot;
    imago_session* p = startSession(pilot, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return pilot.frames.count() >= 40; }, 5000));
    imago_state st;
    imago_session_get_state(p, &st);
    CHECK(st.video_buffer_delay_ms == 0.0f);
    imago_session_destroy(p);
    std::lock_guard lock(pilot.frames.mutex);
    for (int64_t d : pilot.frames.delaysNs) CHECK(d == 0);
    CHECK(pilot.frames.maxDeliveryUs < 1000);
}

TEST_CASE("view buffer: after lost packets, a still picture until the next keyframe") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP, 0, 0, 0, 0, 1000);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 20; }, 5000));
    // A hold on the Wi-Fi hop: the frames of 250 ms never arrive.
    server.setUdpPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    server.setUdpPaused(false);
    const size_t before = cb.frames.count();
    REQUIRE(waitFor([&] { return cb.frames.count() >= before + 45; }, 6000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_packets_lost > 0);
    imago_session_destroy(s);

    std::lock_guard lock(cb.frames.mutex);
    CHECK(cb.frames.corrupt == 0);
    int jumps = 0;
    for (size_t i = 1; i < cb.frames.numbers.size(); ++i) {
        if (cb.frames.numbers[i] != cb.frames.numbers[i - 1] + 1) {
            ++jumps;
            CHECK(cb.frames.keyframes[i]); // the decoder restarts on a whole picture
        }
    }
    CHECK(jumps == 1);
}

TEST_CASE("the simulator streams to several clients at once") {
    // A device on the Wi-Fi must get video while the iOS Simulator is still watching.
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks first;
    imago_session* a = startSession(first, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return first.frames.count() >= 10; }, 4000));

    Callbacks second;
    imago_session* b = startSession(second, server.url(), IMAGO_RTSP_TCP);
    CHECK(waitFor([&] { return second.frames.count() >= 10; }, 4000));
    const size_t firstBefore = first.frames.count();
    CHECK(waitFor([&] { return first.frames.count() >= firstBefore + 10; }, 2000));
    imago_session_destroy(b);
    imago_session_destroy(a);
}

namespace {

bool hasEventText(const EventLog& log, imago_event_type type, const std::string& text) {
    for (const auto& e : log.events()) {
        if (e.type == type && e.text == text) return true;
    }
    return false;
}

bool startedOverTcp(const EventLog& log) {
    for (const auto& e : log.events()) {
        if (e.type == IMAGO_EVENT_VIDEO_STARTED && e.code == IMAGO_RTSP_TCP) return true;
    }
    return false;
}

} // namespace

TEST_CASE("video in AUTO mode falls back to TCP when UDP never arrives (~7 s)") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.sendOverUdp = false;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_AUTO);
    // Two UDP sessions of 3 s each without a packet, then TCP.
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 12000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_transport == IMAGO_RTSP_TCP);
    CHECK(server.sessionsStarted() == 3);
    CHECK(hasEventText(cb.events, IMAGO_EVENT_VIDEO_ERROR, "no RTP over UDP, switching to TCP"));
    // The second UDP session tried to open a NAT before giving up on UDP.
    CHECK(hasEventText(cb.events, IMAGO_EVENT_VIDEO_ERROR, "no RTP over UDP, opening the NAT"));
    CHECK(server.rtpPortReceived() >= 1);
    CHECK(server.rtcpReceived() == 0);
    imago_session_destroy(s);
}

TEST_CASE("video over UDP gets through a NAT once the receiver opens it (~4 s)") {
    // A travel router between the device and the Herelink (Beryl AX on the ground unit's USB
    // tethering): the server's RTP towards the client port named in SETUP is dropped at the
    // router, which has no mapping for it. A datagram from that port to the server's RTP port
    // makes the mapping. Not yet tried against a real Herelink.
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.udpBehindNat = true;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_AUTO);
    // One UDP session of 3 s without a packet, then one that opens the NAT.
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 8000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_transport == IMAGO_RTSP_UDP);
    CHECK(server.sessionsStarted() == 2);
    CHECK_FALSE(startedOverTcp(cb.events));
    CHECK(hasEventText(cb.events, IMAGO_EVENT_VIDEO_ERROR, "no RTP over UDP, opening the NAT"));
    {
        std::lock_guard lock(cb.frames.mutex);
        CHECK(cb.frames.frames.front() == expectedIdr()); // open before the first frame left
        CHECK(cb.frames.corrupt == 0);
    }
    // Only the opening: nothing more once video flows, and never to the RTCP port (the
    // Herelink's video stalled when it got packets there, field test 2026-10-14).
    const int opening = server.rtpPortReceived();
    CHECK(opening >= 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    CHECK(server.rtpPortReceived() == opening);
    CHECK(server.rtcpReceived() == 0);

    // A restart of the session opens the NAT at once: no 3 s without video again.
    const size_t before = cb.frames.count();
    REQUIRE(imago_video_start(s, server.url().c_str()) == 0);
    REQUIRE(waitFor([&] { return server.sessionsStarted() >= 3; }, 2000));
    CHECK(waitFor([&] { return cb.frames.count() >= before + 10; }, 2000));
    CHECK(server.sessionsStarted() == 3);
    imago_session_destroy(s);
}

TEST_CASE("video with UDP transport keeps opening the NAT, never TCP (~4 s)") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.udpBehindNat = true;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 8000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_transport == IMAGO_RTSP_UDP);
    CHECK(server.sessionsStarted() == 2);
    imago_session_destroy(s);
}

TEST_CASE("video in AUTO mode stays on UDP after a hold (~10 s)") {
    // Field test 2026-11 (Herelink hotspot, Android tablet): a Wi-Fi hold outlasted the stall
    // timeout, the reconnect's PLAY got no packet either, and the receiver went to TCP for good.
    // UDP had worked, so the hold is the link, not a firewall: stay on UDP.
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_AUTO);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 4000));

    // Held through the stall restart (5 s) and the new session's first-packet wait (3 s).
    server.setUdpPaused(true);
    REQUIRE(waitFor([&] {
        return hasEventText(cb.events, IMAGO_EVENT_VIDEO_ERROR, "no video packets after PLAY");
    }, 12000));
    CHECK(hasEventText(cb.events, IMAGO_EVENT_VIDEO_ERROR, "video stalled"));
    server.setUdpPaused(false);

    const size_t before = cb.frames.count();
    CHECK(waitFor([&] { return cb.frames.count() >= before + 10; }, 5000));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_transport == IMAGO_RTSP_UDP);
    CHECK_FALSE(startedOverTcp(cb.events));
    CHECK_FALSE(hasEventText(cb.events, IMAGO_EVENT_VIDEO_ERROR, "no RTP over UDP, switching to TCP"));
    imago_session_destroy(s);
}

TEST_CASE("video: a short UDP hold keeps the session") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_AUTO);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 4000));

    // Under the 5 s stall patience: the picture freezes, the session waits it out.
    server.setUdpPaused(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(3000));
    server.setUdpPaused(false);
    const size_t before = cb.frames.count();
    CHECK(waitFor([&] { return cb.frames.count() >= before + 10; }, 3000));
    CHECK(server.sessionsStarted() == 1);
    CHECK_FALSE(cb.events.has(IMAGO_EVENT_VIDEO_ERROR));
    imago_state st;
    imago_session_get_state(s, &st);
    CHECK(st.video_transport == IMAGO_RTSP_UDP);
    imago_session_destroy(s);
}

TEST_CASE("the simulator's UDP hold drops packets on a schedule, the session stays up") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.udpHoldMs = 1000;
    options.lagEverySec = 2; // held from 2 s to 3 s after PLAY
    std::string error;
    REQUIRE(server.start(options, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 4000));
    REQUIRE(waitFor([&] {
        std::lock_guard lock(cb.frames.mutex);
        return maxGapNs(cb.frames.shownAtNs, 0) >= 900'000'000;
    }, 5000));
    const size_t before = cb.frames.count();
    CHECK(waitFor([&] { return cb.frames.count() >= before + 10; }, 2000));
    CHECK(server.sessionsStarted() == 1);
    imago_session_destroy(s);
}

TEST_CASE("video reconnects after the server restarts") {
    sim::RtspServer::Options options;
    options.port = 0;
    std::string error;
    auto server = std::make_unique<sim::RtspServer>();
    REQUIRE(server->start(options, &error));
    const uint16_t port = server->port();
    const std::string url = server->url();

    Callbacks cb;
    imago_session* s = startSession(cb, url, IMAGO_RTSP_UDP);
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 4000));

    server.reset(); // stream stops
    options.port = port;
    server = std::make_unique<sim::RtspServer>();
    REQUIRE(server->start(options, &error));
    const size_t before = cb.frames.count();
    CHECK(waitFor([&] { return cb.frames.count() >= before + 10; }, 6000));
    CHECK(server->sessionsStarted() >= 1);
    imago_session_destroy(s);
}

TEST_CASE("video lag guard: a lasting queue restarts the session, a hiccup does not") {
    sim::RtspServer server;
    sim::RtspServer::Options options;
    options.port = 0;
    options.lagMs = 500;
    options.lagEverySec = 1;
    std::string error;

    SUBCASE("queue that never drains") {
        REQUIRE(server.start(options, &error));
        Callbacks cb;
        imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP, 0, 300);
        // Hiccup at 1 s, 2 s of late frames, then the restart.
        REQUIRE(waitFor([&] { return cb.events.has(IMAGO_EVENT_VIDEO_RESYNC); }, 6000));
        CHECK(waitFor([&] { return server.sessionsStarted() >= 2; }, 3000));
        imago_state st;
        imago_session_get_state(s, &st);
        CHECK(st.video_resyncs >= 1);
        // The hiccups add 500 ms each second and the guard fires 2 s after the first late
        // frame, when the queue holds about 1500 ms: the figure sits on that value plus the
        // runner's scheduling jitter (1502 on a macOS CI runner), never near the next 500.
        for (const auto& e : cb.events.events()) {
            if (e.type == IMAGO_EVENT_VIDEO_RESYNC) {
                CHECK(e.code >= 300);
                CHECK(e.code < 1900);
            }
        }
        // The new session starts with no lag.
        const size_t before = cb.frames.count();
        REQUIRE(waitFor([&] { return cb.frames.count() >= before + 15; }, 3000));
        imago_session_get_state(s, &st);
        CHECK(st.video_lag_ms < 100.0f);
        imago_session_destroy(s);
    }
    SUBCASE("hiccup followed by a burst") {
        options.lagCatchUp = true;
        REQUIRE(server.start(options, &error));
        Callbacks cb;
        imago_session* s = startSession(cb, server.url(), IMAGO_RTSP_UDP, 0, 300);
        std::this_thread::sleep_for(std::chrono::milliseconds(4500));
        CHECK_FALSE(cb.events.has(IMAGO_EVENT_VIDEO_RESYNC));
        CHECK(server.sessionsStarted() == 1);
        imago_state st;
        imago_session_get_state(s, &st);
        CHECK(st.video_lag_ms < 100.0f);
        imago_session_destroy(s);
    }
}

TEST_CASE("video starts from the URL the payload announces") {
    sim::RtspServer server;
    sim::RtspServer::Options rtspOptions;
    rtspOptions.port = 0;
    std::string error;
    REQUIRE(server.start(rtspOptions, &error));

    sim::OrusSimulator simulator;
    sim::OrusSimulator::Options simOptions;
    simOptions.port = 0;
    // Announce a host the client cannot reach; rtsp_use_payload_host replaces it.
    simOptions.streamUri = "rtsp://10.255.255.1:" + std::to_string(server.port()) + "/live";
    REQUIRE(simulator.start(simOptions, &error));

    Callbacks cb;
    imago_session* s = startSession(cb, "", IMAGO_RTSP_UDP, simulator.port());
    REQUIRE(waitFor([&] { return cb.frames.count() >= 10; }, 5000));
    CHECK(cb.events.has(IMAGO_EVENT_STREAM_URI));
    imago_session_destroy(s);
    simulator.stop();
}

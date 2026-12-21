#include "rtsp/rtsp_message.h"
#include "session/keep_awake.h"
#include "util/base64.h"
#include "util/md5.h"
#include "util/stats.h"
#include "util/text.h"
#include "video/lag_tracker.h"
#include "video/playout_delay.h"

#include <doctest.h>

#include <algorithm>

using namespace imago;

TEST_CASE("base64 round trip and known vectors") {
    CHECK(base64Encode("") == "");
    CHECK(base64Encode("f") == "Zg==");
    CHECK(base64Encode("fo") == "Zm8=");
    CHECK(base64Encode("foo") == "Zm9v");
    CHECK(base64Encode("foobar") == "Zm9vYmFy");
    const auto decoded = base64Decode("Zm9vYmE=");
    REQUIRE(decoded);
    CHECK(std::string(decoded->begin(), decoded->end()) == "fooba");
    CHECK(base64Decode("Zm9vYmE").has_value()); // padding is optional
    CHECK_FALSE(base64Decode("Zm9v*mE=").has_value());
}

TEST_CASE("md5 known vectors") {
    CHECK(Md5::hex("") == "d41d8cd98f00b204e9800998ecf8427e");
    CHECK(Md5::hex("abc") == "900150983cd24fb0d6963f7d28e17f72");
    CHECK(Md5::hex("The quick brown fox jumps over the lazy dog") ==
          "9e107d9d372bb6826bd81d3542a419d6");
    // Crosses the 56-byte padding boundary.
    CHECK(Md5::hex(std::string(64, 'a')) == "014842d480b571495a4a0363793f7367");
}

TEST_CASE("digest authorization matches RFC 2617 example") {
    RtspAuthChallenge c;
    c.digest = true;
    c.realm = "testrealm@host.com";
    c.nonce = "dcd98b7102dd2f0e8b11d0f600bfb0c093";
    c.opaque = "5ccc069c403ebaf9f0171e9517f40e41";
    c.qop = "auth";
    const std::string header = buildAuthorization(c, "GET", "/dir/index.html", "Mufasa",
                                                  "Circle Of Life", 1, "0a4f113b");
    CHECK(header.find("response=\"6629fae49393a05397450978507c4ef1\"") != std::string::npos);
    CHECK(header.find("nc=00000001") != std::string::npos);
}

TEST_CASE("text helpers") {
    CHECK(text::trim("  a b \r\n") == "a b");
    CHECK(text::iequals("Content-Length", "content-length"));
    CHECK(text::istartsWith("RTP/AVP/TCP;unicast", "rtp/avp/tcp"));
    CHECK(text::split("a;b;;c", ';').size() == 4);
    CHECK(text::parseInt(" 42 ") == 42);
    CHECK_FALSE(text::parseInt("4x2").has_value());
    char small[4];
    text::copyTo(small, "abcdef");
    CHECK(std::string(small) == "abc");
}

TEST_CASE("windowed percentile ignores old samples") {
    WindowedPercentile p;
    const int64_t s = 1'000'000'000;
    for (int i = 1; i <= 100; ++i) {
        p.add(s, static_cast<float>(i));
    }
    CHECK(p.percentile(s, s, 0.95f) == doctest::Approx(95).epsilon(0.02));
    CHECK(p.percentile(s * 5, s, 0.95f) == 0.0f);
}

TEST_CASE("lag tracker: steady pace, a lasting queue, bursts and clock drift") {
    LagTracker lag;
    const int64_t frameNs = 33'333'333;
    const uint32_t frameTicks = 3000; // 30 fps at 90 kHz
    int64_t t = 5'000'000'000;
    uint32_t ts = 0xFFFF0000u; // wraps during the test

    // Steady pace with up to 5 ms jitter: no lag.
    for (int i = 0; i < 60; ++i) {
        const int64_t jitter = (i % 3) * 2'500'000;
        CHECK(lag.update(ts, t + jitter) <= 5'000'000);
        ts += frameTicks;
        t += frameNs;
    }
    // A 400 ms hiccup, then the same pace: every frame stays ~400 ms late.
    t += 400'000'000;
    for (int i = 0; i < 30; ++i) {
        const int64_t l = lag.update(ts, t);
        CHECK(l > 390'000'000);
        CHECK(l < 420'000'000);
        ts += frameTicks;
        t += frameNs;
    }

    // Burst after a hiccup: late frames, then back to no lag.
    LagTracker burst;
    t = 0;
    ts = 1000;
    for (int i = 0; i < 30; ++i) {
        burst.update(ts, t);
        ts += frameTicks;
        t += frameNs;
    }
    const int64_t resume = t + 300'000'000; // 9 frames arrive together after 300 ms
    for (int i = 0; i < 9; ++i) {
        burst.update(ts, resume + i * 1'000'000);
        ts += frameTicks;
    }
    t = resume + 10'000'000;
    for (int i = 0; i < 5; ++i) {
        t += frameNs;
        ts += frameTicks;
    }
    CHECK(burst.update(ts, t) < 30'000'000);

    // Sender clock 100 ppm slow for 60 s: frames drift later, the reference follows.
    LagTracker drift;
    t = 0;
    ts = 0;
    int64_t worst = 0;
    for (int i = 0; i < 1800; ++i) {
        worst = std::max(worst, drift.update(ts, t));
        ts += frameTicks;
        t += frameNs + frameNs / 10'000;
    }
    CHECK(worst < 5'000'000);
}

TEST_CASE("playout delay: a steady pace through holds, within its limits") {
    const int64_t ms = 1'000'000;
    const int64_t frameNs = 33'333'333;
    PlayoutDelay playout(1000 * ms);
    int64_t t = 10'000'000'000;
    int64_t last = 0;

    // A smooth link: every frame waits the same short time and keeps the stream's pace.
    for (int i = 0; i < 90; ++i) {
        const int64_t at = playout.schedule(t, 0, 2 * ms);
        CHECK(at - t >= 150 * ms);
        CHECK(at - t <= 320 * ms);
        if (last != 0) {
            CHECK(at - last == doctest::Approx(frameNs).epsilon(0.1));
        }
        last = at;
        t += frameNs;
    }

    // A 420 ms hold (a dozing Wi-Fi, flights of 2026-12-01), then the frames it kept back in a
    // burst: the first one is shown soon after it arrives and the buffer grows to cover the hold.
    const int64_t holdNs = 420 * ms;
    const int64_t resume = t + holdNs;
    int64_t burstLast = 0;
    for (int i = 0; i < 12; ++i) {
        const int64_t arrival = resume + i * ms;
        const int64_t lag = arrival - (t + i * frameNs);
        const int64_t at = playout.schedule(arrival, std::max<int64_t>(lag, 0), 2 * ms);
        CHECK(at >= arrival);
        if (burstLast != 0) {
            CHECK(at - burstLast == doctest::Approx(frameNs).epsilon(0.1)); // paced, not a burst
        }
        burstLast = at;
    }
    CHECK(playout.targetNs() >= holdNs);
    CHECK(playout.targetNs() <= holdNs + 100 * ms);

    // The same hold again: nothing is late this time, so the picture does not freeze.
    t += 12 * frameNs;
    last = burstLast;
    for (int round = 0; round < 3; ++round) {
        for (int i = 0; i < 30; ++i) {
            const int64_t at = playout.schedule(t, 0, 2 * ms);
            CHECK(at >= last);
            last = at;
            t += frameNs;
        }
        const int64_t again = t + holdNs;
        for (int i = 0; i < 12; ++i) {
            const int64_t arrival = again + i * ms;
            const int64_t lag = std::max<int64_t>(arrival - (t + i * frameNs), 0);
            const int64_t at = playout.schedule(arrival, lag, 2 * ms);
            CHECK(at > arrival + 20 * ms); // still ahead of its turn
            CHECK(at - last == doctest::Approx(frameNs).epsilon(0.1));
            last = at;
        }
        t += 12 * frameNs;
    }

    // A quiet link afterwards: the delay stays for a while, then comes back down slowly,
    // never in a jump.
    const int64_t grown = playout.targetNs();
    int64_t previousTarget = grown;
    for (int i = 0; i < 30 * 20; ++i) {
        last = playout.schedule(t, 0, 2 * ms);
        t += frameNs;
    }
    CHECK(playout.targetNs() == grown);
    for (int i = 0; i < 30 * 100; ++i) {
        const int64_t at = playout.schedule(t, 0, 2 * ms);
        CHECK(at >= last);
        last = at;
        CHECK(previousTarget - playout.targetNs() <= ms);
        previousTarget = playout.targetNs();
        t += frameNs;
    }
    CHECK(playout.targetNs() < grown / 2);
    CHECK(playout.targetNs() >= 150 * ms);

    // A hold longer than the limit: the delay stops at the limit and late frames go at once.
    PlayoutDelay capped(300 * ms);
    t = 0;
    for (int i = 0; i < 30; ++i) {
        capped.schedule(t, 0, ms);
        t += frameNs;
    }
    const int64_t late = capped.schedule(t + 900 * ms, 900 * ms, ms);
    CHECK(late == t + 900 * ms + ms); // the moment its last packet is in
    CHECK(capped.targetNs() == 300 * ms);

    // A large frame that takes long to arrive counts as late by its transfer time too.
    PlayoutDelay slow(1000 * ms);
    slow.schedule(0, 0, 400 * ms);
    CHECK(slow.targetNs() >= 400 * ms);
}

TEST_CASE("keep-awake target: the hop on this side of the radio") {
    using imago::keepAwakeTarget;
    using imago::net::Endpoint;
    const auto at = [](const char* ip, uint16_t port) { return *Endpoint::parse(ip, port); };
    // As the session keeps the video host: an address, or 0 for none or a name.
    const auto host = [](const char* ip) {
        const auto parsed = Endpoint::parse(ip, 1);
        return parsed ? parsed->address : 0u;
    };
    const Endpoint payload = at("192.168.144.240", 14566);
    const Endpoint groundUnit = at("192.168.43.1", 14550);

    // Listening for a ground unit's forwarding, the peer is that ground unit: this side of the
    // radio already, whatever the video comes from.
    CHECK(keepAwakeTarget(true, groundUnit, host("192.168.144.25"), 9) == at("192.168.43.1", 9));
    // Until it speaks, the video host: a screen that only shows the stream dozes just the same.
    CHECK(keepAwakeTarget(true, {}, host("192.168.43.1"), 9) == at("192.168.43.1", 9));
    CHECK_FALSE(keepAwakeTarget(true, {}, host(""), 9).valid());

    // By address the peer is the payload, across the radio: the video host is the router or
    // the ground unit this device is joined to.
    CHECK(keepAwakeTarget(false, payload, host("192.168.8.1"), 9) == at("192.168.8.1", 9));
    CHECK(keepAwakeTarget(false, payload, host("192.168.43.1"), 0) == at("192.168.43.1", 9));
    CHECK(keepAwakeTarget(false, payload, host("10.0.0.1"), 4000) == at("10.0.0.1", 4000));
    CHECK(keepAwakeTarget(false, payload, host("172.16.0.1"), 9) == at("172.16.0.1", 9));
    CHECK(keepAwakeTarget(false, payload, host("172.31.255.1"), 9) == at("172.31.255.1", 9));
    CHECK(keepAwakeTarget(false, payload, host("169.254.10.1"), 9) == at("169.254.10.1", 9));
    // A relay on this very device wakes no radio: the peer, if there is one.
    CHECK(keepAwakeTarget(false, payload, host("127.0.0.1"), 9) == at("192.168.144.240", 9));
    CHECK(keepAwakeTarget(true, {}, host("127.0.0.1"), 9) == at("127.0.0.1", 9));

    // No video, a name instead of an address, or a server out on the internet (a relay): the
    // peer, as before. Nothing unasked ever goes to a public address.
    CHECK(keepAwakeTarget(false, payload, host(""), 9) == at("192.168.144.240", 9));
    CHECK(keepAwakeTarget(false, payload, host("beryl.lan"), 9) == at("192.168.144.240", 9));
    CHECK(keepAwakeTarget(false, payload, host("8.8.8.8"), 9) == at("192.168.144.240", 9));
    CHECK(keepAwakeTarget(false, payload, host("172.32.0.1"), 9) == at("192.168.144.240", 9));
    CHECK(keepAwakeTarget(false, payload, host("192.169.0.1"), 0) == at("192.168.144.240", 9));
}

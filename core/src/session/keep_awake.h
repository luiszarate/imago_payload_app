#pragma once

#include "platform/socket.h"

#include <cstdint>

namespace imago {

// An address that cannot be out on the internet: private, link-local or this device. Host
// byte order.
inline bool isPrivateAddress(uint32_t address) {
    const uint32_t a = address >> 24;
    const uint32_t b = (address >> 16) & 0xff;
    return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) ||
           (a == 169 && b == 254);
}

// Where the Wi-Fi keep-awake datagram goes (imago_config.wifi_keep_awake). It only has to
// leave this device's radio, so the nearest hop is the place for it: sent to the payload by
// address it crossed the radio link 30 times a second for nothing.
//
// - Listening for a ground unit's forwarding, the peer is that ground unit: this side of the
//   radio already.
// - Otherwise the host the video comes from, when it is a private IPv4 address: the travel
//   router or the ground unit this device is joined to (videoAddress, host byte order; 0 =
//   none, or a name: it is not resolved for this). A server out on the internet (a relay)
//   never gets unasked datagrams.
//   Not when that host is this very device (a relay running here) and there is a peer: a
//   datagram to oneself wakes no radio.
// - Otherwise the MAVLink peer, as before; invalid while there is none.
//
// Which of the two is nearer is not measured: a session by address whose "payload" is a relay
// on this network and whose video comes straight from the aircraft would do better with the
// peer. No route in use looks like that.
//
// port 0 = 9 (discard). Never the stream's RTP or RTCP port: that stalled the Herelink's
// video (field test 2026-10-14).
inline net::Endpoint keepAwakeTarget(bool listenMode, const net::Endpoint& peer,
                                     uint32_t videoAddress, uint16_t port) {
    constexpr uint16_t kDiscardPort = 9;
    const bool peerIsNear = listenMode && peer.valid();
    const bool videoIsHere = (videoAddress >> 24) == 127;
    const bool useVideo =
        !peerIsNear && isPrivateAddress(videoAddress) && !(videoIsHere && peer.valid());
    const uint32_t address = useVideo ? videoAddress : peer.address;
    if (address == 0) {
        return {};
    }
    return {address, port != 0 ? port : kDiscardPort};
}

} // namespace imago

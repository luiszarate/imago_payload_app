#include "video/playout_delay.h"

#include <algorithm>

namespace imago {

namespace {

constexpr int64_t kNsPerSecond = 1'000'000'000;
// The least delay, on a link without holds: ordinary Wi-Fi jitter and a keyframe's transfer.
constexpr int64_t kMinNs = 150'000'000;
// Where a session starts, before it has seen what the link does.
constexpr int64_t kInitialNs = 250'000'000;
// Room above the longest recent lateness: two frame periods at 30 fps.
constexpr int64_t kMarginNs = 60'000'000;
// How fast the delay comes back down: 10 ms per second plays 1 % faster, which nobody sees.
constexpr int64_t kDecayPerSecondNs = 10'000'000;
// Only after the link has been this long without a hold near the longest one: holds that keep
// coming (about twice a second on a dozing Wi-Fi) must not make the delay go up and down.
constexpr int64_t kQuietNs = 30 * kNsPerSecond;
// "Near": within this much of the longest one.
constexpr int64_t kNearNs = 30'000'000;

} // namespace

PlayoutDelay::PlayoutDelay(int64_t maxNs)
    : minNs_(std::min(kMinNs, std::max<int64_t>(maxNs, 0))), maxNs_(std::max<int64_t>(maxNs, 0)) {
    reset();
}

void PlayoutDelay::reset() {
    peakNs_ = std::max<int64_t>(0, std::min(kInitialNs, maxNs_) - kMarginNs);
    peakAtNs_ = 0;
    decayedToNs_ = 0;
    lastNs_ = 0;
    started_ = false;
}

int64_t PlayoutDelay::targetNs() const { return std::clamp(peakNs_ + kMarginNs, minNs_, maxNs_); }

int64_t PlayoutDelay::schedule(int64_t arrivalNs, int64_t lagNs, int64_t transferNs) {
    if (!started_) {
        started_ = true;
        peakAtNs_ = arrivalNs;
        decayedToNs_ = arrivalNs + kQuietNs;
    }
    if (arrivalNs > decayedToNs_) {
        peakNs_ -= (arrivalNs - decayedToNs_) * kDecayPerSecondNs / kNsPerSecond;
        peakNs_ = std::max<int64_t>(peakNs_, 0);
        decayedToNs_ = arrivalNs;
    }
    // A frame is ready when its last packet is in: late by its lag and by its own transfer.
    // Beyond the limit there is nothing to remember: the target cannot follow.
    const int64_t lateNs =
        std::min(std::max<int64_t>(lagNs, 0) + std::max<int64_t>(transferNs, 0), maxNs_);
    if (lateNs + kNearNs >= peakNs_) {
        peakNs_ = std::max(peakNs_, lateNs);
        peakAtNs_ = arrivalNs;
        decayedToNs_ = std::max(decayedToNs_, arrivalNs + kQuietNs);
    }

    const int64_t onPaceNs = arrivalNs - std::max<int64_t>(lagNs, 0);
    const int64_t readyNs = arrivalNs + std::max<int64_t>(transferNs, 0);
    int64_t showNs = onPaceNs + targetNs();
    if (showNs < readyNs) {
        showNs = readyNs; // later than the buffer covers: at once
    }
    showNs = std::max(showNs, lastNs_); // in order on screen
    lastNs_ = showNs;
    return showNs;
}

} // namespace imago

#pragma once

#include <cstdint>

namespace imago {

// Decides when a buffered frame is shown (imago_config.video_buffer_ms).
//
// A viewer does not steer anything, so it can trade delay for a steady picture: every frame is
// shown a fixed time after the moment it would have arrived on a link without holds. That time
// (the target) follows the link: it grows at once to cover the longest hold seen and comes back
// down slowly once the link has been quiet for a while, always within the limit the session
// allows. Frames
// that arrived together after a hold are therefore spread back to the stream's own pace, and the
// next hold of that length does not show.
//
// Flights of 2026-12-01 (Herelink, travel router, Wi-Fi): the longest gap between frames in any
// 2 s was 220-416 ms at the median, ~650 ms at the 99th percentile and over 1 s in 0.2 % of
// them, so a limit of 1 s covers nearly all of it.
class PlayoutDelay {
  public:
    explicit PlayoutDelay(int64_t maxNs);

    // When to show one frame, on the clock of arrivalNs (never before the previous frame).
    // arrivalNs: when its first packet arrived. lagNs: how much later than the stream's own
    // pace that was (LagTracker). transferNs: first to last packet. A result at or before the
    // frame's last packet means "at once": the frame is later than the buffer covers.
    int64_t schedule(int64_t arrivalNs, int64_t lagNs, int64_t transferNs);

    // The delay behind live that frames get now.
    int64_t targetNs() const;

    void reset();

  private:
    int64_t minNs_;
    int64_t maxNs_;
    int64_t peakNs_ = 0;      // longest recent lateness
    int64_t peakAtNs_ = 0;    // when a frame was last about that late
    int64_t decayedToNs_ = 0; // the peak has come down for the time up to here
    int64_t lastNs_ = 0;   // the previous frame's time on screen
    bool started_ = false;
};

} // namespace imago

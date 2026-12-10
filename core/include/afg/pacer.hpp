// Frame pacing: decides, for each display refresh, which source pair and which
// interpolation phase t to show. Pure logic, no clocks, no threads.
//
// Model: source frames arrive at irregular times (game fps, capture jitter).
// Interpolation needs the *next* frame, so output is delayed by roughly one
// source interval plus a processing margin. For a display time T we render
// the scene as it was at r = T - delay and find tA <= r < tB.
#pragma once
#include <cstdint>
#include <deque>

namespace afg {

struct PacerConfig {
    int64_t margin_ns = 3'000'000;      // GPU work + present slack
    double interval_ema = 0.15;         // smoothing for the source interval estimate
    double outlier_factor = 3.0;        // intervals beyond factor*estimate are stalls, not cadence
    float snap = 0.03f;                 // t within snap of 0/1 shows the real frame
    int64_t default_interval_ns = 16'666'667;
    size_t history = 4;
    bool phase_lock = true;             // snap t to a 1/k grid when display ~= k x source rate
    double lock_tolerance = 0.12;       // max relative deviation of interval/period from integer k
};

struct FramePlan {
    enum Kind { None, Real, Generated } kind = None;
    uint64_t a_id = 0;  // earlier source frame
    uint64_t b_id = 0;  // later source frame (== a_id for Real)
    float t = 0.f;      // phase between a and b
    // Diagnostics: why a Real frame was chosen instead of interpolating.
    bool early = false;    // render point older than the history (delay too large)
    bool starved = false;  // render point past the newest frame (next frame late)
};

class Pacer {
public:
    explicit Pacer(PacerConfig c = {}) : c_(c), interval_(double(c.default_interval_ns)) {}

    // Register a new, non-duplicate source frame. Timestamps must be monotonic;
    // a non-increasing timestamp is rejected and returns false.
    bool on_source_frame(uint64_t id, int64_t t_ns);

    FramePlan plan(int64_t display_ns) const;

    int64_t interval_ns() const { return int64_t(interval_); }
    int64_t delay_ns() const { return int64_t(interval_) + c_.margin_ns; }
    size_t size() const { return hist_.size(); }
    void reset() { hist_.clear(); interval_ = double(c_.default_interval_ns); }
    // Capture-to-ready latency changes at runtime; the render point must lag it.
    void set_margin(int64_t ns) { c_.margin_ns = ns; }
    // Display refresh period, enables phase locking (0 disables).
    void set_display_period(int64_t ns) { display_period_ = ns; }
    // k if the output is currently locked to k generated phases per source frame, else 0.
    int lock_factor() const;

private:
    struct Entry {
        uint64_t id;
        int64_t t;
    };
    PacerConfig c_;
    std::deque<Entry> hist_;
    double interval_;
    int64_t display_period_ = 0;
};

// Duplicate capture detector. Input: the LARGEST per-block mean abs luma
// difference between two consecutive captures. Captures repeat when the game
// renders below the virtual display refresh; a repeat is (near) bit-identical,
// so only ~0 counts. Using a mean instead would drop real frames in which only
// a small element (cursor, HUD counter) changed.
inline bool is_duplicate(float max_block_diff, float threshold = 3e-5f) { return max_block_diff < threshold; }

}  // namespace afg

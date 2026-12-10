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
};

struct FramePlan {
    enum Kind { None, Real, Generated } kind = None;
    uint64_t a_id = 0;  // earlier source frame
    uint64_t b_id = 0;  // later source frame (== a_id for Real)
    float t = 0.f;      // phase between a and b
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

private:
    struct Entry {
        uint64_t id;
        int64_t t;
    };
    PacerConfig c_;
    std::deque<Entry> hist_;
    double interval_;
};

// Cheap duplicate detector input: mean absolute luma difference of the coarsest
// pyramid levels of two consecutive captures. Captured content can repeat when
// the game renders below the virtual display refresh.
inline bool is_duplicate(float mean_abs_diff, float threshold = 0.0015f) { return mean_abs_diff < threshold; }

}  // namespace afg

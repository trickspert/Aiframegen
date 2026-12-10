#include "afg/pacer.hpp"

#include <cmath>
#include <cstdlib>

namespace afg {

bool Pacer::on_source_frame(uint64_t id, int64_t t_ns) {
    if (!hist_.empty()) {
        const int64_t dt = t_ns - hist_.back().t;
        if (dt <= 0) return false;
        // Stalls (loading screens, alt-tab) must not drag the cadence estimate.
        if (double(dt) < c_.outlier_factor * interval_) interval_ += c_.interval_ema * (double(dt) - interval_);
    }
    hist_.push_back({id, t_ns});
    while (hist_.size() > c_.history) hist_.pop_front();
    return true;
}

int Pacer::lock_factor() const {
    if (!c_.phase_lock || display_period_ <= 0) return 0;
    const double ratio = interval_ / double(display_period_);
    const int k = int(ratio + 0.5);
    if (k < 2 || k > 8) return 0;
    return std::abs(ratio - k) <= c_.lock_tolerance * k ? k : 0;
}

FramePlan Pacer::plan(int64_t display_ns) const {
    FramePlan p;
    if (hist_.empty()) return p;
    const int64_t r = display_ns - delay_ns();
    if (hist_.size() == 1 || r <= hist_.front().t) {
        const Entry& e = hist_.size() == 1 ? hist_.back() : hist_.front();
        p.kind = FramePlan::Real;
        p.a_id = p.b_id = e.id;
        p.early = hist_.size() > 1;
        return p;
    }
    if (r >= hist_.back().t) {  // starved: never extrapolate, hold the newest frame
        p.kind = FramePlan::Real;
        p.a_id = p.b_id = hist_.back().id;
        p.starved = true;
        return p;
    }
    for (size_t i = 0; i + 1 < hist_.size(); ++i) {
        const Entry& a = hist_[i];
        const Entry& b = hist_[i + 1];
        if (r >= a.t && r < b.t) {
            float t = float(double(r - a.t) / double(b.t - a.t));
            // Phase lock (like fixed 2x/3x frame generation): real frames are shown
            // untouched and generated ones sit exactly at 1/k, 2/k, ... in between.
            if (const int k = lock_factor()) t = std::round(t * float(k)) / float(k);
            if (t <= c_.snap) {
                p.kind = FramePlan::Real;
                p.a_id = p.b_id = a.id;
            } else if (t >= 1.f - c_.snap) {
                p.kind = FramePlan::Real;
                p.a_id = p.b_id = b.id;
            } else {
                p.kind = FramePlan::Generated;
                p.a_id = a.id;
                p.b_id = b.id;
                p.t = t;
            }
            return p;
        }
    }
    return p;
}

}  // namespace afg

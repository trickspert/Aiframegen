#include "afg/pacer.hpp"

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

FramePlan Pacer::plan(int64_t display_ns) const {
    FramePlan p;
    if (hist_.empty()) return p;
    const int64_t r = display_ns - delay_ns();
    if (hist_.size() == 1 || r <= hist_.front().t) {
        const Entry& e = hist_.size() == 1 ? hist_.back() : hist_.front();
        p.kind = FramePlan::Real;
        p.a_id = p.b_id = e.id;
        return p;
    }
    if (r >= hist_.back().t) {  // starved: never extrapolate, hold the newest frame
        p.kind = FramePlan::Real;
        p.a_id = p.b_id = hist_.back().id;
        return p;
    }
    for (size_t i = 0; i + 1 < hist_.size(); ++i) {
        const Entry& a = hist_[i];
        const Entry& b = hist_[i + 1];
        if (r >= a.t && r < b.t) {
            const float t = float(double(r - a.t) / double(b.t - a.t));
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

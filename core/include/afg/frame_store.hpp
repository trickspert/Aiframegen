// Bookkeeping for the GPU frame ring and motion-field pairs. Pure logic, no GPU.
//
// The GPU keeps kSlots captured frames and kPairs motion fields. A new capture
// always goes into the slot of the oldest frame, and its motion field
// (newest -> new) into the oldest pair. So after frames ..., A, B, C arrive,
// (A,B) and (B,C) stay interpolatable even while D is being processed.
//
// The render point lags the newest frame by about one source interval, so it
// is usually inside (A,B) right after C arrives. Without the older pair the
// presenter would have to jump forward to C and later back, which shows as
// judder; with it, output time only ever moves forward.
#pragma once
#include <cstdint>

namespace afg {

class FrameStore {
public:
    static constexpr int kSlots = 4;  // must match vkx::FrameGenEngine::kRing
    static constexpr int kPairs = 3;  // must match vkx::FrameGenEngine::kPairs

    struct Ingest {
        int slot = 0;          // ring slot the new frame is written to
        int pair = 0;          // motion field written for (prev, new)
        bool estimate = false; // false for the very first frame
        int prev_slot = -1;    // slot of the newest frame (estimate source A)
    };
    struct Pair {
        uint64_t a = 0, b = 0;
        int slot_a = -1, slot_b = -1;
        bool valid = false;
    };

    // Reserve a slot/pair for the next capture. Invalidates whatever they held,
    // so call it before the GPU work that overwrites them is submitted.
    // The newest kSlots-1 frames and the pairs between them are never touched,
    // so a duplicate capture (estimated, then thrown away) costs nothing.
    Ingest begin() {
        Ingest in;
        in.slot = 0;
        for (int s = 1; s < kSlots; ++s)  // empty slot, else the one with the oldest frame
            if (slot_id_[s] < slot_id_[in.slot]) in.slot = s;
        in.pair = 0;
        for (int p = 1; p < kPairs; ++p) {  // invalid pair, else the oldest one
            const bool better = !pairs_[p].valid && pairs_[in.pair].valid;
            const bool same = pairs_[p].valid == pairs_[in.pair].valid;
            if (better || (same && pairs_[p].b < pairs_[in.pair].b)) in.pair = p;
        }
        in.estimate = newest_slot_ >= 0;
        in.prev_slot = newest_slot_;
        slot_id_[in.slot] = 0;
        for (Pair& p : pairs_)
            if (p.slot_a == in.slot || p.slot_b == in.slot) p.valid = false;
        pairs_[in.pair].valid = false;
        pending_ = in;
        return in;
    }

    // The reserved capture is a new frame: publish it under `id` (ids increase).
    void commit(uint64_t id) {
        const Ingest& in = pending_;
        slot_id_[in.slot] = id;
        if (in.estimate) pairs_[in.pair] = {slot_id_[in.prev_slot], id, in.prev_slot, in.slot, true};
        newest_slot_ = in.slot;
    }

    // The reserved capture was a duplicate: its slot stays empty, and so does the pair.
    void discard() {}

    // Forget everything (e.g. after a timestamp discontinuity).
    void reset() { *this = FrameStore{}; }

    int slot_of(uint64_t id) const {
        if (id == 0) return -1;
        for (int s = 0; s < kSlots; ++s)
            if (slot_id_[s] == id) return s;
        return -1;
    }
    int pair_of(uint64_t a, uint64_t b) const {
        for (int p = 0; p < kPairs; ++p)
            if (pairs_[p].valid && pairs_[p].a == a && pairs_[p].b == b) return p;
        return -1;
    }
    const Pair& pair(int p) const { return pairs_[p]; }
    uint64_t newest_id() const { return newest_slot_ >= 0 ? slot_id_[newest_slot_] : 0; }
    // Oldest frame still held, 0 if none.
    uint64_t oldest_id() const {
        uint64_t o = 0;
        for (uint64_t id : slot_id_)
            if (id && (!o || id < o)) o = id;
        return o;
    }
    // Slot holding `id`, or the closest frame still held (older ids map to the
    // oldest held frame, newer ones to the newest). -1 if empty.
    int slot_or_nearest(uint64_t id) const {
        if (const int s = slot_of(id); s >= 0) return s;
        const uint64_t o = oldest_id();
        if (!o) return -1;
        return slot_of(id < o ? o : newest_id());
    }

private:
    uint64_t slot_id_[kSlots] = {};
    Pair pairs_[kPairs];
    int newest_slot_ = -1;
    Ingest pending_;
};

// What to put on screen for one refresh, given the pacer's plan and what the
// GPU still holds. A generated frame whose pair is gone degrades to the
// nearest real frame instead of jumping to the newest one.
struct Resolved {
    enum Kind { None, Real, Generated } kind = None;
    int slot_a = -1, slot_b = -1, pair = -1;
    uint64_t id_a = 0, id_b = 0;
    float t = 0.f;
    bool degraded = false;  // the plan could not be honoured exactly
};

template <class Plan>
Resolved resolve(const Plan& plan, const FrameStore& fs) {
    Resolved r;
    if (plan.kind == Plan::None) return r;
    uint64_t want = plan.a_id;
    if (plan.kind == Plan::Generated) {
        if (const int p = fs.pair_of(plan.a_id, plan.b_id); p >= 0) {
            r.kind = Resolved::Generated;
            r.pair = p;
            r.slot_a = fs.pair(p).slot_a;
            r.slot_b = fs.pair(p).slot_b;
            r.id_a = plan.a_id;
            r.id_b = plan.b_id;
            r.t = plan.t;
            return r;
        }
        r.degraded = true;
        want = plan.t < 0.5f ? plan.a_id : plan.b_id;
    }
    const int s = fs.slot_or_nearest(want);
    if (s < 0) return r;
    r.kind = Resolved::Real;
    r.slot_a = r.slot_b = s;
    r.id_a = r.id_b = fs.slot_of(want) == s ? want : (want < fs.oldest_id() ? fs.oldest_id() : fs.newest_id());
    r.degraded = r.degraded || r.id_a != want;
    return r;
}

}  // namespace afg

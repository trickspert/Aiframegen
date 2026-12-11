// One frame generation session: captures a game window, generates in-between
// frames and shows them in an overlay at the monitor's refresh rate. Runs on its
// own thread; the UI talks to it through set_options()/snapshot().
// The pacing and frame bookkeeping (afg::Pacer, afg::FrameStore) are the same
// tested code the Android app uses.
#pragma once
#include <windows.h>

#include "afg/neural_look.hpp"
#include "afg/params.hpp"
#include "afg/post.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace afgw {

struct Options {
    int quality = 1;          // 0 fast (50 %), 1 balanced (67 %), 2 sharp (100 %) of the game's resolution
    bool anti_ghost = false;  // strong occlusion handling: no double images, slightly more judder
    bool tint = false;        // debug: tint generated frames magenta
    bool hud = true;          // stats panel on the game
    bool enabled = true;      // false: overlay transparent (game shown directly)
    // Same options as the phone app (afg presets):
    int passes = 1;           // frame generation passes: 0 fast, 1 balanced, 2 quality, 3 hyper
    int upscaler = 0;         // 0 stretch, 1 Aero SR (post passes render at the window's resolution)
    int look = 0;             // 0 off, 1 natural, 2 vivid, 3 cinematic, 4 photoreal
    float look_strength = 1.f;
    float neural = 0.f;       // AI realism strength 0..1
    bool neural_xl = true;    // use the PC "XL" network (else the phone-size one)
};

// Engine / post parameters for a set of options (shared with the self-test).
afg::Params params_for(const Options& o);
afg::PostParams post_for(const Options& o);
// AI realism XL network embedded in the exe, or nullptr if the resource is missing.
const afg::nl::Model* xl_model();

struct Snapshot {
    bool running = false;
    std::wstring status;  // human-readable state or last error
    float game_fps = 0, out_fps = 0, refresh_hz = 0;
    float gen_pct = 0, real_pct = 0, pass_pct = 0;
    float ingest_ms = 0, synth_ms = 0, lag_ms = 0;  // GPU times per frame, added latency
    int lock = 0, engine_w = 0, engine_h = 0;
    uint64_t dropped = 0;
    std::wstring adapter;
};

class Session {
public:
    ~Session() { stop(); }
    bool start(HWND game, const Options& o);
    void stop();
    bool running() const { return running_; }
    HWND target() const { return target_; }
    void set_options(const Options& o);
    Options options() const;
    Snapshot snapshot() const;

private:
    void run();
    std::thread th_;
    std::atomic<bool> running_{false}, stop_{false};
    HWND target_ = nullptr;
    mutable std::mutex mu_;
    Options opt_;
    Snapshot snap_;
};

}  // namespace afgw

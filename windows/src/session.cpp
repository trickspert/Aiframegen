#include "session.hpp"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>

#include "afg/frame_store.hpp"
#include "afg/pacer.hpp"
#include "capture.hpp"
#include "d3d_engine.hpp"
#include "overlay.hpp"
#include "platform.hpp"
#include "win_shaders.hpp"

namespace afgw {

namespace {

// Measures GPU time of a span of commands without stalling: results are read
// a few frames later.
class GpuTimer {
public:
    void init(ID3D11Device* d) {
        for (auto& s : ring_) {
            D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            d->CreateQuery(&q, &s.dis);
            q.Query = D3D11_QUERY_TIMESTAMP;
            d->CreateQuery(&q, &s.a);
            d->CreateQuery(&q, &s.b);
        }
    }
    void begin(ID3D11DeviceContext* c) {
        Slot& s = ring_[head_ % kN];
        if (s.busy) return;  // all in flight: skip this sample
        c->Begin(s.dis.Get());
        c->End(s.a.Get());
        open_ = true;
    }
    void end(ID3D11DeviceContext* c) {
        if (!open_) return;
        Slot& s = ring_[head_ % kN];
        c->End(s.b.Get());
        c->End(s.dis.Get());
        s.busy = true;
        ++head_;
        open_ = false;
    }
    // Collects finished samples; returns the smoothed milliseconds.
    float poll(ID3D11DeviceContext* c) {
        for (auto& s : ring_) {
            if (!s.busy) continue;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj;
            UINT64 a, b;
            if (c->GetData(s.dis.Get(), &dj, sizeof dj, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
                c->GetData(s.a.Get(), &a, sizeof a, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
                c->GetData(s.b.Get(), &b, sizeof b, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
                continue;
            s.busy = false;
            if (dj.Disjoint || !dj.Frequency || b < a) continue;
            const float ms = float(double(b - a) * 1000.0 / double(dj.Frequency));
            ms_ = ms_ <= 0 ? ms : ms_ + 0.1f * (ms - ms_);
        }
        return ms_;
    }

private:
    static constexpr int kN = 4;
    struct Slot {
        ComPtr<ID3D11Query> dis, a, b;
        bool busy = false;
    } ring_[kN];
    unsigned head_ = 0;
    bool open_ = false;
    float ms_ = 0;
};

struct Counters {
    uint64_t presented = 0, generated = 0, real = 0, passthrough = 0, paused = 0, none = 0, captured = 0, duplicates = 0;
};

bool rect_eq(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

int even(int v) { return std::max(16, v & ~1); }

}  // namespace

afg::Params params_for(const Options& o) {
    afg::Params p = afg::preset_params(std::clamp(o.passes, 0, 3));  // AI blend is not in the D3D shaders yet
    if (o.anti_ghost) p.occ_lo = 0.03f, p.occ_hi = 0.10f;
    return p;
}

afg::PostParams post_for(const Options& o) {
    afg::PostParams p = afg::look_preset(o.look, o.upscaler == 1);
    const float k = std::clamp(o.look_strength, 0.f, 1.5f);
    p.clarity *= k, p.hdr *= k, p.contrast *= k, p.vibrance *= k, p.warmth *= k, p.bloom *= k, p.vignette *= k;
    p.neural = std::clamp(o.neural, 0.f, 1.f);
    return p;
}

// The XL network is embedded in the exe (resource 2, tools/neural_look/neural_look_xl.nlk).
const afg::nl::Model* xl_model() {
    static afg::nl::Model m;
    static const bool ok = [] {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10));  // RT_RCDATA
        if (!r) return false;
        HGLOBAL g = LoadResource(nullptr, r);
        const void* p = g ? LockResource(g) : nullptr;
        return p && m.load_memory(p, SizeofResource(nullptr, r));
    }();
    return ok ? &m : nullptr;
}

bool Session::start(HWND game, const Options& o) {
    stop();
    target_ = game;
    {
        std::lock_guard<std::mutex> lk(mu_);
        opt_ = o;
        snap_ = Snapshot{};
        snap_.status = L"starting";
    }
    stop_ = false;
    running_ = true;
    th_ = std::thread(&Session::run, this);
    return true;
}

void Session::stop() {
    stop_ = true;
    if (th_.joinable()) th_.join();
    running_ = false;
}

void Session::set_options(const Options& o) {
    std::lock_guard<std::mutex> lk(mu_);
    opt_ = o;
}

Options Session::options() const {
    std::lock_guard<std::mutex> lk(mu_);
    return opt_;
}

Snapshot Session::snapshot() const {
    std::lock_guard<std::mutex> lk(mu_);
    Snapshot s = snap_;
    s.running = running_;
    return s;
}

void Session::run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    auto set_status = [&](const std::wstring& s) {
        std::lock_guard<std::mutex> lk(mu_);
        snap_.status = s;
    };
    auto fail = [&](const std::string& e) {
        set_status(L"error: " + widen(e));
        running_ = false;
    };

    RECT game{};
    if (!client_rect_screen(target_, game)) return fail("game window is minimized or closed");
    const HMONITOR mon = MonitorFromWindow(target_, MONITOR_DEFAULTTONEAREST);
    GpuDevice g;
    std::string err;
    if (!create_device(mon, false, g, &err)) return fail(err);
    {
        std::lock_guard<std::mutex> lk(mu_);
        snap_.adapter = g.adapter_name;
    }
    ID3D11Device* dev = g.dev.Get();
    ID3D11DeviceContext* ctx = g.ctx.Get();

    DdaCapture cap;
    if (!cap.init(g, &err)) return fail(err);

    // Region we work on: game client area clipped to its monitor.
    auto region = [&](RECT r) {
        RECT o;
        IntersectRect(&o, &r, &g.desktop);
        return o;
    };
    RECT reg = region(game);
    Overlay ov;
    if (!ov.create(g, reg, &err)) return fail(err);
    Hud hud;
    hud.create(ov.hwnd());

    // --- Self-check: is the overlay really invisible to capture? Show magenta,
    // capture, look at the centre. If capture sees magenta we would be feeding
    // our own output back in, so stop instead of producing garbage.
    {
        ov.clear(1, 0, 1, 1);
        ov.present();
        D3D11_TEXTURE2D_DESC pd{1, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        ComPtr<ID3D11Texture2D> px;
        dev->CreateTexture2D(&pd, nullptr, &px);
        bool got = false, magenta = false;
        const int64_t until = now_ns() + 400'000'000;
        Sleep(100);
        while (now_ns() < until) {
            ID3D11Texture2D* desk = nullptr;
            int64_t pts;
            const int rc = cap.acquire(50, &desk, &pts);
            if (rc < 0) break;
            if (rc == 0) continue;
            const UINT cx = UINT((reg.left + reg.right) / 2 - g.desktop.left), cy = UINT((reg.top + reg.bottom) / 2 - g.desktop.top);
            D3D11_BOX b{cx, cy, 0, cx + 1, cy + 1, 1};
            ctx->CopySubresourceRegion(px.Get(), 0, 0, 0, 0, desk, 0, &b);
            cap.release();
            D3D11_MAPPED_SUBRESOURCE m;
            if (SUCCEEDED(ctx->Map(px.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                const uint8_t* p = static_cast<const uint8_t*>(m.pData);  // B G R A
                magenta = p[2] > 230 && p[0] > 230 && p[1] < 25;
                ctx->Unmap(px.Get(), 0);
                got = true;
            }
        }
        ov.clear(0, 0, 0, 0);
        ov.present();
        if (got && magenta) {
            hud.destroy();
            ov.destroy();
            return fail("capture can see the overlay (needs Windows 10 2004+); stopping to avoid a feedback loop");
        }
    }

    // --- Engine and capture-side resources (rebuilt when the game resizes).
    D3DEngine eng;
    ComPtr<ID3D11Texture2D> crop, src;
    ComPtr<ID3D11ShaderResourceView> cropSrv, srcSrv;
    ComPtr<ID3D11UnorderedAccessView> srcUav;
    ComPtr<ID3D11ComputeShader> prep;
    ComPtr<ID3D11SamplerState> lin;
    ComPtr<ID3D11Buffer> prepCb;
    {
        std::vector<uint8_t> bc;
        if (!compile_hlsl("prep", kPrepHlsl, "main", "cs_5_0", app_data_dir() + L"\\shaders", bc, &err) ||
            FAILED(dev->CreateComputeShader(bc.data(), bc.size(), nullptr, &prep)))
            return fail(err.empty() ? "prep shader" : err);
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        dev->CreateSamplerState(&sd, &lin);
        D3D11_BUFFER_DESC bd{32, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        dev->CreateBuffer(&bd, nullptr, &prepCb);
    }
    afg::FrameStore store;
    afg::PacerConfig pcfg;
    afg::Pacer pacer(pcfg);
    int quality = -1, cw = 0, ch = 0;
    bool loadedXl = false;
    int lastPair = -1;
    float postHistory = 0.f;
    const std::wstring cacheDir = app_data_dir() + L"\\shaders";

    auto setup = [&](int qual) -> bool {
        cw = reg.right - reg.left, ch = reg.bottom - reg.top;
        static const float kScale[3] = {0.5f, 0.6667f, 1.0f};
        const float s = kScale[std::clamp(qual, 0, 2)];
        const int ew = even(int(std::lround(float(cw) * s))), eh = even(int(std::lround(float(ch) * s)));
        set_status(L"compiling shaders (first run only)...");
        if (!eng.init(dev, ctx, ew, eh, params_for(options()), cacheDir, &err)) return false;
        loadedXl = false;
        D3D11_TEXTURE2D_DESC td{UINT(cw), UINT(ch), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT,
                                D3D11_BIND_SHADER_RESOURCE, 0, 0};
        crop.Reset(), cropSrv.Reset(), src.Reset(), srcSrv.Reset(), srcUav.Reset();
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &crop)) || FAILED(dev->CreateShaderResourceView(crop.Get(), nullptr, &cropSrv)))
            return err = "crop texture", false;
        td.Width = UINT(ew), td.Height = UINT(eh), td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(dev->CreateTexture2D(&td, nullptr, &src)) || FAILED(dev->CreateShaderResourceView(src.Get(), nullptr, &srcSrv)) ||
            FAILED(dev->CreateUnorderedAccessView(src.Get(), nullptr, &srcUav)))
            return err = "engine input texture", false;
        store.reset();
        pacer.reset();
        lastPair = -1;
        postHistory = 0.f;
        quality = qual;
        std::lock_guard<std::mutex> lk(mu_);
        snap_.engine_w = ew, snap_.engine_h = eh;
        return true;
    };
    if (!setup(options().quality)) {
        hud.destroy();
        ov.destroy();
        return fail(err);
    }
    set_status(L"running");

    GpuTimer tIngest, tSynth;
    tIngest.init(dev);
    tSynth.init(dev);
    ComPtr<ID3D11Query> doneQ;
    {
        D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
        dev->CreateQuery(&q, &doneQ);
    }
    struct Pending {
        bool active = false;
        afg::FrameStore::Ingest in;
        int64_t pts = 0, t0 = 0;
    } pend;
    Counters c{}, last{};
    uint64_t nextId = 1;
    double latencyEma = 0, periodEma = 0;
    int64_t lastWake = 0, lastStats = now_ns(), lastPlace = 0, lastDupRetry = 0;
    RECT lastGame = game;

    auto finish_ingest = [&] {
        pend.active = false;
        if (pend.in.estimate) {
            const D3DEngine::Stats st = eng.read_stats(pend.in.pair, true);
            if (st.valid && afg::is_duplicate(st.max_zcost)) {  // compositor update without a new game frame
                store.discard();
                c.duplicates++;
                return;
            }
        }
        const int64_t done = now_ns();
        const double lat = double(done - pend.pts);
        if (lat > 0 && lat < 200e6) latencyEma = latencyEma <= 0 ? lat : latencyEma + 0.1 * (lat - latencyEma);
        pacer.set_margin(std::clamp(int64_t(latencyEma) + 2'000'000, int64_t(2'000'000), int64_t(80'000'000)));
        const uint64_t id = nextId++;
        store.commit(id);
        if (pend.in.estimate) lastPair = pend.in.pair;
        if (!pacer.on_source_frame(id, pend.pts)) {  // compositor clock jumped: start over
            pacer.reset();
            pacer.on_source_frame(id, pend.pts);
        }
    };

    while (!stop_) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        WaitForSingleObjectEx(ov.waitable(), 100, TRUE);
        const int64_t wake = now_ns();
        if (lastWake) {
            const double d = double(wake - lastWake);
            if (d > 2e6 && d < 50e6) periodEma = periodEma <= 0 ? d : periodEma + 0.05 * (d - periodEma);
        }
        lastWake = wake;
        const Options o = options();
        eng.set_params(params_for(o));
        const afg::PostParams post = post_for(o);
        const bool usePost = !post.identity();
        if (post.neural > 0.f && o.neural_xl != loadedXl && !g.warp) {  // swap phone <-> XL network
            const afg::nl::Model* m = o.neural_xl ? xl_model() : &afg::nl::phone_model();
            if (m && eng.load_neural(*m)) loadedXl = o.neural_xl;
            postHistory = 0.f;
        }

        // ---- follow the game window
        RECT gnow;
        if (!client_rect_screen(target_, gnow)) {
            if (!IsWindow(target_)) {
                set_status(L"game closed");
                break;
            }
            ov.clear(0, 0, 0, 0);  // minimized: stay transparent
            ov.present();
            continue;
        }
        if (MonitorFromWindow(target_, MONITOR_DEFAULTTONEAREST) != mon) {
            set_status(L"game moved to another monitor: press Start again");
            break;
        }
        if (!rect_eq(gnow, lastGame) || wake - lastPlace > 1'000'000'000) {
            lastGame = gnow;
            lastPlace = wake;
            const RECT r = region(gnow);
            const bool resized = (r.right - r.left) != cw || (r.bottom - r.top) != ch;
            reg = r;
            if (!ov.place(reg)) {
                err = "overlay resize failed";
                break;
            }
            if (resized) {
                if (pend.active) ctx->Flush(), pend.active = false;
                if (!setup(o.quality)) break;
            }
        }
        if (o.quality != quality) {
            pend.active = false;
            if (!setup(o.quality)) break;
        }

        // ---- finish the previous ingest once the GPU is done with it
        if (pend.active && ctx->GetData(doneQ.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK) finish_ingest();

        // ---- take the newest captured frame
        if (!pend.active) {
            ID3D11Texture2D* desk = nullptr;
            int64_t pts = 0;
            const int rc = cap.acquire(0, &desk, &pts);
            if (rc < 0) {
                if (wake - lastDupRetry > 500'000'000) {  // lost (UAC, mode change): retry twice a second
                    lastDupRetry = wake;
                    if (cap.init(g, &err)) set_status(L"running");
                    else set_status(L"capture paused: " + widen(err));
                }
            } else if (rc == 1) {
                c.captured++;
                const int64_t t0 = now_ns();
                // HDR desktops can come as FP16: keep the crop in the desktop's own format
                // (CopySubresourceRegion needs matching formats; the prep shader reads either).
                D3D11_TEXTURE2D_DESC dd, cd;
                desk->GetDesc(&dd);
                crop->GetDesc(&cd);
                if (dd.Format != cd.Format) {
                    cd.Format = dd.Format;
                    crop.Reset(), cropSrv.Reset();
                    if (FAILED(dev->CreateTexture2D(&cd, nullptr, &crop)) ||
                        FAILED(dev->CreateShaderResourceView(crop.Get(), nullptr, &cropSrv))) {
                        cap.release();
                        err = "unsupported desktop format";
                        break;
                    }
                }
                D3D11_BOX b{UINT(reg.left - g.desktop.left), UINT(reg.top - g.desktop.top), 0, UINT(reg.right - g.desktop.left),
                            UINT(reg.bottom - g.desktop.top), 1};
                ctx->CopySubresourceRegion(crop.Get(), 0, 0, 0, 0, desk, 0, &b);
                cap.release();  // hand the desktop image back to the compositor early
                tIngest.begin(ctx);
                struct {
                    float origin[2], scale[2], inv[2];
                    int size[2];
                } pc{{0, 0}, {float(cw) / float(eng.width()), float(ch) / float(eng.height())}, {1.f / float(cw), 1.f / float(ch)},
                     {eng.width(), eng.height()}};
                D3D11_MAPPED_SUBRESOURCE m;
                if (SUCCEEDED(ctx->Map(prepCb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                    memcpy(m.pData, &pc, sizeof pc);
                    ctx->Unmap(prepCb.Get(), 0);
                }
                ID3D11ShaderResourceView* nsrv[2] = {};
                ctx->CSSetShaderResources(0, 2, nsrv);
                ID3D11UnorderedAccessView* u = srcUav.Get();
                ctx->CSSetUnorderedAccessViews(0, 1, &u, nullptr);
                ID3D11ShaderResourceView* s = cropSrv.Get();
                ctx->CSSetShaderResources(0, 1, &s);
                ID3D11SamplerState* sp = lin.Get();
                ctx->CSSetSamplers(0, 1, &sp);
                ID3D11Buffer* cbp = prepCb.Get();
                ctx->CSSetConstantBuffers(0, 1, &cbp);
                ctx->CSSetShader(prep.Get(), nullptr, 0);
                ctx->Dispatch(UINT((eng.width() + 7) / 8), UINT((eng.height() + 7) / 8), 1);
                ID3D11UnorderedAccessView* nu = nullptr;
                ctx->CSSetUnorderedAccessViews(0, 1, &nu, nullptr);

                pend.in = store.begin();
                eng.ingest(srcSrv.Get(), pend.in.slot);
                if (pend.in.estimate) {
                    int prev = -1;  // temporal predictors: the pair that ends at this pair's first frame
                    if (lastPair >= 0 && lastPair != pend.in.pair) {
                        const auto& pp = store.pair(lastPair);
                        if (pp.valid && pp.slot_b == pend.in.prev_slot) prev = lastPair;
                    }
                    eng.estimate(pend.in.prev_slot, pend.in.slot, pend.in.pair, prev);
                }
                tIngest.end(ctx);
                ctx->End(doneQ.Get());
                ctx->Flush();
                pend.active = true;
                pend.pts = pts;
                pend.t0 = t0;
            }
        }

        // ---- choose and draw this refresh's frame
        const double period = periodEma > 0 ? periodEma : 1e9 / 60.0;
        pacer.set_display_period(int64_t(period));
        const afg::FramePlan plan = pacer.plan(now_ns());
        const afg::Resolved rs = afg::resolve(plan, store);
        const bool noHeadroom = pacer.size() >= 2 && double(pacer.interval_ns()) < 1.25 * period;
        // Post passes (Aero SR, looks, AI realism) apply to every frame shown, so with them on
        // the overlay also shows (processed) real frames when there is no headroom to generate.
        int newestSlot = -1;
        if (usePost && noHeadroom && store.newest_id()) newestSlot = store.slot_of(store.newest_id());
        if (usePost) {
            const int fw = o.upscaler == 1 ? ov.width() : eng.width(), fh = o.upscaler == 1 ? ov.height() : eng.height();
            if (fw != eng.final_width() || fh != eng.final_height()) eng.ensure_final(fw, fh);
        }
        auto show_post = [&](int layer) {
            tSynth.begin(ctx);
            eng.post(layer, post, postHistory);
            tSynth.end(ctx);
            postHistory = 0.8f;
            ov.draw(eng.final_srv(), eng.ring_srv(), false, 0, eng.final_width(), eng.final_height(), 0.f);
        };
        const float sharpen = quality < 2 ? 0.25f : 0.f;
        if (!o.enabled || (noHeadroom && newestSlot < 0) || rs.kind == afg::Resolved::None) {
            (!o.enabled ? c.paused : noHeadroom ? c.passthrough : c.none)++;
            ov.clear(0, 0, 0, 0);  // transparent: the game itself shows through
        } else if (noHeadroom) {
            show_post(newestSlot);
            c.passthrough++;
        } else if (rs.kind == afg::Resolved::Generated) {
            tSynth.begin(ctx);
            eng.synth(rs.slot_a, rs.slot_b, rs.t, o.tint, rs.pair);
            tSynth.end(ctx);
            if (usePost) show_post(-1);
            else ov.draw(eng.out_srv(), eng.ring_srv(), false, 0, eng.width(), eng.height(), sharpen);
            c.generated++;
        } else {
            if (usePost) show_post(rs.slot_a);
            else ov.draw(eng.out_srv(), eng.ring_srv(), true, rs.slot_a, eng.width(), eng.height(), sharpen);
            c.real++;
        }
        ov.present();
        c.presented++;

        // ---- stats twice a second
        if (wake - lastStats >= 500'000'000) {
            const double dt = double(wake - lastStats) * 1e-9;
            lastStats = wake;
            const double shown = double(c.presented - last.presented);
            const float ingestMs = tIngest.poll(ctx), synthMs = tSynth.poll(ctx);
            const float pct = shown > 0 ? 100.f / float(shown) : 0.f;
            Snapshot s;
            {
                std::lock_guard<std::mutex> lk(mu_);
                s = snap_;
            }
            s.game_fps = pacer.size() >= 2 ? float(1e9 / double(std::max<int64_t>(pacer.interval_ns(), 1))) : 0.f;
            s.out_fps = float(shown / dt);
            s.refresh_hz = float(1e9 / period);
            s.gen_pct = float(c.generated - last.generated) * pct;
            s.real_pct = float(c.real - last.real) * pct;
            s.pass_pct = float(c.passthrough - last.passthrough) * pct;
            s.ingest_ms = ingestMs;
            s.synth_ms = synthMs;
            s.lag_ms = float((latencyEma + double(pacer.interval_ns())) * 1e-6);
            s.lock = pacer.lock_factor();
            s.dropped = cap.missed();
            last = c;
            {
                std::lock_guard<std::mutex> lk(mu_);
                const std::wstring st = snap_.status;
                snap_ = s;
                snap_.status = st;
            }
            wchar_t t[256];
            swprintf(t, 256,
                     L"AERO  game %.0f fps → %.0f fps  (%.0f Hz)  gen %.0f%%  x%d\n"
                     L"%dx%d  gpu %.1f+%.1f ms  lag +%.0f ms%s",
                     s.game_fps, s.out_fps, s.refresh_hz, s.gen_pct, s.lock, s.engine_w, s.engine_h, s.ingest_ms, s.synth_ms,
                     s.lag_ms, !o.enabled ? L"  PAUSED (Ctrl+Alt+G)" : s.pass_pct > 50 ? L"  pass-through: game already at refresh" : L"");
            hud.set(reg, t, o.hud);
        }
    }

    if (!err.empty() && snapshot().status == L"running") set_status(L"error: " + widen(err));
    else if (snapshot().status == L"running") set_status(L"stopped");
    if (pend.active) ctx->Flush();
    eng.destroy();
    hud.destroy();
    ov.destroy();
    cap.shutdown();
    running_ = false;
}

}  // namespace afgw

#include "selftest.hpp"

#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "afg/framegen.hpp"
#include "afg/pacer.hpp"
#include "capture.hpp"
#include "d3d_engine.hpp"
#include "platform.hpp"
#include "scene.hpp"
#include "session.hpp"

namespace afgw {

namespace {
struct Log {
    std::string s;
    void operator()(const char* f, ...) {
        char b[512];
        va_list a;
        va_start(a, f);
        vsnprintf(b, sizeof b, f, a);
        va_end(a);
        s += b;
        s += "\r\n";
    }
};

void finish(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    D3D11_QUERY_DESC q{D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> e;
    dev->CreateQuery(&q, &e);
    ctx->End(e.Get());
    ctx->Flush();
    while (ctx->GetData(e.Get(), nullptr, 0, 0) == S_FALSE) Sleep(0);
}

bool parity(Log& log, GpuDevice& g, const char* name, const afg::test::Scene& s, float t, double min_db) {
    using namespace afg;
    const auto A = test::render(s, 0.f), B = test::render(s, 1.f), gt = test::render(s, t);
    CpuFrameGen cpu;
    cpu.estimate(A, B);
    const auto cpuOut = cpu.generate(t);
    D3DEngine eng;
    std::string err;
    if (!eng.init(g.dev.Get(), g.ctx.Get(), s.w, s.h, Params{}, app_data_dir() + L"\\shaders", &err)) {
        log("  FAIL %-22s engine init: %s", name, err.c_str());
        return false;
    }
    eng.upload(2, A);
    eng.upload(0, B);
    eng.estimate(2, 0, 0);
    eng.synth(2, 0, t, false, 0);
    ImageRGBA8 out;
    FlowField gf;
    const bool ok = eng.download_output(out) && eng.download_flow(gf);
    eng.destroy();
    if (!ok) {
        log("  FAIL %-22s readback", name);
        return false;
    }
    const FlowField& cf = cpu.flow();
    int same = 0;
    for (size_t i = 0; i < cf.u.size(); ++i)
        if (std::fabs(cf.u[i].x - gf.u[i].x) < 1e-3f && std::fabs(cf.u[i].y - gf.u[i].y) < 1e-3f) ++same;
    const double agree = 100.0 * double(same) / double(cf.u.size());
    const double gvc = psnr(out, cpuOut), gvt = psnr(out, gt, 4), cvt = psnr(cpuOut, gt, 4);
    const bool pass = agree >= 98.0 && gvc >= min_db;
    log("  %s %-22s vectors agree %5.1f%%  gpu-vs-cpu %5.1f dB  gpu-vs-truth %5.2f dB (cpu %5.2f)", pass ? "ok  " : "FAIL", name,
        agree, gvc, gvt, cvt);
    return pass;
}

bool duplicate_check(Log& log, GpuDevice& g) {
    afg::test::Scene s;
    const auto A = afg::test::render(s, 0.f);
    D3DEngine eng;
    std::string err;
    if (!eng.init(g.dev.Get(), g.ctx.Get(), s.w, s.h, afg::Params{}, app_data_dir() + L"\\shaders", &err)) return false;
    eng.upload(0, A);
    eng.upload(1, A);
    eng.estimate(0, 1, 1);
    const auto st = eng.read_stats(1, true);
    eng.destroy();
    const bool pass = st.valid && afg::is_duplicate(st.max_zcost) && st.blocks > 0;
    log("  %s %-22s identical frames -> max zcost %.6f over %u blocks", pass ? "ok  " : "FAIL", "duplicate detection",
        st.max_zcost, st.blocks);
    return pass;
}

// Post passes (Aero SR + look) and AI realism (phone and XL networks) vs the CPU reference.
bool post_check(Log& log, GpuDevice& g, const char* name, int look, bool sr, float neural, const afg::nl::Model* model) {
    afg::test::Scene s;
    s.w = 320, s.h = 180;
    const auto A = afg::test::render(s, 0.f);
    D3DEngine eng;
    std::string err;
    if (!eng.init(g.dev.Get(), g.ctx.Get(), s.w, s.h, afg::Params{}, app_data_dir() + L"\\shaders", &err)) {
        log("  FAIL %-22s engine init: %s", name, err.c_str());
        return false;
    }
    if (model && !eng.load_neural(*model)) {
        log("  FAIL %-22s load network", name);
        return false;
    }
    afg::PostParams p = afg::look_preset(look, sr);
    p.neural = neural;
    p.neural_model = model;
    const int dw = sr ? 480 : s.w, dh = sr ? 270 : s.h;
    eng.upload(1, A);
    eng.ensure_final(dw, dh);
    eng.post(1, p, 0.f);
    afg::ImageRGBA8 gpu;
    const bool ok = eng.download_final(gpu);
    eng.destroy();
    if (!ok) return log("  FAIL %-22s readback", name), false;
    const afg::ImageRGBA8 cpu = afg::post_process(A, dw, dh, p);
    int maxd = 0;
    for (size_t i = 0; i < cpu.px.size(); ++i) maxd = std::max(maxd, std::abs(int(cpu.px[i]) - int(gpu.px[i])));
    const bool pass = maxd <= 3;
    log("  %s %-22s gpu-vs-cpu %5.1f dB, max diff %d", pass ? "ok  " : "FAIL", name, afg::psnr(gpu, cpu), maxd);
    return pass;
}

void bench_post(Log& log, GpuDevice& g, const char* name, float neural, const afg::nl::Model* model) {
    afg::test::Scene s;
    s.w = 960, s.h = 540;
    const auto A = afg::test::render(s, 0.f);
    D3DEngine eng;
    std::string err;
    if (!eng.init(g.dev.Get(), g.ctx.Get(), s.w, s.h, afg::Params{}, app_data_dir() + L"\\shaders", &err)) return;
    if (model) eng.load_neural(*model);
    afg::PostParams p = afg::look_preset(4, true);
    p.neural = neural;
    eng.upload(0, A);
    eng.ensure_final(1920, 1080);
    eng.post(0, p, 0.f);
    finish(g.dev.Get(), g.ctx.Get());
    const int n = g.warp ? 2 : 20;
    const int64_t t0 = now_ns();
    for (int i = 0; i < n; ++i) eng.post(0, p, 0.8f);
    finish(g.dev.Get(), g.ctx.Get());
    log("  bench %-30s %6.2f ms per frame (960x540 -> 1920x1080)", name, double(now_ns() - t0) * 1e-6 / n);
    eng.destroy();
}

void bench(Log& log, GpuDevice& g, int w, int h) {
    afg::test::Scene s;
    s.w = w, s.h = h, s.fg_size = float(h) * 0.3f, s.fg_x0 = float(w) * 0.3f, s.fg_y0 = float(h) * 0.3f;
    const auto A = afg::test::render(s, 0.f), B = afg::test::render(s, 1.f);
    D3DEngine eng;
    std::string err;
    if (!eng.init(g.dev.Get(), g.ctx.Get(), w, h, afg::Params{}, app_data_dir() + L"\\shaders", &err)) {
        log("  bench %dx%d: %s", w, h, err.c_str());
        return;
    }
    eng.upload(0, A);
    eng.upload(1, B);
    finish(g.dev.Get(), g.ctx.Get());
    const int n = g.warp ? 3 : 20;
    int64_t t0 = now_ns();
    for (int i = 0; i < n; ++i) eng.estimate(0, 1, i % 3);
    finish(g.dev.Get(), g.ctx.Get());
    const double est = double(now_ns() - t0) * 1e-6 / n;
    t0 = now_ns();
    for (int i = 0; i < n; ++i) eng.synth(0, 1, 0.5f, false, 0);
    finish(g.dev.Get(), g.ctx.Get());
    const double syn = double(now_ns() - t0) * 1e-6 / n;
    eng.destroy();
    // Per game frame: one estimate; per refresh: one synth. 60 fps game -> 120 Hz.
    const double per60 = est + syn;  // 2x on a 120 Hz panel: one generated frame per game frame
    log("  bench %4dx%-4d estimate %6.2f ms  synth %6.2f ms  -> 60->120 fps needs %5.1f ms of every 16.7 ms (%s)", w, h, est,
        syn, per60, per60 < 8 ? "comfortable" : per60 < 14 ? "tight" : "too slow: pick a lower quality");
}

bool run_device(Log& log, bool warp) {
    GpuDevice g;
    std::string err;
    if (!create_device(nullptr, warp, g, &err)) {
        log("%s: not available (%s)", warp ? "WARP" : "GPU", err.c_str());
        return !warp ? false : true;
    }
    log("%s: %s", warp ? "Software (WARP)" : "GPU", narrow(g.adapter_name).c_str());
    bool ok = true;
    afg::test::Scene def;
    ok &= parity(log, g, "default scene t=0.5", def, 0.5f, 40.0);
    afg::test::Scene fast;
    fast.fg_vx = -30.f, fast.fg_vy = 12.f, fast.fg_size = 36.f;
    ok &= parity(log, g, "fast object t=0.5", fast, 0.5f, 40.0);
    afg::test::Scene odd;
    odd.w = 301, odd.h = 173;
    ok &= parity(log, g, "odd size t=0.25", odd, 0.25f, 40.0);
    ok &= duplicate_check(log, g);
    ok &= post_check(log, g, "Aero SR + Photoreal", 4, true, 0.f, nullptr);
    ok &= post_check(log, g, "AI realism (phone)", 0, false, 1.f, &afg::nl::phone_model());
    if (const afg::nl::Model* xl = xl_model()) ok &= post_check(log, g, "AI realism XL", 4, true, 0.8f, xl);
    else log("  FAIL AI realism XL: network resource missing from the exe"), ok = false;
    if (warp) {
        bench(log, g, 640, 360);
    } else {
        bench_post(log, g, "SR+Photoreal+AI realism", 0.8f, &afg::nl::phone_model());
        if (const afg::nl::Model* xl = xl_model()) bench_post(log, g, "SR+Photoreal+AI realism XL", 0.8f, xl);
        bench(log, g, 640, 360);
        bench(log, g, 960, 540);
        bench(log, g, 1280, 720);
        bench(log, g, 1920, 1080);
    }
    return ok;
}
}  // namespace

bool run_selftest(std::string& report) {
    Log log;
    log("Aero FrameGen self-test (D3D11 engine vs CPU reference)");
    log("Shader cache: %s\\shaders", narrow(app_data_dir()).c_str());
    const bool gpu = run_device(log, false);
    const bool warp = run_device(log, true);
    log("%s", gpu && warp ? "RESULT: PASS" : "RESULT: FAIL (send this report to the developer)");
    report = log.s;
    return gpu && warp;
}

}  // namespace afgw
